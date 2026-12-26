# Public keys for updates

Every `*.pub.pem` in this folder goes into every image that is built, on all chips, and the device then only installs updates
that are signed with one of them. Four at most. **There is none yet**, so for now ESP8266 images have no updates over the
network, and the other chips do not check signatures.

Only public keys. They are not secret. The private key stays with the owner: not here, not in GitHub, not in the build.
`.gitignore` lets nothing but `*.pub.pem` in, and the build refuses a file with a private key in it.

## The first key

Once, by the owner. `<private>` is a folder on a machine or token that is backed up. `openssl` asks for a password for the
private key:

```sh
openssl ecparam -name prime256v1 -genkey -noout | openssl ec -aes256 -out <private>/lanot-ota.key.pem
openssl ec -in <private>/lanot-ota.key.pem -pubout -out src/firmware/keys/lanot-ota.pub.pem
src/firmware/tools/ota_image.py public-key src/firmware/keys/lanot-ota.pub.pem
```

Commit `lanot-ota.pub.pem` with a pull request. What changes from then on:

- **ESP8266** gets updates over the network. The image has to have a version from a tag, so a build needs the tags of the
  repository or `-DPROJECT_VER=v1.2.3`.
- **The other chips** refuse what is not signed, see [Signing](../components/prometheus_ota/README.md#signing).
- An image from CI trusts the key too, but CI cannot sign.

If the private key is lost, devices with the key can only be updated over USB. If it is stolen, change keys: whoever has it
can sign for every device that knows it.

## Changing keys

1. Put the new public key beside the old one. Make a release, signed with the old key. Install it on every device.
2. Sign the next release with the new key, without the old file here.

## Your own build

A fork has to put its own key here, or its devices take updates from the owner of this repository. For one build,
`-DLANOT_OTA_PUBLIC_KEY=<file.pub.pem>` uses other keys instead (several separated by semicolons, in quotes), and
`-DLANOT_OTA_PUBLIC_KEY=OFF` none.
