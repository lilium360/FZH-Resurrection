// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>
#include "common/types.h"
#include "core/libraries/np/np_matching2/np_matching2_cache.h"
#include "core/libraries/np/np_types2.h"
#include "shadnet/client.h"

namespace Libraries::Np::NpMatching2 {

// The events of a room that a player missed while its connection to the server was down, from what
// it knew of the room and what the server says of it now. `now` is null when the player is in that
// room no more. What the player changed itself is no event: the server never tells it to who did it.
inline std::vector<ShadNet::NotifyRoomEvent> MissedRoomEvents(const RoomCache& known,
                                                              const ShadNet::RoomState* now) {
    std::vector<ShadNet::NotifyRoomEvent> events;
    const auto add = [&](ShadNet::NotifyRoomEvent event, OrbisNpMatching2Event kind,
                         OrbisNpMatching2EventCause cause) {
        event.room_id = known.room_id;
        event.event = static_cast<u32>(kind);
        event.event_cause = static_cast<u32>(cause);
        events.push_back(std::move(event));
    };
    if (!now) {
        add({}, ORBIS_NP_MATCHING2_ROOM_EVENT_ROOM_DESTROYED,
            ORBIS_NP_MATCHING2_EVENT_CAUSE_SERVER_OPERATION);
        return events;
    }

    const auto npid_of = [](const MemberCache& member) {
        const auto& data = member.np_id.handle.data;
        return std::string_view{data, std::ranges::find(data, '\0')};
    };
    // A member that left and came back has another number.
    for (const auto& [member_id, member] : known.members) {
        const bool here = std::ranges::any_of(now->members, [&](const auto& m) {
            return m.member_id == member_id && m.member_npid == npid_of(member);
        });
        if (!here) {
            ShadNet::NotifyRoomEvent left{};
            left.member_id = member_id;
            left.member_npid = npid_of(member);
            add(std::move(left), ORBIS_NP_MATCHING2_ROOM_EVENT_MEMBER_LEFT,
                ORBIS_NP_MATCHING2_EVENT_CAUSE_LEAVE_ACTION);
        }
    }
    for (const auto& member : now->members) {
        const auto it = known.members.find(static_cast<OrbisNpMatching2RoomMemberId>(member.member_id));
        if (it == known.members.end() || npid_of(it->second) != member.member_npid) {
            add(member, ORBIS_NP_MATCHING2_ROOM_EVENT_MEMBER_JOINED,
                ORBIS_NP_MATCHING2_EVENT_CAUSE_SERVER_OPERATION);
            continue;
        }
        if (member.member_id == known.my_member_id) {
            continue;
        }
        ShadNet::NotifyRoomEvent changed = member;
        std::erase_if(changed.member_bin_attrs, [&](const auto& attr) {
            const auto bin = it->second.bins.find(static_cast<OrbisNpMatching2AttributeId>(attr.attr_id));
            return bin != it->second.bins.end() && bin->second.data == attr.data;
        });
        if (!changed.member_bin_attrs.empty() || member.member_team_id != it->second.team_id) {
            add(std::move(changed), ORBIS_NP_MATCHING2_ROOM_EVENT_UPDATED_ROOM_MEMBER_DATA_INTERNAL,
                ORBIS_NP_MATCHING2_EVENT_CAUSE_SERVER_OPERATION);
        }
    }
    if (now->owner_member_id != 0 && now->owner_member_id != known.owner_member_id) {
        ShadNet::NotifyRoomEvent owner{};
        owner.member_id = now->owner_member_id;
        owner.prev_owner_member_id = known.owner_member_id;
        add(std::move(owner), ORBIS_NP_MATCHING2_ROOM_EVENT_ROOM_OWNER_CHANGED,
            ORBIS_NP_MATCHING2_EVENT_CAUSE_SERVER_OPERATION);
    }

    ShadNet::NotifyRoomEvent room{};
    room.flags = now->flags;
    room.has_passwd_mask = true;
    room.passwd_slot_mask = now->passwd_slot_mask;
    for (const auto& attr : now->bin_attrs) {
        const auto same = std::ranges::any_of(known.bin_attrs_internal, [&](const auto& old) {
            const auto* data = static_cast<const u8*>(old.binAttr.data);
            return old.binAttr.id == attr.attr_id &&
                   std::ranges::equal(data, data + old.binAttr.dataSize, attr.data.begin(),
                                      attr.data.end());
        });
        if (!same && attr.update_member_id != known.my_member_id) {
            room.bin_attrs.push_back(attr);
        }
    }
    // The server turns the "full" flag on and off by itself, without an event.
    constexpr u32 Silent = static_cast<u32>(ORBIS_NP_MATCHING2_ROOM_FLAG_ATTR_FULL);
    const bool flags_changed = (now->flags & ~Silent) != (known.flags & ~Silent) &&
                               known.owner_member_id != known.my_member_id;
    if (!room.bin_attrs.empty() || flags_changed) {
        add(std::move(room), ORBIS_NP_MATCHING2_ROOM_EVENT_UPDATED_ROOM_DATA_INTERNAL,
            ORBIS_NP_MATCHING2_EVENT_CAUSE_SERVER_OPERATION);
    }
    return events;
}

} // namespace Libraries::Np::NpMatching2
