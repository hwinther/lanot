# prometheus_ota

Updates over the network: fetching an image, checking it, and deciding whether to keep it. Over HTTPS on ESP32, ESP32-C6
and ESP32-S31, which most of this page is about; over plain HTTP with a signature on [ESP8266](#esp8266). Part of phase 5 of
[the firmware plan](../../../../docs/cpp-firmware-plan.md).

| File | Content |
|---|---|
| `lanot/lanot_ota.h` | The interface, plain C |
| `src/ota_commands.c` | The commands below |
| `src/update_source.*`, `src/source_store.cpp` | The address: the one stored on the device, or else the one in the image. The second file has NVS |
| `src/update_rules.*` | Which URL can be a source, and which image may be installed |
| `board.hpp` | The record in each image that says which board it is for |
| `src/image_trailer.*` | Checksum and signature, see [FORMAT.md](FORMAT.md) |
| `src/image_check.*` | Whether a new image works |
| `ota_limits.hpp` | Buffer sizes; each can be set with a compile definition |
| `src/update_idf.cpp`, `src/confirm.cpp` | The only files that need ESP-IDF |
| `src/signed_update.*`, `src/http_head.*` | ESP8266: fetching a signed image over HTTP |
| `src/trial.*` | ESP8266: going back to the previous image without the bootloader |
| `src/update_esp8266.*`, `src/crypto_mbedtls2.hpp` | The only files that need ESP8266_RTOS_SDK |

The rest has no platform dependencies and is tested in `src/firmware/test`.

## Updating

```ini
[Ota ota]
prefix = o
url = https://example.com/lanot-nodetest-{target}.ota.bin
```

`{target}` becomes `esp32`, `esp32c6` or `esp32s31`, and `{board}` the [board profile](../../boards/README.md) that the
running image was built with. With more than one board per chip, use both, and one configuration fits all of them:
`https://example.com/lanot-nodetest-{target}-{board}.ota.bin`. The build writes the file as
`build/<target>/lanot-nodetest-<target>.ota.bin`; the other `.bin` files are for USB and are refused. Its
name has no board, so give it one when you publish it. [The hub](../../../hub/README.md#updates-from-the-hub) can be that
server; its addresses are `https://hub.example/firmware/nodetest/{target}/{board}.ota.bin`.

### The address on the device

An image that everyone can download must not have the address of your server in it. So the address can be stored on the device, where it
goes before the one in the configuration and stays through updates and `forget`:

| On the serial console | |
|---|---|
| `ou url=https://hub.example/firmware/nodetest/{target}/{board}.ota.bin` | Stores it. It counts at once. Answers `ok` or what is wrong with it |
| `ou url=none` | Removes it. The one in the image is used again, if there is one |
| `ou` | `stored on the device`, `in the image` or `none` |

- **Other ways to set it:** on the [setup network](../prometheus_net/README.md), the page has the field "Url" with the button
  "Source" on the card of `Ota`, under "Device functions". On any other network it takes a
  [signature](../../../../docs/command-authentication.md):

  ```sh
  python3 src/firmware/tools/send_command.py --key-file <file> <address> ou 'url=https://hub.example/firmware/nodetest/{target}/{board}.ota.bin'
  ```

  A device without a key refuses that, also with `allow_unsigned = true`. The rules are those of `url` above. Over UDP and TCP an address with `&` does not fit, since arguments are not decoded there.
- **The device never tells the address over the network**, signed or not. It is not in `/schema/v2`, and `oe` does not have it. The
  serial console shows it at the start and when it changes. Whoever listens to the network sees it when it is set there, and each
  time an update is fetched over plain HTTP.
- Whoever has the key of an ESP32 **without a public key in its image** can point it to a server of their own and so install any firmware.
  The same goes for someone who reads the password of the setup network from the display. With a
  [public key](#signing) in the image, as always on ESP8266, the address only decides where a signed image is fetched from.
- Not while an update runs. With NVS erased the address is gone too; on the ESP32 chips that includes writing the merged file over USB.

One setting, and not a way to change any option: `url` is the only one that has to be private and different from the others in an image for
everybody. An override of any option would need room for its text, of which an ESP8266 has 35 bytes left, and could turn on `allow_unsigned`
or move a pin.

| Method | Key | Answer |
|---|---|---|
| `start` | `os`, or the command `ota` | `Update started`, or why not |
| `mode` | `om` | `idle`, `connecting`, `downloading`, `verifying`, `restarting` |
| `progress` | `op` | Percent of the download |
| `error` | `oe` | Why the last update was not installed or not kept, or `none` |
| `version` | `ov` | The version the source offered last |
| `has_source` | `oh` | `True` if there is an address, stored or in the image. `False`: an update cannot start. Open to everyone, and never the address |
| `source` | `ou` | See [above](#the-address-on-the-device). Signed, or on the setup network or the console |
| `trial` | `ot` | `True` while the running image is [on trial](#keeping-a-new-image), `False` when it is confirmed or came over USB |

- Starting an update takes no URL. The image comes from the stored address, or the one in the configuration. A redirect by that server is
  followed, but only to another `https://` address.
- Starting an update needs a [signature](../../../../docs/command-authentication.md) with the key of the device, or the serial
  console. No more than one attempt per minute.
- The image has to be for this chip and this device (`lanot-nodetest`), and different from the running one. An older
  version is installed like any other: that is how to undo a bad release.
- It also has to be for the same board profile, or `oe` says `the image is for another board: <its board>, not <this
  board>`. An image that was built before images said so is accepted.
- Chip, device and size are checked before anything is erased. The board is checked after the download, before the slot to
  start from changes: ESP-IDF does not hand out that part of the image earlier. So a wrong one costs a download and the
  image in the other slot, but is never started.
- The slot to start from changes last, after the checksum, the signature and the image itself have been checked. A power
  cut or a broken download before that leaves the device on the image it was running.
- Only over IPv4, like the servers.
- One update at a time, and none while the running image is on trial.
- To follow an update from outside: `version` of the device is the new one and `trial` is `True`, then `trial` is `False` and the
  new image stays. If `version` is the old one and `oe` says that the update was undone, it did not work. Firmware from before
  2026-12-26 has no `trial`, and its schema says so.
- With `die` the servers stop, but an update that is running goes on and ends with a restart, which starts them again.

## Which server is trusted

The certificate of the server is always checked, against the public authorities in the certificate bundle of ESP-IDF, in
the selection called "most common". That covers GitHub and every server with a certificate from Let's Encrypt: ISRG Root X1
and X2 are in it. Its newer Root YE and Root YR are not, but the default chains end at X1.

- There is nothing secret in the image, and nothing to renew: a certificate pinned in the image would lock devices out
  when the server gets a new one.
- What it does not protect against is someone who controls the source itself, such as the GitHub account, or who gets a
  false certificate from one of these authorities. Signatures do, see below.
- Dates are not checked, since the device has no clock. An expired certificate is accepted.
- TLS 1.2 with forward secrecy only. TLS 1.3 comes with the post-quantum key exchange, which needs it.
- For a server with a certificate from your own authority, put its public certificate in a `.pem` file and build with
  `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE=y` and `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH`.

## Signing

Off until there is a key. The private keys belong to the owner of the devices and never come near the build, the files of this
repository or the device. The one that signs releases is in a protected environment on GitHub. The public keys are files in
[`src/firmware/keys`](../../keys/README.md), which also says how to make the pairs, and **every image that is built with it there asks for signatures**. `-DLANOT_OTA_PUBLIC_KEY=<file.pub.pem>` takes another one instead,
and `-DLANOT_OTA_PUBLIC_KEY=OFF` none.

Releases are signed by the workflow `release.yml`, see [`docs/firmware-release.md`](../../../../docs/firmware-release.md). An image from your own build is signed like
this:

```sh
src/firmware/tools/ota_image.py prepare <image>.ota.bin <key>.pub.pem to-sign
openssl dgst -sha256 -sign <private>/<key>.key.pem -out signature to-sign
src/firmware/tools/ota_image.py attach <image>.ota.bin to-sign signature <image>-<board>.ota.bin
src/firmware/tools/ota_image.py verify <image>-<board>.ota.bin <key>.pub.pem
```

What changes for an ESP32, ESP32-C6 or ESP32-S31 once it runs an image with a key:

- It refuses everything that is not signed with the key, with `not signed` or `signed with an unknown key` in `oe`. That includes your own
  unsigned test images and the images from before the key. Those need USB, or a signature.
- An older signed image is still installed.
- Battery nodes begin to ask for updates, which they do not do without a key.
- The first image with a key can still come over the network, since the device does not check signatures before it runs that one. So try it on
  one device within reach of a USB cable, with one more update after it. A wrong key means that only USB can update the device.

To change keys, see [there](../../keys/README.md#changing-keys). If all private keys that a device knows are lost, only USB helps.

## Keeping a new image

An image installed over the network runs on trial. Until it is confirmed, the bootloader goes back to the previous image
at the next reset, whatever the reason for that reset is. An image flashed over USB is not on trial.

### When a new image is confirmed

The servers have to have their ports open, and one of these has to be true:

1. **It is on the network.** The normal case, a few seconds after startup.
2. **There are no credentials, and the setup network is up.** There is nothing to connect to, and the device can be
   reached. This does not count when credentials are stored that this image cannot read: then the image is at fault.
3. **The access point seems to be off.** The image has run for 10 minutes, the setup network has worked, and every
   attempt to connect ended with "no such network". If the network answered even once, with a wrong password or without
   an address for example, this rule is out until the next restart, because the image may be the reason.

Otherwise it stays on trial for as long as it runs and keeps trying to connect. It does not restart by itself.

| Situation | What happens |
|---|---|
| The access point is off for an hour after the update | Confirmed after 10 minutes |
| The power goes within those 10 minutes | Back to the previous image; the update has to be repeated |
| The image crashes before it is confirmed | Back to the previous image |
| The image cannot get onto a network that is there | On trial until the next reset, then back |
| The image cannot read NVS, for want of free pages or because of a newer format | Back at once, without erasing NVS |
| The image cannot find any network because its radio does not receive | Confirmed by rule 3 if the setup network came up. This is the hole in the rule: from outside it looks like an access point that is off. |

After going back, `oe` answers `the last update did not work and was undone`, and `ov` the version it was.

The rule is in `image_check.cpp`. `confirm_when_working()` asks it once a second.

## ESP8266

The commands are the same. What is different, because there is no memory for TLS and no rollback in the bootloader:

| | ESP32, ESP32-C6, ESP32-S31 | ESP8266 |
|---|---|---|
| Source | `https://` only | `http://` only |
| Signature | Off until there is a key | Always. Without a key in the image there are no updates |
| Older version | Installed | Refused, and so is one without an order |
| Another board | Refused after the download | Refused before it |
| An image that does not say its board | Installed, so that going back to one from before 2026-12-25 works | Refused |
| Redirects | To another `https://` address | Refused |
| Servers | Keep running | Stopped while the image is fetched |
| Longest update | 15 minutes | 5 minutes |
| Going back | By the bootloader, at the first restart | By the image itself, at the fourth start |
| Confirmed | At once when the rule above holds | When it has held for a minute |
| Never confirmed | Stays on trial until someone restarts it | Restarts by itself after 15 minutes |

What the owner has to do, what an attacker can do, and the sizes are in the
[README of the project](../../esp8266/README.md#updates-over-the-network).

An update goes like this, in `signed_update.cpp`:

1. Fetch the last 240 bytes of the file, the trailer. From a server that cannot send a part, read all of it and keep
   those. Check the signature, then the name of the device, then the board, then that the version is newer. **Until here
   nothing is written and the servers run**, so starting an update that leads nowhere costs neither flash nor service.
2. Stop the servers and fetch the file, sector by sector into the other slot. The first 16 bytes are kept in memory, so
   the slot has nothing in it that the bootloader would start.
3. Read all of it back from flash: the trailer, with the board in it, has to be the one from step 1, and the signature and
   the hash right.
4. Write the 16 bytes, store that the image is on trial, and make it the one to start next.

Step 4 is last because the bootloader of the SDK starts the other slot by itself when the chosen one is damaged. An image
that was refused must not be there then.
