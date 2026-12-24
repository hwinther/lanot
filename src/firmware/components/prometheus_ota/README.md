# prometheus_ota

Updates over the network: fetching an image over HTTPS, checking it, and deciding whether to keep it. Part of phase 5 of
[the firmware plan](../../../../docs/cpp-firmware-plan.md).

| File | Content |
|---|---|
| `lanot/lanot_ota.h` | The interface, plain C |
| `src/ota_commands.c` | The commands below |
| `src/update_rules.*` | Which URL can be a source, and which image may be installed |
| `src/image_trailer.*` | Checksum and signature, see [FORMAT.md](FORMAT.md) |
| `src/image_check.*` | Whether a new image works |
| `ota_limits.hpp` | Buffer sizes; each can be set with a compile definition |
| `src/update_idf.cpp`, `src/confirm.cpp` | The only files that need ESP-IDF |

The rest has no platform dependencies and does not assume a certificate bundle or a bootloader that goes back by itself,
so a port to a chip without them replaces the last two files. Everything but those is tested in `src/firmware/test`.

## Updating

```ini
[Ota ota]
prefix = o
url = https://example.com/lanot-nodetest-{target}.ota.bin
```

`{target}` becomes `esp32`, `esp32c6` or `esp32s31`. The build writes the file as
`build/<target>/lanot-nodetest-<target>.ota.bin`; the other `.bin` files are for USB and are refused.

| Method | Key | Answer |
|---|---|---|
| `start` | `os`, or the command `ota` | `Update started`, or why not |
| `mode` | `om` | `idle`, `connecting`, `downloading`, `verifying`, `restarting` |
| `progress` | `op` | Percent of the download |
| `error` | `oe` | Why the last update was not installed or not kept, or `none` |
| `version` | `ov` | The version the source offered last |

- No command takes a URL. Only the configuration decides where an image comes from. A redirect by that server is
  followed, but only to another `https://` address.
- Commands are not authenticated, so anyone on the network can start an update. They get the image that you published,
  and no more than one attempt per minute.
- The image has to be for this chip and this device (`lanot-nodetest`), and different from the running one. An older
  version is installed like any other: that is how to undo a bad release. The board profile is part of the image, so a
  device built with `-DLANOT_BOARD` needs a source of its own.
- Chip, device and size are checked before anything is erased.
- The slot to start from changes last, after the checksum, the signature and the image itself have been checked. A power
  cut or a broken download before that leaves the device on the image it was running.
- Only over IPv4, like the servers.
- One update at a time, and none while the running image is on trial.
- With `die` the servers stop, but an update that is running goes on and ends with a restart, which starts them again.

## Which server is trusted

The certificate of the server is always checked, against the public authorities in the certificate bundle of ESP-IDF, in
the selection called "most common". That covers GitHub and every server with a certificate from Let's Encrypt.

- There is nothing secret in the image, and nothing to renew: a certificate pinned in the image would lock devices out
  when the server gets a new one.
- What it does not protect against is someone who controls the source itself, such as the GitHub account, or who gets a
  false certificate from one of these authorities. Signatures do, see below.
- Dates are not checked, since the device has no clock. An expired certificate is accepted.
- TLS 1.2 with forward secrecy only. TLS 1.3 comes with the post-quantum key exchange, which needs it.
- For a server with a certificate from your own authority, put its public certificate in a `.pem` file and build with
  `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE=y` and `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH`.

## Signing

Off until there is a key. The private key belongs to the owner of the devices and never comes near the build, this
repository or the device. Commands for the owner, with `<private>` on a machine or token that is backed up:

```sh
# Once
openssl ecparam -name prime256v1 -genkey -noout | openssl ec -aes256 -out <private>/lanot-ota.key.pem
openssl ec -in <private>/lanot-ota.key.pem -pubout -out lanot-ota.pub.pem
src/firmware/tools/ota_image.py public-key lanot-ota.pub.pem

# Every release
src/firmware/tools/ota_image.py prepare <image>.ota.bin lanot-ota.pub.pem to-sign
openssl dgst -sha256 -sign <private>/lanot-ota.key.pem -out signature to-sign
src/firmware/tools/ota_image.py attach <image>.ota.bin to-sign signature <image>-signed.ota.bin
```

1. Sign releases. Devices without a key ignore the signature.
2. Put the line that `public-key` prints in `sdkconfig.defaults` as `CONFIG_LANOT_OTA_PUBLIC_KEYS="..."`, and publish that
   image. From then on a device that runs it refuses everything that is not signed with the key.
3. Try step 2 on one device within reach of a USB cable, with one more update after it. A wrong key means that only USB
   can update the device.

To change keys, publish an image with both, separated by a comma and signed with the old one, and sign with the new one
when every device runs it. If the private key is lost, only USB helps.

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
