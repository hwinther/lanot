// The page's requests against the firmware's own server. Needs the simulator: the Dockerfile sets DEVICE_SIM to it.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { readFileSync } from "node:fs";
import { after, before, test } from "node:test";
import { Device, hubDevices } from "../src/api.js";

const options = { skip: process.env.DEVICE_SIM ? false : "DEVICE_SIM is not set" };
const base = "http://127.0.0.1:8080/";
const dist = new URL("../dist", import.meta.url).pathname;
let simulator;

before(async () => {
  if (options.skip) return;
  simulator = spawn(process.env.DEVICE_SIM, ["--page", `${dist}/index.html.gz`], { stdio: "inherit" });
  for (let attempt = 1; ; ++attempt) {
    try {
      return await new Device({ base }).info("version");
    } catch (error) {
      if (attempt === 50) throw error;
      await new Promise((resolve) => setTimeout(resolve, 100));
    }
  }
});

after(async () => {
  if (!simulator) return;
  const exit = once(simulator, "exit");
  simulator.kill();
  await exit;
});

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
