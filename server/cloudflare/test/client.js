import { env, exports } from "cloudflare:workers";
import { shadnet } from "../src/proto.js";
import { HEADER_SIZE, PacketType } from "../src/protocol.js";

export { shadnet };

export function hubStub() {
    return env.HUB.get(env.HUB.idFromName("shadnet"));
}

let counter = 0;
export function uniqueName(prefix = "u") {
    counter += 1;
    return `${prefix}${Date.now().toString(36).slice(-5)}${counter}`;
}

export function packet(type, command, packetId, payload = new Uint8Array(0)) {
    const out = new Uint8Array(HEADER_SIZE + payload.length);
    const view = new DataView(out.buffer);
    view.setUint8(0, type);
    view.setUint16(1, command, true);
    view.setUint32(3, out.length, true);
    view.setBigUint64(7, BigInt(packetId), true);
    out.set(payload, HEADER_SIZE);
    return out;
}

export function protoPayload(type, message) {
    const body = type.encode(message).finish();
    const out = new Uint8Array(4 + body.length);
    new DataView(out.buffer).setUint32(0, body.length, true);
    out.set(body, 4);
    return out;
}

export function cstrings(...values) {
    const parts = values.map((v) => [...new TextEncoder().encode(v), 0]);
    return new Uint8Array(parts.flat());
}

export function parse(bytes) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    return {
        type: view.getUint8(0),
        command: view.getUint16(1, true),
        size: view.getUint32(3, true),
        packetId: view.getBigUint64(7, true),
        payload: bytes.subarray(HEADER_SIZE),
    };
}

// Reply body after the error byte: a u32-prefixed protobuf blob.
export function decodeBody(type, reply) {
    const p = reply.payload;
    const size = new DataView(p.buffer, p.byteOffset + 1, 4).getUint32(0, true);
    return type.decode(p.subarray(5, 5 + size));
}

// Notifications are kept apart from replies, so a request still reads its own reply. Every
// packet carries `seq`, its arrival position on this socket, to check ordering across both.
export class Client {
    constructor(ws) {
        this.ws = ws;
        this.inbox = [];
        this.waiters = [];
        this.notifications = [];
        this.notificationWaiters = [];
        this.texts = [];
        this.seq = 0;
        this.nextId = 1;
        this.closeEvent = null;
        this.closed = new Promise((resolve) => {
            ws.addEventListener("close", (e) => {
                this.closeEvent = e;
                resolve(e);
                for (const w of this.waiters.splice(0)) w.resolve(null);
                for (const w of this.notificationWaiters.splice(0)) w.resolve(null);
            });
        });
        ws.addEventListener("message", (e) => {
            if (typeof e.data === "string") {
                this.texts.push(e.data);
                return;
            }
            const p = { ...parse(new Uint8Array(e.data)), seq: this.seq++ };
            const [queue, waiters] =
                p.type === PacketType.Notification ? [this.notifications, this.notificationWaiters] : [this.inbox, this.waiters];
            const waiter = waiters.shift();
            if (waiter) waiter.resolve(p);
            else queue.push(p);
        });
        ws.accept();
        ws.binaryType = "arraybuffer";
    }

    static async connect(headers = {}) {
        const res = await exports.default.fetch("http://shadnet.test/shadnet", {
            headers: { Upgrade: "websocket", ...headers },
        });
        if (res.status !== 101) throw new Error(`upgrade failed: ${res.status}`);
        return new Client(res.webSocket);
    }

    // Next packet, or null once the socket is closed.
    next() {
        if (this.inbox.length) return Promise.resolve(this.inbox.shift());
        if (this.closeEvent) return Promise.resolve(null);
        return new Promise((resolve) => this.waiters.push({ resolve }));
    }

    // Next notification, or null once the socket is closed.
    nextNotification() {
        if (this.notifications.length) return Promise.resolve(this.notifications.shift());
        if (this.closeEvent) return Promise.resolve(null);
        return new Promise((resolve) => this.notificationWaiters.push({ resolve }));
    }

    sendRaw(bytes) {
        this.ws.send(bytes);
    }

    async request(command, payload) {
        const id = this.nextId++;
        this.sendRaw(packet(PacketType.Request, command, id, payload));
        const reply = await this.next();
        if (!reply) return null;
        if (reply.type !== PacketType.Reply || reply.packetId !== BigInt(id)) {
            throw new Error(`unexpected packet type=${reply.type} id=${reply.packetId}`);
        }
        return { ...reply, error: reply.payload[0] };
    }

    close() {
        this.ws.close(1000, "test done");
    }
}
