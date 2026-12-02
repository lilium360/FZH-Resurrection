import { describe, expect, it } from "vitest";
import { exports } from "cloudflare:workers";
import { Command, ErrorType, HEADER_SIZE, PacketType, PROTOCOL_VERSION } from "../src/protocol.js";
import { Client, packet } from "./client.js";
import { connect, loggedIn, newAccount } from "./helpers.js";

describe("connection", () => {
    it("sends ServerInfo first", async () => {
        const client = await Client.connect();
        const info = await client.next();
        expect(info.type).toBe(PacketType.ServerInfo);
        expect(info.command).toBe(0);
        expect(info.size).toBe(HEADER_SIZE + 4);
        expect(info.packetId).toBe(0n);
        expect(new DataView(info.payload.buffer, info.payload.byteOffset).getUint32(0, true)).toBe(PROTOCOL_VERSION);
        client.close();
    });

    it("answers 404 outside /shadnet and without an upgrade", async () => {
        expect((await exports.default.fetch("http://shadnet.test/nothing")).status).toBe(404);
        expect((await exports.default.fetch("http://shadnet.test/shadnet")).status).toBe(404);
    });

    it("closes without a reply when the size field disagrees with the message", async () => {
        const client = await connect();
        const bytes = packet(PacketType.Request, Command.Login, 1, new Uint8Array([1, 2, 3]));
        new DataView(bytes.buffer).setUint32(3, bytes.length + 1, true);
        client.sendRaw(bytes);
        expect(await client.next()).toBeNull();
        expect(client.closeEvent.code).toBe(1002);
    });

    it("closes without a reply on a packet shorter than the header", async () => {
        const client = await connect();
        client.sendRaw(new Uint8Array([0, 0, 0]));
        expect(await client.next()).toBeNull();
    });

    it("closes without a reply on a size above the protocol maximum", async () => {
        const client = await connect();
        const bytes = packet(PacketType.Request, Command.Login, 1);
        new DataView(bytes.buffer).setUint32(3, 0x800001, true);
        client.sendRaw(bytes);
        expect(await client.next()).toBeNull();
    });

    it("closes without a reply on a non-request packet", async () => {
        const client = await connect();
        client.sendRaw(packet(PacketType.Reply, Command.Login, 1));
        expect(await client.next()).toBeNull();
    });

    it("closes on a text message", async () => {
        const client = await connect();
        client.ws.send("hello");
        expect(await client.next()).toBeNull();
        expect(client.closeEvent.code).toBe(1003);
    });

    it("replies Malformed to an undecodable command, then closes", async () => {
        const client = await connect();
        const reply = await client.request(Command.Login, new Uint8Array([9, 0, 0, 0, 1]));
        expect(reply.error).toBe(ErrorType.Malformed);
        expect(reply.size).toBe(HEADER_SIZE + 1);
        expect(await client.next()).toBeNull();
        expect(client.closeEvent.code).toBe(1008);
    });

    it("refuses every command but Login, Create and Terminate before login", async () => {
        const client = await connect();
        for (const cmd of [Command.Delete, Command.GetServerFeatures, Command.SetClientVersion, Command.AddFriend, 999]) {
            const reply = await client.request(cmd, new Uint8Array(0));
            expect(reply.error, `command ${cmd}`).toBe(ErrorType.Unauthorized);
        }
        client.close();
    });

    it("answers Invalid after login to unknown commands and to those shadNet does not dispatch", async () => {
        const { client } = await loggedIn(await newAccount());
        for (const cmd of [Command.SendToken, Command.SendResetToken, Command.ResetPassword, Command.ResetState, 999]) {
            const reply = await client.request(cmd, new Uint8Array(0));
            expect(reply.error, `command ${cmd}`).toBe(ErrorType.Invalid);
            expect(reply.command).toBe(cmd);
        }
        client.close();
    });

    it("Terminate replies NoError, then closes, before and after login", async () => {
        const anonymous = await connect();
        expect((await anonymous.request(Command.Terminate, new Uint8Array(0))).error).toBe(ErrorType.NoError);
        expect(await anonymous.next()).toBeNull();

        const { client } = await loggedIn(await newAccount());
        expect((await client.request(Command.Terminate, new Uint8Array(0))).error).toBe(ErrorType.NoError);
        expect(await client.next()).toBeNull();
        expect(client.closeEvent.code).toBe(1000);
    });
});
