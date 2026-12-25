import { Device, hubDevices } from "./api.js";
import { deviceView } from "./device-view.js";
import { h, statusBadge, style } from "./dom.js";
import { setupView } from "./setup-view.js";
import { findSetup } from "./wifi.js";

const OVERVIEW_POLL_MS = 15000;
const app = document.getElementById("app");
let view = null;

function show(next, focus) {
  view?.close();
  view = next;
  document.title = next.title.textContent;
  app.replaceChildren(next.element);
  if (focus) next.title.focus(); // so that a screen reader follows along
}

// The devices of a hub, each with whether it answers.
function overview(devices) {
  const rows = devices.map((device) => {
    const badge = statusBadge();
    const version = h("p", { class: style.muted });
    const check = async () => {
      try {
        version.textContent = `Version ${await device.info("version")}`;
        badge.set("online");
      } catch {
        badge.set("offline");
      }
    };
    const element = h(
      "li",
      {},
      h(
        "a",
        {
          href: `#/device/${encodeURIComponent(device.id)}`,
          class: `${style.card} block h-full space-y-2 p-4 outline-teal-600 hover:border-teal-600 focus-visible:outline-2 dark:hover:border-teal-500`,
        },
        h("h2", { class: "font-semibold wrap-anywhere" }, device.name),
        badge.element,
        version,
      ),
    );
    return { element, check };
  });
  const checkAll = () => document.hidden || rows.forEach((row) => row.check());
  const timer = setInterval(checkAll, OVERVIEW_POLL_MS);
  document.addEventListener("visibilitychange", checkAll);
  checkAll();

  const title = h("h1", { class: "py-6 text-2xl font-semibold", tabindex: "-1" }, "Devices");
  return {
    title,
    element: h(
      "main",
      {},
      title,
      rows.length > 0
        ? h("ul", { class: "grid gap-4 sm:grid-cols-2 lg:grid-cols-3" }, ...rows.map((row) => row.element))
        : h("p", { class: style.muted }, "The hub has no devices yet. Add them to its configuration."),
    ),
    close() {
      clearInterval(timer);
      document.removeEventListener("visibilitychange", checkAll);
    },
  };
}

function hub(devices) {
  const back = () =>
    h(
      "a",
      { href: "#/", class: "inline-flex min-h-11 items-center text-sm text-teal-700 underline dark:text-teal-400" },
      "All devices",
    );
  const route = (focus) => {
    const id = /^#\/device\/(.+)$/.exec(location.hash)?.[1];
    const device = devices.find((d) => encodeURIComponent(d.id) === id);
    show(device ? deviceView(device, back()) : overview(devices), focus);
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
    const devices = await hubDevices();
    if (devices === null) await standalone(new Device());
    else hub(devices);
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
