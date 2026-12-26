// Turns the extended schema of a device into what is shown: nodes with controls. No DOM in here.
import { isCommandUrl } from "./api.js";

// What the schema cannot tell about a class. Everything else is shown from the schema alone, so a new module needs
// nothing here.
const CLASSES = {
  Led: { hide: ["on", "off"] }, // the switch for `value` does the same
};

// What the setup page needs from the node of the class Network, by method.
const WIFI = ["setup_open", "connect", "mode", "error", "ssid", "ip"];

// The setup page has these in a better form, and nothing else needs them. Older firmware does not have them.
const SCAN = ["scan", "networks"];

// What a node of the class Network refuses while its setup network is closed.
const NEEDS_SETUP = ["connect", "forget"];

export class SchemaError extends Error {}

export function friendly(name) {
  const text = name.replaceAll("_", " ").trim();
  return text.charAt(0).toUpperCase() + text.slice(1);
}

// One method becomes one control:
//   switch  a bool to read and set
//   button  an action without arguments
//   field   anything else: a value if `poll`, inputs if there are `args`
function control(method) {
  const args = Array.isArray(method.args) ? method.args : [];
  const readable = method.kind === "read" || method.kind === "write";
  const base = {
    name: method.name,
    label: method.name === "read" ? "Value" : friendly(method.name), // "Read 2138" is odd
    url: method.url,
    kind: method.kind,
    type: method.type,
    unit: method.unit ?? "",
    // What to sign it as, if the device wants that. A client of the setup network does not need it
    sign: method.auth ? method.command : undefined,
    replies: method.replies === true,
    args: args.map((arg) => ({ ...arg, label: friendly(arg.name), unit: arg.unit ?? "" })),
    poll: readable && method.replies === true && !args.some((arg) => arg.required),
  };
  if (base.poll && method.kind === "write" && method.type === "bool" && args.length === 1 && args[0].type === "bool") {
    return { ...base, control: "switch" };
  }
  if (method.kind === "action" && args.length === 0) return { ...base, control: "button" };
  return { ...base, control: "field" };
}

// `own` is the name that the owner gave the device, "" when there is none, or null when it cannot have one.
//
// `wifi` has the addresses for the setup page, or is null. `scan` and `networks` may be missing in it. With `setupPage` that
// page has the form, so the node of the network does not.
//
// A node with `setupOpen`, the address that tells whether the setup network is open, has controls with `needsSetup`.
export function buildModel(schema, { setupPage = false } = {}) {
  if (schema?.version !== 1 || !Array.isArray(schema.nodes)) {
    throw new SchemaError("This page does not know the schema version of the device");
  }
  let wifi = null;
  const nodes = schema.nodes.map((node) => {
    const methods = (Array.isArray(node.methods) ? node.methods : []).filter(
      (method) => typeof method.name === "string" && isCommandUrl(method.url),
    );
    let controls = methods.map(control);
    if (controls.some((c) => c.control === "switch")) {
      const hide = Object.hasOwn(CLASSES, node.class) ? CLASSES[node.class].hide : [];
      controls = controls.filter((c) => !hide.includes(c.name));
    }
    let setupOpen = null;
    if (node.class === "Network") {
      const urls = Object.fromEntries(methods.map((method) => [method.name, method.url]));
      controls = controls.filter((c) => !SCAN.includes(c.name));
      if (Object.hasOwn(urls, "setup_open")) {
        setupOpen = urls.setup_open;
        controls = controls.map((c) => (NEEDS_SETUP.includes(c.name) ? { ...c, needsSetup: true } : c));
      }
      if (WIFI.every((name) => Object.hasOwn(urls, name))) {
        wifi = urls;
        if (setupPage) controls = controls.filter((c) => c.name !== "connect" && c.name !== "setup_open");
      }
    }
    const path = String(node.path);
    const parts = path.split(".").slice(1); // without "root"
    return {
      path,
      title: parts.length > 0 ? parts.map(friendly).join(" / ") : friendly(String(schema.device)),
      className: String(node.class),
      controls,
      setupOpen,
    };
  });
  const has = (command) => Array.isArray(schema.commands) && schema.commands.some((c) => c.command === command);
  // Older firmware restarts without a signature, but the page has never had a button for it
  const signs = has("reset");
  const own = has("name") ? String(schema.name ?? "").slice(0, 64) : null;
  return { device: String(schema.device), own, wifi, signs, nodes: nodes.filter((node) => node.controls.length > 0) };
}

export function formatValue(value) {
  if (value === null || value === undefined) return "No value";
  if (typeof value === "boolean") return value ? "On" : "Off";
  if (typeof value === "number") return String(Math.round(value * 100) / 100);
  if (typeof value === "string") return value === "" ? "Empty" : value;
  return JSON.stringify(value);
}

// What a device says about itself: "esp32 NodeTest v1.2.0 v6.1.1 nodemcu-32s ESP-IDF". The rules are those of parts() in
// ../../hub/discovery.go: the board may be several words, and MicroPython has "v1.29.0 on 2026-08-24" before it. What a
// shorter answer lacks is empty or undefined.
export function parseUname(uname) {
  const words = String(uname ?? "")
    .slice(0, 160) // as much as the firmware writes
    .trim()
    .split(/\s+/);
  const board = words.slice(words[4] === "on" ? 6 : 4, -1).join(" ");
  return { chip: words[0], version: words[2], board };
}

// The answer to `uptime` is "4242 seconds".
export function formatUptime(text) {
  const seconds = Number.parseInt(text, 10);
  if (Number.isNaN(seconds)) return String(text);
  const units = [
    [86400, "d"],
    [3600, "h"],
    [60, "min"],
    [1, "s"],
  ];
  const first = units.findIndex(([size]) => seconds >= size);
  if (first < 0) return "0 s";
  let rest = seconds;
  const parts = [];
  for (const [size, unit] of units.slice(first, first + 2)) {
    const count = Math.floor(rest / size);
    rest -= count * size;
    if (count > 0) parts.push(`${count} ${unit}`);
  }
  return parts.join(" ");
}

// Input texts to arguments. Empty inputs are left out; required ones cannot be.
export function collectArgs(args, texts) {
  const result = {};
  args.forEach((arg, i) => {
    if (texts[i] !== "") result[arg.name] = texts[i];
  });
  return result;
}

// What to call a device, and after that its other names. The name that someone gave it in the hub comes first, then `own`,
// which it has itself. `kind` is the name of all devices like it.
export function namesOf({ name, about }, own, kind) {
  const title = (about?.named && name) || own || name || kind || "Device";
  return [title, ...new Set([own, kind].filter((other) => other && !title.includes(other)))];
}
