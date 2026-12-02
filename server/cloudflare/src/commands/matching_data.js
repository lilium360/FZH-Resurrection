import { reply } from "../dispatcher.js";
import { memberData } from "../matching/build.js";
import { notifyRoomMembers } from "../matching/events.js";
import { Attr, EventCause, MEMBER_FLAG_OWNER, PLATFORM, RoomEvent, RoomFlag, findByNpid } from "../matching/room.js";
import { notifyNpid } from "../notify.js";
import { big, decodeProto, encodeProto, shadnet, u64 } from "../proto.js";
import { ErrorType, Notification } from "../protocol.js";
import { timestampUsec } from "./matching.js";

// Commands that change room data, and room messages. Like shadNet, none of them checks that
// the caller owns the room or the member it changes.

const CastType = Object.freeze({ Broadcast: 1, Unicast: 2, Multicast: 3 });
const ROOM_MSG_EVENT_MESSAGE = 0x2102;

export function setRoomDataInternal({ hub, session, reader }) {
    const req = decodeProto(shadnet.SetRoomDataInternalRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const room = hub.matching.get(session.matching.keyId, big(req.roomId));
    if (!room) return reply(ErrorType.RoomMissing);

    const effFilter = (req.flagFilter & ~RoomFlag.Full) >>> 0;
    room.flagAttr = ((room.flagAttr & ~effFilter) | (req.flagAttr & effFilter)) >>> 0;
    if (req.hasPasswdMask) room.passwdSlotMask = big(req.passwdSlotMask);

    const setterId = findByNpid(room, session.npid)?.memberId ?? 0;
    const now = timestampUsec();
    const updated = [];
    for (const a of req.binAttrs) {
        const attrId = a.attrId & 0xffff;
        if (attrId !== Attr.IntBin1 && attrId !== Attr.IntBin2) continue;
        const slot = { data: new Uint8Array(a.data), updateDate: now, updateMemberId: setterId };
        room.internalBin[attrId - Attr.IntBin1] = slot;
        updated.push({ attrId, data: slot.data, updateDate: u64(now), updateMemberId: setterId });
    }
    hub.matching.save(room);

    const event = {
        ctxId: session.matching.ctxId,
        roomId: u64(room.roomId),
        event: RoomEvent.UpdatedRoomDataInternal,
        eventCause: EventCause.ServerOperation,
        flags: room.flagAttr,
        binAttrs: updated,
    };
    if (req.hasPasswdMask) {
        event.hasPasswdMask = true;
        event.passwdSlotMask = req.passwdSlotMask;
    }
    notifyRoomMembers(hub, room, Notification.RoomEvent, encodeProto(shadnet.NotifyRoomEvent, event), session.npid);
    return reply(ErrorType.NoError, encodeProto(shadnet.SetRoomDataInternalReply, { roomId: req.roomId }));
}

export function setRoomMemberDataInternal({ hub, session, reader }) {
    const req = decodeProto(shadnet.SetRoomMemberDataInternalRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const room = hub.matching.get(session.matching.keyId, big(req.roomId));
    if (!room) return reply(ErrorType.RoomMissing);
    const member = room.members.get(req.memberId & 0xffff);
    if (!member) return reply(ErrorType.RoomMissing);

    member.teamId = req.teamId & 0xff;
    const effFilter = (req.flagFilter & ~MEMBER_FLAG_OWNER) >>> 0;
    member.flagAttr = ((member.flagAttr & ~effFilter) | (req.flagAttr & effFilter)) >>> 0;
    const now = timestampUsec();
    for (const a of req.binAttrs) {
        if (a.attrId !== Attr.MemberBin1) continue;
        member.binAttr = { attrId: Attr.MemberBin1, data: new Uint8Array(a.data), updateDate: now };
    }
    hub.matching.save(room);

    const event = encodeProto(shadnet.NotifyRoomEvent, {
        ctxId: session.matching.ctxId,
        roomId: u64(room.roomId),
        event: RoomEvent.UpdatedRoomMemberDataInternal,
        eventCause: EventCause.ServerOperation,
        member: memberData(member),
    });
    notifyRoomMembers(hub, room, Notification.RoomEvent, event, session.npid);
    return reply(ErrorType.NoError, encodeProto(shadnet.SetRoomMemberDataInternalReply, { roomId: req.roomId }));
}

export function setRoomDataExternal({ hub, session, reader }) {
    const req = decodeProto(shadnet.SetRoomDataExternalRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const room = hub.matching.get(session.matching.keyId, big(req.roomId));
    if (!room) return reply(ErrorType.RoomMissing);

    for (const a of req.searchIntAttrs) {
        const attrId = a.attrId & 0xffff;
        if (attrId < Attr.SearchInt1 || attrId > Attr.SearchInt8) continue;
        room.searchInt[attrId - Attr.SearchInt1] = a.attrValue;
    }
    for (const a of req.searchBinAttrs) {
        if ((a.attrId & 0xffff) === Attr.SearchBin1) room.searchBin = new Uint8Array(a.data);
    }
    for (const a of req.extBinAttrs) {
        const attrId = a.attrId & 0xffff;
        if (attrId === Attr.ExtBin1 || attrId === Attr.ExtBin2) room.externalBin[attrId - Attr.ExtBin1] = new Uint8Array(a.data);
    }
    hub.matching.save(room);
    return reply(ErrorType.NoError, encodeProto(shadnet.SetRoomDataExternalReply, { roomId: req.roomId }));
}

export function sendRoomMessage({ hub, session, reader }) {
    const req = decodeProto(shadnet.SendRoomMessageRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const castType = req.castType & 0xff;
    const room = hub.matching.get(session.matching.keyId, big(req.roomId));
    if (!room) return reply(ErrorType.RoomMissing);
    const src = findByNpid(room, session.npid);
    if (!src) return reply(ErrorType.RoomMissing);

    const targets = [];
    const addTarget = (m) => {
        if (m && m.npid !== session.npid) targets.push(m);
    };
    if (castType === CastType.Unicast) {
        if (req.dstMemberIds.length === 0) return reply(ErrorType.InvalidInput);
        addTarget(room.members.get(req.dstMemberIds[0] & 0xffff));
    } else if (castType === CastType.Multicast) {
        for (const id of req.dstMemberIds) addTarget(room.members.get(id & 0xffff));
    } else if (castType === CastType.Broadcast) {
        // shadNet walks a QHash, whose order is unspecified; members go in member-id order here.
        [...room.members.values()].sort((a, b) => a.memberId - b.memberId).forEach(addTarget);
    } else {
        return reply(ErrorType.InvalidInput);
    }
    if (targets.length === 0 && castType !== CastType.Broadcast) return reply(ErrorType.NotFound);

    const payload = encodeProto(shadnet.NotifyRoomMessage, {
        ctxId: session.matching.ctxId,
        roomId: u64(room.roomId),
        srcMemberId: src.memberId,
        event: ROOM_MSG_EVENT_MESSAGE,
        castType,
        srcNpid: src.npid,
        srcAccountId: u64(src.userId),
        srcPlatform: PLATFORM,
        msg: req.msg,
        dstMemberIds: targets.map((m) => m.memberId),
    });
    for (const m of targets) notifyNpid(hub, m.npid, Notification.RoomMessage, payload);
    return reply(ErrorType.NoError, encodeProto(shadnet.SendRoomMessageReply, { roomId: req.roomId }));
}
