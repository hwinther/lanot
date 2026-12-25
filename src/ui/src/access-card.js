// The key of the device, which this browser signs commands with, and what only works with it.
import { h, revealable, style } from "./dom.js";
import { isKey, keepKey, keyOf } from "./sign.js";

// Where the device is on its own setup network. Only there may a key be sent to it.
const SETUP_HOST = "192.168.4.1";

export function accessCard(device, monitor) {
  let auth = null;
  const about = h("p", { class: style.muted }, "…");
  const note = h("p", { role: "status", class: `${style.muted} empty:hidden` });
  const key = h("input", { class: style.input, autocomplete: "off", maxlength: "64" });
  const reveal = revealable(key, "key");
  const label = h("span", { class: "mb-1 block" }, "Device key, 64 hexadecimal digits");
  const form = h(
    "form",
    { class: "space-y-3", hidden: true, onsubmit: save },
    h("label", { class: "block text-sm" }, label, reveal.element),
    h("button", { class: style.primary }, "Save key"),
  );
  const forget = h(
    "button",
    {
      type: "button",
      class: style.plain,
      hidden: true,
      onclick() {
        keepKey(auth.id);
        note.textContent = "";
        show();
        key.focus();
      },
    },
    "Remove key from this browser",
  );
  const restart = h("button", { type: "button", class: style.plain, onclick: reset }, "Restart device");

  async function show() {
    try {
      auth = await device.auth();
    } catch (error) {
      about.textContent = error.message;
      return;
    }
    const has = keyOf(auth.id) !== undefined;
    const first = auth.state === "nokey" && !device.viaHub && location.hostname === SETUP_HOST;
    about.textContent =
      auth.state === "key"
        ? has
          ? "This browser has the key and signs with it."
          : "Restarting, updating and WiFi changes need the device key. It stays in this browser."
        : auth.state === "nokey"
          ? `The device has no key, so it cannot be restarted or updated from here. ${first ? "Give it one:" : "Set one on its serial console."}`
          : "The device takes commands without a key.";
    form.hidden = auth.state === "key" ? has : !first;
    forget.hidden = auth.state !== "key" || !has;
  }

  async function save(event) {
    event.preventDefault();
    const text = key.value.trim();
    if (!isKey(text)) {
      note.textContent = "A key has 64 digits, 0 to 9 and a to f";
      return;
    }
    note.textContent = "";
    if (auth.state === "nokey") {
      try {
        const answer = await device.call("key", { value: text }, { urgent: true });
        note.textContent = answer;
        if (answer !== "Key stored") return;
      } catch (error) {
        note.textContent = error.message;
        return;
      }
    }
    keepKey(auth.id, text);
    key.value = "";
    reveal.hide();
    show();
  }

  async function reset() {
    note.textContent = "";
    try {
      await monitor.command("reset", {}, "reset");
      note.textContent = "Restarting";
    } catch (error) {
      note.textContent = error.message;
    }
  }

  show();
  return h(
    "section",
    { class: `${style.card} flex min-w-0 flex-col gap-4 p-4`, "aria-label": "Access" },
    h("h2", { class: "font-semibold" }, "Access"),
    about,
    form,
    h("div", { class: "flex flex-wrap gap-2" }, restart, forget),
    note,
  );
}
