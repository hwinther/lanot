# Releasing the firmware

From a tag to an update that devices install. The C/C++ firmware and MicroPython have releases `v<version>`. The hub has its own,
`hub-v<version>`, see [`src/hub/deploy/README.md`](../src/hub/deploy/README.md#releasing). Those never affect the version of the firmware.

**None of this has run for a real release yet**, and nothing on a device. The program for the owner is tested against a stand-in for
GitHub, see [below](#what-is-tested).

| Who | What |
|---|---|
| GitHub Actions | Builds all images, without signatures, and makes a **draft** of the release. It has no private key |
| The owner | Checks and signs the images on their own machine, puts them in the draft and publishes it |
| The hub | Offers the signed images of the newest published release to the devices |

Releases here are immutable: nothing can be added after publishing. That is why the signature goes in while it is a draft. **If the owner
never signs, it stays a draft, and nobody is offered anything.**

## Once

1. **Make the key pair and commit the public key**, see [`src/firmware/keys`](../src/firmware/keys/README.md#the-first-key). It has to be on `main`
   before the tag.
2. **Flash each device over USB with an image that has the key.** That is `<name>.full.bin` of a release, at offset 0:

   ```sh
   esptool --chip <chip> --port <port> write-flash 0x0 lanot-nodetest-<chip>-<board>.full.bin
   ```

   On the ESP32 chips this erases the WiFi credentials, the device key and the update address. An ESP8266 keeps them, and it needs USB for
   this in any case. The other chips can
   also get the first image with a key over the network, if they have an address already: they do not check signatures before
   they run it.
3. **Tell each device where updates come from**, on its serial console, or in
   [another way](../src/firmware/components/prometheus_ota/README.md#the-address-on-the-device). Do not commit the real name:

   ```
   ou url=https://hub.example/firmware/nodetest/{target}/{board}.ota.bin
   ```

   `http://` for ESP8266, and `bridge` in place of `nodetest` for a bridge. A battery node has it in
   [its configuration](battery-node.md#preparing-a-node).
4. **Give the hub the public key and the repository**, see [images from GitHub releases](../src/hub/README.md#images-from-github-releases).

## Each release

`v0.3.0` is the first one that can have these images. `v0.2.5` exists, and devices that run a build from after it, such as
`v0.2.5-60-g1234567`, count as newer than it. An ESP8266 only takes a newer version, and `v0.3.0` is newer than all of those.

1. Tag a commit on `main` and push the tag. The images say exactly this version:

   ```sh
   git fetch origin && git tag v0.3.0 origin/main && git push origin v0.3.0
   ```

2. Wait for the workflow "Release". It makes the draft, with this list at the top of its notes.
3. Sign. `gh` has to be logged in, and `openssl` installed. The checkout has to be up to date with `main`:

   ```sh
   src/firmware/tools/release.py sign v0.3.0 --key <private>/lanot-ota.key.pem
   ```

   It checks that the tag is on `main`, and that each image in the draft is the one from the workflow run, for the right
   device, chip, board and version, with the public key in it. Then it asks for the password once, has `openssl` sign, uploads the signed
   images and removes the unsigned ones from the draft. If it is cut off, run it again.
4. Try it: a `.full.bin` over USB, or a signed image on one device within reach, from `directory` of the hub or any web server.
5. Publish. `--check` does everything but that:

   ```sh
   src/firmware/tools/release.py publish v0.3.0 --check
   src/firmware/tools/release.py publish v0.3.0
   ```

   It downloads the draft again, and **refuses if a signed image is missing, not signed with a key in `src/firmware/keys`, or not
   what the workflow has built**, or if there is any other file. It takes the list out of the notes and asks for the version before it publishes.
6. The hub looks every 6 hours, see [`interval`](../src/hub/README.md#images-from-github-releases), and soon after a restart. Start the update on the page, or with `ota` signed.

**To drop a version,** delete the draft and tag a higher one. A tag that is used again for another commit gives two images with one version.
**After publishing,** a bad release is replaced by a higher version. The hub and the ESP8266 never go back.

Sign within 90 days of the build. GitHub deletes the checksums of the run after that, and `release.py` does not go on without them.

## What is in a release

| File | For |
|---|---|
| `lanot-<device>-<chip>-<board>.ota.bin` | Updates over the network. Signed by the owner |
| `lanot-<device>-<chip>-<board>.full.bin` | USB, at offset 0. Not signed: whoever has the device in hand can flash anything |
| `lanot-<device>-<chip>-<board>.unsigned.bin` | Only in the draft. The hub does not look at files with this name |
| `SHA256SUMS` | All of them |
| Others | MicroPython, as before |

| Device | Chip and board |
|---|---|
| `nodetest` | `esp32` `nodemcu-32s`, `esp32c6` `esp32-c6-devkitc-1`, `esp32s31` `esp32-s31-coreboard`, `esp8266` `nodemcu-esp12e`, `lolin-d1-mini` and `lanot-pcb-rev-c` |
| `bridge` | `esp32` `nodemcu-32s`, `esp32c6` `esp32-c6-devkitc-1`, `esp32s31` `esp32-s31-coreboard` |
| `room-sensor` | `esp32c6` `xiao-esp32c6` and `room-sensor-01a`, with the example configuration. It uses [the one on the node](battery-node.md#preparing-a-node) |

The list is `IMAGES` in [`release.py`](../src/firmware/tools/release.py). For another board, add it there.

A tag with something behind the version, such as `v0.2.4-mpy1.20-fix`, is for MicroPython only. It has no such images and is published at once.

## The hub, or files by hand

- **From GitHub:** the hub takes every signed `.ota.bin` of the newest published release by itself, and never one from a draft.
- **By hand:** `lanot-hub -add-firmware < <file>` puts one image in its `directory`. That goes before the release for the same board. It is the
  way for your own builds, and to try an image before publishing.
- **Without a hub** the chips with TLS can fetch from GitHub directly, once a release is published. Not tried:
  `ou url=https://github.com/hwinther/lanot/releases/latest/download/lanot-nodetest-{target}-{board}.ota.bin`. An ESP8266 cannot, as it has no TLS.

## What to trust

- **The signature means that the owner has signed what the workflow built from a commit on `main`.** It does not mean that the owner has built it. Someone
  who can change `main` or the workflow without being noticed gets their code signed. Look at what was merged before signing.
- `release.py` compares the draft with the checksums of the workflow run, since everyone who may write to the repository can change a draft.
- Run `release.py` from your own checkout, since the public keys it trusts are the ones there.
- A key in GitHub Actions would save the steps by hand. But then everyone who can run a workflow with access to it, and every action in that job, can sign
  for every device. That is why it is not done.

## What is tested

- `src/firmware/test/release_test.py`, in CI: the whole way with throwaway keys and a stand-in for `gh`, and that it refuses what is missing, changed or wrongly signed.
- A test of the hub with a release that has exactly these files.
- **The workflow without publishing:** Actions, "Release", "Run workflow", on `main`. It builds everything, and keeps the result as the artifact
  `assets` of the run. It makes no draft and touches no release.
- **Only a real tag shows** that the draft is made, that `gh` finds a draft by its tag, and what the hub does with a real release.
