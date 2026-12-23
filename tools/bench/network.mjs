// A proxy in front of the local server that can cut one player's connection to it. What stands between
// the players themselves is in lab.mjs.

import net from "node:net";

// Passes TCP connections on to `target`. `cut(ms)` drops the ones open and refuses new ones for
// that long, as when a player's line goes down. Everything takes `delay` ms each way.
export function startProxy(port, target, { host = "127.0.0.1", delay = 0 } = {}) {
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
        if (!delay) {
            client.pipe(upstream);
            upstream.pipe(client);
            return;
        }
        for (const [from, to] of [[client, upstream], [upstream, client]]) {
            from.on("data", (data) => setTimeout(() => to.destroyed || to.write(data), delay));
        }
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
