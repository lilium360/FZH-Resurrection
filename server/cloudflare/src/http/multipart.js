// webapi_multipart.h: the multipart/mixed bodies of session create, invitations and game custom
// data, parsed the way shadNet does (lenient about line endings and a missing closing delimiter).

const encoder = new TextEncoder();
const latin1 = (bytes) => String.fromCharCode(...bytes);

function indexOf(haystack, needle, from = 0) {
    outer: for (let i = Math.max(0, from); i <= haystack.length - needle.length; i++) {
        for (let j = 0; j < needle.length; j++) {
            if (haystack[i + j] !== needle[j]) continue outer;
        }
        return i;
    }
    return -1;
}

const trimText = (s) => s.replace(/^[\t\n\v\f\r ]+|[\t\n\v\f\r ]+$/g, "");

export function extractBoundary(contentType) {
    const b = contentType.indexOf("boundary=");
    if (b < 0) return "";
    const v = trimText(contentType.slice(b + 9));
    if (v.startsWith('"')) {
        const end = v.indexOf('"', 1);
        return end > 0 ? v.slice(1, end) : v.slice(1);
    }
    const m = /[;, \t\r\n]/.exec(v);
    return m ? v.slice(0, m.index) : v;
}

// A header repeated with the same value arrives joined with ", "; one copy is kept.
export function normalizeContentType(contentType) {
    const ct = trimText(contentType);
    if (ct === "") return ct;
    const segments = [];
    let start = 0;
    let inQuotes = false;
    for (let i = 0; i < ct.length; i++) {
        if (ct[i] === '"') inQuotes = !inQuotes;
        else if (ct[i] === "," && !inQuotes) {
            segments.push(trimText(ct.slice(start, i)));
            start = i + 1;
        }
    }
    segments.push(trimText(ct.slice(start)));
    if (segments.length < 2) return ct;
    return segments.every((s) => s === segments[0]) ? segments[0] : ct;
}

// The boundary of a request's Content-Type, "" when it has none.
export const boundaryOf = (request) => extractBoundary(normalizeContentType(request.headers.get("Content-Type") ?? ""));

// [{ contentType, contentDescription, data }]
export function parseMultipartMixed(body, boundary) {
    const parts = [];
    const delim = encoder.encode(`--${boundary}`);
    let pos = indexOf(body, delim);
    if (pos < 0) return parts;
    pos += delim.length;
    while (pos < body.length) {
        if (body[pos] === 0x2d && body[pos + 1] === 0x2d) break;
        if (body[pos] === 0x0d && body[pos + 1] === 0x0a) pos += 2;
        else if (body[pos] === 0x0a) pos += 1;

        let sep = 4;
        let hdrEnd = indexOf(body, encoder.encode("\r\n\r\n"), pos);
        if (hdrEnd < 0) {
            hdrEnd = indexOf(body, encoder.encode("\n\n"), pos);
            sep = 2;
        }
        if (hdrEnd < 0) break;
        const headers = latin1(body.subarray(pos, hdrEnd));
        const bodyStart = hdrEnd + sep;
        let next = indexOf(body, delim, bodyStart);
        const unterminated = next < 0;
        if (unterminated) next = body.length;
        let bodyEnd = next;
        if (bodyEnd >= 2 && body[bodyEnd - 2] === 0x0d && body[bodyEnd - 1] === 0x0a) bodyEnd -= 2;
        else if (bodyEnd >= 1 && body[bodyEnd - 1] === 0x0a) bodyEnd -= 1;

        const part = { contentType: "", contentDescription: "", data: body.slice(bodyStart, Math.max(bodyStart, bodyEnd)) };
        for (const raw of headers.split("\n")) {
            const line = trimText(raw);
            const c = line.indexOf(":");
            if (c < 0) continue;
            const name = trimText(line.slice(0, c)).toLowerCase();
            const value = trimText(line.slice(c + 1));
            if (name === "content-type") part.contentType = value;
            else if (name === "content-description") part.contentDescription = value;
        }
        parts.push(part);
        if (unterminated) break;
        pos = next + delim.length;
    }
    return parts;
}
