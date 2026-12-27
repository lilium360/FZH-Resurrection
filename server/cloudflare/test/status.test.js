import { runInDurableObject } from "cloudflare:test";
import { exports } from "cloudflare:workers";
import { describe, expect, it } from "vitest";
import { getSession, setSession } from "../src/session.js";
import { hubStub } from "./client.js";
import { closeAll, connect, loggedIn, newAccount, waitOffline } from "./helpers.js";
import { http, uniqueIp } from "./http-helpers.js";
import { createRoom, newTitle, player } from "./matching-helpers.js";

const summary = () => exports.Status.summary();

const counts = async () => {
    const { at, ...rest } = await summary();
    return rest;
};

// The protocol refuses a second login of a signed-in account, so the second session is made by
// copying the first one's state onto an anonymous socket.
async function secondSession(npid) {
    const ip = uniqueIp();
    const client = await connect({ "CF-Connecting-IP": ip });
    await runInDurableObject(hubStub(), (hub) => {
        const sockets = hub.ctx.getWebSockets();
        const signedIn = sockets.find((ws) => getSession(ws).npid === npid);
        const anonymous = sockets.find((ws) => !getSession(ws).authenticated && getSession(ws).peerAddr === ip);
        setSession(anonymous, { ...getSession(signedIn), peerAddr: ip });
    });
    return client;
}

describe("status summary", () => {
    it("counts nothing when no one is connected", async () => {
        const result = await summary();
        expect(Object.keys(result).sort()).toEqual(["at", "playersOnline", "rooms", "sessions"]);
        expect(result).toMatchObject({ playersOnline: 0, sessions: 0, rooms: 0 });
        expect(new Date(result.at).toISOString()).toBe(result.at);
    });

    it("counts one account on two sessions as one player", async () => {
        const account = await newAccount();
        const { client } = await loggedIn(account);
        const second = await secondSession(account.npid);
        expect(await counts()).toEqual({ playersOnline: 1, sessions: 2, rooms: 0 });
        closeAll(client, second);
        await waitOffline(account.npid);
        expect(await counts()).toEqual({ playersOnline: 0, sessions: 0, rooms: 0 });
    });

    it("leaves out sockets that are connected but not signed in", async () => {
        const anonymous = await connect();
        const account = await newAccount();
        const { client } = await loggedIn(account);
        expect(await counts()).toEqual({ playersOnline: 1, sessions: 1, rooms: 0 });
        closeAll(anonymous, client);
        await waitOffline(account.npid);
    });

    it("counts open matching rooms", async () => {
        const title = newTitle();
        const [a, b] = [await player(title), await player(title)];
        await createRoom(a);
        expect(await counts()).toEqual({ playersOnline: 2, sessions: 2, rooms: 1 });
        closeAll(a, b);
        await waitOffline(a.npid);
        await waitOffline(b.npid);
        expect(await counts()).toEqual({ playersOnline: 0, sessions: 0, rooms: 0 });
    });

    it("is not answered over HTTP", async () => {
        // Each path answers as an unknown sibling under the same prefix does.
        for (const [path, sibling] of [
            ["/status/v1/summary", "/status/v1/no-such-thing"],
            ["/status/summary", "/status/no-such-thing"],
            ["/summary", "/no-such-thing"],
        ]) {
            const [r, unknown] = [await http("GET", path), await http("GET", sibling)];
            expect([r.status, r.text], path).toEqual([unknown.status, unknown.text]);
            expect(r.text).not.toContain("playersOnline");
        }
    });
});

describe("status over HTTP", () => {
    it("tells the launcher how many players are online, and nothing else", async () => {
        const r = await http("GET", "/status/v1/players", { ip: uniqueIp() });
        expect([r.status, r.headers.get("Cache-Control")]).toEqual([200, "max-age=120"]);
        expect(Object.keys(r.json)).toEqual(["playersOnline"]);
        expect(Number.isInteger(r.json.playersOnline) && r.json.playersOnline >= 0).toBe(true);
        const post = await http("POST", "/status/v1/players", { ip: uniqueIp() });
        expect([post.status, post.headers.get("Allow")]).toEqual([405, "GET"]);
    });

    it("has nothing else there: launchers up to 0.8.0 ask for a list of relays", async () => {
        expect((await http("GET", "/status/v1/relays", { ip: uniqueIp() })).status).toBe(404);
        expect((await http("GET", "/status")).status).toBe(200);
    });
});
