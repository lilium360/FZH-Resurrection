import { reply } from "../dispatcher.js";
import { findByNpid } from "../matching/room.js";
import { decodeProto, encodeProto, shadnet } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { getSession, setSession, socketOfNpid } from "../session.js";

// shadNet learns each player's public UDP endpoint from a ping to its own UDP listener and keeps
// it in udpExt[npid]. Workers have no UDP, so the client asks a public STUN server and reports
// the result with SetSignalingAddr. The report is kept on the reporting socket, which is the
// user's only signed-in socket, so it costs no storage write and ends with the connection.

const isDottedIpv4 = (s) => /^(0|[1-9]\d{0,2})(\.(0|[1-9]\d{0,2})){3}$/.test(s) && s.split(".").every((o) => Number(o) <= 255);

export function setSignalingAddr({ ws, session, reader }) {
    const req = decodeProto(shadnet.SetSignalingAddrRequest, reader);
    if (!req) return reply(ErrorType.Malformed);
    if (!isDottedIpv4(req.addr) || req.port === 0 || req.port > 0xffff) return reply(ErrorType.InvalidInput);
    session.sigAddr = req.addr;
    session.sigPort = req.port;
    setSession(ws, session);
    return reply(ErrorType.NoError);
}

// udpExt[npid]: the endpoint `npid` reported, if it is signed in and reported one.
function reportedAddr(hub, npid) {
    const ws = socketOfNpid(hub.ctx, npid);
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
