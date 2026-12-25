# lanot-hub

Serves [the web UI](../ui/README.md) for several devices and passes its calls on to them, so that a browser only talks
to the hub. One Go program without third-party modules; the file serving is the `staticserver` package of
[wshno/static-server](https://github.com/wshno/static-server).

This is the first part of [track G](../../docs/cpp-firmware-plan.md#track-g-web-ui-and-hub). Devices come from the
configuration, and from [discovery](#discovery) when that is turned on. OTA, metrics and the USB page are not here yet.

## Running

```sh
docker build -t lanot-hub -f src/hub/Dockerfile .
docker run --rm --read-only --cap-drop ALL -p 8080:8080 \
  -v "$PWD/config.json:/etc/lanot-hub/config.json:ro" lanot-hub
```

The image runs as uid 65532 and writes nothing, except the `stateFile` of discovery when that is set. In Kubernetes, use `GET /healthz` for the probes. It says that the hub
runs, not that devices answer.

## Configuration

A JSON file: `-config`, else `$LANOT_HUB_CONFIG`, else `/etc/lanot-hub/config.json`. See
[config.example.json](config.example.json). A field with an unknown name is an error. It is read at startup.

| Field | Default | Meaning |
|---|---|---|
| `listen` | `:8080` | Address to listen on |
| `ui` | `/public` | Directory with the built page |
| `allowedHosts` | any | Names, without port, that browsers use for the hub. **Set this**, see below. |
| `devices` | none | `id` (letters, digits, `-`, `_`), `address` (`host` or `host:port`, port 8080 by default) and optionally `name` |
| `discovery` | off | See [Discovery](#discovery) |

## What it passes on

The API is in [the README of the UI](../ui/README.md#hub-api). The hub is not a general proxy:

- Only devices in the list, by `id`. A request cannot name an address. Discovered devices count from when they are
  approved.
- Only `schema/v2`, `version`, `uname`, `uptime`, `sysinfo`, and commands below `api/`. Not `reset` and `die`.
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
| HTTP | One request to an address in a scan, 4 addresses at a time, 5 seconds each. It shares the two places for each device with the web UI. |
| Between scans | `interval` and up to 10% more or less. The first scan starts within 5 seconds. |
| Something that answers UDP but is not a device | Skipped for 1, 3, 7, 15 and then 31 scans |
| A device that was not approved and stops answering | Off the list after 3 scans |

So a device gets at most three packets or connections from a scan, where its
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

- **A found device waits for approval.** Until then it is listed under `found`, and the hub passes nothing on to it.
- **An approval is for an address and the name the device gives**, such as `NodeTest`. That name is the kind of device, so two
  of a kind have the same one; the address tells them apart. When another name answers at the address, the hub stops
  passing calls on and lists the device as `changed`, until it is approved again or the first one is back. A new
  firmware version does not matter.
- **What that does not notice:** two devices of the same kind that swap addresses, something that copies the name, and any
  change until the next scan. Give devices fixed addresses in the DHCP server.
- **Only addresses in `ranges` are ever contacted**, also for what is read from the state file. No request can name an
  address, and a device cannot either: redirects are not followed, and an answer from an address that was not asked is
  ignored. Loopback, link-local (with the metadata service of clouds) and public addresses need `allowAnyRange`.
- **Nothing more is passed on** than for other devices: `reset` and `die` are not.
- With **`autoAdd`** there is no approval, and any host in the ranges can put itself on the page. It then gets the commands
  that people send to it, with their arguments. Use it only where nothing but devices can join the network.

Everyone who can reach the hub can approve, as there is no login, and sees the addresses of the devices found.

### State file

The hub replaces the file in one step, so its directory has to be writable for uid 65532: mount a directory, not the
file. If it cannot be read or written, the hub does not start. It has the addresses and names of the approved devices, and
no secrets. Approvals for addresses that are no longer in `ranges` are removed at startup.

### API

`GET /hub/v1/devices` has the devices that can be used, with `source` `config` or `discovered`. When discovery is on, it also
has `found`, the ones that wait:

```json
{
  "devices": [{ "id": "d-192-0-2-10", "name": "Living room", "source": "discovered" }],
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

| Request | Body | |
|---|---|---|
| `POST /hub/v1/discovery/<id>/approve` | `{"device": "NodeTest", "name": "Greenhouse"}` | `device` is what the person saw in the list. If something else is there now, the answer is 409 with the code `changed`. `name` can be left out, and is at most 64 characters. Approving again changes the name. |
| `POST /hub/v1/discovery/<id>/forget` | `{}` | Takes the approval back. If the device still answers, it is under `found` again. One that was not approved is off the list until the next scan. |

Both answer `{}`, need `Content-Type: application/json`, and are protected like commands. They are 404 when discovery is off.

## Security

**There is no login.** Anyone who can reach the hub can control the devices. Put a login in front of it, and keep the
devices on a network that only the hub reaches.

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

## Adding a source of devices

`source` in `device.go` has one method, which returns the devices known now. The configuration is one, discovery another.
A source must only return addresses that its own configuration allows, such as an address range, because the hub
sends requests to whatever is in the list.

## Tests

```sh
docker build --target test -f src/hub/Dockerfile .
```
