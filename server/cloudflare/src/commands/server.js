import { qtSimplified } from "../database.js";
import { reply } from "../dispatcher.js";
import { decodeProto, encodeProto, shadnet } from "../proto.js";
import { ErrorType } from "../protocol.js";

const MAX_CLIENT_VERSION_LENGTH = 256;

// Matchmaking has no per-account access rules here.
export function getServerFeatures({ hub }) {
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.ServerFeaturesReply, { matching2Enabled: true, trophiesEnabled: hub.config.trophiesEnabled }),
    );
}

// Every version is accepted: the clientversions.cfg rules are not part of this server.
export function setClientVersion({ hub, session, reader }) {
    const req = decodeProto(shadnet.SetClientVersionRequest, reader);
    if (!req) {
        return reply(ErrorType.Malformed);
    }
    let version = qtSimplified(req.version).replace(/\p{Cc}/gu, "");
    if (version.length > MAX_CLIENT_VERSION_LENGTH) {
        // Marked, so a clipped value is never mistaken for what the client sent.
        version = version.slice(0, MAX_CLIENT_VERSION_LENGTH - 1) + "…";
    }
    if (!hub.db.setClientVersion(session.userId, version)) {
        return reply(ErrorType.DbFail);
    }
    return reply(ErrorType.NoError);
}
