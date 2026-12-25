// Signed commands, see docs/command-authentication.md, and the device keys that this browser keeps.
//
// An own HMAC-SHA-256, because browsers only have crypto.subtle on https:// and localhost, and devices speak plain HTTP.

// The first 32 bits of the fractional parts of the square or cube roots of the first primes, as FIPS 180 defines them
const fraction = (x) => ((x % 1) * 2 ** 32) | 0;
const START = [];
const ROUND = [];
for (let n = 2; ROUND.length < 64; ++n) {
  let prime = true;
  for (let i = 2; i * i <= n; ++i) prime &&= n % i > 0;
  if (!prime) continue;
  if (START.length < 8) START.push(fraction(n ** 0.5));
  ROUND.push(fraction(Math.cbrt(n)));
}

const turn = (x, n) => (x >>> n) | (x << (32 - n));

export function sha256(bytes) {
  const size = bytes.length;
  const view = new DataView(new ArrayBuffer(((size + 72) >> 6) << 6));
  bytes.forEach((byte, i) => view.setUint8(i, byte));
  view.setUint8(size, 128);
  view.setUint32(view.byteLength - 4, size * 8);
  const state = [...START];
  const w = [];
  for (let block = 0; block < view.byteLength; block += 64) {
    let [a, b, c, d, e, f, g, h] = state;
    for (let i = 0; i < 64; ++i) {
      if (i < 16) w[i] = view.getInt32(block + i * 4);
      else {
        const x = w[i - 15];
        const y = w[i - 2];
        w[i] =
          (w[i - 16] +
            w[i - 7] +
            (turn(x, 7) ^ turn(x, 18) ^ (x >>> 3)) +
            (turn(y, 17) ^ turn(y, 19) ^ (y >>> 10))) |
          0;
      }
      const one = h + (turn(e, 6) ^ turn(e, 11) ^ turn(e, 25)) + ((e & f) ^ (~e & g)) + ROUND[i] + w[i];
      const two = (turn(a, 2) ^ turn(a, 13) ^ turn(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      [a, b, c, d, e, f, g, h] = [(one + two) | 0, a, b, c, (d + one) | 0, e, f, g];
    }
    [a, b, c, d, e, f, g, h].forEach((x, i) => (state[i] = (state[i] + x) | 0));
  }
  state.forEach((x, i) => view.setInt32(i * 4, x));
  return new Uint8Array(view.buffer, 0, 32);
}

// `key` has at most 64 bytes.
export function hmac(key, message) {
  const pad = (byte) => Uint8Array.from({ length: 64 }, (_, i) => key[i] ^ byte);
  return sha256([...pad(0x5c), ...sha256([...pad(0x36), ...message])]);
}

const toHex = (bytes) => Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");
export const isKey = (text) => /^[\da-f]{64}$/i.test(text);

// The arguments with `_n` and `_mac`. `key` is hexadecimal, `args` an object with strings.
export function sign(key, device, command, args, number) {
  const all = { ...args, _n: String(number) };
  // Names are ASCII, so this is the order of their bytes
  const parts = ["lanot1", device, command, ...Object.keys(all).sort().flatMap((name) => [name, all[name]])];
  const encoder = new TextEncoder();
  const message = parts.flatMap((part) => {
    const bytes = encoder.encode(part);
    return [...encoder.encode(`${bytes.length}:`), ...bytes, 44];
  });
  const bytes = key.match(/../g).map((pair) => parseInt(pair, 16));
  return { ...all, _mac: toHex(hmac(bytes, message)) };
}

// Private windows and settings can make localStorage throw. The key is then there until the page is closed.
const kept = new Map();
export function keyOf(device) {
  try {
    return localStorage.getItem(`key ${device}`) ?? kept.get(device);
  } catch {
    return kept.get(device);
  }
}
export function keepKey(device, key) {
  kept.set(device, key);
  try {
    if (key) localStorage.setItem(`key ${device}`, key);
    else localStorage.removeItem(`key ${device}`);
  } catch {
    // Only until the page is closed
  }
}
