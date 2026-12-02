import { idEntry, parseJsonBody, qtJson } from "../qjson.js";
import { qtLongLong } from "../query.js";
import { qtTrimmed } from "../../database.js";
import {
    UP_INVALID_QUERY_PARAM,
    WEBAPI_INVALID_BODY,
    WEBAPI_INVALID_NUM_ELEMS,
    WEBAPI_RESOURCE_NOT_FOUND,
    encodeNpId,
    jsonError,
    jsonOk,
    lookupId,
} from "./common.js";

// webapi_routes_identity.cpp

const MAX_BATCH_IDS = 100;

const isValidOnlineId = (s) => /^[a-zA-Z][a-zA-Z0-9_-]{2,15}$/.test(s);

const ISO = /^(\d{4})-(\d{2})-(\d{2})(?:[T ](\d{2}):(\d{2})(?::(\d{2})(?:[.,](\d+))?)?(Z|[+-]\d{2}:\d{2})?)?$/;

// ParseAsOf: an RFC 3339 time (a "+hhmm" offset is accepted too), in Unix seconds, or null. A
// time without an offset is UTC.
export function parseAsOf(raw) {
    let value = qtTrimmed(raw);
    if (value === "") return null;
    value = value.replace(/([+-])(\d{2})(\d{2})$/, "$1$2:$3");
    const m = ISO.exec(value);
    if (!m) return null;
    const [, y, mo, d, h = "0", mi = "0", s = "0", frac = "", zone = "Z"] = m;
    const ms = Number((frac + "000").slice(0, 3));
    const utc = Date.UTC(Number(y), Number(mo) - 1, Number(d), Number(h), Number(mi), Number(s), ms);
    const back = new Date(utc);
    if (
        back.getUTCFullYear() !== Number(y) ||
        back.getUTCMonth() !== Number(mo) - 1 ||
        back.getUTCDate() !== Number(d) ||
        back.getUTCHours() !== Number(h) ||
        back.getUTCMinutes() !== Number(mi) ||
        back.getUTCSeconds() !== Number(s)
    ) {
        return null;
    }
    let offsetMinutes = 0;
    if (zone !== "Z") {
        const sign = zone[0] === "-" ? -1 : 1;
        offsetMinutes = sign * (Number(zone.slice(1, 3)) * 60 + Number(zone.slice(4, 6)));
    }
    return Math.floor((utc - offsetMinutes * 60000) / 1000);
}

function batchIdMap(hub, ctx, fromOnlineId) {
    const ids = parseJsonBody(ctx.body);
    if (!Array.isArray(ids)) return jsonError(400, WEBAPI_INVALID_BODY, "Request body must be a JSON array of ids");
    if (ids.length === 0 || ids.length > MAX_BATCH_IDS) {
        return jsonError(400, WEBAPI_INVALID_NUM_ELEMS, `Request body must list 1-${MAX_BATCH_IDS} ids`);
    }
    const out = [];
    for (const v of ids) {
        const entry = idEntry(v);
        let userId = null;
        if (fromOnlineId) {
            if (isValidOnlineId(entry)) userId = hub.db.getUserId(entry);
        } else {
            const asId = qtLongLong(entry);
            if (asId !== null && asId !== 0n && hub.db.getUsername(lookupId(asId)) !== null) userId = lookupId(asId);
        }
        if (userId === null) continue;
        const onlineId = hub.db.getUsername(userId);
        if (onlineId === null) continue;
        out.push({ accountId: String(userId), onlineId });
    }
    return qtJson(200, out);
}

export function register(router, withAuth) {
    router.add("POST", "/v2/accounts/map/onlineId2accountId", withAuth((hub, ctx) => batchIdMap(hub, ctx, true)));
    router.add("POST", "/v2/accounts/map/accountId2onlineId", withAuth((hub, ctx) => batchIdMap(hub, ctx, false)));

    router.add(
        null,
        "/v2/accounts/map/onlineId2accountId/<arg>",
        withAuth((hub, ctx, auth, query, [onlineId]) => {
            if (!isValidOnlineId(onlineId)) {
                return jsonError(400, UP_INVALID_QUERY_PARAM, "Invalid parameter in request path (parameter: 'online_id')");
            }
            const hasAsOf = query.has("asOf");
            let asOf = 0;
            if (hasAsOf) {
                asOf = parseAsOf(query.value("asOf"));
                if (asOf === null) {
                    return jsonError(400, UP_INVALID_QUERY_PARAM, "Invalid parameter in query string (parameter: 'asOf')");
                }
            }
            const userId = hub.db.getUserId(onlineId);
            if (userId === null) {
                return jsonError(
                    404,
                    WEBAPI_RESOURCE_NOT_FOUND,
                    `The online ID has never been associated with an account (online_id: '${onlineId}')`,
                );
            }
            const canonicalId = hub.db.getUsername(userId) ?? onlineId;
            if (hasAsOf) {
                const created = hub.ctx.storage.sql
                    .exec("SELECT creation FROM account_timestamp WHERE user_id=?", userId)
                    .toArray()[0]?.creation;
                if (created !== undefined && asOf < created) {
                    return jsonError(
                        404,
                        WEBAPI_RESOURCE_NOT_FOUND,
                        `The online ID was not associated with an account at the requested time (online_id: '${onlineId}')`,
                    );
                }
            }
            const body = { accountId: String(userId), isCurrent: true };
            if (!hasAsOf) body.isRecycled = false;
            body.npId = encodeNpId(canonicalId);
            body.onlineId = canonicalId;
            return jsonOk(body);
        }),
    );
}
