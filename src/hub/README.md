# lanot-hub

Serves [the web UI](../ui/README.md) for several devices and passes its calls on to them, so that a browser only talks
to the hub. One Go program without third-party modules; the file serving is the `staticserver` package of
[wshno/static-server](https://github.com/wshno/static-server).

This is the first part of [track G](../../docs/cpp-firmware-plan.md#track-g-web-ui-and-hub). Devices come from the
configuration. Discovery, OTA, metrics and the USB page are not here yet.

## Running

```sh
docker build -t lanot-hub -f src/hub/Dockerfile .
docker run --rm --read-only --cap-drop ALL -p 8080:8080 \
  -v "$PWD/config.json:/etc/lanot-hub/config.json:ro" lanot-hub
```

The image runs as uid 65532 and writes nothing. In Kubernetes, use `GET /healthz` for the probes. It says that the hub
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

## What it passes on

The API is in [the README of the UI](../ui/README.md#hub-api). The hub is not a general proxy:

- Only devices in the list, by `id`. A request cannot name an address.
- Only `schema/v2`, `version`, `uname`, `uptime`, `sysinfo`, and commands below `api/`. Not `reset` and `die`.
- It builds the request to the device itself, from checked parts. Headers and cookies of the browser are not passed on,
  redirects are not followed, and an answer that is not JSON is not passed back.
- 10 seconds for a request, two at a time for a device, 4 KiB of arguments, 256 KiB of answer.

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

`source` in `device.go` has one method, which returns the devices known now. The configuration is one; discovery will be
others. A source must only return addresses that its own configuration allows, such as an address range, because the hub
sends requests to whatever is in the list.

## Tests

```sh
docker build --target test -f src/hub/Dockerfile .
```

## static-server is not released yet

`go.mod` points at a commit of [static-server#50](https://github.com/wshno/static-server/pull/50). When that is merged
and released, run this in `src/hub` and remove this section:

```sh
go get github.com/wshno/static-server@v0.4.0 && go mod tidy
```
