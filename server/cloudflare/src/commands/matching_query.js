import { reply } from "../dispatcher.js";
import { roomDataExternal } from "../matching/build.js";
import { Attr, PLATFORM, RoomFlag, findByNpid, sortedMembers } from "../matching/room.js";
import { big, decodeProto, encodeProto, shadnet, u64 } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { worldsOf } from "../worlds.js";

// Read-mostly matching commands: worlds, search, external room and member data, user info.

const sameBytes = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

function matchIntFilter(op, roomValue, filterValue) {
    switch (op) {
        case 1: return roomValue === filterValue;
        case 2: return roomValue !== filterValue;
        case 3: return roomValue < filterValue;
        case 4: return roomValue <= filterValue;
        case 5: return roomValue > filterValue;
        case 6: return roomValue >= filterValue;
        default: return false;
    }
}

// RoomMatchesFilters. NAT_TYPE_RESTRICTION is ignored in the flag comparison, as in shadNet.
function roomMatches(room, req) {
    if (room.flagAttr & RoomFlag.Hidden) return false;
    const flagFilter = (req.flagFilter & ~RoomFlag.NatTypeRestriction) >>> 0;
    const flagAttr = (req.flagAttr & ~RoomFlag.NatTypeRestriction) >>> 0;
    if (((room.flagAttr & flagFilter) >>> 0) !== flagAttr) return false;

    for (const f of req.intFilters) {
        const id = f.attrId & 0xffff;
        if (id === 0) continue;
        if (id < Attr.SearchInt1 || id > Attr.SearchInt8) return false;
        if (!matchIntFilter(f.op, room.searchInt[id - Attr.SearchInt1] ?? 0, f.attrValue)) return false;
    }
    for (const f of req.binFilters) {
        if (f.attrId === 0) continue;
        if ((f.attrId & 0xffff) !== Attr.SearchBin1) return false;
        const eq = sameBytes(room.searchBin ?? new Uint8Array(0), f.data);
        if ((f.op === 1 && !eq) || (f.op === 2 && eq)) return false;
    }
    return true;
}

export function searchRoom({ hub, session, reader }) {
    const req = decodeProto(shadnet.SearchRoomRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const worldId = req.worldId;
    const lobbyId = big(req.lobbyId);
    const rangeStart = Math.max(req.rangeFilterStart, 1);
    let rangeMax = req.rangeFilterMax;
    if (rangeMax === 0 || rangeMax > 20) rangeMax = 20;
    const attrIds = req.attrIds.map((id) => id & 0xffff);

    // A room is indexed under its world, or under its lobby when its world is 0.
    let candidates = [];
    if (worldId !== 0) {
        candidates = hub.matching.list(session.matching.keyId).filter((r) => r.worldId === worldId);
    } else if (lobbyId !== 0n) {
        candidates = hub.matching
            .list(session.matching.keyId)
            .filter((r) => r.worldId === 0 && BigInt(r.lobbyId) === lobbyId);
    }
    // A host that dropped a moment ago keeps the room, but nobody new can reach it before it is back.
    const present = (r) => !hub.connections.away.has(r.members.get(r.ownerMemberId)?.userId);
    const matches = candidates.filter((r) => roomMatches(r, req) && present(r));
    const rooms = matches.slice(rangeStart - 1, rangeStart - 1 + rangeMax).map((r) => roomDataExternal(r, attrIds));
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.SearchRoomReply, {
            rooms,
            rangeStart,
            rangeTotal: matches.length,
            rangeResult: rooms.length,
        }),
    );
}

export function getWorldInfoList({ hub, session, reader }) {
    const req = decodeProto(shadnet.GetWorldInfoListRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const serverId = req.serverId & 0xffff;
    const keyId = session.matching.keyId;
    const rooms = hub.matching.list(keyId);
    const count = (worldId) => {
        const inWorld = rooms.filter((r) => r.worldId === worldId);
        return { roomsNum: inWorld.length, roomMembersNum: inWorld.reduce((n, r) => n + r.members.size, 0) };
    };

    const configs = worldsOf(hub.matching.keyName(keyId), hub.worlds);
    let worlds;
    if (configs.length > 0) {
        worlds = configs
            .filter((wc) => serverId === 0 || wc.serverId === serverId)
            .map((wc) => ({
                worldId: wc.worldId,
                lobbiesNum: wc.lobbies,
                maxLobbyMembers: wc.maxLobbyMembers,
                lobbyMembersNum: 0,
                ...count(wc.worldId),
            }));
    } else {
        const worldIds = hub.matching.seenWorlds(keyId);
        if (worldIds.length === 0) worldIds.push(1);
        worlds = worldIds.map((worldId) => ({
            worldId,
            lobbiesNum: 0,
            maxLobbyMembers: 0,
            lobbyMembersNum: 0,
            ...count(worldId),
        }));
    }
    return reply(ErrorType.NoError, encodeProto(shadnet.GetWorldInfoListReply, { worlds }));
}

export function getRoomDataExternalList({ hub, session, reader }) {
    const req = decodeProto(shadnet.GetRoomDataExternalListRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const attrIds = req.attrIds.map((id) => id & 0xffff);
    const rooms = req.roomIds
        .map((id) => hub.matching.get(session.matching.keyId, big(id)))
        .filter(Boolean)
        .map((r) => roomDataExternal(r, attrIds));
    return reply(ErrorType.NoError, encodeProto(shadnet.GetRoomDataExternalListReply, { rooms }));
}

export function getRoomMemberDataExternalList({ hub, session, reader }) {
    const req = decodeProto(shadnet.GetRoomMemberDataExternalListRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const room = hub.matching.get(session.matching.keyId, big(req.roomId));
    if (!room) return reply(ErrorType.NotFound);
    const members = sortedMembers(room).map((m) => ({
        npid: m.npid,
        memberId: m.memberId,
        accountId: u64(m.userId),
        platform: PLATFORM,
        joinDate: u64(m.joinDate),
        role: m.memberId === room.ownerMemberId ? 2 : 1,
    }));
    return reply(ErrorType.NoError, encodeProto(shadnet.GetRoomMemberDataExternalListReply, { members }));
}

// Looks in the session's current room, then in the user info set with SetUserInfo.
export function getUserInfoList({ hub, session, reader }) {
    const req = decodeProto(shadnet.GetUserInfoListRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const keyId = session.matching.keyId;
    const room = hub.matching.get(keyId, session.matching.roomId);
    const attrIds = req.attrIds.map((id) => id & 0xffff);
    const users = req.npids.map((npid) => {
        const user = { npid, accountId: 0, platform: 0, userBinAttrs: [] };
        const member = room ? findByNpid(room, npid) : null;
        if (member) {
            user.accountId = member.userId;
            user.platform = PLATFORM;
        }
        const info = hub.matching.getUserInfo(keyId, npid);
        if (info) {
            if (user.accountId === 0 && npid === session.npid) {
                user.accountId = session.userId;
                user.platform = PLATFORM;
            }
            for (const slot of info) {
                if (attrIds.length === 0 || attrIds.includes(slot.attrId)) user.userBinAttrs.push(slot);
            }
        }
        user.accountId = u64(user.accountId);
        return user;
    });
    return reply(ErrorType.NoError, encodeProto(shadnet.GetUserInfoListReply, { users }));
}

export function setUserInfo({ hub, session, reader }) {
    const req = decodeProto(shadnet.SetUserInfoRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const attrs = req.userBinAttrs.map((a) => ({ attrId: a.attrId & 0xffff, data: new Uint8Array(a.data) }));
    hub.matching.setUserInfo(session.matching.keyId, session.npid, attrs);
    return reply(ErrorType.NoError, encodeProto(shadnet.SetUserInfoReply, {}));
}
