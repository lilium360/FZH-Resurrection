import { unixSeconds } from "../clock.js";
import { reply } from "../dispatcher.js";
import { latin1 } from "../payload.js";
import { big, decodeProto, encodeProto, shadnet, u64 } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { trophyUnixSeconds } from "../trophies.js";

// cmd_trophy.cpp. Unlike the score and TUS commands, the communication id ends at its first NUL.
const MAX_TROPHIES_PER_SYNC = 1024;
const MAX_TROPHY_ID = 4096;

const validTrophyId = (id) => id >= 0 && id < MAX_TROPHY_ID;

function parse(type, reader) {
    const comId = latin1(reader.fixed(12)).split("\0")[0];
    const req = decodeProto(type, reader);
    return req && !reader.error ? { comId, req } : null;
}

export function unlockTrophy({ hub, session, reader }) {
    const p = parse(shadnet.UnlockTrophyRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    if (!hub.config.trophiesEnabled) return reply(ErrorType.Unsupported);
    const { comId, req } = p;
    if (comId === "" || !validTrophyId(req.trophyId)) return reply(ErrorType.InvalidInput);
    hub.trophies.record(session.userId, comId, [[req.trophyId, trophyUnixSeconds(big(req.timestamp), unixSeconds())]]);
    return reply(ErrorType.NoError);
}

// Stores what the client holds and replies with everything the account holds for the title.
export function syncTrophies({ hub, session, reader }) {
    const p = parse(shadnet.SyncTrophiesRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    if (!hub.config.trophiesEnabled) return reply(ErrorType.Unsupported);
    const { comId, req } = p;
    if (comId === "" || req.trophies.length > MAX_TROPHIES_PER_SYNC) return reply(ErrorType.InvalidInput);
    if (!req.trophies.every((t) => validTrophyId(t.trophyId))) return reply(ErrorType.InvalidInput);
    const now = unixSeconds();
    hub.trophies.record(
        session.userId,
        comId,
        req.trophies.map((t) => [t.trophyId, trophyUnixSeconds(big(t.timestamp), now)]),
    );
    const trophies = hub.trophies.list(session.userId, comId).map((t) => ({ trophyId: t.trophyId, timestamp: u64(t.earnedAt) }));
    return reply(ErrorType.NoError, encodeProto(shadnet.SyncTrophiesReply, { trophies }));
}
