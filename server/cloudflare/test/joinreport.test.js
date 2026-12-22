import { exports } from "cloudflare:workers";
import { describe, expect, it } from "vitest";
import { MAX_REPORTS_PER_SESSION } from "../src/joinreport.js";
import { Command, ErrorType } from "../src/protocol.js";
import { shadnet } from "./client.js";
import { call, closeAll, ok, sql } from "./helpers.js";
import { inHub } from "./http-helpers.js";
import { newTitle, player } from "./matching-helpers.js";

const today = async () => (await exports.Status.joinReportStats(1))[0];
const HELD = { result: "ok", closedBy: "nobody", cause: "", route: "direct", nat: "same", roomMs: 90, connectedMs: 2700, lastedMs: 27000, connections: 2 };
const report = (client, fields = {}) => ok(client, Command.ReportJoin, shadnet.ReportJoinRequest, { ...HELD, ...fields });

describe("join reports", () => {
    it("counts how the joins of a day went, without saying whose they were", async () => {
        const guest = await player(newTitle());
        const before = await today();
        await report(guest);
        await report(guest, { connectedMs: 7300, route: "relay", nat: "varies" });
        await report(guest, { result: "failed", closedBy: "peer", cause: "left", lastedMs: 2100, message: true });
        await report(guest, { result: "failed", closedBy: "us", cause: "room_destroyed" });
        await report(guest, { result: "no_connection", route: "", connections: 0 });

        const after = await today();
        const grown = Object.fromEntries(Object.keys(after).filter((k) => typeof after[k] === "number").map((k) => [k, after[k] - (before[k] ?? 0)]));
        expect(grown).toMatchObject({ held: 2, failed: 2, closedByHost: 1, closedByGuest: 1, noConnection: 1, relayed: 1, natVaries: 1, refused: 0 });
        expect(after.averageConnectMs).toBeGreaterThan(0);
        const [row] = await sql("SELECT * FROM join_report LIMIT 1");
        expect(Object.keys(row).sort()).toEqual(
            ["at", "cause", "closed_by", "connected_ms", "connections", "lasted_ms", "message", "nat", "result", "room_ms", "route"],
        );
        closeAll(guest);
    });

    it("refuses words it does not know and keeps the connection", async () => {
        const guest = await player(newTitle());
        for (const fields of [{ result: "won" }, { closedBy: "the host" }, { cause: "it's over" }, { route: "tcp" }, { nat: "" }]) {
            const { error } = await call(guest, Command.ReportJoin, shadnet.ReportJoinRequest, { ...HELD, ...fields });
            expect(error).toBe(ErrorType.InvalidInput);
        }
        await report(guest);
        closeAll(guest);
    });

    it("stops counting a session that reports too much", async () => {
        const guest = await player(newTitle());
        for (let i = 0; i < MAX_REPORTS_PER_SESSION; i++) await report(guest);
        const { error } = await call(guest, Command.ReportJoin, shadnet.ReportJoinRequest, HELD);
        expect(error).toBe(ErrorType.TooSoon);
        closeAll(guest);
    });

    it("forgets a report after 90 days", async () => {
        const now = 2_000_000_000;
        const left = await inHub((hub) => {
            hub.joinReports.prunedAt = 0;
            hub.joinReports.record({ ...HELD, message: false }, now - 91 * 86400);
            hub.joinReports.prunedAt = 0;
            hub.joinReports.record({ ...HELD, message: false }, now);
            return hub.joinReports.sql.exec("SELECT COUNT(*) AS n FROM join_report WHERE at = ?", now - 91 * 86400).one().n;
        });
        expect(left).toBe(0);
    });
});
