import { afterEach, describe, expect, it } from "vitest";
import { closeAll, expectQuiet, expectWebApiPush, sql } from "./helpers.js";
import { api, authCode, http, multipart } from "./http-helpers.js";
import { player } from "./storage-helpers.js";

// webapi_routes_authcode.cpp, _entitlements.cpp, _commerce.cpp and _game_custom_data.cpp over HTTP.

import { paidContent } from "../src/http/backend/catalogue.js";

const PAID = [...paidContent].sort();
const PNG = new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 1, 2, 3]);
const clients = [];
afterEach(() => closeAll(...clients.splice(0)));

async function players(n) {
    const out = [];
    for (let i = 0; i < n; i++) out.push(await player());
    clients.push(...out);
    return out;
}

describe("authorization codes", () => {
    const basic = (id, secret = "s") => ({ Authorization: `Basic ${btoa(`${id}:${secret}`)}` });
    const form = (fields) => new URLSearchParams(fields).toString();
    const exchange = (fields, headers = basic("game-client")) => http("POST", "/2.0/oauth/token", { body: form(fields), headers });

    it("redeems a code issued over the socket for an access token", async () => {
        const [a] = await players(1);
        const code = await authCode(a, "game-client", "psn:s2s");
        const r = await exchange({ grant_type: "authorization_code", code, redirect_uri: "orbis://games" });
        expect([r.status, r.headers.get("Cache-Control")]).toEqual([200, "no-store"]);
        expect(r.json).toEqual({ access_token: expect.any(String), token_type: "bearer", expires_in: expect.any(Number), scope: "psn:s2s" });
        const token = r.json.access_token;

        const info = await http("GET", `/2.0/oauth/token/${token}`, { headers: basic("game-client") });
        expect(info.json).toMatchObject({ scopes: "psn:s2s", user_id: String(a.userId), client_id: "game-client", online_id: a.npid, country_code: "US" });
        expect(info.json.user_uuid).toMatch(/^[0-9a-f]{8}-[0-9a-f]{4}-5[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
        expect((await http("GET", `/2.0/oauth/token/${token}`, { headers: basic("game-client") })).json.user_uuid).toBe(info.json.user_uuid);
        expect((await http("GET", `/2.0/oauth/token/${token}`, { headers: basic("other") })).json.error).toBe("invalid_token");
        expect((await http("GET", "/2.0/oauth/token/nothing", { headers: basic("game-client") })).json.error).toBe("invalid_token");
        expect((await http("GET", `/2.0/oauth/token/${token}`)).status).toBe(401);

        const me = await http("GET", "/vl/api/v1/s2s/users/me/info", { headers: { Authorization: `Bearer ${token}` } });
        expect(me.status).toBe(201);
        expect(me.json).toMatchObject({ accountId: String(a.userId), onlineId: a.npid, region: "us", dateOfBirth: "1990/01/01", subaccount: false });
        expect((await http("GET", "/vl/api/v1/s2s/users/me/info")).status).toBe(401);

        const again = await exchange({ grant_type: "authorization_code", code, redirect_uri: "orbis://games" });
        expect([again.status, again.json]).toEqual([400, { error: "invalid_grant", error_description: "Bad Request" }]);
    });

    it("refuses malformed exchanges", async () => {
        const [a] = await players(1);
        const code = await authCode(a, "game-client");
        const errorOf = async (r) => [r.status, r.json.error, r.json.error_code];
        expect(await errorOf(await http("POST", "/2.0/oauth/token?x=1", { body: "" }))).toEqual([400, "invalid_request", 4130]);
        expect(await errorOf(await exchange({}))).toEqual([400, "invalid_request", 4098]);
        expect(await errorOf(await http("POST", "/2.0/oauth/token", { body: "a=1&a=2" }))).toEqual([400, "invalid_request", 4099]);
        expect(await errorOf(await exchange({ grant_type: "client_credentials" }))).toEqual([400, "unauthorized_client", 4151]);
        expect(await errorOf(await exchange({ grant_type: "password" }))).toEqual([400, "unsupported_grant_type", 4152]);
        expect(await errorOf(await exchange({ grant_type: "authorization_code", code }, {}))).toEqual([401, "invalid_client", 4161]);
        expect(await errorOf(await exchange({ grant_type: "authorization_code", redirect_uri: "orbis://games" }))).toEqual([400, "invalid_request", 4098]);
        expect(await errorOf(await exchange({ grant_type: "authorization_code", code, redirect_uri: "x" }))).toEqual([400, "redirect_uri_mismatch", undefined]);
        const viaForm = await exchange({ grant_type: "authorization_code", code, redirect_uri: "orbis://games", client_id: "other" }, {});
        expect(viaForm.json.error).toBe("invalid_grant");
    });
});

describe("entitlements", () => {
    it("gives every account the paid content", async () => {
        const [a] = await players(1);
        const r = await api(a, "GET", "/v1/users/me/entitlements?entitlement_type=service");
        expect(r.json.total_results).toBe(PAID.length);
        expect(r.json.entitlements.map((e) => e.id)).toEqual(PAID.slice(0, 20));
        expect(r.json.entitlements[0]).toEqual({
            active_date: "1970-01-01T00:00:00Z",
            entitlement_type: "service",
            id: PAID[0],
            is_consumable: false,
            use_count: 0,
            use_limit: 0,
        });
        const page = await api(a, "GET", "/v1/users/me/entitlements?entitlement_type=service&size=2&start=1&direction=desc");
        expect([page.json.entitlements.map((e) => e.id), page.json.start, page.json.size]).toEqual([PAID.slice(-3, -1).reverse(), 1, 2]);
        const second = await api(a, "GET", "/v1/users/me/entitlements?entitlement_type=service&size=64&start=64");
        expect(second.json.entitlements.map((e) => e.id)).toEqual(PAID.slice(64, 128));
        expect((await api(a, "GET", `/v1/users/me/entitlements?entitlement_type=service&size=64&start=${PAID.length}`)).json.size).toBe(0);
        expect((await api(a, "GET", "/v1/users/me/entitlements?id=CONTNA,CONTRB")).json.total_results).toBe(2);
        expect((await api(a, "GET", "/v1/users/me/entitlements/CONTNA?fields=active_flag")).json).toMatchObject({ id: "CONTNA", active_flag: true });
        expect((await api(a, "GET", "/v1/users/me/entitlements/NOTHING")).json.error.code).toBe(3161955);
        expect((await api(a, "GET", "/v1/users/me/entitlements")).json.error.code).toBe(3161861);
        expect((await api(a, "GET", "/v1/users/me/entitlements?entitlement_type=other")).status).toBe(400);
        expect((await api(a, "GET", "/v1/users/someone/entitlements?entitlement_type=service")).json.error.code).toBe(3161956);
    });

    it("consumes uses of a consumable entitlement", async () => {
        const [a] = await players(1);
        await sql(
            "INSERT INTO entitlement(user_id, label, active_date, is_consumable, use_limit, entitlement_type) VALUES(?, 'POTION', 0, 1, 3, 'unified')",
            a.userId,
        );
        expect((await api(a, "PUT", "/v1/users/me/entitlements/POTION", { body: { use_count: 2 } })).json).toEqual({ use_limit: 1 });
        const short = await api(a, "PUT", "/v1/users/me/entitlements/POTION", { body: { use_count: 2 } });
        expect([short.status, short.json.error.message]).toEqual([400, "Not enough uses remaining."]);
        expect((await api(a, "PUT", "/v1/users/me/entitlements/CONTNA", { body: { use_count: 1 } })).json.error.message).toBe("Entitlement is not consumable.");
        expect((await api(a, "PUT", "/v1/users/me/entitlements/POTION", { body: { use_count: 0 } })).json.error.code).toBe(3161861);
        expect((await api(a, "PUT", "/v1/users/me/entitlements/POTION", { body: "[]" })).json.error.code).toBe(3161912);
        expect((await api(a, "GET", "/v1/users/me/entitlements/POTION")).json).toMatchObject({ use_count: 2, use_limit: 1, is_consumable: true });
    });
});

describe("commerce", () => {
    it("marks owned products and lists the labels asked for", async () => {
        const [a] = await players(1);
        await sql("INSERT INTO entitlement(user_id, label, active_date, is_consumable, use_limit) VALUES(?, 'POTION', 0, 1, 4)", a.userId);
        const r = await api(a, "GET", "/v1/users/me/container/CONTNA:POTION:NEWONE:CONTNA?useFree=true");
        expect(r.status).toBe(200);
        expect(r.json.map((c) => [c.label, c.skus[0].annotation_name, c.skus[0].annotation, c.skus[0].count_until_expiration])).toEqual([
            ["CONTNA", "RED_BAG", 0x80000000, 0],
            ["POTION", "BLUE_BAG", 0x40000000, 4],
            ["NEWONE", "NONE", 0, 0],
        ]);
        expect(r.json[0].skus[0]).toMatchObject({ display_price: "Free", product_id: expect.stringMatching(/^XX0000-.+_00-CONTNA$/), price: 0 });
        const top = await api(a, "GET", "/v1/users/me/container?size=1000");
        expect(top.json[0]).toMatchObject({ container_type: "category", sort: "static" });
        const labels = top.json[0].links.map((l) => l.label);
        for (const label of [...PAID, "NEWONE", "POTION"]) expect(labels).toContain(label);
        expect(top.json[0].links.find((l) => l.label === "NEWONE").url).toBe("http://shadnet.test/v1/users/me/container/NEWONE");
        expect((await api(a, "GET", "/v1/users/me/container/bad-label")).json.error.code).toBe(3165957);
        expect((await api(a, "GET", "/v1/users/me/container?sort=bogus")).json.error).toEqual({ code: 3165957, message: "Invalid Parameter (sort)" });
        expect((await api(a, "GET", "/v1/users/someone/container")).json.error.code).toBe(3166052);
    });
});

describe("game custom data", () => {
    const message = (to, item = {}) =>
        JSON.stringify({
            toAccountIds: to,
            item: { message: "hi", gameDataDetail: { dataName: "Ghost", dataDescription: "Lap", expireMinutes: 0, availablePlatforms: ["PS4"] }, ...item },
        });
    const send = (from, parts) => api(from, "POST", "/v1/gameCustomData/items", multipart(parts));

    it("sends an item, pushes it and lets the recipient use it once", async () => {
        const [a, b] = await players(2);
        const sent = await send(a, [["message", message([String(b.userId)])], ["game-data-binary-0", "GAME", "application/octet-stream"], ["game-data-thumbnail-0", PNG, "image/png"]]);
        expect([sent.status, sent.text]).toEqual([204, ""]);
        const { push } = await expectWebApiPush(b);
        expect([push.serviceName, push.dataType, push.fromNpid, push.extd]).toEqual([
            "gameCustomData",
            "np:service:gameCustomData",
            a.npid,
            [
                ["fromAccountId", String(a.userId)],
                ["toAccountId", String(b.userId)],
            ],
        ]);

        const list = await api(b, "GET", "/v1/users/me/gameCustomData/items");
        expect(list.json).toMatchObject({ size: 1, start: 0, totalResults: 1, items: [{ dataUsedFlag: false }] });
        const itemId = list.json.items[0].itemId;
        expect(Object.keys(list.json.items[0]).sort()).toEqual(["dataUsedFlag", "itemId", "receivedDate"]);
        expect((await api(a, "GET", "/v1/users/me/gameCustomData/items")).json.totalResults).toBe(0);

        const info = await api(b, "GET", `/v1/users/me/gameCustomData/items/@items?itemIds=${itemId}&fields=@default,message,gameDataDetail`);
        expect(info.json.items).toEqual([
            {
                itemId,
                fromUser: { onlineId: a.npid, accountId: String(a.userId) },
                receivedDate: expect.stringMatching(/Z$/),
                dataUsedFlag: false,
                gameDataDetail: { availablePlatforms: ["PS4"], dataName: "Ghost", dataDescription: "Lap" },
                message: "hi",
            },
        ]);
        expect((await api(b, "GET", `/v1/users/me/gameCustomData/items/${itemId}/message?fields=message`)).json).toEqual({ item: { message: "hi" } });
        const data = await api(b, "GET", `/v1/users/me/gameCustomData/items/${itemId}/gameData`);
        expect([data.headers.get("Content-Type"), data.text]).toEqual(["application/octet-stream", "GAME"]);
        const thumb = await api(b, "GET", `/v1/users/me/gameCustomData/items/${itemId}/thumbnail`);
        expect([thumb.headers.get("Content-Type"), thumb.bytes]).toEqual(["image/png", PNG]);

        expect((await api(b, "PUT", `/v1/users/me/gameCustomData/items/${itemId}`, { body: { dataUsedFlag: false } })).json.error.code).toBe(2118018);
        expect((await api(b, "PUT", `/v1/users/me/gameCustomData/items/${itemId}`, { body: { dataUsedFlag: true } })).status).toBe(204);
        expect((await api(b, "PUT", `/v1/users/me/gameCustomData/items/${itemId}`, { body: { dataUsedFlag: true } })).json.error.code).toBe(2119681);
        expect((await api(b, "GET", `/v1/users/me/gameCustomData/items/${itemId}/gameData`)).json.error.code).toBe(2119681);
        expect((await api(a, "GET", `/v1/users/me/gameCustomData/items/${itemId}/message`)).json.error.code).toBe(2117645);
        expect((await api(b, "GET", "/v1/users/me/gameCustomData/items/abc/message")).json.error.code).toBe(2117892);
        expect((await api(b, "GET", `/v1/users/${a.npid}/gameCustomData/items`)).json.error.code).toBe(2117646);
    });

    it("keeps a link attachment with the item id", async () => {
        const [a, b] = await players(2);
        const url = { attachmentDetail: { type: "url", value: "https://example.test/ghost#top", withItemId: true } };
        expect((await send(a, [["message", message([b.npid], url)], ["game-data-thumbnail-0", PNG]])).status).toBe(204);
        await expectWebApiPush(b);
        const item = (await api(b, "GET", "/v1/users/me/gameCustomData/items?fields=itemId,attachmentDetail")).json.items[0];
        expect(item.attachmentDetail).toEqual({ type: "url", value: `https://example.test/ghost?itemId=${item.itemId}#top` });
        expect((await api(b, "PUT", `/v1/users/me/gameCustomData/items/${item.itemId}`, { body: { dataUsedFlag: true } })).json.error.code).toBe(2119685);
    });

    it("refuses bad items", async () => {
        const [a, b] = await players(2);
        const thumb = ["game-data-thumbnail-0", PNG];
        const game = ["game-data-binary-0", "G"];
        expect((await api(a, "POST", "/v1/gameCustomData/items", { body: "{}" })).json.error.code).toBe(2117952);
        expect((await send(a, [game, thumb])).json.error.code).toBe(2118022);
        expect((await send(a, [["message", message(["nobody_here"])], game, thumb])).json.error.code).toBe(2117644);
        expect((await send(a, [["message", message([])], game, thumb])).json.error.code).toBe(2118019);
        expect((await send(a, [["message", message([b.npid])], game])).json.error).toEqual({ code: 2118022, message: "'game-data-thumbnail-0' parameter required in body" });
        expect((await send(a, [["message", message([b.npid])], thumb])).json.error.code).toBe(2118022);
        const psVita = { gameDataDetail: { dataName: "G", dataDescription: "D", expireMinutes: 0, availablePlatforms: ["PSVITA"] } };
        expect((await send(a, [["message", message([b.npid], psVita)], game, thumb])).json.error.code).toBe(2118018);
        await sql("INSERT INTO friendship(user_id_1, user_id_2, status_user_1, status_user_2) VALUES(?, ?, 2, 0)", Math.min(a.userId, b.userId), Math.max(a.userId, b.userId));
        const blocked = await send(a, [["message", message([b.npid])], game, thumb]);
        expect(blocked.json.error.code).toBe(2118021);
        await expectQuiet(b);
    });
});

describe("request bodies", () => {
    it("refuses a WebAPI body over 4 MiB", async () => {
        const [a] = await players(1);
        const r = await api(a, "POST", "/v1/sessions", { body: new Uint8Array(4 * 1024 * 1024 + 1) });
        expect([r.status, r.json.error.code]).toEqual([413, 2113539]);
    });
});
