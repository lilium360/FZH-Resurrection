import { runInDurableObject } from "cloudflare:test";
import { env } from "cloudflare:workers";
import { describe, expect, it } from "vitest";
import { Hub } from "../src/hub.js";
import { paidContent } from "../src/http/backend/catalogue.js";

// The free plan allows 5,000,000 rows read a day, and the object starts again after every few
// seconds of silence: on 2026-12-27 the 262 rows each start read were most of what took the server down.
const MOST_ROWS_PER_START = 30;

// Runs `fn` and counts the rows its statements read.
function rowsRead(sql, fn) {
    const proto = Object.getPrototypeOf(sql);
    const { exec } = proto;
    const cursors = [];
    proto.exec = function (...args) {
        const cursor = exec.apply(this, args);
        cursors.push(cursor);
        return cursor;
    };
    try {
        fn();
    } finally {
        proto.exec = exec;
    }
    return cursors.reduce((n, c) => n + c.rowsRead, 0);
}

const inHub = (name, fn) => runInDurableObject(env.HUB.get(env.HUB.idFromName(name)), (hub) => fn(hub, hub.ctx.storage.sql));
const start = (hub) => new Hub(hub.ctx, hub.env);
const addAccount = (sql, name) =>
    sql.exec(
        `INSERT INTO account(username, hash, salt, avatar_url, email, email_check, token, admin, stat_agent, banned)
         VALUES(?, x'00', x'00', '', ?, ?, ?, 0, 0, 0) RETURNING user_id`,
        name, name, name, name,
    ).one().user_id;
const owned = (sql, userId) => sql.exec("SELECT COUNT(*) AS n FROM entitlement WHERE user_id=?", userId).one().n;

describe("rows read by a start of the object", () => {
    it("stay few, however many accounts there are", async () => {
        await inHub("row-reads", (hub, sql) => {
            for (let i = 0; i < 50; i++) addAccount(sql, `reader${i}`);
            const rows = rowsRead(sql, () => start(hub));
            expect(rows).toBeGreaterThan(0);
            expect(rows).toBeLessThanOrEqual(MOST_ROWS_PER_START);
        });
    });
});

describe("paid content", () => {
    it("reaches the accounts already there when the catalogue gains a label", async () => {
        await inHub("paid-content-added", (hub, sql) => {
            const userId = addAccount(sql, "early");
            expect(owned(sql, userId)).toBe(paidContent.length);
            const label = paidContent[0];
            sql.exec("DELETE FROM fzh_paid_content WHERE label=?", label);
            sql.exec("DELETE FROM entitlement WHERE label=?", label);
            sql.exec("UPDATE fzh_paid_content_done SET labels=?", paidContent.slice(1).join("\n"));
            start(hub);
            expect(owned(sql, userId)).toBe(paidContent.length);
        });
    });

    it("goes on as before on a database from before the kept list", async () => {
        await inHub("paid-content-upgrade", (hub, sql) => {
            const early = addAccount(sql, "early");
            sql.exec("DROP TABLE fzh_paid_content_done");
            start(hub);
            expect(owned(sql, early)).toBe(paidContent.length);
            expect(owned(sql, addAccount(sql, "late"))).toBe(paidContent.length);
            expect(sql.exec("SELECT labels FROM fzh_paid_content_done").one().labels).toBe(paidContent.join("\n"));
        });
    });
});
