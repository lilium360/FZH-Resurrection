import { constantTimeEqual, randomAlphanumeric } from "./password.js";
import { ClientFeature, Command, Notification } from "./protocol.js";
import { getSession } from "./session.js";

// The players' connections: the open ones, and those that dropped a moment ago. A player whose
// connection drops keeps its rooms, its presence and its game sessions for AWAY_SECONDS, and
// nobody is told: its client comes back with the token it got when it signed in and goes on from
// there. Only the clients that can do so (ClientFeature.Resume) get a token; for the others a
// dropped connection ends the session at once.
// The sessions are kept in SQLite as well: a deploy or a restart of the object drops every
// connection together with its attachment.

export const AWAY_SECONDS = 45;
// Such a client sends PING every 10 seconds. The runtime answers without waking the object and
// remembers when; one silent for this long is gone, whatever the network says.
export const SILENT_SECONDS = 35;
const CHECK_SECONDS = 20;
// The launcher cannot come back, but while its dead connection counts as open its account is taken
// and a sign-in from another address refused (a VPN switched on): the network may need more than an
// hour to notice. It is asked for a PING this often (ClientFeature.Pings).
export const LAUNCHER_PING_SECONDS = 30;
export const LAUNCHER_SILENT_SECONDS = 90;
const LAUNCHER_CHECK_SECONDS = 30;
export const PING = "ping";
export const PONG = "pong";

const TOKEN_LENGTH = 32;
// How long a notification can be sent again. A client notices a dead connection within 25 seconds
// and may then be away for AWAY_SECONDS.
const KEPT_PACKET_SECONDS = 120;
const MAX_KEPT_PACKETS = 500;
const MAX_KEPT_BYTES = 1 << 20;
// How far back, in packet ids, the reply to a request is kept.
const KEPT_REPLY_IDS = 64;

const SCHEMA = [
    // away_until is in Unix milliseconds, 0 while the connection is open.
    `CREATE TABLE IF NOT EXISTS kept_session(
        user_id    INTEGER PRIMARY KEY,
        token      TEXT    NOT NULL,
        session    TEXT    NOT NULL,
        away_until INTEGER NOT NULL)`,
    // seq is made of the time (see number), so it also says how old the packet is.
    `CREATE TABLE IF NOT EXISTS kept_packet(
        seq     INTEGER PRIMARY KEY,
        user_id INTEGER NOT NULL,
        packet  BLOB    NOT NULL)`,
    `CREATE TABLE IF NOT EXISTS kept_reply(
        user_id   INTEGER NOT NULL,
        command   INTEGER NOT NULL,
        packet_id INTEGER NOT NULL,
        error     INTEGER NOT NULL,
        body      BLOB,
        PRIMARY KEY(user_id, packet_id)) WITHOUT ROWID`,
];

// A client that comes back sends again the requests it had no reply to. These must not be carried
// out twice, so the replies to the latest ones are kept.
const ONCE = new Set([
    Command.RecordScore,
    Command.CreateRoom,
    Command.JoinRoom,
    Command.LeaveRoom,
    Command.KickoutRoomMember,
    Command.SendRoomMessage,
    Command.TusAddAndGetVariable,
    Command.TusTryAndSetVariable,
    Command.ReportJoin,
]);

// Nothing is lost with these: the rooms are sent whole to a player that comes back
// (LoginReply.rooms), with the addresses of its members. A room on the hosted relay is asked for again.
const NOT_KEPT = new Set([Notification.RoomEvent, Notification.PeerAddress, Notification.RelayClient, Notification.HostedRoom]);

const encoder = new TextEncoder();
const canResume = (session) => ((session.features ?? 0) & ClientFeature.Resume) !== 0;
export const pings = (session) => !canResume(session) && ((session.features ?? 0) & ClientFeature.Pings) !== 0;

// Left out of the kept copy: it changes at every relay list and is worth nothing a minute later.
const keptCopy = (session) => JSON.stringify({ ...session, relayConfirmedAt: 0 });

// Stands in for the socket of a player that is away, with the methods the rest of the server uses.
class AwayConnection {
    constructor(connections, session, until, packets = 0, bytes = 0) {
        this.connections = connections;
        this.session = session;
        this.until = until;
        this.packets = packets;
        this.bytes = bytes;
    }

    deserializeAttachment() {
        return structuredClone(this.session);
    }

    serializeAttachment(session) {
        this.session = session;
        this.connections.save(session);
    }

    // Connections.keep has it already.
    send() {}

    // Too much was sent meanwhile for the client to pick up where it left.
    get lost() {
        return this.packets > MAX_KEPT_PACKETS || this.bytes > MAX_KEPT_BYTES;
    }

    close() {}
}

export class Connections {
    constructor(ctx, now = Date.now()) {
        this.ctx = ctx;
        this.sql = ctx.storage.sql;
        this.awayMs = AWAY_SECONDS * 1000;
        this.away = new Map();
        this.saved = new Map();
        this.alarmAt = null;
        for (const s of SCHEMA) this.sql.exec(s);
        this.lastSeq = this.sql.exec("SELECT MAX(seq) AS seq FROM kept_packet").one().seq ?? 0;
        ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair(PING, PONG));

        const open = new Set(ctx.getWebSockets().map((ws) => getSession(ws).userId));
        for (const row of this.sql.exec("SELECT user_id, session, away_until FROM kept_session").toArray()) {
            if (open.has(row.user_id)) continue;
            const kept = this.sql
                .exec("SELECT COUNT(*) AS packets, SUM(LENGTH(packet)) AS bytes FROM kept_packet WHERE user_id=?", row.user_id)
                .one();
            const until = row.away_until || now + this.awayMs;
            if (!row.away_until) this.sql.exec("UPDATE kept_session SET away_until=? WHERE user_id=?", until, row.user_id);
            this.away.set(row.user_id, new AwayConnection(this, JSON.parse(row.session), until, kept.packets, kept.bytes ?? 0));
        }
        if (this.away.size > 0) this.schedule(now);
    }

    // Named after the method of the object's state it stands in for: the players that are away are
    // still signed in for everybody else.
    getWebSockets() {
        return [...this.ctx.getWebSockets(), ...this.away.values()];
    }

    isAway(ws) {
        return ws instanceof AwayConnection;
    }

    // A session just signed in: its token, or "" for a client that cannot come back.
    start(session) {
        this.forget(session.userId);
        if (!canResume(session)) {
            if (pings(session)) this.schedule();
            return "";
        }
        const token = randomAlphanumeric(TOKEN_LENGTH);
        const copy = keptCopy(session);
        this.sql.exec("INSERT INTO kept_session(user_id, token, session, away_until) VALUES(?, ?, ?, 0)", session.userId, token, copy);
        this.saved.set(session.userId, copy);
        this.schedule();
        return token;
    }

    // Writes the kept copy only when the session changed.
    save(session) {
        if (!session.authenticated || !canResume(session)) return;
        const copy = keptCopy(session);
        if (this.saved.get(session.userId) === copy) return;
        this.sql.exec("UPDATE kept_session SET session=? WHERE user_id=? AND session<>?", copy, session.userId, copy);
        this.saved.set(session.userId, copy);
    }

    // The connection of `session` dropped. False when the player cannot come back.
    leave(session, now = Date.now()) {
        if (!canResume(session)) return false;
        this.save(session);
        const until = now + this.awayMs;
        const { rowsWritten } = this.sql.exec("UPDATE kept_session SET away_until=? WHERE user_id=?", until, session.userId);
        if (rowsWritten === 0) return false;
        this.away.set(session.userId, new AwayConnection(this, session, until));
        this.schedule(now);
        return true;
    }

    // Whether `token` is the one given to the session `userId` has, open or away.
    knows(userId, token) {
        const row = this.sql.exec("SELECT token FROM kept_session WHERE user_id=?", userId).toArray()[0];
        if (!row || this.away.get(userId)?.lost) return false;
        return constantTimeEqual(encoder.encode(row.token), encoder.encode(token));
    }

    // The player is connected again, having received the notifications up to number `last`: those
    // after it, oldest first. They stay for the case that this connection drops as well.
    comeBack(userId, last) {
        this.away.delete(userId);
        this.sql.exec("UPDATE kept_session SET away_until=0 WHERE user_id=? AND away_until<>0", userId);
        this.schedule();
        return this.sql
            .exec("SELECT packet FROM kept_packet WHERE user_id=? AND seq>? ORDER BY seq", userId, last)
            .toArray()
            .map((r) => new Uint8Array(r.packet));
    }

    // The session is over.
    forget(userId) {
        this.away.delete(userId);
        this.saved.delete(userId);
        for (const table of ["kept_session", "kept_packet", "kept_reply"]) {
            this.sql.exec(`DELETE FROM ${table} WHERE user_id=?`, userId);
        }
    }

    // Growing also across restarts: from the last one kept, and from the clock when none is.
    number(now) {
        this.lastSeq = Math.max(this.lastSeq + 1, now * 1000);
        return this.lastSeq;
    }

    // A notification about to go to `ws`. For a client that can resume it gets a number and is kept:
    // a connection that is dead takes packets too, until somebody notices. Returns what to send.
    keep(ws, packet, now = Date.now()) {
        const session = getSession(ws);
        if (!session.authenticated || !canResume(session)) return packet;
        if (NOT_KEPT.has(new DataView(packet.buffer, packet.byteOffset).getUint16(1, true))) return packet;
        if (this.isAway(ws)) {
            if (ws.lost) return packet;
            ws.packets += 1;
            ws.bytes += packet.length;
            if (ws.lost) this.schedule(now);
        }
        const seq = this.number(now);
        const numbered = packet.slice();
        new DataView(numbered.buffer).setBigUint64(7, BigInt(seq), true);
        this.sql.exec("INSERT INTO kept_packet(seq, user_id, packet) VALUES(?, ?, ?)", seq, session.userId, numbered);
        this.sql.exec("DELETE FROM kept_packet WHERE seq<?", (now - KEPT_PACKET_SECONDS * 1000) * 1000);
        return numbered;
    }

    // The reply already given to this very request, or null.
    replyTo(session, command, packetId) {
        if (!session.authenticated || !ONCE.has(command) || !canResume(session)) return null;
        const row = this.sql
            .exec("SELECT error, body FROM kept_reply WHERE user_id=? AND packet_id=? AND command=?", session.userId, Number(packetId), command)
            .toArray()[0];
        return row ? { error: row.error, body: row.body && new Uint8Array(row.body), close: false } : null;
    }

    keepReply(session, command, packetId, { error, body }) {
        if (!session.authenticated || !ONCE.has(command) || !canResume(session)) return;
        this.sql.exec(
            "INSERT OR REPLACE INTO kept_reply(user_id, command, packet_id, error, body) VALUES(?, ?, ?, ?, ?)",
            session.userId,
            command,
            Number(packetId),
            error,
            body ?? null,
        );
        this.sql.exec("DELETE FROM kept_reply WHERE user_id=? AND packet_id<?", session.userId, Number(packetId) - KEPT_REPLY_IDS);
    }

    // The players that have been away for too long.
    expired(now = Date.now()) {
        return [...this.away.values()].filter((c) => c.until <= now || c.lost);
    }

    // The open connections of the clients that should have sent a ping and did not.
    silent(now = Date.now()) {
        return this.ctx.getWebSockets().filter((ws) => {
            const s = getSession(ws);
            const allowed = canResume(s) ? SILENT_SECONDS : pings(s) ? LAUNCHER_SILENT_SECONDS : 0;
            if (!s.authenticated || allowed === 0) return false;
            const heard = Math.max((s.connected ?? 0) * 1000, this.ctx.getWebSocketAutoResponseTimestamp(ws)?.getTime() ?? 0);
            return now - heard > allowed * 1000;
        });
    }

    // Sets the object's alarm for the next thing to check, unless one comes sooner.
    schedule(now = Date.now()) {
        const times = [...this.away.values()].map((c) => (c.lost ? now : c.until));
        const open = this.ctx.getWebSockets().map(getSession);
        if (open.some(canResume)) times.push(now + CHECK_SECONDS * 1000);
        else if (open.some(pings)) times.push(now + LAUNCHER_CHECK_SECONDS * 1000);
        if (times.length === 0) return;
        const at = Math.max(now, Math.min(...times));
        this.ctx.waitUntil(
            (async () => {
                this.alarmAt ??= await this.ctx.storage.getAlarm();
                if (this.alarmAt !== null && this.alarmAt > now && this.alarmAt <= at) return;
                this.alarmAt = at;
                await this.ctx.storage.setAlarm(at);
            })(),
        );
    }
}
