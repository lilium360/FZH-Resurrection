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
// --server-delay           ms each way between a game and the server (0)
// --watch                  seconds the guest is left in the lobby before its outcome is read
// --guest-loss             % of what leaves the guest's home lost, on top of --loss
// --host-router/--guest-router  open, full-cone, restricted, port-restricted (both, unless said
//                          otherwise) or symmetric: who their routers let in
// --relays <n>             so many other players online, who serve a relay
// --relay                  the two cannot reach each other directly, only through a relay: one, and
//                          both routers symmetric
// --players <n>            so many players without a game enter the lobby 12 s after the invitation,
//                          behind routers of every kind, and stay
// --v6                     both homes have IPv6 too
// --hosted <folder>        the hosted relay is there: PurrRelay, built there by purrlay/build.mjs. Two
//                          players behind symmetric routers without --relays have no other way. "purrnet"
//                          is the real service: it goes with --real-net, needs the project's public key in
//                          server/cloudflare/.dev.vars (HOSTED_RELAY_KEY) and leaves no other way open
// --real-net               no simulated internet: the two games use this PC's addresses, its router and
//                          a public STUN server, as a player's does. Nothing can be broken then
// --break <what>           25 s after the invitation: way (nothing passes between the two homes any
//                          more), router (the guest's starts again and changes ports), relay (the one
//                          in use goes off the net), hosted (the hosted one starts again) or line (the guest's is dead for --break-for
//                          seconds, 5 unless said otherwise)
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
//                          invitation, instead of being stopped and started again. In CONTRACTS only a guest
//                          who was put out waits there
// --scenario squad         the guest first accepts an invitation to the host's squad (sent here in
//                          the host's name), then the one to the lobby (--gap seconds, plus about 4 for the host to send it); the
//                          outcome is that of the second join
// --scenario match         no invitation: the two meet in a public TRAINING match and what goes wrong
//                          (--cut-host, --cut-guest, --restart-server, --break) does so --cut-at seconds after
//                          both reached the title (default 185: the match is on, and the game has not
//                          yet removed the two for standing still). Needs a --data folder
//                          whose mod pak starts a match with two players (docs/testing.md)
// --mode contracts         the lobby, by invitation or public, is one of CONTRACTS, players against
//                          players, instead of TRAINING, all against the bots
// --second <n>             another guest with the real game, instance n, is invited --second-after seconds
//                          (20) after the first: the host counts who has a place as well as who is there.
//                          With --second-again it leaves 26 s later, unless it was put out, and is invited
//                          once more
// --versus                 once the guest is in the lobby it goes to the other side, and the host presses
//                          START: one against one, with --mode contracts and a --data folder whose mod pak
//                          starts a match with two players
// --friends                the two of a match do not meet by chance: the guest accepts an invitation to the
//                          host's squad in the menu, and only the host picks the public match
// --moving                 the two of a match take a few steps to and fro and shoot, which brings the
//                          enemies on. The game can still remove them when a mission lasts too long
// --rejoins <n>            before the match the guest enters the lobby n times and is stopped there
// --talking                the two of a match speak (noise in place of what the microphone hears)
// --record                 every P2P datagram of both games goes to <out>/<host|guest>-<start>.p2p, for
//                          tools/bench/traffic.mjs
// --server <folder>        the server of another checkout than this one's server/cloudflare, to try an
//                          emulator with an older server
// --emulator               another shadps4.exe than emulator\build\win's
// --host/--guest           instance numbers (<data>\run<N>), set up once by tools\run.ps1
//
// The two instances' config.json, users.json and host_overrides.json are saved first and put back
// at the end: they point at the local server and at two accounts made for the run.

import { spawn, spawnSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { shadnet } from "../../server/cloudflare/src/proto.js";
import { Command, HEADER_SIZE, PacketType } from "../../server/cloudflare/src/protocol.js";
import { Lab, LabPlayer, ROUTERS, home } from "./lab.mjs";
import { startProxy } from "./network.mjs";
import { HOSTED_ADDRESS, PurrLay, UDP_PORT } from "./purrlay/run.mjs";

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "..");
const SERVER_PORT = 8787;
const PROXY_PORT = 8788; // the host's way to the server
const GUEST_PROXY_PORT = 8789;
const TITLE_ID = "CUSA11182";
const SERVER = `127.0.0.1:${SERVER_PORT}`;
// PRIVATE of a mode in the menu, and INVITE in the lobby that opens.
const OPEN_POSES = { training: "padrot=-13,9,0", contracts: "padrot=-39.5,10.3,0" };
const INVITE_POSE = "padrot=24,-18,0";
const EXIT_POSE = "padrot=24,-20.5,0"; // the lobby's button below INVITE
const START_POSE = "padrot=24,-15.5,0"; // and the one above it
const TEAM_POSE = "padrot=32.5,-19.1,0"; // the arrow that takes one to the other side
const EXIT_CONFIRM_POSE = "padrot=1.5,-7,0"; // EXIT in the dialog that asks whether one is sure
const LOGIN_INPUTS = ["1 0.2 worn=1", "45 12 padrot=0,-11,0", "50 0.4 r2 padrot=0,-11,0"];
// The inputs' times are those of a game that signs in to its backend this many seconds after its
// start, on the way to the title screen. On a busy PC it takes longer, and everything shifts.
const USUAL_SIGN_IN = 20;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function options() {
    const o = { cycles: 10, delay: 28, jitter: 4, loss: 0, "notify-delay": 150, "server-delay": 0, watch: 35, host: 3, guest: 4, gap: 1, scenario: "single", mode: "training", versus: false, second: 0, "second-after": 20, "second-again": false, friends: false, "keep-server": false, "restart-host-every": 0, "guest-loss": null, relay: false, "cut-host": 0, "cut-guest": 0, "restart-server": false, "cut-at": 185, ghost: false, "mute-stun": 0, stay: false, "host-router": "port-restricted", "guest-router": "port-restricted", relays: 0, players: 0, v6: false, moving: false, talking: false, rejoins: 0, record: false, hosted: "", "real-net": false, break: "", "break-for": 5 };
    const args = process.argv.slice(2);
    for (let i = 0; i < args.length; i++) {
        const name = args[i].replace(/^--/, "");
        if (!(name in o) && !["data", "out", "emulator", "server"].includes(name)) throw new Error(`unknown option ${args[i]}`);
        o[name] = typeof o[name] === "boolean" ? true : args[++i];
    }
    for (const k of ["cycles", "delay", "jitter", "loss", "notify-delay", "server-delay", "watch", "host", "guest", "gap", "restart-host-every", "cut-host", "cut-guest", "cut-at", "mute-stun", "relays", "players", "break-for", "rejoins", "second", "second-after"]) o[k] = Number(o[k]);
    o["guest-loss"] = o["guest-loss"] === null ? 0 : Number(o["guest-loss"]);
    if (o.relay) Object.assign(o, { "host-router": "symmetric", "guest-router": "symmetric", relays: Math.max(1, o.relays) });
    if (![o["host-router"], o["guest-router"]].every((r) => ROUTERS.includes(r))) throw new Error(`a router is one of ${ROUTERS.join(", ")}`);
    if (!["", "way", "router", "relay", "hosted", "line"].includes(o.break)) throw new Error("--break is way, router, relay, hosted or line");
    if (o["real-net"] && (o.break || o.relays || o.players)) throw new Error("--real-net goes without --break, --relays and --players");
    if ((o.hosted === "purrnet") !== (o["real-net"] && o.hosted !== "")) throw new Error("--hosted purrnet goes with --real-net, and --real-net with no other --hosted");
    if (o.stay && o.scenario === "squad") throw new Error("--stay does not go with --scenario squad");
    if (!OPEN_POSES[o.mode]) throw new Error("--mode is training or contracts");
    if (o.versus && (o.mode !== "contracts" || o.scenario !== "single")) throw new Error("--versus goes with --mode contracts and --scenario single");
    if (!["single", "squad", "match"].includes(o.scenario)) throw new Error("--scenario is single, squad or match");
    o.data ??= process.env.FZH_DATA_DIR ?? path.join(process.env.LOCALAPPDATA, "com.fzh-resurrection.launcher");
    o.out ??= path.join(repo, "test-runs", `bench-${new Date().toISOString().replace(/[:.]/g, "-").slice(0, 19)}`);
    o.out = path.resolve(o.out); // the emulator reads the host's script from its own folder
    o.data = path.resolve(o.data);
    return o;
}

// ---- local services --------------------------------------------------------------------------

function killTree(pid) {
    if (pid) spawnSync("taskkill", ["/PID", String(pid), "/T", "/F"], { stdio: "ignore" });
}

// The project's public key, kept out of git; only --hosted purrnet opens rooms there.
function purrnetKey() {
    const file = path.join(repo, "server", "cloudflare", ".dev.vars");
    const key = fs.existsSync(file) && /^HOSTED_RELAY_KEY=(\S+)/m.exec(fs.readFileSync(file, "utf8"))?.[1];
    if (!key) throw new Error(`--hosted purrnet needs a line HOSTED_RELAY_KEY=... in ${file}`);
    return key;
}

async function startServer(o) {
    const vars = {
        GAME_LOGIN: "open",
        REGISTER_PER_DAY: 1000,
        REGISTER_COOLDOWN: 0,
        REGISTER_GLOBAL_PER_HOUR: 1000,
        ...(o.hosted === "purrnet" ? { HOSTED_RELAY_KEY: purrnetKey() } : o.hostedUrl ? { HOSTED_RELAY_URL: o.hostedUrl, HOSTED_RELAY_KEY: "bench" } : {}),
        REQUEST_LOG_ENTRIES: 0,
        TEST_NOTIFY_DELAY_MS: o["notify-delay"],
    };
    Object.assign(vars, { ADDRESS: "127.0.0.1", PORT: SERVER_PORT, DATA_DIR: path.join(o.out, "server-state") });
    const log = fs.openSync(path.join(o.out, "server.log"), "a");
    const env = { ...process.env, ...Object.fromEntries(Object.entries(vars).map(([k, v]) => [k, String(v)])) };
    const child = spawn(process.execPath, ["selfhost/serve.mjs"], { cwd: path.resolve(o.server ?? path.join(repo, "server", "cloudflare")), env, stdio: ["ignore", log, log] });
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
    static async signIn(account, titleId = "", features = 0) {
        const bot = new Bot();
        bot.ws = new WebSocket(`ws://${SERVER}/shadnet`);
        bot.ws.binaryType = "arraybuffer";
        bot.replies = new Map();
        bot.nextId = 1;
        bot.ws.addEventListener("message", (e) => {
            const bytes = new Uint8Array(e.data);
            const view = new DataView(bytes.buffer);
            if (view.getUint8(0) === PacketType.Notification) bot.onNotification?.(view.getUint16(1, true), bytes.subarray(HEADER_SIZE + 4));
            if (view.getUint8(0) !== PacketType.Reply) return;
            bot.replies.get(view.getBigUint64(7, true))?.({ error: bytes[HEADER_SIZE], body: bytes.subarray(HEADER_SIZE + 5) });
        });
        await new Promise((resolve, reject) => {
            bot.ws.addEventListener("open", resolve);
            bot.ws.addEventListener("error", () => reject(new Error("no WebSocket to the local server")));
        });
        const { error, body } = await bot.request(Command.Login, shadnet.LoginRequest, { npid: account.npid, password: account.password, titleId, features });
        if (error !== 0) throw new Error(`sign-in of ${account.npid} failed with error ${error}`);
        account.id = Number(shadnet.LoginReply.decode(body).userId);
        return bot;
    }

    request(command, type, message) {
        const id = this.nextId++;
        const done = new Promise((resolve, reject) => {
            this.replies.set(BigInt(id), resolve);
            setTimeout(() => reject(new Error(`no answer from the server to command ${command}`)), 10_000).unref();
        });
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

async function makeAccounts(more = 0) {
    const tag = randomBytes(3).toString("hex");
    const accounts = [];
    // Unused ones come first, so that no player's number is a room's too: a game that took one for the
    // other went unnoticed here for as long as they were the same.
    const unused = Array.from({ length: 10 }, (_, i) => `Unused${i + 1}`);
    for (const role of [...unused, "Host", "Guest", "Third", ...Array.from({ length: more }, (_, i) => `P${i + 1}`)]) {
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
    accounts.splice(0, unused.length);
    const [host, guest, third] = await Promise.all(accounts.slice(0, 3).map((a) => Bot.signIn(a)));
    for (const [i, friend] of [guest, third].entries()) {
        await host.request(Command.AddFriend, shadnet.FriendCommandRequest, { npid: accounts[i + 1].npid });
        await friend.request(Command.AddFriend, shadnet.FriendCommandRequest, { npid: accounts[0].npid });
    }
    accounts[0].token = await host.token();
    for (const bot of [host, guest, third]) bot.close();
    return accounts;
}

// A player that is only a signed-in account at `address`, where nobody answers.
async function fakePlayer(account, address) {
    const bot = await Bot.signIn(account, TITLE_ID, LabPlayer.features);
    await bot.request(Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, address);
    return bot;
}

// A player without a game, in a home of its own.
async function labPlayer(lab, account, h) {
    lab.addHome(h);
    const bot = await Bot.signIn(account, TITLE_ID, LabPlayer.features);
    const player = new LabPlayer(lab, bot, account.id, account.npid, h);
    await player.ready();
    return player;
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
        ...o.network[n],
        SHADPS4_DBG_INVITE_AUTO: "2",
        FZH_LIVE_INPUT: live,
        ...(o.second && { SHADPS4_DBG_LESS_MEMORY: "1" }), // three of them would not fit in 32 GB
        ...invite,
    };
    const starts = (o.starts ??= {});
    starts[n] = (starts[n] ?? 0) + 1;
    if (o.record) env.SHADPS4_P2P_RECORD = path.join(o.out, `${n === o.host ? "host" : "guest"}-${starts[n]}.p2p`);
    const args = ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", path.join(repo, "tools", "run.ps1"), "-Instance", String(n), "-DataDir", o.data];
    if (script) args.push("-InputScript", script);
    if (o.talking) args.push("-Microphone");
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

// The ways a side used to the other, in order, and the longest it heard nothing of it after `since`
// (the log's reports cover 10 seconds each).
export function ways(log, otherId, since = "") {
    const found = [...log.matchAll(new RegExp(`P2P player ${otherId}: (?:now )?(direct|relay|hosted)[^\n]*?(?:, found after (\\d+) ms|$)`, "gm"))];
    const gaps = log
        .split(/\r?\n/)
        .filter((l) => l.slice(0, 12) >= since && l.includes(`P2P peer 100.${64 + ((otherId >> 16) & 63)}.${(otherId >> 8) & 255}.${otherId & 255}:`))
        .map((l) => Number(/longest gap between received packets (\d+) ms/.exec(l)?.[1] ?? 0));
    return { ways: found.map((m) => m[1] + (m[2] ? ` ${m[2]} ms` : "")).join(" > "), silence: gaps.length ? Math.max(...gaps) : undefined };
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
        ways: (r) => r.ways,
        "silence ms": (r) => r.silence,
        ...(rows.some((r) => r.second) && { "second guest": (r) => r.second }),
        others: (r) => r.others,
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

// Points at a button and presses it, two seconds from now.
function pressButton(player, live, inputs, pose) {
    const at = (Date.now() - player.started) / 1000 + 2;
    inputs.push(`${at.toFixed(1)} 2 ${pose}`, `${(at + 1).toFixed(1)} 0.4 r2 ${pose}`);
    fs.writeFileSync(live, inputs.join("\n") + "\n");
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
    const services = [];
    const rows = [];
    try {
        const lab = await Lab.start(repo, o);
        services.push(lab);
        const homes = { [o.host]: home(1, o["host-router"], o.v6), [o.guest]: home(2, o["guest-router"], o.v6), ...(o.second && { [o.second]: home(3, "port-restricted") }) };
        o.network = {};
        for (const [n, h] of Object.entries(homes)) {
            lab.addHome(h);
            o.network[n] = o["real-net"] ? {} : lab.environment(h, 3657 + Number(n));
            if (o.hosted === "purrnet") Object.assign(o.network[n], { SHADPS4_P2P_RELAY_ONLY: "1", SHADPS4_P2P_SERVE_RELAY: "0" });
        }
        if (o["guest-loss"] > 0) lab.tell("loss", homes[o.guest].address, o["guest-loss"]);
        let purr;
        if (o.hosted && o.hosted !== "purrnet") {
            purr = await PurrLay.start(o.hosted, path.join(o.out, "hosted.log"));
            services.push(purr);
            lab.tell("outside", HOSTED_ADDRESS, UDP_PORT);
            o.hostedUrl = purr.url;
        }
        server = await startServer(o);
        const [hostAccount, guestAccount, thirdAccount, ...others] = await makeAccounts(o.relays + o.players);
        const proxy = await startProxy(PROXY_PORT, SERVER_PORT, { delay: o["server-delay"] });
        const guestProxy = await startProxy(GUEST_PROXY_PORT, SERVER_PORT, { delay: o["server-delay"] });
        services.push(proxy, guestProxy);
        const relays = [];
        for (let i = 0; i < o.relays; i++) {
            // Every other one behind a router that has to be asked to let somebody in.
            const relay = await labPlayer(lab, others[i], home(50 + i, i % 2 ? "port-restricted" : "open"));
            await relay.live(true);
            relays.push(relay);
            services.push(relay);
        }
        const crowd = [];
        for (let i = 0; i < o.players; i++) {
            const kind = ["port-restricted", "symmetric", "restricted", "open", "full-cone"][i % 5];
            const player = await labPlayer(lab, others[o.relays + i], home(20 + i, kind));
            await player.live(false);
            crowd.push(player);
            services.push(player);
        }
        prepareInstance(o, o.host, hostAccount, PROXY_PORT);
        prepareInstance(o, o.guest, guestAccount, GUEST_PROXY_PORT);
        if (o.second) prepareInstance(o, o.second, thirdAccount, SERVER_PORT);
        console.log(`local server ${SERVER}, accounts ${hostAccount.npid} and ${guestAccount.npid}, scenario ${o.scenario}, ${o["real-net"] ? "this PC's network" : `routers ${o["host-router"]} and ${o["guest-router"]}, ${o.relays} relays, link ${o.delay}+${o.jitter} ms ${o.loss}% loss`}, notifications ${o["notify-delay"]} ms late`);

        // The host's whole input is the live script: LOGIN, TRAINING > PRIVATE, then one INVITE
        // press per cycle, appended when the guest is in its menu.
        const live = path.join(o.out, "host-input.txt");
        const open = OPEN_POSES[o.mode];
        const lobbyInputs = [...LOGIN_INPUTS, `80 50 ${open}`, `88 0.4 r2 ${open}`, `130 100000 ${INVITE_POSE}`];
        let base;
        let host;
        let hostSince;
        const startHost = async (cycle) => {
            if (host) {
                killTree(host.pid);
                await sleep(5000);
                fs.copyFileSync(host.log, path.join(o.out, `host-before-cycle-${cycle}.txt`));
            }
            if (o["mute-stun"] > 0) lab.tell("mute", homes[o.host].address, 1);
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
        // What goes wrong during a join or a match. Undone before the next cycle.
        const undo = [];
        const trouble = async (guestLog) => {
            const [hostHome, guestHome] = [homes[o.host].address, homes[o.guest].address];
            if (o.break === "way") {
                lab.tell("cut", hostHome, guestHome, 1);
                undo.push(() => lab.tell("cut", hostHome, guestHome, 0));
            } else if (o.break === "router") {
                lab.tell("restart", guestHome);
            } else if (o.break === "relay") {
                const id = Number([...readLog(guestLog).matchAll(/P2P player \d+: (?:now )?relay of player (\d+)/g)].at(-1)?.[1]);
                const relay = relays.find((r) => r.id === id);
                console.log(relay ? `relay of player ${id} goes off the net` : "no relay is in use");
                if (relay) {
                    lab.tell("unplug", relay.home.address, 1);
                    undo.push(() => lab.tell("unplug", relay.home.address, 0));
                }
            } else if (o.break === "hosted") {
                purr.stopRelay();
                await sleep(1500);
                await purr.startRelay();
            } else if (o.break === "line") {
                lab.tell("unplug", guestHome, 1);
                setTimeout(() => lab.tell("unplug", guestHome, 0), o["break-for"] * 1000);
            }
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
            // Two steps there, two back, looking a little to the side.
            const walk = o.moving ? Array.from({ length: (o["cut-at"] + o.watch) / 6 }, (_, i) => [`${130 + i * 6} 1.2 ly=${i % 2 ? 230 : 25}`, `${133 + i * 6} 0.4 rx=${i % 2 ? 60 : 196}`, `${134 + i * 6} 0.3 r2`]).flat() : [];
            if (o.talking) walk.push(`2 ${130 + o["cut-at"] + o.watch} mic=0.1`);
            for (let cycle = 1; cycle <= o.cycles; cycle++) {
                const [guestLive, hostLive] = ["guest-input.txt", "host-input.txt"].map((f) => path.join(o.out, f));
                const [first, second] = ["first", "second"].map((which) => inputScript(`public-${o.mode === "contracts" ? "contract" : "match"}-${which}.txt`));
                const pair = [];
                if (o.rejoins > 0) {
                    pair[1] = await startPlayer(o, o.host, hostLive, first);
                    started.push(pair[1].pid);
                    if (!(await waitFor(pair[1].log, /MmCreateJoinRoomA: ctx=/g, 2, 150))) throw new Error("the host did not reach its lobby");
                    for (let i = 1; i <= o.rejoins; i++) {
                        const guest = await startPlayer(o, o.guest, guestLive, first);
                        started.push(guest.pid);
                        const there = await waitFor(guest.log, /sceHttpCreateRequestWithURL: called.*missions\?/g, 3, 150);
                        console.log(`rejoin ${i}: ${there ? "in the lobby" : "did not get there"}`);
                        killTree(guest.pid);
                        await sleep(4000);
                    }
                    pair[0] = await startPlayer(o, o.guest, guestLive, [...first, ...walk]);
                    const age = (pair[0].started - pair[1].started) / 1000;
                    const later = walk.map((line) => line.replace(/^\S+/, (t) => (Number(t) + age).toFixed(1)));
                    fs.writeFileSync(hostLive, [...pair[1].played, ...later].join("\n") + "\n");
                } else if (o.friends) {
                    pair.push(...(await Promise.all([
                        startPlayer(o, o.guest, guestLive, [...LOGIN_INPUTS, "60 2 padrot=0,0,0", ...walk]),
                        startPlayer(o, o.host, hostLive, [...LOGIN_INPUTS, "60 2 padrot=0,0,0", ...walk]),
                    ])));
                    started.push(...pair.map((p) => p.pid));
                    for (const p of pair) if (!(await waitFor(p.log, /MmCreateJoinRoomA: ctx=/g, 1, 150))) throw new Error("a player did not reach the menu");
                    await sleep(8000);
                    await invite(hostAccount.token, sessionsOf(readLog(pair[1].log))[0], guestAccount.npid);
                    console.log((await waitFor(pair[0].log, /sceNpMatching2JoinRoomA: called/g, 1, 40)) ? "the guest is in the squad" : "the guest did not join the squad");
                    await sleep(6000);
                    pressButton(pair[1], hostLive, pair[1].played, first.at(-1).split(" ").at(-1));
                } else {
                    pair.push(...(await Promise.all([
                        startPlayer(o, o.guest, guestLive, [...second, ...walk]),
                        startPlayer(o, o.host, hostLive, [...first, ...walk]),
                    ])));
                }
                started.push(...pair.map((p) => p.pid));
                await sleep(o["cut-at"] * 1000);
                const since = new Date().toTimeString().slice(0, 8) + ".000";
                await trouble(pair[0].log);
                await sleep(o.watch * 1000);
                for (const p of pair) killTree(p.pid);
                await sleep(3000);
                const dir = path.join(o.out, `cycle-${String(cycle).padStart(2, "0")}`);
                fs.mkdirSync(dir, { recursive: true });
                const logs = pair.map((p) => readLog(p.log));
                ["guest.txt", "host.txt"].forEach((name, i) => fs.writeFileSync(path.join(dir, name), logs[i], "latin1"));
                const [seen, back] = [ways(logs[0], hostAccount.id, since), ways(logs[1], guestAccount.id, since)];
                rows.push({ ...matchOutcome(logs, since), guest: link(logs[0]), host: link(logs[1]), ways: seen.ways, silence: `${seen.silence ?? "?"}/${back.silence ?? "?"}` });
                for (const act of undo.splice(0)) act();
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
            let second;
            let firstTime = "";
            if (o.second) {
                second = await startPlayer(o, o.second, path.join(o.out, "second-input.txt"), [...LOGIN_INPUTS, "60 2 padrot=0,0,0"]);
                started.push(second.pid);
                if (!(await waitFor(second.log, /MmCreateJoinRoomA: ctx=/g, 1, 180))) console.log("the second guest did not reach its menu");
            }
            let since = "";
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
                if (o["mute-stun"] > 0) later.push([o["mute-stun"], () => lab.tell("mute", homes[o.host].address, 0)]);
                later.push([25, () => {
                    since = new Date().toTimeString().slice(0, 8) + ".000";
                    return trouble(guest.log);
                }]);
                if (second) {
                    const inviteSecond = () => invite(hostAccount.token, sessionsOf(readLog(host.log))[1], thirdAccount.npid);
                    later.push([o["second-after"], inviteSecond]);
                    if (o["second-again"]) later.push([o["second-after"] + 26, async () => {
                        firstTime = outcome(readLog(second.log), 1).result;
                        const putOut = firstTime.startsWith("failed"); // and back in its menu already
                        if (putOut || (await leaveLobby(second, path.join(o.out, "second-input.txt"), [...second.played]))) await inviteSecond();
                        else console.log("the second guest did not leave the lobby");
                    }]);
                }
                if (o.versus) {
                    later.push([22, () => pressButton(guest, guestLive, guestInputs, TEAM_POSE)]);
                    later.push([28, () => pressButton(host, live, base, START_POSE)]);
                }
                if (crowd.length > 0) {
                    later.push([12, async () => {
                        const roomId = /signaling established: ctx=\d+ room=(\d+)/.exec(readLog(guest.log).slice(guestBefore))?.[1];
                        if (roomId) for (const player of crowd) await player.join(Number(roomId)).catch((e) => console.log(e.message));
                    }]);
                }
                if (o.ghost) {
                    later.push([15, async () => {
                        const roomId = /signaling established: ctx=\d+ room=(\d+)/.exec(readLog(guest.log))?.[1];
                        if (!roomId) return;
                        ghost = await fakePlayer(thirdAccount, { addr: "203.0.113.99", port: 9 });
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
            const reached = crowd.map((p) => ({ npid: p.npid, router: p.home.router, others: Object.fromEntries(p.others), worst: Object.fromEntries(p.worst) }));
            // Put out of the lobby, it is back in its menu already. EXIT is where TRAINING has it.
            const putOut = o.stay && inMenu && o.scenario === "single" && outcome(guestLog, 1).result.startsWith("failed");
            const left = putOut || (o.stay && inMenu && o.mode === "training" && (await leaveLobby(guest, guestLive, guestInputs)));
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
            // hands, nor a voice: it sends nothing on the voice port. Its log lists the first datagrams of
            // each socket only, which is the first lobby's; the host's says every 10 s what came in.
            const joinedLog = guestLog.slice(guestLog.lastIndexOf("AcceptSessionInvitation: accepted"));
            const speaks = /TraceP2PDatagram: .*: to \S+ vport 12321/.test(joinedLog) || /P2P port 12321: receive queue held/.test(hostLog);
            if (row.result === "ok" && !speaks) row.result = "joined, no character";
            if (o.stay) row.left = left;
            if (second) {
                const log = readLog(second.log);
                fs.writeFileSync(path.join(dir, "second.txt"), log, "latin1");
                row.second = o["second-again"] ? `${firstTime}, then ${outcome(log, 2).result}` : outcome(log, 1).result;
                killTree(second.pid);
            }
            Object.assign(row, { guest: link(guestLog), host: link(hostLog), hostProcess, hostAge: cycle - hostSince + 1 });
            const [seen, back] = [ways(guestLog, hostAccount.id, since), ways(hostLog, guestAccount.id, since)];
            row.ways = seen.ways;
            row.silence = `${seen.silence ?? "?"}/${back.silence ?? "?"}`;
            if (crowd.length > 0) {
                const [h, g] = [hostAccount.id, guestAccount.id];
                row.others = reached.map((p) => [h, g].map((id) => p.others[id]?.way?.[0] ?? "-").join("")).join(" ");
                row.crowd = reached;
            }
            for (const act of undo.splice(0)) act();
            rows.push(row);
            console.log(`cycle ${cycle}: ${row.result}, guest dropped ${row.guest.dropped}, queue ${row.guest.queuePeak}, wait ${row.guest.longestWaitMs} ms`);
            fs.writeFileSync(path.join(o.out, "results.json"), JSON.stringify({ options: o, rows }, null, 2));
            await sleep(2000);
        }
    } finally {
        for (const pid of started) killTree(pid);
        if (!o["keep-server"]) killTree(server?.pid);
        for (const service of services.reverse()) service.close();
        restoreInstance(o, o.host);
        restoreInstance(o, o.guest);
        if (o.second) restoreInstance(o, o.second);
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
