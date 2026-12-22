import { registerAccount } from "../../commands/account.js";
import { ErrorType } from "../../protocol.js";
import { getSession, socketsOfUser } from "../../session.js";
import { normalizedName } from "./config.js";

// backend.py's account API for the launcher (/account/v1/) and the relay status (/status/v1/).

export const API_LIMIT = [30, 600];
export const STATUS_LIMIT = [60, 600];
const ACCOUNT_MAX_BODY = 4096;
const NAME_PATH = /^\/account\/v1\/names\/([^/]*)$/;
const ONLINE_ID = /^[A-Za-z0-9_-]{3,16}$/;
const PASSWORD = /^[A-Za-z0-9_-]{43}$/;
const AUTH_CODE = /^[A-Za-z0-9]{1,64}$/;
const OAUTH_CLIENT = "fzh-backend";
const RESERVED_PREFIXES = [
    "admin", "moderator", "system", "support", "staff", "official", "shadnet", "shadps4", "fzh", "firewall",
    "zerohour", "resurrection", "firstcontact", "playstation",
];
const RESERVED_NAMES = new Set([
    "root", "server", "sony", "psn", "mod", "mods", "null", "undefined", "guest", "player", "deleteduser",
    "everyone", "anonymous", "unknown",
]);
const decoder = new TextDecoder();

export const fail = (status, error, message, extra = {}) => ({ status, payload: { error, message, ...extra } });

export function tooMany(ctx, wait) {
    ctx.headers.push(["Retry-After", String(wait)]);
    return fail(429, "rate_limited", `Too many requests from this address. Try again in ${wait} seconds.`, { retryAfter: wait });
}

export function jsonObject(body) {
    try {
        const value = JSON.parse(decoder.decode(body));
        return value !== null && typeof value === "object" && !Array.isArray(value) ? value : null;
    } catch {
        return null;
    }
}

function reserved(cfg, onlineId) {
    const name = normalizedName(onlineId);
    return RESERVED_NAMES.has(name) || cfg.reserved.has(name) || RESERVED_PREFIXES.some((p) => name.startsWith(p));
}

function registrationWait(hub, ip) {
    const cfg = hub.backendConfig;
    const keys = [`reg-day|${ip}`, `reg-cool|${ip}`, "reg-all"];
    const wait = Math.max(
        hub.limiter.retryAfter(keys[0], cfg.registerPerDay, 86400),
        cfg.registerCooldown ? hub.limiter.retryAfter(keys[1], 1, cfg.registerCooldown) : 0,
        hub.limiter.retryAfter(keys[2], cfg.registerGlobalPerHour, 3600),
    );
    return { wait, keys };
}

function register(hub, ctx) {
    if (!hub.backendConfig.registration) return fail(503, "registration_closed", "This server does not register accounts.");
    const data = jsonObject(ctx.body);
    const onlineId = data?.onlineId;
    const password = data?.password;
    if (typeof onlineId !== "string" || typeof password !== "string") {
        return fail(400, "invalid_request", "Send a JSON object with onlineId and password.");
    }
    if (!ONLINE_ID.test(onlineId)) return fail(400, "invalid_name", "An Online ID has 3-16 letters, digits, _ or -.");
    if (reserved(hub.backendConfig, onlineId)) return fail(403, "reserved_name", "That Online ID is reserved.");
    if (!PASSWORD.test(password)) {
        return fail(400, "invalid_request", "The password must be 43 characters of A-Z, a-z, 0-9, _ and -.");
    }
    const { wait, keys } = registrationWait(hub, ctx.ip);
    if (wait) return tooMany(ctx, wait);
    if (hub.backend.account(onlineId)) return fail(409, "name_taken", "That Online ID is taken.");
    const code = registerAccount(hub, {
        npid: onlineId,
        password,
        avatarUrl: `http://fzh.avatar/a/${onlineId}.png`,
        email: `${onlineId.toLowerCase()}@users.invalid`,
    });
    if (code === ErrorType.CreationExistingUsername || code === ErrorType.CreationExistingEmail) {
        return fail(409, "name_taken", "That Online ID is taken.");
    }
    if (code === ErrorType.InvalidInput) return fail(400, "invalid_name", "The account server refused that Online ID.");
    if (code !== ErrorType.NoError) return fail(502, "shadnet_unavailable", `The account server answered with error ${code}.`);
    hub.backend.addAccount(onlineId);
    hub.limiter.record(...keys);
    return { status: 201, payload: { onlineId } };
}

function lookup(hub, onlineId) {
    if (!ONLINE_ID.test(onlineId)) return fail(400, "invalid_name", "An Online ID has 3-16 letters, digits, _ or -.");
    const record = hub.backend.account(onlineId);
    if (record === null) return fail(404, "not_found", "No account with that Online ID was registered here.");
    return { status: 200, payload: { onlineId: record.onlineId } };
}

// The launcher redeems the authorization code it got over the binary protocol; the game may then
// log in for that account from the same address.
function play(hub, ctx) {
    const data = jsonObject(ctx.body);
    const code = data?.code;
    if (typeof code !== "string" || !AUTH_CODE.test(code)) {
        return fail(400, "invalid_request", "Send a JSON object with the authorization code as code.");
    }
    const grant = hub.authCodes.redeem(code);
    const onlineId = grant ? hub.db.getUsername(grant.userId) : null;
    if (!grant || grant.clientId !== OAUTH_CLIENT || !onlineId) {
        return fail(401, "invalid_code", "The authorization code is unknown, used or expired.");
    }
    const accountId = String(grant.userId);
    const seconds = hub.backendConfig.sessionSeconds;
    // The launcher's session may come from another address than this request (IPv4 there, IPv6
    // here), and the game's requests from either: both are the player's.
    const sessions = socketsOfUser(hub.connections, grant.userId).map((ws) => getSession(ws).peerAddr);
    for (const ip of new Set([ctx.ip, ...sessions.filter(Boolean)])) {
        hub.backend.grant(accountId, onlineId, ip, seconds);
    }
    return { status: 200, payload: { accountId, onlineId, address: ctx.ip, expiresIn: seconds } };
}

export function account(hub, ctx) {
    ctx.headers.push(["Cache-Control", "no-store"]);
    const wait = hub.limiter.take(`api|${ctx.ip}`, ...API_LIMIT);
    if (wait) return tooMany(ctx, wait);
    if (ctx.body.length > ACCOUNT_MAX_BODY) return fail(413, "too_large", `The request body is larger than ${ACCOUNT_MAX_BODY} bytes.`);
    const path = ctx.url.pathname;
    const routes = new Map([
        ["/account/v1/register", ["POST", () => register(hub, ctx)]],
        ["/account/v1/play", ["POST", () => play(hub, ctx)]],
    ]);
    const name = NAME_PATH.exec(path);
    if (name) routes.set(path, ["GET", () => lookup(hub, pyUnquote(name[1]))]);
    const route = routes.get(path);
    if (!route) return fail(404, "not_found", "No such endpoint.");
    const [allowed, handler] = route;
    if (ctx.method !== allowed) {
        ctx.headers.push(["Allow", allowed]);
        return fail(405, "method_not_allowed", `Use ${allowed}.`);
    }
    return handler();
}

// urllib.parse.unquote: invalid UTF-8 becomes U+FFFD, a malformed escape stays.
function pyUnquote(text) {
    const bytes = [];
    const enc = new TextEncoder();
    for (let i = 0; i < text.length; i++) {
        if (text[i] === "%" && /^[0-9A-Fa-f]{2}$/.test(text.slice(i + 1, i + 3))) {
            bytes.push(parseInt(text.slice(i + 1, i + 3), 16));
            i += 2;
        } else {
            bytes.push(...enc.encode(text[i]));
        }
    }
    return decoder.decode(new Uint8Array(bytes));
}

export function status(hub, ctx) {
    const reply = hub.relaySource.reply();
    if (reply === null || ctx.url.pathname !== "/status/v1/relays") return fail(404, "not_found", "No such endpoint.");
    const wait = hub.limiter.take(`status|${ctx.ip}`, ...STATUS_LIMIT);
    if (wait) return tooMany(ctx, wait);
    if (ctx.method !== "GET") {
        ctx.headers.push(["Allow", "GET"]);
        return fail(405, "method_not_allowed", "Use GET.");
    }
    ctx.headers.push(["Cache-Control", "max-age=30"]);
    return { status: 200, payload: reply };
}
