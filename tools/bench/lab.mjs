// The simulated internet (emulator/tests/network/net_lab.cpp) between the bench's emulators, and
// players without a game: signed in to the server like anybody, in the lab with the emulator's own
// network code.

import { spawn } from "node:child_process";
import path from "node:path";
import readline from "node:readline";
import { Command, Notification } from "../../server/cloudflare/src/protocol.js";
import { shadnet } from "../../server/cloudflare/src/proto.js";

const PORT = 4700;
export const STUN = "198.51.100.1";
export const ROUTERS = ["open", "full-cone", "restricted", "port-restricted", "symmetric"];
const LINKS = 4; // LoginRequest.features
const hex = (bytes) => Buffer.from(bytes).toString("hex");

// A home behind a router of its own: `n` tells it from the others.
export const home = (n, router, v6 = false) => ({
    lan: `127.1.${n}`,
    address: `203.0.113.${n}`,
    router,
    v6: v6 ? `2001:db8:${n}:${n}::` : "",
});

export class Lab {
    static async start(repo, { delay, jitter, loss }) {
        const lab = new Lab();
        lab.child = spawn(path.join(repo, "emulator", "build", "tests", "tests", "shadps4_net_lab.exe"), [String(PORT)], { stdio: ["pipe", "pipe", "inherit"] });
        lab.players = new Map();
        const ready = new Promise((resolve, reject) => {
            lab.child.once("error", reject);
            lab.child.once("exit", () => reject(new Error("the lab ended")));
            readline.createInterface({ input: lab.child.stdout }).on("line", (line) => {
                const [what, id, ...rest] = line.split(" ");
                if (what === "ready") resolve();
                else if (what === "refused" || what === "unknown") console.log(`lab: ${line}`);
                else lab.players.get(Number(id))?.said(what, rest);
            });
        });
        await ready;
        lab.tell("link", delay, jitter, loss, 0);
        return lab;
    }
    tell(...words) {
        this.child.stdin.write(words.join(" ") + "\n");
    }
    addHome(h) {
        this.tell("home", h.lan, h.address, h.router, h.v6);
    }
    // For the emulator of the player in this home.
    environment(h, port) {
        const own = `${h.lan}.2:${port}`;
        return {
            SHADPS4_P2P_TEST_NET: `${own}@127.0.0.1:${PORT}${h.v6 ? `,[${h.v6}2]:${port}` : ""}`,
            SHADPS4_STUN_SERVER: `${STUN}:3478`,
            SHADPS4_STUN_SECOND_PORT: "53",
        };
    }
    close() {
        this.child.removeAllListeners("exit");
        this.child.stdin.end();
        this.child.kill();
    }
}

// `bot`: the player's session on the server, signed in with `features` LINKS.
export class LabPlayer {
    static features = LINKS;

    constructor(lab, bot, userId, npid, h) {
        Object.assign(this, { lab, bot, id: userId, npid, home: h, mapped: null, nat: 0, reached: [], serving: false, others: new Map(), worst: new Map() });
        lab.players.set(userId, this);
        lab.tell("player", userId, `${h.lan}.2:3658`, npid);
        bot.onNotification = (type, body) => this.notified(type, body);
    }
    said(what, rest) {
        if (what === "mapped") {
            this.mapped = rest[0];
            this.nat = { same: 2, varies: 3 }[rest[1]] ?? 0;
            this.report();
        } else if (what === "reached") {
            this.reached = rest[0] === "-" ? [] : rest[0].split(",");
        } else if (what === "wanted") {
            const [other, last] = rest;
            this.bot.request(Command.AskHostedRoom, shadnet.AskHostedRoomRequest, { accountId: Number(other), lastRoom: last === "-" ? "" : last }).catch(() => {});
        } else if (what === "state") {
            const [other, up, way, heard, silence] = rest;
            this.others.set(Number(other), { up: up === "up", way, heard: Number(heard), silence: Number(silence) });
            this.worst.set(Number(other), Math.max(this.worst.get(Number(other)) ?? 0, Number(silence)));
        }
    }
    report() {
        const [addr, port] = this.mapped.split(":");
        return this.bot.request(Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, {
            addr,
            port: Number(port),
            homeAddrs: [],
            publicAddrs: this.home.v6 ? [`[${this.home.v6}2]:3658`] : [],
            natType: this.nat,
        });
    }
    async ready() {
        for (let i = 0; i < 100 && !this.mapped; i++) await new Promise((r) => setTimeout(r, 100));
        if (!this.mapped) throw new Error(`${this.npid} got no answer from the lab's STUN server`);
        await this.report();
    }
    meet(contact) {
        if (!contact || contact.key.length === 0) return;
        const id = Number(contact.accountId);
        this.lab.tell("contact", this.id, id, hex(contact.key), contact.candidates.join(",") || "-");
        return id;
    }
    notified(type, body) {
        if (type === Notification.PeerAddress) {
            const { contact } = shadnet.NotifyPeerAddress.decode(body);
            const id = this.meet(contact);
            if (id && this.inRoom) this.lab.tell("open", this.id, id, contact.npid);
        } else if (type === Notification.HostedRoom) {
            const r = shadnet.NotifyHostedRoom.decode(body);
            this.lab.tell("room", this.id, Number(r.accountId), `${r.relay}:${r.port}`, r.room, r.secret, r.isHost ? 1 : 0);
        } else if (type === Notification.RelayClient) {
            const { addr, port } = shadnet.NotifyRelayClient.decode(body);
            this.lab.tell("punch", this.id, `${addr}:${port}`);
        }
    }
    async relays() {
        const { error, body } = await this.bot.request(Command.GetRelays, shadnet.GetRelaysRequest, {
            serving: this.serving,
            reachable: this.reached.map((r) => ({ addr: r.split(":")[0], port: Number(r.split(":")[1]) })),
        });
        if (error !== 0) return;
        const reply = shadnet.GetRelaysReply.decode(body);
        this.lab.tell("relays", this.id, reply.relays.map((r) => `${r.accountId}/${r.addr}:${r.port}/${r.expires}/${hex(r.ticket)}`).join(",") || "-");
        if (reply.relayKey.length > 0) this.lab.tell("serve", this.id, hex(reply.relayKey));
    }
    // Asks for the relays now and then, as the emulator does.
    async live(serving) {
        this.serving = serving;
        await this.relays();
        this.timer = setInterval(() => this.relays().catch(() => {}), 5000);
    }
    async join(roomId) {
        if (this.inRoom === roomId) return; // they stay from one cycle to the next
        await this.bot.request(Command.ContextStart, shadnet.ContextStartRequest, { ctxId: 1 });
        this.inRoom = roomId;
        const { error, body } = await this.bot.request(Command.JoinRoom, shadnet.JoinRoomRequest, { roomId });
        if (error !== 0) throw new Error(`${this.npid} could not join room ${roomId}: error ${error}`);
        for (const contact of shadnet.JoinRoomReply.decode(body).details.contacts) {
            const id = this.meet(contact);
            if (id) this.lab.tell("open", this.id, id, contact.npid);
        }
    }
    close() {
        clearInterval(this.timer);
        this.bot.close();
    }
}
