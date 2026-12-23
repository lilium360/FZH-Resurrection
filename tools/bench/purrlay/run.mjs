// PurrRelay on this PC (build.mjs), as the hosted service: a balancer and one relay. In the simulated
// internet its UDP port is at HOSTED_ADDRESS (net_lab's `outside`).

import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { build } from "./build.mjs";

export const HOSTED_ADDRESS = "198.51.100.20";
export const BALANCER_PORT = 8791;
export const UDP_PORT = 8793;
const API_PORT = 8792;
const WS_PORT = 8794;

const until = async (what, seconds) => {
    for (const end = Date.now() + seconds * 1000; Date.now() < end; await new Promise((r) => setTimeout(r, 200))) {
        try {
            if (await what()) return true;
        } catch {}
    }
    return false;
};

export class PurrLay {
    // `folder`: where build.mjs put it. `log`: a file. `host`: what players are told to write to.
    static async start(folder, log, { host = HOSTED_ADDRESS, region = "germany" } = {}) {
        const purr = new PurrLay();
        folder = path.resolve(folder);
        purr.log = fs.openSync(log, "w");
        purr.children = [];
        purr.launch = (name, dll, env) => {
            const child = spawn("dotnet", [path.join(folder, name, dll)], { cwd: path.join(folder, name), env: { ...process.env, SECRET: "bench", HOST: "127.0.0.1", ...env }, stdio: ["ignore", purr.log, purr.log] });
            purr.children.push(child);
            return child;
        };
        purr.launch("balancer", "PurrBalancer.dll", { PORT: String(BALANCER_PORT) });
        if (!(await until(async () => (await fetch(`${purr.url}ping`)).ok, 15))) throw new Error("the balancer does not answer");
        purr.startRelay = () => {
            purr.relay = purr.launch("relay", "PurrLay.dll", {
                PORT: String(API_PORT), UDP_PORT: String(UDP_PORT + 10), UDP_PORT_V2: String(UDP_PORT), WEBSOCKETS_PORT: String(WS_PORT),
                BALANCER_URL: `http://127.0.0.1:${BALANCER_PORT}`, HOST_SSL: "false", HOST_REGION: region, HOST_DOMAIN: host, HOST_ENDPOINT: `http://127.0.0.1:${API_PORT}`,
            });
            return until(async () => (await (await fetch(`${purr.url}servers`)).json()).servers?.length > 0, 15);
        };
        if (!(await purr.startRelay())) throw new Error("the relay did not register");
        return purr;
    }
    get url() {
        return `http://127.0.0.1:${BALANCER_PORT}/`;
    }
    // Rooms and connections at this moment.
    async status() {
        return (await fetch(`http://127.0.0.1:${API_PORT}/admin/status`, { headers: { internal_key_secret: "bench" } })).json();
    }
    stopRelay() {
        this.relay.kill();
    }
    close() {
        for (const child of this.children) child.kill();
    }
}

export { build };
