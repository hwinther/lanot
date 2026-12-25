# Web UI

One page that shows a device and controls it. It is drawn in the browser from the device's own description,
`/schema/v2`, so a new module shows up without a change here. The same build runs in two places:

| Served by | What it shows                          |
| --------- | -------------------------------------- |
| A device  | That device                            |
| The hub   | A list of devices, and a page for each |

The page asks for `hub/v1/devices` first. A device answers 404, and then the page talks to the device itself.

[The firmware README](../firmware/README.md#the-web-ui) tells how the page gets into a device.

## Building

```sh
docker build --target test -f src/ui/Dockerfile .                           # tests
docker build --target dist --output src/ui/dist -f src/ui/Dockerfile .      # the page
```

With Node 24, `npm ci`, `npm run build` and `npm test` in this folder do the same, except for the schema check.

The result is one file, `dist/index.html`, with the script and styles inside, and `dist/index.html.gz` for the
firmware. One file means one request, and a device has places for three HTTP clients. The gzipped page may be 16 KiB;
the build fails above that. An OTA slot is 1536 KiB.

A Content Security Policy in the page allows only its own script and styles, by hash, and connections only to where it
came from.

## Trying it without hardware

```sh
node dev/server.mjs                              # a made-up device
node dev/server.mjs --hub                        # a hub with three, one of them offline
node dev/server.mjs --device http://192.0.2.10:8080   # a real device, or the simulator
```

They serve `dist/index.html` at <http://localhost:5173/>; run `npm run build` after a change.

The simulator is the firmware's own node tree and HTTP server, built for Linux with made-up hardware (`dev/sim`). It
serves the page too, as a device does:

```sh
docker build --target sim -t lanot-device-sim -f src/ui/Dockerfile .
docker run --rm -p 8080:8080 lanot-device-sim
```

`test/schema.json` is what the simulator answers. The build fails if the firmware starts to answer something else.
To update it: `docker build --target sim-schema --output src/ui/test -f src/ui/Dockerfile .`

`test/device.test.js` sends text to the simulator and reads it back. It runs in the Docker build, and is skipped by
`npm test` unless `DEVICE_SIM` is the path of the simulator.

## How methods are shown

| In the schema                                            | On the page                         |
| -------------------------------------------------------- | ----------------------------------- |
| `read`                                                   | The value with its unit             |
| `write` of a `bool` with one `bool` argument             | A switch                            |
| `write`                                                  | The value, and inputs with a button |
| `action` without arguments                               | A button                            |
| `action` with arguments, `read` with a required argument | Inputs and a button                 |

`CLASSES` in `src/model.js` has what the schema cannot tell. So far that is one thing: `on` and `off` of a `Led` are
hidden, because the switch does the same.

Values are polled: all readable ones in turn, one request at a time, then a pause of 5 seconds. Polling stops while the
page is hidden or paused. After a failure it waits 3 seconds, then longer, up to 30.

Things to know:

- **Arguments are percent-encoded**, and the firmware
  [decodes them](../firmware/components/prometheus_server/README.md#http). So any text can be sent, except control
  characters such as tabs, and more than 500 bytes after the encoding, where `æ` takes six. The page says so and sends
  nothing.
- **A failed command** gives `null` over HTTP, without a reason. The page then says that the device gave no result.
- **MicroPython devices** have no `/schema/v2`. The page says so; html5ui still works for them.

## Hub API

What the page needs from a hub. The paths of a device are the same as on the device, below a base for each device.

| Request                                                          | Answer                                                      |
| ---------------------------------------------------------------- | ----------------------------------------------------------- |
| `GET /hub/v1/devices`                                            | `{"devices": [{"id": "greenhouse", "name": "Greenhouse"}]}` |
| `GET /hub/v1/devices/<id>/schema/v2`                             | As the device answers                                       |
| `GET /hub/v1/devices/<id>/version`, `uname`, `uptime`, `sysinfo` | `{"value": ...}`                                            |
| `POST /hub/v1/devices/<id>/api/<path>/<method>`                  | `{"value": ...}`                                            |

- **Every command is a `POST`**, also one that only reads, since the hub does not know which do. The body is JSON, with
  the arguments as strings: `{"value": "true"}`, or `{}`. They are not encoded; the hub does that for the device. `Content-Type: application/json` is required. Another web
  site cannot send that without permission from the hub, which never gives it. Arguments in the body also stay out of
  access logs.
- **Errors** are `{"error": "<code>", "message": "<text to show>"}`. The page looks at two things: the code
  `device_offline` (status 502 or 504) and status 404. For anything else it shows the message.
- **`id`** is made of letters, digits, `-` and `_`. The address of a device is not part of the API.
