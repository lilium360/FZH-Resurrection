import { u64 } from "../proto.js";
import { MEMBER_FLAG_OWNER, PLATFORM, joinedSlotMask, slotCounts, sortedMembers } from "./room.js";

// Proto builders of cmd_matching.cpp. Empty byte fields are kept as Uint8Array so protobufjs
// encodes them.

function roomGroup(g) {
    return {
        groupId: g.groupId,
        hasPasswd: g.withPassword,
        hasLabel: g.label !== null,
        label: g.label ?? new Uint8Array(0),
        slotCount: g.slotNum,
        numMembers: g.numMembers,
    };
}

export function roomDataInternal(room) {
    const counts = slotCounts(room);
    return {
        ...counts,
        maxSlot: room.maxSlot,
        serverId: room.serverId,
        worldId: room.worldId,
        lobbyId: room.lobbyId,
        roomId: u64(room.roomId),
        passwdSlotMask: u64(room.passwdSlotMask),
        // A uint32 in this message: the C++ setter truncates the 64-bit mask.
        joinedSlotMask: Number(joinedSlotMask(room) & 0xffffffffn),
        groups: room.groups.map(roomGroup),
        flags: room.flagAttr,
        binAttrsInternal: room.internalBin
            .map((slot, i) =>
                slot && {
                    attrId: 0x57 + i,
                    data: slot.data,
                    updateDate: u64(slot.updateDate),
                    updateMemberId: slot.updateMemberId,
                },
            )
            .filter(Boolean),
    };
}

// BuildRoomMemberData. `member` may be the bare { memberId, npid } shadNet sends for a leaver,
// whose other fields keep RoomMember's defaults.
export function memberData(member) {
    const flagAttr = member.flagAttr ?? 0;
    return {
        npid: member.npid,
        memberId: member.memberId,
        teamId: member.teamId ?? 0,
        isOwner: (flagAttr & MEMBER_FLAG_OWNER) !== 0,
        joinDate: u64(member.joinDate ?? 0),
        natType: member.natType ?? 0,
        flagAttr,
        addr: member.addr ?? "",
        port: member.port ?? 0,
        groupId: member.groupId ?? 0,
        accountId: u64(member.userId ?? 0),
        platform: PLATFORM,
        binAttrsInternal: member.binAttr
            ? [{ attrId: member.binAttr.attrId, data: member.binAttr.data, updateDate: u64(member.binAttr.updateDate) }]
            : [],
    };
}

export function createJoinResponse(room, me, contacts = []) {
    return {
        roomData: roomDataInternal(room),
        members: sortedMembers(room).map(memberData),
        meMemberId: me.memberId,
        ownerMemberId: room.ownerMemberId,
        contacts,
    };
}

const wanted = (attrIds, attrId) => attrIds.length === 0 || attrIds.includes(attrId);

export function roomDataExternal(room, attrIds = []) {
    const counts = slotCounts(room);
    const out = {
        maxSlot: room.maxSlot,
        curMembers: room.members.size,
        flags: room.flagAttr,
        serverId: room.serverId,
        worldId: room.worldId,
        lobbyId: u64(room.lobbyId),
        roomId: u64(room.roomId),
        passwdSlotMask: u64(room.passwdSlotMask),
        joinedSlotMask: u64(joinedSlotMask(room)),
        ...counts,
        groups: room.groups.map(roomGroup),
        externalSearchIntAttrs: [],
        externalSearchBinAttrs: [],
        externalBinAttrs: [],
    };
    room.searchInt.forEach((value, i) => {
        if (value !== null && wanted(attrIds, 0x4c + i)) {
            out.externalSearchIntAttrs.push({ attrId: 0x4c + i, attrValue: value });
        }
    });
    if (room.searchBin !== null && wanted(attrIds, 0x54)) {
        out.externalSearchBinAttrs.push({ attrId: 0x54, data: room.searchBin });
    }
    room.externalBin.forEach((data, i) => {
        if (data !== null && wanted(attrIds, 0x55 + i)) {
            out.externalBinAttrs.push({ attrId: 0x55 + i, data });
        }
    });
    const owner = room.members.get(room.ownerMemberId);
    if (owner) {
        out.ownerNpid = owner.npid;
        out.ownerAccountId = u64(owner.userId);
        out.ownerPlatform = PLATFORM;
    }
    return out;
}
