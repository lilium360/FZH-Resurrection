import { PART_SIZE, fromBlob, joinParts, splitParts, toBlob } from "./blobparts.js";

// tus_db.cpp. An owner is { userId } for an account's storage or { vuser } for a virtual user's
// (the tus_vuser_* tables). 64-bit values are BigInts, bound as text and cast in SQL.

export const TusStatus = Object.freeze({ Ok: "Ok", Conflict: "Conflict", Invalid: "Invalid" });

function tables(owner) {
    return owner.vuser !== undefined
        ? { variable: "tus_vuser_variable", data: "tus_vuser_data", key: "virtual_user", value: owner.vuser }
        : { variable: "tus_variable", data: "tus_data", key: "owner_user_id", value: owner.userId };
}

// tus_data_part key columns for an owner.
const partKey = (owner) => (owner.vuser !== undefined ? [0, owner.vuser] : [owner.userId, ""]);

const ownerUserId = (owner) => (owner.vuser !== undefined ? 0 : owner.userId);

export function unsetVariable(owner, slotId) {
    return { ownerUserId: ownerUserId(owner), slotId, set: false, variable: 0n, oldVariable: 0n, lastChanged: 0n, authorId: 0 };
}

export function unsetData(ownerUserId, slotId) {
    return { ownerUserId, slotId, set: false, dataSize: 0, data: new Uint8Array(0), info: new Uint8Array(0), lastChanged: 0n, authorId: 0 };
}

// TusDb::ConflictCheck: the stored row must exist and pass every requested check.
export function passesCheck(check, current) {
    if (!check.hasAuthor && !check.hasDate) return true;
    if (!current) return false;
    if (check.hasAuthor && current.authorId !== check.authorId) return false;
    if (check.hasDate && current.lastChanged > check.date) return false;
    return true;
}

function compare(opeType, comparand, current) {
    switch (opeType) {
        case 1: return comparand === current;
        case 2: return comparand !== current;
        case 3: return comparand > current;
        case 4: return comparand >= current;
        case 5: return comparand < current;
        case 6: return comparand <= current;
        default: return null;
    }
}

export class TusStore {
    constructor(storage) {
        this.storage = storage;
        this.sql = storage.sql;
    }

    readVariable(comId, owner, slotId) {
        const t = tables(owner);
        const row = this.sql
            .exec(
                `SELECT CAST(variable AS TEXT) AS variable, CAST(last_changed AS TEXT) AS last_changed, last_changed_author_id
                 FROM ${t.variable} WHERE communication_id=? AND ${t.key}=? AND slot_id=?`,
                comId,
                t.value,
                slotId,
            )
            .toArray()[0];
        if (!row) return null;
        return { variable: BigInt(row.variable), lastChanged: BigInt(row.last_changed), authorId: row.last_changed_author_id };
    }

    writeVariable(comId, owner, slotId, value, authorId, now) {
        const t = tables(owner);
        this.sql.exec(
            `INSERT INTO ${t.variable}(communication_id, ${t.key}, slot_id, variable, last_changed, last_changed_author_id)
             VALUES(?, ?, ?, CAST(? AS INTEGER), CAST(? AS INTEGER), ?)
             ON CONFLICT(communication_id, ${t.key}, slot_id) DO UPDATE SET
             variable=excluded.variable, last_changed=excluded.last_changed, last_changed_author_id=excluded.last_changed_author_id`,
            comId,
            t.value,
            slotId,
            value.toString(),
            now.toString(),
            authorId,
        );
    }

    // TusDb::GetVariables / GetVUserVariables for one slot.
    getVariable(comId, owner, slotId) {
        const cur = this.readVariable(comId, owner, slotId);
        const row = unsetVariable(owner, slotId);
        if (cur) Object.assign(row, { set: true, variable: cur.variable, lastChanged: cur.lastChanged, authorId: cur.authorId });
        return row;
    }

    // SetVariable / SetVUserVariable for each slot, all or nothing.
    setVariables(comId, owner, slotIds, values, authorId, now) {
        this.storage.transactionSync(() => {
            slotIds.forEach((slotId, i) => this.writeVariable(comId, owner, slotId, values[i], authorId, now));
        });
    }

    // AddAndGetVariableEx: { status, row }.
    addAndGet(comId, owner, slotId, delta, authorId, now, check) {
        return this.storage.transactionSync(() => {
            const cur = this.readVariable(comId, owner, slotId);
            if (!passesCheck(check, cur)) return { status: TusStatus.Conflict };
            const old = cur ? cur.variable : 0n;
            const value = BigInt.asIntN(64, old + delta);
            this.writeVariable(comId, owner, slotId, value, authorId, now);
            return {
                status: TusStatus.Ok,
                row: { ownerUserId: ownerUserId(owner), slotId, set: true, variable: value, oldVariable: old, lastChanged: now, authorId },
            };
        });
    }

    // TryAndSetVariableEx: an unset slot always meets the condition.
    tryAndSet(comId, owner, slotId, opeType, value, comparand, authorId, now, check) {
        return this.storage.transactionSync(() => {
            const cur = this.readVariable(comId, owner, slotId);
            if (!passesCheck(check, cur)) return { status: TusStatus.Conflict };
            let met = true;
            if (cur) {
                met = compare(opeType, comparand, cur.variable);
                if (met === null) return { status: TusStatus.Invalid };
            }
            if (met) this.writeVariable(comId, owner, slotId, value, authorId, now);
            return {
                status: TusStatus.Ok,
                row: {
                    ownerUserId: ownerUserId(owner),
                    slotId,
                    set: true,
                    variable: met ? value : cur.variable,
                    oldVariable: cur ? cur.variable : 0n,
                    lastChanged: met ? now : cur.lastChanged,
                    authorId: met ? authorId : cur.authorId,
                },
            };
        });
    }

    deleteVariables(comId, owner, slotIds) {
        const t = tables(owner);
        this.storage.transactionSync(() => {
            for (const slotId of slotIds) {
                this.sql.exec(`DELETE FROM ${t.variable} WHERE communication_id=? AND ${t.key}=? AND slot_id=?`, comId, t.value, slotId);
            }
        });
    }

    // TusDb::GetData / GetVUserData: the row, or null when the slot has no data.
    getData(comId, owner, slotId, withPayload) {
        const t = tables(owner);
        const row = this.sql
            .exec(
                `SELECT ${withPayload ? "data, " : ""}info, data_size, CAST(last_changed AS TEXT) AS last_changed, last_changed_author_id
                 FROM ${t.data} WHERE communication_id=? AND ${t.key}=? AND slot_id=?`,
                comId,
                t.value,
                slotId,
            )
            .toArray()[0];
        if (!row) return null;
        const out = {
            ownerUserId: ownerUserId(owner),
            slotId,
            set: true,
            dataSize: row.data_size,
            data: new Uint8Array(0),
            info: fromBlob(row.info),
            lastChanged: BigInt(row.last_changed),
            authorId: row.last_changed_author_id,
        };
        if (withPayload) {
            out.data = row.data === null && row.data_size > 0 ? this.readParts(comId, owner, slotId) : fromBlob(row.data);
        }
        return out;
    }

    readParts(comId, owner, slotId) {
        const [userId, vuser] = partKey(owner);
        const rows = this.sql
            .exec(
                `SELECT data FROM tus_data_part WHERE communication_id=? AND owner_user_id=? AND virtual_user=? AND slot_id=?
                 ORDER BY part`,
                comId,
                userId,
                vuser,
                slotId,
            )
            .toArray();
        return joinParts(rows);
    }

    deleteParts(comId, owner, slotId) {
        const [userId, vuser] = partKey(owner);
        this.sql.exec(
            "DELETE FROM tus_data_part WHERE communication_id=? AND owner_user_id=? AND virtual_user=? AND slot_id=?",
            comId,
            userId,
            vuser,
            slotId,
        );
    }

    // TusDb::SetData / SetVUserData. Data over one part is kept in tus_data_part.
    setData(comId, owner, slotId, data, info, authorId, now) {
        const t = tables(owner);
        const inline = data.length <= PART_SIZE;
        this.storage.transactionSync(() => {
            this.deleteParts(comId, owner, slotId);
            this.sql.exec(
                `INSERT INTO ${t.data}(communication_id, ${t.key}, slot_id, data, info, data_size, last_changed, last_changed_author_id)
                 VALUES(?, ?, ?, ?, ?, ?, CAST(? AS INTEGER), ?)
                 ON CONFLICT(communication_id, ${t.key}, slot_id) DO UPDATE SET
                 data=excluded.data, info=excluded.info, data_size=excluded.data_size,
                 last_changed=excluded.last_changed, last_changed_author_id=excluded.last_changed_author_id`,
                comId,
                t.value,
                slotId,
                inline ? toBlob(data) : null,
                toBlob(info),
                data.length,
                now.toString(),
                authorId,
            );
            if (!inline) {
                const [userId, vuser] = partKey(owner);
                splitParts(data).forEach((part, i) => {
                    this.sql.exec(
                        `INSERT INTO tus_data_part(communication_id, owner_user_id, virtual_user, slot_id, part, data)
                         VALUES(?, ?, ?, ?, ?, ?)`,
                        comId,
                        userId,
                        vuser,
                        slotId,
                        i,
                        toBlob(part),
                    );
                });
            }
        });
    }

    // DeleteSlots / DeleteVUserSlots: data only, the variable of the same slot stays.
    deleteData(comId, owner, slotIds) {
        const t = tables(owner);
        this.storage.transactionSync(() => {
            for (const slotId of slotIds) {
                this.deleteParts(comId, owner, slotId);
                this.sql.exec(`DELETE FROM ${t.data} WHERE communication_id=? AND ${t.key}=? AND slot_id=?`, comId, t.value, slotId);
            }
        });
    }
}
