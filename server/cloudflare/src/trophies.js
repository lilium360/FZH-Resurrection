// Database::RecordUserTrophies and ListUserTrophiesForGame. The first unlock of a trophy is kept:
// a later one, or a re-sync, writes nothing.
export class TrophyStore {
    constructor(storage) {
        this.storage = storage;
        this.sql = storage.sql;
    }

    // `trophies` is [[trophyId, earnedAt]], earnedAt in Unix seconds.
    record(userId, comId, trophies) {
        this.storage.transactionSync(() => {
            for (const [trophyId, earnedAt] of trophies) {
                this.sql.exec(
                    "INSERT OR IGNORE INTO user_trophies(user_id, communication_id, trophy_id, earned_at) VALUES(?, ?, ?, ?)",
                    userId,
                    comId,
                    trophyId,
                    earnedAt,
                );
            }
        });
    }

    list(userId, comId) {
        return this.sql
            .exec(
                "SELECT trophy_id, earned_at FROM user_trophies WHERE user_id=? AND communication_id=? ORDER BY trophy_id ASC",
                userId,
                comId,
            )
            .toArray()
            .map((r) => ({ trophyId: r.trophy_id, earnedAt: r.earned_at }));
    }
}

const UNIX_TO_CE_SECONDS = 62135596800n;

// trophy_time.h TrophyUnixSeconds: a client time in seconds, milliseconds, microseconds,
// microseconds since 0001 or nanoseconds, as Unix seconds; 0 or anything else is `now`.
export function trophyUnixSeconds(value, now) {
    if (value === 0n) return now;
    if (value < 100000000000n) return Number(value);
    if (value < 100000000000000n) return Number(value / 1000n);
    if (value < 10000000000000000n) return Number(value / 1000000n);
    if (value >= UNIX_TO_CE_SECONDS * 1000000n && value < 70000000000000000n) return Number(value / 1000000n - UNIX_TO_CE_SECONDS);
    if (value >= 1000000000000000000n && value < 10000000000000000000n) return Number(value / 1000000000n);
    return now;
}
