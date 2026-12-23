import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { Command, ErrorType, Notification } from "../src/protocol.js";
import { distance, HostedRooms, LIMITS, PAIR_BURST, regionsFor } from "../src/hostedrooms.js";
import { getSession, setSession, socketOfNpid } from "../src/session.js";
import { shadnet } from "./client.js";
import { call, closeAll, expectNotification, expectQuiet, settle, userIdOf } from "./helpers.js";
import { inHub } from "./http-helpers.js";
import { createRoom, joinRoom, leaveRoom, newTitle, player } from "./matching-helpers.js";

const LINKS = 4;
const REGIONS = ["japan", "nj-us", "germany", "france", "australia"];

// The relay's balancer, as PurrRelay's answers (and the hosted one's `roomName`).
function relay({ fail = {}, regions = REGIONS } = {}) {
    const asked = [];
    let rooms = 0;
    const answer = async (url, { headers }) => {
        const path = new URL(url).pathname.slice(1);
        asked.push({ path, ...headers });
        const failure = fail[path]?.(headers);
        if (failure) return new Response(failure, { status: 500 });
        if (path === "servers") return Response.json({ servers: regions.map((region) => ({ region, host: `${region}.example` })) });
        if (path === "allocate_ws") return Response.json({ secret: `host-${++rooms}`, udpPortV2: 7778, roomName: `project.${headers.name}` });
        return Response.json({ secret: `client-${rooms}`, udpPortV2: 7778, host: "germany.example", roomName: `project.${headers.name}` });
    };
    return { asked, answer };
}
const use = (r, key = "pk_pub_test") =>
    inHub((hub) => {
        for (const table of ["hosted_room", "hosted_pause"]) hub.ctx.storage.sql.exec(`DELETE FROM ${table}`);
        hub.hostedRooms = new HostedRooms(hub.ctx.storage, { url: "https://relay.example", key });
        hub.hostedRooms.fetch = r.answer;
    });

const linked = (title) => player(title, { features: LINKS });
const ask = async (client, of, lastRoom = "") => (await call(client, Command.AskHostedRoom, shadnet.AskHostedRoomRequest, { accountId: await userIdOf(of.npid), lastRoom })).error;
const told = async (client) => (await expectNotification(client, Notification.HostedRoom, shadnet.NotifyHostedRoom)).body;

async function inOneRoom() {
    const title = newTitle();
    const [a, b] = [await linked(title), await linked(title)];
    const { roomId } = await createRoom(a);
    await joinRoom(b, roomId);
    for (const c of [a, b]) {
        await settle(c);
        c.notifications.length = 0;
    }
    return { title, a, b, roomId };
}

describe("the regions of the hosted relay", () => {
    it("are tried from the one nearest to both players", () => {
        const [rome, newYork, tokyo] = [[42, 12], [41, -74], [36, 140]];
        expect(Math.round(distance(rome, newYork) / 100)).toBeCloseTo(69, -1);
        expect(regionsFor(REGIONS, [rome, rome])[0]).toMatch(/france|germany/);
        expect(regionsFor(REGIONS, [newYork, newYork])[0]).toBe("nj-us");
        expect(regionsFor(REGIONS, [tokyo, tokyo])[0]).toBe("japan");
        expect(["france", "germany", "nj-us"]).toContain(regionsFor(REGIONS, [rome, newYork])[0]);
        expect(regionsFor(["mars", "japan"], [rome, rome])).toEqual(["japan", "mars"]);
        expect(regionsFor(REGIONS, [null, null])).toHaveLength(REGIONS.length);
    });
});

describe("a room on the hosted relay", () => {
    let r;
    beforeEach(() => use((r = relay())));
    afterEach(() => use(relay(), ""));

    it("is opened for two players of a room, each with a secret of their own", async () => {
        const { a, b } = await inOneRoom();
        const [idA, idB] = [await userIdOf(a.npid), await userIdOf(b.npid)];
        expect(await ask(b, a)).toBe(ErrorType.NoError);
        const [toA, toB] = [await told(a), await told(b)];
        expect(Number(toA.accountId)).toBe(idB);
        expect(Number(toB.accountId)).toBe(idA);
        expect(toA).toMatchObject({ relay: "germany.example", port: 7778, isHost: idA < idB });
        expect(toB).toMatchObject({ relay: "germany.example", port: 7778, isHost: idB < idA });
        expect(toA.room).toBe(toB.room);
        expect(toA.room).toMatch(/^project\.fzh-[0-9a-f]{24}$/);
        expect([toA.secret, toB.secret].sort()).toEqual(["client-1", "host-1"]);
        expect((toA.isHost ? toA : toB).secret).toBe("host-1");
        expect(r.asked.map((x) => x.path)).toEqual(["servers", "allocate_ws", "join"]);
        expect(r.asked.every((x) => x.project_key === "pk_pub_test")).toBe(true);

        // The other of the two asks too: it is the same room. Once it is lost, there is another.
        expect(await ask(a, b)).toBe(ErrorType.NoError);
        expect((await told(a)).room).toBe(toA.room);
        await told(b);
        expect(await ask(a, b, toA.room)).toBe(ErrorType.NoError);
        const next = await told(a);
        expect(next.room).not.toBe(toA.room);
        expect((await told(b)).room).toBe(next.room);
        expect(await ask(b, a, toA.room)).toBe(ErrorType.NoError);
        expect((await told(b)).room).toBe(next.room);
        expect(r.asked.filter((x) => x.path === "allocate_ws")).toHaveLength(2);
        closeAll(a, b);
    });

    it("is one, however close together the two ask", async () => {
        const { a, b } = await inOneRoom();
        await Promise.all([ask(a, b), ask(b, a)]);
        expect((await told(a)).room).toBe((await told(b)).room);
        expect(r.asked.filter((x) => x.path === "allocate_ws")).toHaveLength(1);
        closeAll(a, b);
    });

    it("is near the players", async () => {
        const { a, b } = await inOneRoom();
        await inHub((hub) => {
            for (const c of [a, b]) {
                const ws = socketOfNpid(hub.connections, c.npid);
                setSession(ws, { ...getSession(ws), place: [36, 140] });
            }
        });
        await ask(a, b);
        await told(a);
        expect(r.asked.find((x) => x.path === "allocate_ws").region).toBe("japan");
        closeAll(a, b);
    });

    it("is not for players who are not together", async () => {
        const { title, a, b, roomId } = await inOneRoom();
        const stranger = await linked(title);
        expect(await ask(stranger, a)).toBe(ErrorType.NotFound);
        expect(await ask(a, stranger)).toBe(ErrorType.NotFound);
        expect(await ask(a, a)).toBe(ErrorType.NotFound);
        await leaveRoom(b, roomId);
        expect(await ask(b, a)).toBe(ErrorType.NotFound);
        expect(r.asked).toEqual([]);
        closeAll(a, b, stranger);
    });

    it("is not there without a key, or while the operator says so", async () => {
        const { a, b } = await inOneRoom();
        await inHub((hub) => hub.flags.set("hostedRelay", false));
        expect(await ask(a, b)).toBe(ErrorType.NotFound);
        await inHub((hub) => hub.flags.set("hostedRelay", true));
        await use(r, "");
        expect(await ask(a, b)).toBe(ErrorType.NotFound);
        expect(r.asked).toEqual([]);
        closeAll(a, b);
    });

    it("comes from the next region when the first takes no more", async () => {
        await use((r = relay({ fail: { allocate_ws: ({ region }) => (region === "germany" || region === "france" ? "Relay is draining" : "") }, regions: ["germany", "nj-us"] })));
        const { a, b } = await inOneRoom();
        await inHub((hub) => {
            for (const c of [a, b]) {
                const ws = socketOfNpid(hub.connections, c.npid);
                setSession(ws, { ...getSession(ws), place: [42, 12] });
            }
        });
        await ask(a, b);
        await told(a);
        expect(r.asked.filter((x) => x.path === "allocate_ws").map((x) => x.region)).toEqual(["germany", "nj-us"]);
        closeAll(a, b);
    });

    it("does not come when the relay is down, and is asked for again", async () => {
        await use((r = relay({ fail: { servers: () => "down" } })));
        const { a, b } = await inOneRoom();
        expect(await ask(a, b)).toBe(ErrorType.NoError);
        await expectQuiet(a);
        expect(await ask(a, b), "left alone for a moment").toBe(ErrorType.NotFound);
        await use((r = relay()));
        expect(await ask(a, b)).toBe(ErrorType.NoError);
        expect((await told(a)).room).not.toBe("");
        closeAll(a, b);
    });

    it("is not asked of a relay that says the project is over its limits, for a while", async () => {
        await use((r = relay({ fail: { allocate_ws: () => '{"error":"too many","code":"players_exceeded"}' } })));
        const { a, b } = await inOneRoom();
        expect(await ask(a, b)).toBe(ErrorType.NoError);
        await expectQuiet(a);
        expect(await ask(a, b)).toBe(ErrorType.NotFound);
        expect(r.asked.filter((x) => x.path === "allocate_ws")).toHaveLength(1);
        // Also after the object slept.
        expect(await inHub((hub) => new HostedRooms(hub.ctx.storage, { url: "", key: "k" }).available)).toBe(false);
        closeAll(a, b);
    });

    it("is not opened with a player whose connection has just dropped", async () => {
        const { a, b } = await inOneRoom();
        await inHub((hub) => {
            const isAway = hub.connections.isAway.bind(hub.connections);
            const gone = socketOfNpid(hub.connections, b.npid);
            hub.connections.isAway = (ws) => ws === gone || isAway(ws);
        });
        expect(await ask(a, b)).toBe(ErrorType.NotFound);
        await inHub((hub) => {
            delete hub.connections.isAway;
        });
        expect(await ask(a, b)).toBe(ErrorType.NoError);
        closeAll(a, b);
    });

    it("is one of a limited number in an hour", async () => {
        // Each time as after the object slept.
        const given = (pairs) =>
            inHub(async (hub) => {
                hub.ctx.storage.sql.exec("DELETE FROM hosted_room");
                let count = 0;
                let last = "";
                for (const [a, b] of pairs) {
                    const rooms = new HostedRooms(hub.ctx.storage, { url: "https://relay.example/", key: "k" });
                    rooms.fetch = relay().answer;
                    const room = await rooms.open(a, b, last, []);
                    last = room?.name ?? last;
                    count += room ? 1 : 0;
                }
                return count;
            });
        // One pair, however often it asks: a few at once, the others only after a while.
        expect(await given(Array.from({ length: 50 }, () => [1, 2]))).toBe(PAIR_BURST.rooms);
        // One player with everybody.
        expect(await given(Array.from({ length: LIMITS.player + 20 }, (_, i) => [1, 2 + i]))).toBe(LIMITS.player);
        // All of them together.
        expect(await given(Array.from({ length: LIMITS.all + 20 }, (_, i) => [2 * i + 10, 2 * i + 11]))).toBe(LIMITS.all);
    });

    it("is there for two friends who play a whole evening", async () => {
        await inHub((hub) => {
            hub.ctx.storage.sql.exec("DELETE FROM hosted_room");
            const rooms = new HostedRooms(hub.ctx.storage, { url: "", key: "k" });
            const start = 1_800_000_000;
            let given = 0;
            // A lobby every four minutes for five hours; now and then the game has to be started again.
            for (let at = start; at < start + 5 * 3600; at += 240) {
                for (const again of [0, 40]) {
                    if (again && at % 960 !== 0) continue;
                    expect(rooms.mayOpen(1, 2, at + again), `after ${at + again - start} s`).toBe(true);
                    hub.ctx.storage.sql.exec("INSERT INTO hosted_room(at, low, high) VALUES(?, 1, 2)", at + again);
                    given++;
                }
            }
            expect(given).toBeGreaterThan(80);
            hub.ctx.storage.sql.exec("DELETE FROM hosted_room");
        });
    });

    it("counts only the rooms that there were", async () => {
        await inHub(async (hub) => {
            hub.ctx.storage.sql.exec("DELETE FROM hosted_room");
            const rooms = new HostedRooms(hub.ctx.storage, { url: "https://relay.example/", key: "k" });
            rooms.fetch = relay({ fail: { join: () => "down" } }).answer;
            for (let i = 0; i < 10; i++) expect(await rooms.open(1, 2, "", [])).toBe(null);
            expect(hub.ctx.storage.sql.exec("SELECT COUNT(*) AS n FROM hosted_room").one().n).toBe(0);
        });
    });
});
