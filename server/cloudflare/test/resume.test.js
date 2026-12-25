import { evictDurableObject, runDurableObjectAlarm, runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { AWAY_SECONDS, LAUNCHER_SILENT_SECONDS, SILENT_SECONDS } from "../src/connections.js";
import { Command, ErrorType, Notification, PacketType } from "../src/protocol.js";
import { decodeBody, hubStub, packet, protoPayload, shadnet } from "./client.js";
import { closeAll, connect, expectNotification, expectQuiet, loginPayload, newAccount, notification, ok, signIn, sql, userIdOf, waitOffline } from "./helpers.js";
import { Event, createRoom, expectEvent, joinRoom, leaveRoom, newTitle, num, player, roomEvent, search } from "./matching-helpers.js";

const FEATURES = 3;
const HOME = { "CF-Connecting-IP": "198.51.100.1" };
const ELSEWHERE = { "CF-Connecting-IP": "198.51.100.2" };
const inHub = (fn) => runInDurableObject(hubStub(), fn);

// A player whose client can resume: `token` is the one its login got.
async function resumable(title, { ctxId = 1, headers = HOME } = {}) {
    const account = await newAccount();
    const client = await connect(headers);
    const reply = decodeBody(shadnet.LoginReply, await client.request(Command.Login, loginPayload({ npid: account.npid, password: account.password, titleId: title, features: FEATURES })));
    expect(reply).toMatchObject({ resumed: false, resumeSeconds: AWAY_SECONDS });
    expect(reply.resumeToken).toHaveLength(32);
    await ok(client, Command.ContextStart, shadnet.ContextStartRequest, { ctxId });
    return Object.assign(client, { account, npid: account.npid, title, token: reply.resumeToken });
}

async function drop(client) {
    client.close();
    await waitOffline(client.npid);
}

// Signs in with the token again: the new connection and the decoded reply. `last` is the number of the
// last notification that arrived.
async function comeBack(old, { headers = HOME, token = old.token, last = 0 } = {}) {
    const client = await connect(headers);
    client.nextId = old.nextId;
    const answer = await client.request(Command.Login, loginPayload({ npid: old.npid, password: old.account.password, titleId: old.title, features: FEATURES, resumeToken: token, lastNotification: last }));
    const reply = answer.error === ErrorType.NoError ? decodeBody(shadnet.LoginReply, answer) : null;
    return { client: Object.assign(client, { account: old.account, npid: old.npid, title: old.title, token }), error: answer.error, reply };
}

// The time a player may be away is over.
async function expire() {
    await inHub((hub) => {
        for (const away of hub.connections.away.values()) away.until = 1;
    });
    await runDurableObjectAlarm(hubStub());
}

const say = (client, roomId, text) =>
    ok(client, Command.SendRoomMessage, shadnet.SendRoomMessageRequest, { roomId, castType: 1, msg: new TextEncoder().encode(text) });
const heard = async (client) => {
    const n = await notification(client);
    expect(n.command).toBe(Notification.RoomMessage);
    return { number: Number(n.packetId), text: new TextDecoder().decode(shadnet.NotifyRoomMessage.decode(n.payload.subarray(4)).msg) };
};

async function lobby(count = 2) {
    const title = newTitle();
    const players = [];
    for (let i = 0; i < count; i++) players.push(await resumable(title, { ctxId: i + 1 }));
    const { roomId } = await createRoom(players[0], { flags: 0x04000000 });
    for (let i = 1; i < count; i++) {
        await joinRoom(players[i], roomId);
        for (let j = 0; j < i; j++) await roomEvent(players[j]);
    }
    return { title, players, roomId };
}

describe("a dropped connection", () => {
    it("keeps the owner's room, and nobody is told", async () => {
        const { players: [host, guest], roomId } = await lobby();
        await drop(host);
        await expectQuiet(guest);

        const back = await comeBack(host);
        expect(back.reply).toMatchObject({ resumed: true, resumeToken: host.token });
        expect(back.reply.rooms).toHaveLength(1);
        const [room] = back.reply.rooms;
        expect([num(room.roomData.roomId), room.ownerMemberId, room.meMemberId]).toEqual([num(roomId), 0x11, 0x11]);
        expect(room.members.map((m) => m.npid)).toEqual([host.npid, guest.npid]);
        await expectQuiet(guest);

        // The context is still there: leaving works, and is heard.
        await leaveRoom(back.client, roomId);
        expectEvent(await roomEvent(guest), { ctxId: 2, event: Event.RoomDestroyed });
        closeAll(back.client, guest);
    });

    it("hides a room from searches while its host is away, not while a guest is", async () => {
        const { title, players: [host, guest], roomId } = await lobby();
        const stranger = await player(title);
        const found = async () => (await search(stranger)).rooms.map((r) => num(r.roomId));
        expect(await found()).toEqual([num(roomId)]);
        await drop(guest);
        expect(await found()).toEqual([num(roomId)]);
        await drop(host);
        expect(await found()).toEqual([]);
        const back = await comeBack(host);
        expect(await found()).toEqual([num(roomId)]);
        closeAll(back.client, stranger);
    });

    it("ends the session when the player does not come back in time", async () => {
        const { players: [host, guest], roomId } = await lobby();
        await drop(guest);
        await expectQuiet(host);
        await expire();
        const left = await roomEvent(host);
        expectEvent(left, { roomId: num(roomId), event: Event.MemberLeft, eventCause: 5 });
        expect(left.body.member.npid).toBe(guest.npid);
        expect((await comeBack(guest)).error).toBe(ErrorType.LoginInvalidToken);
        const [row] = await sql("SELECT reason FROM session_log WHERE user_id=?", await userIdOf(guest.npid));
        expect(row.reason).toBe("away");
        closeAll(host);
    });

    it("sets the alarm for the end of the wait", async () => {
        const { players: [host, guest] } = await lobby();
        await drop(guest);
        const [at, until] = await inHub(async (hub) => [await hub.ctx.storage.getAlarm(), hub.connections.away.values().next().value.until]);
        expect(at).toBeLessThanOrEqual(until);
        expect(until - Date.now()).toBeGreaterThan((AWAY_SECONDS - 5) * 1000);
        await expire();
        closeAll(host);
    });

    it("tells the player what happened in the room meanwhile, and keeps the messages", async () => {
        const { title, players: [host, guest, third], roomId } = await lobby(3);
        await drop(host);
        const late = await resumable(title, { ctxId: 4 });
        await joinRoom(late, roomId);
        await roomEvent(guest);
        await leaveRoom(third, roomId);
        await roomEvent(guest);
        await say(guest, roomId, "hello");

        const back = await comeBack(host);
        expect(back.reply.rooms[0].members.map((m) => m.npid)).toEqual(expect.arrayContaining([host.npid, guest.npid, late.npid]));
        expect(back.reply.rooms[0].members).toHaveLength(3);
        expect((await heard(back.client)).text).toBe("hello");
        await expectQuiet(back.client);
        closeAll(back.client, guest, third, late);
    });

    it("ends at once for a client that cannot resume", async () => {
        const title = newTitle();
        const host = await player(title);
        const guest = await player(title);
        const { roomId } = await createRoom(host);
        await joinRoom(guest, roomId);
        await roomEvent(host);
        guest.close();
        expectEvent(await roomEvent(host), { event: Event.MemberLeft, eventCause: 5 });
        closeAll(host);
    });

    it("ends at once for a client that says goodbye", async () => {
        const { players: [host, guest] } = await lobby();
        await guest.request(Command.Terminate, new Uint8Array(0));
        expectEvent(await roomEvent(host), { event: Event.MemberLeft, eventCause: 5 });
        expect((await comeBack(guest)).error).toBe(ErrorType.LoginInvalidToken);
        closeAll(host);
    });

    it("survives a restart that drops every connection without a close", async () => {
        const { players: [host, guest], roomId } = await lobby();
        await inHub((hub) => {
            for (const ws of hub.ctx.getWebSockets()) ws.serializeAttachment(null);
        });
        await evictDurableObject(hubStub());
        const back = await comeBack(host, { headers: ELSEWHERE });
        expect(back.reply.rooms[0].members.map((m) => m.npid)).toEqual([host.npid, guest.npid]);
        const guestBack = await comeBack(guest);
        expect(num(guestBack.reply.rooms[0].roomData.roomId)).toBe(num(roomId));
        await expectQuiet(back.client);
        await leaveRoom(guestBack.client, roomId);
        expectEvent(await roomEvent(back.client), { ctxId: 1, event: Event.MemberLeft });
        closeAll(host, guest, back.client, guestBack.client);
    });

    it("gives up a session that was sent too much meanwhile", async () => {
        const { players: [host, guest], roomId } = await lobby();
        await drop(guest);
        await inHub((hub) => {
            for (const away of hub.connections.away.values()) away.packets = 500;
        });
        await say(host, roomId, "one too many");
        expect((await comeBack(guest)).error).toBe(ErrorType.LoginInvalidToken);
        await runDurableObjectAlarm(hubStub());
        expectEvent(await roomEvent(host), { event: Event.MemberLeft });
        closeAll(host);
    });
});

describe("coming back", () => {
    it("works from another address, before the old connection is known to be dead", async () => {
        const { players: [host, guest] } = await lobby();
        const back = await comeBack(guest, { headers: ELSEWHERE });
        expect(back.reply.resumed).toBe(true);
        expect((await guest.closed).code).toBe(1000);
        await expectQuiet(host);
        await expectQuiet(back.client);
        closeAll(host, back.client);
    });

    it("brings the messages that went into a dead connection, each once and in order", async () => {
        const { players: [host, guest], roomId } = await lobby();
        await say(host, roomId, "one");
        const one = await heard(guest);
        expect(one.number).toBeGreaterThan(0);
        // For the server the guest is still connected, but these two never arrive.
        await say(host, roomId, "two");
        await say(host, roomId, "three");

        const back = await comeBack(guest, { last: one.number });
        const two = await heard(back.client);
        const three = await heard(back.client);
        expect([two.text, three.text]).toEqual(["two", "three"]);
        expect(three.number).toBeGreaterThan(two.number);
        await expectQuiet(back.client);

        // The reply to that login was lost too: they come again, now with what is new.
        await drop(back.client);
        await say(host, roomId, "four");
        const again = await comeBack(guest, { last: two.number });
        expect([(await heard(again.client)).text, (await heard(again.client)).text]).toEqual(["three", "four"]);
        await expectQuiet(again.client);
        closeAll(host, again.client);
    });

    it("forgets the messages of long ago", async () => {
        const { players: [host, guest], roomId } = await lobby();
        await say(host, roomId, "old");
        await inHub((hub) => hub.ctx.storage.sql.exec("UPDATE kept_packet SET seq=seq-121000000"));
        await say(host, roomId, "new");
        const back = await comeBack(guest);
        expect((await heard(back.client)).text).toBe("new");
        await expectQuiet(back.client);
        closeAll(host, back.client);
    });

    it("needs the right token and the password", async () => {
        const { players: [host, guest] } = await lobby();
        await drop(guest);
        expect((await comeBack(guest, { token: host.token })).error).toBe(ErrorType.LoginInvalidToken);
        const client = await connect(HOME);
        const reply = await client.request(Command.Login, loginPayload({ npid: guest.npid, password: "wrong", resumeToken: guest.token }));
        expect(reply.error).toBe(ErrorType.LoginInvalidPassword);
        expect((await comeBack(guest)).error).toBe(ErrorType.NoError);
        closeAll(host, client);
    });

    it("answers a repeated request without carrying it out twice", async () => {
        const { title, players: [host], roomId } = await lobby(1);
        const guest = await resumable(title, { ctxId: 2 });
        const join = packet(PacketType.Request, Command.JoinRoom, 900, protoPayload(shadnet.JoinRoomRequest, { roomId }));
        guest.sendRaw(join);
        const first = await guest.next();
        await roomEvent(host);
        await drop(guest);

        const { client } = await comeBack(guest);
        client.sendRaw(join);
        const again = await client.next();
        expect(again.payload).toEqual(first.payload);
        expect(again.payload[0]).toBe(ErrorType.NoError);
        await expectQuiet(host);
        closeAll(host, client);
    });

    it("answers two repeated requests of the same kind", async () => {
        const { players: [host, guest], roomId } = await lobby();
        const requests = ["first", "second"].map((text, i) =>
            packet(PacketType.Request, Command.SendRoomMessage, 700 + i, protoPayload(shadnet.SendRoomMessageRequest, { roomId, castType: 1, msg: new TextEncoder().encode(text) })),
        );
        for (const r of requests) guest.sendRaw(r);
        expect([(await heard(host)).text, (await heard(host)).text]).toEqual(["first", "second"]);
        await guest.next();
        await guest.next();
        await drop(guest);

        const { client } = await comeBack(guest);
        for (const r of requests) client.sendRaw(r);
        for (const id of [700n, 701n]) expect(await client.next()).toMatchObject({ packetId: id, command: Command.SendRoomMessage });
        await expectQuiet(host);
        closeAll(host, client);
    });

    it("answers a repeated join with the room as it is now", async () => {
        const { title, players: [host], roomId } = await lobby(1);
        const guest = await resumable(title, { ctxId: 2 });
        const third = await resumable(title, { ctxId: 3 });
        const join = packet(PacketType.Request, Command.JoinRoom, 900, protoPayload(shadnet.JoinRoomRequest, { roomId }));
        guest.sendRaw(join);
        await guest.next();
        await drop(guest);
        await joinRoom(third, roomId);
        const { client } = await comeBack(guest);
        client.sendRaw(join);
        const reply = decodeBody(shadnet.JoinRoomReply, await client.next());
        expect(reply.details.members.map((m) => m.npid)).toEqual([host.npid, guest.npid, third.npid]);
        expect([reply.curMembers, reply.details.meMemberId]).toEqual([3, 0x22]);

        await leaveRoom(client, roomId);
        client.sendRaw(join);
        expect((await client.next()).payload[0]).toBe(ErrorType.RoomMissing);
        closeAll(host, third, client);
    });
});

describe("signing in anew while away", () => {
    it("is another session for a game, from any address", async () => {
        const { players: [host, guest] } = await lobby();
        await drop(guest);
        const again = await signIn(guest.account, { titleId: guest.title, features: FEATURES }, ELSEWHERE);
        expectEvent(await roomEvent(host), { event: Event.MemberLeft });
        expect((await comeBack(guest)).error).toBe(ErrorType.LoginInvalidToken);
        closeAll(host, again);
    });

    it("lets only the launcher in that saw the game end", async () => {
        const { players: [host, guest] } = await lobby();
        await drop(guest);
        const other = await connect(HOME);
        const refused = await other.request(Command.Login, loginPayload({ npid: guest.npid, password: guest.account.password }));
        expect(refused.error).toBe(ErrorType.LoginAlreadyLoggedIn);
        await expectQuiet(host);
        const launcher = await signIn(guest.account, { gameEnded: true }, ELSEWHERE);
        expectEvent(await roomEvent(host), { event: Event.MemberLeft });
        closeAll(host, other, launcher);
    });

    it("never lets the launcher end a game that is connected", async () => {
        const { players: [host, guest] } = await lobby();
        const launcher = await connect(HOME);
        const refused = await launcher.request(Command.Login, loginPayload({ npid: guest.npid, password: guest.account.password, gameEnded: true }));
        expect(refused.error).toBe(ErrorType.LoginAlreadyLoggedIn);
        await expectQuiet(host);
        closeAll(host, guest, launcher);
    });
});

describe("signs of life", () => {
    it("answers a ping, and drops a client that stops sending them", async () => {
        const { players: [host, guest] } = await lobby();
        host.sendRaw("ping");
        await expect.poll(() => host.texts).toEqual(["pong"]);

        const later = Date.now() + (SILENT_SECONDS + 1) * 1000;
        const silent = await inHub((hub) => hub.connections.silent(later).map((ws) => ws.deserializeAttachment().npid));
        expect(silent).toEqual(expect.arrayContaining([host.npid, guest.npid]));
        expect(await inHub((hub) => hub.connections.silent().length)).toBe(0);

        // Signed in long ago: only the one with a recent ping is alive.
        await inHub((hub) => {
            for (const ws of hub.ctx.getWebSockets()) ws.serializeAttachment({ ...ws.deserializeAttachment(), connected: 1 });
        });
        await runDurableObjectAlarm(hubStub());
        expect((await guest.closed).code).toBe(1001);
        await expectQuiet(host);
        expect((await comeBack(guest)).reply.resumed).toBe(true);
        closeAll(host);
    });
});

describe("a launcher whose connection died unnoticed", () => {
    const LAUNCHER = 8;
    const signedInLongAgo = (npid) =>
        inHub((hub) => {
            for (const ws of hub.ctx.getWebSockets()) {
                const s = ws.deserializeAttachment();
                if (s.npid === npid) ws.serializeAttachment({ ...s, connected: 1 });
            }
        });

    async function launcher(features, account = null) {
        const own = account ?? (await newAccount());
        const client = await connect(HOME);
        const reply = await client.request(Command.Login, loginPayload({ npid: own.npid, password: own.password, features }));
        return { client, account: own, reply };
    }

    it("is asked for pings and loses the account once it is silent, whatever address it signs in from next", async () => {
        const { client, account, reply } = await launcher(LAUNCHER);
        expect(decodeBody(shadnet.LoginReply, reply)).toMatchObject({ pingSeconds: 30, resumeToken: "" });

        const elsewhere = await connect(ELSEWHERE);
        const again = () => elsewhere.request(Command.Login, loginPayload({ npid: account.npid, password: account.password, features: LAUNCHER }));
        expect((await again()).error).toBe(ErrorType.LoginAlreadyLoggedIn);

        await signedInLongAgo(account.npid);
        await runDurableObjectAlarm(hubStub());
        expect((await client.closed).code).toBe(1001);
        expect((await again()).error).toBe(ErrorType.NoError);
        closeAll(elsewhere);
    });

    it("keeps the account while it pings, and is looked for only when one is there", async () => {
        const { client, account } = await launcher(LAUNCHER);
        client.sendRaw("ping");
        await expect.poll(() => client.texts).toEqual(["pong"]);
        await signedInLongAgo(account.npid);
        const at = await inHub((hub) => hub.ctx.storage.getAlarm());
        expect(at).toBeGreaterThan(Date.now());
        await runDurableObjectAlarm(hubStub());
        const silent = (seconds) => inHub((hub) => hub.connections.silent(Date.now() + seconds * 1000).some((ws) => ws.deserializeAttachment().npid === account.npid));
        expect([await silent(0), await silent(LAUNCHER_SILENT_SECONDS - 5), await silent(LAUNCHER_SILENT_SECONDS + 5)]).toEqual([false, false, true]);
        closeAll(client);
    });

    it("is left alone when it is an older one that sends none", async () => {
        const { client, account, reply } = await launcher(0);
        expect(decodeBody(shadnet.LoginReply, reply).pingSeconds).toBe(0);
        await signedInLongAgo(account.npid);
        expect(await inHub((hub) => hub.connections.silent().map((ws) => ws.deserializeAttachment().npid))).not.toContain(account.npid);
        closeAll(client);
    });
});
