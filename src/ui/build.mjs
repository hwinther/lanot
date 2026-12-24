// Builds dist/index.html, one file with everything in it, and dist/index.html.gz, the same for the firmware.
// One file means one request, and a device has places for only three HTTP clients.
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { gzipSync } from "node:zlib";
import { build } from "esbuild";

const GZIP_BUDGET = 16 * 1024; // of an OTA slot of 1536 KiB

const root = import.meta.dirname;
const temp = mkdtempSync(join(tmpdir(), "lanot-ui-"));
const css = (() => {
  const out = join(temp, "app.css");
  const cli = join(root, "node_modules/@tailwindcss/cli/dist/index.mjs");
  execFileSync(process.execPath, [cli, "-i", join(root, "src/app.css"), "-o", out, "--minify"], { stdio: "inherit" });
  return readFileSync(out, "utf8").trim();
})();
rmSync(temp, { recursive: true });

const bundle = await build({
  entryPoints: [join(root, "src/main.js")],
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
mkdirSync(join(root, "dist"), { recursive: true });
writeFileSync(join(root, "dist/index.html"), html);
writeFileSync(join(root, "dist/index.html.gz"), gz);
console.log(
  `script ${js.length}, styles ${css.length}, page ${html.length} bytes; gzipped ${gz.length} of ${GZIP_BUDGET}`,
);
if (gz.length > GZIP_BUDGET) {
  console.error("The page is over its budget.");
  process.exit(1);
}
