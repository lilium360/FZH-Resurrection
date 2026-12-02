import { ACCESS_TOKEN_LIFETIME } from "../../authcodes.js";
import { qtTrimmed } from "../../database.js";
import { qtStringify } from "../qjson.js";
import { percentDecode } from "../query.js";
import { DEFAULT_REGION } from "./common.js";

// webapi_routes_authcode.cpp

const MAX_FORM_BODY = 8192;
const ERR_MISSING_PARAMETER = 4098;
const ERR_MALFORMED_PARAMETER = 4099;
const ERR_QUERY_ON_POST = 4130;
const ERR_UNAUTHORIZED_CLIENT = 4151;
const ERR_UNSUPPORTED_GRANT_TYPE = 4152;
const ERR_CLIENT_NOT_FOUND = 4161;
const ERR_ACCOUNT_UNAUTHORIZED = 3174913;
const CONSOLE_REDIRECT_URI = "orbis://games";
const PLACEHOLDER_BIRTH_YEAR = 1990;
const UUID_NAMESPACE = "6f9c3a52-6d1b-4a8e-9f0d-5b2c7e41a3d8";

const utf8 = new TextDecoder();
const encoder = new TextEncoder();

const noStore = (status, body) =>
    new Response(qtStringify(body), { status, headers: { "Content-Type": "application/json", "Cache-Control": "no-store" } });

function oauthError(status, error, description, code = 0) {
    const body = { error, error_description: description };
    if (code !== 0) body.error_code = code;
    return noStore(status, body);
}

const missingParameter = (name) =>
    oauthError(400, "invalid_request", `Mandatory parameter '${name}' is missing`, ERR_MISSING_PARAMETER);
const invalidClient = () => oauthError(401, "invalid_client", "Client credentials are missing", ERR_CLIENT_NOT_FOUND);

// application/x-www-form-urlencoded; null when a parameter repeats.
function parseForm(text) {
    const out = new Map();
    for (const pair of text.split("&")) {
        if (pair === "") continue;
        const eq = pair.indexOf("=");
        const key = percentDecode((eq < 0 ? pair : pair.slice(0, eq)).replaceAll("+", " "));
        if (out.has(key)) return null;
        out.set(key, percentDecode((eq < 0 ? "" : pair.slice(eq + 1)).replaceAll("+", " ")));
    }
    return out;
}

// QByteArray::fromBase64 skips characters outside the alphabet.
function lenientBase64(text) {
    let clean = text.replace(/[^A-Za-z0-9+/]/g, "");
    clean = clean.slice(0, clean.length - (clean.length % 4 === 1 ? 1 : 0));
    while (clean.length % 4 !== 0) clean += "=";
    const binary = atob(clean);
    return Uint8Array.from(binary, (c) => c.charCodeAt(0));
}

// HTTP Basic credentials, or client_id/client_secret in the form.
function readClient(request, form) {
    const auth = qtTrimmed(request.headers.get("Authorization") ?? "");
    if (auth.startsWith("Basic ") || auth.startsWith("basic ")) {
        const decoded = lenientBase64(qtTrimmed(auth.slice(6)));
        const colon = decoded.indexOf(0x3a);
        if (colon <= 0) return null;
        return { id: utf8.decode(decoded.subarray(0, colon)), secret: utf8.decode(decoded.subarray(colon + 1)) };
    }
    if (form && (form.get("client_id") ?? "") !== "") {
        return { id: form.get("client_id"), secret: form.get("client_secret") ?? "" };
    }
    return null;
}

async function stableUuid(kind, userId) {
    const ns = Uint8Array.from(UUID_NAMESPACE.replaceAll("-", "").match(/../g), (h) => parseInt(h, 16));
    const name = encoder.encode(`${kind}:${userId}`);
    const input = new Uint8Array(ns.length + name.length);
    input.set(ns);
    input.set(name, ns.length);
    const hash = new Uint8Array(await crypto.subtle.digest("SHA-1", input)).slice(0, 16);
    hash[6] = (hash[6] & 0x0f) | 0x50;
    hash[8] = (hash[8] & 0x3f) | 0x80;
    const hex = Array.from(hash, (b) => b.toString(16).padStart(2, "0")).join("");
    return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
}

function token(hub, ctx) {
    if (ctx.url.search !== "") {
        return oauthError(400, "invalid_request", "Query parameters not allowed for POST", ERR_QUERY_ON_POST);
    }
    const form = ctx.body.length <= MAX_FORM_BODY ? parseForm(utf8.decode(ctx.body)) : null;
    if (!form) return oauthError(400, "invalid_request", "Parameter is malformed", ERR_MALFORMED_PARAMETER);
    const grantType = form.get("grant_type") ?? "";
    if (grantType === "") return missingParameter("grant_type");
    if (grantType === "client_credentials") {
        return oauthError(400, "unauthorized_client", `Client does not have grant type: ${grantType}`, ERR_UNAUTHORIZED_CLIENT);
    }
    if (grantType !== "authorization_code") {
        return oauthError(400, "unsupported_grant_type", `Unsupported grant type: ${grantType}`, ERR_UNSUPPORTED_GRANT_TYPE);
    }
    const client = readClient(ctx.request, form);
    if (!client) return invalidClient();
    const code = form.get("code") ?? "";
    if (code === "") return missingParameter("code");
    const redirectUri = form.get("redirect_uri") ?? "";
    if (redirectUri === "") return missingParameter("redirect_uri");
    if (redirectUri !== CONSOLE_REDIRECT_URI) return oauthError(400, "redirect_uri_mismatch", "Redirect URI mismatch");

    const grant = hub.authCodes.redeem(code);
    if (!grant || grant.clientId !== client.id || hub.db.getUsername(grant.userId) === null) {
        return oauthError(400, "invalid_grant", "Bad Request");
    }
    const accessToken = hub.authCodes.issueAccessToken(grant);
    console.log(`WebAPI: authorization code redeemed for account ${grant.userId} client ${grant.clientId}`);
    return noStore(200, { access_token: accessToken, token_type: "bearer", expires_in: ACCESS_TOKEN_LIFETIME, scope: grant.scope });
}

async function tokenInfo(hub, ctx, query, [accessToken]) {
    const client = readClient(ctx.request, null);
    if (!client) return invalidClient();
    const grant = hub.authCodes.findAccessToken(accessToken);
    if (!grant) return oauthError(400, "invalid_token", "Token not found");
    const onlineId = hub.db.getUsername(grant.userId);
    if (grant.clientId !== client.id || onlineId === null) return oauthError(400, "invalid_token", "Token is invalid");
    return noStore(200, {
        scopes: grant.scope,
        expiration: new Date(grant.expiresAt * 1000).toISOString(),
        user_id: String(grant.userId),
        client_id: grant.clientId,
        duid: "",
        device_type: "PS4",
        is_sub_account: false,
        online_id: onlineId,
        country_code: DEFAULT_REGION.toUpperCase(),
        language_code: "en",
        user_uuid: await stableUuid("user", grant.userId),
        dcim_id: await stableUuid("dcim", grant.userId),
    });
}

function accountInfo(hub, ctx) {
    const auth = qtTrimmed(ctx.request.headers.get("Authorization") ?? "");
    const bearer = auth.toLowerCase().startsWith("bearer ") ? qtTrimmed(auth.slice(7)) : "";
    const grant = bearer === "" ? null : hub.authCodes.findAccessToken(bearer);
    const onlineId = grant ? hub.db.getUsername(grant.userId) : null;
    if (onlineId === null) return noStore(401, { error: { code: ERR_ACCOUNT_UNAUTHORIZED, message: "Unauthorized" } });
    return noStore(201, {
        accountId: String(grant.userId),
        age: new Date().getUTCFullYear() - PLACEHOLDER_BIRTH_YEAR,
        communityDomain: "a0",
        dateOfBirth: `${PLACEHOLDER_BIRTH_YEAR}/01/01`,
        language: "en",
        onlineId,
        parentalControl: { RestrictChat: false, RestrictUGM: false, RestrictStoreContent: false },
        region: DEFAULT_REGION,
        subaccount: false,
    });
}

export function register(router) {
    router.add("POST", "/2.0/oauth/token", token);
    router.add("GET", "/2.0/oauth/token/<arg>", tokenInfo);
    router.add("GET", "/vl/api/v1/s2s/users/me/info", accountInfo);
}
