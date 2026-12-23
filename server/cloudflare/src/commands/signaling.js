import { unixSeconds } from "../clock.js";
import { contact, homeAddresses, isPublicIpv4, publicAddresses, reachesByLinks, relayKey, relayTicket, seenThere } from "../contacts.js";
import { reply } from "../dispatcher.js";
import { buildNotification } from "../framing.js";
import { sendContact, sendContactToRoom } from "../matching/events.js";
import { findByNpid } from "../matching/room.js";
import { deliver, notifyUser } from "../notify.js";
import { decodeProto, encodeProto, shadnet, u64 } from "../proto.js";
import { ErrorType, Notification } from "../protocol.js";
import { getSession, setSession, socketOfNpid, socketsOfUser } from "../session.js";

// shadNet learns each player's public UDP endpoint from a ping to its own UDP listener and keeps
// it in udpExt[npid]. Workers have no UDP, so the client asks a public STUN server and reports
// the result with SetSignalingAddr. The report is kept on the reporting socket, which is the
// user's only signed-in socket, so it costs no storage write and ends with the connection.

export function setSignalingAddr({ hub, ws, session, reader }) {
    const req = decodeProto(shadnet.SetSignalingAddrRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    if (!isPublicIpv4(req.addr) || req.port === 0 || req.port > 0xffff) return reply(ErrorType.InvalidInput);
    const where = (s) => JSON.stringify([s.sigAddr, s.sigPort, s.homeAddrs, s.publicAddrs]);
    const before = where(session);
    session.sigAddr = req.addr;
    session.sigPort = req.port;
    session.homeAddrs = homeAddresses(req.homeAddrs);
    session.publicAddrs = publicAddresses(req.publicAddrs, req.addr);
    session.natType = req.natType <= 3 ? req.natType : 0;
    setSession(ws, session);
    // Its rooms have the address it entered them with, or none.
    for (const room of hub.matching.list(session.matching.keyId)) {
        const me = findByNpid(room, session.npid);
        if (!me) continue;
        if (me.addr !== req.addr || me.port !== req.port || me.natType !== session.natType) {
            Object.assign(me, { addr: req.addr, port: req.port, natType: session.natType });
            hub.matching.save(room);
        }
        if (where(session) !== before) sendContactToRoom(hub, room, session);
    }
    return reply(ErrorType.NoError);
}

// Players serve the P2P relay from the port they reported. A Worker cannot send UDP to check
// that one answers, so the players do: each tells which of the listed relays answered it. A
// relay somebody else reached lately is listed first, in the same order for everyone, so two
// players that need one find it in both lists; the rest follow in random order to be tried.
const MAX_RELAYS = 8;
const RELAY_CONFIRMED_SECONDS = 120;
const TICKET_SECONDS = 24 * 3600; // long, for PCs whose clock is wrong
const STRICT_NAT = 3; // each player sees it at another port: nobody finds a relay behind it

export function getRelays({ hub, ws, session, reader }) {
    const req = decodeProto(shadnet.GetRelaysRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const now = unixSeconds();
    const reached = new Set(req.reachable.slice(0, MAX_RELAYS).map((r) => `${r.addr}:${r.port}`));
    const confirmed = [];
    const untried = [];
    const sockets = new Map();
    for (const other of hub.connections.getWebSockets()) {
        if (other === ws) continue;
        const s = getSession(other);
        // A relay behind the caller's own address is of no use to it, and its word is no proof.
        if (!s.authenticated || !s.relayServing || !s.sigAddr || s.sigAddr === session.sigAddr) continue;
        if (reachesByLinks(s) !== reachesByLinks(session) || s.natType === STRICT_NAT || !seenThere(s)) continue;
        if (reached.has(`${s.sigAddr}:${s.sigPort}`)) {
            s.relayConfirmedAt = now;
            setSession(other, s);
        }
        (now - s.relayConfirmedAt < RELAY_CONFIRMED_SECONDS ? confirmed : untried).push(s);
        sockets.set(s.npid, other);
    }
    if (session.relayServing !== req.serving) {
        session.relayServing = req.serving;
        session.relayConfirmedAt = 0;
        setSession(ws, session);
    }
    confirmed.sort((a, b) => (a.npid < b.npid ? -1 : 1));
    for (let i = untried.length - 1; i > 0; i--) {
        const j = Math.floor(Math.random() * (i + 1));
        [untried[i], untried[j]] = [untried[j], untried[i]];
    }
    const listed = [...confirmed, ...untried].slice(0, MAX_RELAYS);
    if (!reachesByLinks(session)) {
        return reply(ErrorType.NoError, encodeProto(shadnet.GetRelaysReply, { relays: listed.map((s) => ({ addr: s.sigAddr, port: s.sigPort })) }));
    }
    const secret = hub.db.linkSecret();
    const expires = now + TICKET_SECONDS;
    const relays = listed.map((s) => ({
        addr: s.sigAddr,
        port: s.sigPort,
        accountId: u64(s.userId),
        expires,
        ticket: relayTicket(secret, s.userId, session.userId, expires),
    }));
    // A home router lets in only who was written to first: one that has not answered is asked to.
    if (session.sigAddr) {
        const knock = encodeProto(shadnet.NotifyRelayClient, { addr: session.sigAddr, port: session.sigPort });
        for (const s of listed) {
            if (!reached.has(`${s.sigAddr}:${s.sigPort}`)) deliver(hub, sockets.get(s.npid), buildNotification(Notification.RelayClient, knock));
        }
    }
    return reply(ErrorType.NoError, encodeProto(shadnet.GetRelaysReply, { relays, relayKey: req.serving ? relayKey(secret, session.userId) : undefined }));
}

// Nothing leads from the caller to a player who is in a room with them: the hosted relay is the last
// resort of the two (hostedrooms.js). Opening a room there takes a moment, so the answer comes later.
export function askHostedRoom({ hub, session, reader }) {
    const req = decodeProto(shadnet.AskHostedRoomRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    if (!hub.hostedRooms.available || !hub.flags.all().hostedRelay) return reply(ErrorType.NotFound);
    const id = Number(req.accountId);
    const together = () => {
        const [other] = socketsOfUser(hub.connections, id);
        const s = other && !hub.connections.isAway(other) && getSession(other);
        const meets = s && id !== session.userId && hub.matching.list(s.matching.keyId).some((room) => findByNpid(room, s.npid) && findByNpid(room, session.npid));
        return meets && reachesByLinks(s) && reachesByLinks(session) ? { ws: other, session: s } : null;
    };
    const other = together();
    if (!other) return reply(ErrorType.NotFound);
    const opened = hub.hostedRooms.open(session.userId, id, req.lastRoom, [session.place, other.session.place]).then((room) => {
        if (!room || !together()) return;
        const [host, client] = [Math.min(session.userId, id), Math.max(session.userId, id)];
        for (const [me, peer, secret] of [[host, client, room.secrets[0]], [client, host, room.secrets[1]]]) {
            const told = encodeProto(shadnet.NotifyHostedRoom, { accountId: u64(peer), relay: room.relay, port: room.port, room: room.name, secret, isHost: me === host });
            notifyUser(hub, me, Notification.HostedRoom, told);
        }
    });
    hub.ctx.waitUntil(opened);
    return reply(ErrorType.NoError);
}

// udpExt[npid]: the endpoint `npid` reported, if it is signed in and reported one.
function reportedAddr(hub, npid) {
    const ws = socketOfNpid(hub.connections, npid);
    const s = ws ? getSession(ws) : null;
    return s?.sigAddr ? { addr: s.sigAddr, port: s.sigPort } : null;
}

// The reported endpoint first, else the address stored with the target's room membership.
// Rooms are searched in creation order (shadNet walks a QHash).
export function requestSignalingInfos({ hub, session, reader }) {
    const req = decodeProto(shadnet.RequestSignalingInfosRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const targetNpid = req.targetNpid;
    let member = null;
    for (const room of hub.matching.list(session.matching.keyId)) {
        member = findByNpid(room, targetNpid);
        if (member) break;
    }
    const target = reportedAddr(hub, targetNpid) ?? (member ? { addr: member.addr, port: member.port } : null);
    const ws = socketOfNpid(hub.connections, targetNpid);
    const told = ws ? contact(hub, getSession(ws), session) : null;
    if (told) sendContact(hub, session, ws); // they are looked for: they have to know by whom
    if (!told && (!target || target.addr === "")) return reply(ErrorType.NotFound);
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.RequestSignalingInfosReply, {
            targetNpid,
            targetIp: target?.addr ?? "",
            targetPort: target?.port ?? 0,
            targetMemberId: member ? member.memberId : 0,
            contact: told ?? undefined,
        }),
    );
}
