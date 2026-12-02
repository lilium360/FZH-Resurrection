// The in-game presence a signed-in user published through the WebAPI (gameStatus, gameData,
// localizedGameStatus and the sticky notificationWithData), which shadNet keeps in its clients
// entry. Kept in SQLite so it outlives an eviction while the socket stays open; the row goes when
// the session ends or a new one begins.
const SCHEMA = `CREATE TABLE IF NOT EXISTS webapi_presence(
    user_id          INTEGER NOT NULL PRIMARY KEY,
    game_status      TEXT    NOT NULL DEFAULT '',
    game_data        TEXT    NOT NULL DEFAULT '',
    localized        TEXT    NOT NULL DEFAULT '{}',
    notify_with_data INTEGER NOT NULL DEFAULT 0)`;

const EMPTY = Object.freeze({ gameStatus: "", gameData: "", localized: {}, notifyWithData: false });

export class PresenceStore {
    constructor(storage) {
        this.sql = storage.sql;
        this.sql.exec(SCHEMA);
    }

    get(userId) {
        const row = this.sql.exec("SELECT * FROM webapi_presence WHERE user_id=?", userId).toArray()[0];
        if (!row) return { ...EMPTY, localized: {} };
        return {
            gameStatus: row.game_status,
            gameData: row.game_data,
            localized: JSON.parse(row.localized),
            notifyWithData: row.notify_with_data !== 0,
        };
    }

    put(userId, p) {
        this.sql.exec(
            `INSERT INTO webapi_presence(user_id, game_status, game_data, localized, notify_with_data) VALUES(?, ?, ?, ?, ?)
             ON CONFLICT(user_id) DO UPDATE SET game_status=excluded.game_status, game_data=excluded.game_data,
             localized=excluded.localized, notify_with_data=excluded.notify_with_data`,
            userId,
            p.gameStatus,
            p.gameData,
            JSON.stringify(p.localized),
            p.notifyWithData ? 1 : 0,
        );
    }

    clear(userId) {
        this.sql.exec("DELETE FROM webapi_presence WHERE user_id=?", userId);
    }
}
