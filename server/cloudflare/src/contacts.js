import { hmacSha256 } from "./sha256chain.js";
import { u64 } from "./proto.js";
import { ClientFeature } from "./protocol.js";

// What one player is told of another to reach them: the addresses that may lead there and a key that
// only the two of them have. Their emulators try every address at once and seal everything with the
// key, so a player who relays for them can neither read nor change it (the emulator's p2p_links.h).
//
// The keys come from a secret of this server that never leaves it: a pair always has the same one,
// so it does not matter which of the two hears first, or in how many rooms they meet.

const MAX_ADDRESSES = 4;
const LONGEST_ADDRESS = 56;

const u32 = (...values) => {
    const out = new Uint8Array(values.length * 4);
    const view = new DataView(out.buffer);
    values.forEach((v, i) => view.setUint32(i * 4, v >>> 0, true));
    return out;
};
const labelled = (label, bytes) => {
    const head = new TextEncoder().encode(label);
    const out = new Uint8Array(head.length + bytes.length);
    out.set(head);
    out.set(bytes, head.length);
    return out;
};

export function pairKey(secret, a, b) {
    return hmacSha256(secret, labelled("pair", u32(Math.min(a, b), Math.max(a, b))));
}

// A relay knows its key and so tells who has a ticket for it; the emulator computes the same
// (MakeRelayTicket).
export function relayKey(secret, relayUserId) {
    return hmacSha256(secret, labelled("relay", u32(relayUserId)));
}
export function relayTicket(secret, relayUserId, clientUserId, expires) {
    return hmacSha256(relayKey(secret, relayUserId), u32(clientUserId, expires)).subarray(0, 16);
}

const OCTET = "(?:25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)";
const V4 = new RegExp(`^(${OCTET})\\.(${OCTET})\\.(${OCTET})\\.(${OCTET})$`);
export const isDottedIpv4 = (s) => V4.test(s);

const isPort = (s) => /^[1-9]\d{0,4}$/.test(s) && Number(s) <= 0xffff;

function isPrivateIpv4(ip) {
    const [a, b] = ip.split(".").map(Number);
    return a === 10 || (a === 172 && b >= 16 && b < 32) || (a === 192 && b === 168) || (a === 169 && b === 254);
}
export function isPublicIpv4(s) {
    const first = Number(s.split(".")[0]);
    return isDottedIpv4(s) && !isPrivateIpv4(s) && first !== 0 && first !== 127 && first < 224;
}

// The network a connection to this server comes from: a home has one IPv4 address, or the first half
// of its IPv6 ones.
function networkOf(peerAddr) {
    if (!peerAddr.includes(":")) return peerAddr;
    try {
        const [head, tail] = new URL(`http://[${peerAddr}]/`).hostname.slice(1, -1).split("::");
        const groups = head === "" ? [] : head.split(":");
        const last = tail ? tail.split(":") : [];
        while (tail !== undefined && groups.length + last.length < 8) groups.push("0");
        return [...groups, ...last].slice(0, 4).join(":");
    } catch {
        return peerAddr;
    }
}
const atOneHome = (a, b) => a.sigAddr !== "" && a.sigAddr === b.sigAddr && networkOf(a.peerAddr) === networkOf(b.peerAddr);

// A player says at which address a STUN server sees them, and other players write there. Nothing here
// can check a UDP address, but the connection to this server usually comes from the same one. Some
// providers use several for a home, so a different one is no reason to turn the player away: only not
// to send strangers there.
export function seenThere(session) {
    return !isPublicIpv4(session.peerAddr) || session.peerAddr === session.sigAddr;
}

function isIpv6(s) {
    try {
        return new URL(`http://[${s}]/`).hostname.length > 2;
    } catch {
        return false;
    }
}

// Other players' emulators write to these addresses: at home only private ones, outside only the
// address the player gave as theirs, or an IPv6 one of a public kind.
export function homeAddresses(list) {
    return list.slice(0, MAX_ADDRESSES).filter((s) => {
        const [ip, port, more] = s.split(":");
        return more === undefined && isDottedIpv4(ip) && isPrivateIpv4(ip) && isPort(port ?? "");
    });
}
export function publicAddresses(list, seenAt) {
    return list.slice(0, MAX_ADDRESSES).filter((s) => {
        if (s.length > LONGEST_ADDRESS) return false;
        const v6 = /^\[([23][0-9a-f:.]+)\]:(\d+)$/i.exec(s);
        if (v6) return isIpv6(v6[1]) && isPort(v6[2]);
        const [ip, port, more] = s.split(":");
        return more === undefined && ip === seenAt && isPort(port ?? "");
    });
}

export const reachesByLinks = (session) => ((session.features ?? 0) & ClientFeature.Links) !== 0;

// `of` as `to` is told of them, both sessions; null when either has an emulator from before.
export function contact(hub, of, to) {
    if (!reachesByLinks(of) || !reachesByLinks(to)) return null;
    const candidates = of.sigAddr ? [`${of.sigAddr}:${of.sigPort}`] : [];
    candidates.push(...(of.publicAddrs ?? []));
    if (atOneHome(of, to)) candidates.push(...(of.homeAddrs ?? []));
    return {
        accountId: u64(of.userId),
        npid: of.npid,
        key: pairKey(hub.db.linkSecret(), of.userId, to.userId),
        candidates: [...new Set(candidates)],
    };
}
