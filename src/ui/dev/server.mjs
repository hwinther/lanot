// Serves the built page together with something for it to talk to. No dependencies.
//
//   node dev/server.mjs                         one made-up device
//   node dev/server.mjs --setup                 the same in setup mode. The network "missing" is not there, passwords
//                                               that start with "wrong" are refused, and anything else connects
//   node dev/server.mjs --setup --no-scan       the same with firmware that cannot look for networks
//   node dev/server.mjs --hub                   a hub with three devices: one has its setup network open, one is offline
//   node dev/server.mjs --device http://host:8080   a real device or the simulator, read and controlled for real
//
// Listens on 127.0.0.1:5173 only; PORT changes the port.
import { readFileSync } from "node:fs";
import { createServer } from "node:http";
import { join } from "node:path";

const root = join(import.meta.dirname, "..");
const [mode, target] = process.argv.slice(2);
const schema = readSchema();

function readSchema() {
  const text = readFileSync(join(root, "test/schema.json"), "utf8");
  if (target !== "--no-scan") return text;
  const parsed = JSON.parse(text);
  for (const node of parsed.nodes) node.methods = node.methods.filter((m) => !["scan", "networks"].includes(m.name));
  return JSON.stringify(parsed);
}

const NETWORKS = ["Home", 'Blåbær & co = "best"', "Guest", "W".repeat(32), "Home upstairs"];

// Follows the schema: a write is remembered, a read gives something of the right type.
class FakeDevice {
  #values = new Map([
    ["api/red_led/value", true],
    ["api/display/text", "hello"],
    ["api/display/brightness", 40],
  ]);
  #methods = new Map(
    JSON.parse(schema)
      .nodes.flatMap((node) => node.methods)
      .map((method) => [method.url, method]),
  );
  #started = Date.now();
  #networks = null;
  #network = { mode: "connected", error: "none", ssid: "Home", ip: "192.0.2.10", rssi: -58, setup_open: false };

  // `setup`: "" is on a network, "new" has never been on one, "opened" is on one and someone has opened its setup network
  constructor(version, setup = "") {
    this.version = version;
    if (setup === "new") this.#forget();
    this.#network.setup_open = setup !== "";
  }

  // As the firmware: no result while it is looking.
  #scan() {
    if (!this.#network.setup_open) return "Only available in setup mode";
    if (this.#network.mode === "connecting") return "Busy, try again";
    this.#networks = null;
    setTimeout(() => (this.#networks = NETWORKS.join("\t")), 3000);
    return "ok";
  }

  #forget() {
    Object.assign(this.#network, { mode: "setup", error: "none", ssid: "", ip: "192.168.4.1", rssi: null });
    return "ok";
  }

  // As the firmware: three attempts, and 10 seconds to read the new address. The device simulator does it properly.
  #connect(args) {
    const network = this.#network;
    if (!network.setup_open) return "Only available in setup mode";
    const ssid = args.get("ssid");
    const error =
      ssid === "missing" ? "not found" : args.get("password")?.startsWith("wrong") ? "wrong password" : null;
    Object.assign(network, { mode: "connecting", error: "none", ssid });
    if (error) setTimeout(() => Object.assign(network, { error }), 3000);
    setTimeout(() => {
      if (error) return Object.assign(network, { mode: "setup", ssid: "" });
      Object.assign(network, { mode: "connected", ip: "192.0.2.10", rssi: -58 });
      setTimeout(() => Object.assign(network, { setup_open: false }), 10000);
    }, 6000);
    return `Connecting to ${ssid}`;
  }

  // The body of the answer, or null for 404.
  answer(path, args) {
    const seconds = Math.floor((Date.now() - this.#started) / 1000);
    const wave = Math.sin(seconds / 20);
    if (path === "schema/v2") return schema;
    const value = (() => {
      if (path === "version") return this.version;
      if (path === "uname") return "mock Simulated";
      if (path === "uptime") return `${98000 + seconds} seconds`;
      const method = this.#methods.get(path);
      if (method === undefined) return undefined;
      if (path === "api/net/connect") return this.#connect(args);
      if (path === "api/net/forget") return this.#network.setup_open ? this.#forget() : "Only available in setup mode";
      if (path === "api/net/scan") return this.#scan();
      if (path === "api/net/networks") {
        return this.#network.setup_open ? this.#networks : "Only available in setup mode";
      }
      if (path.startsWith("api/net/")) return this.#network[method.name] ?? null;
      if (method.kind === "write" && args.size > 0) {
        const text = [...args.values()][0];
        this.#values.set(path, method.type === "bool" ? text === "true" : method.type === "int" ? Number(text) : text);
      }
      if (method.name === "clear") this.#values.set("api/display/text", "");
      if (method.name === "dew_point" || !method.replies) return null;
      if (method.name === "humidity") return 43 + Math.round(4 * wave);
      if (this.#values.has(path)) return this.#values.get(path);
      return { bool: false, int: Math.round(2048 + 900 * wave), float: 21.5 + wave, string: "beep" }[method.type];
    })();
    return value === undefined ? null : JSON.stringify({ value });
  }
}

const devices = new Map([
  ["living-room", { name: "Living room", device: new FakeDevice("0.4.0/0.4.0") }],
  ["greenhouse", { name: "Greenhouse", device: new FakeDevice("0.3.1/0.3.1", "opened") }],
  ["garage", { name: "Garage", device: null }],
]);
const single = new FakeDevice("0.4.0/0.4.0", mode === "--setup" ? "new" : "");

function send(response, status, body, type = "application/json") {
  response.writeHead(status, { "Content-Type": type, "Cache-Control": "no-cache" });
  response.end(body);
}
const fail = (response, status, error, message) => send(response, status, JSON.stringify({ error, message }));

async function hub(request, response, path) {
  if (path === "hub/v1/devices") {
    const list = [...devices].map(([id, { name }]) => ({ id, name }));
    return send(response, 200, JSON.stringify({ devices: list }));
  }
  const [, id, rest] = /^hub\/v1\/devices\/([^/]+)\/(.+)$/.exec(path) ?? [];
  if (!devices.has(id)) return fail(response, 404, "not_found", "No such device or path");
  const { device } = devices.get(id);
  if (device === null) {
    await new Promise((resolve) => setTimeout(resolve, 400));
    return fail(response, 504, "device_offline", "The device does not answer");
  }
  const command = rest.startsWith("api/");
  if (request.method !== (command ? "POST" : "GET")) return fail(response, 405, "method_not_allowed", "Wrong method");
  let text = "";
  for await (const chunk of request) text += chunk;
  const body = device.answer(rest, new Map(Object.entries(JSON.parse(text || "{}"))));
  if (body === null) return fail(response, 404, "not_found", "The device does not know this command");
  send(response, 200, body);
}

async function proxy(response, url) {
  try {
    const answer = await fetch(target + url, { signal: AbortSignal.timeout(10000) });
    send(response, answer.status, await answer.text(), answer.headers.get("content-type") ?? "text/plain");
  } catch {
    response.destroy(); // as if the device did not answer
  }
}

const server = createServer((request, response) => {
  const url = new URL(request.url, "http://localhost");
  const path = url.pathname.slice(1);
  if (path === "") return send(response, 200, readFileSync(join(root, "dist/index.html")), "text/html; charset=utf-8");
  if (mode === "--hub" && path.startsWith("hub/")) return hub(request, response, path);
  if (mode === "--hub") return send(response, 404, "");
  if (mode === "--device") return proxy(response, request.url);
  const query = url.search.slice(1);
  let args;
  try {
    args = new Map(query === "" ? [] : query.split("&").map((pair) => pair.split("=").map(decodeURIComponent)));
  } catch {
    return send(response, 400, "");
  }
  const body = single.answer(path, args);
  send(response, body === null ? 404 : 200, body ?? "");
});
const port = Number(process.env.PORT ?? 5173);
server.listen(port, "127.0.0.1", () => console.log(`http://localhost:${port}/`));
