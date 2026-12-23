// Copies the server's data into one file, while it runs:
//
//   node selfhost/backup.mjs <new file> [settings file]
//
// To go back to it: stop the server, delete everything in <data>/objects/shadnet-Hub that starts with
// the long name, put the copy there under that name, start the server.

import { existsSync, readdirSync } from "node:fs";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { loadSettings } from "./settings.mjs";

const [target, file] = process.argv.slice(2);
if (!target || existsSync(target)) {
    console.error(target ? `${target} is there already` : "node selfhost/backup.mjs <new file> [settings file]");
    process.exit(2);
}
const folder = join(loadSettings(file).DATA_DIR, "objects", "shadnet-Hub");
const [data] = readdirSync(folder).filter((name) => /^[0-9a-f]{64}\.sqlite$/.test(name));
if (!data) throw new Error(`no data in ${folder}`);
const db = new DatabaseSync(join(folder, data));
db.exec("PRAGMA busy_timeout = 10000");
db.prepare("VACUUM INTO ?").run(resolve(target));
db.close();
console.log(`${data} copied to ${target}`);
