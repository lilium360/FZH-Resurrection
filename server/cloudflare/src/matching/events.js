import { buildNotification } from "../framing.js";
import { deliver, notifyNpid } from "../notify.js";
import { encodeProto, shadnet, u64 } from "../proto.js";
import { Notification } from "../protocol.js";
import { onlineSockets } from "../session.js";
import { memberData } from "./build.js";

// ClientSession::NotifyRoomMembers.
export function notifyRoomMembers(hub, room, type, payload, excludeNpid = null) {
    const online = onlineSockets(hub.ctx);
    const packet = buildNotification(type, payload);
    for (const m of room.members.values()) {
        if (m.npid === excludeNpid) continue;
        const ws = online.get(m.npid);
        if (ws) deliver(hub, ws, packet);
    }
}

// SendRoomMemberEvent. The ctx_id is the sending session's, not the recipient's.
export function sendRoomMemberEvent(hub, ctxId, room, event, cause, member, excludeNpid = null) {
    const payload = encodeProto(shadnet.NotifyRoomEvent, {
        ctxId,
        roomId: u64(room.roomId),
        event,
        eventCause: cause,
        member: memberData(member),
    });
    notifyRoomMembers(hub, room, Notification.RoomEvent, payload, excludeNpid);
}

// SendRoomEventToTarget.
export function sendRoomEventToTarget(hub, ctxId, roomId, event, cause, errorCode, npid) {
    const payload = encodeProto(shadnet.NotifyRoomEvent, {
        ctxId,
        roomId: u64(roomId),
        event,
        eventCause: cause,
        errorCode,
    });
    notifyNpid(hub, npid, Notification.RoomEvent, payload);
}
