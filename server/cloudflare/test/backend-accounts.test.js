import { beforeEach, describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { uniqueName } from "./client.js";
import { connect, createAccount, loginPayload, resetLimits, sql } from "./helpers.js";
import { http, inHub, uniqueIp, withBackendConfig } from "./http-helpers.js";

// backend/tests/test_accounts.py. The account is created in the Hub itself, so the cases about
// shadNet's registration key and shadNet being down have nothing left to test.

const CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

function newRecoveryCode() {
    const raw = Array.from(crypto.getRandomValues(new Uint8Array(25)), (b) => CODE_ALPHABET[b % 32]).join("");
    return raw.match(/.{5}/g).join("-");
}

function canonicalCode(text) {
    const code = text.toUpperCase().replaceAll("-", "").replaceAll(" ", "").replaceAll("O", "0").replaceAll("I", "1").replaceAll("L", "1");
    if (code.length !== 25 || [...code].some((c) => !CODE_ALPHABET.includes(c))) throw new Error("not a recovery code");
    return code;
}

async function derivePassword(code, onlineId) {
    const enc = new TextEncoder();
    const key = await crypto.subtle.importKey("raw", enc.encode(canonicalCode(code)), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
    const digest = new Uint8Array(await crypto.subtle.sign("HMAC", key, enc.encode(`fzh-account-v1\n${onlineId.toLowerCase()}`)));
    return btoa(String.fromCharCode(...digest)).replaceAll("+", "-").replaceAll("/", "_").replace(/=+$/, "");
}

async function register(onlineId, { ip = "198.51.100.1", code = newRecoveryCode() } = {}) {
    const password = await derivePassword(code, onlineId);
    return http("POST", "/account/v1/register", { body: { onlineId, password }, ip });
}

async function canLogIn(npid, password) {
    const client = await connect();
    const reply = await client.request(Command.Login, loginPayload({ npid, password }));
    client.close();
    return reply.error === ErrorType.NoError;
}

const accountRow = async (npid) => (await sql("SELECT username, email, avatar_url FROM account WHERE username=? COLLATE NOCASE", npid))[0];

beforeEach(async () => {
    await resetLimits();
});

describe("registration", () => {
    const cooldownOff = (fn) => withBackendConfig({ registerCooldown: 0 }, fn);

    it("creates the shadNet account", () =>
        cooldownOff(async () => {
            const name = `N_${uniqueName("o")}-7`;
            const code = newRecoveryCode();
            const r = await register(name, { code });
            expect([r.status, r.json]).toEqual([201, { onlineId: name }]);
            expect(r.text).toBe(`{"onlineId": "${name}"}`);
            expect(r.headers.get("Cache-Control")).toBe("no-store");
            expect(r.headers.get("Content-Type")).toBe("application/json; charset=utf-8");
            expect(await accountRow(name)).toEqual({
                username: name,
                email: `${name.toLowerCase()}@users.invalid`,
                avatar_url: `http://fzh.avatar/a/${name}.png`,
            });
            expect(await canLogIn(name, await derivePassword(code, name))).toBe(true);
        }));

    it("refuses reserved names", () =>
        cooldownOff(async () => {
            for (const name of ["admin", "Admin_2", "MODERATOR", "sys-tem", "FZH-team", "shadNet1", "root", "Fire_Wall"]) {
                const r = await register(name);
                expect([r.status, r.json], name).toEqual([403, { error: "reserved_name", message: "That Online ID is reserved." }]);
                expect(await accountRow(name), name).toBeUndefined();
            }
            expect((await register(`roo${uniqueName("s")}`)).status).toBe(201);
        }));

    it("refuses the extra reserved names of the configuration", () =>
        withBackendConfig({ reserved: new Set(["badname", "other"]) }, async () => {
            expect((await register("badname")).status).toBe(403);
            expect((await register("Other")).status).toBe(403);
        }));

    it("refuses a name taken in any casing", () =>
        cooldownOff(async () => {
            const name = `Falcon${uniqueName("f")}`.slice(0, 16);
            expect((await register(name)).status).toBe(201);
            const again = await register(name.toUpperCase(), { ip: "198.51.100.2" });
            expect([again.status, again.json.error]).toEqual([409, "name_taken"]);
            const client = await connect();
            const elsewhere = await createAccount(client, { npid: `Made${uniqueName("e")}` });
            client.close();
            expect((await register(elsewhere.npid.toLowerCase(), { ip: "198.51.100.3" })).json.error).toBe("name_taken");
        }));

    it("refuses bad input", async () => {
        const cases = [
            ["not json", 400, "invalid_request"],
            [[1, 2], 400, "invalid_request"],
            [{ onlineId: "Abc" }, 400, "invalid_request"],
            [{ onlineId: 5, password: "x".repeat(43) }, 400, "invalid_request"],
            [{ onlineId: "ab", password: "x".repeat(43) }, 400, "invalid_name"],
            [{ onlineId: "a".repeat(17), password: "x".repeat(43) }, 400, "invalid_name"],
            [{ onlineId: "bad name", password: "x".repeat(43) }, 400, "invalid_name"],
            [{ onlineId: "café", password: "x".repeat(43) }, 400, "invalid_name"],
            [{ onlineId: "Abcd", password: "short" }, 400, "invalid_request"],
            [{ onlineId: "Abcd", password: "+".repeat(43) }, 400, "invalid_request"],
            [{ onlineId: "Abcd", password: "x".repeat(43), pad: "y".repeat(5000) }, 413, "too_large"],
        ];
        for (const [body, status, error] of cases) {
            const r = await http("POST", "/account/v1/register", { body, ip: "198.51.100.4" });
            expect([r.status, r.json.error], JSON.stringify(body).slice(0, 60)).toEqual([status, error]);
        }
        expect(await accountRow("Abcd")).toBeUndefined();
        expect((await http("GET", "/account/v1/register")).status).toBe(405);
        expect((await http("GET", "/account/v1/register")).headers.get("Allow")).toBe("POST");
        expect((await http("POST", "/account/v1/nothing", { body: {} })).status).toBe(404);
    });

    it("limits registrations per address per day and spaces them by the cooldown", async () => {
        await withBackendConfig({ registerPerDay: 2, registerCooldown: 0 }, async () => {
            expect((await register(uniqueName("first"))).status).toBe(201);
            expect((await register(uniqueName("second"))).status).toBe(201);
            const third = await register(uniqueName("third"));
            expect([third.status, third.json.error]).toEqual([429, "rate_limited"]);
            expect(Number(third.headers.get("Retry-After"))).toBeGreaterThan(80000);
            expect(third.json.retryAfter).toBe(Number(third.headers.get("Retry-After")));
            expect((await register(uniqueName("third"), { ip: "198.51.100.9" })).status).toBe(201);
        });
        await resetLimits();
        await withBackendConfig({ registerCooldown: 60 }, async () => {
            expect((await register(uniqueName("fourth"))).status).toBe(201);
            const fifth = await register(uniqueName("fifth"));
            expect(fifth.status).toBe(429);
            const wait = Number(fifth.headers.get("Retry-After"));
            expect(wait > 0 && wait <= 61).toBe(true);
        });
    });

    it("does not count failed attempts as registrations", () =>
        withBackendConfig({ registerPerDay: 1, registerCooldown: 60 }, async () => {
            const taken = uniqueName("taken");
            expect((await register("admin")).status).toBe(403);
            expect((await register("ab")).status).toBe(400);
            expect((await register(taken, { ip: "198.51.100.5" })).status).toBe(201);
            expect((await register(taken.toUpperCase())).status).toBe(409);
            expect((await register(uniqueName("mine"))).status).toBe(201);
        }));

    it("limits registrations from all addresses together", () =>
        withBackendConfig({ registerGlobalPerHour: 2, registerCooldown: 0 }, async () => {
            expect((await register(uniqueName("one"), { ip: "203.0.113.1" })).status).toBe(201);
            expect((await register(uniqueName("two"), { ip: "203.0.113.2" })).status).toBe(201);
            expect((await register(uniqueName("three"), { ip: "203.0.113.3" })).status).toBe(429);
        }));

    it("limits the requests of one address", async () => {
        const statuses = [];
        for (let i = 0; i < 31; i++) statuses.push((await http("GET", "/account/v1/names/Nobody1")).status);
        expect(statuses.slice(0, 30)).toEqual(Array(30).fill(404));
        expect(statuses[30]).toBe(429);
        expect((await http("GET", "/account/v1/names/Nobody1", { ip: "198.51.100.77" })).status).toBe(404);
    });

    it("is closed when the configuration says so", () =>
        withBackendConfig({ registration: false }, async () => {
            const r = await register(uniqueName("someone"));
            expect([r.status, r.json.error]).toEqual([503, "registration_closed"]);
        }));
});

describe("recovery", () => {
    it("derives the contract's password", async () => {
        expect(await derivePassword("ABCDE-FGHJK-MNPQR-STVWX-YZ012", "Player_One")).toBe("jJXhJrVT4CM79WTqRKwHHabrAZAfDbx8wWs1nCbXaCc");
    });

    it("takes the code as typed", async () => {
        const code = "ABCDE-FGHJK-MNPQR-STVWX-YZ012";
        for (const typed of ["abcde fghjk mnpqr stvwx yz012", "ABCDEFGHJKMNPQRSTVWXYZ0I2", "ABCDE-FGHJK-MNPQR-STVWX-YZOL2"]) {
            expect(canonicalCode(typed)).toBe(canonicalCode(code));
            expect(await derivePassword(typed, "player_one")).toBe(await derivePassword(code, "Player_One"));
        }
        for (const bad of ["ABCDE-FGHJK", "ABCDE-FGHJK-MNPQR-STVWX-YZ01U", "ABCDE-FGHJK-MNPQR-STVWX-YZ0123"]) {
            expect(() => canonicalCode(bad)).toThrow();
        }
    });

    it("lets a new PC sign in with the name and the code", async () => {
        const name = `Grey_${uniqueName("F")}`;
        const code = newRecoveryCode();
        expect((await register(name, { code, ip: uniqueIp() })).status).toBe(201);
        const r = await http("GET", `/account/v1/names/${name.toLowerCase()}`, { ip: "192.0.2.50" });
        expect([r.status, r.json]).toEqual([200, { onlineId: name }]);
        const typed = code.toLowerCase().replaceAll("-", " ");
        expect(await canLogIn(name, await derivePassword(typed, r.json.onlineId))).toBe(true);
        expect(await canLogIn(name, await derivePassword(newRecoveryCode(), name))).toBe(false);
    });

    it("looks names up", async () => {
        const ip = uniqueIp();
        expect((await http("GET", "/account/v1/names/Unknown1", { ip })).json.error).toBe("not_found");
        expect((await http("GET", "/account/v1/names/a%20b", { ip })).json.error).toBe("invalid_name");
        expect((await http("POST", "/account/v1/names/Unknown1", { ip })).status).toBe(405);
    });

    it("keeps the name and no secret", async () => {
        const name = `Kept_${uniqueName("n")}`;
        const password = await derivePassword(newRecoveryCode(), name);
        await http("POST", "/account/v1/register", { body: { onlineId: name, password }, ip: uniqueIp() });
        const rows = await sql("SELECT * FROM backend_account WHERE online_id_lower=?", name.toLowerCase());
        expect(rows).toEqual([{ online_id_lower: name.toLowerCase(), online_id: name, created_at: rows[0].created_at }]);
        expect(rows[0].created_at).toMatch(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.000Z$/);
        const log = await inHub((hub) => hub.requestLog.lines().join("\n"));
        expect(log).toContain("/account/v1/register");
        expect(log).not.toContain(password);
    });
});

describe("import of a former server", () => {
    const KEY = "k".repeat(40);
    const send = (tables, key = KEY) => http("POST", "/admin/v1/import", { body: { tables }, headers: { Authorization: `Bearer ${key}` } });
    const withKey = async (run) => {
        await inHub((hub) => {
            hub.env.IMPORT_KEY = KEY;
        });
        try {
            return await run();
        } finally {
            await inHub((hub) => {
                delete hub.env.IMPORT_KEY;
            });
        }
    };

    it("does not exist without the secret, and wants it", async () => {
        expect((await send({})).status).toBe(404);
        await withKey(async () => {
            expect((await send({}, "x".repeat(40))).status).toBe(401);
            expect((await http("PUT", "/admin/v1/import", { headers: { Authorization: `Bearer ${KEY}` } })).status).toBe(405);
            const columns = (await http("GET", "/admin/v1/import", { headers: { Authorization: `Bearer ${KEY}` } })).json.tables;
            expect(columns.backend_avatar).toEqual(["online_id_lower", "data", "updated_at"]);
            expect(columns.account).toContain("user_id");
            expect(columns.migration).toBeUndefined();
            expect((await send({})).json).toEqual({ tables: {} });
        });
    });

    it("adds rows with their ids, skips the ones already there and refuses what it does not know", async () => {
        const client = await connect();
        const existing = await createAccount(client);
        const [stored] = await sql("SELECT * FROM account WHERE username=?", existing.npid);
        const blob = (v) => (v instanceof ArrayBuffer ? { base64: btoa(String.fromCharCode(...new Uint8Array(v))) } : v);
        const row = Object.fromEntries(Object.entries(stored).map(([k, v]) => [k, blob(v)]));
        const npid = uniqueName();
        const imported = { ...row, user_id: row.user_id + 1000, username: npid, email: `${npid}@example.com`, email_check: `${npid}@example.com`, token: `${npid}-token` };
        await withKey(async () => {
            const tables = {
                account: [imported, row],
                backend_account: [{ online_id_lower: npid.toLowerCase(), online_id: npid, created_at: "2026-11-01T00:00:00Z" }],
                backend_avatar: [{ online_id_lower: npid.toLowerCase(), data: { base64: btoa("PNG!") }, updated_at: 5 }],
                score: [{ communication_id: "NPWR00000", board_id: 77, user_id: row.user_id + 1000, character_id: 0, score: 5, timestamp: { int: "63930975181162711" } }],
            };
            const r = await send(tables);
            expect([r.status, r.json]).toEqual([
                200,
                {
                    tables: {
                        account: { added: 1, skipped: 1 },
                        backend_account: { added: 1, skipped: 0 },
                        backend_avatar: { added: 1, skipped: 0 },
                        score: { added: 1, skipped: 0 },
                    },
                },
            ]);
            expect((await send(tables)).json.tables.account).toEqual({ added: 0, skipped: 2 });
            const avatar = [{ online_id_lower: npid.toLowerCase(), data: { base64: btoa("PNG!") }, updated_at: 6 }];
            await http("POST", "/admin/v1/import", { body: { tables: { backend_avatar: avatar }, replace: true }, headers: { Authorization: `Bearer ${KEY}` } });
            expect(await sql("SELECT updated_at FROM backend_avatar WHERE online_id_lower=?", npid.toLowerCase())).toEqual([{ updated_at: 6 }]);
            const other = uniqueName();
            const bad = await send({ account: [{ ...imported, user_id: row.user_id + 2000, username: other, nonsense: 1 }] });
            expect([bad.status, bad.json.error]).toEqual([400, "import_failed"]);
            expect((await send({ migration: [{ version: 99 }] })).status).toBe(400);
            expect(await sql("SELECT user_id FROM account WHERE username=?", other)).toEqual([]);
        });
        expect((await sql("SELECT user_id FROM account WHERE username=?", npid))[0].user_id).toBe(row.user_id + 1000);
        expect(new TextDecoder().decode(new Uint8Array((await sql("SELECT data FROM backend_avatar WHERE online_id_lower=?", npid.toLowerCase()))[0].data))).toBe("PNG!");
        expect(await sql("SELECT CAST(timestamp AS TEXT) AS t FROM score WHERE board_id=77 AND user_id=?", row.user_id + 1000)).toEqual([{ t: "63930975181162711" }]);
        // The imported account signs in with the password of the row it was copied from.
        const login = await client.request(Command.Login, loginPayload({ npid, password: existing.password }));
        expect(login.error).toBe(ErrorType.NoError);
        client.close();
    });
});
