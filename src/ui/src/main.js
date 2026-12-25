import { Device, hubDevices } from "./api.js";
import { deviceView } from "./device-view.js";
import { h, style } from "./dom.js";
import { hubView } from "./hub-view.js";
import { setupView } from "./setup-view.js";
import { findSetup } from "./wifi.js";

const app = document.getElementById("app");
let view = null;

function show(next, focus) {
  view?.close();
  view = next;
  document.title = next.title.textContent;
  app.replaceChildren(next.element);
  if (focus) next.title.focus(); // so that a screen reader follows along
}

function hub(list) {
  const back = () =>
    h(
      "a",
      { href: "#/", class: "inline-flex min-h-11 items-center text-sm text-teal-700 underline dark:text-teal-400" },
      "All devices",
    );
  const route = (focus) => {
    const id = /^#\/device\/(.+)$/.exec(location.hash)?.[1];
    const device = list.devices.find((d) => encodeURIComponent(d.id) === id);
    show(device ? deviceView(device, back()) : hubView(list, (next) => (list = next)), focus);
  };
  addEventListener("hashchange", () => route(true));
  route(false);
}

// The page came from a device. In setup mode it starts with that.
async function standalone(device) {
  const functions = (focus) => show(deviceView(device, null, setup), focus);
  const setup = (wifi, focus = true) =>
    show(
      setupView(device, wifi, () => functions(true)),
      focus,
    );
  const wifi = await findSetup(device);
  if (wifi) setup(wifi, false);
  else functions(false);
}

async function start() {
  try {
    const list = await hubDevices();
    if (list === null) await standalone(new Device());
    else hub(list);
  } catch (error) {
    app.replaceChildren(
      h(
        "main",
        { class: `${style.problem} mt-6 flex flex-wrap items-center justify-between gap-4`, role: "alert" },
        h("p", {}, `${error.message}.`),
        h("button", { type: "button", class: style.plain, onclick: start }, "Try again"),
      ),
    );
  }
}

start();
