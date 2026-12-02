import $protobuf from "protobufjs/minimal.js";
import { expect } from "vitest";
import { ErrorType } from "../src/protocol.js";
import { decodeBody, protoPayload, shadnet, uniqueName } from "./client.js";
import { newAccount, signIn, sql, userIdOf } from "./helpers.js";

let comIdCounter = 0;

// A 12-character communication id of its own, so each test has its own boards and slots.
export function newComId() {
    comIdCounter += 1;
    return `T${Date.now().toString(36).slice(-5)}${String(comIdCounter).padStart(3, "0")}_00`.slice(0, 12).padEnd(12, "0");
}

// The 12 bytes of a communication id, NUL-padded.
export function comIdBytes(comId) {
    const out = new Uint8Array(12);
    for (let i = 0; i < Math.min(12, comId.length); i++) out[i] = comId.charCodeAt(i);
    return out;
}

export function concat(...parts) {
    const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    let offset = 0;
    for (const p of parts) {
        out.set(p, offset);
        offset += p.length;
    }
    return out;
}

export function u32(value) {
    const out = new Uint8Array(4);
    new DataView(out.buffer).setUint32(0, value, true);
    return out;
}

export const comIdPayload = (comId, type, fields) => concat(comIdBytes(comId), protoPayload(type, fields));

export const send = (client, command, comId, type, fields = {}) => client.request(command, comIdPayload(comId, type, fields));

// Sends and expects NoError; decodes the body when `replyType` is given.
export async function okCom(client, command, comId, type, fields, replyType = null) {
    const reply = await send(client, command, comId, type, fields);
    expect(reply.error, `command ${command}`).toBe(ErrorType.NoError);
    return replyType ? decodeBody(replyType, reply) : reply;
}

export async function errCom(client, command, comId, type, fields) {
    return (await send(client, command, comId, type, fields)).error;
}

// The reply body after the error byte when it is a u32-size-prefixed blob.
export function blobBody(reply) {
    const p = reply.payload;
    const size = new DataView(p.buffer, p.byteOffset + 1, 4).getUint32(0, true);
    expect(size).toBe(p.length - 5);
    return p.subarray(5);
}

// A signed-in player with `npid` and `userId` set.
export async function player(fields = {}) {
    const account = await newAccount();
    const client = await signIn(account, fields);
    client.npid = account.npid;
    client.userId = await userIdOf(account.npid);
    return client;
}

export async function makeFriends(a, b) {
    const [low, high] = a.userId < b.userId ? [a.userId, b.userId] : [b.userId, a.userId];
    await sql("INSERT INTO friendship(user_id_1, user_id_2, status_user_1, status_user_2) VALUES(?, ?, 1, 1)", low, high);
}

// Reads one varint field the generated types do not know (GetScoreResponse.hits).
export function varintField(bytes, field) {
    const reader = $protobuf.Reader.create(bytes);
    let value = 0;
    while (reader.pos < reader.len) {
        const tag = reader.uint32();
        if (tag >>> 3 === field && (tag & 7) === 0) value = reader.uint32();
        else reader.skipType(tag & 7);
    }
    return value;
}

export const num = (v) => Number(v);
export const big = (v) => (typeof v === "number" ? BigInt(v) : BigInt.asIntN(64, v.toBigInt()));

export { shadnet, uniqueName };
