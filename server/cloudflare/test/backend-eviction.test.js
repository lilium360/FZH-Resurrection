import { evictDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { plainPng } from "../src/http/backend/avatar.js";
import { hubStub, uniqueName } from "./client.js";
import { signIn, sql, userIdOf } from "./helpers.js";
import { api, authCode, http, tokenOf, uniqueIp } from "./http-helpers.js";

// Everything the backend keeps lives in the object's SQLite: an eviction loses none of it.

describe("eviction", () => {
    it("keeps the account, the coins, the purchases and the avatar", async () => {
        const name = `Ev${uniqueName("e")}`.slice(0, 16);
        const password = "A".repeat(43);
        const ip = uniqueIp();
        expect((await http("POST", "/account/v1/register", { body: { onlineId: name, password }, ip })).status).toBe(201);
        const client = await signIn({ npid: name, password });
        client.npid = name;
        client.userId = await userIdOf(name);
        expect((await http("POST", "/account/v1/play", { body: { code: await authCode(client) }, ip })).status).toBe(200);
        const login = await http("POST", "/parse/functions/login", { body: { uniqueNetId: String(client.userId) }, ip });
        const pid = login.json.result.playerStatsId;
        await http("PUT", `/parse/classes/PlayerStats/${pid}`, { body: { Rank: 7, Coins: 20000 }, ip });
        expect((await http("POST", "/parse/functions/purchaseProduct", { body: { playerStatsId: pid, productId: "Primary002" }, ip })).json).toEqual({
            result: { coins: 5000, productId: "Primary002" },
        });
        const png = await plainPng("evicted");
        const token = await tokenOf(client.userId);
        expect((await http("PUT", `/a/${name}.png`, { body: png, headers: { Authorization: `Bearer ${token}` } })).status).toBe(200);

        await evictDurableObject(hubStub());

        expect((await http("GET", `/account/v1/names/${name.toLowerCase()}`, { ip: uniqueIp() })).json).toEqual({ onlineId: name });
        const stats = await http("GET", `/parse/classes/PlayerStats/${pid}`, { ip });
        expect([stats.status, stats.json.results[0].Coins, stats.json.results[0].Rank, stats.json.results[0].nickname]).toEqual([200, 5000, 7, name]);
        const receipts = await http("POST", "/parse/functions/getReceiptsByCategory", { body: { category: "", playerStatsId: pid }, ip });
        expect(receipts.json.result.map((r) => r.productId)).toContain("Primary002");
        const avatar = await http("GET", `/a/${name}.png`);
        expect([avatar.headers.get("X-Avatar-Placeholder"), avatar.bytes]).toEqual([null, png]);
        expect((await sql("SELECT COUNT(*) AS n FROM backend_purchase WHERE object_id=?", pid))[0].n).toBe(1);

        const owned = await api(client, "GET", "/v1/users/me/container/CONTNA");
        expect(owned.json[0].skus[0].annotation_name).toBe("RED_BAG");
        const ents = await api(client, "GET", "/v1/users/me/entitlements?entitlement_type=service");
        expect(ents.json.total_results).toBeGreaterThan(64);
        client.close();
    });
});
