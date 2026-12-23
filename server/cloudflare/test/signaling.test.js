import { describe, expect, it } from "vitest";
import { Command, ErrorType, HEADER_SIZE } from "../src/protocol.js";
import { protoPayload, shadnet } from "./client.js";
import { call, closeAll, ok } from "./helpers.js";
import { createRoom, joinRoom, newTitle, player, roomEvent } from "./matching-helpers.js";

const report = (client, addr, port) => call(client, Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, { addr, port });

const infos = (client, targetNpid) =>
    call(client, Command.RequestSignalingInfos, shadnet.RequestSignalingInfosRequest, { targetNpid });

async function infosOf(client, targetNpid) {
    const reply = await infos(client, targetNpid);
    expect(reply.error).toBe(ErrorType.NoError);
    const p = reply.payload;
    return shadnet.RequestSignalingInfosReply.decode(p.subarray(5, 5 + new DataView(p.buffer, p.byteOffset + 1, 4).getUint32(0, true)));
}

describe("SetSignalingAddr", () => {
    it("accepts a dotted IPv4 address and a port, and replies with the error byte only", async () => {
        const a = await player(newTitle());
        const r = await report(a, "203.0.113.9", 3658);
        expect([r.error, r.size]).toEqual([ErrorType.NoError, HEADER_SIZE + 1]);
        for (const [addr, port] of [
            ["203.0.113.9", 0],
            ["203.0.113.9", 70000],
            ["", 1],
            ["1.2.3", 1],
            ["1.2.3.4.5", 1],
            ["256.1.1.1", 1],
            ["01.2.3.4", 1],
            ["a.b.c.d", 1],
            [" 1.2.3.4", 1],
            ["::1", 1],
            ["127.0.0.1", 1],
            ["192.168.1.5", 1],
            ["10.1.2.3", 1],
            ["0.1.2.3", 1],
            ["239.1.1.1", 1],
        ]) {
            expect((await report(a, addr, port)).error, `${addr}:${port}`).toBe(ErrorType.InvalidInput);
        }
        expect((await a.request(Command.SetSignalingAddr, protoPayload(shadnet.SetSignalingAddrRequest, {}).subarray(0, 3))).error).toBe(
            ErrorType.Malformed,
        );
        expect(await a.next()).toBeNull();
    });
});

describe("GetRelays", () => {
    const relays = async (client, serving, reachable = []) => {
        const r = await call(client, Command.GetRelays, shadnet.GetRelaysRequest, { serving, reachable });
        expect(r.error).toBe(ErrorType.NoError);
        const p = r.payload;
        const len = new DataView(p.buffer, p.byteOffset + 1, 4).getUint32(0, true);
        return shadnet.GetRelaysReply.decode(p.subarray(5, 5 + len)).relays.map((x) => `${x.addr}:${x.port}`);
    };

    it("lists the other players that serve a relay, the ones somebody reached first", async () => {
        const title = newTitle();
        const [a, b, c, d] = [await player(title), await player(title), await player(title), await player(title)];
        await report(a, "203.0.113.1", 1001);
        await report(b, "203.0.113.2", 1002);
        await report(c, "203.0.113.3", 1003);
        await report(d, "203.0.113.3", 2003);

        expect(await relays(a, true)).toEqual([]);
        expect(await relays(b, true)).toEqual(["203.0.113.1:1001"]);
        // Not serving: listed to nobody. Behind the caller's own address: not listed to it.
        expect(await relays(c, false)).toHaveLength(2);
        expect(await relays(d, true)).toHaveLength(2);
        expect((await relays(a, true)).sort()).toEqual(["203.0.113.2:1002", "203.0.113.3:2003"]);
        expect(await relays(c, false)).not.toContain("203.0.113.3:2003");

        // c reached b: every list now starts with b. A report about an address nobody serves
        // from, or about a relay behind the reporter's own address, changes nothing.
        const reached = [
            { addr: "203.0.113.2", port: 1002 },
            { addr: "198.51.100.1", port: 9 },
            { addr: "203.0.113.3", port: 2003 },
        ];
        expect((await relays(c, false, reached))[0]).toBe("203.0.113.2:1002");
        for (let i = 0; i < 8; i++) {
            expect((await relays(a, true))[0]).toBe("203.0.113.2:1002");
        }
        expect(await relays(b, true)).toHaveLength(2);

        // A player that stops serving, or leaves, is no longer listed.
        expect(await relays(b, false)).toHaveLength(2);
        expect(await relays(c, false)).toEqual(["203.0.113.1:1001"]);
        closeAll(a);
        await expect.poll(() => relays(b, false)).toEqual(["203.0.113.3:2003"]);
        const cut = protoPayload(shadnet.GetRelaysRequest, { reachable: reached }).subarray(0, 9);
        expect((await b.request(Command.GetRelays, cut)).error).toBe(ErrorType.Malformed);
        closeAll(b, c, d);
    });

    it("never lists more than eight", async () => {
        const title = newTitle();
        const players = [];
        for (let i = 0; i < 10; i++) {
            const p = await player(title);
            await report(p, `203.0.114.${i + 1}`, 3000 + i);
            await relays(p, true);
            players.push(p);
        }
        expect(await relays(players[0], true)).toHaveLength(8);
        closeAll(...players);
    });
});

describe("RequestSignalingInfos", () => {
    it("falls back to the connecting IP with port 0, then follows the latest report", async () => {
        const title = newTitle();
        const a = await player(title, { headers: { "CF-Connecting-IP": "198.51.100.7" } });
        const b = await player(title);
        const c = await player(title);

        expect((await infos(b, a.npid)).error).toBe(ErrorType.NotFound);

        const { roomId } = await createRoom(a);
        expect(await infosOf(b, a.npid)).toEqual(
            expect.objectContaining({ targetNpid: a.npid, targetIp: "198.51.100.7", targetPort: 0, targetMemberId: 0x11 }),
        );

        expect((await report(a, "203.0.113.9", 3658)).error).toBe(ErrorType.NoError);
        expect(await infosOf(b, a.npid)).toEqual(
            expect.objectContaining({ targetIp: "203.0.113.9", targetPort: 3658, targetMemberId: 0x11 }),
        );

        // Unlike a later STUN ping to shadNet, a report also rewrites the address the room has.
        expect((await report(c, "192.0.2.4", 5000)).error).toBe(ErrorType.NoError);
        const joined = await joinRoom(c, roomId);
        expect(joined.details.members.map((m) => [m.npid, m.addr, m.port])).toEqual([
            [a.npid, "203.0.113.9", 3658],
            [c.npid, "192.0.2.4", 5000],
        ]);
        expect((await roomEvent(a)).body.member).toMatchObject({ addr: "192.0.2.4", port: 5000 });

        expect((await report(a, "203.0.113.10", 4000)).error).toBe(ErrorType.NoError);
        expect(await infosOf(c, a.npid)).toEqual(expect.objectContaining({ targetIp: "203.0.113.10", targetPort: 4000 }));

        // A reported endpoint is found outside any room; the member id is then 0.
        expect((await report(b, "192.0.2.77", 6000)).error).toBe(ErrorType.NoError);
        expect(await infosOf(a, b.npid)).toEqual(expect.objectContaining({ targetIp: "192.0.2.77", targetPort: 6000, targetMemberId: 0 }));
        expect((await infos(a, "nobody")).error).toBe(ErrorType.NotFound);
        closeAll(a, b, c);
    });

    it("finds nothing for a member with neither a report nor a connecting IP", async () => {
        const title = newTitle();
        const a = await player(title);
        const b = await player(title);
        await createRoom(a);
        expect((await infos(b, a.npid)).error).toBe(ErrorType.NotFound);
        closeAll(a, b);
    });

    it("looks for room members only within the caller's title", async () => {
        const a = await player(newTitle(), { headers: { "CF-Connecting-IP": "198.51.100.8" } });
        const other = await player(newTitle());
        await createRoom(a);
        expect((await infos(other, a.npid)).error).toBe(ErrorType.NotFound);
        await ok(a, Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, { addr: "203.0.113.1", port: 9 });
        expect(await infosOf(other, a.npid)).toEqual(expect.objectContaining({ targetIp: "203.0.113.1", targetMemberId: 0 }));
        closeAll(a, other);
    });
});
