# Releasing the firmware

From a tag to an update that devices install. The C/C++ firmware and MicroPython have releases `v<version>`. The hub has its own,
`hub-v<version>`, see [`src/hub/deploy/README.md`](../src/hub/deploy/README.md#releasing). Those never affect the version of the firmware.

**None of this has run for a real release yet**, and nothing on a device. What has been tried is [below](#what-is-tested).

| Who | What |
|---|---|
| GitHub Actions | Builds all images. Then a job of its own signs them, with a key that it only gets after the owner has approved it, and another one publishes the release |
| The owner | Tags, looks at what was built, and approves. Also has a second key, the **reserve key**, that is not in GitHub |
| The hub | Offers the signed images of the newest published release to the devices |

**The approval publishes the release.** Releases here are immutable: nothing can be added or changed afterwards. If the owner never approves, there is no
release, and nobody is offered anything.

## Once

1. **Set up GitHub, make the two key pairs and commit the public keys**, see [the next section](#setting-up-the-signing). All of it has to be done,
   and the public keys on `main`, before the tag.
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
4. **Give the hub both public keys and the repository**, see [images from GitHub releases](../src/hub/README.md#images-from-github-releases).

## Setting up the signing

Once, by the owner. **In this order:** when a workflow uses an environment that does not exist, GitHub makes one without any protection.

1. **The environment.** On GitHub: Settings, Environments, New environment, with the name `firmware-signing`. In it:
   - Turn on "Required reviewers" and add yourself. Leave "Prevent self-review" **off**, or you cannot approve a tag that you have pushed.
   - Turn **off** "Allow administrators to bypass configured protection rules".
   - "Save protection rules".
   - "Deployment branches and tags": "Selected branches and tags", "Add deployment branch or tag rule", ref type **Tag**, name pattern `v*`.
     No rule for a branch.
2. **Who can make the tags.** Settings, Rules, Rulesets, New ruleset, New tag ruleset:
   - Name `firmware release tags`, enforcement status "Active".
   - Bypass list: "Repository admin", always.
   - Target tags: "Include by pattern", `v*`. The tags of the hub, `hub-v*`, are not among them.
   - Rules: "Restrict creations", "Restrict updates" and "Restrict deletions".
3. **Check it** before there is a key. This has to show `required_reviewers` with you as the only one, `prevent_self_review` `false`,
   and one policy, `v*` for a `tag`:

   ```sh
   gh api repos/hwinther/lanot/environments/firmware-signing
   gh api repos/hwinther/lanot/environments/firmware-signing/deployment-branch-policies
   ```

4. **The two key pairs**, see [`src/firmware/keys`](../src/firmware/keys/README.md#the-first-keys). Commit both public keys with a pull request.
5. **The secret.** The key for CI, which has no password:

   ```sh
   gh secret set FIRMWARE_SIGNING_KEY --env firmware-signing --repo hwinther/lanot < <private>/lanot-ci.key.pem
   gh secret list --env firmware-signing --repo hwinther/lanot
   shred -u <private>/lanot-ci.key.pem
   ```

   It must not be a secret of the repository, since every workflow could read that. The file is not needed any more: GitHub never shows
   the secret again, but the reserve key can do everything that this one can.

## Each release

`v0.3.0` is the first one that can have these images. `v0.2.5` exists, and devices that run a build from after it, such as
`v0.2.5-60-g1234567`, count as newer than it. An ESP8266 only takes a newer version, and `v0.3.0` is newer than all of those.

1. Tag a commit on `main` and push the tag. The images say exactly this version:

   ```sh
   git fetch origin && git tag v0.3.0 origin/main && git push origin v0.3.0
   ```

2. Wait until the workflow "Release" has built everything and its job `sign` waits for approval.
3. **Look before you approve.** It is the last chance:
   - The run is for the tag that you have pushed, and you know what was merged since the last release.
   - Try one image: download the artifact `assets` of the run and write a `.full.bin` to a board over USB.

     ```sh
     gh run download <run> --repo hwinther/lanot --name assets --dir <folder>
     ```

4. **Approve:** in the run, "Review deployments", `firmware-signing`, "Approve and deploy". GitHub gives up after 30 days.
5. The job `sign` signs each image and checks it with the public keys in `src/firmware/keys`. If one is wrong, or the secret belongs to none of those
   keys, it fails and nothing is published. Correct the secret and use "Re-run failed jobs". Then the job `release` publishes
   the images. It refuses if there is a release or a draft for the tag already.
6. The hub looks every 6 hours, see [`interval`](../src/hub/README.md#images-from-github-releases), and soon after a restart. Start the update on the page, or with `ota` signed.

**To drop a version,** reject it, and tag a higher one. A tag that is used again for another commit gives two images with one version.
**After publishing,** a bad release is replaced by a higher version. The hub and the ESP8266 never go back.

## With the reserve key

For when GitHub must not sign, because [its key has leaked](#when-the-key-in-github-has-leaked), or cannot. The workflow only builds, and the owner signs
on their own machine, with `gh` logged in, `openssl` installed and a checkout that is up to date with `main`.

1. Tag as for each release. When the job `sign` waits, **reject it**. The run then counts as failed, but its images are there.
2. Make a draft of the release from them, sign, check and publish:

   ```sh
   src/firmware/tools/release.py draft v0.3.0
   src/firmware/tools/release.py sign v0.3.0 --key <private>/lanot-reserve.key.pem --public-key src/firmware/keys/lanot-reserve.pub.pem
   src/firmware/tools/release.py publish v0.3.0 --check
   src/firmware/tools/release.py publish v0.3.0
   ```

`sign` checks that the tag is on `main`, and that each image in the draft is the one from the workflow run, for the right device, chip, board and version,
with a public key from `src/firmware/keys` in it. It asks for the password once, has `openssl` sign, uploads the signed images and removes the unsigned ones. If
it is cut off, run it again. `publish` downloads the draft again, and **refuses if a signed image is missing, not signed with a key in `src/firmware/keys`, or not
what the workflow has built**, or if there is any other file. It asks for the version before it publishes.

Do it within 90 days of the build. GitHub deletes the files of the run after that. To drop the version, delete the draft and tag a higher one.

## When the key in GitHub has leaked

Whoever has it can sign for every device that knows its public key. Such a device has to get an image without that key, and the reserve key signs it.

1. Take the key out of GitHub, and look at how it got out:

   ```sh
   gh secret delete FIRMWARE_SIGNING_KEY --env firmware-signing --repo hwinther/lanot
   ```

2. Take the old public key out of `publicKeys` of the hub, and keep the reserve key there. The hub then offers nothing that was signed with the old one.
3. With a pull request, delete `src/firmware/keys/lanot-ci.pub.pem`. Make a new pair for CI, and commit its public key as `lanot-ci-2.pub.pem`. The reserve
   key stays.
4. Tag a higher version and publish it [with the reserve key](#with-the-reserve-key). The devices accept it, since they know that key.
5. **Install it on every device.** Until then a device still trusts the leaked key. One that cannot be reached needs USB.
6. Then set the new key as the secret, as in step 5 of [the setup](#setting-up-the-signing), and add its public key to the hub. Later releases are approved as before.

If the reserve key is lost or stolen, it is the other way round: a release signed in GitHub that has a new reserve key in place of the old one.

## What is in a release

| File | For |
|---|---|
| `lanot-<device>-<chip>-<board>.ota.bin` | Updates over the network. Signed |
| `lanot-<device>-<chip>-<board>.full.bin` | USB, at offset 0. Not signed: whoever has the device in hand can flash anything |
| `lanot-<device>-<chip>-<board>.unsigned.bin` | **Not in a release**, only in the artifact `assets` of the run, and in a draft until it is signed. It is the `.ota.bin` without the signature, and no device with a key takes it |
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

- **The GitHub account of the owner is the root of trust.** Whoever controls it can approve a release, change the environment, the workflow and `main`, and so
  sign for every device. Before, that took the private key on the machine of the owner as well. The same goes for a token of the account that may approve
  deployments or change settings, also one that `gh` keeps on a computer. So: a passkey or a security key for the account, and few tokens, with few rights.
- **The signature means that the workflow built it from a commit on `main`, and that somebody with that account approved it.** Someone who can change `main` or the workflow
  without being noticed gets their code signed. Look at what was merged before you approve.
- The job with the key is small on purpose: `release.py` and `openssl`, the actions from GitHub for the checkout and the artifacts, no builds, and no right to
  change a release. But it runs `release.py` from the tag. That is code from the repository, so a change to it or to `release.yml` deserves a careful review.
- GitHub cannot take the key back from a job that has read it. If one that should not have run was approved, treat the key as leaked.
- The reserve key does not depend on GitHub, as long as it is never there. It is the way back, also when the account is lost: devices take what it has signed from any server.
- On the way with the reserve key, `release.py` compares the draft with the checksums of the workflow run, since everyone who may write to the repository can change a
  draft. Run it from your own checkout, since the public keys it trusts are the ones there.

## What is tested

- `src/firmware/test/release_test.py`, in CI, with throwaway keys: signing in a folder as the job `sign` does, the whole way with the reserve key with a stand-in for `gh`,
  and that both refuse what is missing, changed or wrongly signed.
- A test of the hub with a release that has exactly these files.
- **The workflow without publishing:** Actions, "Release", "Run workflow", on `main`. It builds everything, and keeps the result as the artifact
  `assets` of the run. It does not ask for approval, signs nothing and touches no release.
- **Only a real tag shows** that the environment asks for approval and gives the key, that the jobs `sign` and `release` work on GitHub, that `release.py draft` finds
  the files of a rejected run, and what the hub does with a real release.
