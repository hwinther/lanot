// Talks to devices, directly or through the hub. The paths are the same in both cases; only the base and the way a
// command is sent differ. See "Hub API" in README.md.

import { keyOf, sign } from "./sign.js";

const TIMEOUT_MS = 12000;

// kind: "offline" (the device does not answer), "hub" (the hub does not), "missing" (404), "failed" (anything else)
export class ApiError extends Error {
  constructor(kind, message) {
    super(message);
    this.kind = kind;
  }
}

// As the hub. The firmware takes 512 bytes, counted after the encoding.
const MAX_QUERY = 500;

// Arguments as the firmware decodes them. It takes + as a plus, so URLSearchParams, which writes + for a space, does
// not fit. Throws for what the firmware refuses.
export function encodeArgs(args) {
  const pairs = Object.entries(args).map(([name, value]) => {
    // Control characters, and halves of a surrogate pair, which have no encoding
    if (/[\p{Cc}\p{Cs}]/u.test(name + value)) {
      throw new ApiError("failed", "The device cannot take line breaks, tabs or other control characters");
    }
    return `${encodeURIComponent(name)}=${encodeURIComponent(value)}`;
  });
  const query = pairs.join("&");
  if (query.length > MAX_QUERY) throw new ApiError("failed", "This is too long for the device");
  return query;
}

// URLs come from the device. Without this check one could point at another device behind the same hub.
export function isCommandUrl(url) {
  return typeof url === "string" && /^api(\/\w+)+$/.test(url);
}

// The commands outside the node tree that the page uses.
const OTHERS = ["reset", "key", "name"];

// Runs one task at a time, because a device has places for three HTTP clients and other programs use them too.
// Urgent tasks, the ones a person is waiting for, go first.
export class Queue {
  #urgent = [];
  #normal = [];
  #busy = false;

  run(task, urgent = false) {
    return new Promise((resolve, reject) => {
      (urgent ? this.#urgent : this.#normal).push(() => task().then(resolve, reject));
      this.#next();
    });
  }

  async #next() {
    if (this.#busy) return;
    this.#busy = true;
    for (let job; (job = this.#urgent.shift() ?? this.#normal.shift());) await job();
    this.#busy = false;
  }
}

async function request(url, options, viaHub, timeout = TIMEOUT_MS) {
  let response;
  let body = null;
  try {
    response = await fetch(url, { cache: "no-store", signal: AbortSignal.timeout(timeout), ...options });
    const text = await response.text();
    try {
      body = JSON.parse(text);
    } catch {
      // Error responses of a device are empty
    }
  } catch {
    throw viaHub
      ? new ApiError("hub", "The hub does not answer")
      : new ApiError("offline", "The device does not answer");
  }
  if (response.ok && body !== null) return body;
  if (response.ok) throw new ApiError("failed", "The answer is not JSON");
  // The hub has a message, and a device that refuses a command says why as its value
  const text = body?.message ?? body?.value;
  const message = typeof text === "string" ? text : `The answer was status ${response.status}`;
  if (body?.error === "device_offline") throw new ApiError("offline", message);
  // The hub no longer passes anything on to the device. That is not a device that lacks something.
  const missing = response.status === 404 && body?.error !== "unknown_device";
  throw new ApiError(missing ? "missing" : "failed", message);
}

const post = (body) => ({
  method: "POST",
  headers: { "Content-Type": "application/json" },
  body: JSON.stringify(body),
});

function parseAuth(text) {
  const [scheme, id, number, state] = String(text).split(" ");
  if (scheme !== "lanot1") throw new ApiError("failed", "This page does not know how to sign for this device");
  return { id, number: Number(number), state };
}

export class Device {
  #queue = new Queue();

  constructor({ id = "", name = "", base = "", viaHub = false } = {}) {
    Object.assign(this, { id, name, base, viaHub });
  }

  #get(path, { urgent, timeout } = {}) {
    return this.#queue.run(() => request(this.base + path, {}, this.viaHub, timeout), urgent);
  }

  schema() {
    return this.#get("schema/v2");
  }

  // "uname", "uptime", "auth" or "name"
  async info(name) {
    return (await this.#get(name)).value;
  }

  // args: an object with strings. `urgent` goes before what waits, `timeout` is in milliseconds. With `sign`, which is the
  // name of the command in the text protocol, it is signed if this browser has the key.
  async call(url, args = {}, { urgent = false, timeout, sign: command } = {}) {
    if (!isCommandUrl(url) && !OTHERS.includes(url)) {
      throw new ApiError("failed", "The device described a command with an invalid address");
    }
    encodeArgs(args); // or the command would be asked for a number first
    return this.#queue.run(async () => {
      const all = command ? await this.#signed(command, args) : args;
      const query = encodeArgs(all); // checked here for the hub too, which encodes for itself
      // Through the hub a command is a POST, which other web sites cannot send
      if (this.viaHub) return (await request(this.base + url, post(all), true, timeout)).value;
      return (await request(this.base + url + (query && `?${query}`), {}, false, timeout)).value;
    }, urgent);
  }

  // Gives the device another name, or none if it is empty. Returns what it is called now: it cuts off spaces, for example.
  async rename(name) {
    const answer = await this.call("name", { value: name }, { urgent: true, sign: "name" });
    if (answer !== "ok") throw new ApiError("failed", String(answer));
    return (await this.info("name")) ?? "";
  }

  // What signing needs: the ID of the device, the last number it has seen, and "key", "nokey", "unsigned" or "error".
  async auth() {
    return parseAuth(await this.info("auth"));
  }

  async #signed(command, args) {
    const { id, number, state } = parseAuth((await request(`${this.base}auth`, {}, this.viaHub)).value);
    const key = keyOf(id);
    // Without a key the device says itself what is wrong, or takes the command
    return state === "key" && key ? sign(key, id, command, args, number + 1) : args;
  }
}

// The list of the hub this page came from, or null when it came from a device, which answers 404. `devices` are the added
// ones, where `about` is what the hub tells of each. `found` are the ones that wait, or null without discovery.
export async function hubDevices() {
  try {
    const { devices, found = null } = await request("hub/v1/devices", {}, true);
    if (!Array.isArray(devices)) throw new ApiError("failed", "The hub sent a list this page does not understand");
    return {
      found,
      devices: devices.map((about) => {
        const { id, name } = about;
        const base = `hub/v1/devices/${encodeURIComponent(id)}/`;
        return Object.assign(new Device({ id, name: name || id, base, viaHub: true }), { about });
      }),
    };
  } catch (error) {
    if (error.kind === "missing") return null;
    throw error;
  }
}

// The images that the hub has for updates, or null when it has no catalogue.
export async function hubFirmware() {
  try {
    return await request("hub/v1/firmware", {}, true);
  } catch (error) {
    if (error.kind === "missing") return null;
    throw error;
  }
}

// Changes something in the hub itself. `body` is an object with strings.
export function hubPost(path, body) {
  return request(`hub/v1/${path}`, post(body), true);
}
