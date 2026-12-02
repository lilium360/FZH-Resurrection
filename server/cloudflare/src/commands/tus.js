import { shadnetTimestamp } from "../clock.js";
import { reply } from "../dispatcher.js";
import { latin1 } from "../payload.js";
import { big, decodeProto, encodeProto, s64, shadnet, u64 } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { TusStatus, passesCheck, unsetData, unsetVariable } from "../tus.js";

// cmd_tus.cpp. Writes only ever reach the caller's own storage or a virtual user's; reads may
// target anyone. A target is picked in this order: virtual user, account id, npid (empty = self).

const MAX_SELECTED_FRIENDS = 100;
const MAX_SLOTS_PER_REQUEST = 64;
const MAX_USERS_PER_REQUEST = 101;

function parse(type, reader) {
    const comId = latin1(reader.fixed(12));
    const req = decodeProto(type, reader);
    return req && !reader.error ? { comId, req } : null;
}

const npidOf = (hub, userId) => hub.db.getUsername(userId);

// resolveTusOwner: the owner's user id, or null (NotFound for reads, Unauthorized for writes).
function resolveOwner(hub, session, ownerNpid, write) {
    if (ownerNpid === "") return session.userId;
    const userId = hub.db.getUserId(ownerNpid);
    if (userId === null || (write && userId !== session.userId)) return null;
    return userId;
}

// The account a write targets: { owner } or { error }.
function writeTarget(hub, session, req) {
    if (req.virtualUser !== "") return { owner: { vuser: req.virtualUser } };
    const accountId = s64(req.ownerAccountId);
    if (accountId !== 0n) {
        return accountId === BigInt(session.userId) ? { owner: { userId: session.userId } } : { error: ErrorType.Unauthorized };
    }
    const userId = resolveOwner(hub, session, req.ownerNpId, true);
    return userId === null ? { error: ErrorType.Unauthorized } : { owner: { userId } };
}

// The author check of a conditional write. An npid that names nobody becomes -1, which no
// author matches.
function conflictCheck(hub, req) {
    let authorId = Number(s64(req.isLastChangedAuthor));
    if (req.hasAuthorCheck && req.isLastChangedAuthorNpId !== "") {
        authorId = hub.db.getUserId(req.isLastChangedAuthorNpId) ?? -1;
    }
    return { hasAuthor: req.hasAuthorCheck, authorId, hasDate: req.hasDateCheck, date: big(req.isLastChangedDate) };
}

// fillVariable / fillDataStatus: the author's npid is looked up for set slots.
function authorNpid(hub, row) {
    return row.set && row.authorId !== 0 ? (npidOf(hub, row.authorId) ?? "") : "";
}

function variable(hub, row, ownerNpId) {
    return {
        ownerNpId,
        set: row.set,
        variable: u64(row.variable),
        oldVariable: u64(row.oldVariable),
        lastChangedDate: u64(row.lastChanged),
        lastChangedAuthorNpId: authorNpid(hub, row),
        ownerAccountId: u64(row.ownerUserId),
        lastChangedAuthorAccountId: u64(row.authorId),
    };
}

function dataStatus(hub, row, ownerNpId) {
    return {
        ownerNpId,
        set: row.set,
        lastChangedDate: u64(row.lastChanged),
        lastChangedAuthorNpId: authorNpid(hub, row),
        dataSize: u64(row.dataSize),
        info: row.info,
        ownerAccountId: u64(row.ownerUserId),
        lastChangedAuthorAccountId: u64(row.authorId),
    };
}

const variableReply = (variables, total = 0) =>
    reply(ErrorType.NoError, encodeProto(shadnet.TusVariableResponse, { variables, total }));

const statusReply = (statuses, total = 0) =>
    reply(ErrorType.NoError, encodeProto(shadnet.TusDataStatusResponse, { statuses, total }));

export function tusSetData({ hub, session, reader }) {
    const p = parse(shadnet.TusSetDataRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    const target = writeTarget(hub, session, req);
    if (target.error) return reply(target.error);
    const check = conflictCheck(hub, req);
    const current = hub.tus.getData(comId, target.owner, req.slotId, false);
    if (!passesCheck(check, current)) return reply(ErrorType.CondFail);
    hub.tus.setData(comId, target.owner, req.slotId, req.data, req.info, session.userId, shadnetTimestamp());
    return reply(ErrorType.NoError);
}

export function tusGetData({ hub, session, reader }) {
    const p = parse(shadnet.TusGetDataRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    const target = readTarget(hub, session, req, false);
    if (target.error) return reply(target.error);
    const row = hub.tus.getData(comId, target.owner, req.slotId, true) ?? unsetData(target.owner.userId ?? 0, req.slotId);
    return reply(
        ErrorType.NoError,
        encodeProto(shadnet.TusGetDataResponse, { status: dataStatus(hub, row, target.ownerNpid), data: row.data }),
    );
}

export function tusSetMultiSlotVariable({ hub, session, reader }) {
    const p = parse(shadnet.TusSetMultiSlotVariableRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    if (req.slotIds.length > MAX_SLOTS_PER_REQUEST) return reply(ErrorType.Invalid);
    if (req.slotIds.length !== req.values.length) return reply(ErrorType.Malformed);
    const target = writeTarget(hub, session, req);
    if (target.error) return reply(target.error);
    hub.tus.setVariables(comId, target.owner, req.slotIds, req.values.map(s64), session.userId, shadnetTimestamp());
    return reply(ErrorType.NoError);
}

// The target of a read: { owner, ownerNpid } or { error }. Variable reads label a virtual user
// with its name and an unknown account id with the requested npid; data reads leave both empty.
function readTarget(hub, session, req, variableLabels) {
    if (req.virtualUser !== "") return { owner: { vuser: req.virtualUser }, ownerNpid: variableLabels ? req.virtualUser : "" };
    const accountId = s64(req.ownerAccountId);
    if (accountId !== 0n) {
        const userId = Number(accountId);
        return { owner: { userId }, ownerNpid: npidOf(hub, userId) ?? (variableLabels ? req.ownerNpId : "") };
    }
    const userId = resolveOwner(hub, session, req.ownerNpId, false);
    if (userId === null) return { error: ErrorType.NotFound };
    return { owner: { userId }, ownerNpid: req.ownerNpId };
}

export function tusGetMultiSlotVariable({ hub, session, reader }) {
    const p = parse(shadnet.TusGetMultiSlotVariableRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    if (req.slotIds.length > MAX_SLOTS_PER_REQUEST) return reply(ErrorType.Invalid);
    const target = readTarget(hub, session, req, true);
    if (target.error) return reply(target.error);
    return variableReply(req.slotIds.map((slotId) => variable(hub, hub.tus.getVariable(comId, target.owner, slotId), target.ownerNpid)));
}

export function tusGetMultiSlotDataStatus({ hub, session, reader }) {
    const p = parse(shadnet.TusGetMultiSlotDataStatusRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    if (req.slotIds.length > MAX_SLOTS_PER_REQUEST) return reply(ErrorType.Invalid);
    const target = readTarget(hub, session, req, false);
    if (target.error) return reply(target.error);
    const statuses = req.slotIds.map((slotId) => {
        const row = hub.tus.getData(comId, target.owner, slotId, false) ?? unsetData(target.owner.userId ?? 0, slotId);
        return dataStatus(hub, row, target.ownerNpid);
    });
    return statusReply(statuses);
}

// Account and npid targets of a conditional variable write are labelled with the caller's npid
// when the request named none.
function variableWriteLabel(session, req) {
    if (req.virtualUser !== "") return req.virtualUser;
    if (s64(req.ownerAccountId) !== 0n || req.ownerNpId === "") return session.npid;
    return req.ownerNpId;
}

function conditionalReply(hub, session, req, result) {
    if (result.status === TusStatus.Conflict) return reply(ErrorType.CondFail);
    if (result.status !== TusStatus.Ok) return reply(ErrorType.DbFail);
    return variableReply([variable(hub, result.row, variableWriteLabel(session, req))]);
}

export function tusAddAndGetVariable({ hub, session, reader }) {
    const p = parse(shadnet.TusAddAndGetVariableRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    const target = writeTarget(hub, session, req);
    if (target.error) return reply(target.error);
    const check = conflictCheck(hub, req);
    const result = hub.tus.addAndGet(comId, target.owner, req.slotId, s64(req.inValue), session.userId, shadnetTimestamp(), check);
    return conditionalReply(hub, session, req, result);
}

export function tusTryAndSetVariable({ hub, session, reader }) {
    const p = parse(shadnet.TusTryAndSetVariableRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    if (req.opeType < 1 || req.opeType > 6) return reply(ErrorType.Invalid);
    const target = writeTarget(hub, session, req);
    if (target.error) return reply(target.error);
    const value = s64(req.value);
    const comparand = req.hasCompare ? s64(req.compareValue) : value;
    const check = conflictCheck(hub, req);
    const result = hub.tus.tryAndSet(comId, target.owner, req.slotId, req.opeType, value, comparand, session.userId, shadnetTimestamp(), check);
    return conditionalReply(hub, session, req, result);
}

const tooManyUsers = (req) =>
    req.virtualUsers.length > MAX_USERS_PER_REQUEST ||
    req.ownerNpIds.length > MAX_USERS_PER_REQUEST ||
    req.ownerAccountIds.length > MAX_USERS_PER_REQUEST;

// One variable per user, in order. Only the first non-empty list counts: virtual users, then
// npids, then account ids.
export function tusGetMultiUserVariable({ hub, reader }) {
    const p = parse(shadnet.TusGetMultiUserVariableRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    if (tooManyUsers(req)) return reply(ErrorType.Invalid);
    if (req.virtualUsers.length > 0) {
        return variableReply(req.virtualUsers.map((vu) => variable(hub, hub.tus.getVariable(comId, { vuser: vu }, req.slotId), vu)));
    }
    if (req.ownerNpIds.length > 0) {
        return variableReply(
            req.ownerNpIds.map((npid) => {
                const userId = hub.db.getUserId(npid);
                const row = userId === null ? unsetVariable({ userId: 0 }, req.slotId) : hub.tus.getVariable(comId, { userId }, req.slotId);
                return variable(hub, row, npid);
            }),
        );
    }
    return variableReply(
        req.ownerAccountIds.map((id) => {
            const userId = Number(s64(id));
            return variable(hub, hub.tus.getVariable(comId, { userId }, req.slotId), npidOf(hub, userId) ?? "");
        }),
    );
}

// One status per user, for every list in turn: virtual users, npids, account ids.
export function tusGetMultiUserDataStatus({ hub, reader }) {
    const p = parse(shadnet.TusGetMultiUserDataStatusRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    if (tooManyUsers(req)) return reply(ErrorType.Invalid);
    const statuses = [];
    for (const vu of req.virtualUsers) {
        const row = hub.tus.getData(comId, { vuser: vu }, req.slotId, false) ?? unsetData(0, req.slotId);
        statuses.push(dataStatus(hub, row, ""));
    }
    for (const npid of req.ownerNpIds) {
        const userId = hub.db.getUserId(npid);
        const row =
            userId === null
                ? unsetData(0, req.slotId)
                : (hub.tus.getData(comId, { userId }, req.slotId, false) ?? unsetData(userId, req.slotId));
        statuses.push(dataStatus(hub, row, npid));
    }
    for (const id of req.ownerAccountIds) {
        const userId = Number(s64(id));
        const row = hub.tus.getData(comId, { userId }, req.slotId, false) ?? unsetData(userId, req.slotId);
        statuses.push(dataStatus(hub, row, npidOf(hub, userId) ?? ""));
    }
    return statusReply(statuses);
}

// The caller (if asked) then their friends, as { userId, npid }.
function friendTargets(hub, session, includeSelf) {
    const targets = hub.db.getRelationships(session.userId).friends;
    return includeSelf ? [{ userId: session.userId, npid: session.npid }, ...targets] : targets;
}

// Applies startOffset and max; `hits` is the count before either.
function page(rows, req) {
    const cap = req.max > 0 ? Math.min(req.max, MAX_SELECTED_FRIENDS) : MAX_SELECTED_FRIENDS;
    return rows.slice(req.startOffset, req.startOffset + cap);
}

const byOwner = (a, b) => a.row.ownerUserId - b.row.ownerUserId;
const ascending = (x, y) => (x < y ? -1 : x > y ? 1 : 0);

export function tusGetFriendsDataStatus({ hub, session, reader }) {
    const p = parse(shadnet.TusGetFriendsDataStatusRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    const rows = [];
    for (const t of friendTargets(hub, session, req.includeSelf)) {
        const row = hub.tus.getData(comId, { userId: t.userId }, req.slotId, false);
        if (row) rows.push({ row, npid: t.npid });
    }
    // 2 = oldest first; anything else newest first.
    const sign = req.sortType === 2 ? 1 : -1;
    rows.sort((a, b) => sign * ascending(a.row.lastChanged, b.row.lastChanged) || byOwner(a, b));
    return statusReply(
        page(rows, req).map((r) => dataStatus(hub, r.row, r.npid)),
        rows.length,
    );
}

export function tusGetFriendsVariable({ hub, session, reader }) {
    const p = parse(shadnet.TusGetFriendsVariableRequest, reader);
    if (!p) return reply(ErrorType.Malformed);
    const { comId, req } = p;
    const rows = [];
    for (const t of friendTargets(hub, session, req.includeSelf)) {
        const row = hub.tus.getVariable(comId, { userId: t.userId }, req.slotId);
        if (row.set) rows.push({ row, npid: t.npid });
    }
    // 1 = newest first (also the default), 2 = oldest first, 3 = highest value, 4 = lowest value.
    const order = {
        2: (a, b) => ascending(a.row.lastChanged, b.row.lastChanged),
        3: (a, b) => ascending(b.row.variable, a.row.variable),
        4: (a, b) => ascending(a.row.variable, b.row.variable),
    }[req.sortType] ?? ((a, b) => ascending(b.row.lastChanged, a.row.lastChanged));
    rows.sort((a, b) => order(a, b) || byOwner(a, b));
    return variableReply(
        page(rows, req).map((r) => variable(hub, r.row, r.npid)),
        rows.length,
    );
}

function deleteSlots(type, remove) {
    return ({ hub, session, reader }) => {
        const p = parse(type, reader);
        if (!p) return reply(ErrorType.Malformed);
        const { comId, req } = p;
        if (req.slotIds.length > MAX_SLOTS_PER_REQUEST) return reply(ErrorType.Invalid);
        const target = writeTarget(hub, session, req);
        if (target.error) return reply(target.error);
        remove(hub.tus, comId, target.owner, req.slotIds);
        return reply(ErrorType.NoError);
    };
}

// Data only: the variable of the same slot stays.
export const tusDeleteMultiSlotData = deleteSlots(shadnet.TusDeleteMultiSlotDataRequest, (tus, ...args) => tus.deleteData(...args));

export const tusDeleteMultiSlotVariable = deleteSlots(shadnet.TusDeleteMultiSlotVariableRequest, (tus, ...args) =>
    tus.deleteVariables(...args),
);
