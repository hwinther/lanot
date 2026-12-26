# src/hub/deploy/

Workload manifests for lanot-hub. For every release of the hub, the `manifests` job in `.github/workflows/container.yml`
runs the `manifests` action from hwinther/reusable-workflows, which:

1. renders this directory, with the image pinned to `tag@digest`;
2. validates the output with kubeconform;
3. pushes it as an OCI artifact to `ghcr.io/hwinther/lanot/manifests:<version>`;
4. signs it with cosign (keyless).

On pull requests, `manifest-diff.yml` validates it too, and posts the rendered diff against the base branch as a comment.
Don't commit rendered output.

The other app repos have this in `deploy/` at the root. Here that folder is taken: it has the MicroPython clients and
binaries, and the release of the firmware writes to it.

The cluster repo (hwinther/proxmox) consumes the artifact through a Flux `OCIRepository` and `Kustomization`. It provides
everything that isn't in here:

- the namespace (via `targetNamespace`) and the network policies;
- the Secret with the configuration;
- the variable values below (via `postBuild.substitute`).

## Releasing

This repository has two series of tags:

| Tag | Releases | Workflow |
|---|---|---|
| `hub-v<version>` | The hub: the image `ghcr.io/hwinther/lanot/hub:<version>`, the manifests, and a GitHub Release | `container.yml`, which ends with `hub-release.yml` |
| `v<version>` | The firmware, with a GitHub Release | `release.yml` |

They have nothing to do with each other: a new version of the hub is not a new version of the firmware, nor the other way
round. The version in the firmware comes from the `v` tags only.

Tag a commit on main where the checks have passed, with the next version, which has to be three numbers:

```bash
git fetch origin
git tag hub-v<version> origin/main
git push origin hub-v<version>
```

When the image and the manifests are published, `hub-release.yml` creates the GitHub Release "Hub `<version>`". It has the digests
of both, how to verify the signatures, and the pull requests that changed `src/hub` or `src/ui` since the previous `hub-v` tag
([`release-notes.sh`](release-notes.sh)). It is never marked as the latest release: that is always one of the firmware.

If only the last step fails, run the failed job again. For a tag that is published but has no release, or to write the text anew:

```bash
gh workflow run hub-release.yml --ref main -f tag=hub-v<version>
```

This publishes nothing. It takes the digests that the version has in the registry now, and **replaces the text of a release that is
there**, with anything that was added to it by hand.

## Contract

### Variables

CI fails if the rendered output contains a variable without a default that isn't listed here.
Flux would otherwise substitute an empty string.

| Variable | Default | Used for |
|---|---|---|
| `APP_HOST` | (required) | HTTPRoute hostname, homepage links, and the name that the hub answers to (`LANOT_HUB_ALLOWED_HOSTS`), e.g. `hub.example`. The hub does not start if it is empty. |
| `GATEWAY_NAME` | `traefik` | Gateway the HTTPRoute attaches to |
| `GATEWAY_NAMESPACE` | `traefik` | Namespace of that Gateway |
| `GATEWAY_LISTENER` | `web` | Gateway listener (`sectionName`) |

### Secrets

In the target namespace:

- `lanot-hub-config` with the key `config.json`, mounted at `/etc/lanot-hub/config.json`. It is
  [the configuration of the hub](../README.md#configuration).

It has no passwords, but it has the addresses of the devices. This repository and the cluster repo are both public, so the
addresses and ranges belong in the private configuration of the cluster, encrypted or in a secret store, and never in
either of them. An example with addresses that are reserved for documentation:

```json
{
  "devices": [
    { "id": "greenhouse", "name": "Greenhouse", "address": "192.0.2.10" }
  ],
  "discovery": {
    "enabled": true,
    "ranges": ["192.0.2.0/24"],
    "stateFile": "/var/lib/lanot-hub/state.json"
  },
  "firmware": {
    "directory": "/var/lib/lanot-hub/firmware",
    "publicKeys": ["<what `ota_image.py public-key` prints>"]
  }
}
```

- **`stateFile` and `firmware.directory` have to be in `/var/lib/lanot-hub`**, where the volume is. Anywhere else the hub
  cannot write. Without a place for `stateFile` it does not start.
- Leave out `listen`, `firmware.listen` and `ui`: the probes and the Service expect the defaults.
- `publicKeys` has public keys only. Leave it out if the images are not signed; an ESP8266 then takes none of them.
- `allowedHosts` is not needed, because the hub adds `APP_HOST`. Names in the file count as well.
- A field with an unknown name is an error. `devices`, `discovery` and `firmware` can each be left out.
- Copied as it is, the example is refused: `192.0.2.0/24` is not a private network. Put the real range there.
- The hub reads the file when it starts. **After a change, restart it**: `kubectl rollout restart deployment/lanot-hub`.

### Volume

`PersistentVolumeClaim/lanot-hub-state`, 1 GiB, ReadWriteOnce, has the devices that people have approved and the [firmware
images](#firmware-images), at most 32 MiB of them in use. The size is the smallest that storage drivers in general accept.
The pod is replaced and not rolled over, since
only one can have the volume.

It gets the default StorageClass of the cluster. For another one, patch it in the Flux `Kustomization`, before the first
deployment since it cannot be changed later:

```yaml
spec:
  patches:
  - target:
      kind: PersistentVolumeClaim
      name: lanot-hub-state
    patch: |
      - op: add
        path: /spec/storageClassName
        value: <class>
```

If the volume is lost, the devices are found again and have to be approved again, and the images have to be put there again.

### Firmware images

For [updates from the hub](../README.md#updates-from-the-hub). Off until `firmware` is in the configuration. Each image is
signed [as for every release](../../firmware/components/prometheus_ota/README.md#signing), on the machine that has the
private key, and then given to the hub:

```sh
kubectl -n <namespace> exec -i deploy/lanot-hub -- /usr/bin/lanot-hub -add-firmware < <image>-<board>.ota.bin
```

It answers for example `nodetest/esp32/nodemcu-32s v1.3.0, signature: valid`. The hub reads from the file which device, chip
and board it is for and puts it there, in place of an earlier one, also when that was newer. A file that is damaged or not
signed with one of `publicKeys` is refused. The hub offers it within 10 seconds, without a restart. To take an image back:

```sh
kubectl -n <namespace> exec deploy/lanot-hub -- /usr/bin/lanot-hub -remove-firmware nodetest/esp32/nodemcu-32s
```

There is no `kubectl cp`, because the image of the hub has no `tar` and no shell.

**From GitHub releases.** The hub can [fetch the images itself](../README.md#images-from-github-releases). The volume is
writable, so it has a place for them: `"releases": {"repository": "hwinther/lanot", "cache": "/var/lib/lanot-hub/releases"}`
in `firmware`. It takes egress to GitHub, and `publicKeys`. No release has images for it yet, see [`docs/firmware-release.md`](../../../docs/firmware-release.md).

**The address in the devices.** Each device only fetches from the address that is
[stored on it](../../firmware/components/prometheus_ota/README.md#the-address-on-the-device), or that was built in as `url`. On its serial
console, once:

```sh
# ESP32, ESP32-C6 and ESP32-S31
ou url= https://hub.example/firmware/nodetest/{target}/{board}.ota.bin
# ESP8266: plain HTTP, to the address from the list below
ou url=http://<address for ESP8266>/firmware/nodetest/{target}/{board}.ota.bin
```

For a bridge it is `bridge` in place of `nodetest`. The device puts its chip and board in the places in braces. A port other than 80 goes behind the address.

### Cluster requirements

- An amd64 node.
- A Gateway API Gateway the HTTPRoute can attach to (`GATEWAY_*`), whose listener allows routes from
  the target namespace, and a grant for the `APP_HOST` hostname. It terminates TLS.
- The Traefik Middleware `authelia-forwardauth` (Authelia forward-auth) **in the target namespace**:
  the HTTPRoute's ExtensionRef filter is a namespace-local reference. The hub has no login of its own,
  and everyone who reaches it can control the devices.
- Ingress to TCP 8080 **from the gateway only** (Traefik is on the host network). Another pod that can
  reach the Service gets past the login.
- Only for [firmware images](#firmware-images): ingress to TCP 8081 from the gateway, and what is in the [list
  below](#for-updates-from-the-hub).
- Egress from the pod:

  | To | Port | For |
  |---|---|---|
  | Network of the devices | TCP 8080 | Everything the hub passes on, and the second step of discovery. A device in `devices` can have another port; `httpPort` changes it for discovery. |
  | Network of the devices | UDP 9195 | The first step of discovery (`udpPort`). Not needed when discovery is off. |
  | The cluster's DNS | UDP and TCP 53 | Only for devices that are configured by name |

  The hub does not use TCP 9195, which the devices also have. It needs nothing on the internet without `firmware.releases`.
- **Pods can route to the network of the devices**, and answers find the way back. A network policy only allows traffic. When
  the devices are on a VLAN of their own, the router and its firewall have to let the nodes in, or the pods if their addresses are not
  translated on the way out.

- With `firmware.releases`, more egress:

  | To | Port | For |
  |---|---|---|
  | `api.github.com`, `github.com`, `release-assets.githubusercontent.com` | TCP 443 | The list of releases, and the files |
  | The cluster's DNS | UDP and TCP 53 | Those names |

  The addresses of these change, so a policy by address has to allow TCP 443 to the internet, without the private networks.
  The hub does not use a proxy.

### For updates from the hub

What the cluster has to provide before `firmware` is turned on. TCP 8081 has the images and nothing else, so it needs no
login. Whoever reaches it can fetch an image whose device, chip and board they know or guess, and see its version. There is
no list.

1. **Ingress to TCP 8081 of the pod from the gateway.** `HTTPRoute/lanot-hub-firmware` sends `https://<APP_HOST>/firmware`
   there, on the same listener as the page and without `authelia-forwardauth`. A login that the gateway puts in front of
   everything would have to leave this path out. Devices send no cookies and cannot follow a redirect to a login page.
2. **The network of the devices can reach that listener**, TCP 443, and resolve `APP_HOST` to it.
3. **A certificate chain that ends at a root the devices know.** They have the common roots of ESP-IDF 6.1.1, ISRG Root X1
   and X2 among them, so the default chains of Let's Encrypt are fine. The newer Root YE and Root YR are not in it: leave out
   the alternative chains that end there. The gateway has to send the intermediate certificates, and offer TLS 1.2 with
   ECDHE.
4. **For ESP8266, a way in over plain HTTP** to the same TCP 8081. It has no TLS, and it does not follow redirects, so **a
   gateway that sends HTTP on to HTTPS does not work**. Either:
   - a `Service` of type `LoadBalancer` with an address on a network that the devices reach. This passes the gateway by, and
     with it any redirect:

     ```yaml
     apiVersion: v1
     kind: Service
     metadata:
       name: lanot-hub-firmware
     spec:
       type: LoadBalancer
       selector:
         app: lanot-hub
       ports:
       - name: firmware
         port: 80
         targetPort: firmware
     ```

   - or an `HTTPRoute` like `lanot-hub-firmware` on a listener of the gateway for plain HTTP that does not redirect. With
     Traefik a redirect that is set on the entry point applies before any route, so it takes an entry point of its own.

   Only the network of the devices should be let in there, by the network policy (ingress to TCP 8081 from its range) or the
   firewall. These are not in the manifests, because the choice and the address belong to the cluster. Nothing on this way is
   secret, and the device checks the signature.
5. Nothing new for egress, except with `firmware.releases`: see [above](#cluster-requirements). The devices fetch from the
   hub, not the other way round.

### Resource names

`Deployment/lanot-hub`, `Service/lanot-hub`, `PersistentVolumeClaim/lanot-hub-state`, `HTTPRoute/lanot-hub`,
`HTTPRoute/lanot-hub-firmware`. Flux prunes
anything that disappears from the artifact, the volume included, so rename deliberately.

## Not here yet

There are no previews and no promotion: the cluster decides which version runs. For a test environment that takes every
release and a production that only takes approved ones, as in ClutterStock, it would take:

- a `promote.yml`, which checks the signature of the artifact, waits for approval on a `production` environment, signs the
  artifact once more and opens the pull request in the cluster repo;
- that environment, and the GitHub App that opens the pull request, set up by the owner;
- an `OCIRepository` for production in the cluster, which only accepts the signature of `promote.yml`.

Each hub has its own approvals, and a device only has places for three HTTP clients, of which a hub takes up to two.

## Render locally

`kubectl kustomize src/hub/deploy` shows the manifests. With the contract check and kubeconform, as CI
runs them, use the action's script from a hwinther/reusable-workflows checkout (needs kubectl and
kubeconform on `PATH`):

```bash
RENDERS='lanot-hub.yaml=src/hub/deploy' \
  bash ../reusable-workflows/.github/actions/manifests/scripts/render-all.sh . /tmp/manifests /tmp/renders.txt validate
```
