import { qtTrimmed } from "../../database.js";
import { qtJson } from "../qjson.js";

const ERR_INVALID_TOKEN = 0x80920001;
const ERR_INVALID_HEADER = 0x80920002;

const unauthorized = (code, message) => qtJson(401, { error: { code, message } });

// WebApiAuth::Authenticate: { userId, npid } for the account whose token is the bearer, or
// { error } with the reply.
export function authenticate(hub, request) {
    const raw = request.headers.get("Authorization") ?? "";
    if (raw === "") return { error: unauthorized(ERR_INVALID_HEADER, "Missing Authorization header") };
    const auth = qtTrimmed(raw);
    if (auth.slice(0, 7).toLowerCase() !== "bearer ") {
        return { error: unauthorized(ERR_INVALID_HEADER, "Authorization scheme must be Bearer") };
    }
    const token = qtTrimmed(auth.slice(7));
    if (token === "") return { error: unauthorized(ERR_INVALID_HEADER, "Empty bearer token") };
    const row = hub.ctx.storage.sql.exec("SELECT user_id, username FROM account WHERE token=?", token).toArray()[0];
    if (!row) return { error: unauthorized(ERR_INVALID_TOKEN, "Invalid bearer token") };
    return { userId: row.user_id, npid: row.username };
}
