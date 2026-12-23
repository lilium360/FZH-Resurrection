// The server without Cloudflare, as a whole: `node --test selfhost/test/`.

import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, writeFileSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, before, test } from "node:test";
import { DatabaseSync } from "node:sqlite";
import { Command, ErrorType, HEADER_SIZE, PacketType } from "../../src/protocol.js";
import { HERE, loadSettings, parseSettings } from "../settings.mjs";

const folder = mkdtempSync(join(tmpdir(), "fzh-server-"));
let server;
let output = "";
let origin;

const freePort = () =>
    new Promise((resolve) => {
        const probe = createServer().listen(0, "127.0.0.1", () => {
            const { port } = probe.address();
            probe.close(() => resolve(port));
        });
    });

async function until(what, seconds = 30) {
    for (const end = Date.now() + seconds * 1000; Date.now() < end; await new Promise((r) => setTimeout(r, 100))) {
        const got = await what().catch(() => null);
        if (got) return got;
    }
    throw new Error(`not in ${seconds} s; the server said:\n${output}`);
}
const answers = () => until(async () => (await fetch(`${origin}/status`)).ok);
const programs = () => [...output.matchAll(/^\S+ server started/gm)].length;

const register = (onlineId, headers = {}) =>
    fetch(`${origin}/account/v1/register`, {
        method: "POST",
        headers: { "Content-Type": "application/json", ...headers },
        body: JSON.stringify({ onlineId, password: randomBytes(32).toString("base64url") }),
    });
const tool = (name, ...args) => spawnSync(process.execPath, ["--no-warnings", join(HERE, name), ...args], { encoding: "utf8" });
const operator = () => ({ Authorization: `Bearer ${readFileSync(join(folder, "data", "operator-key.txt"), "utf8").trim()}` });

before(async () => {
    const port = await freePort();
    origin = `http://127.0.0.1:${port}`;
    const file = join(folder, "server.env");
    writeFileSync(file, `# a comment\nADDRESS=127.0.0.1\nPORT=${port}\nDATA_DIR=${join(folder, "data")}\nREGISTER_COOLDOWN=0\nREGISTER_PER_DAY=2\nPROXY_HEADER=X-Real-Address\nTRUSTED_PROXIES=203.0.113.9\n`);
    server = spawn(process.execPath, [join(HERE, "serve.mjs"), file], { stdio: ["ignore", "pipe", "pipe"] });
    for (const stream of [server.stdout, server.stderr]) stream.on("data", (d) => (output += d));
    await answers();
});
after(() => {
    if (server.exitCode === null) {
        if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(server.pid), "/T", "/F"]);
        else server.kill("SIGKILL");
    }
});

const stopProgram = () => {
    const of = process.platform === "win32" ? ["powershell", ["-NoProfile", "-Command", `Get-CimInstance Win32_Process -Filter 'ParentProcessId=${server.pid}' | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }`]] : ["pkill", ["-KILL", "-P", String(server.pid)]];
    spawnSync(...of);
};

test("a player is who the connection comes from, whatever the headers say", async () => {
    assert.equal((await register("first")).status, 201);
    assert.equal((await register("second", { "CF-Connecting-IP": "198.51.100.7", "X-Real-Address": "198.51.100.8" })).status, 201);
    // Two a day for one address: neither header made it another one.
    assert.equal((await register("third", { "CF-Connecting-IP": "198.51.100.9" })).status, 429);
});

test("the operator's key opens what is the operator's, and nothing else does", async () => {
    assert.equal((await fetch(`${origin}/admin/v1/flags`)).status, 401);
    const set = await fetch(`${origin}/admin/v1/flags`, { method: "PUT", headers: { ...operator(), "Content-Type": "application/json" }, body: JSON.stringify({ doubleXp: true }) });
    assert.equal((await set.json()).doubleXp, true);
});

test("a player who leaves gets an answer, and the connection is over", async () => {
    for (const code of [undefined, 1000, 4001]) {
        const ws = new WebSocket(`${origin.replace("http", "ws")}/shadnet`);
        await new Promise((resolve, reject) => {
            ws.addEventListener("message", resolve, { once: true }); // the server speaks first
            ws.addEventListener("error", reject);
        });
        const over = new Promise((resolve) => ws.addEventListener("close", resolve));
        if (code) ws.close(code);
        else ws.close();
        const end = await Promise.race([over, new Promise((resolve) => setTimeout(resolve, 2000, "still open"))]);
        assert.notEqual(end, "still open", `closed with ${code}`);
        assert.equal(end.wasClean, true);
    }
});

test("a program that stops is started again, and nothing is lost", async () => {
    const before = programs();
    stopProgram();
    await until(async () => programs() > before);
    await answers();
    const flags = await (await fetch(`${origin}/admin/v1/flags`, { headers: operator() })).json();
    assert.equal(flags.doubleXp, true);
    assert.equal((await register("fourth")).status, 429, "the day's limit is still known");
});

test("a backup is made while the server runs, and holds the accounts", () => {
    const copy = join(folder, "copy.sqlite");
    const made = tool("backup.mjs", copy, join(folder, "server.env"));
    assert.equal(made.status, 0, made.stderr);
    const db = new DatabaseSync(copy, { readOnly: true });
    assert.equal(db.prepare("SELECT COUNT(*) AS n FROM account WHERE username IN ('first', 'second')").get().n, 2);
    assert.ok(db.prepare("SELECT 1 FROM rate_limit WHERE key = 'reg-day|127.0.0.1'").get(), "the players' address is known");
    db.close();
    assert.notEqual(tool("backup.mjs", copy, join(folder, "server.env")).status, 0, "a backup is never written over");
    assert.match(tool("restore.mjs", copy, join(folder, "server.env")).stderr, /running/);
});

test("going back to a backup keeps what was there", () => {
    const data = join(folder, "other");
    const objects = join(data, "objects", "shadnet-Hub");
    const env = join(folder, "other.env");
    writeFileSync(env, `ADDRESS=127.0.0.1\nPORT=1\nDATA_DIR=${data}\n`);
    assert.match(tool("restore.mjs", join(folder, "copy.sqlite"), env).stderr, /start the server once/);
    mkdirSync(objects, { recursive: true });
    const name = `${"ab".repeat(32)}.sqlite`;
    for (const file of [name, `${name}-wal`, "metadata.sqlite"]) writeFileSync(join(objects, file), `old ${file}`);
    const back = tool("restore.mjs", join(folder, "copy.sqlite"), env);
    assert.match(back.stdout, /^2 accounts brought back/, back.stderr);
    assert.deepEqual(readdirSync(objects).sort(), [name, "metadata.sqlite"]);
    assert.deepEqual(readFileSync(join(objects, name)), readFileSync(join(folder, "copy.sqlite")));
    const [aside] = readdirSync(data).filter((f) => f.startsWith("before-"));
    assert.equal(readFileSync(join(data, aside, `${name}-wal`), "utf8"), `old ${name}-wal`);
});

test("nobody makes an account past the limits", async () => {
    const ws = new WebSocket(`${origin.replace("http", "ws")}/shadnet`);
    ws.binaryType = "arraybuffer";
    const packet = () => new Promise((resolve) => ws.addEventListener("message", (m) => resolve(new Uint8Array(m.data)), { once: true }));
    await packet(); // the server speaks first
    const text = (field, value) => [(field << 3) | 2, value.length, ...Buffer.from(value)];
    const account = [...text(1, "stranger"), ...text(2, "password"), ...text(4, "a@b.example")];
    const request = Buffer.alloc(HEADER_SIZE + 4 + account.length);
    request.writeUInt8(PacketType.Request, 0);
    request.writeUInt16LE(Command.Create, 1);
    request.writeUInt32LE(request.length, 3);
    request.writeUInt32LE(account.length, HEADER_SIZE);
    request.set(account, HEADER_SIZE + 4);
    const answer = packet();
    ws.send(request);
    assert.equal((await answer)[HEADER_SIZE], ErrorType.Unauthorized);
    ws.close();
});

test("an old server's data is added once, and never given to another account", async () => {
    const old = join(folder, "shadnet.db");
    const db = new DatabaseSync(old);
    db.exec(`CREATE TABLE account(user_id INTEGER PRIMARY KEY, username TEXT, hash BLOB, salt BLOB, avatar_url TEXT, email TEXT, email_check TEXT, token TEXT, reset_token TEXT, admin BOOL, stat_agent BOOL, banned BOOL);
        CREATE TABLE friendship(user_id_1 INTEGER, user_id_2 INTEGER, status_user_1 INTEGER, status_user_2 INTEGER)`);
    const add = (id, name) => db.prepare("INSERT INTO account VALUES(?, ?, x'01', x'02', '', ?, ?, 'token', NULL, 0, 0, 0)").run(id, name, `${name}@users.invalid`, `${name}@users.invalid`);
    const send = () => tool("../tools/import.mjs", "--url", origin, "--key-file", join(folder, "data", "operator-key.txt"), "--db", old);
    const accounts = async () => (await (await fetch(`${origin}/admin/v1/import`, { headers: operator() })).json()).accounts;
    add(50, "Veteran");
    add(51, "Friend");
    db.exec("INSERT INTO friendship VALUES(50, 51, 1, 1)");
    for (const [id, name] of [[1, "SomebodyElse"], [52, "FIRST"]]) {
        add(id, name);
        const refused = send();
        assert.equal(refused.status, 1);
        assert.match(refused.stderr, new RegExp(`Nothing sent.*${name}`));
        assert.equal((await accounts()).length, 2);
        db.prepare("DELETE FROM account WHERE user_id = ?").run(id);
    }
    assert.match(send().stdout, /account: 2 added, 0 already there\s+friendship: 1 added/);
    assert.match(send().stdout, /account: 0 added, 2 already there\s+friendship: 0 added/);
    assert.deepEqual((await accounts()).filter(([id]) => id >= 50).sort(), [[50, "Veteran"], [51, "Friend"]]);
    db.close();
});

test("settings: a mistake in a name is told, not passed over", () => {
    assert.deepEqual(parseSettings("PORT = 5\r\n\r\n# x\r\nRESERVED_NAMES=a, b\r\n"), { PORT: "5", RESERVED_NAMES: "a, b" });
    assert.throws(() => parseSettings("PORT=1\nREGISTER_PER_DAYS=3"), /line 2: not a setting: REGISTER_PER_DAYS/);
    assert.throws(() => loadSettings(join(folder, "none.env")), /no such file/);
    assert.throws(() => loadSettings(undefined, { PORT: "0" }), /not a port/);
    assert.equal(loadSettings(join(folder, "server.env"), { PORT: "7" }).PORT, "7");
});

test("the address behind a proxy is the one the proxy names", { skip: !existsSync(join(HERE, "worker.js")) }, async () => {
    // worker.js imports cloudflare:workers, which only workerd has: its two functions are read alone.
    const source = readFileSync(join(HERE, "worker.js"), "utf8").replace(/^import .*$/m, "").replace(/^export \{ Hub \};$/m, "").replace(/export default \{[\s\S]*$/, "");
    const { addressOf, playersAddress } = await import(`data:text/javascript,${encodeURIComponent(source)}`);
    assert.equal(addressOf("203.0.113.5:4711"), "203.0.113.5");
    assert.equal(addressOf("[2001:db8::5]:4711"), "2001:db8::5");
    assert.equal(addressOf("[::ffff:203.0.113.5]:4711"), "203.0.113.5");
    const from = (clientIp, value) => ({ cf: { clientIp }, headers: new Headers(value ? { "X-Forwarded-For": value } : {}) });
    assert.equal(playersAddress(from("127.0.0.1:9", "10.0.0.1, 198.51.100.3"), {}), "127.0.0.1");
    assert.equal(playersAddress(from("127.0.0.1:9", "10.0.0.1, 198.51.100.3"), { PROXY_HEADER: "X-Forwarded-For" }), "198.51.100.3");
    assert.equal(playersAddress(from("127.0.0.1:9"), { PROXY_HEADER: "X-Forwarded-For" }), "127.0.0.1");
    assert.equal(playersAddress(from("192.0.2.1:9", "198.51.100.3"), { PROXY_HEADER: "X-Forwarded-For" }), "192.0.2.1");
    assert.equal(playersAddress(from("192.0.2.1:9", "198.51.100.3"), { PROXY_HEADER: "X-Forwarded-For", TRUSTED_PROXIES: "192.0.2.1" }), "198.51.100.3");
});

test("it stops when told to, with a player still there", { skip: process.platform === "win32" }, async () => {
    const ws = new WebSocket(`${origin.replace("http", "ws")}/shadnet`);
    await new Promise((resolve) => ws.addEventListener("message", resolve, { once: true }));
    server.kill("SIGTERM");
    await until(async () => server.exitCode !== null);
    assert.equal(server.exitCode, 0);
    await assert.rejects(fetch(`${origin}/status`));
});
