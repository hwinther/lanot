// Made-up updates: what a device answers while it updates itself, by the time since `start`. For the made-up hub, where they are
// short, and for test/update.test.js, where they take as long as a real one.

// One step for each thing that a device does. `for` is in seconds. `runs` says which version from then on, `boot` that it starts
// again, `silent` that it does not answer.
const fetchLoud = (download) => [
  { for: 2, mode: "connecting" },
  { for: download, mode: "downloading" },
  { for: 3, mode: "verifying" },
  { for: 2, mode: "restarting" },
];
const UNDONE = "the last update did not work and was undone";

export const PLANS = {
  // The ESP32 family: `download` seconds
  esp32: (download = 20) => [
    ...fetchLoud(download),
    { for: 6, silent: true },
    { for: 5, runs: "new", boot: true, trial: true },
    { runs: "new" },
  ],
  // ESP8266: `quiet` seconds without an answer
  esp8266: (quiet = 120) => [
    { for: 2, mode: "connecting" },
    { for: quiet, silent: true },
    { for: Math.min(60, quiet), runs: "new", boot: true, trial: true },
    { runs: "new" },
  ],
  undone: (download = 10) => [
    ...fetchLoud(download),
    { for: 6, silent: true },
    { for: 5, runs: "new", boot: true, trial: true },
    { for: 10, silent: true },
    { runs: "old", boot: true, error: UNDONE },
  ],
  undone8266: (quiet = 200) => [
    { for: 2, mode: "connecting" },
    { for: quiet, silent: true },
    { runs: "old", boot: true, error: UNDONE },
  ],
  fails: () => [
    { for: 2, mode: "connecting" },
    { runs: "old", error: "the server answered with status 404", offered: false },
  ],
  lost: (download = 5) => [...fetchLoud(download), { silent: true }],
  // The power goes in the middle
  power: () => [
    { for: 2, mode: "connecting" },
    { for: 5, mode: "downloading" },
    { for: 5, silent: true },
    { boot: true },
  ],
};

const method = (name, letter, type, more) => ({
  name,
  url: `api/ota/${name}`,
  command: `o${letter}`,
  replies: true,
  kind: "read",
  type,
  unit: null,
  args: [],
  ...more,
});

export class FakeOta {
  #started = null;
  #booted;

  // `uname` has the version that runs. `offered` is what its source has. `answer` is what `start` says instead of starting.
  constructor({ uname, offered, plan, answer = "", trial = true, error = "none", now = Date.now }) {
    Object.assign(this, { uname, offered, plan, answer, hasTrial: trial, before: error, now });
    this.#booted = now() - 98_000_000;
  }

  // The node in the schema
  node() {
    const methods = [
      method("start", "s", "string", { kind: "action", auth: "signed" }),
      method("mode", "m", "string"),
      method("progress", "p", "int", { unit: "%" }),
      method("error", "e", "string"),
      method("version", "v", "string"),
      method("trial", "t", "bool"),
    ];
    return { path: "root.ota", class: "Ota", methods: methods.filter(({ name }) => this.hasTrial || name !== "trial") };
  }

  // What it does now: a step, with when it started as `at`.
  #step() {
    if (this.#started === null) return { error: this.before, at: 0 };
    let at = this.#started;
    for (const step of this.plan) {
      if (step.for === undefined || this.now() < at + step.for * 1000) return { ...step, at };
      at += step.for * 1000;
    }
    throw new Error("The last step of a plan has no end");
  }

  get silent() {
    return this.#step().silent === true;
  }

  get version() {
    return this.#step().runs === "new" ? this.offered : this.uname.split(" ")[2];
  }

  // The value for a path, or undefined for one that it does not have.
  value(path) {
    const step = this.#step();
    if (path === "uname") return this.uname.split(" ").with(2, this.version).join(" ");
    if (path === "uptime") {
      // The last step where it started again
      let at = this.#started;
      let booted = this.#booted;
      for (const one of this.#started === null ? [] : this.plan) {
        if (at > this.now()) break;
        if (one.boot) booted = at;
        at += (one.for ?? Infinity) * 1000;
      }
      return `${Math.floor((this.now() - booted) / 1000)} seconds`;
    }
    switch (path) {
      case "api/ota/start":
        if (this.answer) return this.answer;
        if (step.mode) return "An update is running already";
        if (step.trial) return "The running image is still on trial";
        this.#started = this.now();
        return "Update started";
      case "api/ota/mode":
        return step.mode ?? "idle";
      case "api/ota/progress":
        return step.mode === "downloading" ? Math.floor((this.now() - step.at) / 10 / step.for) : step.mode ? 100 : 0;
      case "api/ota/error":
        return step.error ?? "none";
      case "api/ota/version":
        return this.#started === null || step.offered === false || step.mode === "connecting" ? null : this.offered;
      case "api/ota/trial":
        return this.hasTrial ? step.trial === true : undefined;
      default:
        return undefined;
    }
  }
}
