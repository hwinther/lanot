// Updating a device from the page of the hub: what there is for it, starting it, and following how it goes. No elements in
// here. What the states mean is under "Updating a device" in README.md.
import { isCommandUrl } from "./api.js";
import { parseUname } from "./model.js";

const MINUTE = 60_000;
const NOTE = "lanot-update"; // in sessionStorage
export const MODES = ["connecting", "downloading", "verifying", "restarting"];
const ENDED = ["done", "undone", "failed", "unknown"];

// How often to ask while an update runs. A device that does not answer takes 10 seconds each time besides.
const ASK_MS = 2000;
const SILENT_MS = 5000;

// How long it can take, in minutes, by the limits of the firmware: `fetch` for the image, where an ESP8266 does not answer.
// After `total`, or `silent` without an answer, the page gives up.
export const limitsOf = (chip) =>
  chip === "esp8266" ? { fetch: 5, silent: 12, total: 12 } : { fetch: 15, silent: 5, total: 20 };

// Text from a device or an image: one line, not too long, and nothing that changes the text around it.
export function cut(text, most = 120) {
  const clean = String(text ?? "").replace(/\p{C}+/gu, " ");
  return clean.length > most ? `${clean.slice(0, most)}…` : clean;
}

// The addresses that an update takes, by the name of the method, or null if the device cannot update itself.
export function otaOf(schema) {
  const node = Array.isArray(schema?.nodes) && schema.nodes.find((one) => one.class === "Ota");
  if (!node || !Array.isArray(node.methods)) return null;
  const urls = {};
  for (const { name, url, auth, command } of node.methods) {
    if (!isCommandUrl(url)) continue;
    urls[name] = url;
    if (name === "start" && auth) urls.sign = command;
  }
  return urls.start && urls.mode ? urls : null;
}

// What the hub has for a device: `title` says it, `button` is there if the device would take it. null if there is nothing.
export function describeOffer(firmware) {
  if (!firmware) return null;
  const { relation, refused, signature, source } = firmware;
  const version = cut(firmware.version, 40);
  if (relation === "same") return { version, title: `${version} is the same version`, button: "", refused: "" };
  const [title, button] =
    relation === "newer"
      ? [`Update to ${version}`, `Update to ${version}`]
      : relation === "older"
        ? [`${version} is older than what runs`, `Go back to ${version}`]
        : [`${version} is another version`, `Install ${version}`];
  return {
    version,
    title,
    button: refused ? "" : button,
    refused: refused ? `Would be refused: ${cut(refused)}` : "",
    origin: `${sourceText(source)}. ${signatureText(signature)}.`,
  };
}

export const sourceText = (source) =>
  source === "directory"
    ? "From the directory of the hub"
    : source === "release"
      ? "From a GitHub release"
      : cut(source);

export const signatureText = (signature) =>
  ({
    valid: "Signature checked by the hub",
    unchecked: "Signed, but not checked: the hub has no public key",
    none: "Not signed",
  })[signature] ?? "Signature unknown";

export const isRunning = (state) => Boolean(state) && !ENDED.includes(state.phase);

// `from` is the version that ran, or empty if the update was started somewhere else. `at` is when it started, by the clock of
// this browser.
export function begin({ id, name = id, chip = "", from = "", to = "", at }, now = at) {
  return { id, name, chip, from, to, at, since: now, heard: now, asked: 0, phase: "starting", percent: 0, error: "" };
}

// The state after a reading, which has `at`, when it was asked for, and either `lost`, the kind of the error, or what the
// device says. Readings can come late: one that is older than the last, or comes after the end, changes nothing.
export function next(state, reading) {
  if (!isRunning(state) || reading.at < state.asked) return state;
  const { at, lost, mode, percent, runs, trial, uptime } = reading;
  const now = { ...state, asked: at, noHub: lost === "hub" };
  if (lost) {
    if (lost !== "offline") return now;
    // It comes back from there with another version
    const restarts = ["verifying", "restarting", "trial"].includes(state.phase);
    return { ...now, phase: restarts ? "restarting" : "silent" };
  }
  now.heard = at;
  if (MODES.includes(mode)) return { ...now, phase: mode, percent: Number(percent) || 0, from: now.from || runs || "" };
  if (mode !== "idle" || !runs) return now;

  now.uname = reading.uname;
  now.offered = reading.offered ?? "";
  const changed = state.from ? runs !== state.from : trial === true || runs === state.to;
  // The old version on trial: it restarted while it was asked
  if (trial === true) return changed ? { ...now, phase: "trial", runs, to: state.to || runs } : now;
  if (changed) return { ...now, phase: "done", runs, sure: trial === false };

  now.runs = runs;
  const error = reading.error && reading.error !== "none" ? reading.error : "";
  const restarted = !(uptime * 1000 >= at - state.at);
  const undone = /undone/.test(error);
  if (error && !undone && error !== state.stale) return { ...now, phase: "failed", error };
  if (restarted) return { ...now, phase: undone ? "undone" : "failed", error, restarted };
  // An error from before, or none, and it has been running all the time: nothing has happened
  return at - state.at > 10_000 ? { ...now, phase: "failed", error: "" } : now;
}

// Looks at the clock: an update that never ends has to end here.
export function giveUp(state, now) {
  if (!isRunning(state)) return state;
  const { silent, total } = limitsOf(state.chip);
  const over = now - state.since >= total * MINUTE || now - state.heard >= silent * MINUTE;
  return over ? { ...state, phase: "unknown", last: state.phase } : state;
}

export function clock(ms) {
  const seconds = Math.max(0, Math.floor(ms / 1000));
  return `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, "0")}`;
}

// What to show: `title`, `detail`, `percent` during a download, `time` for a clock, and `bad` when a person has to look at it.
export function describe(state, now) {
  const { phase, from, runs, percent, chip, last } = state;
  const to = cut(state.to, 40) || "a new version";
  const old = cut(runs || from, 40) || "the old version";
  const error = cut(state.error);
  const elapsed = now - state.at;
  const { fetch } = limitsOf(chip);
  const time = `${clock(elapsed)} since the start`;
  const updating = `Updating to ${to}: `;
  const waiting = state.noHub ? "The hub does not answer. Trying again." : "";
  const running = (title, detail) => ({ title, detail: waiting || detail, time });
  switch (phase) {
    case "starting":
    case "connecting":
      return running(`${updating}connecting`, "The device asks its source what there is.");
    case "downloading": {
      const shown = Math.min(100, Math.max(0, Math.round(percent)));
      return {
        ...running(`${updating}downloading, ${shown} %`, "The old version runs until all of it is there."),
        percent: shown,
      };
    }
    case "verifying":
      return running(`${updating}checking the image`, "Next, the device restarts.");
    case "restarting":
      return running(`${updating}restarting`, "It should be back within a minute.");
    case "silent":
      if (chip !== "esp8266") return running(`${updating}no answer`, "The device is probably restarting.");
      return elapsed <= (fetch + 1) * MINUTE
        ? running(
            `${updating}fetching, without answers`,
            `This is expected: an ESP8266 stops its servers while it fetches the image, for up to ${fetch} minutes. Then it restarts.`,
          )
        : running(
            `${updating}no answer`,
            `It should have been back after ${fetch} minutes. The page goes on looking until ${limitsOf(chip).total} minutes after the start.`,
          );
    case "trial":
      return running(
        `${to} runs, on trial`,
        `The device keeps it when it works, which takes ${chip === "esp8266" ? "a minute" : "some seconds"}. If not, it goes back by itself.`,
      );
    case "done": {
      const other =
        state.to && runs !== state.to ? ` The hub has ${to}, so the device fetched it from somewhere else.` : "";
      return {
        title: `Updated: ${old} runs`,
        detail:
          (state.sure ? "The device has confirmed it." : "This firmware is too old to tell whether it will stay.") +
          other,
      };
    }
    case "undone":
      return {
        bad: true,
        title: `Undone: ${old} runs again`,
        detail: `${cut(state.offered, 40) || to} did not work, and the device went back. It says: ${error}.`,
      };
    case "failed": {
      const { offered } = state;
      const elsewhere =
        offered && state.to && offered !== state.to
          ? ` Its source has ${cut(offered, 40)}, and the hub has ${to}, so its url points to another place.`
          : "";
      return {
        bad: true,
        title: `Not updated: ${old} still runs`,
        detail: error
          ? `The device says: ${error}.${elsewhere}`
          : state.restarted
            ? "The device restarted without the new version, and does not say why. That is what happens when the power goes during an update."
            : "The device did not start the update.",
      };
    }
    default:
      return {
        bad: true,
        title: "The page does not know how the update ended",
        detail:
          (last === "trial"
            ? `${to} was on trial and has not been confirmed.`
            : `The last that was seen of it: ${LAST[last] ?? "nothing"}.`) +
          " The page has stopped asking. If the device does not come back, somebody has to look at it: when it starts again, a new version that does not work is undone.",
      };
  }
}

const LAST = {
  starting: "it was told to start",
  connecting: "it connected to its source",
  downloading: "it was downloading",
  verifying: "it was checking the image",
  restarting: "it was restarting",
  silent: "it stopped answering",
};

// What a screen reader is told: when something changes, and every 25 percent of a download, but no clock.
export function announce(state) {
  if (!state) return "";
  if (state.phase === "downloading") return `Downloading, ${Math.floor(state.percent / 25) * 25} %`;
  const { title, detail, time } = describe({ ...state, noHub: false }, state.at);
  return time ? title : `${title}. ${detail}`;
}

// The answers of `start` that are about the device and not about this attempt
const EXPLAIN = {
  "No update source configured":
    "This device does not know where to get updates: its configuration has no url. It takes an update over USB to change that.",
  "Updates are off, this image has no public key":
    "Updates over the network are off in this device: its firmware was built without a public key.",
};
const UNDER_WAY = ["An update is running already", "The running image is still on trial"];

// Resolves after `ms`, and when somebody looks at the page.
async function pause(ms) {
  await new Promise((resolve) => setTimeout(resolve, ms));
  while (document.hidden) {
    await new Promise((resolve) => document.addEventListener("visibilitychange", resolve, { once: true }));
  }
}

// The one update that this page follows. It goes on while the page shows something else, and after a reload: a note in
// sessionStorage says which device, from and to which version, and since when.
export class Updates {
  state = null;
  #device = null;
  #busy = false;
  #run = 0;
  #listeners = new Set();
  #again = false;

  constructor({ storage = () => sessionStorage, now = Date.now, wait = pause } = {}) {
    Object.assign(this, { storage, now, wait });
  }

  // Calls `listener` after every change. Returns what ends that.
  listen(listener) {
    this.#listeners.add(listener);
    return () => this.#listeners.delete(listener);
  }

  // Why another update cannot start now, or an empty text.
  get occupied() {
    return this.#busy || isRunning(this.state) ? `${this.state?.name ?? "Another device"} is being updated` : "";
  }

  // Returns an empty text when it follows an update now, or why the device does not start one. Throws what the device or the hub
  // refuses. `error` is what the device said about its last update.
  async start(device, ota, { to, error }) {
    if (this.occupied) return `${this.occupied}. One at a time.`;
    this.#busy = true;
    try {
      const from = parseUname(await device.info("uname")).version ?? "";
      const state = begin({ id: device.id, name: device.name, chip: chipOf(device), from, to, at: this.now() });
      let answer;
      try {
        answer = await device.call(ota.start, {}, { urgent: true, sign: ota.sign });
      } catch (failure) {
        if (failure.kind !== "offline" && failure.kind !== "hub") throw failure;
        // Nobody knows whether it got there. So its last error can still be an old one
        this.#follow(device, { ...state, stale: error }, ota);
        return "";
      }
      if (answer === "Update started") this.#follow(device, state, ota);
      else if (UNDER_WAY.includes(answer)) this.#follow(device, { ...state, from: "" }, ota);
      else return EXPLAIN[answer] ?? `The device says: ${cut(answer ?? "nothing")}`;
      return "";
    } finally {
      this.#busy = false;
    }
  }

  // Goes on after a reload, if there is something to go on with.
  resume(devices) {
    let note;
    try {
      note = JSON.parse(this.storage().getItem(NOTE));
    } catch {
      return; // no storage, or not a note
    }
    const device = devices.find(({ id }) => id === note?.id);
    if (!device || !(note.at <= this.now())) return this.#forget();
    const state = begin({ ...note, name: device.name, chip: chipOf(device) });
    // Heard from now, so that a reload does not look like silence. If the page had given up already, it is asked once
    this.#follow(device, { ...state, heard: note.over ? note.at : this.now() });
  }

  // The device says that an update runs which was not started here, or answers again after the page gave up.
  adopt(device, to = "") {
    if (this.occupied) return;
    const { state } = this;
    if (state?.id === device.id && state.phase === "unknown") {
      if (!this.#again) this.again(device);
      this.#again = true; // by itself only once
    } else this.#follow(device, begin({ id: device.id, name: device.name, chip: chipOf(device), to, at: this.now() }));
  }

  // Looks once more after the page gave up.
  again(device = this.#device) {
    const now = this.now();
    this.#follow(device, { ...this.state, phase: this.state.last, since: now, heard: now });
  }

  #forget() {
    try {
      this.storage().removeItem(NOTE);
    } catch {
      // Then there was no note either
    }
  }

  #set(state) {
    this.state = state;
    if (isRunning(state) || state.phase === "unknown") {
      const { id, from, to, at } = state;
      const over = state.phase === "unknown" || undefined;
      try {
        this.storage().setItem(NOTE, JSON.stringify({ id, from, to, at, over }));
      } catch {
        // It is only for a reload
      }
    } else this.#forget();
    for (const listener of this.#listeners) listener();
  }

  async #follow(device, state, ota = null) {
    const mine = ++this.#run;
    if (state.id !== this.state?.id || state.at !== this.state.at) this.#again = false;
    this.#device = device;
    this.#set(state);
    for (const known = { ota }; ;) {
      const reading = await read(device, known, this.now(), this.state);
      if (mine !== this.#run) return;
      this.#set(giveUp(next(this.state, reading), this.now()));
      if (!isRunning(this.state)) return;
      await this.wait(this.state.phase === "silent" ? SILENT_MS : ASK_MS);
    }
  }
}

const chipOf = ({ about }) => about?.chip ?? "";

// Asks a device how its update goes. A new version can have other addresses, and `known.ota` is asked for again then.
async function read(device, known, at, state) {
  try {
    known.ota ??= otaOf(await device.schema()) ?? {};
    const { ota } = known;
    const ask = (name) => (ota[name] ? device.call(ota[name], {}, { urgent: true }) : undefined);
    const who = async () => {
      const uname = await device.info("uname");
      return { uname, runs: parseUname(uname).version };
    };
    const before = state.from ? {} : await who();
    const mode = ota.mode ? await ask("mode") : "idle";
    if (mode !== "idle") return { at, ...before, mode, percent: mode === "downloading" ? await ask("progress") : 0 };
    // In this order. A restart in between then never makes the old version look like a new one that was confirmed
    const trial = await ask("trial");
    const about = await who();
    const error = await ask("error");
    const offered = await ask("version");
    return { at, mode, trial, ...about, error, offered, uptime: Number.parseInt(await device.info("uptime"), 10) };
  } catch (error) {
    if (error.kind === "missing") known.ota = null;
    return { at, lost: error.kind ?? "failed" };
  }
}
