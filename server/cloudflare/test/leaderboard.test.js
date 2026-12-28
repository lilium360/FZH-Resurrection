import { afterEach, describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { GAME_BOARD_IDS, GAME_COM_ID, gameTotal } from "../src/scoreboards.js";
import checkSql from "../tools/leaderboard-check.sql?raw";
import fixSql from "../tools/leaderboard-fix.sql?raw";
import { closeAll, sql } from "./helpers.js";
import { gameLogin, http, inHub, rowsUsed, uniqueIp } from "./http-helpers.js";
import { num, okCom, player, send, shadnet } from "./storage-helpers.js";

const WEAK = { Kill: 10, MatchWin: 1, PVECoopWin: 1, PVESoloWin: 1, XP: 900, Death: 20, MatchComplete: 6, PVEMatchComplete: 4, Assist: 5, Revive: 2 };
const STRONG = { Kill: 5000, MatchWin: 300, PVECoopWin: 40, PVESoloWin: 60, XP: 800_000, Death: 2000, MatchComplete: 700, PVEMatchComplete: 200, Assist: 900, Revive: 400 };
// Kills, wins, experience, deaths, losses, assists, revives.
const WEAK_TOTALS = [10, 3, 900, 20, 7, 5, 2];
const STRONG_TOTALS = [5000, 400, 800_000, 2000, 500, 900, 400];

const clients = [];
afterEach(() => closeAll(...clients.splice(0)));

const setRecord = (p, fields) =>
    inHub((hub) => {
        const record = hub.backend.player(String(p.userId));
        hub.backend.savePlayer({ ...record, ...fields });
    });

// A player whose game is signed in, with a record.
async function gamer(fields) {
    const p = await player();
    clients.push(p);
    p.ip = uniqueIp();
    p.statsId = await gameLogin(p, p.ip);
    if (fields) await setRecord(p, fields);
    return p;
}

const increments = (stats) => Object.fromEntries(Object.entries(stats).map(([k, amount]) => [k, { __op: "Increment", amount }]));
const results = async (host, entries) => {
    const body = [Object.fromEntries(entries.map(([p, stats]) => [p.statsId, increments(stats)]))];
    expect((await http("POST", "/parse/classes/GameStats", { body, ip: host.ip })).status).toBe(201);
};
// What the game of `p` sends the leaderboard: seven numbers under its own account. The ranks it is told.
async function push(p, totals) {
    const ranks = [];
    for (const boardId of GAME_BOARD_IDS) {
        const reply = await send(p, Command.RecordScore, GAME_COM_ID, shadnet.RecordScoreRequest, { boardId, score: totals[boardId] });
        expect(reply.error).toBe(ErrorType.NoError);
        ranks.push(new DataView(reply.payload.buffer, reply.payload.byteOffset + 1, 4).getUint32(0, true));
    }
    return ranks;
}
const stored = async (p) => {
    const rows = await sql("SELECT board_id, score FROM score WHERE communication_id=? AND user_id=? ORDER BY board_id", GAME_COM_ID, p.userId);
    expect(rows.map((r) => r.board_id)).toEqual(rows.length ? [...GAME_BOARD_IDS] : []);
    return rows.map((r) => r.score);
};
const setStored = async (p, totals) => {
    for (const boardId of GAME_BOARD_IDS) {
        await sql("INSERT OR REPLACE INTO score(communication_id, board_id, user_id, character_id, score, timestamp) VALUES(?, ?, ?, 0, ?, 1)", GAME_COM_ID, boardId, p.userId, totals[boardId]);
    }
    await inHub((hub) => hub.scores.forgetCachedBoards());
};
const shown = async (viewer, boardId = 2) => {
    const resp = await okCom(viewer, Command.GetScoreRange, GAME_COM_ID, shadnet.GetScoreRangeRequest, { boardId, startRank: 1, numRanks: 100 }, shadnet.GetScoreResponse);
    return new Map(resp.rankArray.map((r) => [r.npId, num(r.score)]));
};

describe("the game's leaderboard", () => {
    it("shows each player's own totals after a match hosted by a weaker player", async () => {
        const [host, guest] = [await gamer(WEAK), await gamer(STRONG)];
        await push(host, WEAK_TOTALS);
        await push(guest, STRONG_TOTALS);
        expect([await stored(host), await stored(guest)]).toEqual([WEAK_TOTALS, STRONG_TOTALS]);

        // The end of a match: the totals of everybody from the host, then the results.
        await push(host, WEAK_TOTALS);
        await push(host, STRONG_TOTALS);
        expect(await stored(host)).toEqual(WEAK_TOTALS);
        await results(host, [
            [host, { Kill: 3, XP: 100, Death: 1, MatchComplete: 1 }],
            [guest, { Kill: 7, XP: 250, MatchComplete: 1, MatchWin: 1, Revive: 1 }],
        ]);
        expect(await stored(host)).toEqual([13, 3, 1000, 21, 8, 5, 2]);
        expect(await stored(guest)).toEqual([5007, 401, 800_250, 2000, 500, 900, 401]);
        const board = await shown(guest);
        expect([board.get(host.npid), board.get(guest.npid)]).toEqual([1000, 800_250]);
    });

    it("puts right a row that holds somebody else's totals, also downwards", async () => {
        const host = await gamer(WEAK);
        await setStored(host, STRONG_TOTALS);
        expect((await shown(host)).get(host.npid)).toBe(800_000);
        await results(host, [[host, { XP: 50 }]]);
        expect(await stored(host)).toEqual([10, 3, 950, 20, 7, 5, 2]);
        expect((await shown(host)).get(host.npid)).toBe(950);

        await setStored(host, STRONG_TOTALS);
        await push(host, [10, 3, 950, 20, 7, 5, 2]);
        expect(await stored(host)).toEqual([10, 3, 950, 20, 7, 5, 2]);
    });

    it("follows at the next lobby a record that was changed another way", async () => {
        const p = await gamer(WEAK);
        await push(p, WEAK_TOTALS);
        await setRecord(p, STRONG);
        await push(p, STRONG_TOTALS);
        expect(await stored(p)).toEqual(STRONG_TOTALS);
    });

    it("takes no number from a client without a record", async () => {
        const p = await player();
        clients.push(p);
        expect(await push(p, STRONG_TOTALS)).toEqual(Array(7).fill(101));
        expect(await stored(p)).toEqual([]);
    });

    it("keeps a hidden player hidden, and their row their own", async () => {
        const [host, hidden] = [await gamer(WEAK), await gamer(STRONG)];
        await push(host, WEAK_TOTALS);
        await sql("UPDATE account SET leaderboard_hidden=1 WHERE user_id=?", hidden.userId);
        expect(await push(hidden, STRONG_TOTALS)).toEqual(Array(7).fill(101));
        await push(host, STRONG_TOTALS);
        await results(host, [
            [host, { XP: 100 }],
            [hidden, { XP: 100 }],
        ]);
        const board = await shown(host);
        expect([board.get(host.npid), board.has(hidden.npid)]).toEqual([1000, false]);
        expect((await sql("SELECT leaderboard_hidden AS h FROM account WHERE user_id=?", hidden.userId))[0].h).toBe(1);
        expect((await stored(hidden))[2]).toBe(800_100);
        const asked = { boardId: 2, ids: [{ accountId: hidden.userId, pcId: 0 }] };
        const own = await okCom(hidden, Command.GetScoreAccountId, GAME_COM_ID, shadnet.GetScoreAccountIdRequest, asked, shadnet.GetScoreResponse);
        expect(own.rankArray.map((r) => [num(r.score), r.rank])).toEqual([[800_100, 0]]);
    });

    it("leaves no row for an account that is gone", async () => {
        const [host, gone] = [await gamer(WEAK), await gamer(STRONG)];
        await sql("DELETE FROM account WHERE user_id=?", gone.userId);
        await results(host, [[gone, { XP: 1 }]]);
        expect(await stored(gone)).toEqual([]);
    });
});

describe("putting the stored boards right", () => {
    it("lists what would change without changing it, then changes just that", async () => {
        await sql("DELETE FROM score WHERE communication_id=?", GAME_COM_ID);
        const odd = { ...WEAK, Kill: "x", XP: 12.9, MatchComplete: 0, PVEMatchComplete: 0, Assist: undefined };
        const [right, wrong, hidden, strange, unknown] = [await gamer(WEAK), await gamer(WEAK), await gamer(STRONG), await gamer(odd), await player()];
        clients.push(unknown);
        await sql("UPDATE account SET leaderboard_hidden=1 WHERE user_id=?", hidden.userId);
        await setStored(right, WEAK_TOTALS);
        await setStored(wrong, [10, 400, 800_000, 20, 7, 5, 2]);
        await setStored(hidden, [5000, 400, 1, 2000, 500, 900, 400]);
        await setStored(strange, Array(7).fill(77));
        await setStored(unknown, STRONG_TOTALS);

        const all = () => sql("SELECT * FROM score ORDER BY user_id, board_id");
        const before = await all();
        const listed = await sql(checkSql);
        expect(await all()).toEqual(before);
        expect(listed.filter((r) => r.player === wrong.npid)).toEqual([
            { player: wrong.npid, board: "wins", now: 400, would_be: 3, hidden: 0 },
            { player: wrong.npid, board: "experience", now: 800_000, would_be: 900, hidden: 0 },
        ]);
        expect(listed.filter((r) => r.player === hidden.npid)).toEqual([{ player: hidden.npid, board: "experience", now: 1, would_be: 800_000, hidden: 1 }]);
        expect(new Set(listed.map((r) => r.player))).toEqual(new Set([wrong.npid, hidden.npid, strange.npid]));

        await sql(fixSql);
        expect(await sql(checkSql)).toEqual([]);
        expect(await stored(wrong)).toEqual(WEAK_TOTALS);
        expect(await stored(strange)).toEqual(GAME_BOARD_IDS.map((id) => Number(gameTotal(odd, id))));
        expect(await stored(unknown)).toEqual(STRONG_TOTALS);
        expect((await all()).length).toBe(before.length);
        expect((await sql("SELECT leaderboard_hidden AS h FROM account WHERE user_id=?", hidden.userId))[0].h).toBe(1);
    });
});

describe("rows the leaderboard costs", () => {
    it("are few for a match of eight and for a lobby", async () => {
        await sql("DELETE FROM score WHERE communication_id=?", GAME_COM_ID);
        // Sixty players on the boards, of whom eight play.
        const eight = [];
        for (let i = 0; i < 8; i++) eight.push(await gamer({ ...WEAK, XP: 1000 + i }));
        const totalsOf = (i, xp = 0) => WEAK_TOTALS.map((n, id) => (id === 2 ? 1000 + i + xp : n));
        for (const [i, p] of eight.entries()) await setStored(p, totalsOf(i));
        for (let i = 0; i < 52; i++) {
            for (const id of GAME_BOARD_IDS) await sql("INSERT INTO score(communication_id, board_id, user_id, character_id, score, timestamp) VALUES(?, ?, ?, 0, ?, 1)", GAME_COM_ID, id, 900_000 + i, i);
        }
        await inHub((hub) => hub.scores.forgetCachedBoards());
        const host = eight[0];
        const pushed = await rowsUsed(async () => {
            for (const i of eight.keys()) await push(host, totalsOf(i));
        });
        const match = await rowsUsed(() => results(host, eight.map((p) => [p, { Kill: 2, XP: 300, Death: 1, MatchComplete: 1, Assist: 1 }])));
        const lobby = await rowsUsed(() => push(eight[3], [12, 3, 1303, 21, 8, 6, 2]));
        const lobbyAgain = await rowsUsed(() => push(eight[3], [12, 3, 1303, 21, 8, 6, 2]));
        // The first look at each board reads it whole; after that it is in memory until it changes.
        const boards = 7 * 60 * 3;
        expect(pushed.read).toBeLessThan(boards + 56 * 15);
        expect(pushed.written).toBeLessThanOrEqual(7);
        expect(match.read).toBeLessThanOrEqual(8 * 22);
        expect(match.written).toBeLessThanOrEqual(8 * 7);
        expect(lobby.read).toBeLessThanOrEqual(boards + 50);
        expect(lobbyAgain.read).toBeLessThanOrEqual(50);
        expect([lobby.written, lobbyAgain.written]).toEqual([0, 0]);
    });
});
