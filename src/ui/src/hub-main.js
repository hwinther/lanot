// The page of the hub: a list of devices, and a page for each.
import { Device, hubDevices } from "./api.js";
import { deviceView } from "./device-view.js";
import { h } from "./dom.js";
import { hubView } from "./hub-view.js";
import { show, standalone, start } from "./page.js";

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

start(async () => {
  const list = await hubDevices();
  // Also works in front of a single device, which has no list
  if (list === null) await standalone(new Device());
  else hub(list);
});
