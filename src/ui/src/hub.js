// What the list of a hub needs apart from its elements.
import { POLL_MS, RETRY_MS } from "./monitor.js";

// How long to wait before asking the hub for its list again. It checks on the devices when it is asked, so soon after the
// first time there is more to show.
export function hubPause(failures, devices) {
  if (failures > 0) return RETRY_MS[Math.min(failures, RETRY_MS.length) - 1];
  return devices.some(({ about }) => about.status === "unknown") ? 1000 : POLL_MS;
}

// Makes the children of `parent` the cards of `items`, in that order. A card stays the same element for as long as its key
// is there, so that the focus, a selection and what someone is typing are left alone. `cards` is a Map that this keeps.
export function reconcile(parent, cards, items, keyOf, make) {
  const keys = new Set(items.map(keyOf));
  for (const [key, card] of cards) {
    if (keys.has(key)) continue;
    card.element.remove();
    cards.delete(key);
  }
  items.forEach((item, i) => {
    const key = keyOf(item);
    if (!cards.has(key)) cards.set(key, make(item));
    const card = cards.get(key);
    card.update(item);
    if (parent.children[i] !== card.element) parent.insertBefore(card.element, parent.children[i] ?? null);
  });
}
