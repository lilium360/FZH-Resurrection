import { describe, expect, inject, it, vi } from "vitest";
import { Command, ErrorType } from "../src/protocol.js";
import { uniqueName } from "./client.js";
import { connect, createPayload, loggedIn, sql } from "./helpers.js";

const hex = (bytes) => Array.from(new Uint8Array(bytes), (b) => b.toString(16).padStart(2, "0")).join("");
const fromHex = (s) => Uint8Array.from(s.match(/../g), (h) => parseInt(h, 16));

describe("password hash", () => {
    it("stores the same hash as shadNet's HashPassword computed with node:crypto", async () => {
        const fixture = inject("hashFixture");
        const salt = fromHex(fixture.saltHex);
        const original = crypto.getRandomValues.bind(crypto);
        // The server and the test share one isolate, so this fixes the salt the server draws.
        const spy = vi.spyOn(crypto, "getRandomValues").mockImplementation((array) => {
            if (array.length === salt.length) {
                array.set(salt);
                return array;
            }
            return original(array);
        });

        const npid = uniqueName("hash");
        try {
            const client = await connect();
            const reply = await client.request(
                Command.Create,
                createPayload({ npid, password: fixture.password, email: `${npid}@example.com` }),
            );
            expect(reply.error).toBe(ErrorType.NoError);
            client.close();
        } finally {
            spy.mockRestore();
        }

        const [row] = await sql("SELECT hash, salt FROM account WHERE username=?", npid);
        expect(hex(row.salt)).toBe(fixture.saltHex);
        expect(hex(row.hash)).toBe(fixture.hashHex);

        const { client } = await loggedIn({ npid, password: fixture.password });
        client.close();
    });
});
