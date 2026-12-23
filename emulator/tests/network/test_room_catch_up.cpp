// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>
#include <gtest/gtest.h>
#include "core/libraries/np/np_matching2/room_catch_up.h"

using namespace Libraries::Np;
using namespace Libraries::Np::NpMatching2;

namespace {

MemberCache Member(u16 id, const char* npid, std::vector<u8> data = {}) {
    MemberCache m;
    m.member_id = id;
    std::strncpy(m.np_id.handle.data, npid, sizeof(m.np_id.handle.data));
    if (!data.empty()) {
        m.bins[0x59] = {.id = 0x59, .update_date = 1, .data = std::move(data)};
    }
    return m;
}

ShadNet::NotifyRoomEvent Now(u32 id, const char* npid, std::vector<u8> data = {}) {
    ShadNet::NotifyRoomEvent m;
    m.member_id = id;
    m.member_npid = npid;
    if (!data.empty()) {
        m.member_bin_attrs.push_back({.attr_id = 0x59, .update_date = 2, .data = std::move(data)});
    }
    return m;
}

struct RoomCatchUp : testing::Test {
    RoomCache known;
    ShadNet::RoomState now;
    std::vector<u8> room_data{1, 2, 3};

    RoomCatchUp() {
        known.room_id = 7;
        known.owner_member_id = 0x11;
        known.my_member_id = 0x33;
        known.members[0x11] = Member(0x11, "host");
        known.members[0x22] = Member(0x22, "guest", {5});
        OrbisNpMatching2RoomBinAttrInternal attr{};
        attr.binAttr.id = 0x57;
        attr.binAttr.data = room_data.data();
        attr.binAttr.dataSize = room_data.size();
        known.bin_attrs_internal.push_back(attr);

        now.room_id = 7;
        now.owner_member_id = 0x11;
        now.members = {Now(0x11, "host"), Now(0x22, "guest", {5})};
        now.bin_attrs = {{.attr_id = 0x57, .data = {1, 2, 3}}};
    }

    std::vector<u32> Kinds() const {
        std::vector<u32> kinds;
        for (const auto& e : MissedRoomEvents(known, &now)) {
            EXPECT_EQ(e.room_id, 7);
            kinds.push_back(e.event);
        }
        return kinds;
    }
};

} // namespace

TEST_F(RoomCatchUp, NothingWhenNothingChanged) {
    now.flags = 0x20000000; // full, which the server never tells
    EXPECT_TRUE(Kinds().empty());
}

TEST_F(RoomCatchUp, TheRoomIsGone) {
    const auto events = MissedRoomEvents(known, nullptr);
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events[0].event, 0x1104);
    EXPECT_EQ(events[0].room_id, 7);
}

TEST_F(RoomCatchUp, MembersThatLeftAndJoined) {
    now.members = {Now(0x11, "host"), Now(0x33, "third", {9})};
    const auto events = MissedRoomEvents(known, &now);
    ASSERT_EQ(events.size(), 2);
    EXPECT_EQ(events[0].event, 0x1102);
    EXPECT_EQ(events[0].member_id, 0x22);
    EXPECT_EQ(events[0].member_npid, "guest");
    EXPECT_EQ(events[1].event, 0x1101);
    EXPECT_EQ(events[1].member_npid, "third");
    EXPECT_EQ(events[1].member_bin_attrs.size(), 1);
}

TEST_F(RoomCatchUp, AnotherPlayerWithTheSameNumber) {
    now.members[1] = Now(0x22, "third");
    EXPECT_EQ(Kinds(), (std::vector<u32>{0x1102, 0x1101}));
}

TEST_F(RoomCatchUp, OwnerMemberAndRoomData) {
    now.owner_member_id = 0x22;
    now.members[1] = Now(0x22, "guest", {6});
    now.bin_attrs[0].data = {1, 2, 4};
    const auto events = MissedRoomEvents(known, &now);
    ASSERT_EQ(events.size(), 3);
    EXPECT_EQ(events[0].event, 0x1107);
    EXPECT_EQ(events[1].event, 0x1105);
    EXPECT_EQ(events[1].member_id, 0x22);
    EXPECT_EQ(events[1].prev_owner_member_id, 0x11);
    EXPECT_EQ(events[2].event, 0x1106);
    EXPECT_EQ(events[2].bin_attrs.at(0).data, (std::vector<u8>{1, 2, 4}));
}

TEST_F(RoomCatchUp, NotWhatThePlayerDidItself) {
    now.flags = 0x40000000; // closed
    now.members[0] = Now(0x11, "host", {7});
    now.bin_attrs[0] = {.attr_id = 0x57, .update_member_id = 0x11, .data = {9}};
    EXPECT_EQ(Kinds(), (std::vector<u32>{0x1107, 0x1106}));
    known.my_member_id = 0x11;
    EXPECT_TRUE(Kinds().empty());
}

TEST_F(RoomCatchUp, AFullSizeName) {
    known.members[0x22] = Member(0x22, "sixteen_letters_");
    now.members[1] = Now(0x22, "sixteen_letters_");
    EXPECT_TRUE(Kinds().empty());
}
