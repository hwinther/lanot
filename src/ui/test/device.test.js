// The page's requests against the firmware's own server. Needs the simulator: the Dockerfile sets DEVICE_SIM to it.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { after, before, test } from "node:test";
import { Device } from "../src/api.js";

const options = { skip: process.env.DEVICE_SIM ? false : "DEVICE_SIM is not set" };
const base = "http://127.0.0.1:8080/";
let simulator;

before(async () => {
  if (options.skip) return;
  simulator = spawn(process.env.DEVICE_SIM, { stdio: "inherit" });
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
