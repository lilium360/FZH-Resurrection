// Tables, columns and migration ids follow shadNet's database.cpp, so a shadnet.db can be imported.
const MIGRATIONS = [
    {
        id: 1,
        description: "Initial setup",
        statements: [
            `CREATE TABLE IF NOT EXISTS account(
                user_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                username    TEXT NOT NULL,
                hash        BLOB NOT NULL,
                salt        BLOB NOT NULL,
                avatar_url  TEXT NOT NULL,
                email       TEXT NOT NULL,
                email_check TEXT NOT NULL UNIQUE,
                token       TEXT NOT NULL,
                reset_token TEXT,
                admin       BOOL NOT NULL,
                stat_agent  BOOL NOT NULL,
                banned      BOOL NOT NULL,
                UNIQUE(username COLLATE NOCASE))`,
            `CREATE TABLE IF NOT EXISTS account_timestamp(
                user_id          UNSIGNED BIGINT NOT NULL PRIMARY KEY,
                creation         UNSIGNED INTEGER NOT NULL,
                last_login       UNSIGNED INTEGER,
                token_last_sent  UNSIGNED INTEGER,
                reset_emit       UNSIGNED INTEGER)`,
            `CREATE TABLE IF NOT EXISTS friendship(
                user_id_1     INTEGER NOT NULL REFERENCES account(user_id) ON DELETE CASCADE,
                user_id_2     INTEGER NOT NULL REFERENCES account(user_id) ON DELETE CASCADE,
                status_user_1 INTEGER NOT NULL DEFAULT 0,
                status_user_2 INTEGER NOT NULL DEFAULT 0,
                PRIMARY KEY(user_id_1, user_id_2),
                CHECK(user_id_1 < user_id_2))`,
            "CREATE INDEX IF NOT EXISTS friendship_user1 ON friendship(user_id_1)",
            "CREATE INDEX IF NOT EXISTS friendship_user2 ON friendship(user_id_2)",
            `CREATE TABLE IF NOT EXISTS score_table(
                communication_id  TEXT    NOT NULL,
                board_id          INTEGER NOT NULL,
                rank_limit        INTEGER NOT NULL DEFAULT 100,
                update_mode       INTEGER NOT NULL DEFAULT 0,
                sort_mode         INTEGER NOT NULL DEFAULT 0,
                upload_num_limit  INTEGER NOT NULL DEFAULT 10,
                upload_size_limit INTEGER NOT NULL DEFAULT 6000000,
                PRIMARY KEY(communication_id, board_id))`,
            `CREATE TABLE IF NOT EXISTS score(
                communication_id TEXT    NOT NULL,
                board_id         INTEGER NOT NULL,
                user_id          INTEGER NOT NULL,
                character_id     INTEGER NOT NULL,
                score            INTEGER NOT NULL,
                comment          TEXT,
                game_info        BLOB,
                data_id          INTEGER,
                timestamp        INTEGER NOT NULL,
                PRIMARY KEY(communication_id, board_id, user_id, character_id))`,
            `CREATE TABLE IF NOT EXISTS tus_variable(
                communication_id       TEXT    NOT NULL,
                owner_user_id          INTEGER NOT NULL,
                slot_id                INTEGER NOT NULL,
                variable               INTEGER NOT NULL DEFAULT 0,
                last_changed           INTEGER NOT NULL,
                last_changed_author_id INTEGER NOT NULL,
                PRIMARY KEY(communication_id, owner_user_id, slot_id))`,
            `CREATE TABLE IF NOT EXISTS tus_data(
                communication_id       TEXT    NOT NULL,
                owner_user_id          INTEGER NOT NULL,
                slot_id                INTEGER NOT NULL,
                data                   BLOB,
                info                   BLOB,
                data_size              INTEGER NOT NULL DEFAULT 0,
                last_changed           INTEGER NOT NULL,
                last_changed_author_id INTEGER NOT NULL,
                PRIMARY KEY(communication_id, owner_user_id, slot_id))`,
            `CREATE TABLE IF NOT EXISTS tus_vuser_variable(
                communication_id       TEXT    NOT NULL,
                virtual_user           TEXT    NOT NULL,
                slot_id                INTEGER NOT NULL,
                variable               INTEGER NOT NULL DEFAULT 0,
                last_changed           INTEGER NOT NULL,
                last_changed_author_id INTEGER NOT NULL,
                PRIMARY KEY(communication_id, virtual_user, slot_id))`,
            `CREATE TABLE IF NOT EXISTS tus_vuser_data(
                communication_id       TEXT    NOT NULL,
                virtual_user           TEXT    NOT NULL,
                slot_id                INTEGER NOT NULL,
                data                   BLOB,
                info                   BLOB,
                data_size              INTEGER NOT NULL DEFAULT 0,
                last_changed           INTEGER NOT NULL,
                last_changed_author_id INTEGER NOT NULL,
                PRIMARY KEY(communication_id, virtual_user, slot_id))`,
        ],
        // shadNet runs migrations 1 and 2 on every start, so tables added to them later still
        // reach databases that recorded the migration earlier (ours did, before scores existed).
        always: true,
    },
    {
        id: 2,
        description: "title_name mapping",
        statements: [
            `CREATE TABLE IF NOT EXISTS title_name(
                communication_id TEXT NOT NULL PRIMARY KEY,
                title_name       TEXT NOT NULL)`,
        ],
        always: true,
    },
    {
        id: 3,
        description: "admin tooling: ban metadata + audit log",
        statements: [
            "ALTER TABLE account ADD COLUMN ban_reason TEXT",
            "ALTER TABLE account ADD COLUMN ban_timestamp INTEGER",
            `CREATE TABLE IF NOT EXISTS admin_audit(
                id             INTEGER PRIMARY KEY AUTOINCREMENT,
                timestamp      INTEGER NOT NULL,
                actor_user_id  INTEGER NOT NULL,
                actor_npid     TEXT    NOT NULL,
                action         TEXT    NOT NULL,
                target_user_id INTEGER,
                target_npid    TEXT,
                reason         TEXT)`,
            "CREATE INDEX IF NOT EXISTS admin_audit_time ON admin_audit(timestamp DESC)",
        ],
    },
    {
        id: 4,
        description: "user trophy records",
        statements: [
            `CREATE TABLE IF NOT EXISTS user_trophies(
                user_id          UNSIGNED BIGINT NOT NULL,
                communication_id TEXT            NOT NULL,
                trophy_id        INTEGER         NOT NULL,
                earned_at        UNSIGNED BIGINT NOT NULL,
                PRIMARY KEY(user_id, communication_id, trophy_id),
                FOREIGN KEY(user_id) REFERENCES account(user_id) ON DELETE CASCADE)`,
            "CREATE INDEX IF NOT EXISTS user_trophies_game ON user_trophies(communication_id, trophy_id)",
        ],
    },
    {
        id: 5,
        description: "trophy metadata",
        statements: [
            `CREATE TABLE IF NOT EXISTS trophy_meta(
                communication_id TEXT    NOT NULL,
                trophy_id        INTEGER NOT NULL,
                name             TEXT    NOT NULL,
                detail           TEXT,
                grade            TEXT,
                hidden           BOOL    NOT NULL DEFAULT 0,
                group_id         INTEGER NOT NULL DEFAULT 0,
                language         TEXT,
                imported_at      UNSIGNED BIGINT NOT NULL,
                PRIMARY KEY(communication_id, trophy_id))`,
        ],
    },
    {
        id: 6,
        description: "client version",
        statements: [
            "ALTER TABLE account ADD COLUMN client_version TEXT",
            "ALTER TABLE account ADD COLUMN client_version_at UNSIGNED BIGINT",
        ],
    },
    {
        id: 7,
        description: "trophy groups",
        statements: [
            `CREATE TABLE IF NOT EXISTS trophy_group(
                communication_id TEXT    NOT NULL,
                group_id         INTEGER NOT NULL,
                name             TEXT    NOT NULL,
                detail           TEXT,
                PRIMARY KEY(communication_id, group_id))`,
        ],
    },
    {
        id: 12,
        description: "matching2 access",
        statements: ["ALTER TABLE account ADD COLUMN matching2_access INTEGER NOT NULL DEFAULT 0"],
    },
    {
        id: 13,
        description: "entitlements",
        statements: [
            `CREATE TABLE IF NOT EXISTS entitlement(
                user_id          INTEGER NOT NULL,
                title_id         TEXT    NOT NULL DEFAULT '',
                service_label    INTEGER NOT NULL DEFAULT 0,
                label            TEXT    NOT NULL,
                entitlement_type TEXT    NOT NULL DEFAULT 'service',
                active_date      INTEGER NOT NULL,
                inactive_date    INTEGER,
                is_consumable    INTEGER NOT NULL DEFAULT 0,
                use_count        INTEGER NOT NULL DEFAULT 0,
                use_limit        INTEGER NOT NULL DEFAULT 0,
                granted_by       TEXT,
                granted_at       INTEGER NOT NULL DEFAULT 0,
                PRIMARY KEY(user_id, title_id, service_label, label))`,
        ],
    },
    {
        id: 14,
        description: "commerce labels",
        statements: [
            `CREATE TABLE IF NOT EXISTS commerce_label(
                title_id      TEXT    NOT NULL DEFAULT '',
                service_label INTEGER NOT NULL DEFAULT 0,
                label         TEXT    NOT NULL,
                first_seen    INTEGER NOT NULL,
                last_seen     INTEGER NOT NULL,
                requests      INTEGER NOT NULL DEFAULT 1,
                PRIMARY KEY(title_id, service_label, label))`,
        ],
    },
    {
        id: 15,
        description: "game custom data",
        statements: [
            `CREATE TABLE IF NOT EXISTS game_custom_data(
                item_id                INTEGER PRIMARY KEY AUTOINCREMENT,
                from_user_id           INTEGER NOT NULL,
                communication_id       TEXT    NOT NULL DEFAULT '',
                title_id               TEXT    NOT NULL DEFAULT '',
                message                TEXT    NOT NULL DEFAULT '',
                data_name              TEXT    NOT NULL,
                data_description       TEXT    NOT NULL,
                localized_names        TEXT    NOT NULL DEFAULT '{}',
                localized_descriptions TEXT    NOT NULL DEFAULT '{}',
                attachment_type        TEXT    NOT NULL DEFAULT 'gameData',
                url                    TEXT,
                game_data              BLOB,
                thumbnail              BLOB,
                platforms              TEXT    NOT NULL DEFAULT 'PS4',
                created_at             INTEGER NOT NULL,
                expires_at             INTEGER)`,
            `CREATE TABLE IF NOT EXISTS game_custom_data_recipient(
                item_id   INTEGER NOT NULL REFERENCES game_custom_data(item_id) ON DELETE CASCADE,
                user_id   INTEGER NOT NULL,
                data_used INTEGER NOT NULL DEFAULT 0,
                PRIMARY KEY(item_id, user_id))`,
            "CREATE INDEX IF NOT EXISTS game_custom_data_recipient_user ON game_custom_data_recipient(user_id, item_id)",
        ],
    },
    {
        id: 16,
        description: "email verified",
        statements: ["ALTER TABLE account ADD COLUMN email_verified INTEGER NOT NULL DEFAULT 0"],
    },
    {
        id: 17,
        description: "recent trophies index",
        statements: ["CREATE INDEX IF NOT EXISTS user_trophies_recent ON user_trophies(earned_at)"],
    },
    {
        id: 18,
        description: "trophy times in unix seconds",
        statements: [
            `UPDATE user_trophies SET earned_at = CAST(CASE
                WHEN earned_at >= 100000000000 AND earned_at < 100000000000000 THEN earned_at / 1000
                WHEN earned_at >= 100000000000000 AND earned_at < 10000000000000000 THEN earned_at / 1000000
                WHEN earned_at >= 62135596800000000 AND earned_at < 70000000000000000 THEN earned_at / 1000000 - 62135596800
                WHEN earned_at >= 1000000000000000000 AND earned_at < 9223372036854775807 THEN earned_at / 1000000000
                ELSE earned_at END AS INTEGER)
             WHERE (earned_at >= 100000000000 AND earned_at < 10000000000000000)
                OR (earned_at >= 62135596800000000 AND earned_at < 70000000000000000)
                OR (earned_at >= 1000000000000000000 AND earned_at < 9223372036854775807)`,
        ],
    },
];

// Tables shadNet does not have. Durable Object SQLite caps a row at 2 MB, so large values are
// split over rows (see blobparts.js).
const LOCAL_TABLES = [
    // linkSecret().
    "CREATE TABLE IF NOT EXISTS link_secret(id INTEGER PRIMARY KEY CHECK(id = 1), secret BLOB NOT NULL)",
    // Stands in for shadNet's score_data/<data_id>.sdt files.
    `CREATE TABLE IF NOT EXISTS score_data(
        data_id INTEGER NOT NULL,
        part    INTEGER NOT NULL,
        data    BLOB    NOT NULL,
        PRIMARY KEY(data_id, part))`,
    // TUS payloads too large to sit in tus_data.data / tus_vuser_data.data, which are then NULL.
    // virtual_user is '' for an account's slot, owner_user_id 0 for a virtual user's.
    `CREATE TABLE IF NOT EXISTS tus_data_part(
        communication_id TEXT    NOT NULL,
        owner_user_id    INTEGER NOT NULL,
        virtual_user     TEXT    NOT NULL,
        slot_id          INTEGER NOT NULL,
        part             INTEGER NOT NULL,
        data             BLOB    NOT NULL,
        PRIMARY KEY(communication_id, owner_user_id, virtual_user, slot_id, part))`,
    // Stands in for shadNet's tss_data/<comId>-<slot>.tss files, put in place by the operator.
    // communication_id is the file-name form: only [A-Za-z0-9_] kept.
    `CREATE TABLE IF NOT EXISTS tss_data(
        communication_id TEXT    NOT NULL,
        slot_id          INTEGER NOT NULL,
        part             INTEGER NOT NULL,
        last_modified    INTEGER NOT NULL,
        data             BLOB    NOT NULL,
        PRIMARY KEY(communication_id, slot_id, part))`,
    // shadNet's AuthCodeStore keeps these in memory; here they must outlive an eviction.
    `CREATE TABLE IF NOT EXISTS auth_code(
        code        TEXT    NOT NULL PRIMARY KEY,
        user_id     INTEGER NOT NULL,
        client_id   TEXT    NOT NULL,
        scope       TEXT    NOT NULL,
        np_title_id TEXT    NOT NULL,
        issued_at   INTEGER NOT NULL,
        expires_at  INTEGER NOT NULL)`,
    `CREATE TABLE IF NOT EXISTS auth_access_token(
        token       TEXT    NOT NULL PRIMARY KEY,
        user_id     INTEGER NOT NULL,
        client_id   TEXT    NOT NULL,
        scope       TEXT    NOT NULL,
        np_title_id TEXT    NOT NULL,
        issued_at   INTEGER NOT NULL,
        expires_at  INTEGER NOT NULL)`,
];

// Columns shadNet's tables do not have.
const LOCAL_COLUMNS = [
    // Not 0: the account is on no leaderboard (scores.js). The operator sets it on accounts whose
    // experience and coins were given to them.
    ["account", "leaderboard_hidden", "INTEGER NOT NULL DEFAULT 0"],
];
const LOCAL_INDEXES = ["CREATE INDEX IF NOT EXISTS account_leaderboard_hidden ON account(user_id) WHERE leaderboard_hidden<>0"];

export const FriendFlag = Object.freeze({ Friend: 1, Blocked: 2 });

export const DbError = Object.freeze({
    ExistingUsername: "ExistingUsername",
    ExistingEmail: "ExistingEmail",
    InvalidEmail: "InvalidEmail",
    Internal: "Internal",
});

const nowSeconds = () => Math.floor(Date.now() / 1000);

const toBytes = (value) => (value instanceof ArrayBuffer ? new Uint8Array(value) : new Uint8Array(0));

// QString::trimmed() whitespace: Unicode separators plus \t \n \v \f \r, U+0085 and U+00A0.
const isQtSpace = (ch) => /[\t\n\v\f\r\u0085 \p{Z}]/u.test(ch);

export function qtTrimmed(s) {
    let start = 0;
    let end = s.length;
    while (start < end && isQtSpace(s[start])) start++;
    while (end > start && isQtSpace(s[end - 1])) end--;
    return s.slice(start, end);
}

export function qtSimplified(s) {
    let out = "";
    let pendingSpace = false;
    for (const ch of qtTrimmed(s)) {
        if (isQtSpace(ch)) {
            pendingSpace = true;
            continue;
        }
        if (pendingSpace) {
            out += " ";
            pendingSpace = false;
        }
        out += ch;
    }
    return out;
}

export class Database {
    constructor(storage) {
        this.storage = storage;
        this.sql = storage.sql;
        this.migrate();
    }

    // What the players' keys are made of (contacts.js). Made once, never told.
    linkSecret() {
        if (!this.secret) {
            this.sql.exec("INSERT OR IGNORE INTO link_secret VALUES(1, ?)", crypto.getRandomValues(new Uint8Array(32)));
            this.secret = new Uint8Array(this.sql.exec("SELECT secret FROM link_secret").one().secret);
        }
        return this.secret;
    }

    migrate() {
        this.sql.exec(`CREATE TABLE IF NOT EXISTS migration(
            migration_id UNSIGNED INTEGER PRIMARY KEY,
            description  TEXT NOT NULL)`);
        for (const m of MIGRATIONS) {
            const recorded = this.sql.exec("SELECT COUNT(*) AS n FROM migration WHERE migration_id=?", m.id).one().n > 0;
            if (recorded && !m.always) {
                continue;
            }
            this.storage.transactionSync(() => {
                for (const s of m.statements) {
                    this.sql.exec(s);
                }
                this.sql.exec("INSERT OR IGNORE INTO migration VALUES(?, ?)", m.id, m.description);
            });
        }
        for (const s of LOCAL_TABLES) {
            this.sql.exec(s);
        }
        for (const [table, column, type] of LOCAL_COLUMNS) {
            if (!this.hasColumn(table, column)) this.sql.exec(`ALTER TABLE ${table} ADD COLUMN ${column} ${type}`);
        }
        for (const s of LOCAL_INDEXES) {
            this.sql.exec(s);
        }
        this.knownTitleNames = new Set();
    }

    // Reads no row, where pragma_table_info reads one per column at every start of the object.
    hasColumn(table, column) {
        try {
            this.sql.exec(`SELECT ${column} FROM ${table} LIMIT 0`).toArray();
            return true;
        } catch (e) {
            if (/no such column/.test(String(e?.message))) return false;
            throw e;
        }
    }

    // Database::SetTitleName: the first name seen for a com id stays. Remembered per wake so a
    // known com id costs no query.
    setTitleName(comId, titleName) {
        if (comId === "" || titleName === "" || this.knownTitleNames.has(comId)) {
            return;
        }
        this.sql.exec("INSERT OR IGNORE INTO title_name(communication_id, title_name) VALUES(?, ?)", comId, titleName);
        this.knownTitleNames.add(comId);
    }

    leaderboardHidden(userId) {
        return this.sql.exec("SELECT 1 FROM account WHERE user_id=? AND leaderboard_hidden<>0", userId).toArray().length > 0;
    }

    setLeaderboardHidden(userId, hidden) {
        this.sql.exec("UPDATE account SET leaderboard_hidden=? WHERE user_id=?", hidden ? 1 : 0, userId);
    }

    getToken(userId) {
        const row = this.sql.exec("SELECT token FROM account WHERE user_id=?", userId).toArray()[0];
        return row ? row.token : null;
    }

    // Returns a DbError value, or null on success. Same checks and order as Database::CreateAccount.
    createAccount({ npid, hash, salt, avatarUrl, email, token }) {
        if (this.sql.exec("SELECT COUNT(*) AS n FROM account WHERE username=? COLLATE NOCASE", npid).one().n > 0) {
            return DbError.ExistingUsername;
        }
        const emailCheck = qtTrimmed(email.toLowerCase());
        if (email.length > 0) {
            if (!emailCheck.includes("@") || !emailCheck.includes(".")) {
                return DbError.InvalidEmail;
            }
            if (this.sql.exec("SELECT COUNT(*) AS n FROM account WHERE email_check=?", emailCheck).one().n > 0) {
                return DbError.ExistingEmail;
            }
        }
        try {
            this.storage.transactionSync(() => {
                const { user_id: userId } = this.sql
                    .exec(
                        `INSERT INTO account(username, hash, salt, avatar_url, email, email_check, token, admin, stat_agent, banned)
                         VALUES(?, ?, ?, ?, ?, ?, ?, 0, 0, 0) RETURNING user_id`,
                        npid,
                        hash.slice().buffer,
                        salt.slice().buffer,
                        avatarUrl,
                        email,
                        email.length > 0 ? emailCheck : "",
                        token,
                    )
                    .one();
                this.sql.exec("INSERT INTO account_timestamp(user_id, creation) VALUES(?, ?)", userId, nowSeconds());
            });
        } catch (e) {
            // shadNet maps any constraint failure on insert to an existing username.
            if (/UNIQUE|constraint/i.test(String(e?.message))) {
                return DbError.ExistingUsername;
            }
            console.error("createAccount failed:", e);
            return DbError.Internal;
        }
        return null;
    }

    // The exact-case row for `npid`, or null. The lookup ignores case, the match does not.
    findAccount(npid) {
        const row = this.sql
            .exec(
                `SELECT user_id, username, hash, salt, avatar_url, token, admin, stat_agent, banned
                 FROM account WHERE username=? COLLATE NOCASE`,
                npid,
            )
            .toArray()[0];
        if (!row || row.username !== npid) {
            return null;
        }
        return {
            userId: row.user_id,
            username: row.username,
            hash: toBytes(row.hash),
            salt: toBytes(row.salt),
            avatarUrl: row.avatar_url,
            token: row.token,
            admin: Boolean(row.admin),
            statAgent: Boolean(row.stat_agent),
            banned: Boolean(row.banned),
        };
    }

    updateLoginTime(userId) {
        this.sql.exec("UPDATE account_timestamp SET last_login=? WHERE user_id=?", nowSeconds(), userId);
    }

    getUsername(userId) {
        const row = this.sql.exec("SELECT username FROM account WHERE user_id=?", userId).toArray()[0];
        return row ? row.username : null;
    }

    // Database::GetUserId: the lookup ignores case.
    getUserId(npid) {
        const row = this.sql.exec("SELECT user_id FROM account WHERE username=? COLLATE NOCASE", npid).toArray()[0];
        return row ? row.user_id : null;
    }

    // Database::GetRelStatus: { caller, other } flags seen from `callerId`, or null without a row.
    getRelStatus(callerId, otherId) {
        const swapped = callerId > otherId;
        const [id1, id2] = swapped ? [otherId, callerId] : [callerId, otherId];
        const row = this.sql
            .exec("SELECT status_user_1, status_user_2 FROM friendship WHERE user_id_1=? AND user_id_2=?", id1, id2)
            .toArray()[0];
        if (!row) {
            return null;
        }
        return swapped
            ? { caller: row.status_user_2, other: row.status_user_1 }
            : { caller: row.status_user_1, other: row.status_user_2 };
    }

    setRelStatus(callerId, otherId, statusCaller, statusOther) {
        const swapped = callerId > otherId;
        this.sql.exec(
            `INSERT INTO friendship(user_id_1, user_id_2, status_user_1, status_user_2) VALUES(?,?,?,?)
             ON CONFLICT(user_id_1, user_id_2) DO UPDATE SET
             status_user_1=excluded.status_user_1, status_user_2=excluded.status_user_2`,
            swapped ? otherId : callerId,
            swapped ? callerId : otherId,
            swapped ? statusOther : statusCaller,
            swapped ? statusCaller : statusOther,
        );
    }

    deleteRel(callerId, otherId) {
        this.sql.exec(
            "DELETE FROM friendship WHERE user_id_1=? AND user_id_2=?",
            Math.min(callerId, otherId),
            Math.max(callerId, otherId),
        );
    }

    // Database::GetRelationships: each list holds { userId, npid }.
    getRelationships(userId) {
        const result = { friends: [], requestsSent: [], requestsReceived: [], blocked: [] };
        const rows = this.sql.exec(
            "SELECT user_id_1, user_id_2, status_user_1, status_user_2 FROM friendship WHERE user_id_1=? OR user_id_2=?",
            userId,
            userId,
        );
        for (const row of rows) {
            const mine = row.user_id_1 === userId;
            const otherId = mine ? row.user_id_2 : row.user_id_1;
            const statusMe = mine ? row.status_user_1 : row.status_user_2;
            const statusOther = mine ? row.status_user_2 : row.status_user_1;
            const npid = this.getUsername(otherId);
            if (npid === null) {
                continue;
            }
            const entry = { userId: otherId, npid };
            const meFriend = (statusMe & FriendFlag.Friend) !== 0;
            const otherFriend = (statusOther & FriendFlag.Friend) !== 0;
            if (meFriend && otherFriend) {
                result.friends.push(entry);
            } else if (meFriend) {
                result.requestsSent.push(entry);
            } else if (otherFriend) {
                result.requestsReceived.push(entry);
            }
            if (statusMe & FriendFlag.Blocked) {
                result.blocked.push(entry);
            }
        }
        return result;
    }

    // False when no row changed, which shadNet reports as DbFail.
    setClientVersion(userId, version) {
        const cursor = this.sql.exec(
            "UPDATE account SET client_version=?, client_version_at=? WHERE user_id=?",
            version.length > 0 ? version : null,
            version.length > 0 ? nowSeconds() : null,
            userId,
        );
        return cursor.rowsWritten > 0;
    }

    // Database::DeleteAccount plus DeleteAccountAndArtifacts' removal of the score data files.
    deleteAccount(userId) {
        try {
            this.storage.transactionSync(() => {
                this.sql.exec(
                    "DELETE FROM score_data WHERE data_id IN (SELECT data_id FROM score WHERE user_id=? AND data_id IS NOT NULL)",
                    userId,
                );
                this.sql.exec("DELETE FROM tus_data_part WHERE owner_user_id=? AND virtual_user=''", userId);
                for (const s of [
                    "DELETE FROM score WHERE user_id=?",
                    "DELETE FROM user_trophies WHERE user_id=?",
                    "DELETE FROM tus_variable WHERE owner_user_id=?",
                    "DELETE FROM tus_data WHERE owner_user_id=?",
                ]) {
                    this.sql.exec(s, userId);
                }
                this.sql.exec("DELETE FROM friendship WHERE user_id_1=? OR user_id_2=?", userId, userId);
                for (const s of [
                    "DELETE FROM entitlement WHERE user_id=?",
                    "DELETE FROM game_custom_data_recipient WHERE user_id=?",
                    "DELETE FROM game_custom_data WHERE from_user_id=?",
                    "DELETE FROM account_timestamp WHERE user_id=?",
                    "DELETE FROM account WHERE user_id=?",
                ]) {
                    this.sql.exec(s, userId);
                }
            });
            return true;
        } catch (e) {
            console.error("deleteAccount failed:", e);
            return false;
        }
    }
}
