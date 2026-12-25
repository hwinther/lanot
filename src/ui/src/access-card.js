// The key of the device, which this browser signs commands with, and what only works with it.
import { h, revealable, style } from "./dom.js";
import { isKey, keepKey, keyOf } from "./sign.js";

// Where the device is on its own setup network. Only there may a key be sent to it.
const SETUP_HOST = "192.168.4.1";

export function accessCard(device, monitor) {
  let auth = null;
  const about = h("p", { class: style.muted }, "…");
  const note = h("p", { role: "status", class: `${style.muted} empty:hidden` });
  const button = (props, label) => h("button", { type: "button", class: style.plain, ...props }, label);
  const key = h("input", { class: style.input, autocomplete: "off", maxlength: "64" });
  const reveal = revealable(key, "key");
  const form = h(
    "form",
    { class: "space-y-3", hidden: true, onsubmit: save },
    h("label", { class: "block text-sm" }, h("span", { class: "mb-1 block" }, "Device key"), reveal.element),
    h("button", { class: style.primary }, "Save key"),
  );
  const remove = button(
    {
      hidden: true,
      async onclick() {
        keepKey(auth.id);
        note.textContent = "The key was removed from this browser";
        await show();
        key.focus();
      },
    },
    "Remove key",
  );

  async function show() {
    try {
      auth = await device.auth();
    } catch (error) {
      about.textContent = error.message;
      return;
    }
    const { id, state } = auth;
    const has = Boolean(keyOf(id));
    const first = (state === "nokey" || state === "unsigned") && !device.viaHub && location.hostname === SETUP_HOST;
    about.textContent =
      state === "key"
        ? has
          ? "This browser signs commands with the key of the device."
          : "Restarting, updating and WiFi changes need the key of the device. It stays in this browser."
        : state === "nokey"
          ? `Without a key the device refuses to be restarted, updated or changed.${first ? "" : " Set one on its serial console."}`
          : state === "unsigned"
            ? "This device is open: it has no key, so anyone on the network can restart, update or change it."
            : "The device cannot read its key.";
    about.className = style.note[state === "unsigned" ? "error" : "normal"];
    form.hidden = state === "key" ? has : !first;
    remove.hidden = !has;
  }

  async function save(event) {
    event.preventDefault();
    const text = key.value.trim();
    if (!isKey(text)) {
      note.textContent = "A key is 64 hexadecimal digits";
      return;
    }
    note.textContent = "";
    try {
      if (auth.state !== "key") {
        const answer = await device.call("key", { value: text }, { urgent: true });
        note.textContent = answer;
        if (answer !== "Key stored") return;
      }
      keepKey(auth.id, text);
      key.value = "";
      reveal.hide();
      show();
    } catch (error) {
      note.textContent = error.message;
    }
  }

  async function restart() {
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
    h("div", { class: "flex flex-wrap gap-2" }, button({ onclick: restart }, "Restart device"), remove),
    note,
  );
}
