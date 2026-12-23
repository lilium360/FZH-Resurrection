// POST /admin/v1/import: rows of a former server (shadNet's database, backend.py's files), sent by
// tools/import.mjs. It exists only while the IMPORT_KEY secret is set and answers 404 otherwise.
// Rows are added: one whose key is already taken is skipped and counted, unless the request says
// "replace": true, which puts the sent row in its place.
//
//   { "tables": { "<table>": [ { "<column>": value, ... }, ... ] }, "replace": false }
//
// A value { "base64": "..." } is a blob and { "int": "..." } an integer too large for a JSON number.
// The reply counts, per table, the rows added and skipped.
// GET answers with the columns of each table that can be imported, so the sender can leave out
// those a former server had and this one has not, and with the accounts there are ([user_id, username]),
// so it can tell those that would get what belongs to another.

const TABLES = new Set([
    "account",
    "account_timestamp",
    "friendship",
    "score_table",
    "score",
    "tus_variable",
    "tus_vuser_variable",
    "title_name",
    "user_trophies",
    "trophy_meta",
    "trophy_group",
    "entitlement",
    "commerce_label",
    "backend_account",
    "backend_player",
    "backend_purchase",
    "backend_avatar",
]);
const MAX_ROWS = 5000;

const json = (status, body) => new Response(JSON.stringify(body), { status, headers: { "Content-Type": "application/json", "Cache-Control": "no-store" } });

export function sameText(a, b) {
    const [x, y] = [new TextEncoder().encode(a), new TextEncoder().encode(b)];
    let diff = x.length ^ y.length;
    for (let i = 0; i < x.length; i++) diff |= x[i] ^ y[i % Math.max(y.length, 1)];
    return diff === 0;
}

function value(v) {
    if (v !== null && typeof v === "object") {
        if (typeof v.int === "string" && /^-?\d{1,19}$/.test(v.int)) return v.int;
        if (typeof v.base64 !== "string") throw new Error("a value is neither a scalar nor a blob");
        return Uint8Array.from(atob(v.base64), (c) => c.charCodeAt(0));
    }
    return typeof v === "boolean" ? Number(v) : v;
}

export async function importData(hub, request) {
    const key = hub.env.IMPORT_KEY;
    if (typeof key !== "string" || key.length < 32) return json(404, { error: "not_found" });
    if (request.method !== "POST" && request.method !== "GET") return json(405, { error: "method_not_allowed" });
    if (!sameText(request.headers.get("Authorization") ?? "", `Bearer ${key}`)) return json(401, { error: "unauthorized" });
    const sql = hub.ctx.storage.sql;
    const columnsOf = (table) => sql.exec(`SELECT name FROM pragma_table_info('${table}')`).toArray().map((c) => c.name);
    if (request.method === "GET") {
        const accounts = sql.exec("SELECT user_id, username FROM account").toArray().map((a) => [a.user_id, a.username]);
        return json(200, { tables: Object.fromEntries([...TABLES].map((t) => [t, columnsOf(t)])), accounts });
    }
    let tables = null;
    let verb = "INSERT OR IGNORE";
    try {
        const body = await request.json();
        tables = body.tables;
        if (body.replace === true) verb = "INSERT OR REPLACE";
    } catch {
        tables = null;
    }
    if (tables === null || typeof tables !== "object" || Array.isArray(tables)) return json(400, { error: "invalid_request" });

    const result = {};
    try {
        hub.ctx.storage.transactionSync(() => {
            for (const [table, rows] of Object.entries(tables)) {
                if (!TABLES.has(table) || !Array.isArray(rows) || rows.length > MAX_ROWS) throw new Error(`table ${table}: not importable`);
                const columns = new Set(columnsOf(table));
                let added = 0;
                for (const row of rows) {
                    const names = Object.keys(row ?? {});
                    const unknown = names.filter((n) => !columns.has(n));
                    if (names.length === 0 || unknown.length) throw new Error(`table ${table}: unknown columns ${unknown.join(", ")}`);
                    const places = names.map((n) => (typeof row[n]?.int === "string" ? "CAST(? AS INTEGER)" : "?"));
                    const statement = `${verb} INTO ${table}(${names.join(", ")}) VALUES(${places.join(", ")})`;
                    sql.exec(statement, ...names.map((n) => value(row[n])));
                    added += sql.exec("SELECT changes() AS n").one().n;
                }
                result[table] = { added, skipped: rows.length - added };
            }
        });
    } catch (e) {
        return json(400, { error: "import_failed", message: String(e.message ?? e) });
    }
    return json(200, { tables: result });
}
