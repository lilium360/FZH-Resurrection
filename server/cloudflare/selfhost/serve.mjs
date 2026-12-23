// Runs the server on any machine, without Cloudflare: workerd, the program that Cloudflare runs
// Workers with, with the data on this machine's disk. One TCP port, no UDP.
//
//   npm ci --omit=dev
//   node selfhost/serve.mjs [settings file]
//
// It starts workerd again when it stops, and stops it on Ctrl+C or SIGTERM.

import { spawn } from "node:child_process";
import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { rootCertificates } from "node:tls";
import { build } from "esbuild";
import workerdModule from "workerd";
import { HERE, SERVER_SETTINGS, loadSettings, operatorKey } from "./settings.mjs";

const workerd = workerdModule.default ?? workerdModule; // the path of its program
const FIRST_PAUSE = 1000;
const LONGEST_PAUSE = 30_000;
const SETTLED = 60_000; // up for this long, the next stop is a new story

const say = (text) => console.log(`${new Date().toISOString()} ${text}`);
const quoted = (text) => JSON.stringify(text); // Cap'n Proto's strings escape as JSON's do

function configuration(settings, objects) {
    const date = /^compatibility_date = "([\d-]+)"/m.exec(readFileSync(join(HERE, "..", "wrangler.toml"), "utf8"))[1];
    const host = settings.ADDRESS.includes(":") ? `[${settings.ADDRESS}]` : settings.ADDRESS;
    const bindings = SERVER_SETTINGS.map((name) => `(name = ${quoted(name)}, fromEnvironment = ${quoted(name)})`);
    return `using Workerd = import "/workerd/workerd.capnp";

const config :Workerd.Config = (
  services = [
    (name = "server", worker = .server),
    (name = "objects", disk = (path = ${quoted(objects)}, writable = true)),
    # Where the server may ask: only the hosted relay (HOSTED_RELAY_URL), which may be on this network. The
    # certificates are Node's: a small Linux has none of its own.
    (name = "internet", network = (allow = ["public", "private"], tlsOptions = (trustedCertificates = [
${rootCertificates.map((certificate) => `      ${quoted(certificate)}`).join(",\n")}
    ]))),
  ],
  sockets = [(name = "players", address = ${quoted(`${host}:${settings.PORT}`)}, http = (), service = "server")],
);

const server :Workerd.Worker = (
  modules = [(name = "worker.js", esModule = embed "worker.js")],
  compatibilityDate = ${quoted(date)},
  bindings = [(name = "HUB", durableObjectNamespace = "Hub"), ${bindings.join(", ")}],
  # Never change uniqueKey: the data is found by it.
  durableObjectNamespaces = [(className = "Hub", uniqueKey = "shadnet-Hub", enableSql = true)],
  durableObjectStorage = (localDisk = "objects"),
);
`;
}

const settings = loadSettings(process.argv[2]);
const run = join(settings.DATA_DIR, "run");
const objects = join(settings.DATA_DIR, "objects");
// Nobody else on the machine reads it: it holds the accounts.
for (const folder of [settings.DATA_DIR, run, objects]) mkdirSync(folder, { recursive: true, mode: 0o700 });
const environment = { ...process.env, GAME_LOGIN: "grant", PRINT_REQUESTS: "no" };
for (const name of SERVER_SETTINGS) if (settings[name]) environment[name] = settings[name];
environment.IMPORT_KEY = operatorKey(settings);

await build({ entryPoints: [join(HERE, "worker.js")], outfile: join(run, "worker.js"), bundle: true, format: "esm", target: "es2024", conditions: ["workerd", "worker", "browser"], external: ["cloudflare:*"], logLevel: "error" });
const config = join(run, "config.capnp");
writeFileSync(config, configuration(settings, objects));

let child;
let stopping = false;
let pause = FIRST_PAUSE;
function start() {
    const since = Date.now();
    child = spawn(workerd, ["serve", config], { env: environment, stdio: ["ignore", "inherit", "inherit"] });
    say(`server started on port ${settings.PORT}, data in ${settings.DATA_DIR}`);
    child.on("exit", (code, signal) => {
        if (stopping) process.exit(0);
        if (Date.now() - since > SETTLED) pause = FIRST_PAUSE;
        say(`server stopped (${signal ?? code}), started again in ${pause / 1000} s`);
        setTimeout(start, pause);
        pause = Math.min(pause * 2, LONGEST_PAUSE);
    });
}
for (const signal of ["SIGINT", "SIGTERM"])
    process.on(signal, () => {
        stopping = true;
        say("stopping");
        if (child.exitCode !== null || child.signalCode !== null) process.exit(0);
        child.kill();
        setTimeout(() => child.kill("SIGKILL"), 5000); // it waits for the players still connected
    });
start();
