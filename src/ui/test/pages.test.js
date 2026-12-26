// The two built pages. Needs `npm run build` first.
import assert from "node:assert/strict";
import { existsSync, readFileSync } from "node:fs";
import { test } from "node:test";
import { gunzipSync } from "node:zlib";

const file = (name) => new URL(`../dist/${name}`, import.meta.url);
const options = { skip: existsSync(file("hub.html")) ? false : "dist/ is not built" };
const read = (name) => readFileSync(file(name), "utf8");

test("only the page of the hub has the list of a hub", options, () => {
  for (const text of ["hub/v1/devices", "Found on the network", "All devices"]) {
    assert.ok(read("hub.html").includes(text), text);
    assert.ok(!read("index.html").includes(text), text);
  }
});

test("both pages show and set up a device", options, () => {
  for (const name of ["index.html", "hub.html"]) {
    for (const text of ["schema/v2", "Pause updates", "WiFi setup", "Device key", "Rename", "Name of this device"]) {
      assert.ok(read(name).includes(text), `${name}: ${text}`);
    }
  }
});

test("the firmware gets the page of a device", options, () => {
  assert.equal(gunzipSync(readFileSync(file("index.html.gz"))).toString(), read("index.html"));
});

test("only the page of the hub updates devices", options, () => {
  for (const text of ["hub/v1/firmware", "Firmware images", "Update to", "lanot-update"]) {
    assert.ok(read("hub.html").includes(text), text);
    assert.ok(!read("index.html").includes(text), text);
  }
});
