# Public keys for updates

Every `*.pub.pem` in this folder goes into every image that is built, on all chips, and the device then only installs updates
that are signed with one of them. Four at most. **There is none yet**, so for now ESP8266 images have no updates over the
network, and the other chips do not check signatures.

Only public keys. They are not secret. There should be two:

| File | The private key |
|---|---|
| `lanot-ci.pub.pem` | A secret of the environment `firmware-signing` on GitHub. The workflow signs releases with it, after the owner has approved |
| `lanot-reserve.pub.pem` | Only with the owner, with a password: not here, not in GitHub, not in the build. For the day when the other one has leaked or is lost |

With only one of them on the devices, losing it means USB for every device.
`.gitignore` lets nothing but `*.pub.pem` in, and the build refuses a file with a private key in it.

## The first keys

Once, by the owner, after [the environment is set up](../../../docs/firmware-release.md#setting-up-the-signing). `<private>` is a folder on a machine or
token that is backed up. The reserve key gets a password, which `openssl` asks for. The one for CI cannot have one:

```sh
umask 077
openssl ecparam -name prime256v1 -genkey -noout | openssl ec -aes256 -out <private>/lanot-reserve.key.pem
openssl ec -in <private>/lanot-reserve.key.pem -pubout -out src/firmware/keys/lanot-reserve.pub.pem
openssl ecparam -name prime256v1 -genkey -noout -out <private>/lanot-ci.key.pem
openssl ec -in <private>/lanot-ci.key.pem -pubout -out src/firmware/keys/lanot-ci.pub.pem
chmod 644 src/firmware/keys/*.pub.pem
src/firmware/tools/ota_image.py public-key src/firmware/keys/lanot-reserve.pub.pem
src/firmware/tools/ota_image.py public-key src/firmware/keys/lanot-ci.pub.pem
```

The last two lines print what the hub needs in `publicKeys`. Commit both `.pub.pem` files with a pull request, and
[give GitHub the private key for CI](../../../docs/firmware-release.md#setting-up-the-signing). What changes from then on:

- **ESP8266** gets updates over the network. The image has to have a version from a tag, so a build needs the tags of the
  repository or `-DPROJECT_VER=v1.2.3`.
- **The other chips** refuse what is not signed, see [Signing](../components/prometheus_ota/README.md#signing).
- An image from any other workflow trusts the keys too, but only the job `sign` of a release can sign.

If both private keys are lost, devices can only be updated over USB. If one is stolen, change it: whoever has it can sign for every
device that knows it.

## Changing keys

- **The one in GitHub has leaked:** [a release signed with the reserve key](../../../docs/firmware-release.md#when-the-key-in-github-has-leaked) that does not have it any more.
- **To replace one in peace:** put the new public key in place of the old one here. Make a release signed with the *other* key, which the devices
  know already, and install it on every device. Then begin to use the new one.

## Your own build

A fork has to put its own key here, or its devices take updates from the owner of this repository. For one build,
`-DLANOT_OTA_PUBLIC_KEY=<file.pub.pem>` uses other keys instead (several separated by semicolons, in quotes), and
`-DLANOT_OTA_PUBLIC_KEY=OFF` none.
