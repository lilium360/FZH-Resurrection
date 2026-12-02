// QJsonDocument as shadNet's WebAPI writes and reads it: Compact output with the keys of every
// object in sorted order, and the QJsonValue conversions with their defaults.

const decoder = new TextDecoder("utf-8", { fatal: false });

export function qtStringify(value) {
    if (value === null || value === undefined) return "null";
    if (typeof value === "string" || typeof value === "number" || typeof value === "boolean") {
        return JSON.stringify(value);
    }
    if (Array.isArray(value)) return `[${value.map(qtStringify).join(",")}]`;
    const keys = Object.keys(value)
        .filter((k) => value[k] !== undefined)
        .sort();
    return `{${keys.map((k) => `${JSON.stringify(k)}:${qtStringify(value[k])}`).join(",")}}`;
}

export function qtJson(status, body, headers = {}) {
    return new Response(qtStringify(body), { status, headers: { "Content-Type": "application/json", ...headers } });
}

export const noContent = () => new Response(null, { status: 204 });

export const octets = (bytes, type = "application/octet-stream") =>
    new Response(bytes, { status: 200, headers: { "Content-Type": type } });

// ParseJsonBody: a UTF-8 BOM and trailing NUL or whitespace are dropped. Returns the object or
// array, or undefined when the text is not one.
export function parseJsonBody(bytes) {
    let begin = 0;
    let end = bytes.length;
    if (end >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) begin = 3;
    while (end > begin && [0, 0x20, 0x09, 0x0d, 0x0a].includes(bytes[end - 1])) end--;
    try {
        const value = JSON.parse(decoder.decode(bytes.subarray(begin, end)));
        return value !== null && typeof value === "object" ? value : undefined;
    } catch {
        return undefined;
    }
}

export const isObject = (v) => v !== null && typeof v === "object" && !Array.isArray(v);

export const qv = {
    str: (v) => (typeof v === "string" ? v : ""),
    int: (v, fallback = 0) => (Number.isInteger(v) && v >= -(2 ** 31) && v < 2 ** 31 ? v : fallback),
    integer: (v) => (Number.isInteger(v) ? v : 0),
    bool: (v, fallback = false) => (typeof v === "boolean" ? v : fallback),
    arr: (v) => (Array.isArray(v) ? v : []),
    obj: (v) => (isObject(v) ? v : {}),
    has: (o, key) => Object.prototype.hasOwnProperty.call(o, key),
};

// QJsonValue entry of an id list: a number by its integer value, anything else as its string.
export const idEntry = (v) => (typeof v === "number" ? String(qv.integer(v)) : qv.str(v));
