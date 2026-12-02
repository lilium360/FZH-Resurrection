import { fromBlob, toBlob } from "../../blobparts.js";

// SharedState::sessions and SharedState::invitations, kept in SQLite so they outlive an eviction.
// A session row stays under the 2 MB row limit: its data is at most 1 MiB, its image 160 KiB and
// its changeable data 1 KiB. Rows are listed in creation order.
const SCHEMA = [
    `CREATE TABLE IF NOT EXISTS webapi_session(
        session_id TEXT NOT NULL PRIMARY KEY,
        info       TEXT NOT NULL,
        image      BLOB,
        data       BLOB,
        changeable BLOB)`,
    `CREATE TABLE IF NOT EXISTS webapi_invitation(
        invitation_id TEXT    NOT NULL PRIMARY KEY,
        session_id    TEXT    NOT NULL,
        from_user_id  INTEGER NOT NULL,
        from_npid     TEXT    NOT NULL,
        to_user_id    INTEGER NOT NULL,
        to_npid       TEXT    NOT NULL,
        message       TEXT    NOT NULL,
        platforms     TEXT    NOT NULL,
        data          BLOB,
        has_data      INTEGER NOT NULL,
        created_at    INTEGER NOT NULL,
        updated_at    INTEGER NOT NULL,
        valid_until   INTEGER NOT NULL,
        used          INTEGER NOT NULL)`,
    "CREATE INDEX IF NOT EXISTS webapi_invitation_to ON webapi_invitation(to_user_id)",
];

const toInvitation = (r) => ({
    invitationId: r.invitation_id,
    sessionId: r.session_id,
    fromUserId: r.from_user_id,
    fromNpid: r.from_npid,
    toUserId: r.to_user_id,
    toNpid: r.to_npid,
    message: r.message,
    availablePlatforms: JSON.parse(r.platforms),
    hasInvitationData: r.has_data !== 0,
    createdAt: r.created_at,
    updatedAt: r.updated_at,
    validUntil: r.valid_until,
    used: r.used !== 0,
});

export class SessionStore {
    constructor(storage) {
        this.storage = storage;
        this.sql = storage.sql;
        for (const s of SCHEMA) this.sql.exec(s);
    }

    // Every session without its blobs, in creation order.
    all() {
        return this.sql.exec("SELECT session_id, info FROM webapi_session ORDER BY rowid").toArray().map((r) => JSON.parse(r.info));
    }

    get(sessionId) {
        const row = this.sql.exec("SELECT info FROM webapi_session WHERE session_id=?", sessionId).toArray()[0];
        return row ? JSON.parse(row.info) : null;
    }

    blob(sessionId, column) {
        const row = this.sql.exec(`SELECT ${column} AS b FROM webapi_session WHERE session_id=?`, sessionId).toArray()[0];
        return fromBlob(row?.b);
    }

    insert(s, { image, data, changeable }) {
        this.sql.exec(
            "INSERT INTO webapi_session(session_id, info, image, data, changeable) VALUES(?, ?, ?, ?, ?)",
            s.sessionId,
            JSON.stringify(s),
            toBlob(image),
            toBlob(data),
            toBlob(changeable),
        );
    }

    save(s) {
        this.sql.exec("UPDATE webapi_session SET info=? WHERE session_id=?", JSON.stringify(s), s.sessionId);
    }

    setChangeable(sessionId, bytes) {
        this.sql.exec("UPDATE webapi_session SET changeable=? WHERE session_id=?", toBlob(bytes), sessionId);
    }

    remove(sessionId) {
        this.sql.exec("DELETE FROM webapi_session WHERE session_id=?", sessionId);
    }

    transaction(fn) {
        return this.storage.transactionSync(fn);
    }

    addInvitation(inv, data) {
        this.sql.exec(
            `INSERT INTO webapi_invitation(invitation_id, session_id, from_user_id, from_npid, to_user_id, to_npid, message,
             platforms, data, has_data, created_at, updated_at, valid_until, used) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0)`,
            inv.invitationId,
            inv.sessionId,
            inv.fromUserId,
            inv.fromNpid,
            inv.toUserId,
            inv.toNpid,
            inv.message,
            JSON.stringify(inv.availablePlatforms),
            inv.hasInvitationData ? toBlob(data) : null,
            inv.hasInvitationData ? 1 : 0,
            inv.createdAt,
            inv.updatedAt,
            inv.validUntil,
        );
    }

    invitation(invitationId) {
        const row = this.sql
            .exec("SELECT * FROM webapi_invitation WHERE invitation_id=?", invitationId)
            .toArray()[0];
        return row ? toInvitation(row) : null;
    }

    invitationData(invitationId) {
        const row = this.sql.exec("SELECT data FROM webapi_invitation WHERE invitation_id=?", invitationId).toArray()[0];
        return fromBlob(row?.data);
    }

    invitationsTo(userId) {
        return this.sql
            .exec(
                `SELECT invitation_id, session_id, from_user_id, from_npid, to_user_id, to_npid, message, platforms,
                 has_data, created_at, updated_at, valid_until, used FROM webapi_invitation WHERE to_user_id=? ORDER BY rowid`,
                userId,
            )
            .toArray()
            .map(toInvitation);
    }

    // HasActiveInvitation
    hasActiveInvitation(sessionId, userId, nowMs = Date.now()) {
        return this.sql
            .exec(
                `SELECT 1 FROM webapi_invitation WHERE to_user_id=? AND session_id=? AND used=0
                 AND (valid_until=0 OR valid_until>=?) LIMIT 1`,
                userId,
                sessionId,
                nowMs,
            )
            .toArray().length > 0;
    }

    markUsed(invitationId, nowMs) {
        this.sql.exec("UPDATE webapi_invitation SET used=1, updated_at=? WHERE invitation_id=?", nowMs, invitationId);
    }

    // MarkInvitationsUsedOnJoin
    markUsedOnJoin(sessionId, userId, nowMs) {
        this.sql.exec(
            "UPDATE webapi_invitation SET used=1, updated_at=? WHERE to_user_id=? AND session_id=? AND used=0",
            nowMs,
            userId,
            sessionId,
        );
    }
}
