// The page of a device in setup mode, mostly seen on a phone that has joined the setup network.
import { h, revealable, style } from "./dom.js";
import { credentialsProblem, findNetworks, joinNetwork } from "./wifi.js";

const REASONS = {
  "wrong password": "The network did not accept the password",
  "not found": "There is no network with this name in range. Most devices only see 2.4 GHz networks",
  timeout: "The network took too long to answer",
  failed: "The network turned the device away",
  none: "The device did not get the request",
};
const reason = (error) => (Object.hasOwn(REASONS, error) ? REASONS[error] : String(error));

// `leave` shows the functions of the device instead.
export function setupView(device, wifi, leave) {
  let closed = false;
  const title = h("h1", { class: "text-2xl font-semibold", tabindex: "-1" }, "WiFi setup");
  document.title = title.textContent;
  const problem = h("div", { role: "alert", class: "empty:hidden" });
  const progress = h("div", { role: "status", class: "empty:hidden" });
  const functions = h("button", { type: "button", class: style.plain, onclick: leave }, "Device functions");

  const input = (props) =>
    h("input", { class: style.input, autocomplete: "off", autocapitalize: "none", spellcheck: "false", ...props });
  const ssid = input({ type: "text" });
  const password = input({ type: "password" });
  const reveal = revealable(password);
  let own = wifi.own;
  const name = input({ type: "text", autocapitalize: "sentences", maxlength: "48", value: own ?? "" });
  const scan = wifi.scan && wifi.networks ? networkPicker(device, wifi, ssid) : null;
  const field = (label, element) =>
    h("label", { class: "block text-sm" }, h("span", { class: "mb-1 block font-medium" }, label), element);
  const fields = h(
    "fieldset",
    { class: "min-w-0 space-y-4 disabled:opacity-60" },
    scan && scan.element,
    field("Network name", ssid),
    field("Password, empty for an open network", reveal.element),
    own === null ? null : field("Name of this device, optional", name),
    h("button", { class: style.primary }, "Connect"),
  );
  const form = h(
    "form",
    { class: `${style.card} space-y-4 p-4`, onsubmit: submit },
    h("p", {}, "Connect this device to your WiFi network."),
    fields,
    h(
      "p",
      { class: style.muted },
      "When it has connected, this page shows its new address, and the setup network closes. ",
      "Stay on the setup network until then.",
    ),
  );
  const content = h("div", { class: "space-y-4" }, problem, progress, form);
  const element = h(
    "main",
    { class: "mx-auto max-w-md" },
    h("header", { class: "flex flex-wrap items-center justify-between gap-4 py-6" }, title, functions),
    content,
  );

  function showProblem(...children) {
    problem.replaceChildren(
      ...(children.length ? [h("div", { class: `${style.problem} space-y-2` }, ...children)] : []),
    );
  }

  async function submit(event) {
    event.preventDefault();
    const credentials = { ssid: ssid.value, password: password.value };
    const mistake = credentialsProblem(credentials.ssid, credentials.password);
    showProblem(...(mistake ? [mistake] : []));
    if (mistake) return;
    if (own !== null && name.value.trim() !== own) {
      // First, because the device tells the network its name when it joins
      fields.disabled = true;
      try {
        name.value = own = await device.rename(name.value);
      } catch (error) {
        showProblem(`${error.message}.`);
      }
      fields.disabled = false;
      if (problem.firstChild) return name.focus();
    }
    if (closed) return;
    scan?.stop(); // the device ends it too
    password.value = ""; // the device has it from here on
    reveal.hide();
    fields.disabled = true;
    const connecting = `Connecting to ${credentials.ssid} …`;
    progress.replaceChildren(
      h("p", { class: "animate-pulse font-medium" }, connecting),
      h("p", { class: style.muted }),
    );
    let silentBefore = false;
    const result = await joinNetwork(device, wifi, credentials, {
      stopped: () => closed,
      tell({ silent, error }) {
        progress.lastChild.textContent = error === "none" ? "" : `${reason(error)}. Trying again.`;
        if (silent !== silentBefore) showProblem(...(silent ? silence() : []));
        silentBefore = silent;
      },
    });
    if (result === null) return;
    progress.replaceChildren();
    fields.disabled = false;
    if (result.state === "connected") {
      title.textContent = "Connected";
      document.title = title.textContent;
      functions.remove(); // out of reach in a moment
      content.replaceChildren(connected(result));
      title.focus();
      return;
    }
    showProblem(`${result.state === "failed" ? reason(result.error) : result.message}.`);
    (result.error === "wrong password" ? password : ssid).focus();
  }

  return {
    element,
    title,
    close() {
      closed = true;
      scan?.stop();
    },
  };
}

// A list of the networks in range that fills in `ssid`, where any other name can be typed. It looks for them at once.
// Whatever goes wrong here only shows as a line of text.
function networkPicker(device, wifi, ssid) {
  let round = 0; // to know an answer that comes too late
  let searching = false;
  const note = h("p", { class: style.muted, role: "status" });
  const list = h(
    "select",
    { class: `${style.input} min-w-0`, disabled: true, onchange: pick },
    option("", "Choose one"),
  );
  const again = h("button", { type: "button", class: `${style.plain} shrink-0`, onclick: () => search(true) }, "Scan");
  const element = h(
    "div",
    { class: "space-y-1 text-sm" },
    h("label", { class: "block" }, h("span", { class: "mb-1 block font-medium" }, "Networks in range"), list),
    h("div", { class: "flex items-center justify-between gap-2" }, note, again),
  );
  ssid.addEventListener("input", follow);

  function option(value, text) {
    return h("option", { value }, text);
  }
  function pick() {
    if (list.value !== "") ssid.value = list.value;
  }
  // The list shows what is in the field, or nothing.
  function follow() {
    list.value = ssid.value;
    if (list.selectedIndex < 0) list.value = "";
  }

  async function search(repeat) {
    if (searching) return; // not disabled, because the button would lose the focus
    searching = true;
    const mine = ++round;
    note.textContent = "Looking for networks …";
    const names = await findNetworks(device, wifi, { again: repeat, stopped: () => mine !== round });
    if (mine !== round) return;
    searching = false;
    if (!names?.length) {
      note.textContent = `${names ? "No networks found" : "The scan failed"}. Scan again, or type the name.`;
      return; // with what was in the list before
    }
    note.textContent = "Not in the list? Type the name.";
    list.replaceChildren(option("", "Choose one"), ...names.map((name) => option(name, name)));
    list.disabled = false;
    follow();
  }
  search(false);

  return {
    element,
    stop() {
      ++round;
      if (searching) note.textContent = "";
      searching = false;
    },
  };
}

function silence() {
  return [
    h("p", { class: "font-medium" }, "The device does not answer"),
    h(
      "p",
      {},
      "Look at the WiFi settings of this phone or computer. If the setup network is there, join it again: this page then goes on by itself.",
    ),
    h(
      "p",
      {},
      "If it is gone, the device has most likely connected. Go back to your own network, and look for the device in the list of your router.",
    ),
  ];
}

function connected({ ssid, address }) {
  const known = /^\d+(\.\d+){3}$/.test(address);
  const url = `http://${address}${location.port && `:${location.port}`}/`;
  const steps = known
    ? [
        "Keep this page open, or write the address down.",
        `Connect this phone or computer to ${ssid}.`,
        "Open the address.",
      ]
    : [
        `Connect this phone or computer to ${ssid}.`,
        "Look for the device in the list of your router, and open its address.",
      ];
  return h(
    "div",
    { class: `${style.card} space-y-4 p-4` },
    h("p", { class: "wrap-anywhere" }, `The device is on ${ssid}.${known ? " Its new address:" : ""}`),
    known
      ? h(
          "a",
          { href: url, class: "block text-xl font-semibold text-teal-700 underline wrap-anywhere dark:text-teal-400" },
          url,
        )
      : null,
    h(
      "ol",
      { class: "list-decimal space-y-2 pl-5" },
      ...steps.map((step) => h("li", { class: "wrap-anywhere" }, step)),
    ),
    h(
      "p",
      { class: style.muted },
      "The setup network closes about 10 seconds after the device has connected. The router may give the device another address later.",
    ),
  );
}
