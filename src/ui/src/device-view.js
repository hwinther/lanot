// The page of one device.
import { accessCard } from "./access-card.js";
import { h, revealable, statusBadge, style } from "./dom.js";
import { buildModel, collectArgs, formatUptime, formatValue, namesOf, parseUname } from "./model.js";
import { Monitor } from "./monitor.js";

const INPUT = {
  int: { type: "number", step: "1", inputmode: "numeric" },
  float: { type: "number", step: "any", inputmode: "decimal" },
};

// `back`: a link to the list of the hub, or null. `openSetup(wifi)` shows the setup page; without it, as on a hub, the
// network is a node like any other. `onSchema(schema, views, monitor)` is for what only the hub adds.
export function deviceView(device, back, openSetup = null, onSchema) {
  let views = new Map(); // url -> function(value, error)
  const badge = statusBadge();
  const title = h("h1", { class: "text-2xl font-semibold wrap-anywhere", tabindex: "-1" });
  const identity = h("p", { class: "text-sm wrap-anywhere" });
  const facts = h("p", { class: style.muted });
  const problem = h("div", { role: "alert" });
  const setup = h("div");
  const nodes = h("fieldset", { class: "grid min-w-0 items-start gap-4 sm:grid-cols-2 lg:grid-cols-3" });
  const pause = h("button", { type: "button", class: style.plain, onclick: togglePause }, "Pause updates");
  const naming = nameForm(device, (name) => {
    own = name;
    identify();
  });
  const element = h(
    "main",
    {},
    h(
      "header",
      { class: "flex flex-wrap items-end justify-between gap-4 py-6" },
      h("div", { class: "min-w-0 space-y-1" }, back, title, identity, badge.element, facts),
      h("div", { class: "flex flex-wrap gap-2" }, naming.button, pause),
    ),
    naming.form,
    problem,
    setup,
    nodes,
  );

  // Several devices can have the same name, so the page and its tab also tell the chip and the board. A hub knows them
  // before the device has answered.
  let own = device.about?.ownName;
  let kind = device.about?.device;
  let about = { chip: device.about?.chip, board: device.about?.board };
  function identify() {
    const { chip, board, version } = about;
    const join = (...parts) => parts.filter(Boolean).join(" · ");
    const [name, ...others] = namesOf(device, own, kind);
    if (title.textContent !== name) title.textContent = name;
    identity.textContent = join(...others, chip, board, version, !device.viaHub && location.host);
    document.title = join(title.textContent, chip, board);
  }
  identify();

  const monitor = new Monitor(
    device,
    {
      status(status, error) {
        badge.set(status);
        // Commands would only wait for a timeout
        nodes.disabled = status !== "online";
        nodes.classList.toggle("opacity-60", status === "offline");
        showProblem(status === "offline" ? error : null);
      },
      schema(schema) {
        const model = buildModel(schema, { setupPage: openSetup !== null });
        kind = model.device.slice(0, 64);
        own = model.own;
        naming.set(own);
        identify();
        views = new Map();
        nodes.replaceChildren(...model.nodes.map((node) => nodeCard(node, monitor, views)));
        if (model.signs) nodes.append(accessCard(device, monitor));
        setup.replaceChildren();
        if (openSetup && model.wifi) {
          const notice = setupNotice(() => openSetup({ ...model.wifi, own }));
          watch(views, model.wifi.setup_open, (open) => {
            if (open !== true) notice.remove();
            else if (!notice.isConnected) setup.append(notice);
          });
        }
        if (model.nodes.length === 0 && !model.signs)
          nodes.append(h("p", { class: style.muted }, "This device has no functions."));
        onSchema?.(schema, views, monitor);
      },
      info(name, value) {
        if (name === "uptime") facts.textContent = value && `Up ${formatUptime(value)}`;
        else {
          about = parseUname(value);
          identify();
          identity.title = String(value ?? "").slice(0, 160); // with the version of the SDK
        }
      },
      value: (url, value, error) => views.get(url)?.(value, error),
    },
    { urls: () => [...views.keys()] },
  );

  let shownProblem = "";
  function showProblem(error) {
    const text = error === null ? "" : describe(error, monitor.lastAnswer);
    if (text === shownProblem) return; // or a screen reader reads it again at every attempt
    shownProblem = text;
    problem.replaceChildren();
    if (error === null) return;
    problem.append(
      h(
        "div",
        { class: `${style.problem} mb-4 flex flex-wrap items-center justify-between gap-4` },
        h("p", { class: "min-w-0 flex-1 basis-64" }, text),
        h("button", { type: "button", class: style.plain, onclick: () => monitor.refresh() }, "Try again now"),
      ),
    );
  }

  function togglePause() {
    monitor.paused = !monitor.paused;
    pause.textContent = monitor.paused ? "Resume updates" : "Pause updates";
  }

  const onVisible = () => document.hidden || monitor.refresh();
  document.addEventListener("visibilitychange", onVisible);
  monitor.run();
  return {
    element,
    title,
    close() {
      document.removeEventListener("visibilitychange", onVisible);
      monitor.stop();
    },
  };
}

// "Rename", and what it opens. `done(name)` gets the new name.
function nameForm(device, done) {
  let own = "";
  const note = h("p", { role: "alert", class: `${style.note.error} empty:hidden` });
  const input = h("input", { class: style.input, maxlength: "48", autocomplete: "off" });
  const toggle = () => {
    form.hidden = !form.hidden;
    button.setAttribute("aria-expanded", !form.hidden);
    note.textContent = "";
    input.value = own;
    (form.hidden ? button : input).focus();
  };
  const button = h(
    "button",
    { type: "button", class: style.plain, hidden: true, "aria-expanded": "false", onclick: toggle },
    "Rename",
  );
  const form = h(
    "form",
    {
      class: `${style.card} mb-4 space-y-3 p-4`,
      hidden: true,
      async onsubmit(event) {
        event.preventDefault();
        note.textContent = "";
        try {
          own = await device.rename(input.value);
          done(own);
          toggle();
        } catch (error) {
          note.textContent = error.message;
        }
      },
    },
    h(
      "label",
      { class: "block text-sm" },
      h("span", { class: "mb-1 block font-medium" }, "Name of this device, empty for none"),
      input,
    ),
    h("button", { class: style.primary }, "Save name"),
    note,
  );
  return {
    button,
    form,
    // null when the device cannot have a name
    set(name) {
      own = name ?? "";
      button.hidden = name === null;
    },
  };
}

// Several places can show one value.
export function watch(views, url, show) {
  const before = views.get(url);
  views.set(url, (value, error) => {
    before?.(value, error);
    show(value, error);
  });
}

function setupNotice(onclick) {
  return h(
    "div",
    { class: `${style.card} mb-4 flex flex-wrap items-center justify-between gap-4 p-4` },
    h("p", { class: "min-w-0 flex-1 basis-64" }, "The setup network of this device is open."),
    h("button", { type: "button", class: style.primary, onclick }, "Set up WiFi"),
  );
}

function describe(error, lastAnswer) {
  if (error.kind === "missing") {
    return "This device does not describe its functions (/schema/v2). It may run the MicroPython version or older firmware.";
  }
  if (lastAnswer === null) return `${error.message}. Trying again.`;
  return `${error.message}. The values are from ${lastAnswer.toLocaleTimeString()}. Trying again.`;
}

function nodeCard(node, monitor, views) {
  const note = h("p", { role: "status", class: "empty:hidden" });
  const tell = (text, kind = "normal") => {
    note.className = `${style.note[kind]} empty:hidden`;
    note.textContent = text;
  };
  // Runs a command and says how it went. Returns undefined if it failed.
  const run = async (control, args) => {
    tell(`${control.label} …`);
    try {
      const value = await monitor.command(control.url, args, control.sign);
      if (!control.replies) tell(`${control.label}: sent`);
      // The device answers null when a command fails, and says no more than that
      else if (value === null) tell(`${control.label}: the device gave no result`, "error");
      else tell(`${control.label}: ${formatValue(value)}${control.unit && ` ${control.unit}`}`);
      return value;
    } catch (error) {
      tell(`${control.label}: ${error.message}`, "error");
      return undefined;
    }
  };

  const show = (controls) => {
    const buttons = controls.filter((c) => c.control === "button");
    const rows = controls.filter((c) => c.control !== "button");
    return [
      ...rows.map((c) => (c.control === "switch" ? switchRow(c, node, run, views) : fieldRow(c, run, views))),
      buttons.length === 0
        ? null
        : h(
            "div",
            { class: "flex flex-wrap gap-2" },
            ...buttons.map((c) =>
              h("button", { type: "button", class: style.plain, onclick: () => run(c, {}) }, c.label),
            ),
          ),
    ];
  };
  const limited = node.controls.filter((c) => c.needsSetup);
  return h(
    "section",
    { class: `${style.card} flex min-w-0 flex-col gap-4 p-4`, "aria-label": node.title },
    h(
      "div",
      { class: "flex items-baseline justify-between gap-3" },
      h("h2", { class: "font-semibold wrap-anywhere" }, node.title),
      h("span", { class: style.muted, title: node.path }, node.className),
    ),
    ...show(node.controls.filter((c) => !c.needsSetup)),
    limited.length === 0 ? null : whileSetupIsOpen(node.setupOpen, show(limited), views),
    note,
  );
}

// `controls` while the setup network is open, and how to open it while it is not. Neither until the device has told.
function whileSetupIsOpen(url, controls, views) {
  const open = h(
    "div",
    { class: "flex flex-col gap-4", hidden: true },
    ...controls,
    h(
      "p",
      { class: style.muted },
      "Forget erases the name and password of the network. The device then leaves it, and is only on its own setup network.",
    ),
  );
  const closed = h(
    "p",
    { class: style.muted, hidden: true },
    "To change or forget the network, someone has to be at the device: type ",
    h("code", {}, "setup"),
    " on its serial console to open the setup network for a few minutes, or ",
    h("code", {}, "forget"),
    " to forget the network at once.",
  );
  watch(views, url, (value, error) => {
    if (error) return;
    open.hidden = value !== true; // hidden, not removed: someone may be typing
    closed.hidden = value === true;
  });
  return h("div", {}, open, closed);
}

function valueText(control) {
  const element = h("span", { class: style.value.none }, "…");
  const show = (value, error) => {
    const missing = value === null || value === undefined;
    element.className = style.value[error ? "error" : missing || value === "" ? "none" : "normal"];
    element.textContent = error
      ? error.message
      : formatValue(value) + (missing || !control.unit ? "" : ` ${control.unit}`);
    element.title = typeof value === "number" ? String(value) : "";
  };
  return { element, show };
}

function switchRow(control, node, run, views) {
  let on = null;
  const text = valueText(control);
  const button = h(
    "button",
    {
      type: "button",
      role: "switch",
      "aria-checked": "false",
      "aria-label": `${node.title}: ${control.label}`,
      disabled: true,
      onclick: async () => {
        const wanted = !on;
        button.disabled = true;
        const value = await run(control, { [control.args[0].name]: String(wanted) });
        show(typeof value === "boolean" ? value : on, null);
      },
      class:
        "group inline-flex h-11 w-16 shrink-0 cursor-pointer items-center rounded-full outline-teal-600 focus-visible:outline-2 disabled:cursor-default disabled:opacity-50",
    },
    h(
      "span",
      {
        class:
          "flex h-8 w-16 items-center rounded-full bg-stone-300 p-1 [transition:background-color_.15s] group-aria-checked:bg-teal-700 dark:bg-stone-700 dark:group-aria-checked:bg-teal-500",
      },
      h("span", {
        class:
          "size-6 rounded-full bg-white [box-shadow:0_1px_3px_#0000001a,0_1px_2px_-1px_#0000001a] [transition:translate_.15s] group-aria-checked:[translate:2rem]",
      }),
    ),
  );
  const show = (value, error) => {
    on = value === true;
    text.show(value, error);
    button.setAttribute("aria-checked", String(on));
    button.disabled = Boolean(error) || typeof value !== "boolean";
  };
  views.set(control.url, show);
  return h("div", { class: "flex items-center justify-between gap-3" }, text.element, button);
}

function fieldRow(control, run, views) {
  const row = h("div", { class: "space-y-2" });
  if (control.poll) {
    const text = valueText(control);
    views.set(control.url, text.show);
    row.append(
      h(
        "div",
        { class: "flex items-baseline justify-between gap-3" },
        h("span", { class: "text-stone-600 dark:text-stone-400" }, control.label),
        text.element,
      ),
    );
    if (control.args.length === 0) return row;
  }

  const inputs = control.args.map((arg) => argumentInput(arg));
  const reveals = inputs.map((input) => (input.type === "password" ? revealable(input) : null));
  const single = control.args.length === 1 && control.poll;
  const submit = control.kind === "write" ? "Set" : control.kind === "read" ? "Read" : control.label;
  const form = h(
    "form",
    {
      class: single ? "flex items-end gap-2" : "space-y-3",
      onsubmit: async (event) => {
        event.preventDefault();
        const args = collectArgs(
          control.args,
          inputs.map((input) => input.value),
        );
        if (control.kind === "write" && Object.keys(args).length === 0) return inputs[0].focus();
        const value = await run(control, args);
        for (const reveal of reveals) reveal?.hide();
        if (value === undefined || value === null || !control.poll) return;
        views.get(control.url)(value, null);
        form.reset();
      },
    },
    ...control.args.map((arg, i) =>
      h(
        "label",
        { class: "block min-w-0 flex-1 text-sm" },
        // The value above it already names the only argument
        h(
          "span",
          { class: single ? "sr-only" : "mb-1 block text-stone-600 dark:text-stone-400" },
          (single ? `New ${control.label.toLowerCase()}` : arg.label) +
            (arg.unit && ` (${arg.unit})`) +
            (arg.required || single ? "" : ", optional"),
        ),
        reveals[i]?.element ?? inputs[i],
      ),
    ),
    h("button", { class: style.primary }, submit),
  );
  row.append(form);
  return row;
}

function argumentInput(arg) {
  if (arg.type === "bool") {
    return h(
      "select",
      { class: style.input, required: arg.required === true },
      h("option", { value: "" }, "Not set"),
      h("option", { value: "true" }, "On"),
      h("option", { value: "false" }, "Off"),
    );
  }
  const type = Object.hasOwn(INPUT, arg.type) ? INPUT[arg.type] : { type: "text", autocapitalize: "none" };
  const secret = arg.name === "password" ? { type: "password" } : {};
  return h("input", {
    ...type,
    ...secret,
    class: style.input,
    required: arg.required === true,
    autocomplete: "off",
    maxlength: "400",
  });
}
