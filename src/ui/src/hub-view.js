// The list of a hub: the devices that were added, and the ones it has found that wait for someone to add them.
import { hubDevices, hubPost } from "./api.js";
import { h, statusBadge, style } from "./dom.js";
import { hubPause, reconcile } from "./hub.js";
import { announcer, put } from "./update-view.js";
import { describe, describeOffer, isRunning } from "./update.js";

const GRID = "grid gap-4 sm:grid-cols-2 lg:grid-cols-3";
const CARD = `${style.card} relative flex min-w-0 flex-col gap-1 p-4 `;
const text = (content = "") => h("p", { class: `${style.muted} wrap-anywhere empty:hidden` }, content);
const button = (label, onclick, kind = "plain") =>
  h("button", { type: "button", class: `${style[kind]} relative`, onclick }, label);

// `list` is the first answer of hubDevices(), and `update(list)` gets the later ones. `updates` follows the update that runs.
export function hubView(list, update, updates) {
  let closed = false;
  let timer;
  let failures = 0;
  let round = 0; // to know an answer from before a change
  let busy = false;
  let answered = new Date();
  const added = new Map(); // key -> card
  const found = new Map();

  const title = h("h1", { class: "text-2xl font-semibold", tabindex: "-1" }, "Devices");
  const header = h(
    "header",
    { class: "flex flex-wrap items-center justify-between gap-x-4 pt-4 pb-2" },
    title,
    h(
      "a",
      {
        href: "#/firmware",
        class: "inline-flex min-h-11 items-center text-sm text-teal-700 underline dark:text-teal-400",
      },
      "Firmware images",
    ),
  );
  const problem = h("div", { role: "alert" });
  const note = h("p", { role: "status", class: `${style.note.normal} pb-4 empty:hidden` });
  const none = text();
  const cards = h("ul", { class: GRID });
  const foundNone = text();
  const foundCards = h("ul", { class: `${GRID} pt-4` });
  const foundPart = h(
    "section",
    { "aria-labelledby": "found" },
    h("h2", { id: "found", class: "pt-8 pb-1 text-lg font-semibold" }, "Found on the network"),
    foundNone,
    foundCards,
  );
  const content = h("div", {}, none, cards, foundPart);

  function show() {
    const { devices, found: waiting } = list;
    reconcile(cards, added, devices, (d) => d.id, addedCard);
    put(
      none,
      devices.length > 0
        ? ""
        : waiting
          ? "No devices have been added yet."
          : "The hub has no devices yet. Add them to its configuration, or turn on discovery there.",
    );
    foundPart.hidden = !waiting;
    if (!waiting) return;
    // Something else at the same address is a new card, so that "Add" is always about what the card shows
    reconcile(foundCards, found, waiting, (d) => `${d.id} ${d.state} ${d.device}`, foundCard);
    put(
      foundNone,
      waiting.length > 0
        ? "The hub passes no commands on to these until you add them. Names are what a device says about itself, so check the address."
        : "Nothing is waiting to be added. The hub keeps looking, and new devices show up here.",
    );
  }

  function showProblem(message) {
    content.classList.toggle("opacity-60", message !== "");
    if (problem.textContent.startsWith(message) && message !== "") return; // or it is read aloud at every attempt
    problem.replaceChildren();
    if (message === "") return;
    problem.append(
      h(
        "div",
        { class: `${style.problem} mb-4 flex flex-wrap items-center justify-between gap-4` },
        h("p", { class: "min-w-0 flex-1 basis-64" }, message),
        button("Try again now", poll),
      ),
    );
  }

  async function poll() {
    clearTimeout(timer);
    if (closed || document.hidden) return;
    const mine = ++round;
    try {
      const next = await hubDevices();
      if (closed || mine !== round) return;
      if (next === null) throw new Error("The hub does not have a list of devices");
      failures = 0;
      answered = new Date();
      list = next;
      update(list);
      show();
      showProblem("");
    } catch (error) {
      if (closed || mine !== round) return;
      ++failures;
      showProblem(`${error.message}. This list is from ${answered.toLocaleTimeString()}. Trying again.`);
    }
    timer = setTimeout(poll, hubPause(failures, list.devices));
  }

  // Changes something in the hub and shows the new list. Returns whether it worked. If not, `failure` tells why.
  async function change(id, action, body, failure) {
    if (busy) return false;
    busy = true;
    note.textContent = failure.textContent = "";
    let message = "";
    try {
      await hubPost(`discovery/${encodeURIComponent(id)}/${action}`, body);
    } catch (error) {
      message = `${error.message}.`;
    }
    failure.textContent = message;
    await poll();
    busy = false;
    if (message !== "" && !failure.isConnected) {
      // The new list does not have the card any more
      note.textContent = message;
      title.focus();
    }
    return message === "";
  }

  function addedCard({ id, name, about }) {
    const badge = statusBadge();
    const own = text();
    const address = text();
    const board = text();
    const version = text();
    const firmware = h("p", { class: "text-sm font-medium wrap-anywhere empty:hidden" });
    const seen = text();
    const link = h(
      "a",
      {
        href: `#/device/${encodeURIComponent(id)}`,
        // Its ::after covers the card, so all of it can be pressed
        class: "outline-teal-600 after:absolute after:inset-0 after:rounded-xl focus-visible:after:outline-2",
      },
      name,
    );
    const element = h(
      "li",
      { class: `${CARD} hover:border-teal-600 dark:hover:border-teal-500` },
      h("h2", { class: "font-semibold wrap-anywhere" }, link),
      badge.element,
      own,
      address,
      board,
      version,
      firmware,
      seen,
      about.source === "discovered" ? forgetting(id, () => link.textContent, link) : null,
    );
    return {
      element,
      link,
      update({ name, about }) {
        put(link, name);
        badge.set(about.status === "online" || about.status === "offline" ? about.status : "connecting");
        put(own, about.ownName && about.ownName !== name ? `Calls itself ${about.ownName}` : "");
        put(address, about.address ?? "");
        put(board, [about.chip, about.board].filter(Boolean).join(", "));
        put(version, about.version ? `Version ${about.version}` : "");
        put(firmware, firmwareLine(id, about.firmware));
        const last = about.lastSeen ? `Last seen ${new Date(about.lastSeen).toLocaleString()}` : "Not seen yet";
        put(seen, about.status === "offline" ? last : "");
      },
    };
  }

  // How the update of a device goes, or else what there is for it. The hub is some seconds behind the device.
  function firmwareLine(id, firmware) {
    const { state } = updates;
    if (state?.id === id && (isRunning(state) || state.phase !== "done" || firmware?.relation !== "same")) {
      return describe(state, updates.now()).title;
    }
    const offer = describeOffer(firmware);
    return offer ? [offer.title, offer.refused].filter(Boolean).join(". ") : "";
  }

  // "Forget", which asks before it does.
  function forgetting(id, name) {
    const failure = h("p", { role: "alert", class: `${style.note.error} empty:hidden` });
    const ask = button("Forget", () => {
      sure.hidden = false;
      ask.hidden = true;
      cancel.focus();
    });
    ask.setAttribute("aria-label", `Forget ${name()}`);
    const cancel = button("Cancel", () => {
      sure.hidden = true;
      ask.hidden = false;
      failure.textContent = "";
      ask.focus();
    });
    const yes = button(
      "Forget",
      async () => {
        const text = `${name()} was forgotten.`;
        if (!(await change(id, "forget", {}, failure))) return;
        note.textContent = text;
        title.focus();
      },
      "primary",
    );
    const sure = h(
      "div",
      { role: "group", "aria-label": `Forget ${name()}?`, class: "space-y-2", hidden: true },
      h(
        "p",
        { class: "text-sm" },
        "Forget this device? The hub then passes no commands on to it until it is added again.",
      ),
      h("div", { class: "flex flex-wrap gap-2" }, yes, cancel),
      failure,
    );
    return h("div", { class: "mt-auto pt-2" }, ask, sure);
  }

  function foundCard({ id, device, address: where, approved }) {
    const own = text();
    const uname = text();
    const address = text();
    const failure = h("p", { role: "alert", class: `${style.note.error} empty:hidden` });
    const name = h("input", { class: style.input, maxlength: "64", autocomplete: "off" });
    const form = h(
      "form",
      {
        class: "mt-auto space-y-2 pt-2",
        onsubmit: async (event) => {
          event.preventDefault();
          if (!(await change(id, "approve", { device, name: name.value }, failure))) return;
          const card = added.get(id);
          note.textContent = `${card?.link.textContent ?? device} was added.`;
          (card?.link ?? title).focus();
        },
      },
      h(
        "label",
        { class: "block text-sm" },
        h("span", { class: "mb-1 block text-stone-600 dark:text-stone-400" }, "Name, optional"),
        name,
      ),
      h("button", { class: style.primary, "aria-label": `Add ${device} at ${where}` }, "Add"),
      failure,
    );
    const element = h(
      "li",
      { class: CARD },
      h("h3", { class: "font-semibold wrap-anywhere" }, device),
      own,
      address,
      uname,
      approved
        ? h(
            "p",
            { class: `${style.note.error} wrap-anywhere` },
            `This address was added as ${approved.name} (${approved.device}), and something else answers there now.`,
          )
        : null,
      form,
      approved ? forgetting(id, () => approved.name) : null,
    );
    return {
      element,
      update(now) {
        put(own, now.ownName ? `Calls itself ${now.ownName}` : "");
        name.placeholder = now.ownName ?? ""; // what it is called without another name
        put(address, now.address);
        put(uname, now.uname);
      },
    };
  }

  const announcing = announcer(updates);
  const stop = updates.listen(show);
  document.addEventListener("visibilitychange", poll);
  document.title = title.textContent;
  show();
  timer = setTimeout(poll, hubPause(0, list.devices));
  return {
    title,
    element: h("main", {}, header, problem, note, content, announcing.element),
    close() {
      closed = true;
      clearTimeout(timer);
      stop();
      announcing.stop();
      document.removeEventListener("visibilitychange", poll);
    },
  };
}
