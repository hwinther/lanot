// The part of a device's page about its firmware: what the hub has for it, "Update", and how an update goes. Only in the page of
// the hub.
import { hubDevices } from "./api.js";
import { watch } from "./device-view.js";
import { h, style } from "./dom.js";
import { keyOf } from "./sign.js";
import { announce, cut, describe, describeOffer, isRunning, limitsOf, MODES, otaOf } from "./update.js";

// Not when it is the same, or a selection in it is lost at every turn
export const put = (element, content) => {
  if (element.textContent !== content) element.textContent = content;
};
const STACK = "flex flex-col items-start gap-2";
const text = (kind = style.muted) => h("p", { class: `${kind} wrap-anywhere empty:hidden` });
const button = (label, onclick, kind = "plain") =>
  h("button", { type: "button", class: `${style[kind]} wrap-anywhere`, onclick }, label);

// Says how an update goes to a screen reader. Has to be in the page before there is something to say.
export function announcer(updates) {
  const element = h("p", { role: "status", class: "sr-only" });
  let before = announce(updates.state); // what was there already is no news
  const stop = updates.listen(() => {
    const now = announce(updates.state);
    if (now !== before) element.textContent = now;
    before = now;
  });
  return { element, stop };
}

// `updates` is what follows updates for the whole page. `onSchema` is for deviceView().
export function updateCard(device, updates) {
  let ota; // undefined until the device has described itself, null if it cannot update itself
  let about = device.about;
  let monitor = null;
  let schemaText = "";
  let blocked = ""; // why it cannot be updated, whatever the hub has
  let closed = false;
  let shown = null; // the state of the last time
  const seen = {}; // what the device says about its last update

  const heading = h("h2", { id: "firmware", class: "font-semibold", tabindex: "-1" }, "Firmware");
  const runs = text();
  const title = text("font-medium");
  const detail = text("text-sm");
  const filled = h("div", { class: "h-2 rounded-full bg-teal-700 dark:bg-teal-500" });
  const bar = h(
    "div",
    {
      role: "progressbar",
      "aria-label": "Download",
      class: "w-full overflow-hidden rounded-full bg-stone-300 dark:bg-stone-700",
      hidden: true,
    },
    filled,
  );
  const time = text();
  const again = button("Look again", () => updates.again());
  const progress = h("div", {}, title, detail, bar, time, again);
  const last = text(style.note.error);
  const offered = text("font-medium");
  const origin = text();
  const why = text();
  const failure = h("p", { role: "alert", class: `${style.note.error} wrap-anywhere empty:hidden` });
  const ask = button("Update", check, "primary");
  const toKey = button("Go to the device key", goToKey);
  const question = text("text-sm font-medium");
  const warning = text("text-sm");
  const cancel = button("Cancel", () => {
    sure.hidden = true;
    show();
    ask.focus();
  });
  const yes = button("Update", start, "primary");
  const sure = h(
    "div",
    { role: "group", "aria-label": "Confirm the update", class: "space-y-2", hidden: true },
    question,
    warning,
    h("div", { class: "flex flex-wrap gap-2" }, yes, cancel),
  );
  const offer = h("div", { class: STACK }, offered, origin, why, ask, sure, failure, toKey);
  const announcing = announcer(updates);
  const element = h(
    "section",
    { class: `${style.card} mb-4 flex flex-col gap-3 p-4`, "aria-labelledby": "firmware", hidden: true },
    heading,
    runs,
    progress,
    last,
    offer,
    announcing.element,
  );
  toKey.hidden = true;

  const mine = () => (updates.state?.id === device.id ? updates.state : null);

  function show() {
    if (closed) return;
    const state = mine();
    const running = isRunning(state);
    const now = describeOffer(about?.firmware);
    const says = state ? describe(state, updates.now()) : {};
    progress.hidden = !state;
    progress.className = `${STACK} ${says.bad ? style.problem : ""}`;
    put(title, says.title ?? "");
    put(detail, says.detail ?? "");
    put(time, says.time ?? "");
    bar.hidden = says.percent === undefined;
    if (!bar.hidden) {
      filled.style.width = `${says.percent}%`;
      bar.setAttribute("aria-valuenow", says.percent);
    }
    again.hidden = state?.phase !== "unknown";

    const version = state?.runs || about?.version;
    put(runs, version && !running ? `Runs ${cut(version, 40)}` : "");
    // From an update that this page has not followed. An ESP32 says so until the next one
    const undone = !state && /undone/.test(seen.error);
    put(
      last,
      undone
        ? `The last update${seen.version ? `, to ${cut(seen.version, 40)},` : ""} did not work and was undone.`
        : "",
    );

    // The list of the hub is behind for some seconds after an update
    const useful = now && !running && !(state?.phase === "done" && state.runs === about.firmware.version);
    offer.hidden = !useful;
    if (useful) {
      put(offered, now.title);
      put(origin, now.origin ?? "");
      const reason = now.refused || (now.button && cannot());
      put(why, reason);
      put(ask, now.button || "Update");
      const possible = now.button && ota && !reason;
      if (!possible) sure.hidden = true;
      ask.hidden = !possible || !sure.hidden;
      offered.hidden = !sure.hidden; // the question says the same
      put(yes, now.button || "Update");
    }
    // The page warns when a device does not answer. During an update this card says what that means
    const alert = element.parentElement?.querySelector(":scope > [role=alert]");
    if (alert) alert.hidden = running;
    element.hidden = !state && !now && !undone;
  }

  // Why the device cannot be updated from here, as far as it has told.
  function cannot() {
    if (blocked) return blocked;
    if (ota === null) return "The firmware on this device cannot be updated over the network.";
    if (ota && !ota.trial) {
      return "The firmware on this device is too old to be updated from this page: it cannot tell whether a new version works.";
    }
    if (/^off, /.test(seen.error))
      return "Updates over the network are off in this device: its firmware has no public key.";
    return updates.occupied && `${cut(updates.occupied, 80)}. One device at a time.`;
  }

  // "Update": asks the hub and the device how things are now, and then the person.
  async function check() {
    ask.disabled = true;
    failure.textContent = "";
    toKey.hidden = true;
    try {
      await refresh();
      const now = describeOffer(about?.firmware);
      if (!now?.button) return;
      const { id, state } = await device.auth();
      if (state === "nokey" || state === "error") {
        failure.textContent =
          state === "nokey"
            ? "The device has no key, and refuses updates without one. Set it on the serial console of the device: key, a space and 64 hexadecimal digits."
            : "The device cannot read its key, and refuses updates.";
        return;
      }
      if (state === "key" && !keyOf(id)) {
        failure.textContent =
          "An update has to be signed with the key of this device, and this browser does not have it.";
        toKey.hidden = false;
        return;
      }
      const { chip, version, firmware } = about;
      put(question, `${now.button}${version ? `, from ${cut(version, 40)}` : ""}?`);
      warning.textContent = [
        firmware.relation === "older" ? "This is an older version than the one that runs." : "",
        "The device fetches the image, checks it and restarts.",
        chip === "esp8266"
          ? `Meanwhile it does not answer, for up to ${limitsOf(chip).fetch} minutes. That is normal for this kind of device: leave it alone.`
          : "It answers all the time, except while it restarts.",
        "If the new version does not work, it goes back to the old one.",
        firmware.signature === "none" ? "The image is not signed." : "",
      ]
        .filter(Boolean)
        .join(" ");
      sure.hidden = false;
    } catch (error) {
      failure.textContent = `${cut(error.message, 200)}.`;
    } finally {
      ask.disabled = false;
      show();
      if (!sure.hidden) cancel.focus();
      else if (!toKey.hidden) toKey.focus();
      else if (!closed) (ask.hidden ? heading : ask).focus();
    }
  }

  async function start() {
    yes.disabled = cancel.disabled = true;
    failure.textContent = "";
    try {
      const reason = await updates.start(device, ota, { to: about.firmware.version, error: seen.error });
      // Another attempt gives the same answer, except for this one
      if (reason && !/Too soon/.test(reason)) blocked = reason;
      else failure.textContent = reason && "The device takes one attempt a minute. Try again soon.";
    } catch (error) {
      failure.textContent = `${cut(error.message, 200)}.`;
      if (/signature/.test(error.message)) {
        failure.textContent += " The key in this browser is probably not the one of the device.";
        toKey.hidden = false;
      }
    }
    yes.disabled = cancel.disabled = false;
    sure.hidden = true;
    show();
    if (!closed) (toKey.hidden ? heading : toKey).focus();
  }

  // The card "Access" has the field for the key, or a button to remove a wrong one.
  function goToKey() {
    const card = [...document.querySelectorAll('section[aria-label="Access"]')].at(-1);
    const there = [...(card?.querySelectorAll("input, button") ?? [])].filter((one) => one.offsetParent);
    card?.scrollIntoView({ block: "center" });
    (there.find((one) => one.textContent === "Remove key") ?? there[0])?.focus();
  }

  async function refresh() {
    const list = await hubDevices();
    about = list?.devices.find(({ id }) => id === device.id)?.about ?? about;
    show();
  }

  // The hub knows nothing about a device before it has asked it, which it does when somebody looks.
  async function wait() {
    for (let i = 0; i < 5 && !closed && about?.status === "unknown"; ++i) {
      await new Promise((resolve) => setTimeout(resolve, 1500));
      await refresh().catch(() => {});
    }
  }

  // After an update, the rest of the page is about another version.
  async function reread({ uname }) {
    if (!monitor || !uname) return;
    monitor.on.info("uname", uname);
    try {
      const schema = await device.schema();
      if (!closed && JSON.stringify(schema) !== schemaText) monitor.on.schema(schema);
    } catch {
      // The page finds out by itself that the device does not answer
    }
  }

  const stop = updates.listen(() => {
    const state = mine();
    if (state && !isRunning(state) && shown?.phase !== state.phase) reread(state);
    shown = state;
    show();
  });
  const ticking = setInterval(() => isRunning(mine()) && show(), 1000);
  show();
  wait();
  return {
    element,
    onSchema(schema, views, itsMonitor) {
      monitor = itsMonitor;
      schemaText = JSON.stringify(schema);
      ota = otaOf(schema);
      for (const name of ["mode", "trial", "error", "version"]) {
        if (!ota?.[name]) continue;
        watch(views, ota[name], (value, error) => {
          if (error) return;
          seen[name] = value;
          const state = mine();
          const busy = name === "mode" && MODES.includes(value);
          // The page reads this anyway. An update that was started elsewhere shows up here, and one that was given up
          if (busy || (name === "trial" && value === true) || (name === "mode" && state?.phase === "unknown")) {
            updates.adopt(device, about?.firmware?.version);
          }
          show();
        });
      }
      show();
    },
    close() {
      closed = true;
      stop();
      announcing.stop();
      clearInterval(ticking);
    },
  };
}
