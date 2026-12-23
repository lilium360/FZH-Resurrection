import { buildNotification } from "../framing.js";
import { contact } from "../contacts.js";
import { deliver } from "../notify.js";
import { encodeProto, shadnet, u64 } from "../proto.js";
import { ClientFeature, Notification } from "../protocol.js";
import { getSession, onlineSockets, socketOfNpid } from "../session.js";
import { memberData } from "./build.js";
import { RoomEvent } from "./room.js";

// A client looks its matching context up by the ctxId of a notification and drops the one that
// names a context it does not have. shadNet writes the sender's; here each recipient gets its own.
// One that has not started a context since it signed in again may still have its old one, whose
// number the server no longer knows: it gets the sender's, which is the same in practice.
const contextOf = (ws, senderCtxId) => getSession(ws).matching?.ctxId || senderCtxId;

// ClientSession::NotifyRoomMembers. `message` is a `proto` message without its ctxId.
// `onlyLifecycle` limits it to the members whose client handles the RoomDestroyed and
// RoomOwnerChanged events.
export function notifyRoomMembers(hub, room, type, proto, senderCtxId, message, { excludeNpid = null, onlyLifecycle = false } = {}) {
    const online = onlineSockets(hub.connections);
    const packets = new Map();
    for (const m of room.members.values()) {
        if (m.npid === excludeNpid) continue;
        const ws = online.get(m.npid);
        if (!ws || (onlyLifecycle && !handlesLifecycle(ws))) continue;
        const ctxId = contextOf(ws, senderCtxId);
        if (!packets.has(ctxId)) packets.set(ctxId, buildNotification(type, encodeProto(proto, { ...message, ctxId })));
        deliver(hub, ws, packets.get(ctxId));
    }
}

// The same to one user, if online.
export function notifyMatching(hub, npid, type, proto, senderCtxId, message) {
    const ws = socketOfNpid(hub.connections, npid);
    if (ws) deliver(hub, ws, buildNotification(type, encodeProto(proto, { ...message, ctxId: contextOf(ws, senderCtxId) })));
}

const handlesLifecycle = (ws) => ((getSession(ws).features ?? 0) & ClientFeature.RoomLifecycleEvents) !== 0;

// True when every member of `room` but `excludeNpid` is online with a client that handles the
// RoomDestroyed and RoomOwnerChanged events.
export function allHandleLifecycle(hub, room, excludeNpid) {
    const online = onlineSockets(hub.connections);
    for (const m of room.members.values()) {
        if (m.npid === excludeNpid) continue;
        const ws = online.get(m.npid);
        if (!ws || !handlesLifecycle(ws)) return false;
    }
    return true;
}

// RoomDestroyed to the members still listed in the ended room.
export function sendRoomDestroyed(hub, ctxId, room, cause) {
    notifyRoomMembers(hub, room, Notification.RoomEvent, shadnet.NotifyRoomEvent, ctxId, {
        roomId: u64(room.roomId),
        event: RoomEvent.RoomDestroyed,
        eventCause: cause,
    });
}

export function sendRoomOwnerChanged(hub, ctxId, room, cause, prevOwnerMemberId) {
    const message = {
        roomId: u64(room.roomId),
        event: RoomEvent.RoomOwnerChanged,
        eventCause: cause,
        member: memberData(room.members.get(room.ownerMemberId)),
        prevOwnerMemberId,
    };
    notifyRoomMembers(hub, room, Notification.RoomEvent, shadnet.NotifyRoomEvent, ctxId, message, { onlyLifecycle: true });
}

// SendRoomMemberEvent. `ctxId` is the sending session's (see contextOf).
export function sendRoomMemberEvent(hub, ctxId, room, event, cause, member, excludeNpid = null) {
    const message = { roomId: u64(room.roomId), event, eventCause: cause, member: memberData(member) };
    notifyRoomMembers(hub, room, Notification.RoomEvent, shadnet.NotifyRoomEvent, ctxId, message, { excludeNpid });
}

// How to reach `of`, a session, to one player.
export function sendContact(hub, of, ws) {
    const told = contact(hub, of, getSession(ws));
    if (told) deliver(hub, ws, buildNotification(Notification.PeerAddress, encodeProto(shadnet.NotifyPeerAddress, { contact: told })));
}

// The same to the other members of a room.
export function sendContactToRoom(hub, room, of) {
    const online = onlineSockets(hub.connections);
    for (const m of room.members.values()) {
        const ws = m.npid === of.npid ? null : online.get(m.npid);
        if (ws) sendContact(hub, of, ws);
    }
}

// How `to`, a session, reaches the other members of a room.
export function contactsIn(hub, room, to) {
    const online = onlineSockets(hub.connections);
    return [...room.members.values()]
        .filter((m) => m.npid !== to.npid && online.has(m.npid))
        .map((m) => contact(hub, getSession(online.get(m.npid)), to))
        .filter(Boolean);
}

// SendRoomEventToTarget.
export function sendRoomEventToTarget(hub, ctxId, roomId, event, cause, errorCode, npid) {
    const message = { roomId: u64(roomId), event, eventCause: cause, errorCode };
    notifyMatching(hub, npid, Notification.RoomEvent, shadnet.NotifyRoomEvent, ctxId, message);
}
