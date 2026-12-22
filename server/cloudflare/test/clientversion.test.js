import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { UPDATE_MESSAGE, parseVersion, tooOld } from "../src/clientversion.js";
import { Command, ErrorType, Notification } from "../src/protocol.js";
import { decodeBody, shadnet } from "./client.js";
import { closeAll, connect, expectNotification, expectQuiet, loginPayload, newAccount, signIn, waitOffline } from "./helpers.js";
import { http, inHub } from "./http-helpers.js";

const KEY = "v".repeat(40);
const setMinimum = async (minVersion) => expect((await http("PUT", "/admin/v1/flags", { body: { minVersion }, headers: { Authorization: `Bearer ${KEY}` } })).status).toBe(200);
const login = (client, account, fields = {}) => client.request(Command.Login, loginPayload({ npid: account.npid, password: account.password, ...fields }));

beforeEach(() => inHub((hub) => void (hub.env.IMPORT_KEY = KEY)));
afterEach(() =>
    inHub((hub) => {
        hub.flags.set("minVersion", "");
        delete hub.env.IMPORT_KEY;
    }),
);

describe("versions", () => {
    it("are three numbers", () => {
        expect(parseVersion("0.9.0")).toEqual([0, 9, 0]);
        for (const bad of ["", "1", "1.0", "1.2.3.4", "v1.2.3", "1.2.x", " 1.2.3", "1.2.3-beta", "12345.0.0", null, 9]) expect(parseVersion(bad), String(bad)).toBeNull();
    });

    it("compare number by number, and none is the oldest", () => {
        for (const [own, minimum, old] of [
            ["0.9.0", "0.9.0", false],
            ["0.8.9", "0.9.0", true],
            ["0.10.0", "0.9.0", false],
            ["1.0.0", "0.99.99", false],
            ["0.9.1", "0.9.2", true],
            ["", "0.0.1", true],
            ["nonsense", "0.9.0", true],
            ["", "", false],
        ]) {
            expect(tooOld(own, minimum), `${own} against ${minimum}`).toBe(old);
        }
    });
});

describe("the minimum version", () => {
    it("lets everybody in at first", async () => {
        const account = await newAccount();
        const client = await signIn(account);
        closeAll(client);
        await waitOffline(account.npid);
        closeAll(await signIn(account, { clientVersion: "0.1.0" }));
    });

    it("turns away who is older, saying which version it takes", async () => {
        const account = await newAccount();
        await setMinimum("0.9.0");
        for (const fields of [{}, { clientVersion: "0.8.7" }, { clientVersion: "0.8.7", titleId: "CUSA11182" }]) {
            const client = await connect();
            const reply = await login(client, account, fields);
            expect(reply.error).toBe(ErrorType.ClientTooOld);
            const said = { reason: 1, message: UPDATE_MESSAGE, version: fields.clientVersion ?? "", minimum: "0.9.0" };
            expect(decodeBody(shadnet.NotifyClientRejected, reply)).toMatchObject(said);
            // Before the reply: older clients only read the notification, and close after the reply.
            const told = await expectNotification(client, Notification.ClientRejected, shadnet.NotifyClientRejected);
            expect(told.body).toMatchObject(said);
            expect(told.seq).toBeLessThan(reply.seq);
            closeAll(client);
        }
        const client = await connect();
        expect((await login(client, account, { clientVersion: "0.9.0" })).error).toBe(ErrorType.NoError);
        closeAll(client);
    });

    it("is not told apart from a wrong password", async () => {
        const account = await newAccount();
        await setMinimum("0.9.0");
        const client = await connect();
        expect((await login(client, { ...account, password: "wrong" })).error).toBe(ErrorType.ClientTooOld);
        expect((await login(client, { ...account, password: "wrong" }, { clientVersion: "1.0.0" })).error).toBe(ErrorType.LoginInvalidPassword);
        closeAll(client);
    });

    it("reaches the launchers that are connected, not the games", async () => {
        const [old, current, playing] = [await newAccount(), await newAccount(), await newAccount()];
        const oldLauncher = await signIn(old, { clientVersion: "0.8.0" });
        const launcher = await signIn(current, { clientVersion: "0.9.0" });
        const game = await signIn(playing, { clientVersion: "0.8.0", titleId: "CUSA11182" });
        await setMinimum("0.9.0");
        const told = await expectNotification(oldLauncher, Notification.ClientRejected, shadnet.NotifyClientRejected);
        expect(told.body).toMatchObject({ version: "0.8.0", minimum: "0.9.0" });
        expect((await oldLauncher.closed).code).toBe(1000);
        await expectQuiet(launcher);
        await expectQuiet(game);
        closeAll(launcher, game);
    });

    it("lets a game that lost its connection come back", async () => {
        const account = await newAccount();
        const game = await connect();
        const reply = decodeBody(shadnet.LoginReply, await login(game, account, { clientVersion: "0.9.0", titleId: "CUSA11182", features: 7 }));
        await setMinimum("1.0.0");
        closeAll(game);
        await waitOffline(account.npid);
        const back = await connect();
        const again = await login(back, account, { clientVersion: "0.9.0", titleId: "CUSA11182", features: 7, resumeToken: reply.resumeToken });
        expect(decodeBody(shadnet.LoginReply, again).resumed).toBe(true);
        closeAll(back);
    });

    it("is a flag only the operator sets, and only to a version", async () => {
        const put = (minVersion, key = KEY) => http("PUT", "/admin/v1/flags", { body: { minVersion }, headers: { Authorization: `Bearer ${key}` } });
        for (const bad of ["1", "1.0", 1, true, null, "v1.0.0"]) expect((await put(bad)).status, String(bad)).toBe(400);
        expect((await put("1.0.0", "x".repeat(40))).status).toBe(401);
        expect((await put("1.0.0")).json).toMatchObject({ minVersion: "1.0.0", doubleXp: false });
        // As stored, also once read again.
        await inHub((hub) => void (hub.flags.cached = null));
        expect((await put("1.10.0")).json).toMatchObject({ minVersion: "1.10.0" });
        expect((await put("")).json).toMatchObject({ minVersion: "" });
    });
});
