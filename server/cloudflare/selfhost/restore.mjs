// Goes back to a copy made by backup.mjs, with the server stopped:
//
//   node selfhost/restore.mjs <copy> [settings file]
//
// What was there is kept in <data>/before-<time>.

import { chmodSync, chownSync, copyFileSync, existsSync, mkdirSync, readdirSync, renameSync, statSync } from "node:fs";
import { basename, dirname, join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { DATA_FILE, loadSettings } from "./settings.mjs";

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

const data = join(settings.DATA_DIR, DATA_FILE);
const folder = dirname(data);
mkdirSync(folder, { recursive: true, mode: 0o700 });
const made = [folder, data];
const old = readdirSync(folder).filter((name) => name.startsWith(basename(data)));
if (old.length) {
    const aside = join(settings.DATA_DIR, `before-${new Date().toISOString().replace(/\D/g, "").slice(0, 14)}`);
    mkdirSync(aside, { mode: 0o700 });
    made.push(aside);
    for (const name of old) renameSync(join(folder, name), join(aside, name));
    console.log(`What was there is in ${aside}`);
}
copyFileSync(copy, data);
chmodSync(data, 0o600);
if (process.platform !== "win32") {
    const { uid, gid } = statSync(settings.DATA_DIR); // root may run this for the server's own user
    for (const path of made) chownSync(path, uid, gid);
}
console.log(`${n} accounts brought back`);
