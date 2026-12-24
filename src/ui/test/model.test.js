import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { buildModel, collectArgs, formatUptime, formatValue, friendly, SchemaError } from "../src/model.js";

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
