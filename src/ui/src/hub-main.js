// The page of the hub: a list of devices, a page for each, and the images for updates.
import { Device, hubDevices } from "./api.js";
import { deviceView } from "./device-view.js";
import { h } from "./dom.js";
import { firmwareView } from "./firmware-view.js";
import { hubView } from "./hub-view.js";
import { show, standalone, start } from "./page.js";
import { updateCard } from "./update-view.js";
import { Updates } from "./update.js";

function hub(list) {
  const updates = new Updates();
  const back = () =>
    h(
      "a",
      { href: "#/", class: "inline-flex min-h-11 items-center text-sm text-teal-700 underline dark:text-teal-400" },
      "All devices",
    );
  const route = (focus) => {
    const id = /^#\/device\/(.+)$/.exec(location.hash)?.[1];
    const device = list.devices.find((d) => encodeURIComponent(d.id) === id);
    if (device) show(withUpdates(device, back(), updates), focus);
    else if (location.hash === "#/firmware") show(firmwareView(back()), focus);
    else
      show(
        hubView(list, (next) => (list = next), updates),
        focus,
      );
  };
  addEventListener("hashchange", () => route(true));
  updates.resume(list.devices);
  route(false);
}

// The page of a device, with a card between its header and its functions.
function withUpdates(device, back, updates) {
  const card = updateCard(device, updates);
  const view = deviceView(device, back, null, card.onSchema);
  view.element.lastChild.before(card.element);
  return {
    ...view,
    close() {
      card.close();
      view.close();
    },
  };
}

start(async () => {
  const list = await hubDevices();
  // Also works in front of a single device, which has no list
  if (list === null) await standalone(new Device());
  else hub(list);
});
