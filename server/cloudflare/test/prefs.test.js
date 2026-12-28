import { afterEach, describe, expect, it, vi } from "vitest";
import selfHosting from "../../../docs/self-hosting.md?raw";
import { Loss, lossOf } from "../src/http/backend/prefs.js";
import { closeAll, sql } from "./helpers.js";
import { gameLogin, http, inHub, rowsUsed, uniqueIp } from "./http-helpers.js";
import { player } from "./storage-helpers.js";

// A profile of `length` characters with the named properties, as the game writes it.
function profile(length, ...names) {
    const head = ["  WF", "FWPlayerProgression", "CharacterCustomization", ...names, "SaveGameSchemaVersion"].join("\0") + "\0";
    return btoa(head.padEnd((length / 4) * 3, "\x01"));
}
// The sizes of real ones: played for weeks, its next save, a new player's first save and the one after its first lobby.
const FULL = profile(43484, "CustomLoadouts", "bHasCompletedTutorial");
const EDITED = profile(42000, "CustomLoadouts", "bHasCompletedTutorial");
const NEW = profile(7628);
const NEW_IN_LOBBY = profile(22504, "CustomLoadouts");
const DAY = 86400;

const clients = [];
afterEach(() => {
    closeAll(...clients.splice(0));
    vi.restoreAllMocks();
});

async function signedIn() {
    vi.spyOn(console, "warn").mockImplementation(() => {});
    const client = await player();
    clients.push(client);
    const ip = uniqueIp();
    const id = await gameLogin(client, ip);
    const call = (name, body) => http("POST", `/parse/functions/${name}`, { body: { playerStatsId: id, ...body }, ip });
    return {
        client,
        id,
        save: async (data) => {
            const r = await call("setUserPrefs", { data });
            expect([r.status, r.json.result.success]).toEqual([200, true]);
        },
        send: (data) => call("setUserPrefs", { data }),
        read: async () => (await call("getUserPrefs")).json.result,
        // A login is told by when its session ends, so another one needs another millisecond.
        again: async () => {
            await new Promise((r) => setTimeout(r, 5));
            expect(await gameLogin(client, ip)).toBe(id);
        },
        kept: async () => (await sql("SELECT user_prefs, kept_at, refused_login FROM backend_prefs_previous WHERE unique_net_id=?", String(client.userId)))[0] ?? null,
    };
}

describe("what a save loses", () => {
    it("tells a new player's profile, a much poorer one and an ordinary change", () => {
        expect(lossOf(undefined, NEW)).toBe(Loss.None);
        expect(lossOf("", NEW)).toBe(Loss.None);
        expect(lossOf(NEW, NEW_IN_LOBBY)).toBe(Loss.None);
        expect(lossOf(NEW_IN_LOBBY, FULL)).toBe(Loss.None);
        expect(lossOf(FULL, EDITED)).toBe(Loss.None);
        expect(lossOf(FULL, NEW)).toBe(Loss.All);
        expect(lossOf(NEW_IN_LOBBY, NEW)).toBe(Loss.All);
        expect(lossOf(FULL, "")).toBe(Loss.All);
        expect(lossOf(FULL, NEW_IN_LOBBY)).toBe(Loss.Some);
        expect(lossOf(EDITED, profile(41000, "CustomLoadouts"))).toBe(Loss.Some);
        expect(lossOf("not base64!", "short")).toBe(Loss.Some);
    });
});

describe("saving the profile", () => {
    it("stores ordinary saves and keeps no copy of them", async () => {
        const p = await signedIn();
        for (const prefs of [NEW, NEW_IN_LOBBY, FULL, EDITED, FULL]) {
            await p.save(prefs);
            expect(await p.read()).toBe(prefs);
        }
        expect(await p.kept()).toBeNull();
    });

    it("does not store a new player's profile over a full one, nor what the same login saves next", async () => {
        const p = await signedIn();
        await p.save(FULL);
        await p.save(NEW);
        expect(await p.read()).toBe(FULL);
        await p.save(NEW_IN_LOBBY);
        await p.save("");
        expect(await p.read()).toBe(FULL);
        expect((await p.kept()).user_prefs).toBe(FULL);

        await p.again();
        expect(await p.read()).toBe(FULL);
        await p.save(EDITED);
        expect(await p.read()).toBe(EDITED);
    });

    it("stores it when the next login sends it again, and keeps the full one", async () => {
        const p = await signedIn();
        await p.save(FULL);
        await p.save(NEW);
        await p.again();
        await p.save(NEW);
        expect(await p.read()).toBe(NEW);
        await p.save(NEW_IN_LOBBY);
        expect(await p.read()).toBe(NEW_IN_LOBBY);
        // Another loss does not put the poorer profile in the place of the full one.
        await p.again();
        await p.save(NEW);
        expect(await p.read()).toBe(NEW);
        expect((await p.kept()).user_prefs).toBe(FULL);
    });

    it("refuses it again when the last time was long ago", async () => {
        const p = await signedIn();
        await p.save(FULL);
        await p.save(NEW);
        await sql("UPDATE backend_prefs_previous SET refused_login=refused_login-? WHERE unique_net_id=?", 8 * DAY, String(p.client.userId));
        await p.save(EDITED);
        await p.save(NEW);
        expect(await p.read()).toBe(EDITED);
    });

    it("stores a much poorer profile that is not a new player's, and keeps the earlier one", async () => {
        const p = await signedIn();
        await p.save(FULL);
        await p.save(NEW_IN_LOBBY);
        expect(await p.read()).toBe(NEW_IN_LOBBY);
        expect(await p.kept()).toMatchObject({ user_prefs: FULL, refused_login: null });
        // A kept profile makes room after a month.
        await sql("UPDATE backend_prefs_previous SET kept_at=? WHERE unique_net_id=?", new Date(Date.now() - 31 * DAY * 1000).toISOString(), String(p.client.userId));
        await p.save(profile(12000, "CustomLoadouts"));
        expect((await p.kept()).user_prefs).toBe(NEW_IN_LOBBY);
    });

    it("takes a profile of 256 KB and no more, and can keep one", async () => {
        const p = await signedIn();
        const largest = profile(256 * 1024, "CustomLoadouts");
        expect(largest.length).toBe(256 * 1024);
        await p.save(largest);
        expect(await p.read()).toBe(largest);
        expect((await p.send(`${largest}A`)).status).toBe(400);
        expect(await p.read()).toBe(largest);
        await p.save(NEW_IN_LOBBY);
        expect((await p.kept()).user_prefs).toBe(largest);
    });

    it("forgets the kept profile with the player", async () => {
        const p = await signedIn();
        await p.save(FULL);
        await p.save(NEW);
        await inHub((hub) => hub.backend.deletePlayer(String(p.client.userId)));
        expect(await p.kept()).toBeNull();
    });
});

describe("putting the earlier profile back", () => {
    // The statements an operator pastes into Data Studio, from the document itself.
    const [restore, list] = [...selfHosting.split("## A player's earlier profile")[1].split("\n## ")[0].matchAll(/```sql\r?\n([\s\S]*?)```/g)].map((m) => m[1]);

    it("changes the profile of that player only", async () => {
        const [p, other] = [await signedIn(), await signedIn()];
        for (const each of [p, other]) {
            await each.save(FULL);
            await each.save(NEW_IN_LOBBY);
        }
        await inHub((hub) => {
            const record = hub.backend.player(String(p.client.userId));
            hub.backend.savePlayer({ ...record, XP: 1234, Coins: 5 });
        });
        expect((await sql(list)).find((r) => r.username === p.client.npid)).toMatchObject({ kept: FULL.length, now: NEW_IN_LOBBY.length });

        await sql(restore.replace("<Online ID>", p.client.npid.toUpperCase()));
        expect(await p.read()).toBe(FULL);
        expect(await other.read()).toBe(NEW_IN_LOBBY);
        expect(await inHub((hub) => hub.backend.player(String(p.client.userId)))).toMatchObject({ objectId: p.id, XP: 1234, Coins: 5 });
        await p.save(EDITED);
        expect(await p.read()).toBe(EDITED);
    });

    it("changes nothing for a player without one", async () => {
        const p = await signedIn();
        await p.save(FULL);
        await sql(restore.replace("<Online ID>", p.client.npid));
        expect(await p.read()).toBe(FULL);
    });
});

describe("rows a save costs", () => {
    it("are those of before, but for a save that loses much", async () => {
        const p = await signedIn();
        await p.save(FULL);
        const ordinary = await rowsUsed(() => p.save(EDITED));
        const refused = await rowsUsed(() => p.save(NEW));
        const refusedAgain = await rowsUsed(() => p.save(NEW_IN_LOBBY));
        await p.again();
        const stored = await rowsUsed(() => p.save(NEW));
        expect(refused.read - ordinary.read).toBeLessThanOrEqual(3);
        expect(refused.written).toBeLessThanOrEqual(ordinary.written);
        expect(refusedAgain.written).toBeLessThan(ordinary.written);
        expect(stored.read - ordinary.read).toBeLessThanOrEqual(3);
        expect(stored.written - ordinary.written).toBeLessThanOrEqual(1);
    });
});
