import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { uniqueName } from "./client.js";
import { resetLimits, signIn, sql, userIdOf, waitOffline } from "./helpers.js";
import { http, inHub, uniqueIp, withBackendConfig } from "./http-helpers.js";

const KEY = "a".repeat(40);
const auth = (key = KEY) => ({ Authorization: `Bearer ${key}` });
const admin = (method, name, { suffix = "", body, key } = {}) =>
    http(method, `/admin/v1/accounts/${name}${suffix}`, { body, headers: auth(key) });
const register = (onlineId, ip = uniqueIp()) =>
    withBackendConfig({ registerCooldown: 0 }, () => http("POST", "/account/v1/register", { body: { onlineId, password: "p".repeat(43) }, ip }));
const setOpen = (open) =>
    inHub((hub) => {
        hub.backendConfig.gameLogin = open ? "open" : "grant";
    });

beforeEach(async () => {
    await resetLimits();
});

describe("without the secret", () => {
    it("does not exist", async () => {
        const r = await admin("GET", "Anyone1");
        expect([r.status, r.json]).toEqual([404, { error: "not_found" }]);
        expect((await admin("DELETE", "Anyone1")).status).toBe(404);
    });
});

describe("account administration", () => {
    beforeEach(() =>
        inHub((hub) => {
            hub.env.IMPORT_KEY = KEY;
        }));
    afterEach(async () => {
        await setOpen(false);
        await inHub((hub) => {
            delete hub.env.IMPORT_KEY;
        });
    });

    it("wants the key and known routes", async () => {
        expect((await admin("GET", "Anyone1", { key: "x".repeat(40) })).status).toBe(401);
        expect((await http("GET", "/admin/v1/accounts/Anyone1")).status).toBe(401);
        expect((await admin("POST", "Anyone1")).status).toBe(405);
        expect((await admin("GET", "Anyone1", { suffix: "/player" })).status).toBe(405);
        expect((await admin("GET", "Anyone1", { suffix: "/other" })).status).toBe(404);
        expect((await http("GET", "/admin/v1/accounts", { headers: auth() })).status).toBe(404);
    });

    it("answers not_found for an unknown name", async () => {
        expect([(await admin("GET", "Nobody_here")).status, (await admin("DELETE", "Nobody_here")).json]).toEqual([404, { error: "not_found" }]);
        expect((await admin("PUT", "Nobody_here", { suffix: "/player", body: { Rank: 2 } })).status).toBe(404);
    });

    it("keeps an account off the leaderboards, and lets it back on without its old scores", async () => {
        const name = `Lb_${uniqueName("a")}`;
        expect((await register(name)).status).toBe(201);
        const userId = await userIdOf(name);
        const put = (body, who = name.toLowerCase()) => admin("PUT", who, { suffix: "/leaderboard", body });
        const scores = async () => (await sql("SELECT COUNT(*) AS n FROM score WHERE user_id=?", userId))[0].n;
        await sql("INSERT INTO score(communication_id, board_id, user_id, character_id, score, timestamp) VALUES('ADMINLB00_00', 0, ?, 0, 10000000, 1)", userId);

        expect((await admin("GET", name)).json.leaderboardHidden).toBe(false);
        const hidden = await put({ hidden: true });
        expect([hidden.status, hidden.json]).toEqual([200, { onlineId: name, leaderboardHidden: true }]);
        expect((await admin("GET", name)).json.leaderboardHidden).toBe(true);
        expect(await scores()).toBe(1);

        expect((await put({ hidden: false })).json).toEqual({ onlineId: name, leaderboardHidden: false });
        expect(await scores()).toBe(0);

        // The statements of docs/self-hosting.md, and the one that finds who was given 10,000,000 experience.
        await admin("PUT", name, { suffix: "/player", body: { Rank: 50, XP: 10_000_000, Coins: 10_000_000 } });
        await sql("UPDATE account SET leaderboard_hidden=1 WHERE user_id IN (SELECT CAST(unique_net_id AS INTEGER) FROM backend_player WHERE json_extract(data,'$.XP')>=10000000)");
        expect((await admin("GET", name)).json.leaderboardHidden).toBe(true);
        await sql("UPDATE account SET leaderboard_hidden=0 WHERE username=? COLLATE NOCASE", name.toUpperCase());
        expect((await admin("GET", name)).json.leaderboardHidden).toBe(false);
        for (const body of [{}, { hidden: 1 }, []]) expect((await put(body)).status).toBe(400);
        expect((await put({ hidden: true }, "Nobody_here")).status).toBe(404);
    });

    it("sets the player before the first login, and the game finds it", async () => {
        const name = `Pl_${uniqueName("a")}`;
        expect((await register(name)).status).toBe(201);
        const userId = await userIdOf(name);
        const put = await admin("PUT", name.toLowerCase(), { suffix: "/player", body: { Rank: 7, XP: 10000000, Coins: 20000 } });
        expect(put.status).toBe(200);
        expect(put.json).toMatchObject({ uniqueNetId: String(userId), nickname: name, Rank: 7, XP: 10000000, Coins: 20000 });
        expect(put.json.updatedAt).toMatch(/Z$/);

        await setOpen(true);
        const ip = uniqueIp();
        const login = await http("POST", "/parse/functions/login", { body: { uniqueNetId: String(userId), nickname: name }, ip });
        expect(login.json.result.playerStatsId).toBe(put.json.objectId);
        const stats = await http("GET", `/parse/classes/PlayerStats/${put.json.objectId}`, { ip });
        expect(stats.json.results[0]).toMatchObject({ Rank: 7, XP: 10000000, Coins: 20000 });
        const buy = await http("POST", "/parse/functions/purchaseProduct", { body: { playerStatsId: put.json.objectId, productId: "Primary002" }, ip });
        expect(buy.json.result.coins).toBe(5000);

        const again = await admin("PUT", name, { suffix: "/player", body: { Coins: 1 } });
        expect([again.json.objectId, again.json.Rank, again.json.Coins]).toEqual([put.json.objectId, 7, 1]);

        const shown = await admin("GET", name.toUpperCase());
        expect(shown.json).toEqual({ onlineId: name, userId, backendAccount: true, player: again.json, purchases: 1, leaderboardHidden: false });
        expect(shown.text).not.toMatch(/hash|salt|token|email/i);
    });

    it("refuses protected fields and bodies that are not an object", async () => {
        const name = `Pr_${uniqueName("b")}`;
        expect((await register(name)).status).toBe(201);
        const r = await admin("PUT", name, { suffix: "/player", body: { Rank: 3, objectId: "x" } });
        expect([r.status, r.json.error]).toEqual([400, "protected_field"]);
        expect((await admin("PUT", name, { suffix: "/player", body: [1] })).status).toBe(400);
        expect((await admin("PUT", name, { suffix: "/player", body: "nope" })).status).toBe(400);
        expect((await admin("GET", name)).json.player).toBeNull();
    });

    it("deletes an account, its player and purchases, and frees the name", async () => {
        const name = `De_${uniqueName("c")}`;
        expect((await register(name)).status).toBe(201);
        const userId = await userIdOf(name);
        const put = await admin("PUT", name, { suffix: "/player", body: { Rank: 7 } });
        const objectId = put.json.objectId;
        await inHub((hub) => {
            hub.backend.addPurchase(objectId, "Primary002");
            hub.backend.addPurchase(objectId, "Perk001");
            hub.backend.storeAvatar(name, new Uint8Array([1, 2, 3]));
            hub.backend.grant(String(userId), name, "192.0.2.9", 600);
            hub.backend.openSession(objectId, String(userId), "192.0.2.9", 600);
        });
        const client = await signIn({ npid: name, password: "p".repeat(43) });

        const r = await admin("DELETE", name.toLowerCase());
        expect([r.status, r.json]).toEqual([200, { onlineId: name, account: true, backendAccount: true, player: true, purchases: 2 }]);
        await waitOffline(name);
        client.close();
        expect(await sql("SELECT 1 FROM account WHERE user_id=?", userId)).toEqual([]);
        expect(await sql("SELECT 1 FROM backend_account WHERE online_id_lower=?", name.toLowerCase())).toEqual([]);
        expect(await sql("SELECT 1 FROM backend_avatar WHERE online_id_lower=?", name.toLowerCase())).toEqual([]);
        expect(await sql("SELECT 1 FROM backend_player WHERE object_id=?", objectId)).toEqual([]);
        expect(await sql("SELECT 1 FROM backend_purchase WHERE object_id=?", objectId)).toEqual([]);
        expect(await sql("SELECT 1 FROM backend_grant WHERE account_id=?", String(userId))).toEqual([]);
        expect(await sql("SELECT 1 FROM backend_session WHERE account_id=?", String(userId))).toEqual([]);
        expect((await admin("GET", name)).status).toBe(404);

        expect((await register(name)).status).toBe(201);
        const shown = await admin("GET", name);
        expect(shown.json).toEqual({ onlineId: name, userId: await userIdOf(name), backendAccount: true, player: null, purchases: 0, leaderboardHidden: false });
    });

    it("deletes whichever side exists", async () => {
        const onlyBackend = `Ob_${uniqueName("d")}`;
        await inHub((hub) => hub.backend.addAccount(onlyBackend));
        expect((await admin("GET", onlyBackend)).json).toEqual({ onlineId: onlyBackend, userId: null, backendAccount: true, player: null, purchases: 0, leaderboardHidden: false });
        expect((await admin("DELETE", onlyBackend)).json).toEqual({ onlineId: onlyBackend, account: false, backendAccount: true, player: false, purchases: 0 });

        const onlyShadnet = `Os_${uniqueName("e")}`;
        expect((await register(onlyShadnet)).status).toBe(201);
        await sql("DELETE FROM backend_account WHERE online_id_lower=?", onlyShadnet.toLowerCase());
        expect((await admin("DELETE", onlyShadnet)).json).toEqual({ onlineId: onlyShadnet, account: true, backendAccount: false, player: false, purchases: 0 });
        expect((await admin("GET", onlyShadnet)).status).toBe(404);
    });
});
