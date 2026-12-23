import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";
import { hashFixture } from "./test/hash-fixture.js";

export default defineConfig({
    plugins: [
        cloudflareTest({
            wrangler: { configPath: "./wrangler.toml" },
            miniflare: { bindings: { REGISTRATION_SECRET_KEY: "test-key" } },
        }),
    ],
    test: {
        include: ["test/**/*.test.js"], // selfhost/test runs on Node itself
        testTimeout: 30000,
        provide: { hashFixture: hashFixture() },
    },
});
