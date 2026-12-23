// Sends the data of a server from before launcher 0.9 (POST /admin/v1/import, src/http/import.js):
// shadNet's database and what backend.py kept in files. Rows already there are left alone.
//
//   node tools/import.mjs --url http://127.0.0.1:31313 --key-file <data>/operator-key.txt
//                         [--db shadnet.db] [--backend <folder>] [--dry-run] [--replace <table>]
//
// --url       the server the data goes to: one's own, or https://<worker host> on Cloudflare
// --key-file  the file selfhost/serve.mjs made at its first start. On Cloudflare set IMPORT_KEY in the
//             environment to the secret set with `wrangler secret put IMPORT_KEY` instead
// --db       shadNet's database (db/shadnet.db; a -wal file next to it is read too)
// --backend  the folder with backend-auth.json, backend-data.json and avatars/
// --dry-run  only counts what would be sent
// --replace  sends only this table, and its rows take the place of the ones with the same key
//
// Columns the new server does not have are left out. Play grants, game sessions, authorization
// codes and game statistics are not carried over.
// On Cloudflare remove the secret afterwards (`wrangler secret delete IMPORT_KEY`): the endpoint then no
// longer exists.

import { existsSync, readFileSync, readdirSync, statSync } from "node:fs";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";

const SHADNET_TABLES = [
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
];
const BATCH = 200;

function option(name) {
    const at = process.argv.indexOf(`--${name}`);
    return at < 0 ? null : (process.argv[at + 1] ?? "");
}

function scalar(v) {
    if (v instanceof Uint8Array) return { base64: Buffer.from(v).toString("base64") };
    if (typeof v !== "bigint") return v;
    return Number.isSafeInteger(Number(v)) ? Number(v) : { int: String(v) };
}

function shadnetTables(path) {
    const db = new DatabaseSync(path, { readOnly: true });
    const present = new Set(db.prepare("SELECT name FROM sqlite_master WHERE type='table'").all().map((t) => t.name));
    const tables = {};
    for (const name of SHADNET_TABLES) {
        if (!present.has(name)) continue;
        const select = db.prepare(`SELECT * FROM ${name}`);
        select.setReadBigInts(true);
        const rows = select.all();
        if (rows.length) tables[name] = rows.map((row) => Object.fromEntries(Object.entries(row).map(([k, v]) => [k, scalar(v)])));
    }
    db.close();
    return tables;
}

function backendTables(folder) {
    const read = (name) => (existsSync(join(folder, name)) ? JSON.parse(readFileSync(join(folder, name), "utf8")) : {});
    const auth = read("backend-auth.json");
    const data = read("backend-data.json");
    const tables = {
        backend_account: Object.entries(auth.accounts ?? {}).map(([lower, a]) => ({ online_id_lower: lower, online_id: a.onlineId, created_at: a.createdAt })),
        backend_player: Object.entries(data.players ?? {}).map(([id, p]) => ({ unique_net_id: id, object_id: p.objectId, data: JSON.stringify(p) })),
        backend_purchase: Object.entries(data.purchases ?? {}).flatMap(([objectId, products]) => products.map((productId) => ({ object_id: objectId, product_id: productId }))),
        backend_avatar: [],
    };
    const avatars = join(folder, "avatars");
    for (const file of existsSync(avatars) ? readdirSync(avatars) : []) {
        if (!file.endsWith(".png")) continue;
        const path = join(avatars, file);
        tables.backend_avatar.push({
            online_id_lower: file.slice(0, -4),
            data: { base64: readFileSync(path).toString("base64") },
            updated_at: Math.floor(statSync(path).mtimeMs / 1000),
        });
    }
    return Object.fromEntries(Object.entries(tables).filter(([, rows]) => rows.length));
}

async function send(url, key, name, rows, replace = false) {
    const response = await fetch(new URL("/admin/v1/import", url), {
        method: "POST",
        headers: { Authorization: `Bearer ${key}`, "Content-Type": "application/json" },
        body: JSON.stringify({ tables: { [name]: rows }, replace }),
    });
    const reply = await response.json().catch(() => ({}));
    if (response.status !== 200) throw new Error(`${name}: HTTP ${response.status} ${reply.message ?? reply.error ?? ""}`);
    return reply.tables[name];
}

// Old accounts whose number or name another account has on the new server, made before the data came.
function taken(rows, there) {
    const names = new Map(there.map(([id, name]) => [id, name.toLowerCase()]));
    const ids = new Map(there.map(([id, name]) => [name.toLowerCase(), id]));
    return rows.filter(({ user_id: id, username }) => (names.get(id) ?? username.toLowerCase()) !== username.toLowerCase() || (ids.get(username.toLowerCase()) ?? id) !== id);
}

const url = option("url");
const tables = { ...(option("db") ? shadnetTables(option("db")) : {}), ...(option("backend") ? backendTables(option("backend")) : {}) };
if (!Object.keys(tables).length) {
    console.error("Nothing to send: give --db and/or --backend.");
    process.exit(2);
}
if (process.argv.includes("--dry-run")) {
    for (const [name, rows] of Object.entries(tables)) console.log(`${name}: ${rows.length}`);
    process.exit(0);
}
const key = option("key-file") ? readFileSync(option("key-file"), "utf8").trim() : (process.env.IMPORT_KEY ?? "");
if (!url || key.length < 32) {
    console.error("Give --url, and --key-file or IMPORT_KEY in the environment (at least 32 characters).");
    process.exit(2);
}

// A purchase has no key of its own, so sending it twice would add it twice: it goes only with a
// player that this run added.
const purchases = tables.backend_purchase ?? [];
delete tables.backend_purchase;
const addedPlayers = new Set();
try {
    const known = await fetch(new URL("/admin/v1/import", url), { headers: { Authorization: `Bearer ${key}` } });
    if (known.status !== 200) throw new Error(`HTTP ${known.status}: is IMPORT_KEY the one set on the server?`);
    const { tables: columns, accounts = [] } = await known.json();
    for (const [name, rows] of Object.entries(tables)) {
        const keep = new Set(columns[name] ?? []);
        tables[name] = rows.map((row) => Object.fromEntries(Object.entries(row).filter(([k]) => keep.has(k))));
    }
    const replace = option("replace");
    if (replace !== null) {
        if (!tables[replace]) throw new Error(`--replace ${replace}: no such table in what was read`);
        const rows = tables[replace];
        for (let at = 0; at < rows.length; at += BATCH) await send(url, key, replace, rows.slice(at, at + BATCH), true);
        console.log(`${replace}: ${rows.length} written`);
        process.exit(0);
    }
    const strangers = taken(tables.account ?? [], accounts).map((a) => a.username);
    if (strangers.length) {
        throw new Error(
            `Nothing sent. Accounts made on the new server before now have the number or the name of ${strangers.length} old ones (${strangers.slice(0, 10).join(", ")}${strangers.length > 10 ? ", ..." : ""}), and would get what is theirs. Delete the new server's data, start it, and send again before anybody registers.`,
        );
    }
    for (const [name, rows] of Object.entries(tables)) {
        let added = 0;
        if (name === "backend_player") {
            for (const row of rows) {
                if ((await send(url, key, name, [row])).added) {
                    added++;
                    addedPlayers.add(row.object_id);
                }
            }
        } else {
            for (let at = 0; at < rows.length; at += BATCH) added += (await send(url, key, name, rows.slice(at, at + BATCH))).added;
        }
        console.log(`${name}: ${added} added, ${rows.length - added} already there`);
    }
    const fresh = purchases.filter((p) => addedPlayers.has(p.object_id));
    if (fresh.length) await send(url, key, "backend_purchase", fresh);
    if (purchases.length) console.log(`backend_purchase: ${fresh.length} added, ${purchases.length - fresh.length} of players already there`);
} catch (e) {
    console.error(String(e.message ?? e));
    process.exit(1);
}
