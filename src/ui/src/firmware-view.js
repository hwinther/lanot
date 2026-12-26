// What images the hub has for updates, and where they are from. Only to read.
import { hubFirmware } from "./api.js";
import { h, style } from "./dom.js";
import { cut, signatureText, sourceText } from "./update.js";

const GRID = "grid gap-4 sm:grid-cols-2 lg:grid-cols-3";
const text = (content, kind = style.muted) => h("p", { class: `${kind} wrap-anywhere` }, content);
const list = (value) => (Array.isArray(value) ? value : []);
const when = (time) => (Number.isNaN(Date.parse(time)) ? null : new Date(time).toLocaleString());

function imageCard({ device, chip, board, version, signature, source, size }) {
  return h(
    "li",
    { class: `${style.card} flex min-w-0 flex-col gap-1 p-4` },
    h("h2", { class: "font-semibold wrap-anywhere" }, `${cut(device, 40)} ${cut(version, 40)}`),
    text(`For ${cut(chip, 40)}, ${cut(board, 40)}`),
    text(`${signatureText(signature)}`),
    text(sourceText(source)),
    size > 0 ? text(`${Math.round(size / 1024)} KiB`) : null,
  );
}

function releasesPart({ repository, release, checked, error }) {
  const asked = when(checked);
  return h(
    "section",
    { class: `${style.card} mt-8 space-y-1 p-4`, "aria-labelledby": "releases" },
    h("h2", { id: "releases", class: "font-semibold" }, "Releases on GitHub"),
    text(`From ${cut(repository)}`),
    text(release ? `Images from ${cut(release, 40)}` : "No release with images has been found yet."),
    text(asked ? `GitHub answered last on ${asked}` : "GitHub has not answered since the hub started."),
    error ? text(`The last check failed: ${cut(error, 200)}`, style.note.error) : null,
  );
}

function content(catalogue) {
  if (catalogue === null) {
    return [text("This hub has no images. They are off until its configuration has firmware.")];
  }
  const images = list(catalogue.images);
  const problems = list(catalogue.problems);
  return [
    images.length === 0
      ? text("There are no images yet.")
      : h("ul", { class: GRID }, ...images.slice(0, 200).map(imageCard)),
    problems.length === 0
      ? null
      : h(
          "section",
          { class: "mt-8", "aria-labelledby": "problems" },
          h("h2", { id: "problems", class: "pb-3 text-lg font-semibold" }, "Files that cannot be used"),
          h(
            "ul",
            { class: "space-y-3" },
            ...problems
              .slice(0, 200)
              .map(({ source, file, reason }) =>
                h(
                  "li",
                  { class: style.problem },
                  h("p", { class: "font-medium wrap-anywhere" }, cut(file, 160) || "The directory"),
                  h("p", { class: "text-sm wrap-anywhere" }, `${sourceText(source)}: ${cut(reason, 200)}`),
                ),
              ),
          ),
        ),
    catalogue.releases ? releasesPart(catalogue.releases) : null,
  ].filter(Boolean);
}

export function firmwareView(back) {
  const title = h("h1", { class: "text-2xl font-semibold", tabindex: "-1" }, "Firmware images");
  const status = h("p", { role: "status", class: `${style.muted} pb-4 empty:hidden` }, "Loading");
  const part = h("div");
  let closed = false;

  async function load() {
    reload.disabled = true;
    try {
      const shown = content(await hubFirmware());
      if (closed) return;
      part.replaceChildren(...shown);
      status.textContent = `As of ${new Date().toLocaleTimeString()}`;
    } catch (error) {
      status.textContent = `${cut(error.message, 200)}.`;
    }
    reload.disabled = false;
  }
  const reload = h("button", { type: "button", class: style.plain, onclick: load }, "Look again");
  document.title = title.textContent;
  load();
  return {
    title,
    element: h(
      "main",
      {},
      h(
        "header",
        { class: "flex flex-wrap items-end justify-between gap-4 pt-6 pb-2" },
        h("div", { class: "min-w-0" }, back, title),
        reload,
      ),
      status,
      part,
    ),
    close: () => (closed = true),
  };
}
