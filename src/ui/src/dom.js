// h("p", { class: "..." }, "text", child): an element. Text is only ever added as text, never as HTML, because names
// and values come from devices.
export function h(tag, props = {}, ...children) {
  const element = document.createElement(tag);
  for (const [name, value] of Object.entries(props)) {
    if (name.startsWith("on")) element.addEventListener(name.slice(2), value);
    else if (typeof value === "boolean") element.toggleAttribute(name, value);
    else if (value !== undefined) element.setAttribute(name, value);
  }
  element.append(...children.filter((child) => child !== null));
  return element;
}

// Tailwind only finds class names that are whole strings, so what depends on state is a table. Some of its classes
// bring a kilobyte of variables along, hence the plain CSS in [] for digits of one width and for the knob of a switch. Do
// not name them here: it would find them.
const BUTTON =
  "min-h-11 cursor-pointer rounded-lg px-4 text-sm font-medium outline-offset-2 outline-teal-600 focus-visible:outline-2 disabled:cursor-default disabled:opacity-50 ";
export const style = {
  primary: BUTTON + "bg-teal-700 text-white hover:bg-teal-800 dark:hover:bg-teal-600",
  plain:
    BUTTON +
    "border border-stone-300 bg-white hover:bg-stone-50 dark:border-stone-700 dark:bg-stone-800 dark:hover:bg-stone-700",
  card: "rounded-xl border border-stone-200 bg-white dark:border-stone-800 dark:bg-stone-900",
  muted: "text-sm text-stone-600 dark:text-stone-400",
  input:
    "min-h-11 w-full rounded-lg border border-stone-300 bg-white px-3 text-base outline-teal-600 focus-visible:outline-2 disabled:opacity-50 dark:border-stone-700 dark:bg-stone-950",
  problem:
    "rounded-xl border border-amber-300 bg-amber-50 p-4 text-amber-950 dark:border-amber-800 dark:bg-amber-950 dark:text-amber-100",
  dot: {
    connecting: "size-2.5 shrink-0 rounded-full bg-stone-400",
    online: "size-2.5 shrink-0 rounded-full bg-teal-600 dark:bg-teal-400",
    offline: "size-2.5 shrink-0 rounded-full bg-amber-500",
  },
  value: {
    normal: "text-right text-xl font-semibold [font-variant-numeric:tabular-nums] wrap-anywhere",
    none: "text-right text-stone-500 dark:text-stone-400",
    error: "text-right text-sm text-amber-700 dark:text-amber-400",
  },
  note: {
    normal: "text-sm text-stone-600 dark:text-stone-400",
    error: "text-sm text-amber-700 dark:text-amber-400",
  },
};

// A password field with a button that shows what was typed: a long password typed blind is hard to get right.
// `hide` goes back to dots, for when the form has been sent.
export function revealable(input, what = "password") {
  const set = (shown) => {
    input.type = shown ? "text" : "password";
    button.textContent = shown ? "Hide" : "Show";
    button.setAttribute("aria-label", `${shown ? "Hide" : "Show"} the ${what}`);
  };
  const button = h("button", {
    type: "button",
    class: `${style.plain} shrink-0`,
    onclick: () => set(input.type === "password"),
  });
  set(false);
  return { element: h("span", { class: "flex gap-2" }, input, button), hide: () => set(false) };
}

export const STATUS = { connecting: "Connecting", online: "Online", offline: "Not responding" };

export function statusBadge() {
  const dot = h("span", { "aria-hidden": "true" });
  const text = h("span");
  const element = h("span", { class: "inline-flex items-center gap-2 text-sm", role: "status" }, dot, text);
  const set = (status) => {
    dot.className = style.dot[status];
    if (text.textContent !== STATUS[status]) text.textContent = STATUS[status];
  };
  set("connecting");
  return { element, set };
}
