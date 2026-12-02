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
        ]) {
            expect((await report(a, addr, port)).error, `${addr}:${port}`).toBe(ErrorType.InvalidInput);
        }
        expect((await a.request(Command.SetSignalingAddr, protoPayload(shadnet.SetSignalingAddrRequest, {}).subarray(0, 3))).error).toBe(
            ErrorType.Malformed,
        );
        expect(await a.next()).toBeNull();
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

        // Like a later STUN ping, a report does not rewrite the address stored with the membership.
        expect((await report(c, "192.0.2.4", 5000)).error).toBe(ErrorType.NoError);
        const joined = await joinRoom(c, roomId);
        expect(joined.details.members.map((m) => [m.npid, m.addr, m.port])).toEqual([
            [a.npid, "198.51.100.7", 0],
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
