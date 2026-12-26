import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import {
  buildModel,
  collectArgs,
  formatUptime,
  formatValue,
  friendly,
  namesOf,
  parseUname,
  SchemaError,
} from "../src/model.js";

// Written by the firmware code itself: see dev/sim in README.md
const schema = JSON.parse(readFileSync(new URL("schema.json", import.meta.url), "utf8"));
const model = buildModel(schema);
const node = (title) => model.nodes.find((n) => n.title === title);

test("a bool that can be set is a switch, and hides on and off of a Led", () => {
  assert.deepEqual(
    node("Blue led").controls.map((c) => [c.name, c.control, c.poll]),
    [["value", "switch", true]],
  );
});

test("readable values are polled and have no inputs", () => {
  const [value] = node("Door").controls;
  assert.deepEqual([value.control, value.poll, value.args.length], ["field", true, 0]);
  assert.equal(node("Climate").controls.find((c) => c.name === "temperature").unit, "°C");
});

test("actions are buttons, or inputs when they take arguments, and are never polled", () => {
  const clear = node("Display").controls.find((c) => c.name === "clear");
  assert.deepEqual([clear.control, clear.poll], ["button", false]);
  const [beep] = node("Buzzer").controls;
  assert.deepEqual([beep.control, beep.poll, beep.args.length], ["field", false, 3]);
});

function one(method, className = "New") {
  const methods = [{ url: "api/x/m", replies: true, kind: "read", type: "int", unit: null, args: [], ...method }];
  return buildModel({ version: 1, device: "D", nodes: [{ path: "root.x", class: className, methods }] }).nodes[0]
    ?.controls[0];
}

test("a read that needs an argument is not polled", () => {
  assert.equal(one({ name: "m", args: [{ name: "pin", type: "int", required: true, unit: null }] }).poll, false);
});

test("on and off stay when there is no switch to replace them", () => {
  assert.equal(one({ name: "on", kind: "action", replies: false }, "Led").control, "button");
});

test("a class named like something every object has is no problem", () => {
  assert.equal(one({ name: "m" }, "constructor").control, "field");
});

test("the setup page takes over connect, but only when there is one", () => {
  const network = (options) => {
    const built = buildModel(schema, options);
    return [built.wifi, built.nodes.find((n) => n.title === "Net").controls.map((c) => c.name)];
  };
  const [wifi, all] = network();
  assert.equal(wifi.connect, "api/net/connect");
  assert.equal(wifi.setup_open, "api/net/setup_open");
  assert.deepEqual(all, [
    "connect",
    "connected_for",
    "disconnect_reason",
    "disconnect_rssi",
    "disconnects",
    "error",
    "forget",
    "ip",
    "last_disconnect",
    "lowest_rssi",
    "mode",
    "rssi",
    "setup_open",
    "ssid",
  ]);
  const [, rest] = network({ setupPage: true });
  assert.deepEqual(rest, [
    "connected_for",
    "disconnect_reason",
    "disconnect_rssi",
    "disconnects",
    "error",
    "forget",
    "ip",
    "last_disconnect",
    "lowest_rssi",
    "mode",
    "rssi",
    "ssid",
  ]);
  // Another node, or one that lacks something, has none
  const nodes = schema.nodes.map((n) => ({ ...n, methods: n.methods.filter((m) => m.name !== "setup_open") }));
  const older = buildModel({ ...schema, nodes }, { setupPage: true });
  assert.equal(older.wifi, null);
  assert.ok(older.nodes.find((n) => n.title === "Net").controls.some((c) => c.name === "connect"));
});

test("the scan is for the setup page only, and older firmware has none", () => {
  const { wifi } = buildModel(schema);
  assert.deepEqual([wifi.scan, wifi.networks], ["api/net/scan", "api/net/networks"]);
  const older = schema.nodes.map((n) => ({
    ...n,
    methods: n.methods.filter((m) => m.name !== "scan" && m.name !== "networks"),
  }));
  const without = buildModel({ ...schema, nodes: older });
  assert.equal(without.wifi.connect, "api/net/connect");
  assert.equal(without.wifi.scan, undefined);
  assert.deepEqual(without.nodes, buildModel(schema).nodes);
});

test("what needs an open setup network is marked, if the device can tell whether it is open", () => {
  const marked = (from, options) => {
    const net = buildModel(from, options).nodes.find((n) => n.title === "Net");
    return [net.setupOpen, net.controls.filter((c) => c.needsSetup).map((c) => c.name)];
  };
  assert.deepEqual(marked(schema), ["api/net/setup_open", ["connect", "forget"]]); // through a hub
  assert.deepEqual(marked(schema, { setupPage: true }), ["api/net/setup_open", ["forget"]]);
  const without = (test) => ({
    ...schema,
    nodes: schema.nodes.map((n) => ({ ...n, methods: n.methods.filter(test) })),
  });
  assert.deepEqual(marked(without((m) => m.name !== "setup_open")), [null, []]);
  // Also when there is no setup page, because something else is missing
  assert.deepEqual(marked(without((m) => m.name !== "ip")), ["api/net/setup_open", ["connect", "forget"]]);
  assert.ok(model.nodes.every((n) => n.title === "Net" || n.setupOpen === null));
});

test("commands outside api/ are left out", () => {
  for (const url of ["reset", "api/../reset", "api/x/../../y", "//example.com/api/x", "api/x?a=b", "api/", null]) {
    assert.equal(one({ name: "m", url }), undefined, String(url));
  }
});

test("commands on the root use the name of the device", () => {
  const methods = [
    { name: "test1", url: "api/test1", replies: true, kind: "read", type: "bool", unit: null, args: [] },
  ];
  const built = buildModel({ version: 1, device: "LocalTest", nodes: [{ path: "root", class: "LocalTest", methods }] });
  assert.equal(built.nodes[0].title, "LocalTest");
});

test("uname tells the chip, the version and the board", () => {
  for (const [uname, chip, version, board] of [
    ["esp32 NodeTest v0.2.5-52-g0aff252 v6.1.1 nodemcu-32s ESP-IDF", "esp32", "v0.2.5-52-g0aff252", "nodemcu-32s"],
    [
      "esp8266 NodeTest v0.2.5-60-g17f5219 v3.4-114-g57350732 nodemcu-esp12e ESP8266_RTOS_SDK",
      "esp8266",
      "v0.2.5-60-g17f5219",
      "nodemcu-esp12e",
    ],
    [
      "esp32c6 NodeTest v0.2.5-64-gbe7399b v6.1.1 esp32-c6-devkitc-1 ESP-IDF",
      "esp32c6",
      "v0.2.5-64-gbe7399b",
      "esp32-c6-devkitc-1",
    ],
    // MicroPython, as in the tests of the hub
    [
      "esp32 NodeTest 1.29.0 v1.29.0 on 2026-08-24 Generic ESP32 module with ESP32 MicroPython",
      "esp32",
      "1.29.0",
      "Generic ESP32 module with ESP32",
    ],
    // Without the board, only a chip and a name, and nothing
    ["esp32 NodeTest v0.1.0 v5.0", "esp32", "v0.1.0", ""],
    ["mock Simulated", "mock", undefined, ""],
    ["", "", undefined, ""],
    [null, "", undefined, ""],
    // Text like any other: the page only ever sets it as text
    ["esp32 NodeTest <i>v1</i> v6 <b>board</b> ESP-IDF", "esp32", "<i>v1</i>", "<b>board</b>"],
  ]) {
    assert.deepEqual(parseUname(uname), { chip, version, board }, String(uname));
  }
  assert.equal(parseUname("x".repeat(5000)).chip.length, 160);
  assert.ok(parseUname(`a b c d ${"board ".repeat(5000)}`).board.length < 160);
});

test("another schema version is refused", () => {
  for (const bad of [null, {}, { version: 2, nodes: [] }, { version: 1 }])
    assert.throws(() => buildModel(bad), SchemaError);
});

test("texts", () => {
  assert.equal(friendly("blue_led"), "Blue led");
  assert.deepEqual([null, true, 23.399999618530273, "", "a", 0].map(formatValue), [
    "No value",
    "On",
    "23.4",
    "Empty",
    "a",
    "0",
  ]);
  assert.deepEqual(["0 seconds", "59 seconds", "4242 seconds", "90000 seconds", "?"].map(formatUptime), [
    "0 s",
    "59 s",
    "1 h 10 min",
    "1 d 1 h",
    "?",
  ]);
});

test("empty inputs are left out", () => {
  assert.deepEqual(collectArgs([{ name: "a" }, { name: "b" }], ["1", ""]), { a: "1" });
});

test("a device has a name of its own, none yet, or cannot have one", () => {
  assert.equal(model.own, "");
  assert.equal(buildModel({ ...schema, name: "Blåbær på kjøkkenet" }).own, "Blåbær på kjøkkenet");
  assert.equal(buildModel({ ...schema, name: "x".repeat(1000) }).own.length, 64);
  assert.equal(buildModel({ ...schema, commands: undefined, name: "x" }).own, null);
});

test("the name from the hub comes before the own one, and the class stays in sight", () => {
  const added = (name, named) => ({ name, about: { named } });
  assert.deepEqual(namesOf({}, undefined, undefined), ["Device"]);
  assert.deepEqual(namesOf({}, "", "NodeTest"), ["NodeTest"]);
  assert.deepEqual(namesOf({}, null, "NodeTest"), ["NodeTest"]);
  assert.deepEqual(namesOf({}, "Stue", "NodeTest"), ["Stue", "NodeTest"]);
  assert.deepEqual(namesOf(added("Lamp", true), "Stue", "NodeTest"), ["Lamp", "Stue", "NodeTest"]);
  assert.deepEqual(namesOf(added("NodeTest 192.0.2.9"), "Stue", "NodeTest"), ["Stue", "NodeTest"]);
  assert.deepEqual(namesOf(added("NodeTest 192.0.2.9"), "", "NodeTest"), ["NodeTest 192.0.2.9"]);
});
