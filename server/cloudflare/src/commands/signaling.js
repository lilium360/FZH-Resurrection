import { reply } from "../dispatcher.js";
import { sendPeerAddress } from "../matching/events.js";
import { findByNpid } from "../matching/room.js";
import { decodeProto, encodeProto, shadnet } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { getSession, setSession, socketOfNpid } from "../session.js";
import { unixSeconds } from "../clock.js";

// shadNet learns each player's public UDP endpoint from a ping to its own UDP listener and keeps
// it in udpExt[npid]. Workers have no UDP, so the client asks a public STUN server and reports
// the result with SetSignalingAddr. The report is kept on the reporting socket, which is the
// user's only signed-in socket, so it costs no storage write and ends with the connection.

const isDottedIpv4 = (s) => /^(0|[1-9]\d{0,2})(\.(0|[1-9]\d{0,2})){3}$/.test(s) && s.split(".").every((o) => Number(o) <= 255);

export function setSignalingAddr({ hub, ws, session, reader }) {
    const req = decodeProto(shadnet.SetSignalingAddrRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    if (!isDottedIpv4(req.addr) || req.port === 0 || req.port > 0xffff) return reply(ErrorType.InvalidInput);
    session.sigAddr = req.addr;
    session.sigPort = req.port;
    setSession(ws, session);
    // Its rooms have the address it entered them with, or none.
    for (const room of hub.matching.list(session.matching.keyId)) {
        const me = findByNpid(room, session.npid);
        if (!me || (me.addr === req.addr && me.port === req.port)) continue;
        me.addr = req.addr;
        me.port = req.port;
        hub.matching.save(room);
        sendPeerAddress(hub, room, me);
    }
    return reply(ErrorType.NoError);
}

// Players serve the P2P relay from the port they reported. A Worker cannot send UDP to check
// that one answers, so the players do: each tells which of the listed relays answered it. A
// relay somebody else reached lately is listed first, in the same order for everyone, so two
// players that need one find it in both lists; the rest follow in random order to be tried.
const MAX_RELAYS = 8;
const RELAY_CONFIRMED_SECONDS = 120;

export function getRelays({ hub, ws, session, reader }) {
    const req = decodeProto(shadnet.GetRelaysRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    const now = unixSeconds();
    const reached = new Set(req.reachable.slice(0, MAX_RELAYS).map((r) => `${r.addr}:${r.port}`));
    const confirmed = [];
    const untried = [];
    for (const other of hub.connections.getWebSockets()) {
        if (other === ws) continue;
        const s = getSession(other);
        // A relay behind the caller's own address is of no use to it, and its word is no proof.
        if (!s.authenticated || !s.relayServing || !s.sigAddr || s.sigAddr === session.sigAddr) continue;
        if (reached.has(`${s.sigAddr}:${s.sigPort}`)) {
            s.relayConfirmedAt = now;
            setSession(other, s);
        }
        (now - s.relayConfirmedAt < RELAY_CONFIRMED_SECONDS ? confirmed : untried).push(s);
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
    const relays = [...confirmed, ...untried].slice(0, MAX_RELAYS).map((s) => ({ addr: s.sigAddr, port: s.sigPort }));
    return reply(ErrorType.NoError, encodeProto(shadnet.GetRelaysReply, { relays }));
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
    if (!target || target.addr === "") return reply(ErrorType.NotFound);
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.RequestSignalingInfosReply, {
            targetNpid,
            targetIp: target.addr,
            targetPort: target.port,
            targetMemberId: member ? member.memberId : 0,
        }),
    );
}
