import { unixSeconds } from "./clock.js";

// One row per signed-in session when it ends, kept RETENTION_DAYS. Times are Unix seconds;
// title_id is "" for a session that never named a game (the launcher).

export const RETENTION_DAYS = 90;
const DAY = 86400;
const PRUNE_INTERVAL = 3600;

const SCHEMA = [
    `CREATE TABLE IF NOT EXISTS session_log(
        user_id  INTEGER NOT NULL,
        started  INTEGER NOT NULL,
        ended    INTEGER NOT NULL,
        seconds  INTEGER NOT NULL,
        title_id TEXT    NOT NULL,
        reason   TEXT    NOT NULL)`,
    "CREATE INDEX IF NOT EXISTS session_log_ended ON session_log(ended)",
];

const minutes = (seconds) => Math.round(seconds / 6) / 10;

export const statsDays = (days) => {
    const n = Math.trunc(Number(days));
    return Number.isFinite(n) ? Math.min(RETENTION_DAYS, Math.max(1, n)) : 7;
};

export class SessionLog {
    constructor(storage) {
        this.sql = storage.sql;
        for (const s of SCHEMA) this.sql.exec(s);
        // In memory only: after an eviction the first write prunes again, which is cheap.
        this.prunedAt = 0;
    }

    // `session` is a signed-in session state; one signed in before `started` existed is skipped.
    record(session, reason, now = unixSeconds()) {
        if (!session.authenticated || typeof session.started !== "number") return;
        if (now - this.prunedAt >= PRUNE_INTERVAL) {
            this.sql.exec("DELETE FROM session_log WHERE ended < ?", now - RETENTION_DAYS * DAY);
            this.prunedAt = now;
        }
        this.sql.exec(
            "INSERT INTO session_log(user_id, started, ended, seconds, title_id, reason) VALUES(?, ?, ?, ?, ?, ?)",
            session.userId,
            session.started,
            now,
            Math.max(0, now - session.started),
            session.titleId ?? "",
            reason,
        );
    }

    // Per UTC day of the session's end, newest first, every day of the range listed.
    stats(days, now = unixSeconds()) {
        const n = statsDays(days);
        const today = Math.floor(now / DAY);
        const rows = this.sql
            .exec(
                `SELECT ended / ${DAY} AS day, COUNT(*) AS sessions, COUNT(DISTINCT user_id) AS players,
                        SUM(title_id <> '') AS games, SUM(seconds) AS total, MAX(seconds) AS longest
                 FROM session_log WHERE ended >= ? GROUP BY day`,
                (today - n + 1) * DAY,
            )
            .toArray();
        const byDay = new Map(rows.map((r) => [r.day, r]));
        return Array.from({ length: n }, (_, i) => {
            const r = byDay.get(today - i);
            return {
                day: new Date((today - i) * DAY * 1000).toISOString().slice(0, 10),
                sessions: r?.sessions ?? 0,
                gameSessions: r?.games ?? 0,
                players: r?.players ?? 0,
                totalMinutes: minutes(r?.total ?? 0),
                averageMinutes: r ? minutes(r.total / r.sessions) : 0,
                longestMinutes: minutes(r?.longest ?? 0),
            };
        });
    }
}
