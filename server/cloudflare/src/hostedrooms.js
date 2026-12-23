import { unixSeconds } from "./clock.js";

// Rooms on a hosted relay (PurrNet's PurrRelay, https://github.com/PurrNet/PurrRelay) for two players
// that nothing else brings together: both behind routers that nobody finds, and no other player online
// who could relay for them. The server opens a room for the two and gives each their secret for it; the
// players' emulators do the rest (the emulator's p2p_room.h).
//
// The relay is lent by its makers to registered projects "under fair use": a room is opened only for two
// players whose emulators found no other way, and there are limits for a pair, a player and everybody.
// They are kept in storage, because the object sleeps when little happens.
// The project's public key stays here, so that it can be changed without a new launcher.

export const HOSTED_RELAY_URL = "https://purrtransport.purrservers.com/";

const LIST_SECONDS = 600;
const REUSE_SECONDS = 20; // the other of the two asks a moment later, and gets the same room
const HOUR = 3600;
// Rooms in an hour. Two friends need one for every lobby they enter, and may start the game again in between.
export const LIMITS = Object.freeze({ all: 600, player: 60, pair: 20 });
// One after another is a problem that rooms do not solve.
export const PAIR_BURST = Object.freeze({ rooms: 4, seconds: 120 });
const PAUSE_SECONDS = 600; // after the relay refused because the project is over its limits
const FAILED_SECONDS = 15; // after it did not answer as it should
const ANSWER_MS = 5000;

const SCHEMA = [
    "CREATE TABLE IF NOT EXISTS hosted_room(at INTEGER NOT NULL, low INTEGER NOT NULL, high INTEGER NOT NULL)",
    "CREATE INDEX IF NOT EXISTS hosted_room_at ON hosted_room(at)",
    "CREATE TABLE IF NOT EXISTS hosted_pause(id INTEGER PRIMARY KEY CHECK(id = 1), until INTEGER NOT NULL)",
];

// Where the relay's regions are, latitude and longitude. One that is not here is used last.
const REGIONS = {
    australia: [-34, 151],
    brazil: [-24, -47],
    "ca-us": [37, -122],
    china: [1, 104], // its server is in Singapore
    france: [49, 2],
    germany: [50, 9],
    "hong-kong": [22, 114],
    india: [19, 73],
    japan: [36, 140],
    korea: [37, 127],
    "nj-us": [41, -74],
    "south-africa": [-26, 28],
};

const radians = (degrees) => (degrees * Math.PI) / 180;
export function distance([lat1, lon1], [lat2, lon2]) {
    const h = Math.sin(radians(lat2 - lat1) / 2) ** 2 + Math.cos(radians(lat1)) * Math.cos(radians(lat2)) * Math.sin(radians(lon2 - lon1) / 2) ** 2;
    return 2 * 6371 * Math.asin(Math.sqrt(Math.min(1, h)));
}
// The regions in the order to try: what goes from one player to the other goes through them.
export function regionsFor(names, places) {
    const known = places.filter(Array.isArray);
    const way = (name) => (REGIONS[name] ? known.reduce((sum, place) => sum + distance(place, REGIONS[name]), 0) : Infinity);
    return [...names].sort((a, b) => way(a) - way(b) || (a < b ? -1 : 1));
}

export class HostedRooms {
    constructor(storage, { url, key }) {
        this.sql = storage.sql;
        for (const s of SCHEMA) this.sql.exec(s);
        this.url = (url || HOSTED_RELAY_URL).replace(/\/?$/, "/");
        this.key = key ?? "";
        this.fetch = (...args) => fetch(...args);
        this.pairs = new Map(); // "low-high" -> { at, room } or { at, opening }
        this.regions = { at: 0, names: [] };
    }
    get available() {
        return this.key !== "" && unixSeconds() >= (this.sql.exec("SELECT until FROM hosted_pause").toArray()[0]?.until ?? 0);
    }
    pause(seconds) {
        this.sql.exec("INSERT INTO hosted_pause(id, until) VALUES(1, ?) ON CONFLICT(id) DO UPDATE SET until=MAX(until, excluded.until)", unixSeconds() + seconds);
    }
    // Whether the limits leave a room for the two.
    mayOpen(low, high, now) {
        const count = (seconds, where, ...values) => this.sql.exec(`SELECT COUNT(*) AS n FROM hosted_room WHERE at > ? ${where}`, now - seconds, ...values).one().n;
        const pair = (seconds) => count(seconds, "AND low = ? AND high = ?", low, high);
        if (pair(HOUR) >= LIMITS.pair || pair(PAIR_BURST.seconds) >= PAIR_BURST.rooms) return false;
        for (const id of [low, high]) if (count(HOUR, "AND (low = ? OR high = ?)", id, id) >= LIMITS.player) return false;
        return count(HOUR, "") < LIMITS.all;
    }

    // The room of the two, { relay, port, name, secrets: [host's, client's] }, or null. `last`: the room
    // that the one who asks was in and lost.
    async open(a, b, last, places) {
        const now = unixSeconds();
        for (const [id, pair] of this.pairs) if (now - pair.at > REUSE_SECONDS) this.pairs.delete(id);
        const [low, high] = [Math.min(a, b), Math.max(a, b)];
        const id = `${low}-${high}`;
        const known = this.pairs.get(id);
        if (known?.opening) return known.opening;
        if (known && known.room.name !== last) return known.room;
        if (!this.mayOpen(low, high, now)) {
            console.warn("hosted relay: no more rooms for these players for now");
            return null;
        }
        const opening = this.allocate(places).catch((e) => {
            console.warn(`hosted relay: ${e.message}`);
            this.pause(FAILED_SECONDS);
            return null;
        });
        this.pairs.set(id, { at: now, opening });
        const room = await opening;
        if (!room) {
            this.pairs.delete(id);
            return null;
        }
        this.pairs.set(id, { at: now, room });
        this.sql.exec("DELETE FROM hosted_room WHERE at <= ?", now - HOUR);
        this.sql.exec("INSERT INTO hosted_room(at, low, high) VALUES(?, ?, ?)", now, low, high);
        return room;
    }

    async call(path, headers = {}) {
        const response = await this.fetch(this.url + path, { headers: { Accept: "application/json", project_key: this.key, ...headers }, signal: AbortSignal.timeout(ANSWER_MS) });
        const text = await response.text();
        if (!response.ok) {
            if (/players_exceeded|traffic_exceeded/.test(text)) this.pause(PAUSE_SECONDS);
            throw new Error(`${path.split("?")[0]} answered ${response.status}: ${text.slice(0, 160)}`);
        }
        return JSON.parse(text);
    }

    async allocate(places) {
        const now = unixSeconds();
        if (now - this.regions.at > LIST_SECONDS || this.regions.names.length === 0) {
            const { servers } = await this.call("servers");
            this.regions = { at: now, names: [...new Set((servers ?? []).map((s) => s.region))] };
        }
        // Everybody can list the rooms, so the name says nothing.
        const asked = `fzh-${Array.from(crypto.getRandomValues(new Uint8Array(12)), (n) => n.toString(16).padStart(2, "0")).join("")}`;
        const [first, second] = regionsFor(this.regions.names, places);
        if (!first) throw new Error("it has no regions");
        const host = await this.call("allocate_ws", { region: first, name: asked }).catch((e) => {
            if (!second || !this.available) throw e;
            return this.call("allocate_ws", { region: second, name: asked });
        });
        const client = await this.call("join", { name: asked });
        const room = { relay: client.host, port: client.udpPortV2, name: client.roomName || host.roomName || asked, secrets: [host.secret, client.secret] };
        if (!room.relay || !(room.port > 0) || !room.secrets.every(Boolean)) throw new Error("its answer is not what it was");
        return room;
    }
}
