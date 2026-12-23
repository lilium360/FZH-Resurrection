import { expect, it } from "vitest";
import * as entry from "../src/index.js";

// The runtime refuses to start a Worker whose entry exports anything else; these tests do not notice.
it("the Worker's entry exports only handlers and classes", () => {
    for (const [name, value] of Object.entries(entry)) {
        expect(name === "default" ? typeof value.fetch : typeof value, name).toBe("function");
    }
});
