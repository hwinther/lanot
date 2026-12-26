// What both pages are made of: device-main.js is the one a device serves, hub-main.js the one of the hub.
import { deviceView } from "./device-view.js";
import { h, style } from "./dom.js";
import { setupView } from "./setup-view.js";
import { findSetup } from "./wifi.js";

const app = document.getElementById("app");
let view = null;

// A view sets the title of the tab itself, since that of a device changes.
export function show(next, focus) {
  view?.close();
  view = next;
  app.replaceChildren(next.element);
  if (focus) next.title.focus(); // so that a screen reader follows along
}

// The page came from a device. In setup mode it starts with that.
export async function standalone(device) {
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

// `open` shows the first view. If it cannot, this says why.
export async function start(open) {
  try {
    await open();
  } catch (error) {
    app.replaceChildren(
      h(
        "main",
        { class: `${style.problem} mt-6 flex flex-wrap items-center justify-between gap-4`, role: "alert" },
        h("p", {}, `${error.message}.`),
        h("button", { type: "button", class: style.plain, onclick: () => start(open) }, "Try again"),
      ),
    );
  }
}
