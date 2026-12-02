const encoder = new TextEncoder();
const decoder = new TextDecoder();

// Percent-decoding that keeps a malformed escape as it is (QUrl::fromPercentEncoding).
export function percentDecode(text) {
    if (!text.includes("%")) return text;
    const bytes = encoder.encode(text);
    const out = [];
    for (let i = 0; i < bytes.length; i++) {
        const b = bytes[i];
        if (b === 0x25 && i + 2 < bytes.length) {
            const hex = String.fromCharCode(bytes[i + 1], bytes[i + 2]);
            if (/^[0-9A-Fa-f]{2}$/.test(hex)) {
                out.push(parseInt(hex, 16));
                i += 2;
                continue;
            }
        }
        out.push(b);
    }
    return decoder.decode(new Uint8Array(out));
}

// QUrlQuery as shadNet reads it: a "+" stays a plus, and a repeated item answers its first value.
export class QueryItems {
    constructor(search) {
        this.items = [];
        const raw = search.startsWith("?") ? search.slice(1) : search;
        if (raw === "") return;
        for (const pair of raw.split("&")) {
            if (pair === "") continue;
            const eq = pair.indexOf("=");
            const name = percentDecode(eq < 0 ? pair : pair.slice(0, eq));
            this.items.push([name, percentDecode(eq < 0 ? "" : pair.slice(eq + 1))]);
        }
    }

    has(name) {
        return this.items.some(([n]) => n === name);
    }

    value(name) {
        return this.items.find(([n]) => n === name)?.[1] ?? "";
    }

    all(name) {
        return this.items.filter(([n]) => n === name).map(([, v]) => v);
    }

    names() {
        return this.items.map(([n]) => n);
    }
}

const INTEGER = /^[\t\n\v\f\r ]*([+-]?\d+)[\t\n\v\f\r ]*$/;

// QString::toInt: a base-10 integer in range, else null.
export function qtInt(text) {
    const m = INTEGER.exec(text);
    if (!m) return null;
    const value = Number(m[1]);
    return value >= -(2 ** 31) && value < 2 ** 31 ? value : null;
}

// QString::toLongLong, as a BigInt (account ids are printed back exactly), else null.
export function qtLongLong(text) {
    const m = INTEGER.exec(text);
    if (!m) return null;
    const value = BigInt(m[1]);
    return value >= -(2n ** 63n) && value < 2n ** 63n ? value : null;
}

// QString::split(',', Qt::SkipEmptyParts).
export const splitList = (text, sep = ",") => text.split(sep).filter((s) => s !== "");

// QString::trimmed for ASCII whitespace.
export const trimmed = (s) => s.replace(/^[\t\n\v\f\r ]+|[\t\n\v\f\r ]+$/g, "");

// Python's parse_qs: "+" is a space, blank values are dropped.
export function pyParseQs(search) {
    const out = new Map();
    const raw = search.startsWith("?") ? search.slice(1) : search;
    for (const pair of raw.split("&")) {
        if (pair === "") continue;
        const eq = pair.indexOf("=");
        if (eq < 0) continue;
        const value = percentDecode(pair.slice(eq + 1).replaceAll("+", " "));
        if (value === "") continue;
        const name = percentDecode(pair.slice(0, eq).replaceAll("+", " "));
        if (!out.has(name)) out.set(name, []);
        out.get(name).push(value);
    }
    return out;
}
