import { boundaryOf, parseMultipartMixed } from "../multipart.js";
import { idEntry, isObject, noContent, octets, parseJsonBody, qv } from "../qjson.js";
import { qtLongLong, splitList } from "../query.js";
import {
    WEBAPI_INVALID_BODY,
    WEBAPI_INVALID_NUM_ELEMS,
    WEBAPI_RESOURCE_NOT_FOUND,
    WEBAPI_TOO_LARGE_BODY,
    clientOf,
    isoUtc,
    jsonError,
    jsonOk,
    lookupId,
} from "./common.js";
import { sendSessionEvent } from "./sessions.js";

// webapi_routes_session.cpp, the invitation half.

const INVITATION_EXPIRED = 2115584;
const WEBAPI_INVALID_BODY_PARAM = 2113922;
const WEBAPI_BODY_PARAM_REQUIRED = 2113926;
const INVITATION_DATA_MAX = 1024 * 1024;

const notFound = () => jsonError(404, WEBAPI_RESOURCE_NOT_FOUND, "The invitation does not exist");
const expiredOrUsed = () => jsonError(404, INVITATION_EXPIRED, "Invitation is expired or data has been used");
const isExpired = (inv, nowMs) => inv.validUntil !== 0 && nowMs > inv.validUntil;

function receivedInvitation(hub, auth, invitationId) {
    const inv = hub.sessions.invitation(invitationId);
    return inv && inv.toUserId === auth.userId ? inv : null;
}

function invite(hub, ctx, auth, query, [sessionId]) {
    const boundary = boundaryOf(ctx.request);
    if (boundary === "") return jsonError(400, WEBAPI_INVALID_BODY, "Expected multipart/mixed body with a boundary");
    let json = null;
    let data = new Uint8Array(0);
    let haveData = false;
    for (const p of parseMultipartMixed(ctx.body, boundary)) {
        if (p.contentDescription === "invitation-request") json = p.data;
        else if (p.contentDescription === "invitation-data") {
            data = p.data;
            haveData = true;
        }
    }
    if (json === null) return jsonError(400, WEBAPI_BODY_PARAM_REQUIRED, "Missing required invitation-request part");
    if (data.length > INVITATION_DATA_MAX) {
        return jsonError(400, WEBAPI_TOO_LARGE_BODY, "invitation-data exceeds the 1 MiB limit");
    }
    const obj = parseJsonBody(json);
    if (!isObject(obj)) return jsonError(400, WEBAPI_INVALID_BODY, "Malformed invitation-request JSON");
    const message = qv.str(obj.message);

    const recipients = [];
    for (const v of qv.arr(obj.to)) {
        const entry = idEntry(v);
        const asId = qtLongLong(entry);
        if (asId !== null && asId !== 0n) {
            const uid = lookupId(asId);
            recipients.push({ userId: uid, npid: hub.db.getUsername(uid) ?? "" });
            continue;
        }
        const uid = hub.db.getUserId(entry);
        if (uid !== null) recipients.push({ userId: uid, npid: entry });
    }
    if (recipients.length === 0) {
        return jsonError(400, WEBAPI_INVALID_NUM_ELEMS, "invitation-request 'to' must list at least one account ID");
    }

    const s = hub.sessions.get(sessionId);
    if (!s) return jsonError(404, WEBAPI_RESOURCE_NOT_FOUND, "The session does not exist");
    const now = Date.now();
    const invitationIds = new Map();
    hub.sessions.transaction(() => {
        for (const r of recipients) {
            const invitationId = `002-${crypto.randomUUID()}`;
            invitationIds.set(r.userId, invitationId);
            hub.sessions.addInvitation(
                {
                    invitationId,
                    sessionId,
                    availablePlatforms: s.availablePlatforms,
                    fromUserId: auth.userId,
                    fromNpid: auth.npid,
                    toUserId: r.userId,
                    toNpid: r.npid,
                    message,
                    hasInvitationData: haveData,
                    createdAt: now,
                    updatedAt: now,
                    validUntil: 0,
                },
                data,
            );
        }
    });
    sendSessionEvent(
        hub,
        "np:service:invitation",
        auth.userId,
        auth.npid,
        recipients.map((r) => r.userId),
        sessionId,
        invitationIds,
        0,
    );
    return noContent();
}

function invitationList(hub, ctx, auth, query) {
    const fields = splitList(query.value("fields"));
    const has = (f) => fields.includes(f);
    const nowMs = Date.now();
    const invitations = hub.sessions.invitationsTo(auth.userId).map((inv) => {
        const e = { invitationId: inv.invitationId, usedFlag: inv.used };
        if (has("sessionId")) e.sessionId = inv.sessionId;
        if (has("receivedDate")) e.receivedDate = isoUtc(inv.createdAt);
        if (has("expired")) e.expired = isExpired(inv, nowMs);
        if (has("updateDate")) e.updateDate = isoUtc(inv.updatedAt);
        if (has("fromUser")) e.fromUser = { onlineId: inv.fromNpid, accountId: String(inv.fromUserId) };
        return e;
    });
    return jsonOk({ invitations, start: 0, size: invitations.length, totalResult: invitations.length });
}

function invitationGet(hub, ctx, auth, query, [, invitationId]) {
    const fields = splitList(query.value("fields"));
    const isDefault = fields.length === 0 || fields.includes("@default");
    const wantLockFlag = fields.includes("session.sessionLockFlag");
    const wantSession = fields.includes("session") || wantLockFlag;
    const wantMembers = fields.includes("members");
    const npLanguage = query.value("npLanguage");
    const inv = receivedInvitation(hub, auth, invitationId);
    if (!inv) return notFound();
    const body = {};
    if (isDefault) {
        body.receivedDate = isoUtc(inv.createdAt);
        body.expired = isExpired(inv, Date.now());
        body.usedFlag = inv.used;
        body.message = inv.message;
        body.availablePlatforms = [...inv.availablePlatforms];
        body.fromUser = { onlineId: inv.fromNpid, accountId: String(inv.fromUserId) };
    }
    if (wantSession) {
        const sn = hub.sessions.get(inv.sessionId);
        if (sn) {
            let name = sn.sessionName;
            let status = sn.sessionStatus;
            if (npLanguage !== "") {
                if (Object.hasOwn(sn.localizedSessionNames, npLanguage)) name = sn.localizedSessionNames[npLanguage];
                if (Object.hasOwn(sn.localizedSessionStatus, npLanguage)) status = sn.localizedSessionStatus[npLanguage];
            }
            const so = {
                sessionId: sn.sessionId,
                sessionType: sn.sessionType,
                sessionPrivacy: sn.sessionPrivacy,
                sessionMaxUser: sn.sessionMaxUser,
                sessionName: name,
                sessionStatus: status,
                sessionCreator: { onlineId: sn.ownerNpid, accountId: String(sn.ownerUserId) },
                sessionCreateTimestamp: sn.createdAt,
            };
            if (wantLockFlag) so.sessionLockFlag = sn.sessionLockFlag;
            if (wantMembers) {
                so.members = sn.members.map((m) => ({ accountId: String(m.userId), onlineId: m.npid, platform: m.platform }));
            }
            body.session = so;
        }
    }
    return jsonOk(body);
}

function invitationUse(hub, ctx, auth, query, [, invitationId]) {
    const obj = parseJsonBody(ctx.body);
    if (!isObject(obj)) return jsonError(400, WEBAPI_INVALID_BODY, "Malformed JSON body");
    if (obj.usedFlag !== true) return jsonError(400, WEBAPI_INVALID_BODY_PARAM, "usedFlag must be true");
    const inv = receivedInvitation(hub, auth, invitationId);
    if (!inv) return notFound();
    const nowMs = Date.now();
    if (isExpired(inv, nowMs) || inv.used) return expiredOrUsed();
    hub.sessions.markUsed(invitationId, nowMs);
    return noContent();
}

function invitationData(hub, ctx, auth, query, [, invitationId]) {
    const callerPlatform = clientOf(hub, auth.userId)?.platform ?? "";
    const inv = receivedInvitation(hub, auth, invitationId);
    if (!inv) return notFound();
    if (isExpired(inv, Date.now()) || inv.used) return expiredOrUsed();
    if (callerPlatform !== "" && inv.availablePlatforms.length > 0 && !inv.availablePlatforms.includes(callerPlatform)) {
        return jsonError(404, WEBAPI_RESOURCE_NOT_FOUND, "The platform cannot use this session");
    }
    if (inv.hasInvitationData) return octets(hub.sessions.invitationData(invitationId));
    if (!hub.sessions.get(inv.sessionId)) {
        return jsonError(404, WEBAPI_RESOURCE_NOT_FOUND, "The linked session does not exist");
    }
    const sessionData = hub.sessions.blob(inv.sessionId, "data");
    return octets(sessionData.length > 0 ? sessionData : hub.sessions.blob(inv.sessionId, "changeable"));
}

export function register(router, withAuth) {
    router.add("POST", "/v1/sessions/<arg>/invitations", withAuth(invite));
    router.add("GET", "/v1/users/<arg>/invitations", withAuth(invitationList));
    router.add("GET", "/v1/users/<arg>/invitations/<arg>", withAuth(invitationGet));
    router.add("PUT", "/v1/users/<arg>/invitations/<arg>", withAuth(invitationUse));
    router.add("GET", "/v1/users/<arg>/invitations/<arg>/invitationData", withAuth(invitationData));
}
