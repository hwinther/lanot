// Keeps one device up to date by polling: the schema first, then every readable value in turn, a pause, and again.
// Tells the view through `on`: status(status, error), schema(schema), info(name, value), value(url, value, error).

export const POLL_MS = 5000;
export const RETRY_MS = [3000, 5000, 10000, 20000, 30000];

export class Monitor {
  status = "connecting"; // then "online" or "offline"
  lastAnswer = null;
  #paused = false;
  #stopped = false;
  #failures = 0;
  #shown = ""; // the schema on display, as text
  #wake = () => {};
  #again = false; // refresh() during a reading
  #commands = new Map(); // url -> commands under way or done, so that an older reading does not replace their result

  constructor(device, on, { urls, delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms)) }) {
    this.device = device;
    this.on = on;
    this.urls = urls; // function: what to poll
    this.delay = delay;
  }

  async run() {
    while (!this.#stopped) {
      try {
        if (this.status !== "online") await this.#connect();
        await this.#read();
      } catch (error) {
        if (!this.#stopped) this.#fail(error);
      }
      if (this.#stopped) return;
      const retry = RETRY_MS[Math.min(this.#failures - 1, RETRY_MS.length - 1)];
      await this.#sleep(this.status === "online" ? POLL_MS : retry);
    }
  }

  stop() {
    this.#stopped = true;
    this.#wake();
  }

  // Goes on at once instead of waiting for the next turn.
  refresh() {
    this.#again = true;
    this.#wake();
  }

  get paused() {
    return this.#paused;
  }
  set paused(paused) {
    this.#paused = paused;
    if (!paused) this.#wake();
  }

  // A command from the user, followed by a new reading of everything.
  async command(url, args, sign) {
    this.#commands.set(url, (this.#commands.get(url) ?? 0) + 1);
    try {
      return await this.device.call(url, args, { urgent: true, sign });
    } catch (error) {
      if (isDown(error)) this.#fail(error);
      throw error;
    } finally {
      this.#commands.set(url, this.#commands.get(url) + 1);
      this.refresh();
    }
  }

  async #connect() {
    const schema = await this.device.schema();
    const text = JSON.stringify(schema);
    // Not when nothing changed, so that what someone is typing survives a short interruption
    if (text !== this.#shown && !this.#stopped) this.on.schema(schema);
    this.#shown = text;
    for (const name of ["version", "uname"]) await this.#info(name);
    this.#answered();
  }

  async #info(name) {
    const value = await this.device.info(name);
    if (!this.#stopped) this.on.info(name, value);
  }

  async #read() {
    await this.#info("uptime");
    for (const url of this.urls()) {
      if (this.#stopped) return;
      const before = this.#commands.get(url);
      let value;
      let failure = null;
      try {
        value = await this.device.call(url);
      } catch (error) {
        if (isDown(error)) throw error;
        failure = error;
      }
      if (this.#stopped) return;
      if (this.#commands.get(url) === before) this.on.value(url, value, failure);
    }
    this.#answered();
  }

  #answered() {
    if (this.#stopped) return;
    this.#failures = 0;
    this.lastAnswer = new Date();
    this.#set("online", null);
  }

  #fail(error) {
    this.#failures += 1;
    this.#set("offline", error);
  }

  #set(status, error) {
    this.status = status;
    this.on.status(status, error);
  }

  async #sleep(ms) {
    if (!this.#again) {
      const woken = new Promise((resolve) => (this.#wake = resolve));
      await Promise.race([this.delay(ms), woken]);
    }
    this.#again = false;
    while (!this.#stopped && (this.#paused || globalThis.document?.hidden)) {
      await new Promise((resolve) => (this.#wake = resolve));
    }
  }
}

function isDown(error) {
  return error.kind === "offline" || error.kind === "hub";
}
