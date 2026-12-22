// What stands between the bench's instances and each other: a proxy in front of the local server
// that can cut one player's connection to it, and a relay such as the ones players serve.

import dgram from "node:dgram";
import net from "node:net";

// Passes TCP connections on to `target`. `cut(ms)` drops the ones open and refuses new ones for
// that long, as when a player's line goes down.
export function startProxy(port, target, host = "127.0.0.1") {
    const open = new Set();
    let downUntil = 0;
    const server = net.createServer((client) => {
        if (Date.now() < downUntil) {
            client.destroy();
            return;
        }
        const upstream = net.connect(target, host);
        const pair = { close: () => (client.destroy(), upstream.destroy()) };
        open.add(pair);
        for (const s of [client, upstream]) {
            s.setNoDelay(true);
            s.on("error", () => pair.close());
            s.on("close", () => (pair.close(), open.delete(pair)));
        }
        client.pipe(upstream);
        upstream.pipe(client);
    });
    return new Promise((resolve, reject) => {
        server.once("error", reject);
        server.listen(port, host, () =>
            resolve({
                cut(ms) {
                    downUntil = Date.now() + ms;
                    for (const pair of open) pair.close();
                },
                close() {
                    for (const pair of open) pair.close();
                    server.close();
                },
            }),
        );
    });
}

const MAGIC = Buffer.from("FZR1");
const Kind = { Register: 1, Ack: 2, Send: 3, Receive: 4 };
const ADDRESS_SIZE = 6;
const readAddress = (b, at) => `${b[at]}.${b[at + 1]}.${b[at + 2]}.${b[at + 3]}:${b.readUInt16BE(at + 4)}`;
function writeAddress(text) {
    const [ip, port] = text.split(":");
    const out = Buffer.alloc(ADDRESS_SIZE);
    ip.split(".").forEach((v, i) => (out[i] = Number(v)));
    out.writeUInt16BE(Number(port), 4);
    return out;
}

// The packets of emulator/src/core/net/p2p_transport.cpp (ServeRelayPacket), without its checks:
// everybody here is ours.
export function startRelay(address, port) {
    const socket = dgram.createSocket("udp4");
    const real = new Map(); // registered address -> where its packets come from
    const relay = { forwarded: 0, registered: () => [...real.keys()], close: () => socket.close() };
    socket.on("message", (msg, from) => {
        if (msg.length < 6 || !msg.subarray(0, 4).equals(MAGIC)) return;
        if (msg[4] === Kind.Register) {
            const count = msg[5];
            for (let i = 0; i < count; i++) real.set(readAddress(msg, 6 + i * ADDRESS_SIZE), from);
            socket.send(Buffer.concat([MAGIC, Buffer.from([Kind.Ack, count]), writeAddress(`${from.address}:${from.port}`)]), from.port, from.address);
        } else if (msg[4] === Kind.Send) {
            const to = real.get(readAddress(msg, 5));
            if (!to) return;
            relay.forwarded++;
            socket.send(Buffer.concat([MAGIC, Buffer.from([Kind.Receive]), msg.subarray(5 + ADDRESS_SIZE)]), to.port, to.address);
        }
    });
    return new Promise((resolve, reject) => {
        socket.once("error", reject);
        socket.bind(port, address, () => resolve(relay));
    });
}
