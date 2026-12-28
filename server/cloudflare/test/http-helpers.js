import { runInDurableObject } from "cloudflare:test";
import { exports } from "cloudflare:workers";
import { Command } from "../src/protocol.js";
import { hubStub, shadnet } from "./client.js";
import { ok, sql } from "./helpers.js";

const encoder = new TextEncoder();
let ipCounter = 0;

// A client address of its own, so per-address limits of one test do not reach another.
export function uniqueIp() {
    ipCounter += 1;
    return `198.18.${Math.floor(ipCounter / 250)}.${(ipCounter % 250) + 1}`;
}

// An HTTP request through the Worker, as a client at `ip`. A JSON-able body is sent as JSON.
export async function http(method, path, { body, headers = {}, ip = "198.51.100.1" } = {}) {
    const init = { method, headers: { "CF-Connecting-IP": ip, ...headers } };
    if (body !== undefined) init.body = body instanceof Uint8Array || typeof body === "string" ? body : JSON.stringify(body);
    const response = await exports.default.fetch(new Request(`http://shadnet.test${path}`, init));
    const bytes = new Uint8Array(await response.arrayBuffer());
    const text = new TextDecoder().decode(bytes);
    let json;
    try {
        json = JSON.parse(text);
    } catch {
        json = undefined;
    }
    return { status: response.status, headers: response.headers, bytes, text, json };
}

export const inHub = (fn) => runInDurableObject(hubStub(), (hub) => fn(hub));

export async function tokenOf(userId) {
    return (await sql("SELECT token FROM account WHERE user_id=?", userId))[0].token;
}

// A WebAPI call with the bearer token of `client` (a player from storage-helpers).
export async function api(client, method, path, options = {}) {
    const token = client.token ?? (client.token = await tokenOf(client.userId));
    return http(method, path, { ...options, headers: { Authorization: `Bearer ${token}`, ...(options.headers ?? {}) } });
}

// multipart/mixed with one part per [description, bytes or string, content type].
export function multipart(parts, boundary = "XbOuNdArYx") {
    const chunks = [];
    for (const [description, data, type = "application/json"] of parts) {
        chunks.push(encoder.encode(`--${boundary}\r\nContent-Type: ${type}\r\nContent-Description: ${description}\r\n\r\n`));
        chunks.push(typeof data === "string" ? encoder.encode(data) : data);
        chunks.push(encoder.encode("\r\n"));
    }
    chunks.push(encoder.encode(`--${boundary}--\r\n`));
    const out = new Uint8Array(chunks.reduce((n, c) => n + c.length, 0));
    let offset = 0;
    for (const c of chunks) {
        out.set(c, offset);
        offset += c.length;
    }
    return { body: out, headers: { "Content-Type": `multipart/mixed; boundary=${boundary}` } };
}

// Changes the Hub's backend settings for the duration of `fn`.
export async function withBackendConfig(patch, fn) {
    const saved = await inHub((hub) => {
        const before = { ...hub.backendConfig };
        Object.assign(hub.backendConfig, patch);
        return before;
    });
    try {
        return await fn();
    } finally {
        await inHub((hub) => {
            hub.backendConfig = saved;
        });
    }
}

// An authorization code for `clientId`, issued over the binary protocol.
export async function authCode(client, clientId = "fzh-backend", scope = "") {
    const reply = await ok(client, Command.GetAuthorizationCode, shadnet.GetAuthorizationCodeRequest, { clientId, scope }, shadnet.GetAuthorizationCodeReply);
    return reply.code;
}

// The rows the Hub's statements read and write while `fn` runs.
export async function rowsUsed(fn) {
    const cursors = [];
    const restore = await inHub((hub) => {
        const proto = Object.getPrototypeOf(hub.ctx.storage.sql);
        const { exec } = proto;
        proto.exec = function (...args) {
            const cursor = exec.apply(this, args);
            cursors.push(cursor);
            return cursor;
        };
        return () => {
            proto.exec = exec;
        };
    });
    let used;
    try {
        await fn();
    } finally {
        used = await inHub(() => {
            restore();
            return cursors.reduce((n, c) => ({ read: n.read + c.rowsRead, written: n.written + c.rowsWritten }), { read: 0, written: 0 });
        });
    }
    return used;
}

// Signs the game of `client` (a player from storage-helpers) in from `ip`; its playerStatsId.
export async function gameLogin(client, ip) {
    await inHub((hub) => {
        hub.limiter.clear();
        hub.backend.grant(String(client.userId), client.npid, ip, 600);
    });
    const r = await http("POST", "/parse/functions/login", { body: { uniqueNetId: String(client.userId) }, ip });
    return r.json.result.playerStatsId;
}
