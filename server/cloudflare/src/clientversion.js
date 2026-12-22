import { encodeProto, shadnet } from "./proto.js";

// The minimum version: every player has to use the same launcher once the way players reach each
// other changes. Launcher and emulator are released together, so there is one version, the
// launcher's, which it also hands to the game it starts. The operator sets the minimum
// (flags.js, minVersion) after a release; "" lets everybody in.
//
// LoginRequest.client_version came after launcher 0.8.0: a client that sends none is older than any
// minimum. It gets NotifyClientRejected before the reply, which every release since 0.2.0 handles:
// the emulator shows the message and stays offline, the launcher writes it in its log.

const PATTERN = /^(\d{1,4})\.(\d{1,4})\.(\d{1,4})$/;
const VERSION_NOT_ACCEPTED = 1; // NotifyClientRejected.reason

export const UPDATE_MESSAGE = "Update required: open the FZH: Resurrection launcher and install the latest version to play online.";

// [major, minor, patch], or null.
export function parseVersion(text) {
    const m = typeof text === "string" ? PATTERN.exec(text) : null;
    return m && m.slice(1).map(Number);
}

// What a session keeps of it: the version, or "" when it is not one.
export const shortVersion = (text) => (parseVersion(text) ? text : "");

export function tooOld(version, minimum) {
    const least = parseVersion(minimum);
    if (!least) return false;
    const own = parseVersion(version) ?? [0, 0, 0];
    const differs = own.findIndex((n, i) => n !== least[i]);
    return differs >= 0 && own[differs] < least[differs];
}

export const rejection = (version, minimum) =>
    encodeProto(shadnet.NotifyClientRejected, { reason: VERSION_NOT_ACCEPTED, message: UPDATE_MESSAGE, version: shortVersion(version), minimum });
