// Invitation bench: a host and a guest, both the real game without a headset, against a local
// server, over a simulated internet link. The host invites, the guest accepts, the outcome is read
// from the guest's log, the guest is stopped; repeated N times. See docs/testing.md.
//
//   node tools/bench/bench.mjs [--cycles 10] [--delay 28] [--jitter 4] [--loss 0]
//                              [--notify-delay 150] [--watch 35] [--host 3] [--guest 4]
//                              [--scenario single|squad|match] [--gap 1] [--restart-host-every 0]
//                              [--stay] [--data <launcher data folder>] [--out <folder>] [--keep-server]
//
// --delay/--jitter/--loss  one way, per instance: 28 ms gives the 55 ms round trip of a real evening
// --notify-delay           ms before a server notification reaches the other players
// --watch                  seconds the guest is left in the lobby before its outcome is read
// --guest-loss             % of the guest's packets lost, instead of --loss
// --relay                  the two cannot reach each other directly, only through a relay that a
//                          third player (a fake one) serves
// --cut-host <s>           25 s after the invitation the host loses the server for s seconds
// --cut-guest <s>          the same for the guest
// --restart-server         25 s after the invitation the server is stopped and started again with the
//                          data it had, as when a new version of it is published
// --ghost                  15 s after the invitation a fake player whom nobody can reach enters the
//                          lobby and stays
// --mute-stun <s>          the server learns the host's address only s seconds after the invitation;
//                          with --restart-host-every 1, since a host knows it from then on
// --restart-host-every     cycles after which the host is started afresh, to tell what grows with
//                          the host's age from what grows with the run (0 = never)
// --stay                   the guest leaves with the lobby's EXIT and waits in its menu for the next
//                          invitation, instead of being stopped and started again
// --scenario squad         the guest first accepts an invitation to the host's squad (sent here in
//                          the host's name), then the one to the lobby (--gap seconds, plus about 4 for the host to send it); the
//                          outcome is that of the second join
// --scenario match         no invitation: the two meet in a public TRAINING match and what goes wrong
//                          (--cut-host, --cut-guest, --restart-server) does so --cut-at seconds after
//                          both reached the title (default 185: the match is on, and the game has not
//                          yet removed the two for standing still). Needs a --data folder
//                          whose mod pak starts a match with two players (docs/testing.md)
// --server <folder>        the server of another checkout than this one's server/cloudflare, to try an
//                          emulator with an older server
// --emulator               another shadps4.exe than emulator\build\win's
// --host/--guest           instance numbers (<data>\run<N>), set up once by tools\run.ps1
//
// The two instances' config.json, users.json and host_overrides.json are saved first and put back
// at the end: they point at the local server and at two accounts made for the run.

import { spawn, spawnSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import dgram from "node:dgram";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { shadnet } from "../../server/cloudflare/src/proto.js";
import { Command, HEADER_SIZE, PacketType } from "../../server/cloudflare/src/protocol.js";
import { startProxy, startRelay } from "./network.mjs";

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "..");
const SERVER_PORT = 8787;
const STUN_PORT = 3478;
const STUN_SECOND_PORT = 3479;
const PROXY_PORT = 8788; // the host's way to the server
const GUEST_PROXY_PORT = 8789;
const RELAY = { addr: "127.0.0.2", port: 31316 }; // not the players' own address, whose relay they skip
const TITLE_ID = "CUSA11182";
const SERVER = `127.0.0.1:${SERVER_PORT}`;
const INVITE_POSE = "padrot=24,-18,0";
const EXIT_POSE = "padrot=24,-20.5,0"; // the lobby's button below INVITE
const EXIT_CONFIRM_POSE = "padrot=1.5,-7,0"; // EXIT in the dialog that asks whether one is sure
const LOGIN_INPUTS = ["1 0.2 worn=1", "45 12 padrot=0,-11,0", "50 0.4 r2 padrot=0,-11,0"];
// The inputs' times are those of a game that signs in to its backend this many seconds after its
// start, on the way to the title screen. On a busy PC it takes longer, and everything shifts.
const USUAL_SIGN_IN = 20;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function options() {
    const o = { cycles: 10, delay: 28, jitter: 4, loss: 0, "notify-delay": 150, watch: 35, host: 3, guest: 4, gap: 1, scenario: "single", "keep-server": false, "restart-host-every": 0, "guest-loss": null, relay: false, "cut-host": 0, "cut-guest": 0, "restart-server": false, "cut-at": 185, ghost: false, "mute-stun": 0, stay: false };
    const args = process.argv.slice(2);
    for (let i = 0; i < args.length; i++) {
        const name = args[i].replace(/^--/, "");
        if (!(name in o) && !["data", "out", "emulator", "server"].includes(name)) throw new Error(`unknown option ${args[i]}`);
        o[name] = typeof o[name] === "boolean" ? true : args[++i];
    }
    for (const k of ["cycles", "delay", "jitter", "loss", "notify-delay", "watch", "host", "guest", "gap", "restart-host-every", "cut-host", "cut-guest", "cut-at", "mute-stun"]) o[k] = Number(o[k]);
    o["guest-loss"] = o["guest-loss"] === null ? o.loss : Number(o["guest-loss"]);
    if (o.stay && o.scenario === "squad") throw new Error("--stay goes with --scenario single");
    if (!["single", "squad", "match"].includes(o.scenario)) throw new Error("--scenario is single, squad or match");
    o.data ??= process.env.FZH_DATA_DIR ?? path.join(process.env.LOCALAPPDATA, "com.fzh-resurrection.launcher");
    o.out ??= path.join(repo, "test-runs", `bench-${new Date().toISOString().replace(/[:.]/g, "-").slice(0, 19)}`);
    o.out = path.resolve(o.out); // the emulator reads the host's script from its own folder
    o.data = path.resolve(o.data);
    return o;
}

// ---- local services --------------------------------------------------------------------------

// A STUN server for the emulators: answers a binding request with the address it came from, unless
// it came from one of the ports in `muted`.
function startStun(port, muted) {
    const socket = dgram.createSocket("udp4");
    socket.on("message", (msg, from) => {
        if (msg.length < 20 || msg.readUInt16BE(0) !== 0x0001 || muted.has(from.port)) return;
        const reply = Buffer.alloc(32);
        reply.writeUInt16BE(0x0101, 0);
        reply.writeUInt16BE(12, 2);
        msg.copy(reply, 4, 4, 20);
        reply.writeUInt16BE(0x0020, 20); // XOR-MAPPED-ADDRESS
        reply.writeUInt16BE(8, 22);
        reply.writeUInt16BE(0x0001, 24);
        reply.writeUInt16BE(from.port ^ 0x2112, 26);
        const ip = from.address.split(".").map(Number);
        const cookie = [0x21, 0x12, 0xa4, 0x42];
        for (let i = 0; i < 4; i++) reply[28 + i] = ip[i] ^ cookie[i];
        socket.send(reply, from.port, from.address);
    });
    return new Promise((resolve, reject) => {
        socket.once("error", reject);
        socket.bind(port, "127.0.0.1", () => resolve(socket));
    });
}

function killTree(pid) {
    if (pid) spawnSync("taskkill", ["/PID", String(pid), "/T", "/F"], { stdio: "ignore" });
}

async function startServer(o) {
    const vars = {
        GAME_LOGIN: "open",
        REGISTER_PER_DAY: 1000,
        REGISTER_COOLDOWN: 0,
        REGISTER_GLOBAL_PER_HOUR: 1000,
        REQUEST_LOG_ENTRIES: 0,
        TEST_NOTIFY_DELAY_MS: o["notify-delay"],
    };
    const args = ["wrangler", "dev", "--port", String(SERVER_PORT), "--ip", "127.0.0.1", "--persist-to", `"${path.join(o.out, "server-state")}"`];
    for (const [k, v] of Object.entries(vars)) args.push("--var", `${k}:${v}`);
    const log = fs.openSync(path.join(o.out, "server.log"), "a");
    const child = spawn("npx", args, { cwd: path.resolve(o.server ?? path.join(repo, "server", "cloudflare")), shell: true, stdio: ["ignore", log, log] });
    for (let i = 0; i < 120; i++) {
        await sleep(500);
        try {
            const r = await fetch(`http://${SERVER}/status/v1/none`, { signal: AbortSignal.timeout(2000) });
            if (r.status > 0) return child;
        } catch {
            // Not listening yet.
        }
    }
    killTree(child.pid);
    throw new Error(`the local server did not start; see ${path.join(o.out, "server.log")}`);
}

// ---- a minimal shadNet client, for the accounts ----------------------------------------------

function packet(command, id, type, message) {
    const body = type.encode(message).finish();
    const out = new Uint8Array(HEADER_SIZE + 4 + body.length);
    const view = new DataView(out.buffer);
    view.setUint8(0, PacketType.Request);
    view.setUint16(1, command, true);
    view.setUint32(3, out.length, true);
    view.setBigUint64(7, BigInt(id), true);
    view.setUint32(HEADER_SIZE, body.length, true);
    out.set(body, HEADER_SIZE + 4);
    return out;
}

class Bot {
    static async signIn(account, titleId = "") {
        const bot = new Bot();
        bot.ws = new WebSocket(`ws://${SERVER}/shadnet`);
        bot.ws.binaryType = "arraybuffer";
        bot.replies = new Map();
        bot.nextId = 1;
        bot.ws.addEventListener("message", (e) => {
            const bytes = new Uint8Array(e.data);
            const view = new DataView(bytes.buffer);
            if (view.getUint8(0) !== PacketType.Reply) return;
            bot.replies.get(view.getBigUint64(7, true))?.({ error: bytes[HEADER_SIZE], body: bytes.subarray(HEADER_SIZE + 5) });
        });
        await new Promise((resolve, reject) => {
            bot.ws.addEventListener("open", resolve);
            bot.ws.addEventListener("error", () => reject(new Error("no WebSocket to the local server")));
        });
        const { error } = await bot.request(Command.Login, shadnet.LoginRequest, { npid: account.npid, password: account.password, titleId });
        if (error !== 0) throw new Error(`sign-in of ${account.npid} failed with error ${error}`);
        return bot;
    }

    request(command, type, message) {
        const id = this.nextId++;
        const done = new Promise((resolve) => this.replies.set(BigInt(id), resolve));
        this.ws.send(packet(command, id, type, message));
        return done;
    }

    // The account's WebAPI token; it stays valid after this session ends.
    async token() {
        const { error, body } = await this.request(Command.GetToken, shadnet.FriendCommandRequest, {});
        if (error !== 0) throw new Error(`GetToken failed with error ${error}`);
        return shadnet.GetTokenReply.decode(body).token;
    }

    close() {
        this.ws.close();
    }
}

async function makeAccounts() {
    const tag = randomBytes(3).toString("hex");
    const accounts = [];
    for (const role of ["Host", "Guest", "Third"]) {
        const npid = `${role}_${tag}`; // an Online ID has at most 16 characters
        const password = randomBytes(32).toString("base64url");
        const r = await fetch(`http://${SERVER}/account/v1/register`, {
            method: "POST",
            headers: { "Content-Type": "application/json" },
            body: JSON.stringify({ onlineId: npid, password }),
        });
        if (r.status !== 201) throw new Error(`registering ${npid}: HTTP ${r.status} ${await r.text()}`);
        accounts.push({ npid, password, email: `${npid.toLowerCase()}@users.invalid` });
    }
    const [host, guest] = await Promise.all(accounts.slice(0, 2).map((a) => Bot.signIn(a)));
    await host.request(Command.AddFriend, shadnet.FriendCommandRequest, { npid: accounts[1].npid });
    await guest.request(Command.AddFriend, shadnet.FriendCommandRequest, { npid: accounts[0].npid });
    accounts[0].token = await host.token();
    host.close();
    guest.close();
    return accounts;
}

// A player that is only a signed-in account at `address`: it serves the relay, or enters a room.
async function fakePlayer(account, address, serving = false) {
    const bot = await Bot.signIn(account, TITLE_ID);
    await bot.request(Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, address);
    if (serving) await bot.request(Command.GetRelays, shadnet.GetRelaysRequest, { serving: true });
    return bot;
}

// An invitation to `sessionId` in the name of the account that owns `token`, as the emulator
// sends it for the game's invitation dialog.
async function invite(token, sessionId, toNpid) {
    const boundary = "fzhbench";
    const body = `--${boundary}\r\nContent-Type: application/json; charset=utf-8\r\nContent-Description: invitation-request\r\n\r\n${JSON.stringify({ to: [toNpid] })}\r\n--${boundary}--\r\n`;
    const r = await fetch(`http://${SERVER}/v1/sessions/${sessionId}/invitations`, {
        method: "POST",
        headers: { Authorization: `Bearer ${token}`, "Content-Type": `multipart/mixed; boundary=${boundary}` },
        body,
    });
    if (r.status !== 204 && r.status !== 200) throw new Error(`invitation to ${sessionId}: HTTP ${r.status} ${await r.text()}`);
}

// The sessions the game created, oldest first: its squad at the main menu, then its lobby.
const sessionsOf = (log) => [...log.matchAll(/\{"sessionId":"(001-[0-9a-f-]+)"\}/g)].map((m) => m[1]);

// ---- the instances ---------------------------------------------------------------------------

const INSTANCE_FILES = ["config.json", "users.json", "host_overrides.json"];
const userDir = (o, n) => path.join(o.data, n <= 1 ? "run" : `run${n}`, "user");

function prepareInstance(o, n, account, port) {
    const dir = userDir(o, n);
    for (const f of ["config.json", "users.json"]) {
        if (!fs.existsSync(path.join(dir, f))) throw new Error(`${path.join(dir, f)} is missing: set the instance up with tools\\run.ps1 -Instance ${n} first`);
    }
    for (const f of INSTANCE_FILES) {
        const file = path.join(dir, f);
        if (fs.existsSync(file) && !fs.existsSync(`${file}.before-bench`)) fs.copyFileSync(file, `${file}.before-bench`);
    }
    const config = JSON.parse(fs.readFileSync(path.join(dir, "config.json"), "utf8"));
    config.General ??= {};
    Object.assign(config.General, { shad_net_enabled: true, connected_to_network: true, shadnet_server: `ws://127.0.0.1:${port}`, shadnet_webapi_server: `http://${SERVER}` });
    fs.writeFileSync(path.join(dir, "config.json"), JSON.stringify(config, null, 4));
    const users = JSON.parse(fs.readFileSync(path.join(dir, "users.json"), "utf8"));
    Object.assign(users.Users.user[0], {
        shadnet_enabled: true,
        shadnet_npid: account.npid,
        shadnet_password: account.password,
        shadnet_email: account.email,
        shadnet_token: "",
    });
    fs.writeFileSync(path.join(dir, "users.json"), JSON.stringify(users, null, 4));
    fs.writeFileSync(path.join(dir, "host_overrides.json"), JSON.stringify({ "*": `http://${SERVER}` }, null, 2));
}

function restoreInstance(o, n) {
    for (const f of INSTANCE_FILES) {
        const file = path.join(userDir(o, n), f);
        if (fs.existsSync(`${file}.before-bench`)) fs.renameSync(`${file}.before-bench`, file);
    }
}

// Starts tools\run.ps1 and resolves with the emulator's process id.
function startInstance(o, n, { script, live = "", invite = {} }) {
    const log = path.join(userDir(o, n), "log", "shad_log.txt");
    fs.rmSync(log, { force: true });
    const env = {
        ...process.env,
        SHADPS4_STUN_SERVER: `127.0.0.1:${STUN_PORT}`,
        SHADPS4_STUN_SECOND_PORT: String(STUN_SECOND_PORT),
        SHADPS4_P2P_TEST_DELAY_MS: String(o.delay),
        SHADPS4_P2P_TEST_JITTER_MS: String(o.jitter),
        SHADPS4_P2P_TEST_LOSS: String(n === o.guest ? o["guest-loss"] : o.loss),
        SHADPS4_P2P_BLOCK_DIRECT: o.relay ? "1" : "0",
        SHADPS4_DBG_INVITE_AUTO: "2",
        FZH_LIVE_INPUT: live,
        ...invite,
    };
    const args = ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", path.join(repo, "tools", "run.ps1"), "-Instance", String(n), "-DataDir", o.data];
    if (script) args.push("-InputScript", script);
    if (o.emulator) args.push("-Emulator", path.resolve(o.emulator));
    const child = spawn("powershell", args, { env, stdio: ["ignore", "pipe", "inherit"] });
    return new Promise((resolve, reject) => {
        let out = "";
        child.stdout.on("data", (d) => {
            out += d;
            const m = /Started \(PID (\d+)\)/.exec(out);
            if (m) resolve({ pid: Number(m[1]), started: Date.now(), log });
        });
        child.on("exit", () => reject(new Error(`instance ${n} did not start: ${out.trim()}`)));
    });
}

// Starts an instance that plays `inputs`, moved to when its title screen is really there. Resolves
// with the instance, `played` being the inputs as moved.
async function startPlayer(o, n, live, inputs, invite) {
    fs.writeFileSync(live, inputs[0] + "\n");
    // The emulator only follows a live script when it was also given as the input script.
    const instance = await startInstance(o, n, { script: live, live, invite });
    await waitFor(instance.log, /sceHttpCreateRequestWithURL: called.*functions\/login/g, 1, 120);
    const late = Math.max(0, (Date.now() - instance.started) / 1000 - USUAL_SIGN_IN);
    instance.played = inputs.map((line) => line.replace(/^\S+/, (t) => (Number(t) < 10 ? t : (Number(t) + late).toFixed(1))));
    fs.writeFileSync(live, instance.played.join("\n") + "\n");
    return instance;
}

const inputScript = (name) =>
    fs.readFileSync(path.join(repo, "tools", "input", name), "utf8").split(/\r?\n/).filter((l) => l && !l.startsWith("#"));

const readLog = (file) => {
    try {
        return fs.readFileSync(file, "latin1");
    } catch {
        return "";
    }
};

async function waitFor(file, pattern, count, seconds) {
    const until = Date.now() + seconds * 1000;
    while (Date.now() < until) {
        if ((readLog(file).match(pattern) ?? []).length >= count) return true;
        await sleep(1000);
    }
    return false;
}

// ---- outcome ---------------------------------------------------------------------------------

const stamp = (line) => {
    const m = /^(\d\d):(\d\d):(\d\d)\.(\d\d\d) /.exec(line);
    return m ? ((+m[1] * 60 + +m[2]) * 60 + +m[3]) * 1000 + +m[4] : null;
};

// The join that followed the last invitation accepted; `accepts` is how many were expected.
export function outcome(log, accepts = 1) {
    const lines = log.split(/\r?\n/);
    const find = (re, from = 0) => lines.findIndex((l, i) => i >= from && re.test(l));
    const all = lines.flatMap((l, i) => (/AcceptSessionInvitation: accepted/.test(l) ? [i] : []));
    if (all.length < accepts) return { result: all.length === 0 ? "no invitation accepted" : `only ${all.length} of ${accepts} invitations accepted` };
    const accepted = all.at(-1);
    const joined = find(/sceNpMatching2JoinRoomA: called/, accepted);
    const sockets = lines.flatMap((l, i) => (i > accepted && /sceNetSocket: 'UDPP2P'/.test(l) ? [i] : []));
    const dialog = lines.slice(accepted).map((l) => /sceMsgDialogOpen: user message[^']*'(.*)'/.exec(l)?.[1]).find(Boolean);
    const lastSocket = sockets.at(-1) ?? -1;
    const firstData = lastSocket < 0 ? -1 : find(/datagram 1 of the first/, lastSocket);
    const closed = lastSocket < 0 ? -1 : find(/P2P socket \d+ closed/, lastSocket);
    const ms = (i) => (i >= 0 ? stamp(lines[i]) : null);
    const between = (a, b) => (ms(a) !== null && ms(b) !== null ? ms(b) - ms(a) : null);
    const report = lines.slice(accepted).map((l) => /Join report: (\w+), closed by (\w+), cause '(\w*)'/.exec(l)).filter(Boolean).at(-1);
    const exchanged = closed >= 0 ? /closed: (sent .*?calls).*?(received .*?calls)/.exec(lines[closed])?.slice(1).join(", ") : undefined;
    let result = "ok";
    if (dialog) result = `failed: ${dialog}`;
    else if (joined < 0) result = "accepted, room not joined";
    else if (lastSocket < 0) result = "room joined, no game connection";
    else if (closed >= 0) result = "game connection closed";
    return {
        result,
        gameSockets: sockets.length,
        acceptToRoomMs: between(accepted, joined),
        acceptToConnectionMs: between(accepted, firstData),
        connectionLastedMs: between(firstData, closed),
        report: report && [report[1], report[1] === "ok" ? "" : report[2], report[3]].filter(Boolean).join("/"),
        exchanged,
    };
}

// A match between the two: whether both games still play together at the end. `since` is when things
// went wrong, as the logs' time of day.
export function matchOutcome(logs, since) {
    // The game's port is 7777 for the host and one from 32768 on for who joined it.
    if (!logs.every((l) => /P2P port (7777|327\d\d): receive queue held/.test(l))) return { result: "no match" };
    const after = (log, re) => log.split(/\r?\n/).filter((l) => l.slice(0, 12) >= since).flatMap((l) => re.exec(l)?.[1] ?? []);
    const [guest, host] = logs;
    const dialogs = [...after(guest, /sceMsgDialogOpen: user message[^']*'(.*)'/), ...after(host, /sceMsgDialogOpen: user message[^']*'(.*)'/)];
    const ended = logs.flatMap((l) => after(l, /P2P game connection with .* ended, (.*?);/));
    // Without a single report after the trouble they had parted before it: the game removes idle players.
    const talking = logs.every((l) => {
        const received = after(l, /P2P peer .*: sent \d+ packets \/ \d+ bytes, received (\d+)/).slice(-2).map(Number);
        return received.length > 0 && received.every((n) => n > 50);
    });
    const result = dialogs.length ? `failed: ${dialogs[0]}` : ended.length ? `game connection ended: ${ended[0]}` : talking ? "ok" : "the two no longer talk";
    return { result };
}

// What one side's log says of the game's P2P port during the cycle: datagrams dropped, the fullest
// its receive queue got, the longest a datagram waited to be read, packets sent in the busiest
// 10 seconds (the game sends in step with its frames), frames per second at the end.
export function link(log) {
    const out = { dropped: 0, queuePeak: 0, longestWaitMs: 0, busiestSent: 0, receivedKB: 0 };
    for (const line of log.split(/\r?\n/)) {
        const q = /P2P port (\d+): receive queue held up to (\d+) of \d+ bytes, (\d+) datagrams \/ \d+ bytes dropped, longest wait to be read (\d+) ms/.exec(line);
        if (q && q[1] !== "13000" && q[1] !== "12321") {
            out.dropped += Number(q[3]);
            out.queuePeak = Math.max(out.queuePeak, Number(q[2]));
            out.longestWaitMs = Math.max(out.longestWaitMs, Number(q[4]));
        }
        const p = /P2P peer .*: sent (\d+) packets \/ \d+ bytes, received \d+ \/ (\d+)/.exec(line);
        if (p) {
            out.busiestSent = Math.max(out.busiestSent, Number(p[1]));
            out.receivedKB += Number(p[2]) / 1000;
        }
    }
    out.receivedKB = Math.round(out.receivedKB);
    // How long the connection to the server was away, each time it was resumed.
    out.resumed = [...log.matchAll(/Session resumed at \S+ (\d+) ms after the drop/g)].map((m) => m[1]).join(",");
    const frames = [...log.matchAll(/^(\d\d:\d\d:\d\d\.\d\d\d) .*HMD frame (\d+) eye 0/gm)].map((m) => [stamp(m[1] + " "), Number(m[2])]);
    const [from, to] = [frames.at(-2), frames.at(-1)];
    if (from && to[0] > from[0]) out.fps = Math.round(((to[1] - from[1]) * 1000) / (to[0] - from[0]));
    return out;
}

// Megabytes and handles of a process, from outside.
function processSize(pid) {
    const r = spawnSync("powershell", ["-NoProfile", "-Command", `$p = Get-Process -Id ${pid}; "$([int]($p.PrivateMemorySize64 / 1MB)) $($p.HandleCount)"`], { encoding: "utf8" });
    const [mb, handles] = (r.stdout ?? "").trim().split(" ").map(Number);
    return { mb, handles };
}

function table(rows) {
    const columns = {
        result: (r) => r.result,
        "game sockets": (r) => r.gameSockets,
        "accept>room ms": (r) => r.acceptToRoomMs,
        "accept>connection ms": (r) => r.acceptToConnectionMs,
        "lasted ms": (r) => r.connectionLastedMs,
        "report": (r) => r.report,
        "resumed ms": (r) => [r.guest?.resumed, r.host?.resumed].filter(Boolean).join(" / "),
        "guest dropped": (r) => r.guest?.dropped,
        "guest queue": (r) => r.guest?.queuePeak,
        "guest wait ms": (r) => r.guest?.longestWaitMs,
        "guest sent/10s": (r) => r.guest?.busiestSent,
        "guest got KB": (r) => r.guest?.receivedKB,
        "guest fps": (r) => r.guest?.fps,
        "host fps": (r) => r.host?.fps,
        "host dropped": (r) => r.host?.dropped,
        "host wait ms": (r) => r.host?.longestWaitMs,
        "host MB": (r) => r.hostProcess?.mb,
        "host handles": (r) => r.hostProcess?.handles,
        "host age": (r) => r.hostAge,
        left: (r) => r.left,
    };
    const cells = rows.map((r, i) => [i + 1, ...Object.values(columns).map((f) => f(r) ?? "")]);
    const head = ["cycle", ...Object.keys(columns)];
    const width = head.map((h, c) => Math.max(h.length, ...cells.map((r) => String(r[c]).length)));
    const line = (r) => r.map((v, c) => String(v).padEnd(width[c])).join("  ");
    return [line(head), ...cells.map(line)].join("\n");
}

// Presses the lobby's EXIT, confirms, and waits for the game to close its connection to the host and
// for its main menu.
async function leaveLobby(guest, live, inputs) {
    const ended = /P2P game connection with .* ended/g;
    const before = (readLog(guest.log).match(ended) ?? []).length;
    const at = (Date.now() - guest.started) / 1000 + 2;
    for (const [after, pose] of [[0, EXIT_POSE], [3, EXIT_CONFIRM_POSE]]) {
        inputs.push(`${(at + after).toFixed(1)} 2 ${pose}`, `${(at + after + 1).toFixed(1)} 0.4 r2 ${pose}`);
    }
    fs.writeFileSync(live, inputs.join("\n") + "\n");
    if (!(await waitFor(guest.log, ended, before + 1, 30))) return false;
    await sleep(8000);
    return true;
}

// ---- the run ---------------------------------------------------------------------------------

async function main() {
    const o = options();
    fs.mkdirSync(o.out, { recursive: true });
    const started = [];
    let server;
    const stun = [];
    const mutedPorts = new Set();
    const services = [];
    const rows = [];
    try {
        stun.push(await startStun(STUN_PORT, mutedPorts), await startStun(STUN_SECOND_PORT, mutedPorts));
        server = await startServer(o);
        const [hostAccount, guestAccount, thirdAccount] = await makeAccounts();
        const proxy = await startProxy(PROXY_PORT, SERVER_PORT);
        const guestProxy = await startProxy(GUEST_PROXY_PORT, SERVER_PORT);
        services.push(proxy, guestProxy);
        if (o.relay) {
            services.push(await startRelay(RELAY.addr, RELAY.port));
            services.push(await fakePlayer(thirdAccount, RELAY, true));
        }
        prepareInstance(o, o.host, hostAccount, PROXY_PORT);
        prepareInstance(o, o.guest, guestAccount, GUEST_PROXY_PORT);
        console.log(`local server ${SERVER}, accounts ${hostAccount.npid} and ${guestAccount.npid}, scenario ${o.scenario}, link ${o.delay}+${o.jitter} ms ${o.loss}% loss, notifications ${o["notify-delay"]} ms late`);

        // The host's whole input is the live script: LOGIN, TRAINING > PRIVATE, then one INVITE
        // press per cycle, appended when the guest is in its menu.
        const live = path.join(o.out, "host-input.txt");
        const lobbyInputs = [...LOGIN_INPUTS, "80 50 padrot=-13,9,0", "88 0.4 r2 padrot=-13,9,0", `130 100000 ${INVITE_POSE}`];
        let base;
        let host;
        let hostSince;
        const startHost = async (cycle) => {
            if (host) {
                killTree(host.pid);
                await sleep(5000);
                fs.copyFileSync(host.log, path.join(o.out, `host-before-cycle-${cycle}.txt`));
            }
            if (o["mute-stun"] > 0) mutedPorts.add(3657 + o.host);
            // The first start of a new build can be too slow for the timed clicks (shaders made again,
            // an antivirus looking at it): another start is not.
            for (let attempt = 1; ; attempt++) {
                console.log("host starting; waiting for its lobby...");
                host = await startPlayer(o, o.host, live, lobbyInputs, { SHADPS4_DBG_INVITE_TO: guestAccount.npid });
                started.push(host.pid);
                base = [...host.played];
                if (await waitFor(host.log, /MmCreateJoinRoomA: ctx=/g, 2, 150)) break;
                killTree(host.pid);
                if (attempt === 3) throw new Error("the host did not reach its lobby (two rooms created) in 150 s, three times");
                await sleep(5000);
            }
            hostSince = cycle;
            await sleep(15000);
        };
        // What goes wrong with the server during a join or a match.
        const serverTrouble = async () => {
            if (o["cut-host"] > 0) proxy.cut(o["cut-host"] * 1000);
            if (o["cut-guest"] > 0) guestProxy.cut(o["cut-guest"] * 1000);
            if (o["restart-server"]) {
                const down = Date.now();
                killTree(server.pid);
                server = await startServer(o);
                console.log(`server restarted, away for ${Date.now() - down} ms`);
            }
        };
        if (o.scenario === "match") {
            for (let cycle = 1; cycle <= o.cycles; cycle++) {
                const pair = await Promise.all([
                    startPlayer(o, o.guest, path.join(o.out, "guest-input.txt"), inputScript("public-match-second.txt")),
                    startPlayer(o, o.host, path.join(o.out, "host-input.txt"), inputScript("public-match-first.txt")),
                ]);
                started.push(...pair.map((p) => p.pid));
                await sleep(o["cut-at"] * 1000);
                const since = new Date().toTimeString().slice(0, 8) + ".000";
                await serverTrouble();
                await sleep(o.watch * 1000);
                for (const p of pair) killTree(p.pid);
                await sleep(3000);
                const dir = path.join(o.out, `cycle-${String(cycle).padStart(2, "0")}`);
                fs.mkdirSync(dir, { recursive: true });
                const logs = pair.map((p) => readLog(p.log));
                ["guest.txt", "host.txt"].forEach((name, i) => fs.writeFileSync(path.join(dir, name), logs[i], "latin1"));
                rows.push({ ...matchOutcome(logs, since), guest: link(logs[0]), host: link(logs[1]) });
                console.log(`cycle ${cycle}: ${rows.at(-1).result}, trouble at ${since}`);
            }
            return;
        }
        await startHost(1);

        const guestLive = path.join(o.out, "guest-input.txt");
        let guestInputs;
        let guest;
        for (let cycle = 1; cycle <= o.cycles; cycle++) {
            if (o["restart-host-every"] > 0 && cycle > 1 && (cycle - 1) % o["restart-host-every"] === 0) await startHost(cycle);
            const guestBefore = guest ? readLog(guest.log).length : 0;
            if (!guest) {
                guest = await startPlayer(o, o.guest, guestLive, [...LOGIN_INPUTS, "60 2 padrot=0,0,0"]);
                started.push(guest.pid);
                guestInputs = [...guest.played];
            }
            const inMenu = guestBefore > 0 || (await waitFor(guest.log, /MmCreateJoinRoomA: ctx=/g, 1, 180));
            const hostBefore = readLog(host.log).length;
            let squadJoined = true;
            if (inMenu && o.scenario === "squad") {
                await sleep(8000);
                await invite(hostAccount.token, sessionsOf(readLog(host.log))[0], guestAccount.npid);
                squadJoined = await waitFor(guest.log, /sceNpMatching2JoinRoomA: called/g, 1, 40);
                await sleep(o.gap * 1000);
            }
            if (inMenu) {
                if (o.scenario !== "squad") await sleep(8000);
                const press = (Date.now() - host.started) / 1000 + 2;
                base.push(`${press.toFixed(1)} 0.4 r2 ${INVITE_POSE}`);
                fs.writeFileSync(live, base.join("\n") + "\n");
                let ghost;
                const later = [];
                if (o["mute-stun"] > 0) later.push([o["mute-stun"], () => mutedPorts.clear()]);
                later.push([25, serverTrouble]);
                if (o.ghost) {
                    later.push([15, async () => {
                        const roomId = /signaling established: ctx=\d+ room=(\d+)/.exec(readLog(guest.log))?.[1];
                        if (!roomId) return;
                        ghost = await fakePlayer(thirdAccount, { addr: "127.0.0.9", port: 9 });
                        await ghost.request(Command.ContextStart, shadnet.ContextStartRequest, { ctxId: 1 });
                        const { error } = await ghost.request(Command.JoinRoom, shadnet.JoinRoomRequest, { roomId: Number(roomId) });
                        console.log(`fake player entered room ${roomId}: error ${error}`);
                    }]);
                }
                const start = Date.now();
                for (const [at, act] of later.sort((a, b) => a[0] - b[0])) {
                    await sleep(Math.max(0, start + at * 1000 - Date.now()));
                    await act();
                }
                await sleep(Math.max(0, start + (o.watch + 6) * 1000 - Date.now()));
                ghost?.close();
            }

            const guestLog = readLog(guest.log).slice(guestBefore);
            const hostProcess = processSize(host.pid);
            const left = o.stay && inMenu && (await leaveLobby(guest, guestLive, guestInputs));
            if (!left) {
                killTree(guest.pid);
                guest = undefined;
            }
            // The host hears that the guest is gone and writes how the connection ended.
            await sleep(3000);
            const hostLog = readLog(host.log).slice(hostBefore);
            const dir = path.join(o.out, `cycle-${String(cycle).padStart(2, "0")}`);
            fs.mkdirSync(dir, { recursive: true });
            fs.writeFileSync(path.join(dir, "guest.txt"), guestLog, "latin1");
            fs.writeFileSync(path.join(dir, "host.txt"), hostLog, "latin1");
            const row = !inMenu
                ? { result: "guest did not reach its menu" }
                : !squadJoined
                  ? { result: "squad room not joined" }
                  : outcome(guestLog, o.scenario === "squad" ? 2 : 1);
            // A guest to whom the lobby gives no character has a connection, but neither a panel, nor
            // hands, nor a voice: the host receives nothing on the voice port.
            if (row.result === "ok" && !/P2P port 12321: receive queue held/.test(hostLog)) row.result = "joined, no character";
            if (o.stay) row.left = left;
            Object.assign(row, { guest: link(guestLog), host: link(hostLog), hostProcess, hostAge: cycle - hostSince + 1 });
            rows.push(row);
            console.log(`cycle ${cycle}: ${row.result}, guest dropped ${row.guest.dropped}, queue ${row.guest.queuePeak}, wait ${row.guest.longestWaitMs} ms`);
            fs.writeFileSync(path.join(o.out, "results.json"), JSON.stringify({ options: o, rows }, null, 2));
            await sleep(2000);
        }
    } finally {
        for (const pid of started) killTree(pid);
        if (!o["keep-server"]) killTree(server?.pid);
        for (const service of [...stun, ...services]) service.close();
        restoreInstance(o, o.host);
        restoreInstance(o, o.guest);
        if (rows.length > 0) writeSummary(o, rows);
    }
}

function writeSummary(o, rows) {
    const ok = rows.filter((r) => r.result === "ok").length;
    const summary = `${table(rows)}\n\n${ok} of ${rows.length} joins held\n`;
    fs.writeFileSync(path.join(o.out, "results.txt"), summary);
    console.log(`\n${summary}\nKept in ${o.out}`);
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    main().catch((e) => {
        console.error(e.message);
        process.exitCode = 1;
    });
}
