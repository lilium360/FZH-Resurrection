import { runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { trophyUnixSeconds } from "../src/trophies.js";
import { hubStub } from "./client.js";
import { sql } from "./helpers.js";
import { errCom, newComId, num, okCom, player, send, shadnet } from "./storage-helpers.js";

const unlock = (client, comId, trophyId, timestamp = 0) =>
    send(client, Command.UnlockTrophy, comId, shadnet.UnlockTrophyRequest, { trophyId, timestamp });

const sync = (client, comId, trophies) =>
    okCom(client, Command.SyncTrophies, comId, shadnet.SyncTrophiesRequest, { trophies }, shadnet.SyncTrophiesReply);

const held = (reply) => reply.trophies.map((t) => [t.trophyId, num(t.timestamp)]);

const stored = (userId, comId) =>
    sql("SELECT trophy_id, earned_at FROM user_trophies WHERE user_id=? AND communication_id=? ORDER BY trophy_id", userId, comId);

describe("trophies", () => {
    it("keeps the first unlock time of a trophy", async () => {
        const a = await player();
        const comId = newComId();
        expect((await unlock(a, comId, 4, 1700000000)).error).toBe(ErrorType.NoError);
        expect((await unlock(a, comId, 4, 1800000000)).error).toBe(ErrorType.NoError);
        expect(await stored(a.userId, comId)).toEqual([{ trophy_id: 4, earned_at: 1700000000 }]);
        expect(held(await sync(a, comId, []))).toEqual([[4, 1700000000]]);
        a.close();
    });

    it("reads the client time in any of its units", async () => {
        const a = await player();
        const comId = newComId();
        const unix = 1700000000;
        const ce = (BigInt(unix) + 62135596800n) * 1000000n;
        const times = [unix, unix * 1000, `${unix}000000`, ce.toString(), `${unix}000000000`];
        for (const [i, t] of times.entries()) expect((await unlock(a, comId, i, t)).error).toBe(ErrorType.NoError);
        expect((await stored(a.userId, comId)).map((r) => r.earned_at)).toEqual(times.map(() => unix));

        const before = Math.floor(Date.now() / 1000);
        await unlock(a, comId, 10, 0);
        const [now] = await sql("SELECT earned_at FROM user_trophies WHERE user_id=? AND communication_id=? AND trophy_id=10", a.userId, comId);
        expect(now.earned_at).toBeGreaterThanOrEqual(before - 1);
        expect(trophyUnixSeconds(5n * 10n ** 19n - 1n, 42)).toBe(42);
        a.close();
    });

    it("cuts the communication id at its first NUL and refuses bad input", async () => {
        const a = await player();
        expect((await unlock(a, "NPWR55555\u0000XY", 1, 1700000000)).error).toBe(ErrorType.NoError);
        expect(await stored(a.userId, "NPWR55555")).toEqual([{ trophy_id: 1, earned_at: 1700000000 }]);

        expect((await unlock(a, "", 1)).error).toBe(ErrorType.InvalidInput);
        expect((await unlock(a, newComId(), 4096)).error).toBe(ErrorType.InvalidInput);
        expect((await unlock(a, newComId(), -1)).error).toBe(ErrorType.InvalidInput);
        const comId = newComId();
        const tooMany = Array.from({ length: 1025 }, (_, i) => ({ trophyId: i % 4096, timestamp: 1 }));
        expect(await errCom(a, Command.SyncTrophies, comId, shadnet.SyncTrophiesRequest, { trophies: tooMany })).toBe(ErrorType.InvalidInput);
        expect(
            await errCom(a, Command.SyncTrophies, comId, shadnet.SyncTrophiesRequest, { trophies: [{ trophyId: 1 }, { trophyId: 5000 }] }),
        ).toBe(ErrorType.InvalidInput);
        expect(await stored(a.userId, comId)).toEqual([]);
        a.close();
    });

    it("merges a sync with what the account holds and answers sorted", async () => {
        const a = await player();
        const comId = newComId();
        await unlock(a, comId, 7, 1600000000);
        const reply = await sync(a, comId, [
            { trophyId: 9, timestamp: 1700000009 },
            { trophyId: 7, timestamp: 1700000007 },
            { trophyId: 0, timestamp: 1700000000 },
        ]);
        expect(held(reply)).toEqual([
            [0, 1700000000],
            [7, 1600000000],
            [9, 1700000009],
        ]);
        const other = await player();
        expect(held(await sync(other, comId, []))).toEqual([]);
        a.close();
        other.close();
    });

    it("answers Unsupported while trophies are off", async () => {
        const a = await player();
        const comId = newComId();
        await runInDurableObject(hubStub(), (hub) => {
            hub.config.trophiesEnabled = false;
        });
        try {
            expect((await unlock(a, comId, 1)).error).toBe(ErrorType.Unsupported);
            expect(await errCom(a, Command.SyncTrophies, comId, shadnet.SyncTrophiesRequest, {})).toBe(ErrorType.Unsupported);
        } finally {
            await runInDurableObject(hubStub(), (hub) => {
                hub.config.trophiesEnabled = true;
            });
        }
        expect(await stored(a.userId, comId)).toEqual([]);
        a.close();
    });
});
