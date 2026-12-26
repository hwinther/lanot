// Gives a device in setup mode the name and password of a network, and follows it until it is there. No DOM in here.

import { buildModel } from "./model.js";

const POLL_MS = 1000;
// Short: when the device changes to the channel of the new network, a phone may lose the setup network for a moment, and
// that network closes 10 seconds after the device has connected.
const TIMEOUT_MS = 2500;
const SILENT_AFTER = 3; // requests without an answer

const SCAN_POLLS = 12; // a scan takes about 3 seconds, and the device gives up after 10
const SETUP_ONLY = "Only available in setup mode"; // could be taken for the name of a network

const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const bytes = (text) => new TextEncoder().encode(text).length;

// Why the firmware would refuse these, or null.
export function credentialsProblem(ssid, password) {
  if (ssid === "") return "Enter the name of the network.";
  if (bytes(ssid) > 32) return "The name of a network has at most 32 characters, fewer with special ones.";
  const length = bytes(password);
  if (length > 0 && length < 8) return "A WiFi password has at least 8 characters.";
  if (length > 64 || (length === 64 && !/^[0-9a-f]+$/i.test(password))) {
    return "A WiFi password has at most 63 characters.";
  }
  return null;
}

// The addresses that the setup page needs, and the name of the device as `own`, or null when it is not in setup mode.
export async function findSetup(device) {
  try {
    const { wifi, own } = buildModel(await device.schema());
    return wifi && (await device.call(wifi.setup_open)) === true ? { ...wifi, own } : null;
  } catch {
    return null; // the page of the device tells what is wrong, and tries again
  }
}

// The names of the networks in range, the strongest first, or null when there is no answer to that. Without `again`, what
// the last scan found is good enough. The setup network may be gone for a moment during a scan, so silence is not an error
// until it has lasted. stopped() ends it early, also with null.
export async function findNetworks(device, wifi, { again = false, stopped = () => false, delay = pause } = {}) {
  const ask = (name) => device.call(wifi[name], {}, { urgent: true, timeout: TIMEOUT_MS });
  // null: not finished. No name has a tab in it.
  const result = async () => {
    const answer = await ask("networks");
    if (answer === SETUP_ONLY) throw new Error(answer);
    return answer === null ? null : String(answer).split("\t").filter(Boolean);
  };
  try {
    const known = again ? null : await result();
    if (known?.length > 0) return known;
    if (stopped()) return null;
    if ((await ask("scan")) !== "ok") return null;
  } catch (error) {
    if (error.kind !== "offline") return null;
    // Only the answer may be lost
  }
  for (let i = 0; i < SCAN_POLLS; ++i) {
    await delay(POLL_MS);
    if (stopped()) return null;
    try {
      const names = await result();
      if (names !== null) return names;
    } catch (error) {
      if (error.kind !== "offline") return null;
    }
  }
  return null;
}

// Sends the credentials once, and asks how it goes until there is a result:
//   { state: "connected", ssid, address }  address is "" if the device did not say
//   { state: "failed", error }             as the command `error` has it; "none" if the device did not get the request
//   { state: "refused", message }
// Meanwhile tell({ silent, error }) reports: whether the device has stopped answering, and why the last attempt failed.
// It goes on while the device is silent, because the phone may come back. Returns null after stopped() is true.
export async function joinNetwork(device, wifi, { ssid, password }, { tell, stopped = () => false, delay = pause }) {
  const ask = (name) => device.call(wifi[name], {}, { urgent: true, timeout: TIMEOUT_MS });
  try {
    const answer = await device.call(wifi.connect, password === "" ? { ssid } : { ssid, password }, { urgent: true });
    if (!String(answer).startsWith("Connecting to ")) return { state: "refused", message: String(answer) };
  } catch (error) {
    if (error.kind !== "offline") return { state: "refused", message: error.message };
    // Only the answer may be lost. The questions below find out.
  } finally {
    globalThis.performance?.clearResourceTimings?.(); // the browser lists addresses there, with the password in it
  }

  let unanswered = 0;
  let network = null; // once it has connected
  while (true) {
    await delay(POLL_MS);
    if (stopped()) return null;
    try {
      const mode = await ask("mode");
      if (mode === "connected") {
        network = await ask("ssid");
        return { state: "connected", ssid: network, address: await ask("ip") };
      }
      const error = await ask("error");
      if (mode !== "connecting") return { state: "failed", error };
      unanswered = 0;
      tell({ silent: false, error });
    } catch {
      if (network !== null) return { state: "connected", ssid: network, address: "" };
      unanswered += 1;
      if (unanswered >= SILENT_AFTER) tell({ silent: true, error: "none" });
    }
  }
}
