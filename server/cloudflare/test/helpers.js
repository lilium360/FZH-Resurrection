import { runInDurableObject } from "cloudflare:test";
import { expect } from "vitest";
import { Command, ErrorType, PacketType } from "../src/protocol.js";
import { Client, decodeBody, hubStub, protoPayload, shadnet, uniqueName } from "./client.js";

// Connects and consumes the ServerInfo packet.
export async function connect(headers = {}) {
    const client = await Client.connect(headers);
    const info = await client.next();
    expect(info.type).toBe(PacketType.ServerInfo);
    return client;
}

export function createPayload(fields) {
    return protoPayload(shadnet.RegistrationRequest, { secretKey: "test-key", ...fields });
}

export function loginPayload(fields) {
    return protoPayload(shadnet.LoginRequest, fields);
}

export async function createAccount(client, overrides = {}) {
    const npid = overrides.npid ?? uniqueName();
    const fields = { npid, password: "secret-pw", email: `${npid}@example.com`, ...overrides };
    const reply = await client.request(Command.Create, createPayload(fields));
    expect(reply.error).toBe(ErrorType.NoError);
    return fields;
}

export async function newAccount() {
    const client = await connect();
    const account = await createAccount(client);
    client.close();
    return account;
}

export async function loggedIn(account) {
    const client = await connect();
    const reply = await client.request(
        Command.Login,
        loginPayload({ npid: account.npid, password: account.password }),
    );
    expect(reply.error).toBe(ErrorType.NoError);
    return { client, reply };
}

export function sql(query, ...bindings) {
    return runInDurableObject(hubStub(), (hub) => hub.ctx.storage.sql.exec(query, ...bindings).toArray());
}

export function resetLimits() {
    return runInDurableObject(hubStub(), (hub) => hub.limiter.clear());
}

// Signs `account` in with extra LoginRequest fields; `headers` go with the WebSocket upgrade.
export async function signIn(account, fields = {}, headers = {}) {
    const client = await connect(headers);
    const reply = await client.request(
        Command.Login,
        loginPayload({ npid: account.npid, password: account.password, ...fields }),
    );
    expect(reply.error).toBe(ErrorType.NoError);
    client.account = account;
    return client;
}

export function call(client, command, type, fields = {}) {
    return client.request(command, protoPayload(type, fields));
}

// Sends a request and checks its error; returns the decoded body when `replyType` is given.
export async function ok(client, command, type, fields, replyType = null) {
    const reply = await call(client, command, type, fields);
    expect(reply.error, `command ${command}`).toBe(ErrorType.NoError);
    return replyType ? decodeBody(replyType, reply) : reply;
}

export async function errorOf(client, command, type, fields) {
    return (await call(client, command, type, fields)).error;
}

// The next notification, which must arrive within `ms`.
export async function notification(client, ms = 3000) {
    let timer;
    const timeout = new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error("no notification arrived")), ms);
    });
    try {
        return await Promise.race([client.nextNotification(), timeout]);
    } finally {
        clearTimeout(timer);
    }
}

// The next notification, checked for its type and decoded (u32 size + protobuf).
export async function expectNotification(client, notificationType, type) {
    const n = await notification(client);
    expect(n.command).toBe(notificationType);
    const size = new DataView(n.payload.buffer, n.payload.byteOffset, 4).getUint32(0, true);
    expect(size).toBe(n.payload.length - 4);
    return { seq: n.seq, body: type.decode(n.payload.subarray(4)) };
}

// A round trip on the socket: anything sent to it before is in by the time the reply arrives.
export async function settle(client) {
    expect((await client.request(Command.GetServerFeatures, new Uint8Array(0))).error).toBe(ErrorType.NoError);
}

export async function expectQuiet(client) {
    await settle(client);
    expect(client.notifications.map((n) => n.command)).toEqual([]);
}

// Waits until the object has handled the close of every socket of `npid`.
export async function waitOffline(npid) {
    for (let i = 0; i < 100; i++) {
        const online = await runInDurableObject(hubStub(), (hub) =>
            hub.ctx.getWebSockets().some((ws) => ws.deserializeAttachment()?.npid === npid),
        );
        if (!online) return;
        await new Promise((r) => setTimeout(r, 20));
    }
    throw new Error(`${npid} is still online`);
}

export async function userIdOf(npid) {
    return (await sql("SELECT user_id FROM account WHERE username=?", npid))[0].user_id;
}

// Decodes a WebApiPushEvent payload (ClientSession::BuildWebApiPushPayload).
export function decodeWebApiPush(payload) {
    const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
    let pos = 0;
    const u32 = () => {
        const v = view.getUint32(pos, true);
        pos += 4;
        return v;
    };
    const bytes = () => {
        const n = u32();
        const out = payload.subarray(pos, pos + n);
        pos += n;
        return out;
    };
    const text = () => new TextDecoder().decode(bytes());
    const out = { serviceName: text(), serviceLabel: u32(), dataType: text(), data: bytes(), fromNpid: text(), toNpid: text() };
    out.extd = Array.from({ length: u32() }, () => [text(), text()]);
    out.fromAccountId = Number(view.getBigUint64(pos, true));
    out.toAccountId = Number(view.getBigUint64(pos + 8, true));
    expect(pos + 16).toBe(payload.length);
    return out;
}

export async function expectWebApiPush(client) {
    const n = await notification(client);
    expect(n.command).toBe(17);
    return { seq: n.seq, push: decodeWebApiPush(n.payload) };
}

export function closeAll(...clients) {
    for (const c of clients) {
        try {
            c.close();
        } catch {
            // Already closed.
        }
    }
}
