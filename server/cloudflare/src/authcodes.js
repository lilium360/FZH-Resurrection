import { unixSeconds } from "./clock.js";
import { randomAlphanumeric } from "./password.js";

// auth_code_store.cpp, kept in SQLite so a code issued over the binary protocol can be redeemed
// by the WebAPI after an eviction. A grant is { userId, clientId, scope, npTitleId, issuedAt,
// expiresAt }, times in Unix seconds; a code or token is gone once now >= expiresAt.
export const AUTH_CODE_LIFETIME = 300;
export const MAX_OUTSTANDING_PER_USER = 16;
export const ACCESS_TOKEN_LIFETIME = 3599;
const CODE_LENGTH = 6;

const COLUMNS = "user_id, client_id, scope, np_title_id, issued_at, expires_at";

const toGrant = (row) => ({
    userId: row.user_id,
    clientId: row.client_id,
    scope: row.scope,
    npTitleId: row.np_title_id,
    issuedAt: row.issued_at,
    expiresAt: row.expires_at,
});

export class AuthCodeStore {
    constructor(storage) {
        this.storage = storage;
        this.sql = storage.sql;
    }

    purgeExpired(now) {
        this.sql.exec("DELETE FROM auth_code WHERE expires_at <= ?", now);
        this.sql.exec("DELETE FROM auth_access_token WHERE expires_at <= ?", now);
    }

    insert(table, keyColumn, key, grant) {
        this.sql.exec(
            `INSERT INTO ${table}(${keyColumn}, ${COLUMNS}) VALUES(?, ?, ?, ?, ?, ?, ?)`,
            key,
            grant.userId,
            grant.clientId,
            grant.scope,
            grant.npTitleId,
            grant.issuedAt,
            grant.expiresAt,
        );
    }

    // The new code, or null when the account already holds MAX_OUTSTANDING_PER_USER unused ones.
    issue({ userId, clientId, scope, npTitleId }, now = unixSeconds()) {
        return this.storage.transactionSync(() => {
            this.purgeExpired(now);
            if (this.sql.exec("SELECT COUNT(*) AS n FROM auth_code WHERE user_id=?", userId).one().n >= MAX_OUTSTANDING_PER_USER) {
                return null;
            }
            let code;
            do {
                code = randomAlphanumeric(CODE_LENGTH);
            } while (this.sql.exec("SELECT 1 FROM auth_code WHERE code=?", code).toArray().length > 0);
            this.insert("auth_code", "code", code, { userId, clientId, scope, npTitleId, issuedAt: now, expiresAt: now + AUTH_CODE_LIFETIME });
            return code;
        });
    }

    // Removes and returns the grant behind `code`; null when unknown, used or expired.
    redeem(code, now = unixSeconds()) {
        return this.storage.transactionSync(() => {
            this.purgeExpired(now);
            const row = this.sql.exec(`SELECT ${COLUMNS} FROM auth_code WHERE code=?`, code).toArray()[0];
            if (!row) return null;
            this.sql.exec("DELETE FROM auth_code WHERE code=?", code);
            return toGrant(row);
        });
    }

    // A server-to-server access token for a redeemed grant.
    issueAccessToken(grant, now = unixSeconds()) {
        return this.storage.transactionSync(() => {
            this.purgeExpired(now);
            let token;
            do {
                token = crypto.randomUUID();
            } while (this.sql.exec("SELECT 1 FROM auth_access_token WHERE token=?", token).toArray().length > 0);
            this.insert("auth_access_token", "token", token, { ...grant, issuedAt: now, expiresAt: now + ACCESS_TOKEN_LIFETIME });
            return token;
        });
    }

    findAccessToken(token, now = unixSeconds()) {
        const row = this.sql
            .exec(`SELECT ${COLUMNS} FROM auth_access_token WHERE token=? AND expires_at > ?`, token, now)
            .toArray()[0];
        return row ? toGrant(row) : null;
    }
}
