// Durable Object SQLite refuses a row or value over 2 MB. Score data may be up to the board's
// upload limit (6,000,000 bytes by default) and a request up to 8 MiB, so large values are stored
// as numbered parts of at most PART_SIZE bytes.
export const PART_SIZE = 1 << 20;

// SQLite binds an ArrayBuffer as a BLOB.
export const toBlob = (bytes) => bytes.slice().buffer;

export const fromBlob = (value) => (value instanceof ArrayBuffer ? new Uint8Array(value) : new Uint8Array(0));

// At least one part, so an empty value is still stored.
export function splitParts(bytes) {
    const parts = [];
    for (let offset = 0; offset === 0 || offset < bytes.length; offset += PART_SIZE) {
        parts.push(bytes.subarray(offset, offset + PART_SIZE));
    }
    return parts;
}

// `rows` in part order, each with a `data` column.
export function joinParts(rows) {
    const chunks = rows.map((r) => fromBlob(r.data));
    const out = new Uint8Array(chunks.reduce((n, c) => n + c.length, 0));
    let offset = 0;
    for (const c of chunks) {
        out.set(c, offset);
        offset += c.length;
    }
    return out;
}
