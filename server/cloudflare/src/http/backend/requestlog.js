import { pyDumps, pySlice } from "../pyjson.js";
import { percentDecode } from "../query.js";

// backend.py's request log with its redaction, kept as a ring of numbered slots so each line is
// one row written. A request body is never logged, only its size and, for JSON, its key names.

const SECRET_NAME = /pass|secret|token|key|auth|^code$/i;
const SECRET_HEADERS = new Set(["cookie", "x-parse-application-id", "x-parse-rest-api-key", "x-parse-session-token"]);
const REDACTED = "<redacted>";
const decoder = new TextDecoder();

const SCHEMA = `CREATE TABLE IF NOT EXISTS request_log(
    slot INTEGER NOT NULL PRIMARY KEY,
    seq  INTEGER NOT NULL,
    line TEXT    NOT NULL)`;

export function redact(value) {
    if (Array.isArray(value)) return value.map(redact);
    if (value !== null && typeof value === "object") {
        return Object.fromEntries(
            Object.entries(value).map(([k, v]) => [k, typeof v === "string" && SECRET_NAME.test(k) ? REDACTED : redact(v)]),
        );
    }
    return value;
}

// shown_path: the path with the values of secret query parameters replaced.
export function shownPath(path, search) {
    if (search === "" || search === "?") return path;
    const pairs = [];
    for (const pair of search.slice(1).split("&")) {
        if (pair === "") continue;
        const eq = pair.indexOf("=");
        const name = percentDecode((eq < 0 ? pair : pair.slice(0, eq)).replaceAll("+", " "));
        const value = percentDecode((eq < 0 ? "" : pair.slice(eq + 1)).replaceAll("+", " "));
        pairs.push([name, SECRET_NAME.test(name) ? REDACTED : value]);
    }
    return `${path}?${pairs.map(([k, v]) => `${quotePlus(k)}=${quotePlus(v)}`).join("&")}`;
}

// urllib's quote_plus with backend.py's extra safe characters.
const quotePlus = (s) =>
    Array.from(new TextEncoder().encode(s), (b) => {
        const c = String.fromCharCode(b);
        if (/[A-Za-z0-9_.~<>{}":,-]/.test(c)) return c;
        return b === 0x20 ? "+" : `%${b.toString(16).toUpperCase().padStart(2, "0")}`;
    }).join("");

export function shownRequestBody(raw) {
    if (raw.length === 0) return "";
    if (raw[0] === 0x89 && raw[1] === 0x50 && raw[2] === 0x4e && raw[3] === 0x47) return `<png, ${raw.length} bytes>`;
    try {
        const value = JSON.parse(decoder.decode(raw));
        if (value !== null && typeof value === "object" && !Array.isArray(value)) {
            return `<${raw.length} bytes, keys ${pyDumps(Object.keys(value))}>`;
        }
    } catch {
        // Not JSON: only its size is shown.
    }
    return `<${raw.length} bytes>`;
}

export function shownReply(raw, limit) {
    if (raw.length === 0) return "";
    if (raw[0] === 0x89 && raw[1] === 0x50 && raw[2] === 0x4e && raw[3] === 0x47) return `<png, ${raw.length} bytes>`;
    const text = decoder.decode(raw);
    try {
        return pySlice(pyDumps(redact(JSON.parse(text))), limit);
    } catch {
        return pySlice(text, limit);
    }
}

export function shownHeaders(headers) {
    const out = {};
    for (const [k, v] of headers) out[k] = SECRET_HEADERS.has(k.toLowerCase()) || SECRET_NAME.test(k) ? REDACTED : v;
    return pyDumps(out);
}

export const clockTime = (ms = Date.now()) => new Date(ms).toISOString().slice(11, 19);

export class RequestLog {
    constructor(storage, entries) {
        this.sql = storage.sql;
        this.entries = entries;
        this.sql.exec(SCHEMA);
        this.seq = this.sql.exec("SELECT MAX(seq) AS n FROM request_log").one().n ?? 0;
    }

    write(line) {
        if (this.entries <= 0) return;
        this.seq += 1;
        this.sql.exec(
            "INSERT INTO request_log(slot, seq, line) VALUES(?, ?, ?) ON CONFLICT(slot) DO UPDATE SET seq=excluded.seq, line=excluded.line",
            this.seq % this.entries,
            this.seq,
            line,
        );
    }

    lines() {
        return this.sql
            .exec("SELECT line FROM request_log WHERE seq > ? ORDER BY seq", this.seq - this.entries)
            .toArray()
            .map((r) => r.line);
    }
}
