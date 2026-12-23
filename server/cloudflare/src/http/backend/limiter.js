// backend.py's Limiter: sliding-window counters per key, here in SQLite so an eviction does not
// clear them. A key's hits are the times of its events in seconds; one row per key.

const SCHEMA = `CREATE TABLE IF NOT EXISTS rate_limit(
    key  TEXT    NOT NULL PRIMARY KEY,
    hits TEXT    NOT NULL,
    last REAL    NOT NULL)`;
const KEEP = 86400;
const PURGE_EVERY = 1000;
const RECENT_KEYS = 5000;
const KEEP_RECENT = 3600;

export class Limiter {
    constructor(storage, clock = () => Date.now() / 1000) {
        this.sql = storage.sql;
        this.clock = clock;
        this.sql.exec(SCHEMA);
        this.writes = 0;
        this.recent = new Map();
    }

    clear() {
        this.recent.clear();
        this.sql.exec("DELETE FROM rate_limit");
    }

    hits(key) {
        const row = this.sql.exec("SELECT hits FROM rate_limit WHERE key=?", key).toArray()[0];
        return row ? JSON.parse(row.hits) : [];
    }

    // Seconds until one more event under key fits `limit` events per `window`; 0 = now. A limit of 0
    // lets nothing through.
    retryAfter(key, limit, window) {
        const now = this.clock();
        const q = this.hits(key).filter((t) => t > now - window);
        if (q.length < limit) return 0;
        return q.length ? Math.trunc(q[0] + window - now) + 1 : window;
    }

    record(...keys) {
        this.recordWithin(KEEP, keys);
    }

    // Older hits than `window` are dropped as the new one is stored.
    recordWithin(window, keys) {
        const now = this.clock();
        for (const key of keys) {
            const hits = this.hits(key).filter((t) => t > now - window);
            hits.push(now);
            this.sql.exec(
                "INSERT INTO rate_limit(key, hits, last) VALUES(?, ?, ?) ON CONFLICT(key) DO UPDATE SET hits=excluded.hits, last=excluded.last",
                key,
                JSON.stringify(hits),
                now,
            );
        }
        this.writes += keys.length;
        if (this.writes >= PURGE_EVERY) {
            this.writes = 0;
            this.sql.exec("DELETE FROM rate_limit WHERE last < ?", now - KEEP);
        }
    }

    // Per-request limits stay in memory: a row written on every request would spend the free
    // plan's daily write quota, and losing these short windows on eviction costs nothing.
    take(key, limit, window) {
        const now = this.clock();
        const hits = (this.recent.get(key) ?? []).filter((t) => t > now - window);
        if (hits.length >= limit) {
            this.recent.set(key, hits);
            return Math.trunc(hits[0] + window - now) + 1;
        }
        hits.push(now);
        this.recent.set(key, hits);
        if (this.recent.size > RECENT_KEYS) {
            for (const [k, v] of this.recent) {
                if (v[v.length - 1] <= now - KEEP_RECENT) this.recent.delete(k);
            }
        }
        return 0;
    }
}
