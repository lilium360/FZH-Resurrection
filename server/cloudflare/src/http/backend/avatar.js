import { authenticate } from "../webapi/auth.js";

// backend.py's avatars: the uploaded PNG, else a one-colour picture that follows the name.

export const AVATAR_PATH = /^\/a\/([A-Za-z0-9_-]{3,16})\.png$/;
const SIDE = 256;
const MAX_BYTES = 256 * 1024;
const SIGNATURE = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
const CACHE_SIZE = 64;
const encoder = new TextEncoder();

const CRC_TABLE = Array.from({ length: 256 }, (_, n) => {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    return c >>> 0;
});

export function crc32(bytes) {
    let c = 0xffffffff;
    for (const b of bytes) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
}

function concat(parts) {
    const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    let offset = 0;
    for (const p of parts) {
        out.set(p, offset);
        offset += p.length;
    }
    return out;
}

const u32 = (n) => new Uint8Array([(n >>> 24) & 0xff, (n >>> 16) & 0xff, (n >>> 8) & 0xff, n & 0xff]);

function chunk(kind, data) {
    const body = concat([encoder.encode(kind), data]);
    return concat([u32(data.length), body, u32(crc32(body))]);
}

async function deflate(bytes) {
    const stream = new Blob([bytes]).stream().pipeThrough(new CompressionStream("deflate"));
    return new Uint8Array(await new Response(stream).arrayBuffer());
}

const cache = new Map();

// plain_png: the same colour as backend.py's; the compressed bytes differ.
export async function plainPng(seed) {
    const hit = cache.get(seed);
    if (hit) return hit;
    const h = crc32(encoder.encode(seed));
    const colour = [64 + (h & 0x7f), 64 + ((h >>> 8) & 0x7f), 64 + ((h >>> 16) & 0x7f)];
    const row = new Uint8Array(1 + SIDE * 3);
    for (let x = 0; x < SIDE; x++) row.set(colour, 1 + x * 3);
    const rows = new Uint8Array(row.length * SIDE);
    for (let y = 0; y < SIDE; y++) rows.set(row, y * row.length);
    const header = new Uint8Array([...u32(SIDE), ...u32(SIDE), 8, 2, 0, 0, 0]);
    const png = concat([
        new Uint8Array(SIGNATURE),
        chunk("IHDR", header),
        chunk("IDAT", await deflate(rows)),
        chunk("IEND", new Uint8Array(0)),
    ]);
    if (cache.size >= CACHE_SIZE) cache.delete(cache.keys().next().value);
    cache.set(seed, png);
    return png;
}

const ascii = (bytes) => String.fromCharCode(...bytes);
const be32 = (b, i) => ((b[i] << 24) | (b[i + 1] << 16) | (b[i + 2] << 8) | b[i + 3]) >>> 0;

export function validAvatar(data) {
    return (
        data.length <= MAX_BYTES &&
        data.length >= 24 &&
        SIGNATURE.every((b, i) => data[i] === b) &&
        ascii(data.subarray(12, 16)) === "IHDR" &&
        be32(data, 16) === SIDE &&
        be32(data, 20) === SIDE &&
        ascii(data.subarray(data.length - 8, data.length - 4)) === "IEND"
    );
}

export async function getAvatar(hub, onlineId) {
    const stored = hub.backend.avatar(onlineId);
    if (stored) return { status: 200, payload: stored };
    return { status: 200, payload: await plainPng(onlineId.toLowerCase()), placeholder: true };
}

// token_owner: the Online ID behind a "Bearer" shadNet token, or null.
function tokenOwner(hub, request) {
    if (!(request.headers.get("Authorization") ?? "").startsWith("Bearer ")) return null;
    const auth = authenticate(hub, request);
    if (auth.error) return null;
    return hub.db.getUsername(auth.userId);
}

export function storeAvatar(hub, request, onlineId, body) {
    const owner = tokenOwner(hub, request);
    if (owner === null || owner.toLowerCase() !== onlineId.toLowerCase()) {
        return { status: 403, payload: { code: 119, error: "not the owner of this avatar" } };
    }
    if (!validAvatar(body)) {
        return { status: 400, payload: { code: 142, error: `expected a ${SIDE}x${SIDE} PNG of at most ${MAX_BYTES} bytes` } };
    }
    hub.backend.storeAvatar(onlineId, body);
    return { status: 200, payload: { result: { success: true } } };
}
