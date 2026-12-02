import { runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { ACCESS_TOKEN_LIFETIME, AUTH_CODE_LIFETIME, MAX_OUTSTANDING_PER_USER } from "../src/authcodes.js";
import { Command, ErrorType } from "../src/protocol.js";
import { decodeBody, hubStub, shadnet } from "./client.js";
import { errorOf, newAccount, ok, signIn, sql, waitOffline } from "./helpers.js";
import { num, player } from "./storage-helpers.js";

const code = (client, fields) =>
    ok(client, Command.GetAuthorizationCode, shadnet.GetAuthorizationCodeRequest, fields, shadnet.GetAuthorizationCodeReply);

const inHub = (fn) => runInDurableObject(hubStub(), (hub) => fn(hub));

describe("GetToken", () => {
    it("returns the account's token, user id and npid", async () => {
        const a = await player();
        const reply = await a.request(Command.GetToken, new Uint8Array(0));
        expect(reply.error).toBe(ErrorType.NoError);
        const body = decodeBody(shadnet.GetTokenReply, reply);
        const [row] = await sql("SELECT token FROM account WHERE user_id=?", a.userId);
        expect(row.token).toMatch(/^[A-Za-z0-9]+$/);
        expect({ token: body.token, userId: num(body.userId), npid: body.npid }).toEqual({ token: row.token, userId: a.userId, npid: a.npid });
        a.close();
    });

    it("answers DbFail when the account has no token", async () => {
        const a = await player();
        await sql("UPDATE account SET token='' WHERE user_id=?", a.userId);
        expect((await a.request(Command.GetToken, new Uint8Array(0))).error).toBe(ErrorType.DbFail);
        a.close();
    });
});

describe("GetAuthorizationCode", () => {
    it("issues a single-use code bound to the title of the session", async () => {
        const a = await player({ titleId: "CUSA12345_00" });
        const reply = await code(a, { clientId: "client-1", scope: "psn:s2s" });
        expect(reply.code).toMatch(/^[A-Za-z0-9]{6}$/);
        expect(reply.expiresIn).toBe(AUTH_CODE_LIFETIME);

        const [row] = await sql("SELECT user_id, client_id, scope, np_title_id, issued_at, expires_at FROM auth_code WHERE code=?", reply.code);
        expect(row).toMatchObject({ user_id: a.userId, client_id: "client-1", scope: "psn:s2s", np_title_id: "CUSA12345_00" });
        expect(row.expires_at - row.issued_at).toBe(AUTH_CODE_LIFETIME);

        const grant = await inHub((hub) => hub.authCodes.redeem(reply.code));
        expect(grant).toMatchObject({ userId: a.userId, clientId: "client-1", scope: "psn:s2s", npTitleId: "CUSA12345_00" });
        expect(await inHub((hub) => hub.authCodes.redeem(reply.code))).toBeNull();
        a.close();
    });

    it("falls back to the title of the last login when the session has none", async () => {
        const account = await newAccount();
        const first = await signIn(account, { titleId: "CUSA00001_00" });
        first.close();
        await waitOffline(account.npid);
        const again = await signIn(account);
        const reply = await code(again, { clientId: "c" });
        const [row] = await sql("SELECT np_title_id FROM auth_code WHERE code=?", reply.code);
        expect(row.np_title_id).toBe("CUSA00001_00");
        again.close();
    });

    it("refuses a bad client id or scope", async () => {
        const a = await player();
        const err = (fields) => errorOf(a, Command.GetAuthorizationCode, shadnet.GetAuthorizationCodeRequest, fields);
        expect(await err({ clientId: "" })).toBe(ErrorType.InvalidInput);
        expect(await err({ clientId: "x".repeat(129) })).toBe(ErrorType.InvalidInput);
        expect(await err({ clientId: "é".repeat(65) })).toBe(ErrorType.InvalidInput);
        expect(await err({ clientId: "c", scope: "s".repeat(1025) })).toBe(ErrorType.InvalidInput);
        expect((await code(a, { clientId: "x".repeat(128), scope: "s".repeat(1024) })).code).toHaveLength(6);
        a.close();
    });

    it("answers TooSoon past the outstanding limit until a code is used or expires", async () => {
        const a = await player();
        const codes = [];
        for (let i = 0; i < MAX_OUTSTANDING_PER_USER; i++) codes.push((await code(a, { clientId: "c" })).code);
        expect(new Set(codes).size).toBe(MAX_OUTSTANDING_PER_USER);
        expect(await errorOf(a, Command.GetAuthorizationCode, shadnet.GetAuthorizationCodeRequest, { clientId: "c" })).toBe(ErrorType.TooSoon);

        expect(await inHub((hub) => hub.authCodes.redeem(codes[0]))).not.toBeNull();
        await code(a, { clientId: "c" });

        await sql("UPDATE auth_code SET expires_at=? WHERE code=?", Math.floor(Date.now() / 1000) - 1, codes[1]);
        expect(await inHub((hub) => hub.authCodes.redeem(codes[1]))).toBeNull();
        expect(await sql("SELECT 1 FROM auth_code WHERE code=?", codes[1])).toEqual([]);
        await code(a, { clientId: "c" });
        a.close();
    });

    it("turns a redeemed grant into an access token that expires", async () => {
        const a = await player();
        const { code: c } = await code(a, { clientId: "c", scope: "s" });
        const now = Math.floor(Date.now() / 1000);
        const token = await inHub((hub) => hub.authCodes.issueAccessToken(hub.authCodes.redeem(c), now));
        expect(token).toMatch(/^[0-9a-f-]{36}$/);
        expect(await inHub((hub) => hub.authCodes.findAccessToken(token, now))).toMatchObject({ userId: a.userId, clientId: "c", scope: "s" });
        expect(await inHub((hub) => hub.authCodes.findAccessToken(token, now + ACCESS_TOKEN_LIFETIME))).toBeNull();
        expect(await inHub((hub) => hub.authCodes.findAccessToken("unknown", now))).toBeNull();
        a.close();
    });
});
