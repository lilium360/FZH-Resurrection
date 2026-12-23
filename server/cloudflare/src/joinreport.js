import { unixSeconds } from "./clock.js";
import { RETENTION_DAYS, statsDays } from "./sessionlog.js";

// How each join went as the joining player's emulator saw it: whether the game connection to the
// host held, who closed it, how long it took and over which route. JoinLog counts the same joins
// from the server's side, which cannot see the game connection. One row per join, with no name and
// no address in it, kept RETENTION_DAYS.

const DAY = 86400;
const PRUNE_INTERVAL = 3600;
const MAX_MS = 24 * 3600 * 1000;
export const MAX_REPORTS_PER_SESSION = 200;

const RESULTS = ["ok", "failed", "left", "unanswered", "no_connection", "refused"];
const CLOSED_BY = ["us", "peer", "nobody"];
const ROUTES = ["", "direct", "relay", "hosted"];
const NATS = ["same", "varies", "unknown"];
const CAUSE = /^[a-z0-9_]{0,24}$/;

const SCHEMA = [
    `CREATE TABLE IF NOT EXISTS join_report(
        at           INTEGER NOT NULL,
        result       TEXT    NOT NULL,
        closed_by    TEXT    NOT NULL,
        cause        TEXT    NOT NULL,
        route        TEXT    NOT NULL,
        nat          TEXT    NOT NULL,
        room_ms      INTEGER NOT NULL,
        connected_ms INTEGER NOT NULL,
        lasted_ms    INTEGER NOT NULL,
        connections  INTEGER NOT NULL,
        message      INTEGER NOT NULL)`,
    "CREATE INDEX IF NOT EXISTS join_report_at ON join_report(at)",
];

export const validJoinReport = (r) =>
    RESULTS.includes(r.result) && CLOSED_BY.includes(r.closedBy) && CAUSE.test(r.cause) && ROUTES.includes(r.route) && NATS.includes(r.nat);

export class JoinReports {
    constructor(storage) {
        this.sql = storage.sql;
        for (const s of SCHEMA) this.sql.exec(s);
        this.prunedAt = 0;
    }

    // `r` passed validJoinReport.
    record(r, now = unixSeconds()) {
        if (now - this.prunedAt >= PRUNE_INTERVAL) {
            this.sql.exec("DELETE FROM join_report WHERE at < ?", now - RETENTION_DAYS * DAY);
            this.prunedAt = now;
        }
        const ms = (v) => Math.min(v, MAX_MS);
        this.sql.exec(
            `INSERT INTO join_report(at, result, closed_by, cause, route, nat, room_ms, connected_ms, lasted_ms, connections, message)
             VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
            now,
            r.result,
            r.closedBy,
            r.cause,
            r.route,
            r.nat,
            ms(r.roomMs),
            ms(r.connectedMs),
            ms(r.lastedMs),
            Math.min(r.connections, 1000),
            r.message ? 1 : 0,
        );
    }

    // Per UTC day, newest first, every day of the range listed.
    stats(days, now = unixSeconds()) {
        const n = statsDays(days);
        const today = Math.floor(now / DAY);
        const rows = this.sql
            .exec(
                `SELECT at / ${DAY} AS day, ${RESULTS.map((r) => `SUM(result = '${r}') AS ${r}`).join(", ")},
                        SUM(result = 'failed' AND closed_by = 'peer') AS closed_by_host,
                        SUM(result = 'failed' AND closed_by = 'us') AS closed_by_guest,
                        SUM(route = 'relay') AS relayed, SUM(route = 'hosted') AS hosted, SUM(nat = 'varies') AS nat_varies,
                        AVG(CASE WHEN result = 'ok' THEN connected_ms END) AS connected_ms
                 FROM join_report WHERE at >= ? GROUP BY day`,
                (today - n + 1) * DAY,
            )
            .toArray();
        const byDay = new Map(rows.map((r) => [r.day, r]));
        return Array.from({ length: n }, (_, i) => {
            const r = byDay.get(today - i);
            return {
                day: new Date((today - i) * DAY * 1000).toISOString().slice(0, 10),
                held: r?.ok ?? 0,
                failed: r?.failed ?? 0,
                closedByHost: r?.closed_by_host ?? 0,
                closedByGuest: r?.closed_by_guest ?? 0,
                unanswered: r?.unanswered ?? 0,
                left: r?.left ?? 0,
                noConnection: r?.no_connection ?? 0,
                refused: r?.refused ?? 0,
                relayed: r?.relayed ?? 0,
                hosted: r?.hosted ?? 0,
                natVaries: r?.nat_varies ?? 0,
                averageConnectMs: r?.connected_ms == null ? null : Math.round(r.connected_ms),
            };
        });
    }
}
