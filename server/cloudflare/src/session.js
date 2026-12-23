import { unixSeconds } from "./clock.js";

// Per-socket state lives in the WebSocket attachment so it survives hibernation. Attachments are
// limited to 2 KiB, so only small, bounded values are kept here: the matching key is stored as a
// numeric id (see MatchingStore.keyId) because the title id it comes from is client-supplied.

// ClientSession's MatchingSessionState defaults. World and lobby are u16 there, so a room's ids
// are truncated when they are copied into the session.
export function freshMatching(keyId) {
    return { ctxId: 0, initialized: false, keyId, serverId: 1, worldId: 1, lobbyId: 0, roomId: 0 };
}

export function getSession(ws) {
    return ws.deserializeAttachment() ?? { authenticated: false, peerAddr: "" };
}

export function setSession(ws, session) {
    ws.serializeAttachment(session);
}

// `peerAddr` is the CF-Connecting-IP header captured when the socket was accepted.
export function signedOutSession(peerAddr, place = null) {
    return { authenticated: false, peerAddr, place };
}

// The title id and name a client reports at login are client-supplied and unbounded; one longer
// than this is not kept, so the attachment stays within its limit.
const MAX_TITLE_FIELD = 128;
const boundedTitle = (s) => (s.length <= MAX_TITLE_FIELD ? s : "");

// `features` holds the ClientFeature bits of the login request.
// `comId` is the communication id of the last score, TUS, TSS or trophy command (shadNet's
// usageClientGame), "" until one arrives. `started` is the sign-in time for the session log.
export function signedInSession(account, appearOffline, peerAddr, matching, { titleId = "", titleName = "", features = 0, version = "" } = {}) {
    return {
        authenticated: true,
        userId: account.userId,
        npid: account.username,
        admin: account.admin,
        statAgent: account.statAgent,
        appearOffline: Boolean(appearOffline),
        peerAddr,
        sigAddr: "",
        sigPort: 0,
        homeAddrs: [],
        publicAddrs: [],
        natType: 0,
        relayServing: false,
        relayConfirmedAt: 0,
        matching,
        titleId: boundedTitle(titleId),
        titleName: boundedTitle(titleName),
        features: features >>> 0,
        version,
        comId: "",
        started: unixSeconds(),
        // When this connection took the session over: later than `started` once it was resumed.
        connected: unixSeconds(),
    };
}

export function signOut(ws) {
    ws.serializeAttachment(signedOutSession(getSession(ws).peerAddr ?? "", getSession(ws).place));
}

// The functions below take the hub's Connections, whose list has the players that are away too.

// Signed-in sockets of `userId`. A user is online while at least one is listed.
export function socketsOfUser(connections, userId) {
    return connections.getWebSockets().filter((ws) => {
        const s = getSession(ws);
        return s.authenticated && s.userId === userId;
    });
}

// The signed-in socket of `npid` (exact case, as shadNet's npidToUserId map), or null.
export function socketOfNpid(connections, npid) {
    for (const ws of connections.getWebSockets()) {
        const s = getSession(ws);
        if (s.authenticated && s.npid === npid) {
            return ws;
        }
    }
    return null;
}

// npid -> socket for every signed-in socket.
export function onlineSockets(connections) {
    const map = new Map();
    for (const ws of connections.getWebSockets()) {
        const s = getSession(ws);
        if (s.authenticated) {
            map.set(s.npid, ws);
        }
    }
    return map;
}
