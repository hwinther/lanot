import assert from "node:assert/strict";
import { test } from "node:test";
import { FakeOta, PLANS } from "../dev/ota.mjs";
import { ApiError } from "../src/api.js";
import {
  announce,
  begin,
  cut,
  describe,
  describeOffer,
  giveUp,
  isRunning,
  next,
  otaOf,
  Updates,
} from "../src/update.js";

const ESP32 = "esp32 NodeTest v1.2.0 v6.1.1 nodemcu-32s ESP-IDF";
const ESP8266 = "esp8266 NodeTest v1.2.0 v3.4 lolin-d1-mini ESP8266_RTOS_SDK";
const MINUTE = 60_000;

// A device with a clock of its own, where asking takes time, and a page that follows it. `reload` makes another page with the
// same storage.
function rig(uname, plan, options = {}) {
  let time = 1_800_000_000_000;
  const now = () => time;
  const ota = new FakeOta({ uname, offered: "v1.3.0", plan, now, ...options });
  const log = []; // the phases, each once
  const said = []; // what a screen reader hears
  const asked = []; // when `mode` was asked for
  const all = []; // when anything was asked for
  const kept = new Map();
  let losesStart = "";
  const answer = (path) => {
    all.push(time);
    if (path === "api/ota/mode") asked.push(time);
    if (ota.silent) {
      time += 10_000;
      throw new ApiError("offline", "The device does not answer");
    }
    time += 50;
    const value = ota.value(path);
    if (value === undefined) throw new ApiError("missing", "The device does not know this command");
    return value;
  };
  const device = {
    id: "a",
    name: "Greenhouse",
    about: { chip: uname.split(" ")[0] },
    schema: async () => (answer("uname"), { nodes: [{ class: "Led" }, ota.node()] }),
    info: async (name) => answer(name),
    call: async (path) => {
      if (path !== "api/ota/start" || losesStart === "") return answer(path);
      if (losesStart === "after") answer(path);
      throw new ApiError("offline", "The device does not answer");
    },
  };
  const storage = () => ({
    getItem: (name) => kept.get(name) ?? null,
    setItem: (name, value) => kept.set(name, value),
    removeItem: (name) => kept.delete(name),
  });
  // The page of before a reload never goes on
  function open(until = Infinity) {
    const updates = new Updates({
      storage,
      now,
      wait: (ms) => {
        time += ms;
        return time > until ? new Promise(() => {}) : Promise.resolve();
      },
    });
    updates.listen(() => {
      const { state } = updates;
      if (log.at(-1) !== state.phase) log.push(state.phase);
      const text = announce(state);
      if (said.at(-1) !== text) said.push(text);
      describe(state, time); // never throws
    });
    return updates;
  }
  const settle = () => new Promise((resolve) => setTimeout(resolve, 20));
  const start = async (updates, error) => {
    const reason = await updates.start(device, otaOf({ nodes: [ota.node()] }), { to: "v1.3.0", error });
    await settle();
    return reason;
  };
  return {
    ...{ ota, device, log, said, asked, all, kept, now, open, settle, start },
    pass: (ms) => (time += ms),
    loseStart: (when) => (losesStart = when),
  };
}
const shown = (updates, time) => describe(updates.state, time);

test("an ESP32 that updates itself", async () => {
  const { log, said, open, start, kept, now, asked } = rig(ESP32, PLANS.esp32(60));
  const updates = open();
  assert.equal(await start(updates), "");
  // Its trial is over before the page notices that it is back
  assert.deepEqual(log, ["starting", "connecting", "downloading", "verifying", "restarting", "done"]);
  assert.deepEqual(said, [
    "Updating to v1.3.0: connecting",
    ...[0, 25, 50, 75].map((percent) => `Downloading, ${percent} %`),
    "Updating to v1.3.0: checking the image",
    "Updating to v1.3.0: restarting",
    "Updated: v1.3.0 runs. The device has confirmed it.",
  ]);
  assert.equal(shown(updates, now()).title, "Updated: v1.3.0 runs");
  assert.equal(kept.size, 0);
  assert.equal(updates.occupied, "");
  // Not asked harder than every two seconds
  asked.slice(1).forEach((time, i) => assert.ok(time - asked[i] >= 2000));
});

test("an ESP8266 is silent while it fetches, which is expected for as long as it can take", async () => {
  const { log, open, start, device } = rig(ESP8266, PLANS.esp8266(280));
  const updates = open();
  const details = new Set();
  updates.listen(() => updates.state.phase === "silent" && details.add(describe(updates.state, updates.now()).detail));
  await start(updates);
  assert.deepEqual(log, ["starting", "connecting", "silent", "trial", "done"]);
  assert.equal(details.size, 1);
  assert.match([...details][0], /^This is expected/);

  const late = begin({ id: "a", chip: device.about.chip, from: "v1.2.0", to: "v1.3.0", at: 0 });
  assert.match(describe({ ...late, phase: "silent" }, 7 * MINUTE).detail, /should have been back/);
});

test("a new version that does not work", async () => {
  for (const [uname, plan] of [
    [ESP32, PLANS.undone()],
    [ESP8266, PLANS.undone8266()],
  ]) {
    const { open, start, now, kept } = rig(uname, plan);
    const updates = open();
    await start(updates);
    const { title, detail, bad } = shown(updates, now());
    assert.equal(title, "Undone: v1.2.0 runs again");
    assert.match(detail, /^v1\.3\.0 did not work.* It says: the last update did not work and was undone\.$/);
    assert.ok(bad);
    assert.equal(kept.size, 0);
  }
});

test("an update that fails says why, and when the source has something else than the hub", async () => {
  const first = rig(ESP32, PLANS.fails());
  const updates = first.open();
  await first.start(updates);
  assert.equal(shown(updates, 0).title, "Not updated: v1.2.0 still runs");
  assert.equal(shown(updates, 0).detail, "The device says: the server answered with status 404.");

  const other = rig(ESP32, [{ for: 3, mode: "connecting" }, { error: "already installed" }], { offered: "v1.2.0" });
  const again = other.open();
  await other.start(again);
  assert.match(shown(again, 0).detail, /Its source has v1\.2\.0, and the hub has v1\.3\.0/);
});

test("the power goes in the middle", async () => {
  const { open, start, now } = rig(ESP32, PLANS.power());
  const updates = open();
  await start(updates);
  assert.match(shown(updates, now()).detail, /restarted without the new version/);
});

test("a device that never comes back: the page stops, and looks again when told to", async () => {
  for (const [uname, plan, minutes] of [
    [ESP32, PLANS.lost(), 6],
    [ESP8266, [{ silent: true }], 13],
  ]) {
    const { open, start, now, all, settle, kept } = rig(uname, plan);
    const begun = now();
    const updates = open();
    await start(updates);
    assert.equal(updates.state.phase, "unknown");
    assert.ok(now() - begun < minutes * MINUTE, `${(now() - begun) / MINUTE} minutes`);
    assert.match(shown(updates, now()).detail, /has stopped asking/);
    assert.equal(updates.occupied, ""); // others can be updated
    const count = all.length;
    await settle();
    assert.equal(all.length, count);
    assert.equal(kept.size, 1);
    updates.again();
    await settle();
    assert.ok(all.length > count);
    assert.equal(updates.state.phase, "unknown");
  }
});

test("a reload in the middle, at every moment", async () => {
  for (const [uname, plan, end] of [
    [ESP32, PLANS.esp32(), "done"],
    [ESP32, PLANS.undone(), "undone"],
    [ESP32, PLANS.fails(), "failed"],
    [ESP8266, PLANS.esp8266(), "done"],
    [ESP8266, PLANS.undone8266(), "undone"],
  ]) {
    for (let seconds = 1; seconds < 260; seconds += 7) {
      const { open, start, now, device, settle, kept, log } = rig(uname, plan);
      const before = open(now() + seconds * 1000);
      await start(before);
      if (!isRunning(before.state)) break;
      const note = [...kept.values()][0];
      assert.deepEqual(Object.keys(JSON.parse(note)), ["id", "from", "to", "at"]);
      const after = open();
      after.resume([{ id: "other" }, device]);
      await settle();
      assert.equal(after.state.phase, end, `${end}, reload after ${seconds} s: ${log}`);
      assert.equal(kept.size, 0);
    }
  }
});

test("a reload long after the start asks once", async () => {
  const { open, start, now, device, settle, all, pass } = rig(ESP8266, [{ silent: true }]);
  await start(open(now() + 5000));
  pass(60 * MINUTE);
  const count = all.length;
  const updates = open();
  updates.resume([device]);
  await settle();
  assert.equal(updates.state.phase, "unknown");
  assert.ok(all.length - count <= 1);
});

test("a reload after the page gave up asks once, and does not keep others from being updated", async () => {
  const { open, start, device, settle, all } = rig(ESP32, PLANS.lost());
  await start(open());
  const count = all.length;
  const updates = open();
  updates.resume([device]);
  await settle();
  assert.equal(updates.state.phase, "unknown");
  assert.equal(all.length - count, 1);
  assert.equal(updates.occupied, "");
});

test("a reload does nothing without a note, with a broken one, or for a device that is gone", async () => {
  const { open, device, kept, settle } = rig(ESP32, PLANS.esp32());
  for (const note of [undefined, "", "{", "null", "7", '{"id":"b","at":1}', '{"id":"a"}', '{"id":"a","at":9e15}']) {
    if (note !== undefined) kept.set("lanot-update", note);
    const updates = open();
    updates.resume([device]);
    await settle();
    assert.equal(updates.state, null, note);
  }
  const updates = new Updates({
    storage: () => {
      throw new Error("no storage");
    },
  });
  updates.resume([device]);
  assert.equal(updates.state, null);
});

test("an update that was started somewhere else", async () => {
  for (const [seconds, end] of [
    [1, "done"],
    [10, "done"],
    [32, "done"],
  ]) {
    const { ota, open, device, pass, settle, log } = rig(ESP32, PLANS.esp32());
    ota.value("api/ota/start");
    pass(seconds * 1000);
    const updates = open();
    updates.adopt(device, "v1.3.0");
    await settle();
    assert.equal(updates.state.phase, end, `${seconds}: ${log}`);
  }
});

test("one at a time", async () => {
  const { open, start, now, device } = rig(ESP32, PLANS.esp32());
  const updates = open(now() + 5000);
  await start(updates);
  assert.equal(updates.occupied, "Greenhouse is being updated");
  assert.match(await start(updates), /One at a time/);
  const { state } = updates;
  updates.adopt({ ...device, id: "b" });
  assert.equal(updates.state, state);
});

test("what start answers instead of starting", async () => {
  for (const [answer, reason] of [
    ["No update source configured", /its configuration has no url/],
    ["Updates are off, this image has no public key", /without a public key/],
    ["Too soon after the last attempt", /^The device says: Too soon/],
  ]) {
    const { open, start } = rig(ESP32, [], { answer });
    const updates = open();
    assert.match(await start(updates), reason);
    assert.equal(updates.state, null);
  }
});

test("a refused command is not an update", async () => {
  const { open, start, device } = rig(ESP32, PLANS.esp32());
  const updates = open();
  const { call } = device;
  device.call = async () => {
    throw new ApiError("failed", "Refused: wrong signature");
  };
  await assert.rejects(start(updates), /wrong signature/);
  assert.equal(updates.state, null);
  device.call = call;
  assert.equal(await start(updates), "");
});

test("a start whose answer is lost: an old error is not taken for a new one", async () => {
  for (const error of ["the last update did not work and was undone", "the server answered with status 404", "none"]) {
    const { open, start, now, loseStart } = rig(ESP32, PLANS.esp32(), { error });
    loseStart("before");
    const updates = open();
    await start(updates, error);
    assert.equal(shown(updates, now()).detail, "The device did not start the update.");
  }
  const { open, start, loseStart } = rig(ESP32, PLANS.esp32());
  loseStart("after");
  const updates = open();
  await start(updates);
  assert.equal(updates.state.phase, "done");
});

test("answers that come late change nothing", () => {
  let state = begin({ id: "a", from: "v1.2.0", to: "v1.3.0", at: 1000 });
  state = next(state, { at: 5000, mode: "downloading", percent: 40 });
  assert.equal(next(state, { at: 4000, mode: "connecting" }), state);
  assert.equal(next(state, { at: 4000, lost: "offline" }), state);
  state = next(state, { at: 9000, mode: "idle", runs: "v1.3.0", trial: false, uptime: 3 });
  assert.equal(state.phase, "done");
  for (const late of [
    { at: 8000, mode: "restarting" },
    { at: 10_000, lost: "offline" },
    { at: 10_000, mode: "idle", runs: "v1.2.0", trial: false, error: "x", uptime: 1 },
  ]) {
    assert.equal(next(state, late), state);
  }
  assert.equal(giveUp(state, 1e12), state);
});

test("a restart between two answers is not mistaken for the end", () => {
  const state = next(begin({ id: "a", from: "v1.2.0", to: "v1.3.0", at: 0 }), { at: 5000, mode: "restarting" });
  // `trial` was read from the new version, and the rest from the old one, which it went back to
  assert.equal(next(state, { at: 9000, mode: "idle", runs: "v1.2.0", trial: true, uptime: 1 }).phase, "restarting");
  // The hub is gone, which says nothing about the device
  const without = next(state, { at: 9000, lost: "hub" });
  assert.equal(without.phase, "restarting");
  assert.match(describe(without, 9000).detail, /^The hub does not answer/);
  assert.equal(announce(without), announce(state));
});

test("firmware from before there was a trial", () => {
  const state = begin({ id: "a", from: "v1.4.0", to: "v1.3.0", at: 0 });
  const done = next(state, { at: 60_000, mode: "idle", runs: "v1.3.0", trial: undefined, uptime: 5 });
  assert.match(describe(done, 60_000).detail, /too old to tell/);
});

test("what the hub has for a device", () => {
  const offer = (relation, refused) =>
    describeOffer({ version: "v1.3.0", signature: "valid", source: "directory", relation, refused });
  assert.equal(describeOffer(undefined), null);
  assert.equal(offer("newer").button, "Update to v1.3.0");
  assert.equal(offer("newer").origin, "From the directory of the hub. Signature checked by the hub.");
  assert.equal(offer("older").button, "Go back to v1.3.0");
  assert.equal(offer("different").button, "Install v1.3.0");
  assert.deepEqual([offer("same", "already installed").button, offer("same", "already installed").refused], ["", ""]);
  assert.equal(offer("older", "the image is older than the running one").button, "");
  assert.equal(offer("newer", "not signed").refused, "Would be refused: not signed");
});

test("text from outside is one short line", () => {
  assert.equal(cut("a\n\tb\u202ec"), "a b c");
  assert.equal(cut("x".repeat(500), 10), `${"x".repeat(10)}…`);
  assert.equal(cut(null), "");
  assert.equal(cut({}), "[object Object]");
  const state = { ...begin({ id: "a", to: "y".repeat(900), at: 0 }), phase: "failed", error: "z".repeat(5000) };
  const { title, detail } = describe(state, 0);
  assert.ok(title.length + detail.length < 400);
});

test("the addresses of an update come from the schema, and only commands count", () => {
  const node = (methods) => ({ nodes: [{ class: "Ota", methods }] });
  const start = { name: "start", url: "api/up/start", command: "us", auth: "signed" };
  const mode = { name: "mode", url: "api/up/mode" };
  assert.deepEqual(otaOf(node([start, mode])), { start: start.url, sign: "us", mode: mode.url });
  assert.equal(otaOf(node([start])), null);
  assert.equal(otaOf(node([start, { ...mode, url: "../../b/api/up/mode" }])), null);
  for (const schema of [null, {}, { nodes: [] }, { nodes: [{ class: "Ota" }] }]) assert.equal(otaOf(schema), null);
});
