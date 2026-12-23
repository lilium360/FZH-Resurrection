import { DurableObject } from "cloudflare:workers";
import { AuthCodeStore } from "./authcodes.js";
import { dispatcher } from "./commands/index.js";
import { cleanupMatchingOnDisconnect, roomNow } from "./commands/matching.js";
import { rejection, tooOld } from "./clientversion.js";
import { Connections } from "./connections.js";
import { Database } from "./database.js";
import { FlagStore } from "./flags.js";
import { HostedRooms } from "./hostedrooms.js";
import { FramingError, buildReply, buildServerInfo, parsePacket } from "./framing.js";
import { PayloadReader } from "./payload.js";
import { onSessionOffline } from "./presence.js";
import { notifySelf } from "./notify.js";
import { ErrorType, Notification, PacketType } from "./protocol.js";
import { JoinReports } from "./joinreport.js";
import { MatchingStore } from "./matching/store.js";
import { ScoreStore } from "./scores.js";
import { getSession, setSession, signOut, signedOutSession } from "./session.js";
import { SessionLog } from "./sessionlog.js";
import { TrophyStore } from "./trophies.js";
import { TssStore } from "./tss.js";
import { TusStore } from "./tus.js";
import { worldsConfig } from "./worlds.js";
import { backendConfig } from "./http/backend/config.js";
import { Limiter } from "./http/backend/limiter.js";
import { RequestLog } from "./http/backend/requestlog.js";
import { BackendStore } from "./http/backend/store.js";
import { handleHttp } from "./http/index.js";
import { PresenceStore } from "./http/webapi/presencestore.js";
import { purgeUserFromSessions } from "./http/webapi/sessions.js";
import { SessionStore } from "./http/webapi/sessionstore.js";
import { ShaderStore } from "./shaders/store.js";

const CLOSE_NORMAL = 1000;
const CLOSE_GOING_AWAY = 1001;
const CLOSE_PROTOCOL_ERROR = 1002;
const CLOSE_UNSUPPORTED_DATA = 1003;
const CLOSE_POLICY_VIOLATION = 1008;
// Latitude and longitude, whole degrees (index.js), or null.
function placeOf(request) {
    const place = (request.headers.get("X-Player-Place") ?? "").split(",").map(Number);
    return place.length === 2 && place.every(Number.isFinite) ? place : null;
}

// The ends of a connection after which the player may come back.
const DROPPED = new Set(["close", "error", "silent"]);

export class Hub extends DurableObject {
    constructor(ctx, env) {
        super(ctx, env);
        this.db = new Database(ctx.storage);
        this.connections = new Connections(ctx);
        this.matching = new MatchingStore(ctx, this.connections);
        this.scores = new ScoreStore(ctx.storage);
        this.tus = new TusStore(ctx.storage);
        this.tss = new TssStore(ctx.storage);
        this.trophies = new TrophyStore(ctx.storage);
        this.authCodes = new AuthCodeStore(ctx.storage);
        this.worlds = worldsConfig;
        this.presence = new PresenceStore(ctx.storage);
        this.sessions = new SessionStore(ctx.storage);
        this.backendConfig = backendConfig(env);
        this.backend = new BackendStore(ctx.storage);
        this.limiter = new Limiter(ctx.storage);
        this.sessionLog = new SessionLog(ctx.storage);
        this.joinReports = new JoinReports(ctx.storage);
        this.flags = new FlagStore(ctx.storage);
        this.requestLog = new RequestLog(ctx.storage, this.backendConfig.requestLogEntries);
        this.hostedRooms = new HostedRooms(ctx.storage, { url: env.HOSTED_RELAY_URL, key: env.HOSTED_RELAY_KEY });
        this.shaders = new ShaderStore(ctx.storage, env.SHADER_LIST_KEY ?? "");
        // TrophiesEnabled is on in the shadnet.cfg we run.
        this.config = {
            registrationSecretKey: env.REGISTRATION_SECRET_KEY ?? "",
            trophiesEnabled: env.TROPHIES_ENABLED !== "false",
        };
        // userId -> title id of the last login that named one (shadNet's lastLoginTitleId).
        this.lastLoginTitleId = new Map();
        // The socket whose request is being handled, and the notifications held for it until
        // its reply has gone out (see notify.js).
        this.replyingTo = null;
        this.afterReply = [];
        this.notifyDelayMs = Math.max(0, Number.parseInt(env.TEST_NOTIFY_DELAY_MS ?? "", 10) || 0);
    }

    async fetch(request) {
        if (request.headers.get("Upgrade")?.toLowerCase() !== "websocket") {
            return handleHttp(this, request);
        }
        const [client, server] = Object.values(new WebSocketPair());
        this.ctx.acceptWebSocket(server);
        // Stands in for shadNet's TCP peer address as the signaling address fallback.
        setSession(server, signedOutSession(request.headers.get("CF-Connecting-IP") ?? "", placeOf(request)));
        server.send(buildServerInfo());
        return new Response(null, { status: 101, webSocket: client });
    }

    webSocketMessage(ws, message) {
        if (typeof message === "string") {
            this.closeSocket(ws, CLOSE_UNSUPPORTED_DATA, "binary messages only");
            return;
        }
        let packet;
        try {
            packet = parsePacket(message);
        } catch (e) {
            if (!(e instanceof FramingError)) throw e;
            this.closeSocket(ws, CLOSE_PROTOCOL_ERROR, e.message);
            return;
        }
        // Only requests come from clients; shadNet drops the connection without a reply.
        if (packet.type !== PacketType.Request) {
            this.closeSocket(ws, CLOSE_PROTOCOL_ERROR, "unexpected packet type");
            return;
        }

        const session = getSession(ws);
        let result = this.connections.replyTo(session, packet.command, packet.packetId);
        if (result) {
            result = roomNow(this, session, packet.command, result);
        } else {
            this.replyingTo = ws;
            try {
                result = dispatcher.dispatch(packet.command, {
                    hub: this,
                    ws,
                    session,
                    reader: new PayloadReader(packet.payload),
                });
                this.connections.save(getSession(ws));
                this.connections.keepReply(session, packet.command, packet.packetId, result);
            } catch (e) {
                console.error(`command ${packet.command} failed:`, e);
                result = { error: ErrorType.DbFail, body: null, close: false };
            } finally {
                this.replyingTo = null;
            }
        }

        ws.send(buildReply(packet.command, packet.packetId, result.error, result.body));
        for (const notification of this.afterReply.splice(0)) {
            ws.send(notification);
        }
        if (result.error === ErrorType.Malformed) {
            this.closeSocket(ws, CLOSE_POLICY_VIOLATION, "malformed command");
        } else if (result.close) {
            this.closeSocket(ws, CLOSE_NORMAL, "closed by server");
        }
    }

    // Counts only, for the Status entrypoint: names and ids never leave the object.
    statusSummary() {
        const users = new Set();
        let sessions = 0;
        for (const ws of this.connections.getWebSockets()) {
            const s = getSession(ws);
            if (s.authenticated) {
                users.add(s.userId);
                sessions += 1;
            }
        }
        this.matching.load();
        return { playersOnline: users.size, sessions, rooms: this.matching.rooms.size, at: new Date().toISOString() };
    }

    sessionStats(days) {
        return this.sessionLog.stats(days);
    }

    matchStats(days) {
        return this.matching.log.stats(days);
    }

    featureFlags() {
        return { ...this.flags.all() };
    }

    joinStats(days) {
        return this.matching.joins.stats(days);
    }

    joinReportStats(days) {
        return this.joinReports.stats(days);
    }

    // A failure to log never stops a session from ending.
    logSessionEnd(session, reason) {
        try {
            this.sessionLog.record(session, reason);
        } catch (e) {
            console.error("session log failed:", e);
        }
    }

    webSocketClose(ws, code, reason) {
        this.endSession(ws, "close");
        // The goodbye is answered, or the connection stays half open for as long as the client leaves it.
        try {
            // 1005 and 1006 stand for no code at all and cannot be sent.
            ws.close(code === 1005 || code === 1006 ? CLOSE_NORMAL : code, reason);
        } catch {
            // It is gone already.
        }
    }

    webSocketError(ws) {
        this.endSession(ws, "error");
    }

    // A connection is over. A player that may come back is only marked as away, and nobody is told;
    // for the others it is ClientSession::CleanupOnDisconnect: the room first, then friends. Safe
    // to call more than once per socket.
    endSession(ws, reason) {
        const session = getSession(ws);
        if (!session.authenticated) return;
        if (DROPPED.has(reason) && this.connections.leave(session)) {
            signOut(ws);
            return;
        }
        this.logSessionEnd(session, reason);
        this.connections.forget(session.userId);
        purgeUserFromSessions(this, session.userId);
        this.presence.clear(session.userId);
        if (!this.connections.isAway(ws)) signOut(ws);
        cleanupMatchingOnDisconnect(this, session);
        onSessionOffline(this, session);
    }

    // The minimum version went up: the launchers below it are told now, not at their next sign-in,
    // which may only come with the game. Who is playing goes on until the game is closed.
    turnAwayOldLaunchers() {
        const { minVersion } = this.flags.all();
        for (const ws of this.ctx.getWebSockets()) {
            const s = getSession(ws);
            if (!s.authenticated || s.titleId !== "" || !tooOld(s.version ?? "", minVersion)) continue;
            notifySelf(ws, Notification.ClientRejected, rejection(s.version ?? "", minVersion));
            this.closeSocket(ws, CLOSE_NORMAL, "update required");
        }
    }

    // Ends the sessions of the players that did not come back, and drops the connections of the
    // clients that went silent.
    alarm() {
        const now = Date.now();
        this.connections.alarmAt = null;
        for (const away of this.connections.expired(now)) this.endSession(away, "away");
        for (const ws of this.connections.silent(now)) this.closeSocket(ws, CLOSE_GOING_AWAY, "no sign of life", "silent");
        this.connections.schedule(now);
    }

    closeSocket(ws, code, reason, logged = "server") {
        this.endSession(ws, logged);
        try {
            ws.close(code, reason);
        } catch {
            // Already closed by the peer.
        }
    }
}
