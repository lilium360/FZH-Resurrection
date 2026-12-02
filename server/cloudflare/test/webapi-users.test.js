import { afterEach, describe, expect, it } from "vitest";
import { closeAll, expectQuiet, expectWebApiPush, sql } from "./helpers.js";
import { api, http } from "./http-helpers.js";
import { makeFriends, player } from "./storage-helpers.js";

// webapi_routes_users.cpp, _profile.cpp, _identity.cpp and _presence.cpp over HTTP.

const npIdOf = (onlineId) => btoa(`${onlineId}@`);
const clients = [];
afterEach(() => closeAll(...clients.splice(0)));

async function players(n) {
    const out = [];
    for (let i = 0; i < n; i++) out.push(await player());
    clients.push(...out);
    return out;
}

async function friends() {
    const [a, b] = await players(2);
    await makeFriends(a, b);
    return [a, b];
}

describe("authentication", () => {
    it("asks for a valid bearer token", async () => {
        const missing = await http("GET", "/v1/users/me/blocks");
        expect([missing.status, missing.json]).toEqual([401, { error: { code: 0x80920002, message: "Missing Authorization header" } }]);
        expect(missing.text).toBe(`{"error":{"code":${0x80920002},"message":"Missing Authorization header"}}`);
        expect((await http("GET", "/v1/users/me/blocks", { headers: { Authorization: "Basic x" } })).json.error.message).toBe(
            "Authorization scheme must be Bearer",
        );
        expect((await http("GET", "/v1/users/me/blocks", { headers: { Authorization: "Bearer nope" } })).json.error.code).toBe(0x80920001);
    });

    it("answers an unknown endpoint with the missing handler", async () => {
        for (const [method, path] of [
            ["GET", "/v1/nothing"],
            ["DELETE", "/v1/users/me/entitlements"],
            ["GET", "/v2/accounts/map/onlineId2accountId"],
        ]) {
            const r = await http(method, path);
            expect([r.status, r.json], `${method} ${path}`).toEqual([404, { error: { code: 0x80920005, message: "Endpoint not implemented" } }]);
        }
    });

    it("answers /status without a token", async () => {
        const r = await http("GET", "/status");
        expect([r.status, r.text, r.headers.get("Content-Type")]).toEqual([200, '{"ok":true,"service":"shadnet-webapi"}', "application/json"]);
    });
});

describe("users", () => {
    it("lists friends with their presence", async () => {
        const [a, b] = await friends();
        const r = await api(a, "GET", "/v1/users/me/friendList?friendStatus=friend&presenceType=primary&fields=@default,personalDetail");
        expect(r.status).toBe(200);
        expect(r.json).toMatchObject({ start: 0, size: 1, totalResults: 1 });
        expect(r.json.friendList[0]).toMatchObject({
            user: { onlineId: b.npid, accountId: String(b.userId) },
            npId: npIdOf(b.npid),
            region: "us",
            personalDetail: { displayName: b.npid },
            presence: { onlineStatus: "online", primaryInfo: { onlineStatus: "online", platform: "PS4" } },
        });
        b.close();
        const missing = await api(a, "GET", "/v1/users/me/friendList");
        expect([missing.status, missing.json.error.code]).toEqual([400, 2105605]);
        expect((await api(a, "GET", "/v1/users/me/friendList?friendStatus=blocked")).json.error.code).toBe(2105601);
        expect((await api(a, "GET", "/v1/users/me/friendList?friendStatus=friend&sort=onlineStatus")).json.error.code).toBe(2105601);
        expect((await api(a, "GET", `/v1/users/${b.npid}/friendList?friendStatus=friend`)).json.error.code).toBe(2105358);
    });

    it("lists friends by account id and friend online id lists", async () => {
        const [a, b] = await friends();
        expect((await api(a, "GET", `/v1/users/${b.npid}/friends`)).json).toEqual({
            friends: [String(a.userId)],
            totalItemCount: 1,
            nextOffset: 0,
            previousOffset: 0,
        });
        expect((await api(a, "GET", "/v1/users/no_such_user/friends")).status).toBe(404);
        expect((await api(a, "GET", `/v1/friendOnlineIdLists?accountIds=${a.userId}`)).json).toEqual({
            friendOnlineIdLists: [
                { user: { onlineId: a.npid, accountId: String(a.userId) }, friendOnlineIdLists: [{ onlineId: b.npid, accountId: String(b.userId) }] },
            ],
        });
        expect((await api(a, "GET", "/v1/friendOnlineIdLists")).status).toBe(400);
    });

    it("lists blocked users", async () => {
        const [a, b] = await players(2);
        expect((await api(a, "GET", "/v1/users/me/blockList")).json).toEqual({ blockList: [], start: 0, size: 0, totalResults: 0 });
        expect((await api(a, "GET", "/v1/users/me/blockingUsers")).json).toEqual({ blockingUsers: [], start: 0, size: 0, totalResults: 0 });
        expect((await api(a, "GET", "/v1/users/me/blocks")).json).toEqual({ blockList: [], totalItemCount: 0, nextOffset: 0, previousOffset: 0 });
        expect((await api(a, "GET", `/v1/users/${b.userId}/blocks`)).status).toBe(403);
    });

    it("answers the verified accounts and the communication restriction", async () => {
        const [a] = await players(1);
        const r = await api(a, "GET", "/v1/users/me/verifiedAccountsByTitle?avatarSizes=s,m");
        expect(r.json).toMatchObject({ totalResults: 1, verifiedUsers: [{ accountId: String(a.userId), onlineId: a.npid, isOfficiallyVerified: true }] });
        expect((await api(a, "GET", "/v1/users/me/verifiedAccountsByTitle?limit=0")).json.verifiedUsers).toEqual([]);
        expect((await api(a, "GET", "/v3/users/me/communication/restriction/status")).json).toEqual({ restricted: false });
    });
});

describe("profiles", () => {
    it("answers a profile and a list of them", async () => {
        const [a, b] = await friends();
        const own = await api(a, "GET", "/v1/users/me/profile?fields=user,npId,relation,presence");
        expect(own.json).toEqual({
            user: { onlineId: a.npid, accountId: String(a.userId) },
            npId: npIdOf(a.npid),
            relation: "me",
            presence: { primaryInfo: expect.objectContaining({ onlineStatus: "online", platform: "PS4" }) },
        });
        const other = await api(a, "GET", `/v1/users/${b.userId}/profile?fields=relation,personalDetail`);
        expect(other.json).toEqual({ relation: "friend" });
        const list = await api(a, "GET", `/v1/profiles?onlineId=${b.npid},nobody_here`);
        expect(list.json).toMatchObject({ size: 1, profiles: [{ user: { onlineId: b.npid }, region: "us", aboutMe: "", languagesUsed: [] }] });
        expect((await api(a, "GET", "/v1/profiles")).json.error.code).toBe(2105605);
        expect((await api(a, "GET", "/v1/users/nobody_here/profile")).status).toBe(404);
        expect((await api(a, "GET", "/v1/users/me/profile/personalDetail/isAvailable")).json).toEqual({});
        expect((await api(a, "GET", `/v1/users/${b.npid}/profile/personalDetail/isAvailable`)).status).toBe(403);
    });
});

describe("identity", () => {
    it("maps online ids and account ids", async () => {
        const [a, b] = await players(2);
        const toIds = await api(a, "POST", "/v2/accounts/map/onlineId2accountId", { body: [b.npid, "1bad", "nobody_here"] });
        expect(toIds.json).toEqual([{ accountId: String(b.userId), onlineId: b.npid }]);
        const toNames = await api(a, "POST", "/v2/accounts/map/accountId2onlineId", { body: [String(a.userId), 0, "x"] });
        expect(toNames.json).toEqual([{ accountId: String(a.userId), onlineId: a.npid }]);
        expect((await api(a, "POST", "/v2/accounts/map/accountId2onlineId", { body: {} })).json.error.code).toBe(2113920);
        expect((await api(a, "POST", "/v2/accounts/map/accountId2onlineId", { body: [] })).json.error.code).toBe(2113923);
    });

    it("maps one online id, at a time when asked", async () => {
        const [a, b] = await players(2);
        const r = await api(a, "GET", `/v2/accounts/map/onlineId2accountId/${b.npid.toUpperCase()}`);
        expect(r.text).toBe(`{"accountId":"${b.userId}","isCurrent":true,"isRecycled":false,"npId":"${npIdOf(b.npid)}","onlineId":"${b.npid}"}`);
        const later = await api(a, "GET", `/v2/accounts/map/onlineId2accountId/${b.npid}?asOf=2100-01-01T00:00:00%2B0100`);
        expect(later.json).toEqual({ accountId: String(b.userId), isCurrent: true, npId: npIdOf(b.npid), onlineId: b.npid });
        expect((await api(a, "GET", `/v2/accounts/map/onlineId2accountId/${b.npid}?asOf=2000-01-01T00:00:00Z`)).status).toBe(404);
        expect((await api(a, "GET", `/v2/accounts/map/onlineId2accountId/${b.npid}?asOf=yesterday`)).status).toBe(400);
        expect((await api(a, "GET", "/v2/accounts/map/onlineId2accountId/1bad")).status).toBe(400);
        expect((await api(a, "GET", "/v2/accounts/map/onlineId2accountId/nobody_here")).status).toBe(404);
    });
});

describe("presence", () => {
    it("pushes a status to the connected friends and answers it back", async () => {
        const [a, b] = await friends();
        const put = await api(a, "PUT", "/v1/users/me/presence/gameStatus?notificationWithData=true", { body: { gameStatus: "Lobby" } });
        expect([put.status, put.text]).toEqual([204, ""]);
        const { push } = await expectWebApiPush(b);
        expect(push).toMatchObject({
            serviceName: "inGamePresence",
            dataType: "np:service:presence:gameStatus",
            fromNpid: a.npid,
            toNpid: b.npid,
            fromAccountId: a.userId,
            toAccountId: b.userId,
        });
        expect(new TextDecoder().decode(push.data)).toBe('{"gameStatus":"Lobby"}');

        await api(a, "PUT", "/v1/users/me/presence/inGamePresence", { body: { gameStatus: "Match", gameData: "AAEC" } });
        const pushes = [(await expectWebApiPush(b)).push, (await expectWebApiPush(b)).push];
        expect(pushes.map((p) => [p.dataType, new TextDecoder().decode(p.data)])).toEqual([
            ["np:service:presence:gameStatus", '{"gameStatus":"Match"}'],
            ["np:service:presence:gameData", '{"gameData":"AAEC"}'],
        ]);
        expect(await sql("SELECT game_status, game_data, notify_with_data FROM webapi_presence WHERE user_id=?", a.userId)).toEqual([
            { game_status: "Match", game_data: "AAEC", notify_with_data: 1 },
        ]);

        const read = await api(b, "GET", `/v1/users/${a.npid}/presence?type=platform&presenceDetail=true`);
        expect(read.json).toEqual({
            npId: npIdOf(a.npid),
            presence: { onlineStatus: "online", platform: "PS4", platformInfoList: [expect.objectContaining({ onlineStatus: "online", platform: "PS4" })] },
        });

        const del = await api(a, "DELETE", "/v1/users/me/presence/gameData");
        expect(del.status).toBe(204);
        const cleared = (await expectWebApiPush(b)).push;
        expect([cleared.dataType, cleared.data.length]).toEqual(["np:service:presence:gameData", 0]);
        await api(a, "DELETE", "/v1/users/me/presence/gameStatus");
        expect((await expectWebApiPush(b)).push.dataType).toBe("np:service:presence:gameStatus");
        await expectQuiet(b);
    });

    it("refuses bad requests and non-friends", async () => {
        const [a, b, c] = await players(3);
        await makeFriends(a, b);
        expect((await api(a, "PUT", "/v1/users/me/presence/gameStatus", { body: {} })).json.error.code).toBe(2105605);
        expect((await api(a, "PUT", "/v1/users/me/presence/gameData", { body: { localizedGameStatus: [] } })).status).toBe(400);
        expect((await api(a, "PUT", `/v1/users/${b.npid}/presence/gameData`, { body: { gameData: "x" } })).status).toBe(403);
        expect((await api(a, "GET", `/v1/users/${b.npid}/presence`)).json.error.code).toBe(2105605);
        expect((await api(a, "GET", `/v1/users/${b.npid}/presence?type=other`)).json.error.code).toBe(2105601);
        expect((await api(a, "GET", `/v1/users/${b.npid}/presence?type=primary&platform=PS4`)).status).toBe(400);
        expect((await api(a, "GET", `/v1/users/${c.npid}/presence?type=primary`)).json.error.code).toBe(2107904);
        expect((await api(a, "GET", "/v1/users/me/presence?type=incontext")).json).toEqual({
            npId: npIdOf(a.npid),
            presence: { onlineStatus: "online", incontextInfoList: [] },
        });
        await expectQuiet(b);
    });

    it("forgets the presence when the session ends", async () => {
        const [a] = await players(1);
        await api(a, "PUT", "/v1/users/me/presence/gameData", { body: { gameData: "x" } });
        expect((await sql("SELECT COUNT(*) AS n FROM webapi_presence WHERE user_id=?", a.userId))[0].n).toBe(1);
        a.close();
        for (let i = 0; i < 50 && (await sql("SELECT COUNT(*) AS n FROM webapi_presence WHERE user_id=?", a.userId))[0].n > 0; i++) {
            await new Promise((r) => setTimeout(r, 20));
        }
        expect((await sql("SELECT COUNT(*) AS n FROM webapi_presence WHERE user_id=?", a.userId))[0].n).toBe(0);
    });
});
