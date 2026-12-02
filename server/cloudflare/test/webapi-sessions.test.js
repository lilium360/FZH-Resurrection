import { evictDurableObject } from "cloudflare:test";
import { afterEach, describe, expect, it } from "vitest";
import { hubStub } from "./client.js";
import { closeAll, expectQuiet, expectWebApiPush, sql, waitOffline } from "./helpers.js";
import { api, multipart } from "./http-helpers.js";
import { makeFriends, player } from "./storage-helpers.js";

// webapi_routes_session.cpp over HTTP: sessions, their data and invitations.

const text = (bytes) => new TextDecoder().decode(bytes);
const clients = [];
afterEach(() => closeAll(...clients.splice(0)));

async function players(n) {
    const out = [];
    for (let i = 0; i < n; i++) out.push(await player());
    clients.push(...out);
    return out;
}

const request = (fields = {}) =>
    JSON.stringify({ sessionType: "owner-migration", sessionPrivacy: "public", sessionMaxUser: 4, availablePlatforms: ["PS4"], ...fields });

async function createSession(client, fields = {}, extra = []) {
    const r = await api(client, "POST", "/v1/sessions", multipart([["session-request", request(fields)], ...extra]));
    expect(r.status, r.text).toBe(200);
    expect(r.json.sessionId).toMatch(/^001-[0-9a-f-]{36}$/);
    return r.json.sessionId;
}

const extd = (push) => Object.fromEntries(push.extd);

describe("sessions", () => {
    it("creates a session with its data and answers it", async () => {
        const [a, b] = await players(2);
        const id = await createSession(a, { sessionName: "Room", localizedSessionNames: [{ npLanguage: "it", sessionName: "Stanza" }] }, [
            ["session-data", "DATA"],
            ["changeable-session-data", "CHG"],
        ]);
        const info = await api(b, "GET", `/v1/sessions/${id}?fields=@default,members,sessionLockFlag`);
        expect(info.json).toEqual({
            sessionPrivacy: "public",
            sessionMaxUser: 4,
            sessionType: "owner-migration",
            sessionName: "Room",
            sessionCreateTimestamp: expect.any(Number),
            sessionCreator: { onlineId: a.npid, accountId: String(a.userId) },
            availablePlatforms: ["PS4"],
            members: [{ accountId: String(a.userId), onlineId: a.npid, platform: "PS4" }],
            sessionLockFlag: false,
        });
        expect((await api(b, "GET", `/v1/sessions/${id}?npLanguage=it`)).json.sessionName).toBe("Stanza");
        const data = await api(b, "GET", `/v1/sessions/${id}/sessionData`);
        expect([data.status, data.headers.get("Content-Type"), data.text]).toEqual([200, "application/octet-stream", "DATA"]);
        expect((await api(b, "GET", `/v1/sessions/${id}/changeableSessionData`)).text).toBe("CHG");
        expect((await api(b, "PUT", `/v1/sessions/${id}/changeableSessionData`, { body: "NEW" })).json.error.code).toBe(2114563);
        expect((await api(a, "PUT", `/v1/sessions/${id}/changeableSessionData`, { body: "NEW" })).status).toBe(204);
        expect((await api(b, "GET", `/v1/sessions/${id}/changeableSessionData`)).text).toBe("NEW");
        expect((await api(a, "PUT", `/v1/sessions/${id}/changeableSessionData`, { body: "x".repeat(1025) })).status).toBe(400);
    });

    it("refuses bad creation requests", async () => {
        const [a] = await players(1);
        expect((await api(a, "POST", "/v1/sessions", { body: "{}" })).json.error.code).toBe(2113920);
        expect((await api(a, "POST", "/v1/sessions/", multipart([["other", "{}"]]))).json.error.code).toBe(2113926);
        expect((await api(a, "POST", "/v1/sessions", multipart([["session-request", "nope"]]))).json.error.code).toBe(2113920);
        expect((await api(a, "POST", "/v1/sessions", multipart([["session-request", request({ sessionType: "x" })]]))).json.error.code).toBe(2113922);
        expect((await api(a, "POST", "/v1/sessions", multipart([["session-request", request({ availablePlatforms: ["PS5"] })]]))).status).toBe(400);
        expect((await api(a, "POST", "/v1/sessions", multipart([["session-request", request({ index: 64 })]]))).status).toBe(400);
    });

    it("lets members join, lists them and pushes the events", async () => {
        const [a, b, c] = await players(3);
        const id = await createSession(a, { sendNotificationFlag: true, sessionMaxUser: 2 });
        const own = (await expectWebApiPush(a)).push;
        expect([own.serviceName, own.dataType, extd(own).sessionId]).toEqual(["sessionInvitation", "np:service:session:game:join:to:member", id]);

        expect((await api(b, "POST", `/v1/sessions/${id}/members?index=1`)).status).toBe(204);
        const joined = (await expectWebApiPush(a)).push;
        expect([joined.dataType, joined.fromNpid, extd(joined)]).toEqual([
            "np:service:session:game:join:to:member",
            b.npid,
            { fromAccountId: String(b.userId), fromPlatform: "PS4", toAccountId: String(a.userId), sessionId: id },
        ]);
        expect((await api(b, "POST", `/v1/sessions/${id}/members?index=2`)).json.error.code).toBe(2114565);
        expect((await api(c, "POST", `/v1/sessions/${id}/members`)).json.error.code).toBe(2114561);
        expect((await api(c, "POST", "/v1/sessions/001-nothing/members")).status).toBe(404);

        expect((await api(c, "GET", `/v1/sessions/${id}/members`)).json).toEqual({
            members: [
                { accountId: String(a.userId), onlineId: a.npid, platform: "PS4" },
                { accountId: String(b.userId), onlineId: b.npid, platform: "PS4" },
            ],
        });
        expect((await api(c, "GET", `/v1/users/${b.npid}/sessions?fields=sessionId,index,priority`)).json).toEqual({
            sessions: [{ sessionId: id, index: 1, priority: 49 }],
            start: 0,
            size: 1,
            totalResults: 1,
        });
        expect((await api(c, "GET", `/v1/users/@users/sessions?accountIds=${a.userId},${c.userId}&fields=sessionId,memberCount`)).json).toEqual({
            users: [{ onlineId: a.npid, accountId: String(a.userId), sessions: [{ sessionId: id, memberCount: 2 }] }],
        });
        expect((await api(c, "GET", "/v1/users/@users/sessions")).status).toBe(400);
    });

    it("hides private sessions from strangers and shows them to friends of members", async () => {
        const [a, friend, stranger] = await players(3);
        await makeFriends(a, friend);
        const id = await createSession(a, { sessionPrivacy: "private" }, [["session-data", "D"]]);
        expect((await api(stranger, "GET", `/v1/sessions/${id}`)).json.error.code).toBe(2114560);
        expect((await api(stranger, "GET", `/v1/sessions/${id}/sessionData`)).status).toBe(403);
        expect((await api(stranger, "GET", `/v1/users/${a.npid}/sessions`)).json.sessions).toEqual([]);
        expect((await api(friend, "GET", `/v1/sessions/${id}`)).status).toBe(200);
        expect((await api(friend, "GET", `/v1/sessions/${id}/sessionData`)).text).toBe("D");
        expect((await api(friend, "GET", "/v1/users/me/friends/sessions?fields=sessionId,friends,memberCount")).json).toEqual({
            sessions: [{ sessionId: id, memberCount: 1, friends: [{ onlineId: a.npid, accountId: String(a.userId), platform: "PS4" }] }],
            start: 0,
            size: 1,
            totalResults: 1,
        });
        expect((await api(friend, "GET", "/v1/users/me/friends/sessions?sessionApplicationType=party")).json.totalResults).toBe(0);
    });

    it("updates, leaves and deletes sessions", async () => {
        const [a, b] = await players(2);
        const id = await createSession(a, { sessionType: "owner-bind", sendNotificationFlag: true });
        await expectWebApiPush(a);
        await api(b, "POST", `/v1/sessions/${id}/members`);
        await expectWebApiPush(a);
        expect((await api(b, "PUT", `/v1/sessions/${id}`, { body: { sessionName: "x" } })).json.error.code).toBe(2114562);
        expect((await api(a, "PUT", `/v1/sessions/${id}`, { body: { sessionPrivacy: "private", sessionLockFlag: true } })).status).toBe(204);
        expect((await expectWebApiPush(a)).push.dataType).toBe("np:service:session:game:update:to:member");
        expect((await expectWebApiPush(b)).push.dataType).toBe("np:service:session:game:update:to:member");
        expect((await api(b, "GET", `/v1/sessions/${id}?fields=sessionLockFlag`)).json).toEqual({ sessionLockFlag: true });
        expect((await api(a, "PUT", "/v1/sessions/001-nothing", { body: {} })).status).toBe(404);

        expect((await api(b, "DELETE", `/v1/sessions/${id}/members/${a.npid}`)).json.error.code).toBe(2114560);
        expect((await api(b, "DELETE", `/v1/sessions/${id}/members/me`)).status).toBe(204);
        for (const c of [a, b]) expect((await expectWebApiPush(c)).push.dataType).toBe("np:service:session:game:remove:to:member");
        expect((await api(a, "DELETE", `/v1/sessions/${id}/members/nobody_here`)).status).toBe(204);
        expect((await api(b, "DELETE", `/v1/sessions/${id}`)).json.error.code).toBe(2114562);
        expect((await api(a, "DELETE", `/v1/sessions/${id}`)).status).toBe(204);
        expect((await api(a, "GET", `/v1/sessions/${id}`)).status).toBe(404);
        await expectQuiet(a);
        await expectQuiet(b);
    });

    it("drops a disconnected member and keeps sessions across an eviction", async () => {
        const [a, b] = await players(2);
        const id = await createSession(a, { sendNotificationFlag: true });
        await expectWebApiPush(a);
        await api(b, "POST", `/v1/sessions/${id}/members`);
        await expectWebApiPush(a);
        await evictDurableObject(hubStub());
        expect((await api(a, "GET", `/v1/sessions/${id}/members`)).json.members.length).toBe(2);
        b.close();
        await waitOffline(b.npid);
        const left = (await expectWebApiPush(a)).push;
        expect([left.dataType, left.fromNpid]).toEqual(["np:service:session:game:remove:to:member", b.npid]);
        expect((await api(a, "GET", `/v1/sessions/${id}/members`)).json.members.map((m) => m.onlineId)).toEqual([a.npid]);
        a.close();
        await waitOffline(a.npid);
        expect(await sql("SELECT session_id FROM webapi_session WHERE session_id=?", id)).toEqual([]);
    });
});

describe("invitations", () => {
    it("invites, pushes the invitation and lets the invitee use it once", async () => {
        const [a, b] = await players(2);
        const id = await createSession(a, { sessionPrivacy: "private", sessionName: "Room" }, [["session-data", "SESSION"]]);
        const sent = await api(a, "POST", `/v1/sessions/${id}/invitations`, multipart([["invitation-request", JSON.stringify({ to: [String(b.userId)], message: "come" })]]));
        expect(sent.status).toBe(204);
        const { push } = await expectWebApiPush(b);
        const invitationId = extd(push).invitationId;
        expect(invitationId).toMatch(/^002-[0-9a-f-]{36}$/);
        expect([push.serviceName, push.dataType, extd(push).sessionId]).toEqual(["sessionInvitation", "np:service:invitation", id]);
        expect(JSON.parse(text(push.data))).toEqual({
            invitationId,
            sessionId: id,
            receivedDate: expect.stringMatching(/Z$/),
            fromUser: { onlineId: a.npid, accountId: String(a.userId) },
        });

        expect((await api(b, "GET", `/v1/sessions/${id}`)).status).toBe(200);
        expect((await api(b, "GET", "/v1/users/me/invitations?fields=sessionId,fromUser")).json).toEqual({
            invitations: [{ invitationId, usedFlag: false, sessionId: id, fromUser: { onlineId: a.npid, accountId: String(a.userId) } }],
            start: 0,
            size: 1,
            totalResult: 1,
        });
        const one = await api(b, "GET", `/v1/users/me/invitations/${invitationId}?fields=@default,session,members`);
        expect(one.json).toMatchObject({
            expired: false,
            usedFlag: false,
            message: "come",
            availablePlatforms: ["PS4"],
            session: { sessionId: id, sessionName: "Room", sessionPrivacy: "private", members: [{ onlineId: a.npid }] },
        });
        expect((await api(a, "GET", `/v1/users/me/invitations/${invitationId}`)).status).toBe(404);
        expect((await api(b, "GET", `/v1/users/me/invitations/${invitationId}/invitationData`)).text).toBe("SESSION");
        expect((await api(b, "PUT", `/v1/users/me/invitations/${invitationId}`, { body: { usedFlag: false } })).status).toBe(400);
        expect((await api(b, "PUT", `/v1/users/me/invitations/${invitationId}`, { body: { usedFlag: true } })).status).toBe(204);
        expect((await api(b, "PUT", `/v1/users/me/invitations/${invitationId}`, { body: { usedFlag: true } })).json.error.code).toBe(2115584);
        expect((await api(b, "GET", `/v1/users/me/invitations/${invitationId}/invitationData`)).status).toBe(404);
    });

    it("serves the invitation's own data and refuses bad requests", async () => {
        const [a, b] = await players(2);
        const id = await createSession(a);
        const body = multipart([
            ["invitation-request", JSON.stringify({ to: [b.npid] })],
            ["invitation-data", "INV"],
        ]);
        const sent = await api(a, "POST", `/v1/sessions/${id}/invitations`, body);
        expect(sent.status, sent.text).toBe(204);
        const invitationId = extd((await expectWebApiPush(b)).push).invitationId;
        expect((await api(b, "GET", `/v1/users/me/invitations/${invitationId}/invitationData`)).text).toBe("INV");
        expect((await api(a, "POST", `/v1/sessions/${id}/invitations`, multipart([["invitation-request", '{"to": ["nobody_here"]}']]))).json.error.code).toBe(2113923);
        expect((await api(a, "POST", `/v1/sessions/${id}/invitations`, multipart([["other", "{}"]]))).json.error.code).toBe(2113926);
        expect((await api(a, "POST", "/v1/sessions/001-nothing/invitations", multipart([["invitation-request", `{"to": ["${b.userId}"]}`]]))).status).toBe(404);
        await expectQuiet(b);
    });
});
