// The server's entry without Cloudflare in front of it: workerd says who connected, and what a client
// claims about that is dropped. Behind a reverse proxy the proxy's word is taken (PROXY_HEADER).

import worker, { Hub } from "../src/index.js";

export { Hub };

// "1.2.3.4:5", "[2001:db8::1]:5"; an IPv4 player seen through an IPv6 socket is an IPv4 player.
export function addressOf(peer) {
    const host = /^\[(.*)\]:\d+$/.exec(peer)?.[1] ?? /^([^:]*):\d+$/.exec(peer)?.[1] ?? peer;
    return host.replace(/^::ffff:(?=\d+\.\d+\.\d+\.\d+$)/i, "");
}

const listed = (list) => (list ?? "").split(",").map((entry) => entry.trim()).filter(Boolean);

let told = false;

export function playersAddress(request, env) {
    const peer = addressOf(request.cf?.clientIp ?? "");
    const proxies = listed(env.TRUSTED_PROXIES);
    if (!env.PROXY_HEADER) return peer;
    if (!(proxies.length ? proxies : ["127.0.0.1", "::1"]).includes(peer)) {
        if (!told && request.headers.has(env.PROXY_HEADER)) {
            told = true;
            console.warn(`${env.PROXY_HEADER} from ${peer} does not count: that address is not in TRUSTED_PROXIES`);
        }
        return peer;
    }
    // The last entry is the one the proxy added itself.
    return listed(request.headers.get(env.PROXY_HEADER)).at(-1) ?? peer;
}

export default {
    fetch(request, env) {
        const headers = new Headers(request.headers);
        headers.set("CF-Connecting-IP", playersAddress(request, env));
        return worker.fetch(new Request(request, { headers }), env);
    },
};
