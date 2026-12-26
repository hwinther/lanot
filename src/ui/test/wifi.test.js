import assert from "node:assert/strict";
import { test } from "node:test";
import { ApiError } from "../src/api.js";
import { credentialsProblem, findNetworks, findSetup, joinNetwork } from "../src/wifi.js";

const wifi = Object.fromEntries(
  ["setup_open", "connect", "mode", "error", "ssid", "ip"].map((name) => [name, `api/net/${name}`]),
);
const offline = () => new ApiError("offline", "The device does not answer");

// `rounds`: what the device says each time it is asked: { mode, error, ssid, ip }, or null when it does not answer.
async function join(rounds, { answer = "Connecting to Home", password = "correct horse", stopped } = {}) {
  const calls = [];
  const told = [];
  let round = -1;
  const device = {
    async call(url, args, { timeout } = {}) {
      calls.push({ url, args, timeout });
      if (url === wifi.connect) {
        if (answer instanceof Error) throw answer;
        return answer;
      }
      const now = rounds[round];
      if (!now) throw offline();
      const value = now[url.split("/").pop()];
      if (value === undefined) throw offline();
      return value;
    },
  };
  const delay = async () => assert.ok(++round < rounds.length, "asked after the result");
  const result = await joinNetwork(
    device,
    wifi,
    { ssid: "Home", password },
    { tell: (t) => told.push(t), stopped, delay },
  );
  return { result, told, calls };
}
const trying = { mode: "connecting", error: "none" };
const there = { mode: "connected", error: "none", ssid: "Home", ip: "192.0.2.10" };

test("connected, with the new address", async () => {
  const { result, told, calls } = await join([trying, there]);
  assert.deepEqual(result, { state: "connected", ssid: "Home", address: "192.0.2.10" });
  assert.deepEqual(told, [{ silent: false, error: "none" }]);
  // The password is sent once, and nothing that follows waits as long as other requests do
  assert.deepEqual(
    calls.filter((c) => JSON.stringify(c).includes("correct horse")).map((c) => c.url),
    [wifi.connect],
  );
  assert.ok(calls.slice(1).every((c) => c.timeout < 5000));
});

test("an open network has no password argument", async () => {
  const { calls } = await join([there], { password: "" });
  assert.deepEqual(calls[0].args, { ssid: "Home" });
});

test("an attempt that failed is told, and the last one is the result", async () => {
  const { result, told } = await join([
    trying,
    { mode: "connecting", error: "wrong password" },
    { mode: "setup", error: "wrong password" },
  ]);
  assert.deepEqual(result, { state: "failed", error: "wrong password" });
  assert.deepEqual(
    told.map((t) => t.error),
    ["none", "wrong password"],
  );
});

test("a device that falls silent is told, and followed again when it is back", async () => {
  const { result, told } = await join([trying, null, null, null, null, trying, there]);
  assert.equal(result.state, "connected");
  assert.deepEqual(
    told.map((t) => t.silent),
    [false, true, true, false],
  );
});

test("connected, and gone before it could tell the address", async () => {
  const { result } = await join([{ ...there, ip: undefined }]);
  assert.deepEqual(result, { state: "connected", ssid: "Home", address: "" });
});

test("what the device refuses is shown, and not followed", async () => {
  const { result, calls } = await join([], { answer: "Only available in setup mode" });
  assert.deepEqual(result, { state: "refused", message: "Only available in setup mode" });
  assert.equal(calls.length, 1);
  assert.equal((await join([], { answer: new ApiError("failed", "too long") })).result.message, "too long");
});

test("without an answer to the request the device is asked anyway", async () => {
  assert.equal((await join([trying, there], { answer: offline() })).result.state, "connected");
  assert.deepEqual((await join([{ mode: "setup", error: "none" }], { answer: offline() })).result, {
    state: "failed",
    error: "none",
  });
});

// `answers`: what the device says to one question after the other. An Error is thrown.
async function scan(answers, options = {}) {
  const calls = [];
  const device = {
    async call(url, args, { timeout }) {
      assert.ok(timeout < 5000);
      calls.push(url.split("/").pop());
      const answer = calls.length > answers.length ? answers.at(-1) : answers[calls.length - 1];
      if (answer instanceof Error) throw answer;
      return answer;
    },
  };
  const urls = { ...wifi, scan: "api/net/scan", networks: "api/net/networks" };
  return { names: await findNetworks(device, urls, { delay: async () => {}, ...options }), calls };
}

test("a scan is followed until there is a result", async () => {
  const { names, calls } = await scan([null, "ok", null, null, ' a&b="c\t<b>blå</b>']);
  assert.deepEqual(names, [' a&b="c', "<b>blå</b>"]);
  assert.deepEqual(calls, ["networks", "scan", "networks", "networks", "networks"]);
  assert.deepEqual((await scan([null, "ok", ""])).names, []);
});

test("what an earlier scan found is used, unless there was nothing or a new one is wanted", async () => {
  assert.deepEqual((await scan(["Home\tGuest"])).calls, ["networks"]);
  assert.deepEqual((await scan(["", "ok", "Home"])).names, ["Home"]);
  const { names, calls } = await scan(["ok", null, "Home"], { again: true });
  assert.deepEqual(names, ["Home"]);
  assert.deepEqual(calls, ["scan", "networks", "networks"]);
});

test("a device that falls silent during a scan is asked again, but not forever", async () => {
  assert.deepEqual((await scan([null, "ok", offline(), offline(), "Home"])).names, ["Home"]);
  assert.deepEqual((await scan([null, offline(), "Home"])).names, ["Home"]); // the answer to `scan` was lost
  for (const last of [offline(), null]) {
    const { names, calls } = await scan([null, "ok", last]);
    assert.equal(names, null);
    assert.ok(calls.length < 20);
  }
});

test("a scan that the device refuses is no list", async () => {
  const refused = "Only available in setup mode";
  for (const answers of [[refused], [null, refused], [null, "Busy, try again"], [null, "ok", refused], [null, null]]) {
    const { names, calls } = await scan(answers);
    assert.equal(names, null);
    assert.equal(calls.length, answers.length);
  }
  assert.equal((await scan([null, new ApiError("failed", "x")])).names, null);
});

test("a scan is not followed after it was stopped", async () => {
  const { names, calls } = await scan([null, "ok", "Home"], { stopped: () => true });
  assert.equal(names, null);
  assert.deepEqual(calls, ["networks"]); // and none is started
  let asked = 0;
  assert.equal((await scan([null, "ok", "Home"], { stopped: () => ++asked > 1 })).calls.length, 2);
});

test("nothing is asked after the page was closed", async () => {
  const { result, calls } = await join([trying], { stopped: () => true });
  assert.equal(result, null);
  assert.equal(calls.length, 1);
});

test("addresses with a password do not stay in the list of the browser", async () => {
  await fetch("data:,x").then((r) => r.text());
  let cleared = 0;
  const original = performance.clearResourceTimings;
  performance.clearResourceTimings = () => (cleared += 1);
  try {
    await join([there]);
    await join([], { answer: new ApiError("failed", "x") });
  } finally {
    performance.clearResourceTimings = original;
  }
  assert.equal(cleared, 2);
});

test("credentials that cannot work are not sent", () => {
  const wrong = [
    ["", "12345678"],
    ["å".repeat(17), "12345678"],
    ["Home", "1234567"],
    ["Home", "x".repeat(64)],
    ["Home", "a".repeat(65)],
  ];
  for (const [ssid, password] of wrong) assert.equal(typeof credentialsProblem(ssid, password), "string", ssid);
  const right = [
    ["Home", ""],
    ["å".repeat(16), "12345678"],
    ["Home", "x".repeat(63)],
    ["Home", "aB".repeat(32)],
  ];
  for (const [ssid, password] of right) assert.equal(credentialsProblem(ssid, password), null);
});

test("the setup page is for a device that says so", async () => {
  const methods = Object.entries(wifi).map(([name, url]) => ({ name, url, kind: "read", type: "string", args: [] }));
  const schema = { version: 1, device: "D", nodes: [{ path: "root.net", class: "Network", methods }] };
  const device = (open) => ({ schema: async () => schema, call: async () => open });
  assert.deepEqual(await findSetup(device(true)), { ...wifi, own: null });
  schema.commands = [{ command: "name", auth: "signed_or_setup" }];
  assert.equal((await findSetup(device(true))).own, "");
  schema.name = "Stue";
  assert.equal((await findSetup(device(true))).own, "Stue");
  assert.equal(await findSetup(device(false)), null);
  assert.equal(await findSetup({ schema: async () => ({ ...schema, nodes: [] }) }), null);
  assert.equal(await findSetup({ schema: () => Promise.reject(offline()) }), null);
});
