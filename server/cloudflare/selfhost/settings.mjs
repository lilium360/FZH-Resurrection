// The settings of a server that runs on its own: selfhost/server.env (another file as argument),
// under the environment's. server.env.example explains them.

import { randomBytes } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

export const HERE = dirname(fileURLToPath(import.meta.url));

// Where the accounts and everything else are, under DATA_DIR. workerd makes the name from uniqueKey (serve.mjs)
// and the name of the one object (src/index.js): it is the same on every machine.
export const DATA_FILE = join("objects", "shadnet-Hub", "e514752c87c353dff422ed5a0ebf8172436fc68e1ae7884da683248a167275d7.sqlite");

// What the server itself reads (src/), as it is named there.
export const SERVER_SETTINGS = ["GAME_LOGIN", "SESSION_HOURS", "REGISTRATION", "REGISTER_PER_DAY", "REGISTER_COOLDOWN", "REGISTER_GLOBAL_PER_HOUR", "RESERVED_NAMES", "REQUEST_LOG_ENTRIES", "PRINT_REQUESTS", "HOSTED_RELAY_KEY", "HOSTED_RELAY_URL", "SHADER_LIST_KEY", "PROXY_HEADER", "TRUSTED_PROXIES", "IMPORT_KEY", "TEST_NOTIFY_DELAY_MS"];
const OWN = { DATA_DIR: "data", ADDRESS: "*", PORT: "31313" };

export function parseSettings(text) {
    const found = {};
    for (const [n, line] of text.split(/\r?\n/).entries()) {
        if (/^\s*(#|$)/.test(line)) continue;
        const m = /^\s*([A-Z_]+)\s*=\s*(.*?)\s*$/.exec(line);
        if (!m || !(SERVER_SETTINGS.includes(m[1]) || m[1] in OWN)) throw new Error(`line ${n + 1}: not a setting: ${line.trim().split("=")[0]}`);
        found[m[1]] = m[2];
    }
    return found;
}

export function loadSettings(file, environment = process.env) {
    const path = resolve(file ?? join(HERE, "server.env"));
    if (file && !existsSync(path)) throw new Error(`${path}: no such file`);
    const written = existsSync(path) ? parseSettings(readFileSync(path, "utf8")) : {};
    const settings = { ...OWN };
    for (const name of [...Object.keys(OWN), ...SERVER_SETTINGS]) {
        const value = environment[name] || written[name];
        if (value) settings[name] = value;
    }
    const port = Number(settings.PORT);
    if (!Number.isInteger(port) || port < 1 || port > 65535) throw new Error(`PORT=${settings.PORT}: not a port`);
    settings.DATA_DIR = resolve(HERE, settings.DATA_DIR);
    return settings;
}

// The key for what only the operator may do (/admin/v1/), made at the first start.
export function operatorKey(settings) {
    if (settings.IMPORT_KEY) return settings.IMPORT_KEY;
    const path = join(settings.DATA_DIR, "operator-key.txt");
    if (!existsSync(path)) {
        mkdirSync(settings.DATA_DIR, { recursive: true });
        writeFileSync(path, `${randomBytes(32).toString("hex")}\n`, { mode: 0o600 });
    }
    return readFileSync(path, "utf8").trim();
}
