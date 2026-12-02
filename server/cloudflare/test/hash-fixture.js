import { createHash } from "node:crypto";

// Runs in Node when Vitest loads its config: an implementation of shadNet's HashPassword that
// shares no code with the server's, for the compatibility test.
export function hashFixture() {
    const password = "Pässword-123";
    const salt = Buffer.alloc(64);
    for (let i = 0; i < salt.length; i++) salt[i] = (i * 37 + 11) & 0xff;
    let digest = Buffer.concat([Buffer.from(password, "utf8"), salt]);
    for (let i = 0; i < 100000; i++) {
        digest = createHash("sha256").update(digest).digest();
    }
    return { password, saltHex: salt.toString("hex"), hashHex: digest.toString("hex") };
}
