import assert from "node:assert/strict";
import { afterEach, test } from "node:test";
import { Device, encodeArgs, hubDevices, hubPost, Queue } from "../src/api.js";

const realFetch = globalThis.fetch;
afterEach(() => (globalThis.fetch = realFetch));

// Answers every request with the same response and records what was asked.
function answer(status, body) {
  const requests = [];
  globalThis.fetch = async (url, options) => {
    requests.push({ url, ...options });
    if (status === 0) throw new TypeError("network");
    return new Response(body === undefined ? "" : JSON.stringify(body), { status });
  };
  return requests;
}

test("a device gets a GET with the arguments in the URL", async () => {
  const requests = answer(200, { value: true });
  assert.equal(await new Device().call("api/led/value", { value: "true", n: "-1.5" }), true);
  assert.equal(requests[0].url, "api/led/value?value=true&n=-1.5");
  assert.equal(requests[0].method, undefined);
});

test("the hub gets a POST with JSON", async () => {
  const requests = answer(200, { value: null });
  const device = new Device({ base: "hub/v1/devices/a/", viaHub: true });
  assert.equal(await device.call("api/led/value", { value: "true" }), null);
  const [{ url, method, headers, body }] = requests;
  assert.deepEqual([url, method, body], ["hub/v1/devices/a/api/led/value", "POST", '{"value":"true"}']);
  assert.equal(headers["Content-Type"], "application/json");
});

test("arguments are encoded for a device, and left to the hub to encode", async () => {
  const requests = answer(200, { value: null });
  const args = { text: "blå b&c=50% +1" };
  await new Device().call("api/d/text", args);
  await new Device({ base: "hub/v1/devices/a/", viaHub: true }).call("api/d/text", args);
  assert.equal(requests[0].url, "api/d/text?text=bl%C3%A5%20b%26c%3D50%25%20%2B1");
  assert.equal(requests[1].body, JSON.stringify(args));
});

test("what the firmware refuses is not sent", async () => {
  const requests = answer(200, { value: null });
  const hub = { base: "hub/v1/devices/a/", viaHub: true };
  for (const device of [new Device(), new Device(hub)]) {
    for (const text of ["a\nb", "\t", "\0", "\x7f", "\x85", "\ud83d"]) {
      await assert.rejects(device.call("api/d/text", { text }), /control characters/);
    }
    await assert.rejects(device.call("api/d/text", { text: "å".repeat(83) }), /too long/);
    await assert.rejects(device.call("api/../reset"), /invalid address/);
  }
  assert.equal(requests.length, 0);
  assert.equal(encodeArgs({ text: "å".repeat(82) }).length, 497);
  assert.equal(encodeArgs({}), "");
});

test("errors say who failed", async () => {
  const direct = new Device();
  const proxied = new Device({ base: "hub/v1/devices/a/", viaHub: true });
  const kind = (promise) => promise.then(assert.fail, (error) => error.kind);
  answer(0);
  assert.equal(await kind(direct.schema()), "offline");
  assert.equal(await kind(proxied.schema()), "hub");
  answer(504, { error: "device_offline", message: "The device does not answer" });
  assert.equal(await kind(proxied.schema()), "offline");
  answer(404);
  assert.equal(await kind(direct.schema()), "missing");
  answer(500);
  assert.equal(await kind(direct.schema()), "failed");
});

test("404 for the device list means the page came from a device", async () => {
  answer(404);
  assert.equal(await hubDevices(), null);
  answer(200, { devices: [{ id: "a", name: "A", status: "online" }, { id: "b" }] });
  const { devices, found } = await hubDevices();
  assert.deepEqual(
    devices.map((d) => [d.name, d.base, d.about.status]),
    [
      ["A", "hub/v1/devices/a/", "online"],
      ["b", "hub/v1/devices/b/", undefined],
    ],
  );
  assert.equal(found, null); // discovery is off
  answer(200, { devices: [], found: [{ id: "d-192-0-2-9" }] });
  assert.deepEqual(await hubDevices(), { devices: [], found: [{ id: "d-192-0-2-9" }] });
  answer(0);
  await assert.rejects(hubDevices(), { kind: "hub" });
});

test("renaming tells what the device calls itself now, or why not", async () => {
  let answer = "ok";
  let now = "Stue";
  const device = new Device();
  device.call = async (url, args = {}, { sign } = {}) => {
    assert.deepEqual([url, args.value, sign], ["name", " Stue ", "name"]);
    return answer;
  };
  device.info = async (name) => (assert.equal(name, "name"), now);
  assert.equal(await device.rename(" Stue "), "Stue");
  now = null;
  assert.equal(await device.rename(" Stue "), "");
  answer = "A name has to be UTF-8";
  await assert.rejects(device.rename(" Stue "), { message: "A name has to be UTF-8" });
});

test("a device that the hub no longer has is not one without a schema", async () => {
  const device = new Device({ base: "hub/v1/devices/a/", viaHub: true });
  answer(404, { error: "unknown_device", message: "Forgotten" });
  await assert.rejects(device.schema(), { kind: "failed", message: "Forgotten" });
  answer(404, { error: "not_found", message: "No such command" });
  await assert.rejects(device.schema(), { kind: "missing" });
});

test("a change in the hub is a POST with JSON", async () => {
  const requests = answer(200, {});
  await hubPost("discovery/d-192-0-2-9/approve", { device: "NodeTest", name: "Lamp" });
  assert.equal(requests[0].url, "hub/v1/discovery/d-192-0-2-9/approve");
  assert.equal(requests[0].method, "POST");
  assert.equal(requests[0].headers["Content-Type"], "application/json");
  assert.equal(requests[0].body, '{"device":"NodeTest","name":"Lamp"}');
  answer(409, { error: "changed", message: "Something else" });
  await assert.rejects(hubPost("discovery/x/approve", {}), { kind: "failed", message: "Something else" });
});

test("the queue runs one task at a time, urgent ones first, and survives a failure", async () => {
  const queue = new Queue();
  const log = [];
  let running = 0;
  const task = (name) => async () => {
    assert.equal(++running, 1);
    await new Promise((resolve) => setTimeout(resolve, 1));
    log.push(name);
    running -= 1;
    if (name === "b") throw new Error(name);
  };
  const all = [queue.run(task("a")), queue.run(task("b")), queue.run(task("c")), queue.run(task("urgent"), true)];
  const results = await Promise.allSettled(all);
  assert.deepEqual(log, ["a", "urgent", "b", "c"]);
  assert.deepEqual(
    results.map((r) => r.status),
    ["fulfilled", "rejected", "fulfilled", "fulfilled"],
  );
});
