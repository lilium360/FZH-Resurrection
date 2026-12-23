// Copies the server's data into one file, while it runs:
//
//   node selfhost/backup.mjs <new file> [settings file]
//
// restore.mjs goes back to it.

import { existsSync } from "node:fs";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { DATA_FILE, loadSettings } from "./settings.mjs";

const [target, file] = process.argv.slice(2);
if (!target || existsSync(target)) {
    console.error(target ? `${target} is there already` : "node selfhost/backup.mjs <new file> [settings file]");
    process.exit(2);
}
const data = join(loadSettings(file).DATA_DIR, DATA_FILE);
if (!existsSync(data)) throw new Error(`${data}: nobody has played here yet`);
process.umask(0o077); // password hashes are in it
const db = new DatabaseSync(data);
db.exec("PRAGMA busy_timeout = 10000");
db.prepare("VACUUM INTO ?").run(resolve(target));
db.close();
console.log(`Copied to ${target}`);
