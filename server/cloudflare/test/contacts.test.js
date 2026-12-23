import { runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { homeAddresses, pairKey, publicAddresses, relayKey, relayTicket } from "../src/contacts.js";
import { hmacSha256 } from "../src/sha256chain.js";
import { Command, ErrorType, Notification } from "../src/protocol.js";
import { decodeBody, hubStub, shadnet } from "./client.js";
import { call, closeAll, expectNotification, expectQuiet, ok, signIn, userIdOf } from "./helpers.js";
import { createRoom, joinRoom, leaveRoom, newTitle, num, player, roomEvent } from "./matching-helpers.js";

const LINKS = 4;
const RESUME_LINKS = 6;
const hex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
const bytes = (text) => new TextEncoder().encode(text);

const linked = (title, options = {}) => player(title, { features: LINKS, ...options });
const report = (client, addr, port, more = {}) =>
    ok(client, Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, { addr, port, ...more });
const told = async (client) => (await expectNotification(client, Notification.PeerAddress, shadnet.NotifyPeerAddress)).body.contact;
const relays = async (client, serving, reachable = []) =>
    decodeBody(shadnet.GetRelaysReply, await call(client, Command.GetRelays, shadnet.GetRelaysRequest, { serving, reachable }));

describe("the keys", () => {
    it("are HMAC-SHA256 (RFC 4231)", () => {
        expect(hex(hmacSha256(new Uint8Array(20).fill(0x0b), bytes("Hi There")))).toBe(
            "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
        );
        expect(hex(hmacSha256(bytes("Jefe"), bytes("what do ya want for nothing?")))).toBe(
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
        );
        expect(hex(hmacSha256(new Uint8Array(20).fill(0xaa), new Uint8Array(150).fill(0xdd)))).toMatch(/^[0-9a-f]{64}$/);
    });

    it("are the same for both of a pair, and nobody else's", () => {
        const secret = new Uint8Array(32).fill(7);
        expect(hex(pairKey(secret, 2, 9))).toBe(hex(pairKey(secret, 9, 2)));
        const all = [pairKey(secret, 2, 9), pairKey(secret, 2, 8), pairKey(secret, 29, 2), relayKey(secret, 2), pairKey(new Uint8Array(32), 2, 9)];
        expect(new Set(all.map(hex)).size).toBe(all.length);
    });

    // The same numbers are in the emulator's test_p2p_links.cpp.
    it("make the tickets the emulator checks", () => {
        const secret = Uint8Array.from({ length: 32 }, (_, i) => i);
        expect(hex(relayKey(secret, 3))).toBe(hex(hmacSha256(secret, Uint8Array.of(...bytes("relay"), 3, 0, 0, 0))));
        const ticket = relayTicket(secret, 3, 70000, 1800000000);
        const key = relayKey(secret, 3);
        expect(hex(ticket)).toBe(hex(hmacSha256(key, Uint8Array.of(0x70, 0x11, 0x01, 0, 0x00, 0xd2, 0x49, 0x6b))).slice(0, 32));
        expect(`${hex(key)} ${hex(ticket)}`).toBe(
            "2b9cb50b917a6bca7075164528e598c43a277fb5e2e1e497f433bdf84e2bd931 352553901b7e442ffa308e7b629ee0a1",
        );
    });
});

describe("the addresses a player names", () => {
    it("at home are private ones only", () => {
        expect(homeAddresses(["192.168.1.20:3658", "10.0.0.1:1", "172.16.0.1:65535", "169.254.1.1:5"])).toHaveLength(4);
        for (const bad of ["8.8.8.8:53", "172.32.0.1:1", "192.168.1.20", "192.168.1.20:0", "192.168.1.20:70000", "192.168.1:1", "[fd00::1]:5", "", "a:b:c"]) {
            expect(homeAddresses([bad]), bad).toEqual([]);
        }
        expect(homeAddresses(Array(9).fill("10.0.0.1:1"))).toHaveLength(4);
    });

    it("outside are the one it was seen at, or IPv6", () => {
        const seen = "203.0.113.5";
        expect(publicAddresses(["203.0.113.5:4000", "[2001:db8::5]:3658"], seen)).toHaveLength(2);
        for (const bad of ["203.0.113.6:4000", "[fe80::1]:5", "[::1]:5", "[2001:db8::g]:5", "[2001:db8::1]:0", "[2001:db8::1]", `[2001:${"0".repeat(60)}]:5`, "2001:db8::1:5"]) {
            expect(publicAddresses([bad], seen), bad).toEqual([]);
        }
    });
});

describe("players of a room", () => {
    it("are told how to reach each other before the title hears of the join", async () => {
        const title = newTitle();
        const [host, guest] = [await linked(title), await linked(title)];
        await report(host, "203.0.113.1", 1001, { homeAddrs: ["192.168.1.2:3658"], publicAddrs: ["[2001:db8::1]:3658"] });
        await report(guest, "203.0.113.2", 1002, { homeAddrs: ["192.168.1.3:3658"] });
        const { roomId } = await createRoom(host);
        const joined = await joinRoom(guest, roomId);

        expect(joined.details.contacts).toHaveLength(1);
        const ofHost = joined.details.contacts[0];
        expect({ ...ofHost, accountId: num(ofHost.accountId) }).toMatchObject({
            npid: host.npid,
            accountId: await userIdOf(host.npid),
            candidates: ["203.0.113.1:1001", "[2001:db8::1]:3658"],
        });
        const ofGuest = await told(host);
        expect(ofGuest).toMatchObject({ npid: guest.npid, candidates: ["203.0.113.2:1002"] });
        expect(ofHost.key).toHaveLength(32);
        expect(hex(ofGuest.key)).toBe(hex(ofHost.key));
        expect((await roomEvent(host)).body.member.npid).toBe(guest.npid);
        closeAll(host, guest);
    });

    it("behind the same address hear of those at home too", async () => {
        const title = newTitle();
        const home = { headers: { "CF-Connecting-IP": "203.0.113.1" } };
        const [host, guest] = [await linked(title, home), await linked(title, home)];
        await report(host, "203.0.113.1", 1001, { homeAddrs: ["192.168.1.2:3658"] });
        await report(guest, "203.0.113.1", 1002, { homeAddrs: ["192.168.1.3:3659"] });
        const { roomId } = await createRoom(host);
        const joined = await joinRoom(guest, roomId);
        expect(joined.details.contacts[0].candidates).toEqual(["203.0.113.1:1001", "192.168.1.2:3658"]);
        expect((await told(host)).candidates).toEqual(["203.0.113.1:1002", "192.168.1.3:3659"]);
        closeAll(host, guest);
    });

    it("do not learn who is at home from somebody who only says to be there", async () => {
        const title = newTitle();
        const victim = await linked(title, { headers: { "CF-Connecting-IP": "203.0.113.1" } });
        const liar = await linked(title, { headers: { "CF-Connecting-IP": "198.51.100.9" } });
        await report(victim, "203.0.113.1", 1001, { homeAddrs: ["192.168.1.2:3658"] });
        await report(liar, "203.0.113.1", 1002, { homeAddrs: ["192.168.1.1:80"] });
        const { roomId } = await createRoom(victim);
        const joined = await joinRoom(liar, roomId);
        expect(joined.details.contacts[0].candidates).toEqual(["203.0.113.1:1001"]);
        expect((await told(victim)).candidates).toEqual(["203.0.113.1:1002"]);
        // Nor does anybody get sent to a relay at an address that is not the player's own.
        await relays(liar, true);
        const other = await linked(title, { headers: { "CF-Connecting-IP": "203.0.113.5" } });
        await report(other, "203.0.113.5", 1);
        expect((await relays(other, false)).relays.filter((r) => r.port === 1002)).toEqual([]);
        closeAll(victim, liar, other);
    });

    it("over IPv6 are at one home when the first half of their addresses is the same", async () => {
        const title = newTitle();
        const from = (ip) => linked(title, { headers: { "CF-Connecting-IP": ip } });
        const [host, near, far] = [await from("2001:db8:1:2::5"), await from("2001:db8:1:2:aaaa:bbbb:cccc:dddd"), await from("2001:db8:1:3::5")];
        for (const [i, p] of [host, near, far].entries()) await report(p, "203.0.113.1", 2001 + i, { homeAddrs: [`192.168.1.${i + 2}:3658`] });
        const { roomId } = await createRoom(host);
        expect((await joinRoom(near, roomId)).details.contacts[0].candidates).toContain("192.168.1.2:3658");
        const ofFar = (await joinRoom(far, roomId)).details.contacts;
        expect(ofFar.flatMap((c) => c.candidates).filter((c) => c.startsWith("192.168"))).toEqual([]);
        closeAll(host, near, far);
    });

    it("hear of a new address, once, and with the room after a dropped connection", async () => {
        const title = newTitle();
        const [host, guest] = [await linked(title), await linked(title, { features: RESUME_LINKS })];
        const { roomId } = await createRoom(host);
        await joinRoom(guest, roomId);
        await told(host);
        await roomEvent(host);

        await report(host, "203.0.113.7", 4000);
        expect(await told(guest)).toMatchObject({ npid: host.npid, candidates: ["203.0.113.7:4000"] });
        await report(host, "203.0.113.7", 4000);
        await expectQuiet(guest);
        await expectQuiet(host);
        await report(host, "203.0.113.7", 4000, { natType: 3 });
        await expectQuiet(guest);
        closeAll(host, guest);
    });

    it("with an emulator from before are told nothing new", async () => {
        const title = newTitle();
        const [host, old] = [await linked(title), await player(title)];
        await report(host, "203.0.113.1", 1001);
        const { roomId } = await createRoom(host);
        const joined = await joinRoom(old, roomId);
        expect(joined.details.contacts).toEqual([]);
        expect(joined.details.members[0]).toMatchObject({ addr: "203.0.113.1", port: 1001 });
        expect((await roomEvent(host)).body.member.npid).toBe(old.npid); // and no contact before it
        await leaveRoom(old, roomId);
        closeAll(host, old);
    });

    it("carry what their router is like", async () => {
        const title = newTitle();
        const [host, guest] = [await linked(title), await linked(title)];
        await report(host, "203.0.113.1", 1001, { natType: 3 });
        const { roomId } = await createRoom(host);
        await report(guest, "203.0.113.2", 1002, { natType: 9 });
        const joined = await joinRoom(guest, roomId);
        expect(joined.details.members.map((m) => m.natType)).toEqual([3, 0]);
        closeAll(host, guest);
    });

    it("keep their key when the server starts again", async () => {
        const secret = await runInDurableObject(hubStub(), (hub) => hex(hub.db.linkSecret()));
        const again = await runInDurableObject(hubStub(), (hub) => {
            hub.db.secret = undefined;
            return hex(hub.db.linkSecret());
        });
        expect(again).toBe(secret);
        expect(secret).toMatch(/^[0-9a-f]{64}$/);
    });
});

describe("a player asked for by name", () => {
    it("is told by whom, and both can reach each other", async () => {
        const title = newTitle();
        const [a, b] = [await linked(title), await linked(title)];
        await report(b, "203.0.113.2", 1002);
        const reply = decodeBody(
            shadnet.RequestSignalingInfosReply,
            await call(a, Command.RequestSignalingInfos, shadnet.RequestSignalingInfosRequest, { targetNpid: b.npid }),
        );
        expect(reply).toMatchObject({ targetIp: "203.0.113.2", targetPort: 1002, contact: { npid: b.npid } });
        const ofA = await told(b);
        expect(ofA).toMatchObject({ npid: a.npid, candidates: [] });
        expect(hex(ofA.key)).toBe(hex(reply.contact.key));
        const nobody = await call(a, Command.RequestSignalingInfos, shadnet.RequestSignalingInfosRequest, { targetNpid: "nobody" });
        expect(nobody.error).toBe(ErrorType.NotFound);
        closeAll(a, b);
    });
});

describe("relays that players serve", () => {
    it("come with a ticket only their player can check, and are asked to open their router", async () => {
        const title = newTitle();
        const [relay, client, old] = [await linked(title), await linked(title), await player(title)];
        await report(relay, "203.0.113.1", 1001);
        await report(client, "203.0.113.2", 1002);
        await report(old, "203.0.113.3", 1003);
        const mine = await relays(relay, true);
        expect(mine.relayKey).toHaveLength(32);

        const { relays: list, relayKey: none } = await relays(client, false);
        expect(none).toHaveLength(0);
        const offer = list.find((r) => r.addr === "203.0.113.1");
        expect(num(offer.accountId)).toBe(await userIdOf(relay.npid));
        const message = new Uint8Array(8);
        new DataView(message.buffer).setUint32(0, await userIdOf(client.npid), true);
        new DataView(message.buffer).setUint32(4, offer.expires, true);
        expect(hex(offer.ticket)).toBe(hex(hmacSha256(mine.relayKey, message)).slice(0, 32));
        expect(offer.expires).toBeGreaterThan(Date.now() / 1000 + 3600);

        const knock = await expectNotification(relay, Notification.RelayClient, shadnet.NotifyRelayClient);
        expect(knock.body).toMatchObject({ addr: "203.0.113.2", port: 1002 });
        // One that answered already is left alone.
        await relays(client, false, [{ addr: "203.0.113.1", port: 1001 }]);
        await expectQuiet(relay);

        // Emulators from before speak another language: neither sees the other's.
        await relays(old, true);
        expect((await relays(client, false)).relays.map((r) => r.addr)).not.toContain("203.0.113.3");
        expect((await relays(old, true)).relays.map((r) => r.addr)).not.toContain("203.0.113.1");
        closeAll(relay, client, old);
    });

    it("are not listed when their router gives each player another port", async () => {
        const title = newTitle();
        const [strict, client] = [await linked(title), await linked(title)];
        await report(strict, "203.0.113.41", 1001, { natType: 3 });
        await report(client, "203.0.113.42", 1002);
        await relays(strict, true);
        expect((await relays(client, false)).relays.map((r) => r.addr)).not.toContain("203.0.113.41");
        closeAll(strict, client);
    });
});
