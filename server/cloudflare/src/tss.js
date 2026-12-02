import { joinParts } from "./blobparts.js";

// tss_files.h. shadNet serves Title Small Storage from files the operator drops into tss_data/,
// named after the communication id with everything but [A-Za-z0-9_] removed; here they are rows
// of tss_data under that same name. Nothing in the binary protocol writes them.
export const TSS_MAX_SLOT = 15;

export const tssMaxSize = (slot) => (slot === 0 ? 64 * 1024 : 4 * 1024 * 1024);

export const tssName = (comId) => comId.replace(/[^A-Za-z0-9_]/g, "");

export class TssStore {
    constructor(storage) {
        this.sql = storage.sql;
    }

    // { data, lastModified } (seconds since the epoch), or null when there is no file.
    read(comId, slot) {
        const rows = this.sql
            .exec("SELECT last_modified, data FROM tss_data WHERE communication_id=? AND slot_id=? ORDER BY part", tssName(comId), slot)
            .toArray();
        if (rows.length === 0) return null;
        return { data: joinParts(rows), lastModified: BigInt(rows[0].last_modified) };
    }
}
