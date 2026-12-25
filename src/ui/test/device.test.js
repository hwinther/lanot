// The page's requests against the firmware's own server. Needs the simulator: the Dockerfile sets DEVICE_SIM to it.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { readFileSync } from "node:fs";
import { after, before, test } from "node:test";
import { Device, hubDevices } from "../src/api.js";
import { buildModel } from "../src/model.js";
import { findSetup, joinNetwork } from "../src/wifi.js";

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
  assert.equal(await device.call(wifi.forget), "Only available in setup mode");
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

// The state machine is the firmware's, so this takes as long as it does there: about 25 seconds. The last test, because
// the simulator ends with the setup network.
test("WiFi setup: a wrong password, then the right one", options, async () => {
  const device = new Device({ base });
  assert.equal(await findSetup(device), null); // on a network, as the other tests want it
  await stop();
  await start("--setup");
  const wifi = await findSetup(device);
  assert.ok(wifi);

  const errors = [];
  const tell = ({ error }) => errors.push(error);
  const wrong = await joinNetwork(device, wifi, { ssid: "Blåbær & co", password: "wrong pass" }, { tell });
  assert.deepEqual(wrong, { state: "failed", error: "wrong password" });
  assert.deepEqual([...new Set(errors)], ["none", "wrong password"]);
  assert.ok(await findSetup(device)); // still open

  const password = "blå+bær%20&=#";
  const right = await joinNetwork(device, wifi, { ssid: "Blåbær & co", password }, { tell });
  assert.deepEqual(right, { state: "connected", ssid: "Blåbær & co", address: "192.0.2.10" });
  assert.equal(await device.call(wifi.setup_open), false); // closing: only to read the address
  assert.equal(await device.call(wifi.connect, { ssid: "x" }), "Only available in setup mode");
  if (simulator.exitCode === null) await once(simulator, "exit");
});
