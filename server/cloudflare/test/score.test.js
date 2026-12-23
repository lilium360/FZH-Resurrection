import { describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { cstrings, decodeBody } from "./client.js";
import { closeAll, sql } from "./helpers.js";
import {
    blobBody,
    comIdBytes,
    comIdPayload,
    concat,
    errCom,
    makeFriends,
    newComId,
    num,
    okCom,
    player,
    send,
    shadnet,
    u32,
    varintField,
} from "./storage-helpers.js";

const record = async (client, comId, fields) => {
    const reply = await send(client, Command.RecordScore, comId, shadnet.RecordScoreRequest, { boardId: 1, ...fields });
    return { error: reply.error, rank: reply.error === ErrorType.NoError ? new DataView(reply.payload.buffer, reply.payload.byteOffset + 1, 4).getUint32(0, true) : null };
};

const recordOk = async (client, comId, fields) => {
    const r = await record(client, comId, fields);
    expect(r.error).toBe(ErrorType.NoError);
    return r.rank;
};

const range = (client, comId, fields = {}) =>
    okCom(client, Command.GetScoreRange, comId, shadnet.GetScoreRangeRequest, { boardId: 1, startRank: 1, numRanks: 100, ...fields }, shadnet.GetScoreResponse);

const recordData = (client, comId, fields, data) =>
    client.request(
        Command.RecordScoreData,
        concat(comIdPayload(comId, shadnet.RecordScoreGameDataRequest, { boardId: 1, ...fields }), u32(data.length), data),
    );

const ranks = (resp) => resp.rankArray.map((r) => [r.npId, num(r.score), r.rank, r.sharedRank]);

// A board of its own with the given settings, written before anything reads it.
async function board(settings) {
    const comId = newComId();
    const s = { rankLimit: 100, updateMode: 0, sortMode: 0, uploadNumLimit: 10, uploadSizeLimit: 6000000, ...settings };
    await sql(
        "INSERT INTO score_table VALUES(?, 1, ?, ?, ?, ?, ?)",
        comId,
        s.rankLimit,
        s.updateMode,
        s.sortMode,
        s.uploadNumLimit,
        s.uploadSizeLimit,
    );
    return comId;
}

describe("GetBoardInfos", () => {
    it("creates a missing board with the defaults", async () => {
        const a = await player();
        const comId = newComId();
        const reply = await a.request(Command.GetBoardInfos, concat(comIdBytes(comId), u32(7)));
        expect(reply.error).toBe(ErrorType.NoError);
        const info = decodeBody(shadnet.BoardInfo, reply);
        expect([info.rankLimit, info.updateMode, info.sortMode, info.uploadNumLimit, num(info.uploadSizeLimit)]).toEqual([
            100, 0, 0, 10, 6000000,
        ]);
        expect(await sql("SELECT rank_limit, sort_mode FROM score_table WHERE communication_id=? AND board_id=7", comId)).toEqual([
            { rank_limit: 100, sort_mode: 0 },
        ]);
        a.close();
    });

    it("serves the boards of scoreboards.cfg and stores them", async () => {
        const a = await player();
        const reply = await a.request(Command.GetBoardInfos, concat(comIdBytes("NPWR12997_00"), u32(6)));
        const info = decodeBody(shadnet.BoardInfo, reply);
        expect(info).toMatchObject({ rankLimit: 100, updateMode: 0, sortMode: 1 });
        expect(await sql("SELECT sort_mode FROM score_table WHERE communication_id='NPWR12997_00' AND board_id=6")).toEqual([{ sort_mode: 1 }]);
        a.close();
    });

    it("closes the connection on a short request", async () => {
        const a = await player();
        expect((await a.request(Command.GetBoardInfos, comIdBytes(newComId()))).error).toBe(ErrorType.Malformed);
        expect(await a.next()).toBeNull();
    });
});

describe("RecordScore and GetScoreRange", () => {
    it("ranks higher first on a descending board, ties by record time with a shared rank", async () => {
        const comId = newComId();
        const [a, b, c, d] = [await player(), await player(), await player(), await player()];
        expect(await recordOk(a, comId, { score: 50 })).toBe(1);
        expect(await recordOk(b, comId, { score: 80 })).toBe(1);
        expect(await recordOk(c, comId, { score: 50 })).toBe(3);
        expect(await recordOk(d, comId, { score: 10 })).toBe(4);
        const resp = await range(a, comId);
        expect(ranks(resp)).toEqual([
            [b.npid, 80, 1, 1],
            [a.npid, 50, 2, 2],
            [c.npid, 50, 3, 2],
            [d.npid, 10, 4, 4],
        ]);
        expect(resp.totalRecord).toBe(4);
        expect(resp.rankArray[0]).toMatchObject({ pcId: 0, hasGameData: false });
        expect(num(resp.rankArray[0].accountId)).toBe(b.userId);
        expect(BigInt(resp.lastSortDate.toString())).toBe(BigInt(resp.rankArray[3].recordDate.toString()));
        closeAll(a, b, c, d);
    });

    it("keeps the better score on a normal board and takes an equal one as newer", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await recordOk(a, comId, { score: 100 });
        await recordOk(b, comId, { score: 100 });
        expect((await record(a, comId, { score: 99 })).error).toBe(ErrorType.ScoreNotBest);
        expect(await recordOk(a, comId, { score: 100 })).toBe(2);
        expect(ranks(await range(a, comId)).map((r) => r[0])).toEqual([b.npid, a.npid]);
        closeAll(a, b);
    });

    it("ranks lower first on an ascending board", async () => {
        const comId = await board({ sortMode: 1 });
        const [a, b] = [await player(), await player()];
        await recordOk(a, comId, { score: 30 });
        expect(await recordOk(b, comId, { score: 20 })).toBe(1);
        expect((await record(a, comId, { score: 31 })).error).toBe(ErrorType.ScoreNotBest);
        expect(await recordOk(a, comId, { score: 5 })).toBe(1);
        expect(ranks(await range(a, comId)).map((r) => r[1])).toEqual([5, 20]);
        closeAll(a, b);
    });

    it("overwrites with a worse score on a force-update board", async () => {
        const comId = await board({ updateMode: 1 });
        const a = await player();
        await recordOk(a, comId, { score: 100, comment: "first" });
        expect(await recordOk(a, comId, { score: 3, comment: "worse" })).toBe(1);
        const resp = await range(a, comId, { withComment: true });
        expect(ranks(resp)).toEqual([[a.npid, 3, 1, 1]]);
        expect(resp.commentArray).toEqual(["worse"]);
        a.close();
    });

    it("keeps one row per character and only rank_limit rows on the board", async () => {
        const comId = await board({ rankLimit: 3 });
        const [a, b] = [await player(), await player()];
        await recordOk(a, comId, { score: 40, pcId: 1 });
        await recordOk(a, comId, { score: 30, pcId: 2 });
        await recordOk(b, comId, { score: 20 });
        expect(await recordOk(b, comId, { score: 10, pcId: 9 })).toBe(4);
        let resp = await range(a, comId);
        expect(resp.rankArray.map((r) => [r.npId, r.pcId])).toEqual([
            [a.npid, 1],
            [a.npid, 2],
            [b.npid, 0],
        ]);
        expect(resp.totalRecord).toBe(3);
        expect(await recordOk(b, comId, { score: 50, pcId: 9 })).toBe(1);
        resp = await range(a, comId, { startRank: 0, numRanks: 2 });
        expect(resp.rankArray.map((r) => r.pcId)).toEqual([9, 1]);
        expect((await range(a, comId, { startRank: 3, numRanks: 5 })).rankArray.map((r) => r.pcId)).toEqual([2]);
        closeAll(a, b);
    });

    it("refuses a record older than the stored one when compareDate is given", async () => {
        const comId = await board({ updateMode: 1 });
        const a = await player();
        await recordOk(a, comId, { score: 1 });
        const [{ timestamp }] = await sql("SELECT CAST(timestamp AS TEXT) AS timestamp FROM score WHERE communication_id=?", comId);
        expect((await record(a, comId, { score: 2, compareDate: (BigInt(timestamp) - 1n).toString() })).error).toBe(ErrorType.CondFail);
        expect(await recordOk(a, comId, { score: 2, compareDate: timestamp })).toBe(1);
        a.close();
    });

    it("returns comments and game info on request, with blanks kept aligned", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await recordOk(a, comId, { score: 9, comment: "héllo", data: new Uint8Array([1, 2, 3]) });
        await recordOk(b, comId, { score: 8 });
        const resp = await range(a, comId, { withComment: true, withGameInfo: true });
        expect(resp.commentArray).toEqual(["héllo", ""]);
        expect(resp.infoArray.map((i) => [...i.data])).toEqual([[1, 2, 3], []]);
        const plain = await range(a, comId);
        expect(plain.commentArray).toEqual([]);
        expect(plain.infoArray).toEqual([]);
        const [row] = await sql("SELECT comment, game_info FROM score WHERE communication_id=? AND user_id=?", comId, b.userId);
        expect(row).toEqual({ comment: null, game_info: null });
        closeAll(a, b);
    });

    it("answers an unknown board with an empty list", async () => {
        const a = await player();
        const resp = await range(a, newComId());
        expect(resp.rankArray).toEqual([]);
        expect(resp.totalRecord).toBe(0);
        expect(num(resp.lastSortDate)).toBeGreaterThan(0);
        a.close();
    });

    it("closes the connection on a malformed request", async () => {
        const a = await player();
        expect((await a.request(Command.RecordScore, concat(comIdBytes(newComId()), u32(50)))).error).toBe(ErrorType.Malformed);
        expect(await a.next()).toBeNull();
    });
});

describe("score lookups", () => {
    it("GetScoreNpid and GetScoreAccountId answer in request order with blank rows for misses", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await recordOk(a, comId, { score: 5 });
        await recordOk(b, comId, { score: 7, pcId: 2 });
        const byNpid = await okCom(
            a,
            Command.GetScoreNpid,
            comId,
            shadnet.GetScoreNpIdRequest,
            {
                boardId: 1,
                npids: [{ npid: b.npid.toUpperCase(), pcId: 2 }, { npid: "nobody_here" }, { npid: a.npid }, { npid: b.npid }],
                withComment: true,
            },
            shadnet.GetScoreResponse,
        );
        expect(byNpid.rankArray.map((r) => [r.npId, r.rank, num(r.score)])).toEqual([
            [b.npid, 1, 7],
            ["", 0, 0],
            [a.npid, 2, 5],
            ["", 0, 0],
        ]);
        expect(byNpid.commentArray).toEqual(["", "", "", ""]);
        expect(byNpid.totalRecord).toBe(2);

        const byId = await okCom(
            a,
            Command.GetScoreAccountId,
            comId,
            shadnet.GetScoreAccountIdRequest,
            { boardId: 1, ids: [{ accountId: a.userId }, { accountId: b.userId, pcId: 2 }, { accountId: 999999 }], withGameInfo: true },
            shadnet.GetScoreResponse,
        );
        expect(byId.rankArray.map((r) => r.rank)).toEqual([2, 1, 0]);
        expect(byId.infoArray).toHaveLength(3);
        closeAll(a, b);
    });

    it("GetScoreFriends lists the caller and friends with character 0, best first, with hits", async () => {
        const comId = newComId();
        const [me, f1, f2, f3, stranger] = [await player(), await player(), await player(), await player(), await player()];
        await makeFriends(me, f1);
        await makeFriends(me, f2);
        await makeFriends(me, f3);
        await recordOk(stranger, comId, { score: 100 });
        await recordOk(f1, comId, { score: 10 });
        await recordOk(f2, comId, { score: 30 });
        await recordOk(f3, comId, { score: 99, pcId: 1 });
        await recordOk(me, comId, { score: 20 });
        const call = async (fields) => {
            const reply = await send(me, Command.GetScoreFriends, comId, shadnet.GetScoreFriendsRequest, { boardId: 1, ...fields });
            expect(reply.error).toBe(ErrorType.NoError);
            const body = blobBody(reply);
            return { resp: shadnet.GetScoreResponse.decode(body), hits: varintField(body, 6) };
        };
        let { resp, hits } = await call({ includeSelf: true });
        expect(resp.rankArray.map((r) => [r.npId, r.rank])).toEqual([
            [f2.npid, 3],
            [me.npid, 4],
            [f1.npid, 5],
        ]);
        expect(hits).toBe(3);
        expect(resp.totalRecord).toBe(5);
        ({ resp, hits } = await call({ includeSelf: false, startRank: 2, max: 1 }));
        expect(resp.rankArray.map((r) => r.npId)).toEqual([f1.npid]);
        expect(hits).toBe(2);
        ({ resp, hits } = await call({ includeSelf: true, startRank: 9 }));
        expect(resp.rankArray).toEqual([]);
        expect(hits).toBe(3);
        closeAll(me, f1, f2, f3, stranger);
    });
});

describe("an account kept off the leaderboards", () => {
    const hide = (c, hidden) => sql("UPDATE account SET leaderboard_hidden=? WHERE user_id=?", hidden, c.userId);

    it("leaves every board as soon as the flag is set in the database, and those below move up", async () => {
        const comId = newComId();
        const [given, a, b] = [await player(), await player(), await player()];
        await recordOk(given, comId, { score: 10_000_000 });
        await recordOk(a, comId, { score: 500 });
        expect(await recordOk(b, comId, { score: 400 })).toBe(3);
        await recordOk(given, comId, { boardId: 2, score: 9 });
        expect(ranks(await range(a, comId))[0]).toEqual([given.npid, 10_000_000, 1, 1]);

        await hide(given, 1);
        const seen = await range(a, comId);
        expect(ranks(seen)).toEqual([
            [a.npid, 500, 1, 1],
            [b.npid, 400, 2, 2],
        ]);
        expect(seen.totalRecord).toBe(2);
        expect((await range(a, comId, { boardId: 2 })).rankArray).toEqual([]);
        expect(await recordOk(b, comId, { score: 450 })).toBe(2);

        await hide(given, 0);
        expect(ranks(await range(a, comId)).map((r) => r[0])).toEqual([given.npid, a.npid, b.npid]);
        closeAll(given, a, b);
    });

    it("is told what a player who is not on the board is told, and its scores are stored", async () => {
        const comId = newComId();
        const [given, a] = [await player(), await player()];
        await recordOk(a, comId, { score: 5 });
        await hide(given, 1);
        expect(await recordOk(given, comId, { score: 70 })).toBe(101);
        expect((await record(given, comId, { score: 60 })).error).toBe(ErrorType.ScoreNotBest);
        // Its own numbers it still sees, without a rank; anybody else sees nothing.
        const asked = { boardId: 1, ids: [{ accountId: given.userId, pcId: 0 }] };
        const byId = async (c) => (await okCom(c, Command.GetScoreAccountId, comId, shadnet.GetScoreAccountIdRequest, asked, shadnet.GetScoreResponse)).rankArray;
        expect((await byId(given)).map((r) => [r.npId, num(r.score), r.rank, r.sharedRank])).toEqual([[given.npid, 70, 0, 0]]);
        expect((await byId(a)).map((r) => [r.npId, num(r.score), r.rank])).toEqual([["", 0, 0]]);
        await hide(given, 0);
        expect(ranks(await range(a, comId))[0]).toEqual([given.npid, 70, 1, 1]);
        closeAll(given, a);
    });

    it("does not take one of the board's places", async () => {
        const comId = await board({ rankLimit: 2 });
        const [given, a, b] = [await player(), await player(), await player()];
        await hide(given, 1);
        await recordOk(given, comId, { score: 100 });
        await recordOk(a, comId, { score: 20 });
        await recordOk(b, comId, { score: 10 });
        expect(ranks(await range(a, comId)).map((r) => [r[0], r[2]])).toEqual([
            [a.npid, 1],
            [b.npid, 2],
        ]);
        closeAll(given, a, b);
    });
});

describe("score data", () => {
    it("attaches data once to the caller's current score and serves it by npid and account id", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        expect((await recordData(a, comId, { score: 5 }, new Uint8Array([1]))).error).toBe(ErrorType.NotFound);
        await recordOk(a, comId, { score: 5, pcId: 3 });
        expect((await recordData(a, comId, { score: 5 }, new Uint8Array([1]))).error).toBe(ErrorType.NotFound);
        expect((await recordData(a, comId, { score: 6, pcId: 3 }, new Uint8Array([1]))).error).toBe(ErrorType.ScoreInvalid);
        const data = new Uint8Array([9, 8, 7, 6]);
        expect((await recordData(a, comId, { score: 5, pcId: 3 }, data)).error).toBe(ErrorType.NoError);
        expect((await recordData(a, comId, { score: 5, pcId: 3 }, data)).error).toBe(ErrorType.ScoreHasData);
        expect((await range(b, comId)).rankArray[0].hasGameData).toBe(true);

        const byNpid = await send(b, Command.GetScoreData, comId, shadnet.GetScoreGameDataRequest, { boardId: 1, npId: a.npid.toLowerCase(), pcId: 3 });
        expect(byNpid.error).toBe(ErrorType.NoError);
        expect([...blobBody(byNpid)]).toEqual([...data]);
        const byId = await send(b, Command.GetScoreGameDataByAccId, comId, shadnet.GetScoreGameDataByAccountIdRequest, {
            boardId: 1,
            accountId: a.userId,
            pcId: 3,
        });
        expect([...blobBody(byId)]).toEqual([...data]);
        closeAll(a, b);
    });

    it("drops the data when a new score replaces the row", async () => {
        const comId = newComId();
        const a = await player();
        await recordOk(a, comId, { score: 5 });
        expect((await recordData(a, comId, { score: 5 }, new Uint8Array([1, 2]))).error).toBe(ErrorType.NoError);
        const [{ data_id: dataId }] = await sql("SELECT data_id FROM score WHERE communication_id=?", comId);
        await recordOk(a, comId, { score: 6 });
        expect((await range(a, comId)).rankArray[0].hasGameData).toBe(false);
        expect(await sql("SELECT COUNT(*) AS n FROM score_data WHERE data_id=?", dataId)).toEqual([{ n: 0 }]);
        expect(await errCom(a, Command.GetScoreData, comId, shadnet.GetScoreGameDataRequest, { boardId: 1, npId: a.npid })).toBe(ErrorType.NotFound);
        a.close();
    });

    it("refuses data over the board's upload size and on a board that does not exist", async () => {
        const comId = await board({ uploadSizeLimit: 4 });
        const a = await player();
        await recordOk(a, comId, { score: 1 });
        expect((await recordData(a, comId, { score: 1 }, new Uint8Array(5))).error).toBe(ErrorType.TooLarge);
        expect((await recordData(a, comId, { score: 1 }, new Uint8Array(4))).error).toBe(ErrorType.NoError);
        expect((await recordData(a, newComId(), { score: 1 }, new Uint8Array(1))).error).toBe(ErrorType.NotFound);
        a.close();
    });

    it("stores data larger than one SQLite row in parts", async () => {
        const comId = newComId();
        const a = await player();
        await recordOk(a, comId, { score: 1 });
        const data = new Uint8Array(2_500_000).map((_, i) => (i * 7) & 0xff);
        expect((await recordData(a, comId, { score: 1 }, data)).error).toBe(ErrorType.NoError);
        const [{ data_id: dataId }] = await sql("SELECT data_id FROM score WHERE communication_id=?", comId);
        expect(await sql("SELECT COUNT(*) AS n FROM score_data WHERE data_id=?", dataId)).toEqual([{ n: 3 }]);
        const reply = await send(a, Command.GetScoreData, comId, shadnet.GetScoreGameDataRequest, { boardId: 1, npId: a.npid });
        const body = blobBody(reply);
        expect(body.length).toBe(data.length);
        expect(body.every((v, i) => v === data[i])).toBe(true);
        a.close();
    });

    it("answers Malformed to a missing npid, account id 0 or a missing data blob", async () => {
        const comId = newComId();
        for (const [command, type, fields] of [
            [Command.GetScoreData, shadnet.GetScoreGameDataRequest, { boardId: 1 }],
            [Command.GetScoreGameDataByAccId, shadnet.GetScoreGameDataByAccountIdRequest, { boardId: 1 }],
        ]) {
            const a = await player();
            expect(await errCom(a, command, comId, type, fields)).toBe(ErrorType.Malformed);
            a.close();
        }
        const a = await player();
        expect((await a.request(Command.RecordScoreData, comIdPayload(comId, shadnet.RecordScoreGameDataRequest, { boardId: 1 }))).error).toBe(
            ErrorType.Malformed,
        );
        a.close();
    });

    it("answers NotFound for an unknown npid or a player without data", async () => {
        const comId = newComId();
        const a = await player();
        await recordOk(a, comId, { score: 1 });
        expect(await errCom(a, Command.GetScoreData, comId, shadnet.GetScoreGameDataRequest, { boardId: 1, npId: "no_such_user" })).toBe(
            ErrorType.NotFound,
        );
        expect(
            await errCom(a, Command.GetScoreGameDataByAccId, comId, shadnet.GetScoreGameDataByAccountIdRequest, { boardId: 1, accountId: a.userId }),
        ).toBe(ErrorType.NotFound);
        a.close();
    });
});

describe("score rows on account deletion", () => {
    it("removes the account's scores and data", async () => {
        const comId = newComId();
        const [a, b] = [await player(), await player()];
        await recordOk(a, comId, { score: 9 });
        await recordOk(b, comId, { score: 1 });
        expect((await recordData(a, comId, { score: 9 }, new Uint8Array([4]))).error).toBe(ErrorType.NoError);
        const [{ data_id: dataId }] = await sql("SELECT data_id FROM score WHERE communication_id=? AND user_id=?", comId, a.userId);
        expect((await a.request(Command.Delete, cstrings(a.npid, "secret-pw"))).error).toBe(ErrorType.NoError);
        expect(ranks(await range(b, comId))).toEqual([[b.npid, 1, 1, 1]]);
        expect(await sql("SELECT COUNT(*) AS n FROM score_data WHERE data_id=?", dataId)).toEqual([{ n: 0 }]);
        b.close();
    });
});
