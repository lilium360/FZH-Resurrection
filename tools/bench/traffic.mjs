// What the game sends: reads the datagrams that the emulator recorded (bench.mjs --record, or
// SHADPS4_P2P_RECORD=<file>) and adds them up by port and, for the game's own connection, by
// channel of the engine: one per actor, 0 for control.
//
//   node tools/bench/traffic.mjs <file.p2p> [--from <s>] [--to <s>] [--received] [--every <s>] [--top 15] [--dump <channel>]
//
// Without --received it is what this player sent. --every prints a line per so many seconds. --dump
// writes what a channel carried, its bunches put together, to <file>.<channel>.txt.

import fs from "node:fs";
import { pathToFileURL } from "node:url";

const GAME_VPORT = 7777;
const HEAD = 16;

export function* datagrams(buffer) {
    for (let at = 0; at + HEAD <= buffer.length; ) {
        const bytes = buffer.readUInt16LE(at + 6);
        yield { ms: buffer.readUInt32LE(at), sent: buffer.readUInt16LE(at + 4) === 1, peer: buffer.readUInt32LE(at + 8), port: buffer.readUInt16LE(at + 12), vport: buffer.readUInt16LE(at + 14), data: buffer.subarray(at + HEAD, at + HEAD + bytes) };
        at += HEAD + bytes;
    }
}

class Bits {
    constructor(data, end, at = 0) {
        Object.assign(this, { data, end, at, ok: true });
    }
    bit() {
        if (this.at >= this.end) return (this.ok = false), 0;
        const v = (this.data[this.at >> 3] >> (this.at & 7)) & 1;
        this.at++;
        return v;
    }
    bits(n) {
        let v = 0;
        for (let i = 0; i < n; i++) v += this.bit() * 2 ** i;
        return v;
    }
    below(max) {
        let v = 0;
        for (let mask = 1; v + mask < max; mask *= 2) if (this.bit()) v |= mask;
        return v;
    }
}

const lastSet = (data, end) => {
    while (end > 0) {
        end--;
        if ((data[end >> 3] >> (end & 7)) & 1) return end;
    }
    return -1;
};

// The same reading as Core::Net::Unreal::Parse, which describes the fields; null for what is not a
// packet of an open connection.
export function parse(data) {
    const outer = lastSet(data, data.length * 8);
    if (outer <= 0 || data[0] & 1) return null;
    const inner = lastSet(data, outer);
    if (inner < 0) return null;
    const r = new Bits(data, inner, 1);
    const packet = { id: r.below(16384), acks: [], bunches: [] };
    while (r.ok && r.at < r.end) {
        const start = r.at;
        if (r.bit()) {
            packet.acks.push(r.below(16384));
            if (r.bit()) r.bits(8);
            for (let i = 0; i < 5 && r.bits(8) & 1; i++);
            continue;
        }
        const b = {};
        const control = r.bit();
        b.open = control && r.bit();
        b.close = control && r.bit();
        if (b.close) r.bit();
        r.bit();
        b.reliable = r.bit();
        b.channel = r.below(10240);
        b.exports = r.bit();
        r.bit();
        b.partial = r.bit();
        if (b.reliable) b.sequence = r.below(1024);
        b.first = b.partial ? r.bit() : 1;
        b.last = b.partial ? r.bit() : 1;
        if (b.reliable || b.open) b.type = r.below(8);
        b.length = r.below(8192);
        b.at = r.at;
        if (!r.ok || b.at + b.length > r.end) return null;
        r.at = b.at + b.length;
        b.whole = r.at - start;
        packet.bunches.push(b);
    }
    return r.ok ? packet : null;
}

// The bits of a bunch, as a string of 0 and 1: partial ones have to be joined bit by bit.
const bitsOf = (data, at, length) => {
    let s = "";
    for (let i = at; i < at + length; i++) s += (data[i >> 3] >> (i & 7)) & 1;
    return s;
};

// Runs of readable text in a string of bits, whatever bit they start at.
export function texts(bits, least = 6) {
    const found = [];
    for (let shift = 0; shift < 8; shift++) {
        let run = "";
        let from = shift;
        for (let i = shift; i <= bits.length; i += 8) {
            let c = 0;
            if (i + 8 <= bits.length) for (let k = 0; k < 8; k++) c |= (bits[i + k] === "1" ? 1 : 0) << k;
            if (c >= 0x20 && c < 0x7f) {
                if (!run) from = i;
                run += String.fromCharCode(c);
            } else {
                if (run.length >= least) found.push({ at: from, text: run });
                run = "";
            }
        }
    }
    return found.sort((a, b) => a.at - b.at);
}

function main() {
    const args = process.argv.slice(2);
    const o = { from: 0, to: Infinity, every: 0, top: 15, dump: -1, received: false };
    let file;
    for (let i = 0; i < args.length; i++) {
        const name = args[i].replace(/^--/, "");
        if (!args[i].startsWith("--")) file = args[i];
        else if (name === "received") o.received = true;
        else if (name in o) o[name] = Number(args[++i]);
        else throw new Error(`unknown option ${args[i]}`);
    }
    const ports = new Map();
    const channels = new Map();
    const seconds = new Map();
    const joined = [];
    let [first, last, unread, acks, packets] = [Infinity, 0, 0, 0, 0];
    for (const d of datagrams(fs.readFileSync(file))) {
        const at = d.ms / 1000;
        if (d.sent === o.received || at < o.from || at > o.to) continue;
        first = Math.min(first, at);
        last = Math.max(last, at);
        const game = d.vport === GAME_VPORT || d.vport >= 32768;
        const port = game ? "game" : `port ${d.vport}`;
        const p = ports.get(port) ?? { packets: 0, bytes: 0 };
        p.packets++;
        p.bytes += d.data.length;
        ports.set(port, p);
        const slot = o.every ? Math.floor(at / o.every) * o.every : 0;
        const s = seconds.get(slot) ?? { game: 0, other: 0, reliable: 0, unreliable: 0, packets: 0 };
        s[game ? "game" : "other"] += d.data.length;
        seconds.set(slot, s);
        if (!game) continue;
        const packet = parse(d.data);
        if (!packet) {
            unread++;
            continue;
        }
        packets++;
        s.packets++;
        acks += packet.acks.length;
        for (const b of packet.bunches) {
            const key = b.channel;
            const c = channels.get(key) ?? { bunches: 0, reliable: 0, unreliable: 0, opened: 0, names: new Set(), partial: "" };
            c.bunches++;
            c[b.reliable ? "reliable" : "unreliable"] += b.whole / 8;
            s[b.reliable ? "reliable" : "unreliable"] += b.whole / 8;
            c.opened += b.open;
            if (b.exports || b.open || o.dump === key) {
                const bits = bitsOf(d.data, b.at, b.length);
                if (b.exports || b.open) for (const { text } of texts(bits)) if (/^[/A-Za-z_]/.test(text) && c.names.size < 6) c.names.add(text.slice(0, 70));
                if (o.dump === key) {
                    c.partial = b.first ? bits : c.partial + bits;
                    if (b.last) joined.push(`${at.toFixed(3)} s, ${b.reliable ? `reliable ${b.sequence}` : "unreliable"}, ${Math.ceil(c.partial.length / 8)} bytes: ${texts(c.partial).map((t) => t.text).join(" | ")}`);
                }
            }
            channels.set(key, c);
        }
    }
    const span = Math.max(last - first, 0.001);
    const rate = (bytes) => `${(bytes / 1024 / span).toFixed(1)} KB/s`;
    console.log(`${file}: ${o.received ? "received" : "sent"} from ${first.toFixed(1)} to ${last.toFixed(1)} s`);
    for (const [name, p] of ports) console.log(`  ${name.padEnd(12)} ${String(p.packets).padStart(7)} packets  ${(p.packets / span).toFixed(0).padStart(4)}/s  ${rate(p.bytes)}`);
    console.log(`  the game's: ${packets} packets read, ${unread} not (handshake or damaged), ${acks} confirmations`);
    if (o.every) for (const [slot, s] of [...seconds].sort((a, b) => a[0] - b[0])) console.log(`  ${String(slot).padStart(6)} s  game ${(s.game / 1024 / o.every).toFixed(1).padStart(6)} KB/s (reliable ${(s.reliable / 1024 / o.every).toFixed(1)}, unreliable ${(s.unreliable / 1024 / o.every).toFixed(1)}), ${(s.packets / o.every).toFixed(0)} packets/s, other ports ${(s.other / 1024 / o.every).toFixed(1)}`);
    for (const [key, c] of [...channels].sort((a, b) => b[1].reliable + b[1].unreliable - a[1].reliable - a[1].unreliable).slice(0, o.top))
        console.log(`  channel ${String(key).padStart(4)}  ${rate(c.reliable + c.unreliable).padStart(10)}  ${String(c.bunches).padStart(6)} bunches, reliable ${(c.reliable / 1024).toFixed(1)} KB, unreliable ${(c.unreliable / 1024).toFixed(1)} KB, opened ${c.opened}  ${[...c.names].join(" | ")}`);
    if (o.dump >= 0) fs.writeFileSync(`${file}.${o.dump}.txt`, joined.join("\n") + "\n");
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? "").href) main();
