import { fromBlob, joinParts, splitParts, toBlob } from "./blobparts.js";
import { shadnetTimestamp } from "./clock.js";
import { DEFAULT_BOARD, GAME_BOARD_IDS, GAME_COM_ID, SortMode, UpdateMode, configuredBoard, gameTotal, scoreboardsConfig } from "./scoreboards.js";

// score_db.cpp and score_cache.cpp. shadNet ranks from an in-memory cache it loads at start
// with the best rank_limit rows of each board (ScoresForBoard). Here every answer is computed
// from that same query, so it is the same before and after an eviction; the result is kept per
// board until the next write to the board, which only this object makes.
//
// The one visible difference: shadNet's cache drops a row pushed past rank_limit and does not
// bring it back when a better row later leaves the board (only a restart does); here it is back
// at once, as shadNet would show it after its next restart.
//
// An account with leaderboard_hidden set is on no board, as if it had no score: those below move up
// and it is told what a player past rank_limit is told. Its scores are still stored, and it sees them
// itself (hiddenEntry), without a rank.

export const ScoreError = Object.freeze({ NotBest: "NotBest", DateConflict: "DateConflict" });
export const CacheError = Object.freeze({ NotFound: "NotFound", Invalid: "Invalid", HasData: "HasData" });

const boardKey = (comId, boardId) => `${boardId}\u0001${comId}`;
const entryKey = (userId, pcId) => `${userId}:${pcId}`;

const ENTRY_COLUMNS = `s.user_id, s.character_id, CAST(s.score AS TEXT) AS score, s.comment, s.game_info, s.data_id,
                        CAST(s.timestamp AS TEXT) AS timestamp, a.username`;
const entryOf = (r) => ({
    userId: r.user_id,
    pcId: r.character_id,
    score: BigInt(r.score),
    comment: r.comment ?? "",
    gameInfo: fromBlob(r.game_info),
    dataId: r.data_id,
    timestamp: BigInt(r.timestamp),
    npid: r.username ?? "",
});

export class ScoreStore {
    constructor(storage, config = scoreboardsConfig) {
        this.storage = storage;
        this.sql = storage.sql;
        this.config = config;
        this.boards = new Map();
        this.hidden = "";
        this.ensured = new Set();
    }

    writeBoard(comId, boardId, cfg) {
        this.sql.exec(
            `INSERT INTO score_table(communication_id, board_id, rank_limit, update_mode, sort_mode, upload_num_limit, upload_size_limit)
             VALUES(?,?,?,?,?,?,?) ON CONFLICT(communication_id, board_id) DO UPDATE SET
             rank_limit=excluded.rank_limit, update_mode=excluded.update_mode, sort_mode=excluded.sort_mode,
             upload_num_limit=excluded.upload_num_limit, upload_size_limit=excluded.upload_size_limit`,
            comId,
            boardId,
            cfg.rankLimit,
            cfg.updateMode,
            cfg.sortMode,
            cfg.uploadNumLimit,
            cfg.uploadSizeLimit,
        );
    }

    readBoard(comId, boardId) {
        const row = this.sql
            .exec(
                `SELECT rank_limit, update_mode, sort_mode, upload_num_limit, upload_size_limit
                 FROM score_table WHERE communication_id=? AND board_id=?`,
                comId,
                boardId,
            )
            .toArray()[0];
        if (!row) return null;
        return {
            rankLimit: row.rank_limit,
            updateMode: row.update_mode,
            sortMode: row.sort_mode,
            uploadNumLimit: row.upload_num_limit,
            uploadSizeLimit: row.upload_size_limit,
        };
    }

    // ScoreDb::GetBoard. A configured board is written to score_table, as shadNet does at start,
    // but only when the row is missing or differs.
    getBoard(comId, boardId, createMissing) {
        const configured = configuredBoard(comId, boardId, this.config);
        if (configured) {
            const key = boardKey(comId, boardId);
            if (!this.ensured.has(key)) {
                const row = this.readBoard(comId, boardId);
                if (!row || Object.keys(configured).some((k) => row[k] !== configured[k])) {
                    this.writeBoard(comId, boardId, configured);
                }
                this.ensured.add(key);
            }
            return configured;
        }
        const row = this.readBoard(comId, boardId);
        if (row || !createMissing) return row;
        this.writeBoard(comId, boardId, DEFAULT_BOARD);
        return { ...DEFAULT_BOARD };
    }

    // The flag is set in the database itself too (Cloudflare's Data Studio), so nothing announces it.
    noticeHiddenAccounts() {
        const hidden = this.sql.exec("SELECT user_id FROM account WHERE leaderboard_hidden<>0 ORDER BY user_id").toArray().map((r) => r.user_id).join();
        if (hidden !== this.hidden) this.boards.clear();
        this.hidden = hidden;
    }

    // The ranked board, best first, or null when the board does not exist. Entries carry
    // { userId, pcId, score, comment, gameInfo, dataId, timestamp, npid, rank, sharedRank }.
    ranked(comId, boardId) {
        this.noticeHiddenAccounts();
        const key = boardKey(comId, boardId);
        const cached = this.boards.get(key);
        if (cached) return cached;
        const cfg = this.getBoard(comId, boardId, false);
        if (!cfg) return null;
        const direction = cfg.sortMode === SortMode.Descending ? "DESC" : "ASC";
        const rows = this.sql
            .exec(
                `SELECT ${ENTRY_COLUMNS}
                 FROM score s LEFT JOIN account a ON a.user_id=s.user_id
                 WHERE s.communication_id=? AND s.board_id=? AND COALESCE(a.leaderboard_hidden, 0)=0
                 ORDER BY s.score ${direction}, s.timestamp ASC, s.user_id ASC, s.character_id ASC LIMIT ?`,
                comId,
                boardId,
                cfg.rankLimit,
            )
            .toArray();
        const entries = rows.map(entryOf);
        const index = new Map();
        entries.forEach((e, i) => {
            e.rank = i + 1;
            e.sharedRank = i > 0 && entries[i - 1].score === e.score ? entries[i - 1].sharedRank : i + 1;
            index.set(entryKey(e.userId, e.pcId), i);
        });
        // The last accepted record: shadNet's lastInsert, which a reload sets to the load time.
        const last = this.sql
            .exec(
                "SELECT CAST(MAX(timestamp) AS TEXT) AS t FROM score WHERE communication_id=? AND board_id=?",
                comId,
                boardId,
            )
            .one().t;
        const board = { cfg, entries, index, lastSortDate: last === null ? null : BigInt(last) };
        this.boards.set(key, board);
        return board;
    }

    find(board, userId, pcId) {
        const i = board?.index.get(entryKey(userId, pcId));
        return i === undefined ? null : board.entries[i];
    }

    hiddenEntry(comId, boardId, userId, pcId) {
        const row = this.sql
            .exec(
                `SELECT ${ENTRY_COLUMNS} FROM score s JOIN account a ON a.user_id=s.user_id
                 WHERE s.communication_id=? AND s.board_id=? AND s.user_id=? AND s.character_id=? AND a.leaderboard_hidden<>0`,
                comId,
                boardId,
                userId,
                pcId,
            )
            .toArray()[0];
        return row ? { ...entryOf(row), rank: 0, sharedRank: 0 } : null;
    }

    // ScoreDb::RecordScore. Returns a ScoreError value, or null when the row was written.
    recordScore(comId, boardId, cfg, entry, compareDate) {
        const conds = [];
        if (cfg.updateMode === UpdateMode.Normal) {
            conds.push(cfg.sortMode === SortMode.Descending ? "excluded.score >= score.score" : "excluded.score <= score.score");
        }
        if (compareDate !== 0n) conds.push("score.timestamp <= CAST(? AS INTEGER)");
        const where = conds.length ? ` WHERE ${conds.join(" AND ")}` : "";
        const binds = [
            comId,
            boardId,
            entry.userId,
            entry.pcId,
            entry.score.toString(),
            entry.comment === "" ? null : entry.comment,
            entry.gameInfo.length === 0 ? null : toBlob(entry.gameInfo),
            entry.timestamp.toString(),
        ];
        if (compareDate !== 0n) binds.push(compareDate.toString());
        const keyArgs = [comId, boardId, entry.userId, entry.pcId];
        const keyWhere = "communication_id=? AND board_id=? AND user_id=? AND character_id=?";

        let written = false;
        this.storage.transactionSync(() => {
            const before = this.sql.exec(`SELECT data_id FROM score WHERE ${keyWhere}`, ...keyArgs).toArray()[0];
            written =
                this.sql
                    .exec(
                        `INSERT INTO score(communication_id, board_id, user_id, character_id, score, comment, game_info, data_id, timestamp)
                         VALUES(?,?,?,?,CAST(? AS INTEGER),?,?,NULL,CAST(? AS INTEGER))
                         ON CONFLICT(communication_id, board_id, user_id, character_id) DO UPDATE SET
                         score=excluded.score, comment=excluded.comment, game_info=excluded.game_info,
                         data_id=NULL, timestamp=excluded.timestamp${where} RETURNING 1 AS ok`,
                        ...binds,
                    )
                    .toArray().length > 0;
            // shadNet leaves the replaced data file to its start-up sweep; here it goes now.
            if (written && before?.data_id != null) {
                this.sql.exec("DELETE FROM score_data WHERE data_id=?", before.data_id);
            }
        });
        if (written) {
            this.boards.delete(boardKey(comId, boardId));
            return null;
        }
        if (compareDate !== 0n) {
            const row = this.sql.exec(`SELECT CAST(timestamp AS TEXT) AS t FROM score WHERE ${keyWhere}`, ...keyArgs).toArray()[0];
            if (row && BigInt(row.t) > compareDate) return ScoreError.DateConflict;
        }
        return ScoreError.NotBest;
    }

    // Sets the game's boards to what the player's record says, up or down; a row is written only when
    // it says something else. Returns whether any was.
    followRecord(record, boardIds = GAME_BOARD_IDS) {
        const userId = /^[1-9]\d{0,14}$/.test(record.uniqueNetId) ? Number(record.uniqueNetId) : null;
        if (userId === null || this.sql.exec("SELECT 1 FROM account WHERE user_id=?", userId).toArray().length === 0) return false;
        const timestamp = shadnetTimestamp().toString();
        let changed = false;
        for (const boardId of boardIds) {
            const key = boardKey(GAME_COM_ID, boardId);
            if (!this.ensured.has(key)) {
                this.getBoard(GAME_COM_ID, boardId, true);
                this.ensured.add(key);
            }
            const written = this.sql
                .exec(
                    `INSERT INTO score(communication_id, board_id, user_id, character_id, score, timestamp)
                     VALUES(?, ?, ?, 0, CAST(? AS INTEGER), CAST(? AS INTEGER))
                     ON CONFLICT(communication_id, board_id, user_id, character_id) DO UPDATE SET
                     score=excluded.score, timestamp=excluded.timestamp WHERE score.score<>excluded.score RETURNING 1 AS ok`,
                    GAME_COM_ID,
                    boardId,
                    userId,
                    gameTotal(record, boardId).toString(),
                    timestamp,
                )
                .toArray();
            if (written.length === 0) continue;
            this.boards.delete(key);
            changed = true;
        }
        return changed;
    }

    // ScoreCache::ContainsScoreWithNoData: a CacheError value, or null.
    checkNoData(comId, boardId, userId, pcId, score) {
        const e = this.find(this.ranked(comId, boardId), userId, pcId);
        if (!e) return CacheError.NotFound;
        if (e.score !== score) return CacheError.Invalid;
        if (e.dataId !== null) return CacheError.HasData;
        return null;
    }

    // ScoreFiles::Create plus ScoreDb::SetScoreDataId, in one transaction.
    attachData(comId, boardId, userId, pcId, score, bytes) {
        this.storage.transactionSync(() => {
            const dataId = this.sql.exec("SELECT COALESCE(MAX(data_id), 0) + 1 AS id FROM score_data").one().id;
            splitParts(bytes).forEach((part, i) => {
                this.sql.exec("INSERT INTO score_data(data_id, part, data) VALUES(?, ?, ?)", dataId, i, toBlob(part));
            });
            this.sql.exec(
                `UPDATE score SET data_id=? WHERE communication_id=? AND board_id=? AND user_id=? AND character_id=?
                 AND score=CAST(? AS INTEGER)`,
                dataId,
                comId,
                boardId,
                userId,
                pcId,
                score.toString(),
            );
        });
        this.boards.delete(boardKey(comId, boardId));
    }

    // ScoreCache::GetGameDataId plus ScoreFiles::Read: the attached data, or null.
    gameData(comId, boardId, userId, pcId) {
        const e = this.find(this.ranked(comId, boardId), userId, pcId);
        if (!e || e.dataId === null) return null;
        const rows = this.sql.exec("SELECT data FROM score_data WHERE data_id=? ORDER BY part", e.dataId).toArray();
        return rows.length ? joinParts(rows) : null;
    }

    deleteScores(userId) {
        this.storage.transactionSync(() => {
            this.sql.exec("DELETE FROM score_data WHERE data_id IN (SELECT data_id FROM score WHERE user_id=?)", userId);
            this.sql.exec("DELETE FROM score WHERE user_id=?", userId);
        });
        this.boards.clear();
    }

    // ScoreCache::RemoveUser, after the account's rows are gone.
    forgetCachedBoards() {
        this.boards.clear();
    }
}
