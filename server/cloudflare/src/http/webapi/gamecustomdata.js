import { fromBlob, toBlob } from "../../blobparts.js";
import { unixSeconds } from "../../clock.js";
import { notifyUser } from "../../notify.js";
import { Notification } from "../../protocol.js";
import { webApiPushPayload } from "../../webapi.js";
import { boundaryOf, parseMultipartMixed } from "../multipart.js";
import { idEntry, isObject, noContent, octets, parseJsonBody, qtStringify, qv } from "../qjson.js";
import { qtInt, qtLongLong, splitList, trimmed } from "../query.js";
import { PLATFORM, callerTitleId, clientOf, comIdOf, isSelf, jsonError, jsonOk, lookupId, rfc3339 } from "./common.js";

// webapi_routes_game_custom_data.cpp and game_custom_data_db.cpp

const GCD_TOO_LARGE_BODY = 2117635;
const GCD_USER_NOT_FOUND = 2117644;
const GCD_RESOURCE_NOT_FOUND = 2117645;
const GCD_ACCESS_DENIED_OWNERSHIP = 2117646;
const GCD_INVALID_QUERY_PARAM = 2117889;
const GCD_INVALID_URL_PARAM = 2117892;
const GCD_QUERY_PARAM_REQUIRED = 2117893;
const GCD_INVALID_HEADER = 2117952;
const GCD_INVALID_BODY = 2118016;
const GCD_NULL_NOT_ALLOWED = 2118017;
const GCD_INVALID_BODY_PARAM = 2118018;
const GCD_INVALID_NUM_ELEMENTS = 2118019;
const GCD_INVALID_BODY_COMBINATION = 2118020;
const GCD_BLOCKED_USER = 2118021;
const GCD_BODY_PARAM_REQUIRED = 2118022;
const GCD_UNEXPECTED_ERROR = 2118400;
const GCD_TOO_LARGE_IMAGE = 2118656;
const GCD_EXPIRED = 2119680;
const GCD_ALREADY_USED = 2119681;
const GCD_URL_FLAG = 2119685;

const MAX_RECIPIENTS = 16;
const MAX_MESSAGE_CHARS = 512;
const MAX_NAME_CHARS = 128;
const MAX_DESCRIPTION_CHARS = 512;
const MAX_URL_CHARS = 1024;
const MAX_GAME_DATA = 1024 * 1024;
const MAX_THUMBNAIL = 160 * 1024;
const MAX_EXPIRE_MINUTES = 2147483647;
const MAX_LIST_LIMIT = 100;
const MAX_ITEM_IDS = 20;
const MAX_RECEIVED_PER_USER = 100;

const LIST_FIELDS = ["itemId", "fromUser", "receivedDate", "attachmentDetail", "dataUsedFlag", "gameDataDetail"];
const LIST_DEFAULTS = ["itemId", "receivedDate", "dataUsedFlag"];
const MESSAGE_FIELDS = ["message", "gameDataDetail", "attachmentDetail"];
const MESSAGE_DEFAULTS = ["itemId", "fromUser", "receivedDate", "dataUsedFlag"];

const COLUMNS = `i.item_id, i.from_user_id, a.username, i.communication_id, i.title_id, i.message, i.data_name,
    i.data_description, i.localized_names, i.localized_descriptions, i.attachment_type, i.url, i.platforms,
    i.created_at, i.expires_at, r.data_used`;

const error = (status, code, message) => jsonError(status, code, message);
const bodyParam = (name) => error(400, GCD_INVALID_BODY_PARAM, `Invalid parameter in body (parameter: '${name}')`);
const bodyParamRequired = (name) => error(400, GCD_BODY_PARAM_REQUIRED, `'${name}' parameter required in body`);
const queryParam = (name) => error(400, GCD_INVALID_QUERY_PARAM, `Invalid parameter in query string (parameter: '${name}')`);
const notFound = (itemId) => error(404, GCD_RESOURCE_NOT_FOUND, `Resource not found (itemId='${itemId}')`);
const badItemId = () => error(400, GCD_INVALID_URL_PARAM, "Invalid parameter in URL (parameter: 'itemId')");
const expired = () => error(403, GCD_EXPIRED, "Expired game custom data");
const alreadyUsed = () => error(403, GCD_ALREADY_USED, "Already used game custom data");

const charCount = (s) => [...s].length;
const isUrl = (item) => item.attachmentType === "url";
const isExpired = (item, now) => item.expiresAt !== null && now >= item.expiresAt;
const usableHere = (item) => item.platforms.includes(PLATFORM);

function fromJson(text) {
    try {
        const o = JSON.parse(text);
        return isObject(o) ? Object.fromEntries(Object.entries(o).map(([k, v]) => [k, qv.str(v)])) : {};
    } catch {
        return {};
    }
}

const fromRow = (r) => ({
    itemId: r.item_id,
    fromUserId: r.from_user_id,
    fromNpid: r.username ?? "",
    message: r.message,
    dataName: r.data_name,
    dataDescription: r.data_description,
    localizedNames: fromJson(r.localized_names),
    localizedDescriptions: fromJson(r.localized_descriptions),
    attachmentType: r.attachment_type,
    url: r.url ?? "",
    platforms: splitList(r.platforms),
    createdAt: r.created_at,
    expiresAt: r.expires_at,
    used: r.data_used !== 0,
});

const callerScope = (hub, userId) => ({ communicationId: comIdOf(hub, userId), titleId: callerTitleId(hub, userId) });

function scopeWhere(scope, binds) {
    if (scope.communicationId === "" && scope.titleId === "") return "1";
    binds.push(scope.communicationId, scope.titleId);
    return "((i.communication_id <> '' AND i.communication_id = ?) OR (i.title_id <> '' AND i.title_id = ?))";
}

function listReceived(hub, userId, scope) {
    const binds = [userId];
    const where = scopeWhere(scope, binds);
    return hub.ctx.storage.sql
        .exec(
            `SELECT ${COLUMNS} FROM game_custom_data_recipient r JOIN game_custom_data i ON i.item_id = r.item_id
             LEFT JOIN account a ON a.user_id = i.from_user_id WHERE r.user_id = ? AND ${where} ORDER BY i.item_id DESC`,
            ...binds,
        )
        .toArray()
        .map(fromRow);
}

function getReceived(hub, userId, itemId, scope) {
    const binds = [userId, itemId];
    const where = scopeWhere(scope, binds);
    const row = hub.ctx.storage.sql
        .exec(
            `SELECT ${COLUMNS} FROM game_custom_data_recipient r JOIN game_custom_data i ON i.item_id = r.item_id
             LEFT JOIN account a ON a.user_id = i.from_user_id WHERE r.user_id = ? AND r.item_id = ? AND ${where}`,
            ...binds,
        )
        .toArray()[0];
    return row ? fromRow(row) : null;
}

function blobOf(hub, itemId, column) {
    const row = hub.ctx.storage.sql.exec(`SELECT ${column} AS b FROM game_custom_data WHERE item_id=?`, itemId).toArray()[0];
    return row && row.b !== null ? fromBlob(row.b) : null;
}

function appendItemId(url, itemId) {
    const hash = url.indexOf("#");
    const fragment = hash >= 0 ? url.slice(hash) : "";
    let out = hash >= 0 ? url.slice(0, hash) : url;
    out += out.includes("?") ? "&" : "?";
    return `${out}itemId=${itemId}${fragment}`;
}

function createItem(hub, item, withItemId, gameData, thumbnail, recipients) {
    const sql = hub.ctx.storage.sql;
    const itemId = hub.ctx.storage.transactionSync(() => {
        const id = sql
            .exec(
                `INSERT INTO game_custom_data(from_user_id, communication_id, title_id, message, data_name, data_description,
                 localized_names, localized_descriptions, attachment_type, url, game_data, thumbnail, platforms, created_at, expires_at)
                 VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING item_id`,
                item.fromUserId,
                item.communicationId,
                item.titleId,
                item.message,
                item.dataName,
                item.dataDescription,
                qtStringify(item.localizedNames),
                qtStringify(item.localizedDescriptions),
                item.attachmentType,
                isUrl(item) ? item.url : null,
                isUrl(item) ? null : toBlob(gameData),
                toBlob(thumbnail),
                item.platforms.join(","),
                item.createdAt,
                item.expiresAt,
            )
            .one().item_id;
        if (isUrl(item) && withItemId) sql.exec("UPDATE game_custom_data SET url=? WHERE item_id=?", appendItemId(item.url, id), id);
        for (const to of recipients) {
            sql.exec("INSERT OR IGNORE INTO game_custom_data_recipient(item_id, user_id, data_used) VALUES(?, ?, 0)", id, to);
        }
        return id;
    });
    for (const to of recipients) {
        const pruned = sql
            .exec(
                `DELETE FROM game_custom_data_recipient WHERE user_id=? AND item_id NOT IN (
                 SELECT item_id FROM game_custom_data_recipient WHERE user_id=? ORDER BY item_id DESC LIMIT ?) RETURNING item_id`,
                to,
                to,
                MAX_RECEIVED_PER_USER,
            )
            .toArray().length;
        if (pruned > 0) sql.exec("DELETE FROM game_custom_data WHERE item_id NOT IN (SELECT item_id FROM game_custom_data_recipient)");
    }
    return itemId;
}

function parseFields(query, allowed, defaults) {
    const fields = splitList(query.value("fields"));
    if (fields.length === 0) return new Set(defaults);
    const out = new Set();
    for (const f of fields) {
        if (f === "@default") defaults.forEach((d) => out.add(d));
        else if (allowed.includes(f)) out.add(f);
        else return null;
    }
    return out;
}

function parseItemId(text) {
    const id = qtLongLong(text);
    return id === null || id <= 0n ? null : lookupId(id);
}

function itemJson(item, fields, now, npLanguage, withMessage) {
    const o = {};
    if (fields.has("itemId")) o.itemId = item.itemId;
    if (fields.has("fromUser")) o.fromUser = { onlineId: item.fromNpid, accountId: String(item.fromUserId) };
    if (fields.has("receivedDate")) o.receivedDate = rfc3339(item.createdAt);
    if (fields.has("dataUsedFlag")) o.dataUsedFlag = isUrl(item) ? false : item.used;
    if (fields.has("attachmentDetail")) {
        const a = { type: isUrl(item) ? "url" : "gameData" };
        if (isUrl(item) && !isExpired(item, now) && usableHere(item)) a.value = item.url;
        o.attachmentDetail = a;
    }
    if (fields.has("gameDataDetail")) {
        const d = { availablePlatforms: [...item.platforms] };
        if (item.expiresAt !== null) d.expiredDate = rfc3339(item.expiresAt);
        if (withMessage) {
            d.dataName = Object.hasOwn(item.localizedNames, npLanguage) ? item.localizedNames[npLanguage] : item.dataName;
            d.dataDescription = Object.hasOwn(item.localizedDescriptions, npLanguage)
                ? item.localizedDescriptions[npLanguage]
                : item.dataDescription;
        }
        o.gameDataDetail = d;
    }
    if (withMessage && fields.has("message")) o.message = item.message;
    return o;
}

function acceptedLanguages(request) {
    const out = new Set();
    for (const part of splitList(request.headers.get("Accept-Language") ?? "")) {
        const lang = trimmed(part.split(";")[0]);
        if (lang !== "") out.add(lang);
    }
    return out;
}

// localizedDataNames / localizedDataDescriptions: [{ npLanguage, <key> }]. An error reply or null.
function parseLocalized(detail, member, key, maxChars, accepted, out) {
    if (!qv.has(detail, member)) return null;
    const v = detail[member];
    if (!Array.isArray(v)) return bodyParam(member);
    for (const e of v) {
        const o = qv.obj(e);
        const lang = qv.str(o.npLanguage);
        const text = o[key];
        if (lang === "" || typeof text !== "string" || text === "" || charCount(text) > maxChars) return bodyParam(member);
        if (accepted.size > 0 && !accepted.has(lang)) return bodyParam(`${member}.npLanguage`);
        out[lang] = text;
    }
    return null;
}

function isBlockedBetween(hub, a, b) {
    const blockedBy = (who, target) => hub.db.getRelationships(who).blocked.some((e) => e.userId === target);
    return blockedBy(a, b) || blockedBy(b, a);
}

function isValidHttpUrl(text) {
    try {
        const url = new URL(text);
        return url.protocol === "http:" || url.protocol === "https:";
    } catch {
        return false;
    }
}

function sendEvent(hub, fromUserId, fromNpid, senderComId, recipients) {
    for (const r of recipients) {
        const comId = comIdOf(hub, r.userId);
        if (senderComId !== "" && comId !== "" && comId !== senderComId) continue;
        if (!clientOf(hub, r.userId)) continue;
        notifyUser(
            hub,
            r.userId,
            Notification.WebApiPushEvent,
            webApiPushPayload({
                serviceName: "gameCustomData",
                dataType: "np:service:gameCustomData",
                data: new Uint8Array(0),
                fromNpid,
                toNpid: r.npid,
                extd: [
                    ["fromAccountId", String(fromUserId)],
                    ["toAccountId", String(r.userId)],
                ],
                fromAccountId: fromUserId,
                toAccountId: r.userId,
            }),
        );
    }
}

function send(hub, ctx, auth) {
    const boundary = boundaryOf(ctx.request);
    if (boundary === "") return error(400, GCD_INVALID_HEADER, "Invalid header (header: 'Content-Type')");
    let messagePart = null;
    let gameData = null;
    let thumbnail = null;
    for (const p of parseMultipartMixed(ctx.body, boundary)) {
        if (p.contentDescription === "message") messagePart = p.data;
        else if (p.contentDescription === "game-data-binary-0") gameData = p.data;
        else if (p.contentDescription === "game-data-thumbnail-0") thumbnail = p.data;
    }
    if (messagePart === null) return bodyParamRequired("message");
    const root = parseJsonBody(messagePart);
    if (!isObject(root)) return error(400, GCD_INVALID_BODY, "Invalid body");

    if (!qv.has(root, "toAccountIds")) return bodyParamRequired("toAccountIds");
    const toValue = root.toAccountIds;
    if (toValue === null) return error(400, GCD_NULL_NOT_ALLOWED, "Null value not allowed (parameter: 'toAccountIds')");
    if (!Array.isArray(toValue) || toValue.length === 0 || toValue.length > MAX_RECIPIENTS) {
        return error(400, GCD_INVALID_NUM_ELEMENTS, "Invalid number of elements (parameter: 'toAccountIds')");
    }
    const recipients = [];
    for (const v of toValue) {
        const entry = idEntry(v);
        const asId = qtLongLong(entry);
        let uid = 0;
        let npid = null;
        if (asId !== null && asId > 0n && (npid = hub.db.getUsername(lookupId(asId))) !== null) {
            uid = lookupId(asId);
        } else {
            const id = hub.db.getUserId(entry);
            if (id !== null) {
                uid = id;
                npid = hub.db.getUsername(id) ?? entry;
            }
        }
        if (uid === 0) return error(404, GCD_USER_NOT_FOUND, `User not found (user: '${entry}')`);
        if (!recipients.some((r) => r.userId === uid)) recipients.push({ userId: uid, npid });
    }
    for (const r of recipients) {
        if (isBlockedBetween(hub, auth.userId, r.userId)) {
            return error(403, GCD_BLOCKED_USER, `Blocked user exists (user: '${r.npid}')`);
        }
    }

    if (!isObject(root.item)) return bodyParamRequired("item");
    const itemObj = root.item;
    const item = {
        fromUserId: auth.userId,
        message: "",
        dataName: "",
        dataDescription: "",
        localizedNames: {},
        localizedDescriptions: {},
        attachmentType: "gameData",
        url: "",
        platforms: [],
        expiresAt: null,
    };
    if (qv.has(itemObj, "message") && typeof itemObj.message !== "string") return bodyParam("message");
    item.message = qv.str(itemObj.message);
    if (charCount(item.message) > MAX_MESSAGE_CHARS) return bodyParam("message");

    if (!isObject(itemObj.gameDataDetail)) return bodyParamRequired("gameDataDetail");
    const detail = itemObj.gameDataDetail;
    if (typeof detail.dataName !== "string") return bodyParamRequired("dataName");
    item.dataName = detail.dataName;
    if (item.dataName === "" || charCount(item.dataName) > MAX_NAME_CHARS) return bodyParam("dataName");
    if (typeof detail.dataDescription !== "string") return bodyParamRequired("dataDescription");
    item.dataDescription = detail.dataDescription;
    if (item.dataDescription === "" || charCount(item.dataDescription) > MAX_DESCRIPTION_CHARS) return bodyParam("dataDescription");
    if (typeof detail.expireMinutes !== "number") return bodyParamRequired("expireMinutes");
    const expireMinutes = detail.expireMinutes;
    if (expireMinutes < 0 || expireMinutes > MAX_EXPIRE_MINUTES || !Number.isInteger(expireMinutes)) return bodyParam("expireMinutes");
    if (!Array.isArray(detail.availablePlatforms)) return bodyParamRequired("availablePlatforms");
    for (const p of detail.availablePlatforms) {
        const platform = qv.str(p);
        if (platform !== "PS4" && platform !== "PSVITA") return bodyParam("availablePlatforms");
        if (!item.platforms.includes(platform)) item.platforms.push(platform);
    }
    if (!item.platforms.includes(PLATFORM)) return bodyParam("availablePlatforms");

    const accepted = acceptedLanguages(ctx.request);
    const namesError = parseLocalized(detail, "localizedDataNames", "dataName", MAX_NAME_CHARS, accepted, item.localizedNames);
    if (namesError) return namesError;
    const descError = parseLocalized(
        detail,
        "localizedDataDescriptions",
        "dataDescription",
        MAX_DESCRIPTION_CHARS,
        accepted,
        item.localizedDescriptions,
    );
    if (descError) return descError;

    let withItemId = false;
    if (qv.has(itemObj, "attachmentDetail")) {
        const a = qv.obj(itemObj.attachmentDetail);
        const type = qv.str(a.type).toLowerCase();
        if (type === "url") {
            item.attachmentType = "url";
            if (typeof a.value !== "string") return bodyParamRequired("attachmentDetail.value");
            item.url = a.value;
            const ascii = [...item.url].every((c) => c.charCodeAt(0) < 0x80);
            if (item.url === "" || item.url.length > MAX_URL_CHARS || !ascii || !isValidHttpUrl(item.url)) {
                return bodyParam("attachmentDetail.value");
            }
            if (qv.has(a, "withItemId") && typeof a.withItemId !== "boolean") return bodyParam("attachmentDetail.withItemId");
            withItemId = a.withItemId === true;
        } else if (type === "gamedata") {
            if (qv.has(a, "value") || qv.has(a, "withItemId")) {
                return error(
                    400,
                    GCD_INVALID_BODY_COMBINATION,
                    "Invalid parameter combination in body (parameters: 'attachmentDetail.type', 'attachmentDetail.value')",
                );
            }
        } else {
            return bodyParam("attachmentDetail.type");
        }
    }
    if (!isUrl(item)) {
        if (gameData === null || gameData.length === 0) return bodyParamRequired("game-data-binary-0");
        if (gameData.length > MAX_GAME_DATA) return error(400, GCD_TOO_LARGE_BODY, "Too large body");
    }
    if (thumbnail === null || thumbnail.length === 0) return bodyParamRequired("game-data-thumbnail-0");
    if (thumbnail.length > MAX_THUMBNAIL) return error(400, GCD_TOO_LARGE_IMAGE, "Too large image data");

    const scope = callerScope(hub, auth.userId);
    item.communicationId = scope.communicationId;
    item.titleId = scope.titleId;
    item.createdAt = unixSeconds();
    if (expireMinutes > 0) item.expiresAt = item.createdAt + expireMinutes * 60;
    try {
        createItem(hub, item, withItemId, gameData, thumbnail, recipients.map((r) => r.userId));
    } catch {
        return error(500, GCD_UNEXPECTED_ERROR, "Unexpected error");
    }
    sendEvent(hub, auth.userId, auth.npid, scope.communicationId, recipients);
    return noContent();
}

const checkCaller = (auth, userKey) =>
    isSelf(userKey, auth) ? null : error(403, GCD_ACCESS_DENIED_OWNERSHIP, "Access denied by resource ownership");

function list(hub, ctx, auth, query, [userKey]) {
    const denied = checkCaller(auth, userKey);
    if (denied) return denied;
    const fields = parseFields(query, LIST_FIELDS, LIST_DEFAULTS);
    if (!fields) return queryParam("fields");
    let limit = MAX_LIST_LIMIT;
    let offset = 0;
    if (query.has("limit")) {
        limit = qtInt(query.value("limit"));
        if (limit === null || limit < 1 || limit > MAX_LIST_LIMIT) return queryParam("limit");
    }
    if (query.has("offset")) {
        offset = qtInt(query.value("offset"));
        if (offset === null || offset < 0) return queryParam("offset");
    }
    const all = listReceived(hub, auth.userId, callerScope(hub, auth.userId));
    const now = unixSeconds();
    const items = all.slice(offset, offset + limit).map((item) => itemJson(item, fields, now, "", false));
    return jsonOk({ items, size: items.length, start: offset, totalResults: all.length });
}

function itemsInfo(hub, ctx, auth, query, [userKey, which]) {
    const denied = checkCaller(auth, userKey);
    if (denied) return denied;
    if (which !== "@items") return error(404, GCD_RESOURCE_NOT_FOUND, `Resource not found (itemId='${which}')`);
    if (!query.has("itemIds")) return error(400, GCD_QUERY_PARAM_REQUIRED, "'itemIds' parameter required in query string");
    const ids = splitList(query.value("itemIds"));
    if (ids.length === 0 || ids.length > MAX_ITEM_IDS) return queryParam("itemIds");
    const wanted = new Set();
    for (const id of ids) {
        const itemId = parseItemId(trimmed(id));
        if (itemId === null) return queryParam("itemIds");
        wanted.add(itemId);
    }
    const fields = parseFields(query, MESSAGE_FIELDS, MESSAGE_DEFAULTS);
    if (!fields) return queryParam("fields");
    const npLanguage = query.value("npLanguage");
    const now = unixSeconds();
    const items = listReceived(hub, auth.userId, callerScope(hub, auth.userId))
        .filter((item) => wanted.has(item.itemId))
        .map((item) => itemJson(item, fields, now, npLanguage, true));
    return jsonOk({ items });
}

function message(hub, ctx, auth, query, [userKey, id]) {
    const denied = checkCaller(auth, userKey);
    if (denied) return denied;
    const itemId = parseItemId(id);
    if (itemId === null) return badItemId();
    const fields = parseFields(query, MESSAGE_FIELDS, MESSAGE_DEFAULTS);
    if (!fields) return queryParam("fields");
    const item = getReceived(hub, auth.userId, itemId, callerScope(hub, auth.userId));
    if (!item) return notFound(itemId);
    return jsonOk({ item: itemJson(item, fields, unixSeconds(), query.value("npLanguage"), true) });
}

function gameDataOf(hub, ctx, auth, query, [userKey, id]) {
    const denied = checkCaller(auth, userKey);
    if (denied) return denied;
    const itemId = parseItemId(id);
    if (itemId === null) return badItemId();
    const item = getReceived(hub, auth.userId, itemId, callerScope(hub, auth.userId));
    if (!item || isUrl(item) || !usableHere(item)) return notFound(itemId);
    if (isExpired(item, unixSeconds())) return expired();
    if (item.used) return alreadyUsed();
    const data = blobOf(hub, itemId, "game_data");
    return data ? octets(data) : notFound(itemId);
}

function markUsed(hub, ctx, auth, query, [userKey, id]) {
    const denied = checkCaller(auth, userKey);
    if (denied) return denied;
    const itemId = parseItemId(id);
    if (itemId === null) return badItemId();
    const obj = parseJsonBody(ctx.body);
    if (!isObject(obj)) return error(400, GCD_INVALID_BODY, "Invalid body");
    if (!qv.has(obj, "dataUsedFlag")) return bodyParamRequired("dataUsedFlag");
    if (obj.dataUsedFlag !== true) return bodyParam("dataUsedFlag");
    const item = getReceived(hub, auth.userId, itemId, callerScope(hub, auth.userId));
    if (!item) return notFound(itemId);
    if (isUrl(item)) return error(400, GCD_URL_FLAG, 'Failed to update flag(type="url")');
    if (isExpired(item, unixSeconds())) return expired();
    if (item.used) return alreadyUsed();
    const changed = hub.ctx.storage.sql
        .exec("UPDATE game_custom_data_recipient SET data_used=1 WHERE user_id=? AND item_id=? AND data_used=0 RETURNING item_id", auth.userId, itemId)
        .toArray().length;
    return changed === 1 ? noContent() : alreadyUsed();
}

function thumbnailOf(hub, ctx, auth, query, [userKey, id]) {
    const denied = checkCaller(auth, userKey);
    if (denied) return denied;
    const itemId = parseItemId(id);
    if (itemId === null) return badItemId();
    if (!getReceived(hub, auth.userId, itemId, callerScope(hub, auth.userId))) return notFound(itemId);
    const image = blobOf(hub, itemId, "thumbnail");
    if (!image) return notFound(itemId);
    const png = image.length >= 4 && image[0] === 0x89 && image[1] === 0x50 && image[2] === 0x4e && image[3] === 0x47;
    return octets(image, png ? "image/png" : "image/jpeg");
}

export function register(router, withAuth) {
    router.add("POST", "/v1/gameCustomData/items", withAuth(send));
    router.add("GET", "/v1/users/<arg>/gameCustomData/items", withAuth(list));
    router.add("GET", "/v1/users/<arg>/gameCustomData/items/<arg>", withAuth(itemsInfo));
    router.add("GET", "/v1/users/<arg>/gameCustomData/items/<arg>/message", withAuth(message));
    router.add("GET", "/v1/users/<arg>/gameCustomData/items/<arg>/gameData", withAuth(gameDataOf));
    router.add("PUT", "/v1/users/<arg>/gameCustomData/items/<arg>", withAuth(markUsed));
    router.add("GET", "/v1/users/<arg>/gameCustomData/items/<arg>/thumbnail", withAuth(thumbnailOf));
}
