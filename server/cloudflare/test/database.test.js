import { env, runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { Database } from "../src/database.js";

const ALL_MIGRATIONS = [1, 2, 3, 4, 5, 6, 7, 12, 13, 14, 15, 16, 17, 18];

const ADDED_TABLES = [
    "score_table",
    "score",
    "tus_variable",
    "tus_data",
    "tus_vuser_variable",
    "tus_vuser_data",
    "title_name",
    "admin_audit",
    "user_trophies",
    "trophy_meta",
    "trophy_group",
    "entitlement",
    "commerce_label",
    "game_custom_data_recipient",
    "game_custom_data",
    "score_data",
    "tus_data_part",
    "tss_data",
    "auth_code",
    "auth_access_token",
];

const ADDED_ACCOUNT_COLUMNS = ["ban_reason", "ban_timestamp", "matching2_access", "email_verified", "leaderboard_hidden"];

const schema = (sql) => ({
    migrations: sql.exec("SELECT migration_id FROM migration ORDER BY migration_id").toArray().map((r) => r.migration_id),
    tables: new Set(sql.exec("SELECT name FROM sqlite_master WHERE type='table'").toArray().map((r) => r.name)),
    accountColumns: new Set(sql.exec("SELECT name FROM pragma_table_info('account')").toArray().map((r) => r.name)),
});

describe("migrations", () => {
    it("bring a fresh database and a milestone-2 one to the same schema", async () => {
        const stub = env.HUB.get(env.HUB.idFromName("migration-test"));
        await runInDurableObject(stub, (hub) => {
            const { storage } = hub.ctx;
            const fresh = schema(storage.sql);
            expect(fresh.migrations).toEqual(ALL_MIGRATIONS);
            for (const t of ADDED_TABLES) expect(fresh.tables.has(t), t).toBe(true);
            for (const c of ADDED_ACCOUNT_COLUMNS) expect(fresh.accountColumns.has(c), c).toBe(true);

            // What milestone 2 left: migrations 1 (accounts and friends only) and 6.
            storage.sql.exec("DROP TRIGGER IF EXISTS fzh_paid_content");
            for (const t of ADDED_TABLES) storage.sql.exec(`DROP TABLE IF EXISTS ${t}`);
            storage.sql.exec("DROP INDEX account_leaderboard_hidden");
            for (const c of ADDED_ACCOUNT_COLUMNS) storage.sql.exec(`ALTER TABLE account DROP COLUMN ${c}`);
            storage.sql.exec("DELETE FROM migration WHERE migration_id NOT IN (1, 6)");
            storage.sql.exec(
                `INSERT INTO account(username, hash, salt, avatar_url, email, email_check, token, admin, stat_agent, banned)
                 VALUES('kept', x'00', x'00', '', 'k@example.com', 'k@example.com', 'TOKEN1', 0, 0, 0)`,
            );
            expect(schema(storage.sql).migrations).toEqual([1, 6]);

            new Database(storage);
            const upgraded = schema(storage.sql);
            expect(upgraded.migrations).toEqual(ALL_MIGRATIONS);
            expect([...upgraded.tables].sort()).toEqual([...fresh.tables].sort());
            expect([...upgraded.accountColumns].sort()).toEqual([...fresh.accountColumns].sort());
            expect(storage.sql.exec("SELECT token, matching2_access, email_verified, leaderboard_hidden FROM account WHERE username='kept'").one()).toEqual({
                token: "TOKEN1",
                matching2_access: 0,
                email_verified: 0,
                leaderboard_hidden: 0,
            });

            new Database(storage);
            expect(schema(storage.sql).migrations).toEqual(ALL_MIGRATIONS);
        });
    });
});
