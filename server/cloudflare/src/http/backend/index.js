import { pyDumps, pyResponse } from "../pyjson.js";
import { pyParseQs } from "../query.js";
import { account, fail } from "./account.js";
import { AVATAR_PATH, getAvatar, plainPng, storeAvatar } from "./avatar.js";
import { parse, statelessParse } from "./parse.js";
import { clockTime, shownHeaders, shownPath, shownReply, shownRequestBody } from "./requestlog.js";

// backend.py's Handler.route as it runs on a public address: only the game's API (/parse/, the
// login service, avatars), /account/v1/ are served.

const MAX_BODY = 1 << 20;
const METHODS = new Set(["GET", "POST", "PUT", "DELETE"]);
const AUTH = "https://auth.firewall.casa";
const GATEWAY = "https://gateway.firewall.casa/";
const encoder = new TextEncoder();

export const clientIp = (request) => request.headers.get("CF-Connecting-IP") ?? "";

const notImplemented = () => ({ status: 404, payload: { code: 141, error: "not implemented" } });

// The environment list; the game picks the one named in its configuration (EnvAutoLogin).
function discovery() {
    const environment = { auth: AUTH, psnEnvironment: "np" };
    return { status: 200, payload: { environments: { dev: { ...environment }, "prod-qa": { ...environment }, prod: { ...environment } } } };
}

const tokenUrlsafe = (n) => btoa(String.fromCharCode(...crypto.getRandomValues(new Uint8Array(n)))).replaceAll("+", "-").replaceAll("/", "_").replace(/=+$/, "");

// uuid.uuid5(NAMESPACE_OID, name).int % 900000, from the SHA-1 of the name.
async function stableUid(name) {
    const ns = Uint8Array.from("6ba7b8129dad11d180b400c04fd430c8".match(/../g), (h) => parseInt(h, 16));
    const input = new Uint8Array([...ns, ...encoder.encode(name)]);
    const hash = new Uint8Array(await crypto.subtle.digest("SHA-1", input)).slice(0, 16);
    hash[6] = (hash[6] & 0x0f) | 0x50;
    hash[8] = (hash[8] & 0x3f) | 0x80;
    const value = BigInt(`0x${Array.from(hash, (b) => b.toString(16).padStart(2, "0")).join("")}`);
    return String(100000n + (value % 900000n));
}

// The studio login service. The mod pak turns this login off, so nothing reads what it answers
// and every code is accepted.
async function serviceLogin(query) {
    const provider = (query.get("provider") ?? [""])[0];
    const code = (query.get("code") ?? [""])[0];
    const uid = await stableUid(code || provider);
    const now = new Date().toISOString().slice(0, 19) + ".000Z";
    return {
        status: 200,
        payload: {
            user: { id: uid, userId: uid, name: `player${uid}`, provider },
            session: {
                id: uid,
                token: tokenUrlsafe(24),
                accessToken: tokenUrlsafe(24),
                sessionToken: tokenUrlsafe(24),
                expires: "2099-01-01T00:00:00.000Z",
            },
            properties: { firstLogin: now, lastLogin: now, Preorder: false },
            gateway: GATEWAY,
            firstLogin: now,
            lastLogin: now,
            Preorder: false,
        },
    };
}

const parseResource = (path) => (path.startsWith("/parse/") ? path.slice("/parse/".length) : null);

function parseBody(body) {
    if (body.length === 0) return {};
    try {
        return JSON.parse(new TextDecoder().decode(body));
    } catch {
        return {};
    }
}

// The answer of the routes that need no state, or null when the Hub must answer.
async function stateless(method, url, host) {
    const path = url.pathname;
    if (AVATAR_PATH.test(path) && (method === "GET" || method === "PUT")) return null;
    if (method === "GET" && path.startsWith("/shad_net/assets/avatar/")) return { status: 200, payload: await plainPng("") };
    if (path.startsWith("/account/") || path.startsWith("/status/")) return null;
    const resource = parseResource(path);
    if (resource === null && path !== "/") return notImplemented();
    if (resource !== null) return statelessParse(method, resource);
    const query = pyParseQs(url.search);
    if (query.has("provider")) return serviceLogin(query);
    if (method === "GET" && query.size === 0) return discovery();
    return { status: 404, payload: { code: 141, error: `not implemented: ${method} ${host}${path}` } };
}

async function route(hub, ctx) {
    const path = ctx.url.pathname;
    const avatar = AVATAR_PATH.exec(path);
    if (avatar && ctx.method === "GET") return getAvatar(hub, avatar[1]);
    if (avatar && ctx.method === "PUT") return storeAvatar(hub, ctx.request, avatar[1], ctx.body);
    if (path.startsWith("/account/")) return account(hub, ctx);
    if (path.startsWith("/status/")) return fail(404, "not_found", "No such endpoint.");
    const resource = parseResource(path);
    if (resource === null) return stateless(ctx.method, ctx.url, ctx.request.headers.get("Host") ?? "");
    return parse(hub, ctx, resource, pyParseQs(ctx.url.search), parseBody(ctx.body));
}

function logLine(request, url, body, status, sent, note) {
    const head = `${clockTime()} ${request.method} ${request.headers.get("Host") ?? ""}${shownPath(url.pathname, url.search)}`;
    return `${head}\n  headers: ${shownHeaders(request.headers)}\n  body: ${shownRequestBody(body)}\n  -> ${status} ${shownReply(sent, 2000)}${note}\n`;
}

async function readBody(request) {
    const declared = request.headers.get("Content-Length");
    const n = declared === null || declared === "" ? 0 : /^\s*\d+\s*$/.test(declared) ? Number(declared) : -1;
    if (!(n >= 0 && n <= MAX_BODY)) return null;
    const body = new Uint8Array(await request.arrayBuffer());
    return body.length <= MAX_BODY ? body : null;
}

async function respond(request, url, answer) {
    const ctx = { request, url, method: request.method, ip: clientIp(request), headers: [], body: new Uint8Array(0) };
    let note = "";
    let result;
    if (!METHODS.has(request.method)) {
        return { response: new Response("Unsupported method", { status: 501 }), line: null };
    }
    const body = await readBody(request);
    if (body === null) {
        result = { status: 413, payload: { code: 1, error: "request body too large" } };
    } else {
        ctx.body = body;
        try {
            result = await answer(ctx);
        } catch (e) {
            result = { status: 500, payload: { code: 1, error: "internal error" } };
            note = `\n  error: ${e?.name ?? "Error"}: ${e?.message ?? e}`;
        }
    }
    const response = pyResponse(result.status, result.payload, ctx.headers, result.placeholder === true);
    const sent = result.payload instanceof Uint8Array ? result.payload : result.payload === null ? new Uint8Array(0) : encoder.encode(pyDumps(result.payload));
    return { response, line: logLine(request, url, ctx.body, result.status, sent, note) };
}

// In the Hub: every backend request, written to the request log.
export async function handleBackend(hub, request, url) {
    const { response, line } = await respond(request, url, (ctx) => route(hub, ctx));
    if (line !== null) hub.requestLog.write(line);
    return response;
}

// In the Worker: the answer of a stateless route, or null. `print`: to the Worker's log as well, which
// Cloudflare keeps for a few days; a console would keep it for good.
export async function statelessBackend(request, url, print) {
    if (!METHODS.has(request.method)) return null;
    let answer;
    try {
        answer = await stateless(request.method, url, request.headers.get("Host") ?? "");
    } catch {
        return null;
    }
    if (answer === null) return null;
    const { response, line } = await respond(request, url, async () => answer);
    if (print) console.log(line);
    return response;
}
