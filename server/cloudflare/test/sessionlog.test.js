import { evictDurableObject, runInDurableObject } from "cloudflare:test";
import { exports } from "cloudflare:workers";
import { describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { getSession, setSession } from "../src/session.js";
import { hubStub } from "./client.js";
import { connect, loginPayload, newAccount, signIn, sql, userIdOf } from "./helpers.js";
import { http, uniqueIp } from "./http-helpers.js";

const DAY = 86400;
const now = () => Math.floor(Date.now() / 1000);
const stats = (days) => exports.Status.sessionStats(days);

const rowsOf = (userId) => sql("SELECT * FROM session_log WHERE user_id=? ORDER BY ended, reason", userId);

async function waitRows(userId, n) {
    for (let i = 0; i < 100; i++) {
        const rows = await rowsOf(userId);
        if (rows.length >= n) return rows;
        await new Promise((r) => setTimeout(r, 20));
    }
    throw new Error(`no session_log row for ${userId}`);
}

// Waits until the object has handled the close of every socket from `ip`.
async function waitGone(ip) {
    for (let i = 0; i < 100; i++) {
        const open = await runInDurableObject(hubStub(), (hub) => hub.ctx.getWebSockets().some((ws) => getSession(ws).peerAddr === ip));
        if (!open) return;
        await new Promise((r) => setTimeout(r, 20));
    }
    throw new Error(`a socket from ${ip} is still open`);
}

const serverSocket = (hub, npid) => hub.ctx.getWebSockets().find((ws) => getSession(ws).npid === npid);

async function signedIn(fields = {}) {
    const account = await newAccount();
    const ip = uniqueIp();
    const client = await signIn(account, fields, { "CF-Connecting-IP": ip });
    return { account, client, ip, userId: await userIdOf(account.npid) };
}

const insert = (userId, ended, seconds, titleId = "", reason = "close") =>
    sql(
        "INSERT INTO session_log(user_id, started, ended, seconds, title_id, reason) VALUES(?, ?, ?, ?, ?, ?)",
        userId,
        ended - seconds,
        ended,
        seconds,
        titleId,
        reason,
    );

describe("session log", () => {
    it("writes one row when a signed-in session closes, with its start kept across an eviction", async () => {
        const before = now();
        const { account, client, userId } = await signedIn({ titleId: "CUSA12345_00" });
        const started = await runInDurableObject(hubStub(), (hub) => {
            const ws = serverSocket(hub, account.npid);
            const s = getSession(ws);
            s.started -= 125;
            setSession(ws, s);
            return s.started;
        });
        expect(started + 125).toBeGreaterThanOrEqual(before);
        expect(started + 125).toBeLessThanOrEqual(now());

        await evictDurableObject(hubStub());
        client.close();
        const [row] = await waitRows(userId, 1);
        expect(row).toMatchObject({ user_id: userId, started, title_id: "CUSA12345_00", reason: "close" });
        expect(row.seconds).toBe(row.ended - row.started);
        expect(row.seconds).toBeGreaterThanOrEqual(125);
        expect(row.seconds).toBeLessThan(135);
        await new Promise((r) => setTimeout(r, 100));
        expect(await rowsOf(userId)).toHaveLength(1);
    });

    it("writes nothing for a socket that never signs in", async () => {
        const [{ n }] = await sql("SELECT COUNT(*) AS n FROM session_log");
        const ip = uniqueIp();
        const client = await connect({ "CF-Connecting-IP": ip });
        client.close();
        await waitGone(ip);
        expect((await sql("SELECT COUNT(*) AS n FROM session_log"))[0].n).toBe(n);
    });

    it("records an error end with its reason, once", async () => {
        const { account, client, ip, userId } = await signedIn();
        await runInDurableObject(hubStub(), (hub) => hub.webSocketError(serverSocket(hub, account.npid)));
        client.close();
        await waitGone(ip);
        const rows = await rowsOf(userId);
        expect(rows.map((r) => [r.reason, r.title_id])).toEqual([["error", ""]]);
    });

    it("still ends the session when the log cannot be written", async () => {
        const { account, client, ip, userId } = await signedIn();
        await runInDurableObject(hubStub(), (hub) => {
            hub.sessionLog.record = () => {
                throw new Error("disk full");
            };
        });
        client.close();
        await waitGone(ip);
        await runInDurableObject(hubStub(), (hub) => {
            delete hub.sessionLog.record;
        });
        const again = await connect();
        const reply = await again.request(Command.Login, loginPayload({ npid: account.npid, password: account.password }));
        expect(reply.error).toBe(ErrorType.NoError);
        again.close();
        expect(await waitRows(userId, 1)).toHaveLength(1);
    });

    it("records server closes and a sign-in over another account's session", async () => {
        const first = await signedIn({ titleId: "CUSA00001_00" });
        const other = await newAccount();
        const reply = await first.client.request(Command.Login, loginPayload({ npid: other.npid, password: other.password }));
        expect(reply.error).toBe(ErrorType.NoError);
        const [replaced] = await waitRows(first.userId, 1);
        expect(replaced).toMatchObject({ reason: "replaced", title_id: "CUSA00001_00" });

        first.client.ws.send("text");
        await waitGone(first.ip);
        const [closed] = await waitRows(await userIdOf(other.npid), 1);
        expect(closed).toMatchObject({ reason: "server", title_id: "" });
        expect(await rowsOf(first.userId)).toHaveLength(1);
    });

    it("drops rows older than 90 days, at most once an hour", async () => {
        const t = now();
        const ghost = 900000001;
        await insert(ghost, t - 91 * DAY, 60);
        await insert(ghost, t - 89 * DAY, 60);
        await runInDurableObject(hubStub(), (hub) => {
            hub.sessionLog.prunedAt = 0;
        });
        const a = await signedIn();
        a.client.close();
        await waitRows(a.userId, 1);
        expect((await rowsOf(ghost)).map((r) => r.ended)).toEqual([t - 89 * DAY]);

        await insert(ghost, t - 95 * DAY, 60);
        const b = await signedIn();
        b.client.close();
        await waitRows(b.userId, 1);
        expect(await rowsOf(ghost)).toHaveLength(2);
    });

    it("sums sessions per UTC day, newest first", async () => {
        await sql("DELETE FROM session_log");
        const today = Math.floor(now() / DAY);
        const at = (daysAgo, second) => (today - daysAgo) * DAY + second;
        await insert(1, at(1, 40000), 600, "CUSA00001_00");
        await insert(1, at(1, 50000), 300);
        await insert(2, at(1, 86399), 1200, "CUSA00001_00", "error");
        await insert(3, at(3, 0), 90);
        await insert(4, at(7, 100), 6000, "CUSA00002_00");

        const week = await stats(7);
        expect(week.map((d) => d.day)).toEqual(
            Array.from({ length: 7 }, (_, i) => new Date((today - i) * DAY * 1000).toISOString().slice(0, 10)),
        );
        const empty = { sessions: 0, gameSessions: 0, players: 0, totalMinutes: 0, averageMinutes: 0, longestMinutes: 0 };
        expect(week[0]).toEqual({ day: week[0].day, ...empty });
        expect(week[1]).toEqual({
            day: week[1].day,
            sessions: 3,
            gameSessions: 2,
            players: 2,
            totalMinutes: 35,
            averageMinutes: 11.7,
            longestMinutes: 20,
        });
        expect(week[2]).toEqual({ day: week[2].day, ...empty });
        expect(week[3]).toMatchObject({ sessions: 1, gameSessions: 0, players: 1, totalMinutes: 1.5, averageMinutes: 1.5, longestMinutes: 1.5 });
        expect(week.slice(4).every((d) => d.sessions === 0)).toBe(true);
        expect(await stats()).toEqual(week);

        const eight = await stats(8);
        expect(eight[7]).toMatchObject({ sessions: 1, gameSessions: 1, players: 1, totalMinutes: 100, longestMinutes: 100 });
    });

    it("caps the number of days to 1..90", async () => {
        expect(await stats(500)).toHaveLength(90);
        expect(await stats(0)).toHaveLength(1);
        expect(await stats(-4)).toHaveLength(1);
        expect(await stats("x")).toHaveLength(7);
        expect(Object.keys((await stats(1))[0]).sort()).toEqual(
            ["averageMinutes", "day", "gameSessions", "longestMinutes", "players", "sessions", "totalMinutes"],
        );
    });

    it("is not answered over HTTP", async () => {
        for (const [path, sibling] of [
            ["/status/v1/sessionStats", "/status/v1/no-such-thing"],
            ["/status/sessionStats", "/status/no-such-thing"],
            ["/sessionStats", "/no-such-thing"],
            ["/session_log", "/no-such-thing"],
        ]) {
            const [r, unknown] = [await http("GET", path), await http("GET", sibling)];
            expect([r.status, r.text], path).toEqual([unknown.status, unknown.text]);
            expect(r.text).not.toContain("totalMinutes");
        }
    });
});
