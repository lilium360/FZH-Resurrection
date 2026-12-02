// json.dumps with Python's defaults, as backend.py answers: ", " and ": " separators, keys in
// insertion order and non-ASCII escaped.

function pyString(s) {
    let out = '"';
    for (let i = 0; i < s.length; i++) {
        const c = s.charCodeAt(i);
        if (c === 0x22) out += '\\"';
        else if (c === 0x5c) out += "\\\\";
        else if (c === 0x0a) out += "\\n";
        else if (c === 0x0d) out += "\\r";
        else if (c === 0x09) out += "\\t";
        else if (c === 0x08) out += "\\b";
        else if (c === 0x0c) out += "\\f";
        else if (c < 0x20 || c > 0x7e) out += c === 0x7f ? s[i] : `\\u${c.toString(16).padStart(4, "0")}`;
        else out += s[i];
    }
    return `${out}"`;
}

// float.__repr__: the shortest digits, positional for exponents -4..15.
function pyFloat(n) {
    const [mantissa, expText] = n.toExponential().split("e");
    const exp = Number(expText);
    if (exp < -4 || exp >= 16) {
        return `${mantissa}e${exp < 0 ? "-" : "+"}${String(Math.abs(exp)).padStart(2, "0")}`;
    }
    return String(n);
}

function pyNumber(n) {
    if (!Number.isFinite(n)) return Number.isNaN(n) ? "NaN" : n > 0 ? "Infinity" : "-Infinity";
    if (Number.isInteger(n)) return Number.isSafeInteger(n) ? String(n) : BigInt(n).toString();
    return pyFloat(n);
}

export function pyDumps(value) {
    if (value === null || value === undefined) return "null";
    if (typeof value === "boolean") return value ? "true" : "false";
    if (typeof value === "number") return pyNumber(value);
    if (typeof value === "string") return pyString(value);
    if (Array.isArray(value)) return `[${value.map(pyDumps).join(", ")}]`;
    return `{${Object.entries(value)
        .map(([k, v]) => `${pyString(k)}: ${pyDumps(v)}`)
        .join(", ")}}`;
}

// Handler._reply: a JSON body (none for null), or PNG bytes for an image.
export function pyResponse(status, payload, headers = [], placeholder = false) {
    const h = new Headers();
    const image = payload instanceof Uint8Array;
    h.set("Content-Type", image ? "image/png" : "application/json; charset=utf-8");
    if (image) {
        h.set("Cache-Control", "max-age=60");
        if (placeholder) h.set("X-Avatar-Placeholder", "1");
    }
    for (const [name, value] of headers) h.append(name, value);
    const body = image ? payload : payload === null ? null : pyDumps(payload);
    return new Response(status === 204 ? null : body, { status, headers: h });
}

// Python's len() of a str: code points, not UTF-16 units.
export const pyLen = (s) => Array.from(s).length;

export const pySlice = (s, n) => Array.from(s).slice(0, n).join("");
