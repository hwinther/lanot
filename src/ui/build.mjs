// Builds two pages, each one file with everything in it: dist/index.html, which a device serves, with dist/index.html.gz,
// the same for the firmware, and dist/hub.html, which also has the list of a hub.
// One file means one request, and a device has places for only three HTTP clients.
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { gzipSync } from "node:zlib";
import { build } from "esbuild";

const PAGES = [
  // In an OTA slot of 1536 KiB
  { name: "index.html", script: "device-main.js", styles: "device.css", budget: 16 * 1024, keepGzipped: true },
  // In a container image, so this only finds what got in by accident
  { name: "hub.html", script: "hub-main.js", styles: "app.css", budget: 24 * 1024 },
];

const root = import.meta.dirname;
mkdirSync(join(root, "dist"), { recursive: true });
for (const page of PAGES) await buildPage(page);

function buildStyles(name) {
  const temp = mkdtempSync(join(tmpdir(), "lanot-ui-"));
  const out = join(temp, "out.css");
  const cli = join(root, "node_modules/@tailwindcss/cli/dist/index.mjs");
  execFileSync(process.execPath, [cli, "-i", join(root, "src", name), "-o", out, "--minify"], { stdio: "inherit" });
  const css = readFileSync(out, "utf8").trim();
  rmSync(temp, { recursive: true });
  return css;
}

async function buildPage({ name, script, styles, budget, keepGzipped }) {
  const css = buildStyles(styles);
  const bundle = await build({
    entryPoints: [join(root, "src", script)],
    bundle: true,
    format: "esm",
    target: "es2022",
    minify: true,
    write: false,
  });
  const js = bundle.outputFiles[0].text.trim();
  if (/<\/(script|style)|<!--/i.test(js + css)) throw new Error("The script or the styles would end their own element");

  // Only this script and these styles, and connections only to where the page came from.
  const hash = (text) => `'sha256-${createHash("sha256").update(text).digest("base64")}'`;
  const csp = [
    "default-src 'none'",
    `script-src ${hash(js)}`,
    `style-src ${hash(css)}`,
    "connect-src 'self'",
    "img-src 'self'",
    "base-uri 'none'",
    "form-action 'none'",
  ].join("; ");

  const parts = {
    "<!-- csp -->": `<meta http-equiv="Content-Security-Policy" content="${csp}">`,
    "<!-- styles -->": `<style>${css}</style>`,
    "<!-- script -->": `<script type="module">${js}</script>`,
  };
  let html = readFileSync(join(root, "src/index.html"), "utf8").replace(/\n\s*/g, "\n");
  for (const [marker, text] of Object.entries(parts)) {
    if (!html.includes(marker)) throw new Error(`src/index.html has no ${marker}`);
    html = html.replace(marker, () => text);
  }

  const gz = gzipSync(html, { level: 9 });
  writeFileSync(join(root, "dist", name), html);
  if (keepGzipped) writeFileSync(join(root, "dist", `${name}.gz`), gz);
  console.log(
    `${name}: script ${js.length}, styles ${css.length}, page ${html.length} bytes; gzipped ${gz.length} of ${budget}`,
  );
  if (gz.length > budget) {
    console.error(`${name} is over its budget.`);
    process.exitCode = 1;
  }
}
