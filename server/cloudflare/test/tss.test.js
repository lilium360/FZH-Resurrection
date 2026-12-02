import { describe, expect, it } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { sql } from "./helpers.js";
import { errCom, newComId, num, okCom, player, shadnet } from "./storage-helpers.js";

const get = (client, comId, fields) =>
    okCom(client, Command.TssGetData, comId, shadnet.TssGetDataRequest, fields, shadnet.TssGetDataResponse);

const view = (r) => ({ status: r.statusCodeType, lastModified: num(r.lastModified), length: num(r.contentLength), data: [...r.data] });

// Puts a TSS file in place the way an operator would.
const putFile = (name, slot, bytes, lastModified) =>
    sql("INSERT INTO tss_data(communication_id, slot_id, part, last_modified, data) VALUES(?, ?, 0, ?, ?)", name, slot, lastModified, bytes.slice().buffer);

describe("TssGetData", () => {
    it("serves a file whole, in ranges and against an if-parameter", async () => {
        const comId = newComId();
        await putFile(comId, 3, new Uint8Array([10, 11, 12, 13, 14]), 1700000000);
        const a = await player();
        expect(view(await get(a, comId, { slotId: 3 }))).toEqual({ status: 0, lastModified: 1700000000, length: 5, data: [10, 11, 12, 13, 14] });
        expect(view(await get(a, comId, { slotId: 3, hasOffset: true, offset: 1, hasLastByte: true, lastByte: 2 }))).toMatchObject({
            status: 1,
            length: 2,
            data: [11, 12],
        });
        expect(view(await get(a, comId, { slotId: 3, hasOffset: true, offset: 3 })).data).toEqual([13, 14]);
        expect(view(await get(a, comId, { slotId: 3, hasLastByte: true, lastByte: 99 })).data).toEqual([10, 11, 12, 13, 14]);

        const ifModifiedSince = (ifLastModified, extra = {}) => get(a, comId, { slotId: 3, hasIfParam: true, ifType: 0, ifLastModified, ...extra });
        expect(view(await ifModifiedSince(1700000000))).toEqual({ status: 2, lastModified: 1700000000, length: 0, data: [] });
        expect(view(await ifModifiedSince(1699999999)).status).toBe(0);
        const ifRange = (ifLastModified) =>
            get(a, comId, { slotId: 3, hasIfParam: true, ifType: 1, ifLastModified, hasOffset: true, offset: 4 });
        expect(view(await ifRange(1700000000))).toMatchObject({ status: 1, data: [14] });
        expect(view(await ifRange(1)).status).toBe(0);

        for (const fields of [{ hasOffset: true, offset: 5 }, { hasOffset: true, offset: 3, hasLastByte: true, lastByte: 2 }, { hasOffset: true, offset: "18446744073709551615" }]) {
            expect(await errCom(a, Command.TssGetData, comId, shadnet.TssGetDataRequest, { slotId: 3, ...fields })).toBe(ErrorType.Invalid);
        }
        a.close();
    });

    it("answers OK with nothing when there is no file, and refuses slots outside 0-15", async () => {
        const a = await player();
        const comId = newComId();
        expect(view(await get(a, comId, { slotId: 15 }))).toEqual({ status: 0, lastModified: 0, length: 0, data: [] });
        expect(await errCom(a, Command.TssGetData, comId, shadnet.TssGetDataRequest, { slotId: 16 })).toBe(ErrorType.Invalid);
        expect(await errCom(a, Command.TssGetData, comId, shadnet.TssGetDataRequest, { slotId: -1 })).toBe(ErrorType.Invalid);
        a.close();
    });

    it("finds the file by the communication id stripped to [A-Za-z0-9_]", async () => {
        await putFile("NPWR123450", 0, new Uint8Array([1]), 5);
        const a = await player();
        expect(view(await get(a, "NPWR1234-5\u000000", { slotId: 0 })).data).toEqual([1]);
        a.close();
    });

    it("refuses a file over its slot's size cap", async () => {
        const comId = newComId();
        await putFile(comId, 0, new Uint8Array(64 * 1024 + 1), 5);
        await putFile(comId, 1, new Uint8Array(64 * 1024 + 1), 5);
        const a = await player();
        expect(await errCom(a, Command.TssGetData, comId, shadnet.TssGetDataRequest, { slotId: 0 })).toBe(ErrorType.TooLarge);
        expect(view(await get(a, comId, { slotId: 1 })).length).toBe(64 * 1024 + 1);
        a.close();
    });
});
