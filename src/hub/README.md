# lanot-hub

Serves [the web UI](../ui/README.md) for several devices and passes its calls on to them, so that a browser only talks
to the hub. One Go program without third-party modules; the file serving is the `staticserver` package of
[wshno/static-server](https://github.com/wshno/static-server).

This is the first part of [track G](../../docs/cpp-firmware-plan.md#track-g-web-ui-and-hub). Devices come from the
configuration, and from [discovery](#discovery) when that is turned on. The page shows both, and there people add and forget
the ones that discovery finds. Metrics and the USB page are not here yet, and neither are updates, for which there is
[a proposal](#proposal-updates-from-the-hub).

## Running

```sh
docker build -t lanot-hub -f src/hub/Dockerfile .
docker run --rm --read-only --cap-drop ALL -p 8080:8080 \
  -v "$PWD/config.json:/etc/lanot-hub/config.json:ro" lanot-hub
```

The image runs as uid 65532 and writes nothing, except the `stateFile` of discovery when that is set. `GET /healthz` says
that the hub runs, not that devices answer.

### Kubernetes

[deploy/](deploy/README.md) has the manifests, and says what the cluster has to provide: the configuration as a Secret,
a login in front, and a way to the network of the devices.

### Releases

The hub and the firmware are released on their own. A tag `hub-v<version>` is a release of the hub, and only of the hub. A tag
`v<version>` is one of the firmware, and only of that. So a new version of one says nothing about the other. Both get a GitHub Release,
and the one marked as latest is always of the firmware. How to make a release is in
[deploy/README.md](deploy/README.md#releasing).

## Configuration

A JSON file: `-config`, else `$LANOT_HUB_CONFIG`, else `/etc/lanot-hub/config.json`. See
[config.example.json](config.example.json). A field with an unknown name is an error. It is read at startup.

| Field | Default | Meaning |
|---|---|---|
| `listen` | `:8080` | Address to listen on |
| `ui` | `/public` | Directory with the built page |
| `allowedHosts` | any | Names, without port, that browsers use for the hub. **Set this**, see below. `$LANOT_HUB_ALLOWED_HOSTS` adds more, separated by commas; set but empty is an error. |
| `devices` | none | `id` (letters, digits, `-`, `_`), `address` (`host` or `host:port`, port 8080 by default) and optionally `name` |
| `discovery` | off | See [Discovery](#discovery) |

## What it passes on

The API is in [the README of the UI](../ui/README.md#hub-api). The hub is not a general proxy:

- Only devices in the list, by `id`. A request cannot name an address. Discovered devices count from when they are
  approved.
- Only `schema/v2`, `version`, `uname`, `uptime`, `sysinfo`, `auth`, `reset`, `name`, and commands below `api/`. Not `die`, after which
  a device has no network services, and not `key`.
- [Signatures](../../docs/command-authentication.md) as they are. **The hub has no device keys**: the page signs in the browser,
  and the device checks. When it refuses, the hub answers 403 with the code `refused` and the reason from the device.
- It builds the request to the device itself, from checked parts. Headers and cookies of the browser are not passed on,
  redirects are not followed, and an answer that is not JSON is not passed back.
- Arguments are percent-encoded for the device. Control characters are refused, and so is more than 500 bytes after the
  encoding.
- 10 seconds for a request, two at a time for a device, 4 KiB of arguments, 256 KiB of answer.

## Discovery

Off by default: the hub then contacts nothing but the devices in its configuration. To turn it on, name the networks that
the devices are on:

```json
{
  "discovery": {
    "enabled": true,
    "ranges": ["<network of the devices>/24"],
    "stateFile": "/var/lib/lanot-hub/state.json"
  }
}
```

| Field | Default | Meaning |
|---|---|---|
| `enabled` | `false` | Whether the hub scans at all |
| `ranges` | none | IPv4 ranges to scan, at most 1024 addresses together. One address is a `/32`. |
| `autoAdd` | `false` | Use whatever answers, without approval, see below |
| `stateFile` | none | Where approvals are kept. Without it they are lost when the hub stops. |
| `interval` | `10m` | Pause between two scans, at least `1m` |
| `allowAnyRange` | `false` | Allow ranges outside the private networks of RFC 1918: public, loopback, link-local |
| `udpPort`, `httpPort` | `9195`, `8080` | Ports of the devices |

### How a scan works

1. The hub sends the command `uname` as one UDP datagram to each address, and once more to those that have not answered
   2 seconds later. An address without a device gets two datagrams and no connection.
2. It asks each address that answered for `/uname` over HTTP. Only what that says counts, because the sender of a datagram
   can be faked. It also shows that the hub can use the device, since it talks HTTP to it.

Both the C/C++ firmware and the MicroPython version answer both. A MicroPython device that runs only one of the two servers
is not found; put it in `devices`.

| Limit | Value |
|---|---|
| Datagrams | 50 per second in all, and 2 for an address in a scan: at most 2048 in a scan, which then takes about 45 seconds |
| HTTP | Two requests to an address in a scan, `uname` and [`name`](#names), 4 addresses at a time, 5 seconds each. It shares the two places for each device with the web UI. |
| Between scans | `interval` and up to 10% more or less. The first scan starts within 5 seconds. |
| Something that answers UDP but is not a device | Skipped for 1, 3, 7, 15 and then 31 scans |
| A device that was not approved and stops answering | Off the list after 3 scans |

So a device gets at most four packets or connections from a scan, where its
[limit](../firmware/components/prometheus_server/README.md#limits) is 100 per second after a burst of 200.

The first and last address of a range are not scanned, since they are usually the network and its broadcast address. When
a range is only part of a network, a device at its edge is missed: make the range larger or add a `/32`.

### In a container

The scan is ordinary traffic to single addresses, so it goes wherever the hub can already reach devices. It needs no host
networking and no capabilities.

| | Works from Docker's bridge network or a pod |
|---|---|
| This scan | Yes, when the devices can be reached from there. In Kubernetes, a `NetworkPolicy` for the hub has to allow UDP 9195 and TCP 8080 to the ranges. |
| Broadcast | No, it stays on the network of the containers. It would take host networking on a machine that is on the network of the devices. |
| mDNS | The same, and the firmware does not announce itself |

Do not put the networks of the pods or services of a cluster in `ranges`.

### What the hub trusts

Devices prove nothing about themselves. Anything in the ranges can answer like one.

- **A found device waits for approval**, which is "Add" on the page. Until then it is listed under `found`, and the hub passes
  nothing on to it. The hub decides this for each request; the page has no part in it.
- **A device cannot add or replace anything, or change a [name](#names) that a person gave it here.** Its id comes from its address. One that gives the name of another device is one more device under `found`, also when the other one is gone.
- **An approval is for an address and the name the device gives**, such as `NodeTest`. That name is the kind of device, so two
  of a kind have the same one; the address tells them apart. When another name answers at the address, the hub stops
  passing calls on and lists the device as `changed`, until it is approved again or the first one is back. A new
  firmware version does not matter. A scan notices this, and so does the [check](#whether-devices-answer) while someone
  looks at the list.
- **What that does not notice:** two devices of the same kind that swap addresses, something at the same address that copies
  the name, and any change until the next scan or check. Give devices fixed addresses in the DHCP server.
- **Texts from a device are only texts.** `uname` may be 200 bytes, the name in it 64 letters, digits and `_.@-`, and the version
  64 characters. Control characters and invisible ones that turn the direction of a text are refused. The page adds them as
  text, never as HTML.
- **Only addresses in `ranges` are ever contacted**, also for what is read from the state file. No request can name an
  address, and a device cannot either: redirects are not followed, and an answer from an address that was not asked is
  ignored. Loopback, link-local (with the metadata service of clouds) and public addresses need `allowAnyRange`.
- **Nothing more is passed on** than for other devices: `die` and `key` are not.
- With **`autoAdd`** there is no approval, and any host in the ranges can put itself on the page. It then gets the commands
  that people send to it, with their arguments. Use it only where nothing but devices can join the network.
  "Forget" does not last there: the next scan adds the device again.

Everyone who can reach the hub can approve and forget, as there is no login, and sees the addresses of all devices.

### Names

A device is shown under the first of these that it has:

1. The name that a person gave it in the hub: `name` in the configuration, or the one typed at "Add".
2. The [name that it has itself](../firmware/README.md#a-name-for-each-device), which its owner set on the device.
3. Its `id` from the configuration, or `NodeTest 192.0.2.10` for one that discovery found.

The hub comes first because a device can claim any name, also that of another one, and because it should not change what people
have chosen here. The name that a device has itself is on its card too when it is not the one shown. For a device that waits
for approval it is only text on the card: it decides nothing, and a new one does not make a device `changed`.

The hub asks for `name` together with `uname`. MicroPython devices are not asked, since they do not have it. A name that is not
UTF-8, has more than 64 characters, or has control characters or invisible ones, is treated as none. "Rename" on the page of a
device changes the name in the device, with a signature that the device checks.

### State file

The hub replaces the file in one step, so its directory has to be writable for uid 65532: mount a directory, not the
file. If it cannot be read or written, the hub does not start. It has the addresses and names of the approved devices, and
no secrets. Approvals for addresses that are no longer in `ranges` are removed at startup.

### API

`GET /hub/v1/devices` has the devices that can be used, also without discovery. When discovery is on, it also has `found`,
the ones that wait:

```json
{
  "devices": [
    {
      "id": "d-192-0-2-10",
      "name": "Living room",
      "named": true,
      "ownName": "Stue",
      "source": "discovered",
      "address": "192.0.2.10:8080",
      "status": "online",
      "device": "NodeTest",
      "chip": "esp32",
      "board": "nodemcu-32s",
      "version": "1.2.0/1.2.0",
      "lastSeen": "2026-12-25T21:04:05Z"
    }
  ],
  "found": [
    {
      "id": "d-192-0-2-11",
      "device": "NodeTest",
      "address": "192.0.2.11",
      "uname": "esp32 NodeTest v1.2.0 v6.1.1 nodemcu-32s ESP-IDF",
      "state": "new"
    }
  ]
}
```

| Field of a device | |
|---|---|
| `name`, `named` | What to call it, see [Names](#names). `named` is `true` when a person gave that name here, and missing otherwise. |
| `ownName` | What it calls itself. Missing when it has no name, or none that can be shown. Those under `found` have it too. |
| `source` | `config` or `discovered`. Only the second kind can be forgotten. |
| `status` | `online`, `offline`, or `unknown` until the first check is done |
| `device`, `chip`, `board` | From its `uname`. Missing when that is not known, or not one. |
| `version` | From its `version`. Missing when that is not known or not a short text. |
| `lastSeen` | When it last answered the hub: a check, a scan or a call from the page. Missing if it has not since the hub started. |

One under `found` with the state `changed` also has `approved`, `{"device": ..., "name": ...}`: what was added at that address.

| Request | Body | |
|---|---|---|
| `POST /hub/v1/discovery/<id>/approve` | `{"device": "NodeTest", "name": "Greenhouse"}` | `device` is what the person saw in the list. If something else is there now, the answer is 409 with the code `changed`. `name` can be left out, and is at most 64 characters. Approving again changes the name. |
| `POST /hub/v1/discovery/<id>/forget` | `{}` | Takes the approval back. If the device still answers, it is under `found` again. One that was not approved is off the list until the next scan. |

Both answer `{}`, need `Content-Type: application/json`, and are protected like commands. They are 404 when discovery is off.

Calls to `/hub/v1/devices/<id>/...` for a device that is not in `devices` get 404 with the code `unknown_device`.

### Whether devices answer

Asking for the list makes the hub check on the devices in it, in the background: `version`, `uname` and `name`, at most every 15
seconds for a device however many pages are open, 16 devices at a time, 5 seconds each. The list itself does not wait. When
nobody looks, nothing is checked. Devices under `found` are left alone.

## Security

**There is no login.** Anyone who can reach the hub can control the devices. Put a login in front of it, and keep the
devices on a network that only the hub reaches. Restarting, updating and WiFi changes also need the key of the device, unless its
firmware is older or `allow_unsigned` is on. A hub that someone has broken into cannot make such commands, but it serves the page
in which people enter their keys.

A device changes state on a plain `GET`, which any web page can make a browser send. The hub does not have that
problem:

| Against | What the hub does |
|---|---|
| A form, image or script on another site | Commands are `POST` with `Content-Type: application/json`. Another site needs permission from the hub to send that, and the hub never gives it. |
| The same, in case a browser gets it wrong | Commands with an `Origin` or `Sec-Fetch-Site` of another site get 403 |
| A name of another site that points to the hub (DNS rebinding) | `allowedHosts`: other names get 403. Off until it is set. |
| The page in a frame on another site | `frame-ancestors 'none'` |

Left for later:

- Login and different rights for different people in the hub itself. A token against forged requests belongs with it.
- A log of who did what, which needs a login first.
- TLS. A proxy in front has to do it.
- `Access-Control-Allow-Origin: *` and JSONP on the devices can be turned off (`ServerOptions::cross_origin`) once
  nothing but the hub uses them.
- Limits for each client of the hub.
- Signed commands without a person, such as restarting a device every night. The hub, or better a separate program, would
  then need keys: as files that the owner mounts read-only, one for each device that it may control, never in the
  configuration or the state file.

## Adding a source of devices

`source` in `device.go` has one method, which returns the devices known now. The configuration is one, discovery another.
A source must only return addresses that its own configuration allows, such as an address range, because the hub
sends requests to whatever is in the list.

## Proposal: updates from the hub

Nothing of this is built. It is here so that it can be decided. Devices can already
[update themselves](../firmware/components/prometheus_ota/README.md), and the hub would only make that visible and easy.

1. **The hub has a catalogue**, a read-only directory with one file for each device, chip and board, such as
   `NodeTest/esp8266/lolin-d1-mini.ota.bin`. The owner signs the files and puts them there. The hub never has the private key and cannot sign, so
   a hub that someone has broken into can at most withhold updates or offer old ones.
2. **The page shows "Update to v1.3.0"** when the catalogue has something else than what `uname` says, for one device at a
   time at first. Every device on trial at once is how a bad release takes everything down.
3. **The hub sends the command the device has**, `start` of `Ota`. No command takes an address, and that stays so: `url` in
   the configuration of the device points to the hub once.
4. **The hub follows it** with `mode`, `progress`, `error` and `version`, and shows downloading, restarting, on trial, done or
   undone. An ESP8266 stops its servers during the download, so there the hub shows what it has sent of the file and then
   waits for the device. After the restart, the version in `uname` tells which image runs.

| | ESP8266 | ESP32, ESP32-C6, ESP32-S31 |
|---|---|---|
| Gets the file by | Plain HTTP. The [signature](../firmware/components/prometheus_ota/FORMAT.md) is always checked, so the way there need not be trusted. | HTTPS only, from a server with a public certificate |
| From the hub | Yes, at an address of its own such as `/firmware/...`. It should answer `Range`, which saves the device from reading the file twice, and has to be reachable without the login in front of the hub. | Only if a proxy with such a certificate is in front of the hub. Otherwise from the GitHub release, and the hub then only starts and follows the update. |
| Older versions | Refused by the device | Installed. An old image from the catalogue would be too, which speaks for turning signing on and refusing them here as well. |
| Trial | The image decides after a minute, and goes back at the fourth start | The bootloader goes back at the first restart before it is confirmed |

What it needs first:

- ~~Authenticated commands.~~ Done: `start` needs a signature, which the page makes and the hub passes on.
- **The device has to tell that it is on trial.** `mode` does not say so today; the hub could only see that a new version runs.
- **A place in the file for the board.** The trailer of version 1 has neither board nor version, and version 2 has no board
  either. Until then the catalogue has to be right about it, because nothing stops a device from taking the image of another board.

## Tests

```sh
docker build --target test -f src/hub/Dockerfile .
```
