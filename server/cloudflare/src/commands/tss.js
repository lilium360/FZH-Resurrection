import { reply } from "../dispatcher.js";
import { latin1 } from "../payload.js";
import { big, decodeProto, encodeProto, shadnet, u64 } from "../proto.js";
import { ErrorType } from "../protocol.js";
import { TSS_MAX_SLOT, tssMaxSize } from "../tss.js";

// cmd_tss.cpp. Status codes: 0 OK, 1 PARTIAL, 2 NOT_MODIFIED.
const Status = Object.freeze({ Ok: 0, Partial: 1, NotModified: 2 });
const IF_MODIFIED_SINCE = 0;

const response = (statusCodeType, lastModified, data = new Uint8Array(0), contentLength = data.length) =>
    reply(
        ErrorType.NoError,
        encodeProto(shadnet.TssGetDataResponse, {
            statusCodeType,
            lastModified: u64(lastModified),
            contentLength: u64(contentLength),
            data,
        }),
    );

export function tssGetData({ hub, reader }) {
    const comId = latin1(reader.fixed(12));
    const req = decodeProto(shadnet.TssGetDataRequest, reader);
    if (!req || reader.error) return reply(ErrorType.Malformed);
    const slot = req.slotId;
    if (slot < 0 || slot > TSS_MAX_SLOT) return reply(ErrorType.Invalid);

    const file = hub.tss.read(comId, slot);
    if (!file) return response(Status.Ok, 0n);
    if (file.data.length > tssMaxSize(slot)) return reply(ErrorType.TooLarge);

    let applyRange = req.hasOffset || req.hasLastByte;
    if (req.hasIfParam) {
        const fileIsNewer = file.lastModified > big(req.ifLastModified);
        if (req.ifType === IF_MODIFIED_SINCE) {
            if (!fileIsNewer) return response(Status.NotModified, file.lastModified, new Uint8Array(0), 0);
        } else if (fileIsNewer) {
            applyRange = false;
        }
    }
    if (!applyRange) return response(Status.Ok, file.lastModified, file.data);

    // lastByte is inclusive, as in an HTTP range; both are int64 in shadNet.
    const total = BigInt(file.data.length);
    const from = req.hasOffset ? BigInt.asIntN(64, big(req.offset)) : 0n;
    const to = req.hasLastByte ? BigInt.asIntN(64, big(req.lastByte)) : total - 1n;
    if (from >= total || from < 0n || to < from) return reply(ErrorType.Invalid);
    const end = to < total - 1n ? to : total - 1n;
    return response(Status.Partial, file.lastModified, file.data.subarray(Number(from), Number(end) + 1));
}
