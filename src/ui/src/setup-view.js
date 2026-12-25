// The page of a device in setup mode, mostly seen on a phone that has joined the setup network.
import { h, revealable, style } from "./dom.js";
import { credentialsProblem, joinNetwork } from "./wifi.js";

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
  const problem = h("div", { role: "alert", class: "empty:hidden" });
  const progress = h("div", { role: "status", class: "empty:hidden" });
  const functions = h("button", { type: "button", class: style.plain, onclick: leave }, "Device functions");

  const input = (props) =>
    h("input", { class: style.input, autocomplete: "off", autocapitalize: "none", spellcheck: "false", ...props });
  const ssid = input({ type: "text" });
  const password = input({ type: "password" });
  const reveal = revealable(password);
  const field = (label, element) =>
    h("label", { class: "block text-sm" }, h("span", { class: "mb-1 block font-medium" }, label), element);
  const fields = h(
    "fieldset",
    { class: "space-y-4 disabled:opacity-60" },
    field("Network name", ssid),
    field("Password, empty for an open network", reveal.element),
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

  return { element, title, close: () => (closed = true) };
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
