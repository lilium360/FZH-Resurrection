import { describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { closeAll, sql } from "./helpers.js";
import { big, errCom, makeFriends, newComId, num, okCom, player, send, shadnet } from "./storage-helpers.js";

const setVars = (client, comId, fields) => okCom(client, Command.TusSetMultiSlotVariable, comId, shadnet.TusSetMultiSlotVariableRequest, fields);

const getVars = (client, comId, fields) =>
    okCom(client, Command.TusGetMultiSlotVariable, comId, shadnet.TusGetMultiSlotVariableRequest, fields, shadnet.TusVariableResponse);

const addAndGet = (client, comId, fields) =>
    okCom(client, Command.TusAddAndGetVariable, comId, shadnet.TusAddAndGetVariableRequest, fields, shadnet.TusVariableResponse);

const tryAndSet = (client, comId, fields) =>
    okCom(client, Command.TusTryAndSetVariable, comId, shadnet.TusTryAndSetVariableRequest, fields, shadnet.TusVariableResponse);

const setData = (client, comId, fields) => okCom(client, Command.TusSetData, comId, shadnet.TusSetDataRequest, fields);

const getData = (client, comId, fields) =>
    okCom(client, Command.TusGetData, comId, shadnet.TusGetDataRequest, fields, shadnet.TusGetDataResponse);

const v = (x) => ({
    owner: x.ownerNpId,
    set: x.set,
    value: big(x.variable),
    old: big(x.oldVariable),
    ownerId: num(x.ownerAccountId),
    author: x.lastChangedAuthorNpId,
    authorId: num(x.lastChangedAuthorAccountId),
});

const lastChanged = async (comId, slot) =>
    (await sql("SELECT CAST(last_changed AS TEXT) AS t FROM tus_variable WHERE communication_id=? AND slot_id=?", comId, slot))[0].t;

describe("TUS variables", () => {
    it("sets and reads the caller's slots, with unset slots reported as such", async () => {
        const comId = newComId();
        const a = await player();
        await setVars(a, comId, { slotIds: [1, 2], values: ["-5", "4611686018427387904"] });
        const resp = await getVars(a, comId, { slotIds: [2, 1, 3] });
        expect(resp.variables.map(v)).toEqual([
            { owner: "", set: true, value: 4611686018427387904n, old: 0n, ownerId: a.userId, author: a.npid, authorId: a.userId },
            { owner: "", set: true, value: -5n, old: 0n, ownerId: a.userId, author: a.npid, authorId: a.userId },
            { owner: "", set: false, value: 0n, old: 0n, ownerId: a.userId, author: "", authorId: 0 },
        ]);
        expect(BigInt(resp.variables[0].lastChangedDate.toString())).toBeGreaterThan(62135596800000000n);
        a.close();
    });

    it("lets anyone read but only the owner write", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await setVars(a, comId, { slotIds: [1], values: [7] });
        const byNpid = await getVars(b, comId, { ownerNpId: a.npid.toUpperCase(), slotIds: [1] });
        expect(byNpid.variables.map(v)[0]).toMatchObject({ owner: a.npid.toUpperCase(), value: 7n, ownerId: a.userId });
        const byId = await getVars(b, comId, { ownerAccountId: a.userId, slotIds: [1] });
        expect(byId.variables.map(v)[0]).toMatchObject({ owner: a.npid, value: 7n });
        const unknownId = await getVars(b, comId, { ownerAccountId: 99999999, ownerNpId: "label", slotIds: [1] });
        expect(unknownId.variables.map(v)[0]).toMatchObject({ owner: "label", set: false, ownerId: 99999999 });
        expect(await errCom(b, Command.TusGetMultiSlotVariable, comId, shadnet.TusGetMultiSlotVariableRequest, { ownerNpId: "nobody_x", slotIds: [1] })).toBe(
            ErrorType.NotFound,
        );

        const write = (fields) => errCom(b, Command.TusSetMultiSlotVariable, comId, shadnet.TusSetMultiSlotVariableRequest, { slotIds: [1], values: [1], ...fields });
        expect(await write({ ownerNpId: a.npid })).toBe(ErrorType.Unauthorized);
        expect(await write({ ownerAccountId: a.userId })).toBe(ErrorType.Unauthorized);
        expect(await write({ ownerNpId: "nobody_x" })).toBe(ErrorType.Unauthorized);
        expect(await write({ ownerAccountId: b.userId })).toBe(ErrorType.NoError);
        expect(await write({ ownerNpId: b.npid })).toBe(ErrorType.NoError);
        expect((await getVars(a, comId, { slotIds: [1] })).variables[0].variable.toString()).toBe("7");
        closeAll(a, b);
    });

    it("refuses more than 64 slots and closes on mismatched slots and values", async () => {
        const comId = newComId();
        const a = await player();
        const slotIds = Array.from({ length: 65 }, (_, i) => i);
        expect(await errCom(a, Command.TusSetMultiSlotVariable, comId, shadnet.TusSetMultiSlotVariableRequest, { slotIds, values: slotIds })).toBe(
            ErrorType.Invalid,
        );
        expect(await errCom(a, Command.TusGetMultiSlotVariable, comId, shadnet.TusGetMultiSlotVariableRequest, { slotIds })).toBe(ErrorType.Invalid);
        expect(await errCom(a, Command.TusDeleteMultiSlotVariable, comId, shadnet.TusDeleteMultiSlotVariableRequest, { slotIds })).toBe(ErrorType.Invalid);
        expect(await errCom(a, Command.TusSetMultiSlotVariable, comId, shadnet.TusSetMultiSlotVariableRequest, { slotIds: [1, 2], values: [1] })).toBe(
            ErrorType.Malformed,
        );
        expect(await a.next()).toBeNull();
    });

    it("keeps virtual users apart from accounts", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await setVars(a, comId, { virtualUser: "board", slotIds: [1], values: [11] });
        const resp = await getVars(b, comId, { virtualUser: "board", slotIds: [1, 2] });
        expect(resp.variables.map(v)).toEqual([
            { owner: "board", set: true, value: 11n, old: 0n, ownerId: 0, author: a.npid, authorId: a.userId },
            { owner: "board", set: false, value: 0n, old: 0n, ownerId: 0, author: "", authorId: 0 },
        ]);
        expect((await getVars(a, comId, { slotIds: [1] })).variables[0].set).toBe(false);
        expect(await sql("SELECT virtual_user, variable FROM tus_vuser_variable WHERE communication_id=?", comId)).toEqual([
            { virtual_user: "board", variable: 11 },
        ]);
        closeAll(a, b);
    });

    it("AddAndGetVariable adds atomically, wraps at 64 bits and honours its checks", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        let r = (await addAndGet(a, comId, { slotId: 1, inValue: 5 })).variables.map(v)[0];
        expect(r).toMatchObject({ owner: a.npid, set: true, value: 5n, old: 0n });
        r = (await addAndGet(a, comId, { slotId: 1, inValue: -7 })).variables.map(v)[0];
        expect(r).toMatchObject({ value: -2n, old: 5n });
        await setVars(a, comId, { slotIds: [2], values: ["9223372036854775807"] });
        r = (await addAndGet(a, comId, { slotId: 2, inValue: 1 })).variables.map(v)[0];
        expect(r.value).toBe(-9223372036854775808n);

        const add = (fields) => errCom(a, Command.TusAddAndGetVariable, comId, shadnet.TusAddAndGetVariableRequest, { slotId: 1, inValue: 1, ...fields });
        expect(await add({ slotId: 3, hasAuthorCheck: true, isLastChangedAuthor: a.userId })).toBe(ErrorType.CondFail);
        expect(await add({ hasAuthorCheck: true, isLastChangedAuthor: b.userId })).toBe(ErrorType.CondFail);
        expect(await add({ hasAuthorCheck: true, isLastChangedAuthorNpId: b.npid })).toBe(ErrorType.CondFail);
        expect(await add({ hasAuthorCheck: true, isLastChangedAuthorNpId: "nobody_x", isLastChangedAuthor: a.userId })).toBe(ErrorType.CondFail);
        expect(await add({ hasAuthorCheck: true, isLastChangedAuthorNpId: a.npid })).toBe(ErrorType.NoError);
        const t = BigInt(await lastChanged(comId, 1));
        expect(await add({ hasDateCheck: true, isLastChangedDate: (t - 1n).toString() })).toBe(ErrorType.CondFail);
        expect(await add({ hasDateCheck: true, isLastChangedDate: t.toString() })).toBe(ErrorType.NoError);
        expect(await add({ ownerNpId: b.npid })).toBe(ErrorType.Unauthorized);
        expect(await add({ ownerAccountId: b.userId })).toBe(ErrorType.Unauthorized);

        r = (await addAndGet(a, comId, { virtualUser: "pool", slotId: 1, inValue: 3 })).variables.map(v)[0];
        expect(r).toMatchObject({ owner: "pool", value: 3n, ownerId: 0 });
        r = (await addAndGet(a, comId, { ownerAccountId: a.userId, slotId: 1, inValue: 0 })).variables.map(v)[0];
        expect(r).toMatchObject({ owner: a.npid, value: 0n, old: 0n });
        closeAll(a, b);
    });

    it("TryAndSetVariable writes only when the comparison holds", async () => {
        const comId = newComId();
        const a = await player();
        expect(await errCom(a, Command.TusTryAndSetVariable, comId, shadnet.TusTryAndSetVariableRequest, { slotId: 1, opeType: 0 })).toBe(ErrorType.Invalid);
        expect(await errCom(a, Command.TusTryAndSetVariable, comId, shadnet.TusTryAndSetVariableRequest, { slotId: 1, opeType: 7 })).toBe(ErrorType.Invalid);

        let r = (await tryAndSet(a, comId, { slotId: 1, opeType: 1, value: 10, hasCompare: true, compareValue: 99 })).variables.map(v)[0];
        expect(r).toMatchObject({ value: 10n, old: 0n, set: true });
        // Current value 10. [opeType, comparand, holds]
        for (const [opeType, comparand, holds] of [
            [1, 10, true],
            [1, 11, false],
            [2, 11, true],
            [2, 10, false],
            [3, 11, true],
            [3, 10, false],
            [4, 10, true],
            [4, 9, false],
            [5, 9, true],
            [5, 10, false],
            [6, 10, true],
            [6, 11, false],
        ]) {
            await setVars(a, comId, { slotIds: [1], values: [10] });
            r = (await tryAndSet(a, comId, { slotId: 1, opeType, value: 50, hasCompare: true, compareValue: comparand })).variables.map(v)[0];
            expect([opeType, comparand, r.value, r.old]).toEqual([opeType, comparand, holds ? 50n : 10n, 10n]);
        }
        await setVars(a, comId, { slotIds: [1], values: [10] });
        r = (await tryAndSet(a, comId, { slotId: 1, opeType: 1, value: 10 })).variables.map(v)[0];
        expect(r.value).toBe(10n);
        r = (await tryAndSet(a, comId, { slotId: 1, opeType: 1, value: 12 })).variables.map(v)[0];
        expect(r).toMatchObject({ value: 10n, old: 10n });

        const t = BigInt(await lastChanged(comId, 1));
        const cond = (fields) => errCom(a, Command.TusTryAndSetVariable, comId, shadnet.TusTryAndSetVariableRequest, { slotId: 1, opeType: 2, value: 1, ...fields });
        expect(await cond({ hasDateCheck: true, isLastChangedDate: (t - 1n).toString() })).toBe(ErrorType.CondFail);
        expect(await cond({ hasAuthorCheck: true, isLastChangedAuthor: a.userId + 1 })).toBe(ErrorType.CondFail);
        expect(await cond({ slotId: 9, hasAuthorCheck: true, isLastChangedAuthor: a.userId })).toBe(ErrorType.CondFail);
        expect(await cond({ hasAuthorCheck: true, isLastChangedAuthor: a.userId })).toBe(ErrorType.NoError);
        a.close();
    });

    it("DeleteMultiSlotVariable clears variables and leaves data", async () => {
        const comId = newComId();
        const a = await player();
        await setVars(a, comId, { slotIds: [1, 2], values: [1, 2] });
        await setData(a, comId, { slotId: 1, data: new Uint8Array([5]) });
        await okCom(a, Command.TusDeleteMultiSlotVariable, comId, shadnet.TusDeleteMultiSlotVariableRequest, { slotIds: [1] });
        expect((await getVars(a, comId, { slotIds: [1, 2] })).variables.map((x) => x.set)).toEqual([false, true]);
        expect((await getData(a, comId, { slotId: 1 })).status.set).toBe(true);
        await setVars(a, comId, { virtualUser: "vu", slotIds: [3], values: [3] });
        await okCom(a, Command.TusDeleteMultiSlotVariable, comId, shadnet.TusDeleteMultiSlotVariableRequest, { virtualUser: "vu", slotIds: [3] });
        expect((await getVars(a, comId, { virtualUser: "vu", slotIds: [3] })).variables[0].set).toBe(false);
        expect(await errCom(a, Command.TusDeleteMultiSlotVariable, comId, shadnet.TusDeleteMultiSlotVariableRequest, { ownerNpId: "nobody_x", slotIds: [1] })).toBe(
            ErrorType.Unauthorized,
        );
        a.close();
    });

    it("GetMultiUserVariable answers per user from the first non-empty list", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await setVars(a, comId, { slotIds: [4], values: [40] });
        await setVars(a, comId, { virtualUser: "vu", slotIds: [4], values: [44] });
        const call = (fields) =>
            okCom(b, Command.TusGetMultiUserVariable, comId, shadnet.TusGetMultiUserVariableRequest, { slotId: 4, ...fields }, shadnet.TusVariableResponse);
        let resp = await call({ virtualUsers: ["vu", "none"], ownerNpIds: [a.npid] });
        expect(resp.variables.map((x) => [x.ownerNpId, x.set, num(x.variable)])).toEqual([
            ["vu", true, 44],
            ["none", false, 0],
        ]);
        resp = await call({ ownerNpIds: [a.npid, "nobody_x", b.npid], ownerAccountIds: [a.userId] });
        expect(resp.variables.map((x) => [x.ownerNpId, x.set, num(x.variable), num(x.ownerAccountId)])).toEqual([
            [a.npid, true, 40, a.userId],
            ["nobody_x", false, 0, 0],
            [b.npid, false, 0, b.userId],
        ]);
        resp = await call({ ownerAccountIds: [a.userId, 99999999] });
        expect(resp.variables.map((x) => [x.ownerNpId, num(x.variable), num(x.ownerAccountId)])).toEqual([
            [a.npid, 40, a.userId],
            ["", 0, 99999999],
        ]);
        expect(await errCom(b, Command.TusGetMultiUserVariable, comId, shadnet.TusGetMultiUserVariableRequest, { ownerAccountIds: Array(102).fill(1) })).toBe(
            ErrorType.Invalid,
        );
        closeAll(a, b);
    });

    it("GetFriendsVariable sorts, pages and counts friends with the slot set", async () => {
        const comId = newComId();
        const [me, f1, f2, f3, stranger] = [await player(), await player(), await player(), await player(), await player()];
        for (const f of [f1, f2, f3]) await makeFriends(me, f);
        await setVars(f1, comId, { slotIds: [1], values: [30] });
        await setVars(f2, comId, { slotIds: [1], values: [10] });
        await setVars(me, comId, { slotIds: [1], values: [20] });
        await setVars(stranger, comId, { slotIds: [1], values: [99] });
        const call = async (fields) => {
            const resp = await okCom(
                me,
                Command.TusGetFriendsVariable,
                comId,
                shadnet.TusGetFriendsVariableRequest,
                { slotId: 1, ...fields },
                shadnet.TusVariableResponse,
            );
            return { npids: resp.variables.map((x) => x.ownerNpId), total: resp.total };
        };
        expect(await call({ includeSelf: true, sortType: 1 })).toEqual({ npids: [me.npid, f2.npid, f1.npid], total: 3 });
        expect(await call({ includeSelf: true, sortType: 2 })).toEqual({ npids: [f1.npid, f2.npid, me.npid], total: 3 });
        expect(await call({ includeSelf: true, sortType: 3 })).toEqual({ npids: [f1.npid, me.npid, f2.npid], total: 3 });
        expect(await call({ includeSelf: true, sortType: 4 })).toEqual({ npids: [f2.npid, me.npid, f1.npid], total: 3 });
        expect(await call({ includeSelf: false, sortType: 4 })).toEqual({ npids: [f2.npid, f1.npid], total: 2 });
        expect(await call({ includeSelf: true, sortType: 3, startOffset: 1, max: 1 })).toEqual({ npids: [me.npid], total: 3 });
        expect(await call({ includeSelf: true, startOffset: 5 })).toEqual({ npids: [], total: 3 });
        closeAll(me, f1, f2, f3, stranger);
    });
});

describe("TUS data", () => {
    it("stores data with its info and reports its status", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await setData(a, comId, { slotId: 2, data: new Uint8Array([1, 2, 3]), info: new Uint8Array([9]) });
        const own = await getData(a, comId, { slotId: 2 });
        expect([...own.data]).toEqual([1, 2, 3]);
        expect(own.status).toMatchObject({ ownerNpId: "", set: true, lastChangedAuthorNpId: a.npid });
        expect([num(own.status.dataSize), [...own.status.info], num(own.status.ownerAccountId)]).toEqual([3, [9], a.userId]);

        const other = await getData(b, comId, { ownerNpId: a.npid, slotId: 2 });
        expect(other.status.ownerNpId).toBe(a.npid);
        const byId = await getData(b, comId, { ownerAccountId: a.userId, slotId: 2 });
        expect(byId.status.ownerNpId).toBe(a.npid);
        const unset = await getData(b, comId, { ownerNpId: a.npid, slotId: 3 });
        expect([unset.status.set, unset.data.length, num(unset.status.ownerAccountId)]).toEqual([false, 0, a.userId]);
        expect(await errCom(b, Command.TusGetData, comId, shadnet.TusGetDataRequest, { ownerNpId: "nobody_x", slotId: 2 })).toBe(ErrorType.NotFound);
        expect(await errCom(b, Command.TusSetData, comId, shadnet.TusSetDataRequest, { ownerNpId: a.npid, slotId: 2 })).toBe(ErrorType.Unauthorized);
        expect(await errCom(b, Command.TusSetData, comId, shadnet.TusSetDataRequest, { ownerAccountId: a.userId, slotId: 2 })).toBe(ErrorType.Unauthorized);

        await setData(b, comId, { virtualUser: "shared", slotId: 1, data: new Uint8Array([7]) });
        const vu = await getData(a, comId, { virtualUser: "shared", slotId: 1 });
        expect([vu.status.ownerNpId, vu.status.set, [...vu.data], num(vu.status.ownerAccountId), vu.status.lastChangedAuthorNpId]).toEqual([
            "",
            true,
            [7],
            0,
            b.npid,
        ]);
        closeAll(a, b);
    });

    it("guards a write with the author and date checks", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        const write = (fields) => errCom(a, Command.TusSetData, comId, shadnet.TusSetDataRequest, { slotId: 1, data: new Uint8Array([1]), ...fields });
        expect(await write({ hasAuthorCheck: true, isLastChangedAuthor: a.userId })).toBe(ErrorType.CondFail);
        expect(await write({})).toBe(ErrorType.NoError);
        expect(await write({ hasAuthorCheck: true, isLastChangedAuthor: b.userId })).toBe(ErrorType.CondFail);
        expect(await write({ hasAuthorCheck: true, isLastChangedAuthorNpId: b.npid })).toBe(ErrorType.CondFail);
        expect(await write({ hasAuthorCheck: true, isLastChangedAuthorNpId: a.npid })).toBe(ErrorType.NoError);
        const [{ t }] = await sql("SELECT CAST(last_changed AS TEXT) AS t FROM tus_data WHERE communication_id=?", comId);
        expect(await write({ hasDateCheck: true, isLastChangedDate: (BigInt(t) - 1n).toString() })).toBe(ErrorType.CondFail);
        expect(await write({ hasDateCheck: true, isLastChangedDate: t })).toBe(ErrorType.NoError);
        expect(await write({ virtualUser: "vu", hasDateCheck: true, isLastChangedDate: t })).toBe(ErrorType.CondFail);
        closeAll(a, b);
    });

    it("keeps data larger than one SQLite row in parts", async () => {
        const comId = newComId();
        const a = await player();
        const big = new Uint8Array(1_500_000).map((_, i) => i & 0xff);
        await setData(a, comId, { slotId: 1, data: big });
        expect(await sql("SELECT data IS NULL AS outside, data_size FROM tus_data WHERE communication_id=?", comId)).toEqual([
            { outside: 1, data_size: 1_500_000 },
        ]);
        expect(await sql("SELECT COUNT(*) AS n FROM tus_data_part WHERE communication_id=?", comId)).toEqual([{ n: 2 }]);
        const back = await getData(a, comId, { slotId: 1 });
        expect(back.data.length).toBe(big.length);
        expect(back.data.every((x, i) => x === big[i])).toBe(true);
        await setData(a, comId, { slotId: 1, data: new Uint8Array([1]) });
        expect(await sql("SELECT COUNT(*) AS n FROM tus_data_part WHERE communication_id=?", comId)).toEqual([{ n: 0 }]);
        expect([...(await getData(a, comId, { slotId: 1 })).data]).toEqual([1]);
        await setData(a, comId, { virtualUser: "vu", slotId: 1, data: big });
        expect((await getData(a, comId, { virtualUser: "vu", slotId: 1 })).data.length).toBe(big.length);
        await okCom(a, Command.TusDeleteMultiSlotData, comId, shadnet.TusDeleteMultiSlotDataRequest, { virtualUser: "vu", slotIds: [1] });
        expect(await sql("SELECT COUNT(*) AS n FROM tus_data_part WHERE communication_id=?", comId)).toEqual([{ n: 0 }]);
        a.close();
    });

    it("DeleteMultiSlotData clears data and leaves the variable", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await setData(a, comId, { slotId: 1, data: new Uint8Array([1]) });
        await setVars(a, comId, { slotIds: [1], values: [1] });
        expect(await errCom(b, Command.TusDeleteMultiSlotData, comId, shadnet.TusDeleteMultiSlotDataRequest, { ownerNpId: a.npid, slotIds: [1] })).toBe(
            ErrorType.Unauthorized,
        );
        await okCom(a, Command.TusDeleteMultiSlotData, comId, shadnet.TusDeleteMultiSlotDataRequest, { ownerAccountId: a.userId, slotIds: [1] });
        expect((await getData(a, comId, { slotId: 1 })).status.set).toBe(false);
        expect((await getVars(a, comId, { slotIds: [1] })).variables[0].set).toBe(true);
        expect(
            await errCom(a, Command.TusDeleteMultiSlotData, comId, shadnet.TusDeleteMultiSlotDataRequest, { slotIds: Array.from({ length: 65 }, (_, i) => i) }),
        ).toBe(ErrorType.Invalid);
        closeAll(a, b);
    });

    it("GetMultiSlotDataStatus and GetMultiUserDataStatus report each slot and owner", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await setData(a, comId, { slotId: 1, data: new Uint8Array(5), info: new Uint8Array([3]) });
        await setData(a, comId, { virtualUser: "vu", slotId: 1, data: new Uint8Array(2) });
        let resp = await okCom(
            b,
            Command.TusGetMultiSlotDataStatus,
            comId,
            shadnet.TusGetMultiSlotDataStatusRequest,
            { ownerNpId: a.npid, slotIds: [1, 2] },
            shadnet.TusDataStatusResponse,
        );
        expect(resp.statuses.map((s) => [s.ownerNpId, s.set, num(s.dataSize), [...s.info], num(s.ownerAccountId)])).toEqual([
            [a.npid, true, 5, [3], a.userId],
            [a.npid, false, 0, [], a.userId],
        ]);
        resp = await okCom(b, Command.TusGetMultiSlotDataStatus, comId, shadnet.TusGetMultiSlotDataStatusRequest, { ownerAccountId: 99999999, slotIds: [1] }, shadnet.TusDataStatusResponse);
        expect(resp.statuses.map((s) => [s.ownerNpId, s.set])).toEqual([["", false]]);
        resp = await okCom(b, Command.TusGetMultiSlotDataStatus, comId, shadnet.TusGetMultiSlotDataStatusRequest, { virtualUser: "vu", slotIds: [1] }, shadnet.TusDataStatusResponse);
        expect(resp.statuses.map((s) => [s.ownerNpId, s.set, num(s.dataSize)])).toEqual([["", true, 2]]);
        expect(await errCom(b, Command.TusGetMultiSlotDataStatus, comId, shadnet.TusGetMultiSlotDataStatusRequest, { ownerNpId: "nobody_x", slotIds: [1] })).toBe(
            ErrorType.NotFound,
        );

        resp = await okCom(
            b,
            Command.TusGetMultiUserDataStatus,
            comId,
            shadnet.TusGetMultiUserDataStatusRequest,
            { slotId: 1, virtualUsers: ["vu", "none"], ownerNpIds: ["nobody_x", a.npid, b.npid], ownerAccountIds: [a.userId] },
            shadnet.TusDataStatusResponse,
        );
        expect(resp.statuses.map((s) => [s.ownerNpId, s.set, num(s.ownerAccountId)])).toEqual([
            ["", true, 0],
            ["", false, 0],
            ["nobody_x", false, 0],
            [a.npid, true, a.userId],
            [b.npid, false, b.userId],
            [a.npid, true, a.userId],
        ]);
        expect(await errCom(b, Command.TusGetMultiUserDataStatus, comId, shadnet.TusGetMultiUserDataStatusRequest, { virtualUsers: Array(102).fill("x") })).toBe(
            ErrorType.Invalid,
        );
        closeAll(a, b);
    });

    it("GetFriendsDataStatus sorts by date, pages and counts", async () => {
        const comId = newComId();
        const [me, f1, f2] = [await player(), await player(), await player()];
        await makeFriends(me, f1);
        await makeFriends(me, f2);
        await setData(f1, comId, { slotId: 1, data: new Uint8Array(1) });
        await setData(me, comId, { slotId: 1, data: new Uint8Array(2) });
        await setData(f2, comId, { slotId: 1, data: new Uint8Array(3) });
        const call = async (fields) => {
            const resp = await okCom(
                me,
                Command.TusGetFriendsDataStatus,
                comId,
                shadnet.TusGetFriendsDataStatusRequest,
                { slotId: 1, ...fields },
                shadnet.TusDataStatusResponse,
            );
            return { npids: resp.statuses.map((s) => s.ownerNpId), total: resp.total };
        };
        expect(await call({ includeSelf: true })).toEqual({ npids: [f2.npid, me.npid, f1.npid], total: 3 });
        expect(await call({ includeSelf: true, sortType: 2 })).toEqual({ npids: [f1.npid, me.npid, f2.npid], total: 3 });
        expect(await call({ sortType: 2, startOffset: 1, max: 5 })).toEqual({ npids: [f2.npid], total: 2 });
        closeAll(me, f1, f2);
    });

    it("closes the connection on a malformed request", async () => {
        const a = await player();
        expect((await send(a, Command.TusGetData, newComId(), shadnet.TusGetDataRequest, {})).error).toBe(ErrorType.NoError);
        expect((await a.request(Command.TusGetData, new Uint8Array(12))).error).toBe(ErrorType.Malformed);
        expect(await a.next()).toBeNull();
    });
});
