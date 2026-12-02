import $protobuf from "protobufjs/minimal.js";
import { shadnet } from "./proto/shadnet.js";
import { sizePrefixed } from "./payload.js";

// With nodejs_compat (the test runner turns it on) protobufjs picks its Node Buffer path, which
// breaks on workerd's Buffer. Plain Uint8Array readers and writers behave the same everywhere.
$protobuf.util.Buffer = null;
$protobuf.configure();

export { shadnet };

// Reads a u32-prefixed protobuf blob. Returns null where shadNet's decodeProto fails, which the
// caller answers with Malformed. Proto3 strings are UTF-8 checked, like the C++ runtime does.
export function decodeProto(type, reader) {
    const blob = reader.blob();
    if (reader.error) {
        return null;
    }
    try {
        return type.decode(blob);
    } catch {
        return null;
    }
}

export function encodeProto(type, message) {
    return sizePrefixed(type.encode(message).finish());
}

// A decoded uint64 field (a Long, or the number 0 when absent) as a BigInt.
export function big(value) {
    return typeof value === "number" ? BigInt(value) : BigInt.asUintN(64, value.toBigInt());
}

// A decoded int64 field as a signed BigInt.
export const s64 = (value) => BigInt.asIntN(64, big(value));

// Encodes `message` and appends a varint field the generated type lacks (proto3 omits a zero).
export function encodeProtoWithField(type, message, field, value) {
    const body = type.encode(message);
    if (value !== 0) body.uint32((field << 3) >>> 0).uint32(value);
    return sizePrefixed(body.finish());
}

// A BigInt as a uint64 (or two's-complement int64) field value, without the precision loss of a Number.
export function u64(value) {
    const v = BigInt.asUintN(64, BigInt(value));
    return { low: Number(v & 0xffffffffn) | 0, high: Number(v >> 32n) | 0 };
}
