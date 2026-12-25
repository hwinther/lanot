import assert from "node:assert/strict";
import { createHash, createHmac, randomBytes } from "node:crypto";
import { test } from "node:test";
import { hmac, isKey, keepKey, keyOf, sha256, sign } from "../src/sign.js";

// For tests only: 000102...1e1f
const KEY = Array.from({ length: 32 }, (_, i) => i.toString(16).padStart(2, "0")).join("");
const DEVICE = "a0b1c2d3e4f5";
const hex = (bytes) => Buffer.from(bytes).toString("hex");

test("SHA-256 and HMAC agree with Node at every length around the blocks", () => {
  for (let length = 0; length < 200; ++length) {
    const data = randomBytes(length);
    const key = randomBytes(32);
    assert.equal(hex(sha256(data)), createHash("sha256").update(data).digest("hex"));
    assert.equal(hex(hmac(key, data)), createHmac("sha256", key).update(data).digest("hex"));
  }
});

// The same as in src/firmware/test/auth_test.cpp and docs/command-authentication.md
test("commands are signed as the firmware expects", () => {
  const mac = (command, args, number) => sign(KEY, DEVICE, command, args, number)._mac;
  assert.equal(mac("reset", {}, 1), "6288733fbbb9463ac1eb767958b9295643e7460cb6e1d390aed1f55e26c13b83");
  assert.equal(mac("os", {}, 2), "45b09574ffd948eb6a291b348f5958c65f8eb6c9f279f81bf2c12715d8c5844e");
  assert.equal(
    mac("wc", { ssid: "My net & more", password: "pä=ss" }, 3),
    "482928e665ca373b7e39009f45565133fc5d74b0a649d1206fcbf0b1bac4fcd5",
  );
  assert.equal(sign(KEY.toUpperCase(), DEVICE, "reset", {}, 1)._mac, mac("reset", {}, 1));
  assert.equal(sign(KEY, DEVICE, "reset", {}, 1)._n, "1");
});

test("a key is 64 hexadecimal digits", () => {
  assert.ok(isKey(KEY));
  for (const text of ["", KEY.slice(1), `${KEY}0`, `g${KEY.slice(1)}`, `${KEY}\n`]) assert.ok(!isKey(text));
});

test("keys are kept for each device, also without storage", () => {
  for (const storage of [{}, undefined]) {
    globalThis.localStorage = storage;
    assert.ok(!keyOf(DEVICE));
    keepKey(DEVICE, KEY);
    assert.equal(keyOf(DEVICE), KEY);
    assert.ok(!keyOf("another"));
    keepKey(DEVICE);
    assert.ok(!keyOf(DEVICE));
  }
});
