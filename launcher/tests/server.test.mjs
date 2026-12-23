import assert from "node:assert/strict";
import { test } from "node:test";
import { serverKey } from "../src/ui/server.ts";

test("a server has one key however its address is written", () => {
  for (const [address, key] of [
    ["play.example", "play.example:31313"],
    [" Play.Example:31313 ", "play.example:31313"],
    ["play.example:8787", "play.example:8787"],
    ["ws://play.example:8787", "play.example:8787"],
    ["ws://play.example", "play.example:80"],
    ["play.example:80", "play.example:80"],
    ["box.example:40001:40002:40003:40004:40005/relay.example:9000", "box.example:40001"],
    ["ws://play.example/relay.example", "play.example:80"],
    ["", ":31313"],
  ])
    assert.equal(serverKey(address), key, address);
  assert.notEqual(serverKey("ws://a.example"), serverKey("ws://b.example"));
});
