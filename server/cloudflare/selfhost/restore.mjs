// Goes back to a copy made by backup.mjs, with the server stopped:
//
//   node selfhost/restore.mjs <copy> [settings file]
//
// What was there is kept in <data>/before-<time>.

import { chmodSync, chownSync, copyFileSync, existsSync, mkdirSync, readdirSync, renameSync, statSync } from "node:fs";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { loadSettings } from "./settings.mjs";

function stop(why) {
    console.error(why);
    process.exit(2);
}

const [copy, file] = process.argv.slice(2);
if (!copy) stop("node selfhost/restore.mjs <copy> [settings file]");
if (!existsSync(copy)) stop(`${copy}: no such file`);
const settings = loadSettings(file);
const host = settings.ADDRESS === "*" ? "127.0.0.1" : settings.ADDRESS;
const runs = await fetch(`http://${host.includes(":") ? `[${host}]` : host}:${settings.PORT}/status`).then(() => true, () => false);
if (runs) stop("The server is running: stop it first.");

const db = new DatabaseSync(copy, { readOnly: true });
const { n } = db.prepare("SELECT COUNT(*) AS n FROM account").get();
db.close();

const folder = join(settings.DATA_DIR, "objects", "shadnet-Hub");
const files = existsSync(folder) ? readdirSync(folder) : [];
const data = files.find((name) => /^[0-9a-f]{64}\.sqlite$/.test(name));
if (!data) stop(`No data in ${folder}: start the server once, stop it, and try again.`);
const aside = join(settings.DATA_DIR, `before-${new Date().toISOString().replace(/\D/g, "").slice(0, 14)}`);
const { uid, gid } = statSync(folder); // root may run this for the server's own user
mkdirSync(aside, { mode: 0o700 });
for (const name of files) if (name.startsWith(data)) renameSync(join(folder, name), join(aside, name));
copyFileSync(copy, join(folder, data));
chmodSync(join(folder, data), 0o600);
if (process.platform !== "win32") for (const path of [aside, join(folder, data)]) chownSync(path, uid, gid);
console.log(`${n} accounts brought back; what was there is in ${aside}`);
