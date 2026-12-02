import { HEADER_SIZE, MAX_PACKET_SIZE, PROTOCOL_VERSION, PacketType } from "./protocol.js";

export class FramingError extends Error {}

function writeHeader(view, type, command, size, packetId) {
    view.setUint8(0, type);
    view.setUint16(1, command, true);
    view.setUint32(3, size, true);
    view.setBigUint64(7, packetId, true);
}

export function parsePacket(data) {
    const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
    if (bytes.length < HEADER_SIZE) {
        throw new FramingError(`packet shorter than the header (${bytes.length} bytes)`);
    }
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const type = view.getUint8(0);
    const command = view.getUint16(1, true);
    const size = view.getUint32(3, true);
    const packetId = view.getBigUint64(7, true);
    if (size > MAX_PACKET_SIZE) {
        throw new FramingError(`oversized packet (${size} bytes)`);
    }
    // One WebSocket message carries exactly one packet, so the header size must match it.
    if (size !== bytes.length) {
        throw new FramingError(`size field ${size} does not match message length ${bytes.length}`);
    }
    return { type, command, packetId, payload: bytes.subarray(HEADER_SIZE) };
}

export function buildReply(command, packetId, error, body) {
    const bodyLength = body ? body.length : 0;
    const out = new Uint8Array(HEADER_SIZE + 1 + bodyLength);
    writeHeader(new DataView(out.buffer), PacketType.Reply, command, out.length, packetId);
    out[HEADER_SIZE] = error;
    if (bodyLength) {
        out.set(body, HEADER_SIZE + 1);
    }
    return out;
}

export function buildNotification(type, payload) {
    const out = new Uint8Array(HEADER_SIZE + payload.length);
    writeHeader(new DataView(out.buffer), PacketType.Notification, type, out.length, 0n);
    out.set(payload, HEADER_SIZE);
    return out;
}

export function buildServerInfo() {
    const out = new Uint8Array(HEADER_SIZE + 4);
    const view = new DataView(out.buffer);
    writeHeader(view, PacketType.ServerInfo, 0, out.length, 0n);
    view.setUint32(HEADER_SIZE, PROTOCOL_VERSION, true);
    return out;
}
