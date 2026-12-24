import assert from "node:assert/strict";
import { test } from "node:test";
import { ApiError } from "../src/api.js";
import { Monitor } from "../src/monitor.js";

// A device whose answers a test can change, and a monitor that waits until the test calls turn().
function rig() {
  const log = [];
  const device = {
    down: false,
    schemaText: { version: 1 },
    result: 1,
    before: null,
    async schema() {
      if (this.down) throw new ApiError("offline", "down");
      return this.schemaText;
    },
    async info(name) {
      if (this.down) throw new ApiError("offline", "down");
      return name;
    },
    async call(url, args) {
      await this.before?.(url, args);
      if (this.down) throw new ApiError("offline", "down");
      if (this.result instanceof Error) throw this.result;
      return this.result;
    },
  };
  let next = () => {};
  const waiting = [];
  const monitor = new Monitor(
    device,
    {
      status: (status) => log.push(status),
      schema: () => log.push("schema"),
      info: () => {},
      value: (url, value, error) => log.push(error ? `${url} ${error.message}` : `${url}=${value}`),
    },
    {
      urls: () => ["x"],
      delay: (ms) => {
        waiting.push(ms);
        return new Promise((resolve) => (next = resolve));
      },
    },
  );
  const settle = () => new Promise((resolve) => setTimeout(resolve, 5));
  const turn = async () => {
    log.length = 0;
    next();
    await settle();
    return [...log];
  };
  return { device, monitor, log, waiting, turn, settle };
}

test("schema once, then values", async () => {
  const { monitor, log, turn, settle } = rig();
  monitor.run();
  await settle();
  assert.deepEqual(log, ["schema", "online", "x=1", "online"]);
  assert.deepEqual(await turn(), ["x=1", "online"]);
  monitor.stop();
});

test("offline, with longer and longer waits, and back without building the page again", async () => {
  const { device, monitor, waiting, turn, settle } = rig();
  monitor.run();
  await settle();
  device.down = true;
  assert.deepEqual(await turn(), ["offline"]);
  await turn();
  await turn();
  assert.deepEqual(waiting.slice(1), [3000, 5000, 10000]);
  device.down = false;
  assert.deepEqual(await turn(), ["online", "x=1", "online"]);
  device.down = true;
  await turn();
  Object.assign(device, { down: false, schemaText: { version: 1, nodes: [] } });
  assert.equal((await turn())[0], "schema");
  monitor.stop();
});

test("one command that fails does not make the device offline", async () => {
  const { device, monitor, turn, settle } = rig();
  monitor.run();
  await settle();
  device.result = new ApiError("failed", "bad");
  assert.deepEqual(await turn(), ["x bad", "online"]);
  monitor.stop();
});

test("a reading from before a command does not replace its result, and a new one follows", async () => {
  const { device, monitor, log, turn, settle } = rig();
  monitor.run();
  await settle();
  let release;
  device.before = () => new Promise((resolve) => (release = resolve));
  await turn(); // the reading is under way
  device.before = null;
  assert.equal(await monitor.command("x", { value: "2" }), 1);
  release();
  await settle();
  assert.deepEqual(log, ["online", "x=1", "online"]); // the first "online" ends the old reading, which said nothing
  monitor.stop();
});

test("nothing is asked while paused", async () => {
  const { monitor, turn, settle, log } = rig();
  monitor.run();
  await settle();
  monitor.paused = true;
  assert.deepEqual(await turn(), []);
  monitor.paused = false;
  await settle();
  assert.deepEqual(log, ["x=1", "online"]);
  monitor.stop();
});
