import { runInDurableObject } from "cloudflare:test";
import { describe, expect, it } from "vitest";
import { Command, ErrorType, HEADER_SIZE } from "../src/protocol.js";
import { hubStub, shadnet } from "./client.js";
import { call, closeAll, ok, userIdOf } from "./helpers.js";
import { HIDDEN, createRoom, joinRoom, newTitle, num, player, roomEvent, search } from "./matching-helpers.js";

const bytes = (...v) => new Uint8Array(v);
const ids = (reply) => reply.rooms.map((r) => num(r.roomId));

const worldList = (client, serverId = 0) =>
    ok(client, Command.GetWorldInfoList, shadnet.GetWorldInfoListRequest, { serverId }, shadnet.GetWorldInfoListReply);
const worldsOf = (reply) =>
    reply.worlds.map((w) => [w.worldId, w.lobbiesNum, w.maxLobbyMembers, w.lobbyMembersNum, w.roomsNum, w.roomMembersNum]);

describe("SearchRoom", () => {
    it("lists a world's rooms of the caller's title in creation order", async () => {
        const title = newTitle();
        const a = await player(title);
        const r1 = num((await createRoom(a, { worldId: 1 })).roomId);
        const r2 = num((await createRoom(a, { worldId: 2 })).roomId);
        const r3 = num((await createRoom(a, { worldId: 1 })).roomId);
        expect(ids(await search(a, { worldId: 1 }))).toEqual([r1, r3]);
        expect(ids(await search(a, { worldId: 2 }))).toEqual([r2]);
        expect(ids(await search(a, { worldId: 0, lobbyId: 0 }))).toEqual([]);

        const other = await player(newTitle());
        expect(ids(await search(other, { worldId: 1 }))).toEqual([]);
        closeAll(a, other);
    });

    it("finds rooms without a world by lobby", async () => {
        const a = await player(newTitle());
        // World 65536 is 0 once stored in the session (u16), so the next room has no world.
        await createRoom(a, { worldId: 65536 });
        const inLobby = await createRoom(a, { worldId: 0, lobbyId: 9 });
        expect(inLobby).toMatchObject({ worldId: 0, lobbyId: 9 });
        expect(ids(await search(a, { worldId: 0, lobbyId: 9 }))).toEqual([num(inLobby.roomId)]);
        expect(ids(await search(a, { worldId: 0, lobbyId: 8 }))).toEqual([]);
        a.close();
    });

    it("applies the flag, integer and binary filters", async () => {
        const a = await player(newTitle());
        const make = async (flags, value, bin) =>
            num(
                (
                    await createRoom(a, {
                        flags,
                        externalSearchIntAttrs: value === null ? [] : [{ attrId: 0x4e, attrValue: value }],
                        externalSearchBinAttrs: bin === null ? [] : [{ attrId: 0x54, data: bin }],
                    })
                ).roomId,
            );
        const r1 = await make(0x1, 5, bytes(1));
        const r2 = await make(0x3, 10, bytes(2));
        const r3 = await make(0x1, null, null);
        await make(HIDDEN | 0x1, 5, bytes(1));

        expect(ids(await search(a))).toEqual([r1, r2, r3]);
        expect(ids(await search(a, { flagFilter: 0x2, flagAttr: 0x2 }))).toEqual([r2]);
        expect(ids(await search(a, { flagFilter: 0x2, flagAttr: 0 }))).toEqual([r1, r3]);
        // NAT_TYPE_RESTRICTION is left out of the comparison.
        expect(ids(await search(a, { flagFilter: 0x04000002, flagAttr: 0x04000000 }))).toEqual([r1, r3]);

        const int = (op, attrValue, attrId = 0x4e) => search(a, { intFilters: [{ op, attrId, attrValue }] }).then(ids);
        expect(await int(1, 5)).toEqual([r1]);
        expect(await int(2, 5)).toEqual([r2, r3]);
        expect(await int(3, 10)).toEqual([r1, r3]);
        expect(await int(4, 10)).toEqual([r1, r2, r3]);
        expect(await int(5, 5)).toEqual([r2]);
        expect(await int(6, 5)).toEqual([r1, r2]);
        expect(await int(7, 5)).toEqual([]);
        expect(await int(1, 5, 0)).toEqual([r1, r2, r3]);
        expect(await int(1, 5, 0x60)).toEqual([]);

        const bin = (op, data, attrId = 0x54) => search(a, { binFilters: [{ op, attrId, data }] }).then(ids);
        expect(await bin(1, bytes(2))).toEqual([r2]);
        expect(await bin(2, bytes(2))).toEqual([r1, r3]);
        expect(await bin(1, bytes())).toEqual([r3]);
        expect(await bin(3, bytes(9))).toEqual([r1, r2, r3]);
        expect(await bin(1, bytes(2), 0x55)).toEqual([]);
        expect(await bin(1, bytes(2), 0)).toEqual([r1, r2, r3]);
        a.close();
    });

    it("pages results and filters the returned attributes", async () => {
        const a = await player(newTitle());
        const rooms = [];
        for (let i = 0; i < 3; i++) {
            rooms.push(
                num(
                    (
                        await createRoom(a, {
                            externalSearchIntAttrs: [{ attrId: 0x4c, attrValue: i }, { attrId: 0x4d, attrValue: 7 }],
                            externalBinAttrs: [{ attrId: 0x55, data: bytes(i) }],
                        })
                    ).roomId,
                ),
            );
        }
        const page = await search(a, { rangeFilterStart: 2, rangeFilterMax: 1, attrIds: [0x4d] });
        expect(ids(page)).toEqual([rooms[1]]);
        expect(page).toMatchObject({ rangeStart: 2, rangeTotal: 3, rangeResult: 1 });
        expect(page.rooms[0].externalSearchIntAttrs.map((x) => x.attrId)).toEqual([0x4d]);
        expect(page.rooms[0].externalBinAttrs).toEqual([]);

        const all = await search(a, { rangeFilterStart: 0, rangeFilterMax: 0 });
        expect(all).toMatchObject({ rangeStart: 1, rangeTotal: 3, rangeResult: 3 });
        expect(all.rooms[2].externalSearchIntAttrs.map((x) => [x.attrId, x.attrValue])).toEqual([
            [0x4c, 2],
            [0x4d, 7],
        ]);
        const past = await search(a, { rangeFilterStart: 9 });
        expect(past).toMatchObject({ rangeStart: 9, rangeTotal: 3, rangeResult: 0 });
        a.close();
    });

    it("shares rooms between the titles of one group", async () => {
        const a = await player("CUSA00207");
        const b = await player("CUSA03179");
        const { roomId } = await createRoom(a, { worldId: 1 });
        expect(ids(await search(b, { worldId: 1 }))).toContain(num(roomId));
        await joinRoom(b, roomId);
        await ok(b, Command.LeaveRoom, shadnet.LeaveRoomRequest, { roomId });
        await ok(a, Command.LeaveRoom, shadnet.LeaveRoomRequest, { roomId });
        closeAll(a, b);
    });
});

describe("GetRoomDataExternalList and GetRoomMemberDataExternalList", () => {
    it("return the requested rooms in order and the members with their roles", async () => {
        const title = newTitle();
        const a = await player(title);
        const b = await player(title);
        const r1 = (await createRoom(a)).roomId;
        const r2 = (await createRoom(b)).roomId;
        await joinRoom(b, r1);
        await roomEvent(a);
        const list = await ok(
            a,
            Command.GetRoomDataExternalList,
            shadnet.GetRoomDataExternalListRequest,
            { roomIds: [r2, 999999999, r1, r2] },
            shadnet.GetRoomDataExternalListReply,
        );
        expect(ids(list)).toEqual([num(r2), num(r1), num(r2)]);
        expect(list.rooms[1]).toMatchObject({ curMembers: 2, ownerNpid: a.npid });

        const m = await ok(
            b,
            Command.GetRoomMemberDataExternalList,
            shadnet.GetRoomMemberDataExternalListRequest,
            { roomId: r1 },
            shadnet.GetRoomMemberDataExternalListReply,
        );
        expect(m.members.map((x) => [x.npid, x.memberId, num(x.accountId), x.platform, x.role])).toEqual([
            [a.npid, 0x11, await userIdOf(a.npid), 3, 2],
            [b.npid, 0x22, await userIdOf(b.npid), 3, 1],
        ]);
        expect(num(m.members[0].joinDate)).toBeGreaterThan(0);
        closeAll(a, b);
    });
});

describe("user info", () => {
    it("SetUserInfo stores attributes per title that GetUserInfoList returns", async () => {
        const title = newTitle();
        const a = await player(title);
        const b = await player(title);
        const c = await player(title);
        const [aId, bId] = [await userIdOf(a.npid), await userIdOf(b.npid)];

        const set = await call(a, Command.SetUserInfo, shadnet.SetUserInfoRequest, {
            serverId: 1,
            userBinAttrs: [{ attrId: 0x5f, data: bytes(1) }, { attrId: 0x60, data: bytes(2) }],
        });
        expect([set.error, set.size]).toEqual([ErrorType.NoError, HEADER_SIZE + 1 + 4]);

        const { roomId } = await createRoom(b);
        await joinRoom(c, roomId);
        await roomEvent(b);

        const get = (client, npids, attrIds = []) =>
            ok(client, Command.GetUserInfoList, shadnet.GetUserInfoListRequest, { npids, attrIds }, shadnet.GetUserInfoListReply);
        const view = (r) => r.users.map((u) => [u.npid, num(u.accountId), u.platform, u.userBinAttrs.map((x) => [x.attrId, [...x.data]])]);

        expect(view(await get(a, [a.npid, b.npid, "nobody"]))).toEqual([
            [a.npid, aId, 3, [[0x5f, [1]], [0x60, [2]]]],
            [b.npid, 0, 0, []],
            ["nobody", 0, 0, []],
        ]);
        // From b's room: account ids of its members; a's attributes without its account id.
        expect(view(await get(c, [b.npid, a.npid], [0x60]))).toEqual([
            [b.npid, bId, 3, []],
            [a.npid, 0, 0, [[0x60, [2]]]],
        ]);

        await ok(a, Command.SetUserInfo, shadnet.SetUserInfoRequest, { userBinAttrs: [] });
        expect(view(await get(a, [a.npid]))).toEqual([[a.npid, aId, 3, []]]);
        const other = await player(newTitle());
        expect(view(await get(other, [a.npid]))).toEqual([[a.npid, 0, 0, []]]);
        closeAll(a, b, c, other);
    });
});

describe("GetWorldInfoList", () => {
    it("lists the configured worlds of the title's group with live counts", async () => {
        const a = await player("CUSA00900");
        const b = await player("CUSA00208");
        const before = worldsOf(await worldList(a))[0];
        const { roomId } = await createRoom(a, { worldId: 1 });
        await joinRoom(b, roomId);
        expect(worldsOf(await worldList(b))).toEqual([[1, 0, 0, 0, before[4] + 1, before[5] + 2]]);
        expect(worldsOf(await worldList(b, 1))).toHaveLength(1);
        expect(worldsOf(await worldList(b, 2))).toEqual([]);
        closeAll(a, b);
    });

    it("follows the loaded configuration's order and server filter", async () => {
        const title = newTitle();
        const config = {
            groups: { [title]: "grp-" + title },
            worlds: [
                { group: "grp-" + title, worldId: 3, serverId: 2, lobbies: 4, maxLobbyMembers: 50 },
                { group: "grp-" + title, worldId: 1, serverId: 1, lobbies: 0, maxLobbyMembers: 0 },
                { group: "other", worldId: 9, serverId: 1, lobbies: 0, maxLobbyMembers: 0 },
            ],
        };
        await runInDurableObject(hubStub(), (hub) => {
            hub.worlds = config;
        });
        try {
            const a = await player(title);
            await createRoom(a, { worldId: 3 });
            expect(worldsOf(await worldList(a))).toEqual([
                [3, 4, 50, 0, 1, 1],
                [1, 0, 0, 0, 0, 0],
            ]);
            expect(worldsOf(await worldList(a, 2))).toEqual([[3, 4, 50, 0, 1, 1]]);
            a.close();
        } finally {
            await runInDurableObject(hubStub(), async (hub) => {
                hub.worlds = (await import("../src/worlds.js")).worldsConfig;
            });
        }
    });

    it("without configured worlds, lists the worlds that had rooms, else world 1", async () => {
        const title = newTitle();
        const a = await player(title);
        expect(worldsOf(await worldList(a))).toEqual([[1, 0, 0, 0, 0, 0]]);
        const { roomId } = await createRoom(a, { worldId: 5 });
        await createRoom(a, { worldId: 2 });
        expect(worldsOf(await worldList(a))).toEqual([
            [5, 0, 0, 0, 1, 1],
            [2, 0, 0, 0, 1, 1],
        ]);
        await ok(a, Command.LeaveRoom, shadnet.LeaveRoomRequest, { roomId });
        expect(worldsOf(await worldList(a, 7))).toEqual([
            [5, 0, 0, 0, 0, 0],
            [2, 0, 0, 0, 1, 1],
        ]);
        a.close();
    });
});
