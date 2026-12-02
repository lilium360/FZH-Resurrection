import { evictDurableObject, runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { decodeBody, hubStub, shadnet } from "./client.js";
import { call, closeAll, connect, expectQuiet, loggedIn, loginPayload, newAccount, ok, sql, waitOffline } from "./helpers.js";
import { Event, createRoom, joinRoom, newTitle, num, player, roomEvent, search } from "./matching-helpers.js";
import { blobBody, comIdPayload, concat, newComId, okCom, player as storagePlayer, send, u32 } from "./storage-helpers.js";

describe("hibernation", () => {
    it("keeps signed-in sockets signed in after the object is evicted", async () => {
        const account = await newAccount();
        const { client } = await loggedIn(account);
        const anonymous = await connect();

        const stub = hubStub();
        await runInDurableObject(stub, (hub) => {
            hub.marker = "before eviction";
        });
        await evictDurableObject(stub);
        expect(await runInDurableObject(stub, (hub) => hub.marker)).toBeUndefined();

        const features = await client.request(Command.GetServerFeatures, new Uint8Array(0));
        expect(features.error).toBe(ErrorType.NoError);

        const second = await connect();
        const reply = await second.request(Command.Login, loginPayload({ npid: account.npid, password: account.password }));
        expect(reply.error).toBe(ErrorType.LoginAlreadyLoggedIn);

        expect((await anonymous.request(Command.GetServerFeatures, new Uint8Array(0))).error).toBe(ErrorType.Unauthorized);

        for (const c of [client, second, anonymous]) c.close();
    });

    it("keeps rooms, contexts and reported addresses across an eviction", async () => {
        const title = newTitle();
        const a = await player(title, { ctxId: 31 });
        await ok(a, Command.SetSignalingAddr, shadnet.SetSignalingAddrRequest, { addr: "203.0.113.20", port: 1234 });
        const { roomId } = await createRoom(a, { worldId: 1, externalSearchIntAttrs: [{ attrId: 0x4c, attrValue: 3 }] });

        const stub = hubStub();
        await runInDurableObject(stub, (hub) => {
            hub.marker = "before eviction";
        });
        await evictDurableObject(stub);
        expect(await runInDurableObject(stub, (hub) => hub.marker)).toBeUndefined();

        const b = await player(title, { ctxId: 32 });
        const found = await search(b, { worldId: 1, intFilters: [{ op: 1, attrId: 0x4c, attrValue: 3 }] });
        expect(found.rooms.map((r) => num(r.roomId))).toEqual([num(roomId)]);
        const joined = await joinRoom(b, roomId);
        expect(joined.details.members.map((m) => [m.npid, m.memberId, m.isOwner, m.addr, m.port])).toEqual([
            [a.npid, 0x11, true, "203.0.113.20", 1234],
            [b.npid, 0x22, false, "", 0],
        ]);
        const ev = await roomEvent(a);
        expect(ev.body).toMatchObject({ ctxId: 32, event: Event.MemberJoined });
        expect(ev.body.member.npid).toBe(b.npid);
        const infos = await call(b, Command.RequestSignalingInfos, shadnet.RequestSignalingInfosRequest, { targetNpid: a.npid });
        expect(decodeBody(shadnet.RequestSignalingInfosReply, infos)).toMatchObject({ targetIp: "203.0.113.20", targetPort: 1234 });

        await evictDurableObject(stub);
        // a's context and room survive in its socket attachment: dropping it still leaves the room.
        a.close();
        const left = await roomEvent(b);
        expect(left.body).toMatchObject({ ctxId: 31, event: Event.MemberLeft });
        const list = await ok(
            b,
            Command.GetRoomMemberDataExternalList,
            shadnet.GetRoomMemberDataExternalListRequest,
            { roomId },
            shadnet.GetRoomMemberDataExternalListReply,
        );
        expect(list.members.map((m) => [m.npid, m.role])).toEqual([[b.npid, 2]]);
        b.close();
    });

    it("drops room members whose sockets are gone when the rooms are next read", async () => {
        const title = newTitle();
        const a = await player(title);
        const b = await player(title);
        const { roomId } = await createRoom(a);
        await joinRoom(b, roomId);
        await roomEvent(a);
        // b leaves no trace of its membership in its session, as after a restart.
        await ok(b, Command.ContextStop, shadnet.ContextStopRequest, {});
        b.close();
        await waitOffline(b.npid);

        await evictDurableObject(hubStub());
        const c = await player(title);
        expect((await search(c)).rooms[0]).toMatchObject({ curMembers: 1, ownerNpid: a.npid });
        await expectQuiet(a);
        const [row] = await sql("SELECT data FROM matching_room WHERE room_id=?", num(roomId));
        expect(JSON.parse(row.data).members.map((m) => m.npid)).toEqual([a.npid]);
        closeAll(a, c);
    });

    it("keeps scores, TUS slots and pending authorization codes across an eviction", async () => {
        const comId = newComId();
        const [a, b] = [await storagePlayer(), await storagePlayer()];
        const record = (client, score) => send(client, Command.RecordScore, comId, shadnet.RecordScoreRequest, { boardId: 1, score });
        expect((await record(a, 50)).error).toBe(ErrorType.NoError);
        expect((await record(b, 70)).error).toBe(ErrorType.NoError);
        const data = new Uint8Array(1500000).map((_, i) => i % 251);
        const attach = await a.request(
            Command.RecordScoreData,
            concat(comIdPayload(comId, shadnet.RecordScoreGameDataRequest, { boardId: 1, score: 50 }), u32(data.length), data),
        );
        expect(attach.error).toBe(ErrorType.NoError);
        await okCom(a, Command.TusSetMultiSlotVariable, comId, shadnet.TusSetMultiSlotVariableRequest, { slotIds: [1], values: ["-9007199254740993"] });
        await okCom(a, Command.TusSetData, comId, shadnet.TusSetDataRequest, { slotId: 2, data: new Uint8Array([4, 5, 6]) });
        const { code } = await ok(a, Command.GetAuthorizationCode, shadnet.GetAuthorizationCodeRequest, { clientId: "c" }, shadnet.GetAuthorizationCodeReply);

        const ranking = async () => {
            const r = await okCom(b, Command.GetScoreRange, comId, shadnet.GetScoreRangeRequest, { boardId: 1, startRank: 1, numRanks: 10 }, shadnet.GetScoreResponse);
            return r.rankArray.map((e) => [e.npId, num(e.score), e.rank, e.hasGameData]);
        };
        const before = await ranking();
        expect(before.map((e) => e[0]).sort()).toEqual([a.npid, b.npid].sort());

        await evictDurableObject(hubStub());
        expect(await ranking()).toEqual(before);
        const stored = await send(b, Command.GetScoreData, comId, shadnet.GetScoreGameDataRequest, { boardId: 1, npId: a.npid });
        const body = blobBody(stored);
        expect(body.length).toBe(data.length);
        expect(body.every((v, i) => v === data[i])).toBe(true);
        expect((await record(a, 50)).error).toBe(ErrorType.NoError);

        const vars = await okCom(b, Command.TusGetMultiSlotVariable, comId, shadnet.TusGetMultiSlotVariableRequest, { ownerNpId: a.npid, slotIds: [1] }, shadnet.TusVariableResponse);
        expect(vars.variables[0].variable.toString()).toBe("-9007199254740993");
        const tus = await okCom(b, Command.TusGetData, comId, shadnet.TusGetDataRequest, { ownerNpId: a.npid, slotId: 2 }, shadnet.TusGetDataResponse);
        expect([...tus.data]).toEqual([4, 5, 6]);

        expect(await runInDurableObject(hubStub(), (hub) => hub.authCodes.redeem(code))).toMatchObject({ clientId: "c" });
        closeAll(a, b);
    });
});
