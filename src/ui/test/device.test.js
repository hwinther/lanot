// The page's requests against the firmware's own server. Needs the simulator: the Dockerfile sets DEVICE_SIM to it.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { readFileSync } from "node:fs";
import { after, before, test } from "node:test";
import { Device, hubDevices } from "../src/api.js";
import { buildModel } from "../src/model.js";
import { keepKey } from "../src/sign.js";
import { findNetworks, findSetup, joinNetwork } from "../src/wifi.js";

const options = { skip: process.env.DEVICE_SIM ? false : "DEVICE_SIM is not set" };
const base = "http://127.0.0.1:8080/";
const dist = new URL("../dist", import.meta.url).pathname;
let simulator;

async function start(...args) {
  simulator = spawn(process.env.DEVICE_SIM, args, { stdio: "inherit" });
  for (let attempt = 1; ; ++attempt) {
    try {
      return await new Device({ base }).info("version");
    } catch (error) {
      if (attempt === 50) throw error;
      await new Promise((resolve) => setTimeout(resolve, 100));
    }
  }
}

async function stop() {
  if (!simulator || simulator.exitCode !== null) return;
  const exit = once(simulator, "exit");
  simulator.kill();
  await exit;
}

before(() => options.skip || start("--page", `${dist}/index.html.gz`));
after(stop);

test("the device serves the page, once for each version of it", options, async () => {
  const response = await fetch(base);
  assert.equal(response.headers.get("content-type"), "text/html; charset=utf-8");
  assert.equal(await response.text(), readFileSync(`${dist}/index.html`, "utf8"));
  const again = await fetch(base, { headers: { "If-None-Match": response.headers.get("etag") } });
  assert.equal(again.status, 304);
});

test("a page from a device finds no hub", options, async () => {
  const realFetch = globalThis.fetch;
  globalThis.fetch = (url, init) => realFetch(new URL(url, base), init); // as a browser does
  try {
    assert.equal(await hubDevices(), null);
  } finally {
    globalThis.fetch = realFetch;
  }
});

test("text arrives at the device as it was written", options, async () => {
  const device = new Device({ base });
  const texts = [
    "a b",
    "blåbærsyltetøy ÆØÅ",
    `"#%&'+<>=?/\\;`,
    "a%20b",
    "100 %",
    "€ 😀",
    "æ".repeat(82),
    "x".repeat(400),
  ];
  for (const text of texts) {
    assert.equal(await device.call("api/display/text", { text }), text);
    assert.equal(await device.call("api/display/text"), text);
  }
});

test("a device without a key does not take a name from the network", options, async () => {
  const device = new Device({ base });
  await assert.rejects(device.rename("Stue"), { message: "Refused: this device has no key yet" });
  assert.equal(buildModel(await device.schema()).own, "");
});

test("the firmware refuses what the page refuses", options, async () => {
  const device = new Device({ base });
  await device.call("api/display/text", { text: "before" });
  for (const text of ["%0A", "%09", "%00", "%7F", "%C2%85", "%ED%A0%BD"]) {
    assert.equal((await fetch(`${base}api/display/text?text=${text}`)).status, 400, text);
  }
  assert.equal(await device.call("api/display/text"), "before");
});

test("the device forgets its network only while the setup network is open", options, async () => {
  const device = new Device({ base });
  const { wifi } = buildModel(await device.schema());
  assert.equal(await device.call(wifi.setup_open), false);
  // From outside the setup network these need a signature
  await assert.rejects(device.call(wifi.forget), /Refused: this device has no key yet/);
  await assert.rejects(device.call(wifi.scan), /Refused: this device has no key yet/);
  assert.equal(await device.call(wifi.networks), "Only available in setup mode");
  assert.notEqual(await device.call(wifi.ssid), "");
  await stop();
  await start("--open");
  while ((await device.call(wifi.mode)) !== "connected") await new Promise((resolve) => setTimeout(resolve, 100));
  assert.equal(await device.call(wifi.setup_open), true);
  assert.equal(await device.call(wifi.forget), "ok");
  assert.equal(await device.call(wifi.ssid), "");
  assert.equal(await device.call(wifi.mode), "setup");
  await stop();
  await start();
});

test("commands that need the device key are signed with the one that was entered", options, async () => {
  const id = "a0b1c2d3e4f5";
  const key = Array.from({ length: 32 }, (_, i) => i.toString(16).padStart(2, "0")).join(""); // that of --key
  await stop();
  await start("--key");
  const device = new Device({ base });
  assert.deepEqual(await device.auth(), { id, number: 0, state: "key" });
  await assert.rejects(device.call("reset", {}, { sign: "reset" }), /Refused: needs a signature/);
  keepKey(id, "ff".repeat(32));
  await assert.rejects(device.call("reset", {}, { sign: "reset" }), /Refused: wrong signature/);
  keepKey(id, key);
  assert.equal(await device.call("reset", {}, { sign: "reset" }), "ok");
  // From several places at once, and with characters that are encoded
  const answers = ["a b", "blå & bær"].map((text) => device.call("api/display/text", { text }, { sign: "sst" }));
  assert.deepEqual(await Promise.all(answers), ["a b", "blå & bær"]);
  assert.equal(await device.call("reset", {}, { sign: "reset" }), "ok");
  // By the name in the schema. Signed right, so what refuses it is the closed setup network
  const { nodes, signs } = buildModel(await device.schema());
  assert.ok(signs);
  const forget = nodes.flatMap((node) => node.controls).find((c) => c.name === "forget");
  assert.equal(await device.call(forget.url, {}, { sign: forget.sign }), "Only available in setup mode");
  assert.equal((await device.auth()).number, 3);
  // The name, as it was typed
  for (const name of ['Blåbær & co = "best"', "100 % 🌱", ""]) {
    assert.equal(await device.rename(name), name);
    assert.equal(buildModel(await device.schema()).own, name);
  }
  await assert.rejects(device.rename("æ".repeat(25)), /at most 48 bytes/);
  await assert.rejects(device.rename("a\u202eb"), /invisible characters/);
  keepKey(id);
  await stop();
  await start();
});

test("an open device takes commands without a key and says so", options, async () => {
  await stop();
  await start("--unsigned");
  const device = new Device({ base });
  assert.equal((await device.auth()).state, "unsigned");
  assert.equal(await device.call("reset", {}, { sign: "reset" }), "ok");
  assert.equal(await device.rename(" Bod "), "Bod");
  await stop();
  await start("--unsigned", "--key"); // with a key it is not open, whatever the option says
  assert.equal((await device.auth()).state, "key");
  await assert.rejects(device.call("reset", {}, { sign: "reset" }), /Refused: needs a signature/);
  await stop();
  await start();
});

// The state machine is the firmware's, so this takes as long as it does there: about 25 seconds. The last test, because
// the simulator ends with the setup network.
test("WiFi setup: a wrong password, then the right one", options, async () => {
  const device = new Device({ base });
  assert.equal(await findSetup(device), null); // on a network, as the other tests want it
  await stop();
  await start("--setup");
  assert.equal((await findSetup(device)).own, "");
  assert.equal(await device.rename("Stue på hjørnet"), "Stue på hjørnet"); // without a key, as in the form
  const wifi = await findSetup(device);
  assert.equal(wifi.own, "Stue på hjørnet");

  // Not in the list: a hidden network, a name that is not UTF-8 and one with a line break
  const inRange = ["Home", 'Blåbær & co = "best"', "Guest", "Cafe upstairs 2.4 GHz only 32 b."];
  assert.equal(await device.call(wifi.networks), null);
  assert.deepEqual(await findNetworks(device, wifi), inRange);
  assert.deepEqual(await findNetworks(device, wifi, { delay: () => assert.fail("scanned again") }), inRange);
  // The request to connect ends a scan, and there is no other one until it is over
  assert.equal(await device.call(wifi.scan), "ok");
  assert.equal(await device.call(wifi.networks), null);

  const errors = [];
  const refusals = [];
  const tell = ({ error }) => {
    errors.push(error);
    device.call(wifi.scan).then((answer) => refusals.push(answer), refusals.push);
  };
  const wrong = await joinNetwork(device, wifi, { ssid: "Blåbær & co", password: "wrong pass" }, { tell });
  assert.deepEqual(wrong, { state: "failed", error: "wrong password" });
  assert.deepEqual([...new Set(errors)], ["none", "wrong password"]);
  assert.ok(await findSetup(device)); // still open
  assert.deepEqual([...new Set(refusals)], ["Busy, try again"]);

  const password = "blå+bær%20&=#";
  const right = await joinNetwork(device, wifi, { ssid: "Blåbær & co", password }, { tell });
  assert.deepEqual(right, { state: "connected", ssid: "Blåbær & co", address: "192.0.2.10" });
  assert.equal(await device.call(wifi.setup_open), false); // closing: only to read the address
  await assert.rejects(device.call(wifi.connect, { ssid: "x" }), /Refused/);
  if (simulator.exitCode === null) await once(simulator, "exit");
});
