// Builds PurrRelay (https://github.com/PurrNet/PurrRelay, MIT) from a checkout of its sources, for the
// bench's --hosted: the relay and the balancer that a player's hosted relay is made of, on this PC only.
//
// usage: node tools/bench/purrlay/build.mjs <PurrRelay checkout> <output folder>
//
// Needs the .NET 10 desktop runtime and the C# compiler of Visual Studio or its Build Tools; no SDK and no
// packages (Shim.cs has the little that is used of them). The one change to the sources: they listen
// on 127.0.0.1 instead of on every address, so that Windows Firewall has nothing to ask.

import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));

function newest(folder, test) {
    const found = fs.readdirSync(folder).filter(test).sort((a, b) => a.localeCompare(b, undefined, { numeric: true }));
    if (found.length === 0) throw new Error(`nothing fitting in ${folder}`);
    return path.join(folder, found.at(-1));
}
function compiler() {
    const where = path.join(process.env["ProgramFiles(x86)"], "Microsoft Visual Studio", "Installer", "vswhere.exe");
    const r = spawnSync(where, ["-latest", "-products", "*", "-property", "installationPath"], { encoding: "utf8" });
    const root = r.stdout?.trim();
    if (!root) throw new Error("Visual Studio or its Build Tools are missing");
    return { csc: path.join(root, "MSBuild", "Current", "Bin", "Roslyn", "csc.exe"), json: path.join(root, "MSBuild", "Current", "Bin", "Newtonsoft.Json.dll") };
}
const sources = (folder, skip = []) =>
    fs.readdirSync(folder, { withFileTypes: true }).flatMap((e) => {
        const full = path.join(folder, e.name);
        if (e.isDirectory()) return skip.includes(e.name) ? [] : sources(full, skip);
        return e.name.endsWith(".cs") ? [full] : [];
    });

export function build(checkout, out) {
    const { csc, json } = compiler();
    const runtime = newest(path.join(process.env.ProgramFiles, "dotnet", "shared", "Microsoft.NETCore.App"), (n) => n.startsWith("10."));
    const managed = fs.readdirSync(runtime).filter((f) => /^(System|Microsoft|mscorlib|netstandard|WindowsBase).*\.dll$/.test(f) && !/Native|DiaSymReader/.test(f));
    fs.rmSync(out, { recursive: true, force: true });
    const temp = path.join(out, "patched");
    fs.mkdirSync(temp, { recursive: true });
    const usings = path.join(temp, "Usings.cs");
    fs.writeFileSync(usings, ["System", "System.Collections.Generic", "System.IO", "System.Linq", "System.Net.Http", "System.Threading", "System.Threading.Tasks"].map((n) => `global using global::${n};`).join("\n"));
    // The sources that listen, with the address changed.
    const patched = (file, from, to) => {
        const text = fs.readFileSync(file, "utf8");
        if (!text.includes(from)) throw new Error(`${file} is not as expected: ${from}`);
        const copy = path.join(temp, path.basename(file));
        fs.writeFileSync(copy, text.replace(from, to));
        return copy;
    };
    const compile = (name, files, { exe = false, references = [], folder = out, extra = [] } = {}) => {
        fs.mkdirSync(folder, { recursive: true });
        const target = path.join(folder, `${name}.dll`);
        const response = path.join(temp, `${name}.rsp`);
        const quoted = (s) => `"${s}"`;
        fs.writeFileSync(response, [`/target:${exe ? "exe" : "library"}`, `/out:${quoted(target)}`, "/nostdlib", "/langversion:latest", "/nullable:enable", "/optimize+", "/unsafe", "/nologo", "/warn:0", "/define:NET8_0_OR_GREATER;NET10_0_OR_GREATER;NETCOREAPP;NET;NET5_0_OR_GREATER;NET6_0_OR_GREATER;NET7_0_OR_GREATER;NETSTANDARD2_1_OR_GREATER;NETCOREAPP3_0_OR_GREATER;NETCOREAPP3_1_OR_GREATER",
            ...managed.map((f) => `/reference:${quoted(path.join(runtime, f))}`), ...references.map((f) => `/reference:${quoted(f)}`), ...extra, ...[usings, ...files].map(quoted)].join("\n"));
        const r = spawnSync(csc, ["/noconfig", `@${response}`], { encoding: "utf8" });
        if (r.status !== 0) throw new Error(`${name} does not build:\n${(r.stdout + r.stderr).split("\n").filter((l) => l.includes("error")).slice(0, 12).join("\n")}`);
        return target;
    };
    const lay = path.join(checkout, "PurrLay");
    const relay = path.join(out, "relay");
    const balancer = path.join(out, "balancer");
    const shared = compile("PurrLay.Shared", sources(path.join(lay, "PurrLay.Shared")), { folder: relay });
    compile("PurrLay.UdpV1", [path.join(here, "UdpV1.cs")], { references: [shared], folder: path.join(relay, "plugins", "udp-v1") });
    const udp = sources(path.join(lay, "PurrLay.UdpV2")).filter((f) => path.basename(f) !== "UdpServerV2.cs");
    compile("PurrLay.UdpV2", [...udp, patched(path.join(lay, "PurrLay.UdpV2", "UdpServerV2.cs"), "_server.Start(port)", "_server.Start(IPAddress.Loopback, IPAddress.IPv6Loopback, port)")], { references: [shared], folder: path.join(relay, "plugins", "udp-v2") });
    const main = sources(lay, ["PurrLay.Shared", "PurrLay.UdpV1", "PurrLay.UdpV2", "PurrLay.WebRtcGateway"]).filter((f) => path.basename(f) !== "WebSocketServer.cs");
    compile("PurrLay", [...main, path.join(here, "Shim.cs"), patched(path.join(lay, "SimpleWebTransport", "WebSocketServer.cs"), "TcpListener.Create(port)", "new TcpListener(System.Net.IPAddress.Loopback, port)")], { exe: true, references: [shared, json], folder: relay });
    compile("PurrBalancer", [...sources(path.join(checkout, "PurrBalancer")), path.join(here, "Shim.cs")], { exe: true, references: [json], folder: balancer });
    // Visual Studio's JSON library is the .NET Framework one: part of what it wants is in the desktop runtime.
    for (const [folder, name] of [[relay, "PurrLay"], [balancer, "PurrBalancer"]]) {
        fs.copyFileSync(json, path.join(folder, "Newtonsoft.Json.dll"));
        fs.writeFileSync(path.join(folder, `${name}.runtimeconfig.json`), JSON.stringify({ runtimeOptions: { tfm: "net10.0", framework: { name: "Microsoft.WindowsDesktop.App", version: "10.0.0" } } }));
    }
    fs.rmSync(temp, { recursive: true, force: true });
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    if (process.argv.length !== 4) {
        console.error("usage: node tools/bench/purrlay/build.mjs <PurrRelay checkout> <output folder>");
        process.exit(2);
    }
    build(path.resolve(process.argv[2]), path.resolve(process.argv[3]));
}
