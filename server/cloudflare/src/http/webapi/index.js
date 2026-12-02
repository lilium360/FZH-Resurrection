import { Router } from "../router.js";
import { qtJson } from "../qjson.js";
import { QueryItems } from "../query.js";
import { authenticate } from "./auth.js";
import * as commerce from "./commerce.js";
import { WEBAPI_TOO_LARGE_BODY, jsonError } from "./common.js";
import * as entitlements from "./entitlements.js";
import * as gameCustomData from "./gamecustomdata.js";
import * as identity from "./identity.js";
import * as invitations from "./invitations.js";
import * as oauth from "./oauth.js";
import * as presence from "./presence.js";
import * as profile from "./profile.js";
import * as sessions from "./sessions.js";
import * as users from "./users.js";

// webapi_server.cpp: the routes in shadNet's order, then the missing handler.

export const MAX_BODY = 4 * 1024 * 1024;

const withAuth = (fn) => (hub, ctx, query, args) => {
    const auth = authenticate(hub, ctx.request);
    if (auth.error) return auth.error;
    return fn(hub, ctx, auth, query, args);
};

const router = new Router();
router.add(null, "/status", () => qtJson(200, { ok: true, service: "shadnet-webapi" }));
users.register(router, withAuth);
profile.register(router, withAuth);
presence.register(router, withAuth);
sessions.register(router, withAuth);
invitations.register(router, withAuth);
sessions.registerLate(router, withAuth);
identity.register(router, withAuth);
oauth.register(router);
entitlements.register(router, withAuth);
commerce.register(router, withAuth);
gameCustomData.register(router, withAuth);

const PREFIXES = ["/v1/", "/v2/", "/v3/", "/2.0/", "/vl/"];

// True when the path is the WebAPI's: a route has it, or it sits under a WebAPI prefix.
export function isWebApiPath(method, path) {
    return router.match(method, path).pathKnown || path === "/status" || PREFIXES.some((p) => path.startsWith(p));
}

export const isStatusPath = (path) => path === "/status";

function missing(hub, request, url) {
    const auth = authenticate(hub, request);
    const who = auth.error ? (request.headers.has("Authorization") ? "invalid token" : "unauthenticated") : auth.npid;
    console.log(`WebAPI: unhandled ${request.method} ${url.pathname} from ${who}`);
    return qtJson(404, { error: { code: 0x80920005, message: "Endpoint not implemented" } });
}

export async function handleWebApi(hub, request, url) {
    const { handler, args } = router.match(request.method, url.pathname);
    if (!handler) return missing(hub, request, url);
    const declared = Number(request.headers.get("Content-Length") ?? 0);
    if (declared > MAX_BODY) return jsonError(413, WEBAPI_TOO_LARGE_BODY, "Request body too large");
    const body = new Uint8Array(await request.arrayBuffer());
    if (body.length > MAX_BODY) return jsonError(413, WEBAPI_TOO_LARGE_BODY, "Request body too large");
    return handler(hub, { body, request, url }, new QueryItems(url.search), args);
}
