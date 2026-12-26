# Web UI

One page that shows a device and controls it. It is drawn in the browser from the device's own description,
`/schema/v2`, so a new module shows up without a change here. The build makes two pages from the same code:

| Page              | Served by | What it shows                          |
| ----------------- | --------- | -------------------------------------- |
| `dist/index.html` | A device  | That device                            |
| `dist/hub.html`   | The hub   | A list of devices, and a page for each |

They start in `src/device-main.js` and `src/hub-main.js`. What only the second one imports is not in the first, because the two
together do not fit in a device. The page of the hub asks for `hub/v1/devices` first. If the answer is 404 it shows the one device it came from.

[The firmware README](../firmware/README.md#the-web-ui) tells how the page gets into a device.

## Building

```sh
docker build --target test -f src/ui/Dockerfile .                           # tests
docker build --target dist --output src/ui/dist -f src/ui/Dockerfile .      # the pages
```

With Node 24, `npm ci`, `npm run build` and `npm test` in this folder do the same, except for the schema check.

Each page is one file with the script and styles inside, and `dist/index.html.gz` is for the firmware. One file means one request,
and a device has places for three HTTP clients. The gzipped page of a device may be 16 KiB, and the build fails above that. An
OTA slot is 1536 KiB. The page of the hub has a limit too, 24 KiB, to notice what gets in by accident.

A Content Security Policy in the page allows only its own script and styles, by hash, and connections only to where it
came from.

## Trying it without hardware

```sh
node dev/server.mjs                              # a made-up device
node dev/server.mjs --setup                      # the same in setup mode
node dev/server.mjs --setup --no-scan            # with firmware that cannot look for networks
node dev/server.mjs --hub                        # a hub with three: one with its setup network open, one offline.
                                                 # Three more are found and wait to be added
node dev/server.mjs --hub --updates              # a hub with images, and a device for each way that an update can go
node dev/server.mjs --hub --empty                # a hub without devices or discovery
node dev/server.mjs --device http://192.0.2.10:8080   # a real device, or the simulator
```

They serve the built page at <http://localhost:5173/>; run `npm run build` after a change.
`NAME` is a name that the made-up device has been given. `UNAME` is what it answers to `uname`, such as `UNAME="esp8266 NodeTest v0.4.0 v3.4 lolin-d1-mini ESP8266_RTOS_SDK"`.

The simulator is the firmware's own node tree and HTTP server, built for Linux with made-up hardware (`dev/sim`). It
serves the page too, as a device does:

```sh
docker build --target sim -t lanot-device-sim -f src/ui/Dockerfile .
docker run --rm -p 8080:8080 lanot-device-sim           # add --setup for a device in setup mode, --key for one with the test key, --unsigned for an open one
```

With `--updates` everything takes seconds instead of minutes. "Garage" wants the key `000102...1e1f` from
[docs/command-authentication.md](../../docs/command-authentication.md#examples), "Cellar" has no key, and "Workshop" has no `url`.
The steps of each device are in `dev/ota.mjs`, which the tests use too.

`--open` is a device on a network, with its setup network opened by hand.

In setup mode a scan finds four networks. The network `missing` is not found, a password that starts with `wrong` is refused, and anything else
connects. The commands and the timing are the firmware's own. The simulator ends when the setup network closes.

`test/schema.json` is what the simulator answers. The build fails if the firmware starts to answer something else.
To update it: `docker build --target sim-schema --output src/ui/test -f src/ui/Dockerfile .`

`test/device.test.js` sends text to the simulator and reads it back. It runs in the Docker build, and is skipped by
`npm test` unless `DEVICE_SIM` is the path of the simulator.

## Which device it is

The heading is the first of these that there is: the name that someone gave the device in the hub, the
[name that it has itself](../firmware/README.md#a-name-for-each-device), and the name of its class, which all devices with the same
firmware have. The line below has the others, the chip, the board and the firmware version, and the address when the page came
from the device itself. The tab has the heading, the chip and the board.

**"Rename"** sets the name in the device, also through a hub. It needs a signature, as [below](#the-device-key), and the form shows
the reason when the device refuses. An empty name removes it. Where the hub has a name for the device, that one stays the
heading, and the new one is in the line below. The button is there when the schema has `name` in its `commands`, so not with older
firmware.

They are from `uname`, which the page asks for when it connects, and not again while the device answers. `parseUname` in
`src/model.js` reads it by the same rules as the hub does for its list. What a device leaves out is not shown. Through a
hub, the chip and the board are there before the device has answered, since the list has them.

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

`connect` and `forget` of a `Network` are only shown while `setup_open` is true, because the device refuses them
otherwise. Until then the page tells what opens the setup network: `setup` on the serial console. `forget` on the console
works at any time. A device that does not have `setup_open` shows both all the time.

Values are polled: all readable ones in turn, one request at a time, then a pause of 5 seconds. Polling stops while the
page is hidden or paused. After a failure it waits 3 seconds, then longer, up to 30.

Things to know:

- **Arguments are percent-encoded**, and the firmware
  [decodes them](../firmware/components/prometheus_server/README.md#http). So any text can be sent, except control
  characters such as tabs, and more than 500 bytes after the encoding, where `æ` takes six. The page says so and sends
  nothing.
- **A failed command** gives `null` over HTTP, without a reason. The page then says that the device gave no result.
- **MicroPython devices** have no `/schema/v2`. The page says so; html5ui still works for them.

## The list of a hub

`hub-view.js` shows the added devices, each with its status, address, board and version, and below them the ones that
[discovery](../hub/README.md#discovery) has found, with "Add" and a field for a name. Both kinds of cards tell what a device calls itself. Added ones have "Forget", which asks once
more, unless they are from the configuration of the hub. Which devices may be used is decided by the hub, not here.

- The page asks for the list every 5 seconds, and every second while the hub has not checked on all devices yet. It waits longer
  after a failure, as for a device, and does not ask while it is hidden.
- A card is the same element for as long as its device is in the list, so the focus and a name someone is typing stay.
- When something else answers at an address, that is a new card. "Add" is therefore always about what the card shows, and the hub
  refuses it if that has changed.

## Updating from the page

Only the page of the hub has this. The list says for each device what [the hub has for it](../hub/README.md#updates-from-the-hub), and
the page of the device has a card "Firmware" with the button. `src/update.js` has the rules, and `src/update-view.js` the card.

**The button is not there** when the device would refuse the image, runs the same version, has no `trial` in its schema, or says that it has no
public key (ESP8266), and while another device is being updated: one at a time. An older image that the device would take is offered as "Go back to".

**Whether the device has a `url` cannot be seen before**, and neither can where it points. No command tells. So:

- Without one, `start` answers `No update source configured`. The page says what that means and takes the button away.
- If it points to another place, the device fetches what is there. When that fails or gives another version than the one of the hub, the page says so.

**"Update" asks first**, after it has asked the hub and the device how things are now. If this browser does not have the key of the device,
it leads to the card "Access" instead. The hub only passes the signed command on.

| State                                         | How the page knows                                                                                                                       |
| --------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| Connecting, downloading, checking, restarting | `mode`, with `progress` during the download                                                                                              |
| Fetching, without answers                     | An ESP8266 that does not answer. A clock runs, and after 6 minutes the text says that it should have been back                           |
| No answer                                     | Another chip that does not answer, which is most likely the restart                                                                      |
| On trial                                      | `trial` is `true`, and another version runs than before. On ESP32 this is often over before the page has seen it                         |
| Updated                                       | Another version runs than before, and `trial` is `false`                                                                                 |
| Undone                                        | The old version runs since a restart, and `error` says that the update was undone                                                        |
| Not updated                                   | The old version runs, with the `error` of the device. Or without one: it restarted, which is what a power cut looks like, or never began |
| Not known                                     | See below                                                                                                                                |

- **It asks every 2 seconds** while an update runs, and 5 seconds after each question without an answer, which itself takes the hub
  up to 10 seconds. Not while the page is hidden. Otherwise the page asks no more than it did before.
- **It gives up** 12 minutes after the start for an ESP8266. For the others after 20 minutes, or 5 without an answer. Then it says that it
  does not know, and stops. "Look again" starts over, and so does the page by itself, once, if the device answers while its page is open.
- **It goes on** while the page shows something else, and after a reload. For that, `sessionStorage` has the id of the device, the version that ran, the
  one that was asked for, and when it started. All the rest comes from the device. The note is gone when the update has ended.
- An update that was started somewhere else shows up when the page of the device is open.
- A screen reader hears each new state, and a download every 25 percent. The clock is not read out.

"Firmware images", at the top of the list, shows all of `GET /hub/v1/firmware`: the images, the files that cannot be used and why,
and the last check of GitHub if the hub does that. It changes nothing.

## The device key

Restarting, updating and changing the WiFi need a [signature](../../docs/command-authentication.md). The card "Access" takes the key of
the device, and the page then signs every command whose method has `auth` in the schema.

- **The key stays in this browser**, in `localStorage`, separately for each device. It is not sent anywhere and "Remove key" deletes it. A
  hub and a device are different sites to a browser, so the key is entered once for each. Anyone who can use this browser
  profile can use the key, and a script of a compromised hub could read it.
- **The signature is made in `src/sign.js`**, with an own SHA-256. `crypto.subtle` only exists on `https://` and `localhost`, and devices
  speak plain HTTP. The page asks `auth` for the number right before each signed command.
- **A device without a key** gets it here too, but only on its own setup network: when the page was opened at 192.168.4.1. On other
  networks the page tells to use the serial console, since the key would be readable on the way.
- **A device that is open**, without a key and with `allow_unsigned` on, gets a warning on the card.
- With older firmware, which has no `commands` in the schema, there is no such card.

## WiFi setup

A device whose setup network is open (`setup_open` of the class `Network`) starts with a form for the name and password of
a network instead of its functions. The page of a hub does not have it. On a phone it goes like this:

1. Join the setup network of the device, `<device name>-<six characters>`. Its name and password are on the serial console,
   and on the display if it has one.
2. Open `http://192.168.4.1:8080/`. It has to be typed: nothing leads the phone there, see below.
3. Pick the network from the list, or type its name. See [below](#networks-in-range).
4. Enter the password. The field for a name is optional. The device gets the name before it connects, so that the router gets
   the host name made of it. If the device refuses the name, the form says why, and nothing has been sent about the network.
   Send the form. The device makes three attempts, and the page asks every second how it goes. After
   the last one it says what was wrong, and the setup network stays open.
5. When the device has connected, the page shows its new address. That has to be read now or kept: the setup network
   closes 10 seconds later, and the phone goes back to its own network. The result stays on the screen without a
   connection.

The device has one radio, so its setup network moves to the channel of the new network when it connects, and a phone may
fall off at that moment. The page therefore waits only 2.5 seconds for each answer and goes on when the phone is back. If
it never comes back, the page says how to find the device: in the list of the router, where it is under its device name, or
with `wi` on the serial console.

### Networks in range

The page asks the device to [look for networks](../firmware/components/prometheus_net/README.md#networks-in-range) when it
opens, and again with "Scan". Picking one fills in the name; any other name can be typed, such as that of a hidden network.

- When the device has a list already, for example after a reload, the page uses that instead of a new scan.
- Without `scan` and `networks` in the schema, as in older firmware, the form has no list.
- The phone may lose the setup network for a moment. The page asks every second, 12 times, and then says that the scan failed.
  The form works all the time, and an earlier list stays.
- Sending the form ends the scan, on the page and in the device.
- `scan` and `networks` are not on the card of the network, not in a hub either.

### The password

It is sent once, to the device only. The page does not store it, takes it out of the field when it is sent, and
never has it in its own address. It does go into the address of a request, because all commands of a device are GETs:

- Requests made by a page are not in the history of the browser. Its list of resources is cleared after the request.
- The firmware does not log addresses.
- HTTP is not encrypted. On the setup network WiFi encrypts it, for those who do not know the password of that network.
- A proxy in between could log it, but there is none on the setup network.

Moving it to the body of a POST would only help against logs. That is not decided.

**A captive portal**, where the phone opens the page by itself, would take: a DNS server on the device that answers every
name with 192.168.4.1, given to phones by its DHCP server; an HTTP server on port 80, which phones ask, answering their
test addresses (such as `/generate_204` and `/hotspot-detect.html`) with a redirect to the page; and only on the setup
network, never on the other one. The small browser that phones open for this closes with the network, and the new address
with it, so the last step would need another solution.

## Hub API

What the page needs from a hub. The paths of a device are the same as on the device, below a base for each device.

| Request                                                                          | Answer                                                                                                                    |
| -------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------- |
| `GET /hub/v1/devices`                                                            | `{"devices": [{"id": "greenhouse", "name": "Greenhouse"}]}`, with more, see [the README of the hub](../hub/README.md#api) |
| `POST /hub/v1/discovery/<id>/approve`, `forget`                                  | `{}`                                                                                                                      |
| `GET /hub/v1/firmware`                                                           | The [images for updates](../hub/README.md#in-the-api) that the hub has, and files it cannot use                           |
| `GET /hub/v1/devices/<id>/schema/v2`                                             | As the device answers                                                                                                     |
| `GET /hub/v1/devices/<id>/version`, `uname`, `uptime`, `sysinfo`, `auth`, `name` | `{"value": ...}`                                                                                                          |
| `POST /hub/v1/devices/<id>/reset`                                                | `{"value": ...}`                                                                                                          |
| `POST /hub/v1/devices/<id>/name`                                                 | `{"value": "ok"}`, or what is wrong with the name. The body has it as `value`, with the signature                         |
| `POST /hub/v1/devices/<id>/api/<path>/<method>`                                  | `{"value": ...}`                                                                                                          |

- **Every command is a `POST`**, also one that only reads, since the hub does not know which do. The body is JSON, with
  the arguments as strings: `{"value": "true"}`, or `{}`. They are not encoded; the hub does that for the device. `Content-Type: application/json` is required. Another web
  site cannot send that without permission from the hub, which never gives it. Arguments in the body also stay out of
  access logs.
- **Errors** are `{"error": "<code>", "message": "<text to show>"}`. The page looks at three things: the code
  `device_offline` (status 502 or 504), the code `unknown_device` (status 404, the hub does not pass calls on to this device), and
  any other 404, for what the device does not know. For anything else it shows the message, such as the reason of a device that
  refuses a command (status 403, code `refused`).
- **`name`** in the list is what to call the device, and `named` is `true` when a person gave it that name in the hub. `ownName` is
  what the device calls itself. It is left out when there is none, or one that the hub does not want to show.
- **`id`** is made of letters, digits, `-` and `_`. The address of a device is only for people to read: no request takes one.

### Updating a device

How [the page](#updating-from-the-page) does it, and any other client can, when the hub has
[a catalogue of images](../hub/README.md#updates-from-the-hub):

1. `GET /hub/v1/devices` has `firmware` for a device that there is an image for: `version`, `relation` (`newer`, `older`, `same`,
   `different`), `signature`, and `refused` with the reason if the device will not install it.
2. The node of the class `Ota` in the schema of the device has the methods below, at `POST /hub/v1/devices/<id>/api/<path>/<method>` with
   the path from the schema. `start` is signed like every command with `auth`. It answers with a text: `Update started`, or why not.
3. Then ask `mode`, `progress`, `error` and `version`, for example every two seconds. `mode` is `connecting`, `downloading`, `verifying` and
   `restarting`. Back at `idle` without a restart means that it failed, and `error` tells why.
4. When the device answers after the restart, `uname` has the version that runs and `trial` whether it can still go back:

| Version that runs | `trial`       | `error`                           |                                                                                                                         |
| ----------------- | ------------- | --------------------------------- | ----------------------------------------------------------------------------------------------------------------------- |
| New               | `true`        |                                   | On trial. An ESP8266 confirms after a minute on the network, the others within seconds, or 10 minutes without a network |
| New               | `false`       |                                   | Done                                                                                                                    |
| Old               | `false`       | `... did not work and was undone` | Undone. `version` of `Ota` is the one that failed                                                                       |
| New               | not in schema |                                   | Firmware from before there was `trial`: it runs, and nobody can tell more                                               |

- **An ESP8266 stops its servers while it fetches**, for up to 5 minutes, so `device_offline` is normal then. The others answer all the time, except for the restart.
- The list of the hub follows up to 15 seconds behind. After the restart, ask the device itself for `uname`.
- `start` is refused for a minute after an attempt, and while an image is on trial.
