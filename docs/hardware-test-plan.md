# Hardware test plan

Nothing in the C/C++ firmware has run on a board yet, and the MicroPython update
to v1.29.0 has only been built. This plan collects the hardware checks from the
pull requests into one pass. Tick the boxes and write down what differs; a
failed step is a useful result.

Parts 1 to 3 and 5 to 9 test what is on `main`. Part 4 tests open pull requests and
can wait. Part 1 is the one that matters most, and within it 1.1 to 1.7.

Use placeholder values from your own network where the plan says `<ssid>`,
`<password>` and `<ip>`. Do not paste real ones into issues or pull requests.

## What you need

- A NodeMCU-32S (classic ESP32) and a USB cable.
- A computer with `esptool` and a serial terminal at 115200 baud.
- A second device (phone or laptop) that can join a WiFi network.
- `curl` and `nc` on a computer on the same network as the board.
- For part 3: an ESP8266 board and an ESP32 board with an I2C device connected.

## Getting the C/C++ firmware

Either download it from CI or build it.

- **From CI:** open the latest green "Firmware build" run on `main` under
  Actions and download the artifact `nodetest-esp32`. It holds one file,
  `nodetest-esp32.bin`, with bootloader, partition table and application.
- **Build it:** see "Building" and "First flash" in
  [`src/firmware/README.md`](../src/firmware/README.md).

Flash it. Erasing removes whatever is on the board, such as MicroPython:

```sh
esptool --chip esp32 --port <port> erase-flash
esptool --chip esp32 --port <port> write-flash 0x0 nodetest-esp32.bin
```

Hold the BOOT button if flashing does not start. Leave `erase-flash` out on
later flashes of the same board unless a step asks for it: it also erases the
stored WiFi credentials, and so does writing the merged file.

## Part 1: C/C++ firmware on a NodeMCU-32S

On the serial console, arguments come after a space (`bv value=true`).

### 1.1 Boot and console

- [ ] The boot log shows `board nodemcu-32s` and that the modules were
      configured, with no error lines.
- [ ] `cap` answers a list of commands that includes `ar b0 b1 bv`.
- [ ] `uname` answers a line starting with `esp32 NodeTest`.
- [ ] `version` and `sysinfo` answer. Write down the free memory from `sysinfo`:
      ______
- [ ] `b1` switches the blue LED on and `b0` switches it off.
- [ ] `bv` answers `True` after `b1` and `False` after `b0`. (QEMU could not
      show this.)
- [ ] `ar` answers a number between 0 and 4095 and the board does **not**
      reset. (`ar` reset the chip in the emulator, so this is the first
      command to distrust.)
- [ ] An unknown command and a very long line give an error answer, not a
      crash.

### 1.2 Setup network

- [ ] On first boot the console shows the name of the setup network
      (`nodetest-` and six characters) and its password.
- [ ] A phone can join it with that password. Try both iOS and Android if you
      can: the network is WPA2/WPA3 mixed.
- [ ] After `reset` the password is the same. (On a second board it should be
      different.)
- [ ] The setup network closes by itself after 5 minutes without a client.
      `setup` on the console opens it again.

### 1.3 Joining your network

- [ ] `connect <ssid>:<wrong password>`: the password shows as stars, and `we`
      answers `wrong password`. The setup network stays usable.
- [ ] `connect <ssid>:<password>`: `wm` answers `connected` and `wi` answers
      an address. Write it down: ______
- [ ] The setup network closes about 10 seconds after the connection.
- [ ] `wr` answers a signal strength in dBm and `ws` the network name.
- [ ] Neither the console nor the log ever shows the WiFi password in clear
      text.
- [ ] `reset`: the board is back on the same network by itself.
- [ ] Optional, instead of the console: join the setup network with a computer
      and send the command there.

      ```sh
      printf 'connect <ssid>:<password>\r\n' | nc -w3 192.168.4.1 9195
      ```

The name of the board, best on two boards with the same image:

- [ ] `name` answers `None`. `forget`, then join the setup network with a phone and open `http://192.168.4.1:8080/`: type a name
      with `æ`, `ø` or `å` under "Name", and connect as in 5.2.
- [ ] The router lists the board under that name, with `ae`, `o` and `a`: ______
- [ ] After `reset` the page of the board has the name at the top, and `NodeTest` below it. `uname` still says `NodeTest`.
- [ ] `name Prøve 2` on the console, in a terminal with UTF-8: `name` answers it as typed. Backspace after `ø` takes one character.
- [ ] `forget`: the setup network is `nodetest-` and six characters as before, and `name` still answers the name.
- [ ] Without a key, "Rename" on the page is refused with `this device has no key yet`, except on the setup network. With a key (part 9)
      it is refused until the key is entered on the page, and works after that.

### 1.4 Servers

From a computer on the same network:

```sh
ip=<ip>
printf 'version\r\n' | nc -u -w1 $ip 9195
printf 'cap\r\nversion\r\nquit\r\n' | nc -w3 $ip 9195
curl -i http://$ip:8080/version
curl http://$ip:8080/api/blue_led/on
curl -i "http://$ip:8080/schema?callback=cb"
curl -s http://$ip:8080/schema/v2 | python3 -m json.tool
curl -i http://$ip:8080/nosuch
curl -sI http://$ip:8080/
for i in $(seq 20); do curl -s --compressed http://$ip:8080/ | md5sum; done | sort | uniq -c
printf 'GET /version HTTP/1.1\r\nHost: x\r\n' | nc -w2 $ip 8080
```

- [ ] UDP on 9195 answers the version.
- [ ] TCP on 9195 answers `cap` and `version`, and `quit` closes the
      connection.
- [ ] `/version` answers 200 with JSON.
- [ ] `/api/blue_led/on` switches the LED on.
- [ ] `/schema?callback=cb` answers JSON wrapped in `cb(...)`.
- [ ] `/schema/v2` is valid JSON that lists `blue_led`, `adc1` and `net`.
- [ ] `/nosuch` answers 404.
- [ ] `/` answers 200 with `Content-Encoding: gzip` and an `ETag`, and the page
      is the same all 20 times. (404 means that the image was built without the
      page; images from CI have it.)
- [ ] The request without the final empty line is still answered, after about
      0.2 seconds.
- [ ] Over the network, `connect` and the `wc` and `wf` commands are refused
      while the setup network is closed.

### 1.5 Memory under load

```sh
for i in $(seq 200); do curl -sf -o /dev/null http://$ip:8080/version || echo failed; done
```

- [ ] No request fails.
- [ ] `sysinfo` afterwards: free memory is about what it was before, and does
      not keep falling when the loop is run a second time. Before ______,
      after ______, after the second run ______

`stats` on the console tells more: free memory, the lowest it has been, the
largest piece, and how many bytes of its stack each task has never used. Run it
after 1.1 to 1.4 and the loop above, and again at the end of 1.9.

| Task | Stack | Never used, in the emulator | On the board |
|---|---|---|---|
| `lanot_server` | 8192 | 5300 | |
| `net` | 4096 | 2172 | |
| `console` | 6144 | 4408 | |
| `events` | 4096 | 2252 | |

- [ ] Every task has at least 500 bytes left. The other tasks belong to ESP-IDF;
      write down any that is below.
- [ ] Lowest free memory: ______ Largest block: ______ (The emulator had 154 kB
      and 110 kB, without real WiFi.)
- [ ] `printf 'stats\r\n' | nc -u -w1 $ip 9195` gives the same line.
- [ ] The log says `power save off` once, and never `wifi:pm start, type: 1`,
      which is modem sleep.
- [ ] An hour after the start, without touching the access point, the end of
      `stats`: disconnects ______ reason ______ connected for ______ s,
      `wr` ______ `wb` ______ `wx` ______ dBm. With none, turn the access point off and on: `wd` goes
      up by 1, `wy` says `200 beacon timeout` and `wt` starts from 0. If they
      go up by themselves, see
      [A device keeps dropping off](../src/firmware/components/prometheus_net/README.md#a-device-keeps-dropping-off).

### 1.6 Network going away

- [ ] Router or access point off for 10 minutes, then on: the board
      reconnects, and no setup network appeared in the meantime.
- [ ] Power the board up with the router off: the setup network opens after
      about 30 seconds. Turn the router on: the board connects.
- [ ] `forget` on the console erases the stored network and opens the setup
      network.

### 1.7 `die` and `reset`

- [ ] `die` stops the servers (the `curl` commands fail) while the console
      still answers.
- [ ] `reset` restarts the board and the servers answer again.
- [ ] `reset` sent over the network (`printf 'reset\r\n' | nc -u -w1 $ip 9195`)
      to a board without a key answers `Refused: this device has no key yet`,
      and the board does not restart. Part 9 tests signatures.

### 1.8 Existing clients

- [ ] `test/clients/nodetest.py` against the board. Commands of devices that
      are not connected are missing from `cap`, so expect those calls to fail.
      The script has a fixed address in it. On simulated devices it works, see
      `src/firmware/test/client_test.py`.
- [ ] `NodeTestUdpClient(...).dsb.value()` with a DS18x20 connected gives the
      temperature, and not `None` or the answer to another command.
- [ ] `src/gui/html5ui/index.html` pointed at the board shows the nodes.

### 1.9 Drivers on a breadboard

The drivers have only run against simulated devices, so each one here is a
first contact. Do them one device at a time; none of them is needed for 1.1 to
1.8. Connect 3.3 V and ground. I2C is SDA on GPIO 21 and SCL on GPIO 22, with
pull-ups (most modules have them). After connecting something, type `rescan`
and then `cap` on the console: the commands of the device should be in the
list.

- [ ] Nothing connected: the board starts, logs "not connected" for each
      device, and `b1` still works.
- [ ] **SSD1306** (I2C 0x3c): with nothing else connected, the display shows
      the version within two seconds after `rescan`.
      `sst text=Hello&x=0&y=10` answers `Hello` and shows it.
- [ ] **DHT11**, data on GPIO 27 with a pull-up: `dv` answers like `23c40`.
      Unplug it: `timeout`.
- [ ] **DHT22**, data on GPIO 27: needs a `[Dht22 dht22]` section with
      `prefix = e` and `pin = dht0` in `nodetest.conf` instead of Dht11, and a
      rebuild. `ev` answers like `23.4c40.1`.
- [ ] **DS18B20**, data on GPIO 26 with 4.7 kΩ to 3.3 V, not on parasitic
      power: `sv` answers like `23.0625`. Two sensors give two values with a
      comma.
- [ ] **DS1307** (a 5 V module: check that its pull-ups do not go to 5 V):
      `dsv value=2026-12-24T12:00:00Z`, then `dsv` counts on, also after a
      power cut.
- [ ] **ADS1115**: `adv` answers four numbers. A channel on 3.3 V gives about
      26400.
- [ ] **BMP280** at 0x76: `bmv` answers temperature, pressure in Pa (about
      100000) and altitude. This driver was not compared against the Python
      one, so check the numbers against another thermometer.
- [ ] **HDC1080**: `hdv` answers temperature and humidity.
- [ ] **CCS811**, WAKE to ground: `ccv` answers `None` at first, then like
      `400 0`.
- [ ] **Nano** at 0x08 (5 V: needs a level shifter): `nado pin=4&value=1` sets
      the pin, and `nadi pin=4` answers `True` or `False`.
- [ ] **NeoPixel**, data on GPIO 25, with `enabled = true` in `nodetest.conf`
      and a rebuild: `psp pixel=0&r=20` is red.
- [ ] **MAX7219**, CLK 18, DIN 23, CS 19, with `enabled = true` and a rebuild:
      shows `init`. `mat text=Hi` shows `Hi`, and `mab value=5` is brighter.
- [ ] Unplug an I2C device and type `rescan`: its commands are gone from
      `cap`.
- [ ] **Values on the display** (`LocalEvents`): connect a sensor and type
      `rescan`. Its values are on the display within 5 seconds, and nothing is
      written on top of something else.
- [ ] After a restart: `init`, the version for 3 seconds, then the values.
- [ ] Set `interval = 5` under `[LocalEvents events]` in `nodetest.conf` and
      rebuild. Breathe on the sensor: the values change. The clock moves on by
      about 5 seconds each time.
- [ ] With that image, send commands while the display is updated. Longest time:
      ______ (about 25 ms more than usual is expected)

      ```sh
      for i in $(seq 300); do curl -s -o /dev/null -w '%{time_total}\n' http://$ip:8080/version; done | sort -n | tail -3
      ```
- [ ] Unplug a sensor without `rescan`: its line is gone after the next update.
      Unplug the display for more than 5 seconds: the log says once that it does
      not answer. Plug it in: it shows values again by itself.
- [ ] **Setup network on the display:** type `setup` on the console. Within 5
      seconds the display shows a QR code with the password next to it. After 10
      seconds it shows the same name and password as the console, and
      `192.168.4.1:8080`, and then they take turns. All of it can be read, and
      nothing is cut off.
- [ ] **QR code:** scan it with the camera of a phone, which offers to join the
      network and does so without typing. Android: ______ iPhone: ______ If it
      does not work, note the distance, and whether it is better in a dark or a
      bright room: ______
- [ ] A phone can join with what the display says, and open that address.
- [ ] Send credentials from the phone. When the board has connected, the
      password is gone from the display within about a second, and the values
      come back. The same when the setup network closes after 5 minutes.
- [ ] Start with the access point off: after five failed attempts the setup
      network opens, and the display shows the password. Is that acceptable
      where the board will be? If not, use `setup = false`: ______
- [ ] `setup = false` and a rebuild: the display keeps showing the values while
      the setup network is open.
- [ ] `enabled = false` in that section and a rebuild: the display stays at
      `init`, also while the setup network is open.
- [ ] With a DS18B20 connected, read it in a loop while the 200-request loop
      from 1.5 runs: the readings stay valid. (1-Wire is bit-banged, and its
      timing with WiFi traffic is untested.)

## Part 2: other chips (only if you have the boards)

The `esp32c6` and `esp32s31` images are built in CI (`nodetest-esp32c6`,
`nodetest-esp32s31`) and have never been started. Their board profiles are
placeholders, so check the LED and ADC pins in `src/firmware/boards/` against
the board first.

- [ ] The image boots and the console answers `cap`. On these chips the
      console may be on the USB-Serial-JTAG port.
- [ ] ESP32-C6: the boot log shows `partition ota_0 at 0x20000, 1984 KiB`, and
      no line about a `modules` partition. This chip has a table without it.
- [ ] 1.1 to 1.4 above. On ESP32-S31 the ADC goes through the calibration
      driver, and full scale (4095) means 2 V.

## Part 3: MicroPython v1.29.0 (on `main` since pull request 38)

Build the firmware the usual way (`tools/micropython-make.sh` or the release
workflow); neither has been run end to end after the update, so a build failure
here is also a result.

- [ ] Flash size of the ESP8266 boards: `esptool --port <port> flash-id` says
      4MB on both the Lolin and the NodeMCU. (This decides whether they can
      move to the C/C++ firmware later; 1 MB boards cannot.)
- [ ] ESP8266 (`NODEMCUESP12E`): boots, joins the network, and answers on
      UDP/TCP 9195 and HTTP 8080 as before. Write down `gc.mem_free()` after
      boot: ______
- [ ] ESP8266 without a stored network: the access point comes up and accepts
      `connect`.
- [ ] ESP32 (`NODEMCU32S`): boots and joins the network.
- [ ] ESP32 I2C: `scan` and `rescan` find the connected devices. MicroPython
      1.29 on ESP-IDF 5.5.2 uses the new ESP-IDF I2C driver by default, so
      this is the most likely place for a difference.
- [ ] `ESP32_MICROWSH_C6`, if you have the board: boots. Its application
      partition is 96% full.

## Part 4: MicroPython bug fixes (open pull requests 34 and 35)

These need firmware built from the pull request branches, so they can wait
until the pull requests are reviewed.

- [ ] ESP8266 and ESP32: HTTP requests, and TCP connect, command, disconnect a
      few times, while watching free memory.
- [ ] One bad datagram does not stop the device:
      `printf '\377\r\n' | nc -u -w1 <ip> 9195`, then a normal `version`
      command still answers. On `main` this is expected to stop the server
      loop.
- [ ] DS18x20: a normal reading, and `timeout` with the sensor unplugged.
- [ ] Pull request 35: `curl http://<ip>:8080/schema` returns complete JSON on
      an ESP8266 and on an ESP32.

## Part 5: web UI and hub

So far these have only run against a simulated device.

### 5.1 The page of the device

With the board from part 1 on the network, open `http://<ip>:8080/` in a browser.

- [ ] The page shows the LED switch, the ADC value and the network status, and
      the switch turns the LED on and off.
- [ ] Load the page again: in the developer tools of the browser the request for
      `/` got 304.
- [ ] Open it on a phone and a computer at the same time: both keep updating.
- [ ] The same on an ESP8266 (part 6), which serves two HTTP connections at a
      time. How long the first load takes there: ______

### 5.2 WiFi setup from a phone

The simulator has been through all of this, but it has no radio. What is new here is the phone, and what happens to its
connection when the board changes channel. Do it once with an Android phone and once with an iPhone if you can. Start
each time with `forget` on the console, and leave the console open.

- [ ] Note the channel of your own network, and whether it is 2.4 GHz: ______ The setup network probably starts on channel 1,
      so another channel is the interesting case.
- [ ] Join the setup network. The phone may say that there is no internet: stay connected. Does it stay by itself, or
      switch back to mobile data? ______
- [ ] Type `http://192.168.4.1:8080/`. The setup page opens, with "WiFi setup" at the top. If it does not load, turn mobile
      data off and try again: ______
- [ ] **Does the phone stay on the setup network during a scan?** The page starts one when it opens, and "Scan" starts another.
      Press it five times, each time after the last one has finished, and look at the WiFi symbol and at the console, which
      logs a station that leaves: ______ If the phone falls off, does it come back by itself, and does the page then show
      the list? ______
- [ ] "Networks in range" has your network, at 2.4 GHz, once, with near ones first. Seconds from "Scan" to the list: ______
      Networks in the list: ______ (at most 20)
- [ ] Picking a network fills in its name, on Android and on iPhone. Another name can be typed over it.
- [ ] `wa` on the console, then `wn` a few times: `None`, then the names. `stats` before the first scan and after it: ______
      The lowest free memory during it: ______
- [ ] Press "Scan" and then "Connect" at once, with the right password: it connects as without the scan.
- [ ] After "Connected", and on your own network later, `wa` and `wn` answer `Only available in setup mode`.
- [ ] `setup` on the console while the board is on your network, then `wa` and `wn`: the list comes, and the board stays
      connected.
- [ ] "Device functions" shows the board, with "Set up WiFi" at the top to go back. The LED switch works.
- [ ] A name that does not exist: after about ______ seconds the page says that there is no such network. Could the phone
      stay on the setup network meanwhile? ______
- [ ] Your network with a wrong password: the page says that the password was not accepted, the name is still filled in, and
      the password field is empty.
- [ ] The right password. **Look at the clock:** does the page show "Connected" and the address before the setup network
      closes, 10 seconds after the console says `connected, ip`? If the phone fell off, did it join again in time? ______
- [ ] The address on the page is the one that `wi` answers on the console.
- [ ] The page still shows the address after the setup network has gone and the phone is back on its own network. The link
      opens the page of the device.
- [ ] Repeat, and turn WiFi off on the phone right after "Connect": the page says that the device does not answer, and
      what to do. The board can then be found in the list of the router as `nodetest`.
- [ ] The phone does not offer to save the password, or if it does: which browser? ______
- [ ] The history of the browser has no address with the password in it, and the console never shows it.
- [ ] `setup` on the console while the board is on your network, and the page of the device open from there: within 5 seconds
      it shows "Set up WiFi", and "Forget" on the card of the network. After 5 minutes, both are gone, and the card tells
      how to open the setup network.
- [ ] `setup` once more, and "Forget" on the page: the board leaves your network, the page says that it does not answer, and
      the console shows the setup network.
- [ ] Wait more than 5 minutes on the form before sending it: the setup network has closed, and the page says that the device
      does not answer.
- [ ] The same on an ESP8266, if you do part 6: the setup page loads, and the whole way through once.

### 5.3 Hub

With the same board, start the hub as described in
[`src/hub/README.md`](../src/hub/README.md), with the board's address in its
device list.

- [ ] The hub lists the board, and its page shows the LED switch, the ADC
      value and the network status.
- [ ] The switch turns the LED on the board on and off.
- [ ] Unplug the board: the page says the device does not answer. Plug it in:
      the page recovers by itself.
- [ ] The page is usable on a phone.
- [ ] With an SSD1306 connected: a text with spaces and `æøå` typed in the
      page arrives on the device as written (what the display shows depends on
      its font).

### 5.4 Discovery in the hub

So far this has only found programs on one computer. Take the board out of `devices` and turn on discovery for its network,
with a `stateFile`, as in [`src/hub/README.md`](../src/hub/README.md#discovery), and open the page of the hub.

- [ ] The ESP32 is under "Found on the network" after the first scan. How many of five scans (restart the hub) find it: ______
- [ ] A MicroPython device is found as well: ______ Its page says that it is too old for the page or does not answer, which is
      expected.
- [ ] Nothing that is not one of these devices is there: ______
- [ ] "Add" with a name moves it to the devices, with the right address, chip, board and version, and "Online".
- [ ] The page of the board opens from there and the switch works. That is still so after a restart of the hub.
- [ ] Unplug the board for more than three scans: it stays in the list as "Not responding" with when it was last seen, and
      comes back.
- [ ] "Forget" asks first. After it the board is under "Found on the network" again, and an open page of the board says that the hub
      does not have it.
- [ ] The same on a phone: ______
- [ ] The console of the board never shows "too many attempts from one address".
- [ ] Hub in Docker with its normal network: the board is found.
- [ ] Hub in Kubernetes without host networking: the board is found. Which network plugin, and whether a `NetworkPolicy` was
      needed: ______
- [ ] In Kubernetes with a volume for `stateFile`: the approval is still there after the pod was replaced.

### 5.5 Updating a device through the hub

Do 6.6 (ESP8266) or part 7 (ESP32) first: they test the update itself, and this only where it comes from. The hub needs a
[catalogue](../src/hub/README.md#updates-from-the-hub), and the device the [address of it](../src/firmware/components/prometheus_ota/README.md#the-address-on-the-device), as in
[`src/hub/deploy/README.md`](../src/hub/deploy/README.md#firmware-images). Start the first one with
the serial console or with `src/firmware/tools/send_command.py`, and then [one from the page](#from-the-page). Do not commit the address.

For each, with an image one commit newer than the one on the device:

| | ESP8266 | ESP32 |
|---|---|---|
| `curl -I` of the address, from the network of the device and without a login: 200, and the right `Content-Length` | [ ] over `http://`, no redirect | [ ] over `https://` |
| The same host and port with `/hub/v1/devices` instead: not the list, but 404 or the login | [ ] | [ ] |
| `-add-firmware` prints the device, the chip, the board and the version, and `signature: valid` | [ ] | [ ] |
| `/hub/v1/devices` in the browser: the device has `firmware` with `newer` | [ ] | [ ] |
| `ota`: it is fetched and restarts. Seconds: | [ ] ______ | [ ] ______ |
| `ot` says `True` and then `False`, and the hub has `same` within half a minute | [ ] | [ ] |
| Nothing for the board, after `-remove-firmware`: `oe` says `the server answered with status 404`, and the device goes on | [ ] | [ ] |
| The older image in the catalogue: the hub has `older`. The ESP8266 refuses it, the ESP32 installs it | [ ] | [ ] |

- [ ] ESP32: the log shows no error about the certificate. Which one the gateway uses, and the chain (`openssl s_client
  -connect <host>:443 -servername <host>`): ______
- [ ] ESP8266: the console shows that only the trailer was fetched for `already installed`: it takes about a second.

#### From the page

The page of the hub has only updated made-up devices. With a newer image in the catalogue, open the page of the device there:

| | ESP8266 | ESP32 |
|---|---|---|
| The list says "Update to" the version, and "Firmware images" has the image with its signature | [ ] | [ ] |
| Without the key in this browser, "Update" leads to the field for it | [ ] | [ ] |
| After "Update" and the confirmation: | [ ] "fetching, without answers" with a clock, for ______ s | [ ] a percentage that counts up |
| It ends with "Updated", without a reload, and the header has the new version. Was "on trial" seen? | [ ] ______ | [ ] ______ |
| Reload the page in the middle of another one: it goes on | [ ] | [ ] |
| An image that crashes (6.6 C, part 7): "Undone", with the old version | [ ] | [ ] |
| Pull the plug during the download, and put it back: "Not updated" | [ ] | [ ] |

- [ ] Leave the plug out: the page gives up, after 12 minutes for the ESP8266 and 5 for the ESP32, and "Look again" works after it is back.
- [ ] An image on the device without `url`: the page says that the configuration has none, and the button goes away.
- [ ] One of them on a phone, with the screen off for a while in between: ______
- [ ] One of them with a screen reader. Which one, and was it too much or too little: ______

### 5.6 A release

After [the setup](firmware-release.md#setting-up-the-signing) is done, with both public keys committed, and v0.3.0 is tagged. Needs 5.5 first.

- [ ] Before the tag: a dry run of the workflow "Release" on `main` is green, and its artifact `assets` has 11 `.full.bin` and 11 `.unsigned.bin`.
      It did not ask for approval, and the jobs `sign` and `release` were skipped.
- [ ] The tag builds everything, and then the job `sign` waits for approval. There is no release or draft yet.
- [ ] A `.full.bin` from the artifact `assets` over USB: `version` says exactly `v0.3.0`, and `oh` `False` until `ou url=...`.
- [ ] After the approval: `sign` names `lanot-ci.pub.pem` for all 11 images, and there is no part of the key in its log.
- [ ] The release is published and is the latest one. It has 11 `.ota.bin`, 11 `.full.bin`, no `.unsigned.bin`, and `sha256sum -c SHA256SUMS` accepts all files.
- [ ] The hub has all 11 images in `/hub/v1/firmware`, and no `problems`. Hours it took: ______
- [ ] A device with an older image and the keys gets it from the hub. An unsigned image is refused with `not signed`, on an ESP32 too.

With the reserve key, once, for a later version, so that it is known to work before it is needed:

- [ ] Reject the approval: `release` is skipped, and there is no release. `release.py draft` makes the draft. The hub does not offer anything from it.
- [ ] `release.py publish --check` before signing refuses. After `sign` with the reserve key it accepts.
- [ ] After `publish`, a device with the image from CI installs the one that is signed with the reserve key.

## Part 6: C/C++ firmware on an ESP8266 (Lolin and NodeMCU)

Boot, WiFi and the servers have run on one NodeMCU. The buses and drivers in 6.5 have never run on this chip. It replaces MicroPython on the board, so use one that can be spared. What it does and does not have is in
[`src/firmware/esp8266/README.md`](../src/firmware/esp8266/README.md).

### 6.1 Flash

- [ ] `esptool --port <port> flash-id` says 4MB. **Stop here if it does not**, the layout needs 4 MB.
- [ ] Optional, to be able to go back: `esptool --port <port> read-flash 0 0x400000 backup.bin`. The file has the WiFi
      password in it, so keep it to yourself.
- [ ] Get `nodetest-esp8266.bin` from the artifact `nodetest-esp8266` of the "Firmware build" run, or build it. One image fits
      both boards. `nodetest-esp8266-lanot-pcb-rev-c.bin`, in the same artifact, is for a NodeMCU in the carrier board.

```sh
esptool --chip esp8266 --port <port> erase-flash
esptool --chip esp8266 --port <port> write-flash 0x0 nodetest-esp8266.bin
```

### 6.2 Boot and console

Terminal at 115200 baud. Some garbage at the very start is the boot ROM, at 74880 baud. If there is nothing else, look at
it at 74880: the ROM prints why it restarted, and a line `rst cause` that repeats means that the image does not start.

- [ ] The log shows `partition ota_0`, `board nodemcu-esp12e, 16 modules configured`, "not connected" for each device, and no error
      lines. Keep the whole
      log, with the setup password removed.
- [ ] Typed characters show up one at a time.
- [ ] `uname` answers a line starting with `esp8266 NodeTest`; `cap` and `version` answer.
- [ ] `b1` switches the blue LED **on** and `b0` off. The other way round means that `inverted` is wrong for this board.
- [ ] `ar` answers a number from 0 to 4095: near 0 with A0 connected to GND, near 4095 with it at 3.3 V (on a bare module
      1.0 V is the limit). Try it before WiFi is connected and after.
- [ ] `uptime` goes up as a clock does.
- [ ] `reset` answers, then the board restarts.

### 6.3 Network and servers

- [ ] The console shows the setup network and its password, and a phone can join it. It is WPA2 only on this chip.
- [ ] **The scan, with a phone on the setup network:** `stats`, `wa`, then `wn` until it is no longer `None`, and `stats` again.
      Seconds it took: ______ Networks: ______ Free before, lowest, and free after: ______ Did the phone stay on the setup
      network? ______ Do it five times: free memory comes back to where it was, give or take the 700 bytes of the list.
- [ ] The same from the setup page: the list comes, and "Scan" and then "Connect" at once still connects.
- [ ] `connect <ssid>:<wrong password>`: `we` says `wrong password`, and the setup network is still there.
- [ ] `connect <ssid>:<password>`: `wm` says `connected`, `wi` the address, and the router shows the name of the device.
- [ ] After `reset` it connects by itself.
- [ ] Writing the image again without `erase-flash` keeps the credentials.
- [ ] The commands in 1.4, with the same results. Only 1 TCP and 2 HTTP connections are served at a time.
- [ ] Router off for 10 minutes, then on: it reconnects. `forget` opens the setup network.

### 6.4 Memory

`stats` on the console prints them all. Without the drivers it was 22,040 free and 17,212 at the lowest. With them, about 17,900
and 13,000 are expected with nothing connected, and 16,400 and 11,500 with everything. After `die` about 7 kB more is free.

| When | Free | Lowest |
|---|---|---|
| The log line `start` | | |
| Setup network open, one phone on it | | |
| Connected, setup network closed, nothing else going on | | |
| During the loop in 1.5, twice | | |
| An hour later | | |

- [ ] No request in the loop fails, and free memory comes back to where it was.
- [ ] While a TCP connection is open: `curl http://$ip:8080/schema/v2` in two terminals at once, repeatedly.
- [ ] `stats` after all that: the unused stack of `console`, `net`, `events` and the server task. Under 500 bytes is too little.

### 6.5 Buses and drivers

**Nothing here has run on this chip.** The timing is computed, not measured. Do one device at a time, with the power off while
connecting. Only 3.3 V on the data pins; a DS1307 module or a Nano at 5 V needs a level converter. The pins, with the
names on the board:

| | NodeMCU or D1 mini on a breadboard | Carrier board, image `lanot-pcb-rev-c` |
|---|---|---|
| I2C SDA, SCL | D2, D1 | D2, D3 (headers I2C) |
| DHT | D6 | D6 |
| 1-Wire | D7 | D1 |
| NeoPixel | D5 | D4 (header WS2812) |
| MAX7219 CLK, DIN, CS | D5, D7, D0 | D5, D7, D8 |

The carrier board has no pull-ups for I2C, 1-Wire and DHT. Use modules that have them, or add 4.7 kohm to 3.3 V.

After connecting something: power on, `rescan`, then `cap`. The commands of the device are in the list. After each device, `stats`:

| With | Free | Lowest | Unused stack: `lanot_server` | `console` | `events` |
|---|---|---|---|---|---|
| Nothing connected, WiFi connected | | | | | |
| SSD1306, after the first values on it | | | | | |
| Everything you have connected | | | | | |
| The same after an hour with the loop in 1.5 | | | | | |

- [ ] **Nothing connected:** it starts, "not connected" for each device, and `b1` still works. The start takes some seconds
      longer than before, because it asks the DHT twice.
- [ ] **SSD1306:** the version within two seconds after `rescan`. `sst text=Hello&x=0&y=10` answers `Hello` and shows it, without
      stray pixels. Then `rescan` 20 times: it stays in `cap`.
- [ ] Unplug SDA while it shows values, and `sst text=Hello`: no answer, and `b1` works at once after it. Plug it in again: the next
      `sst` works, without a restart. The same with SCL connected to GND for some seconds: the log says that it does not
      answer, and the board does not restart.
- [ ] Press reset 20 times while the display is being drawn (`interval = 5`, see 1.9). It is found every time. A device that was cut off
      in the middle of a byte has to be freed by the clocks at the start of the next transfer.
- [ ] **DS1307, ADS1115, BMP280, HDC1080, Nano:** as in 1.9.
- [ ] **CCS811**, which holds the clock low when it needs time: as in 1.9. No timeouts in the log over 10 minutes.
- [ ] **DHT11** (`dv`), then **DHT22**: `enabled = false` for `Dht11` and remove it from `Dht22`, rebuild, `ev`. Read it 50 times, 2 seconds
      apart, first with nothing else going on and then with the loop in 1.5. Failed: ______ and ______ of 50. A few with
      traffic are expected. A wrong value is a bug.

      ```sh
      for i in $(seq 50); do curl -s http://$ip:8080/api/dht11/value; echo; sleep 2; done | sort | uniq -c
      ```
- [ ] **DS18B20**, 4.7 kohm to 3.3 V, not on parasitic power: `sv`. Two sensors: two values. Then in a loop with the loop in 1.5
      beside it, 100 times. Failed: ______ An 85 is a sensor that was not asked to measure.
- [ ] **NeoPixel**, `enabled = true` and a rebuild; on the carrier board also `enabled = false` for `Led`. `psp pixel=0&r=20` is red.
      On the carrier board the blue LED of the module is now on; that is expected.
- [ ] **WiFi under NeoPixel:** set `count` to the number of LEDs, 8 or more if you have them. Change the colour in a loop while
      another terminal pings the board and a third runs the loop in 1.5:

      ```sh
      for i in $(seq 1000); do curl -s "http://$ip:8080/api/neopixel/set_pixel?pixel=$((i % 8))&r=$((i % 30))&g=5&b=0" >/dev/null; done
      ping -i 0.2 -c 500 $ip
      ```

      Ping lost, without and with the loop: ______ and ______ LEDs that flicker or show another colour: ______ Commands that
      failed: ______ Disconnects in the log: ______
- [ ] **MAX7219**, `enabled = true`, and `enabled = false` for `Ds18x20` except on the carrier board: `init`, and `mat text=Hi`. The
      header of the carrier board has 3.3 V, and the chip is specified for 4 V or more. If it is dark, give it 5 V.
- [ ] **One pin twice:** with both `Ds18x20` and `MAX7219` enabled (carrier board: `Led` and `NeoPixel`) the log has a line `GPIO … is used
      twice`, the second one does not start, and the rest works.
- [ ] **`LocalEvents`**, the setup network on the display and its QR code: as in 1.9.
- [ ] No line about the task watchdog and no restart during all of this.

Only on the carrier board:

- [ ] It starts from power off with everything connected, 10 times. If the console stays silent, unplug the I2C devices, then
      the SPI header: something held D3 low or D8 high. Which: ______

With a logic analyser or a scope, if you have one:

- [ ] I2C at 400 kHz: clock low for at least 1.3 us and high for at least 0.6 us. Frequency: ______ SDA does not change while SCL is
      high, except at start and stop.
- [ ] 1-Wire: the low part of a read is 6 to 7 us. Of a 0 it is 60 to 65 us.
- [ ] NeoPixel: a 0 is high for 0.22 to 0.38 us and a 1 for 0.58 to 1.0 us, and a bit takes 1.2 to 1.5 us. Longest low time between two LEDs
      with WiFi traffic: ______ us. Over 5 us the data starts over.
- [ ] Interrupts off: the time from the first to the last edge of one LED is 30 to 32 us.

### 6.6 Updates over the network

None of this has run on a chip. Do it with the devices of 6.5 connected, the display too, since that leaves the least memory. Keep the USB cable connected: the serial console is the only thing that answers during an
update, and the way back if something fails. The commands for the key, the build and the signature are in the
[README](../src/firmware/esp8266/README.md#what-the-owner-does).

Preparation. A is the image to start from. B, C and D are updates, each with one more commit than the one before, so that
their versions are in order (`git describe --tags --match 'v[0-9]*' --exclude '*-*'` tells):

| Image | What is in it |
|---|---|
| A | The code as it is, with the key. After flashing: `ou url=http://<computer>:8000/fw.ota.bin` on the console |
| B | The same, one commit later |
| Other | B for a board that the device does not have: `-DLANOT_BOARD=lanot-pcb-rev-c`, or `nodemcu-esp12e` if it has that one |
| C | `abort();` right after `prometheus::ota::start_trial();` in `src/firmware/esp8266/main/app_main.cpp` |
| D | Without the abort, but with `return;` as the first line of `start_network()` in the same file, so it never gets a network |

Serve the folder with `python3 -m http.server 8000`, which cannot send a part of a file, and once with a server that can, nginx
for example. `cp B.ota.bin fw.ota.bin` publishes B. Do not commit C and D to the repository.

- [ ] **The stored address:** `ou` says `none` on a new device, and `oh` `False`. Afterwards `oh` says `True`. After `ou url=...` it says `stored on the device`, and the console shows the
      address with the names filled in. The same after `reset`, after an update and after `forget`. `ou url=https://192.0.2.1/x` is
      refused, and the old one stays.
- [ ] Over the network, on a device without a key: `/api/ota/source?url=http://192.0.2.1/x` answers 403. On the setup network, the page
      stores one with "Source".

- [ ] **Without a key**, with the image from CI: the log says `updates over the network are off: this image has no public
      key`, `ota` answers `Updates are off, this image has no public key`, and `oe` says so too.
- [ ] Flash A over USB. The log says `updates over the network have to be signed, 1 key(s)`. `ota` with nothing at the address:
      `oe` says `the server answered with status 404`, and the servers answered all the time.
- [ ] Publish A: `oe` says `already installed`, and `ov` its version. Seconds from `ota` to `idle`: ______
- [ ] Publish B unsigned (`ota_image.py pack`), then B signed with another key, then B with one byte changed in the middle.
      `oe` says `not signed`,
      `signed with an unknown key`, `wrong checksum`. After each, the device runs A, and after the last its servers come
      back by themselves within 10 seconds. A minute has to pass between two attempts.
- [ ] After the changed one: `reset`. It starts A.
- [ ] Publish Other, signed with the right key. `oe` says `the image is for another board: lanot-pcb-rev-c, not
      nodemcu-esp12e`, or the other way round, and `ov` the version of B.
- [ ] After that: `stats` shows the same tasks and about the same free memory as before `ota`, `lanot_server` still runs, and
      the servers answered all the time. The log has no line about stopping the servers.
- [ ] `ou url=http://<computer>:8000/lanot-nodetest-{target}-{board}.ota.bin`: the log of the web server shows a
      request with `esp8266` and the name of the board in it.

**The update to B.** On the serial console:

| `stats` | Free | Lowest | Notes |
|---|---|---|---|
| Before `ota` | | | |
| `om` says `connecting` | | | Unused stack of `ota`: |
| `om` says `downloading`, `op` around 50 | | | `lanot_server` is gone. Unused stack of `ota`: |
| `om` says `verifying`, if you are quick enough | | | Unused stack of `ota`: |
| After the restart, on trial | | | |
| Two minutes later, confirmed | | | |

- [ ] **The memory at the signature check, the measurement that decides.** All devices and the display connected, the loop in 1.5 in another
      terminal, then `ota`. The tightest moment is the first check, while `om` says `connecting` or just after. Expected: about 4,900 bytes
      free without requests, and about 100 if the largest dip seen so far comes at that moment. The lowest that
      the log line `update: ... lowest ...` has: ______ bytes. **The limit is 3,000.** Under it, the next step is to **stop the display
      task during an update**, which gives about 3,200 back. `[LocalEvents events]` stays in the configuration. To see
      what that would give, once without `[LocalEvents events]`: ______
- [ ] The display goes on showing values during the download, and is right after a failed update too.
- [ ] The log line `update: ... bytes of stack never used`: ______ and lowest memory: ______ **Under 500 bytes of stack or 3 kB of
      memory is too little.**
- [ ] No watchdog reset and no `rst cause` during the download. Seconds it took: ______ and `verifying`: ______
- [ ] After the restart: `partition ota_1`, `new image on trial, start 1 of 3`, and a minute after it has its address
      `new image confirmed: it is on the network`. `version` says B. The WiFi credentials are still there.
- [ ] `ota` within that first minute is refused with `The running image is still on trial`, and `ot` says `True`. After the
      line `new image confirmed` it says `False`, and also after `reset`.
- [ ] `reset` after that: no line about a trial.
- [ ] Publish A again: `the image is older than the running one`, and the servers keep answering.
- [ ] The same update once more with the other kind of server, from A flashed over USB. The first step is shorter.

**Failures during the download**, from A, with B published:

- [ ] Power off at about half: it starts A, `oe` says `none`, and `ota` works again.
- [ ] Stop the web server at about half: `oe` says that the connection was lost or the download cut off, and the servers
      come back. `stats` before and after: free memory is the same, give or take 200 bytes. Do it five times.
- [ ] Router off at about half, for a minute: the same, and it reconnects.

**Going back:**

- [ ] Publish C and send `ota`. The log shows `start 1 of 3`, a crash, `start 2 of 3`, a crash, `start 3 of 3`, a crash, then
      `going back to the previous image`, and the image from before. `oe` says `the last update did not work and was undone`,
      and `ov` the version of C.
- [ ] `reset`: `oe` still says so, and it is not on trial.
- [ ] The same with C, but pull the power for some seconds after the first crash. The count goes on.
- [ ] Publish D. It says `start 1 of 3`, and `the new image does not get anywhere, restarting` after 15 minutes. Leave it
      alone: the previous image is back after about 45 minutes. Or type `reset` three times to have it at once.
- [ ] Publish B, and switch the router off when the device restarts. After about 11 minutes it is confirmed with `the
      network is not there, and the setup network worked`.
- [ ] While an image is on trial, flash A over USB without `erase-flash`: it runs A and is not
      on trial. `oe` says that the update was undone, which it was.

## Part 7: updates over the network on the ESP32 chips

Needs a web server with HTTPS and a publicly issued certificate. Tell the device
with `ou url=<address>` on its console. `ota.bin` below is
`build/esp32/lanot-nodetest-esp32.ota.bin` from a second build with another
version. See `src/firmware/components/prometheus_ota/README.md`.

- [ ] `ota` answers `Update started`, `op` counts up, and `om` ends with
      `restarting`. Other commands still answer meanwhile. Time it took: ______
- [ ] After the restart the log says that the new image is confirmed, and
      `version` and `ov` show the new version. WiFi credentials are still there.
- [ ] With the router off right before the restart, `ot` on the serial console says `True`. Router on: `False` as soon as the log
      says that the image is confirmed.
- [ ] `ota` again: `oe` says `already installed`. A third one right after is
      refused because it is too soon.
- [ ] Power off in the middle of a download: the board starts the old image.
- [ ] Publish an image, switch the router off right after the restart, and press
      the reset button within 10 minutes: the board goes back to the old image
      and `oe` says that the update was undone.
- [ ] `sysinfo` during a download: free memory ______ (the emulator had 145 kB,
      without real WiFi).
- [ ] The log shows no watchdog messages during any of this.
- [ ] An image built with a copy of the board profile under another name, `board =` in it changed too, at the address: `oe`
      says `the image is for another board: ...` with both names, and after `reset` it runs the image from before.
- [ ] `reset_enabled = false`: `reset` and `die` get no answer over the network.

On a device with a key, sign `ota` or start these on the serial console.

## Part 8: battery node on ESP32-C6

Deep sleep, waking up, ESP-NOW and the current draw have never run on a chip, and no emulator has them. What the firmware
decides is tested on a computer; that the chip does it is what this part is for. Background and settings are in
[battery-node.md](battery-node.md).

Do 8.1 to 8.5 on a XIAO ESP32C6 on a breadboard first. `room-sensor-01a` comes after that, since its design waits for the
measurements.

You need the ESP-NOW bridge running, a second ESP32 to play the bridge if you do not want to unplug the real one, a door
contact, an AM312, a push button, and for 8.3 a meter that shows both microamperes and short peaks, such as a PPK2.

### 8.1 First start, on USB power

- [ ] Flash the CI image `room-sensor-xiao-esp32c6` (artifact of the same name) to a board without anything connected. The
      serial console over USB says for 30 seconds that the address of the bridge is still the placeholder, then the USB port
      disappears.
- [ ] Copy `room-sensor.xiao-esp32c6.conf`, set `room = test`, the address of the bridge and **`awake = 5000`**, and build it as
      in [`src/firmware/README.md`](../src/firmware/README.md#a-battery-node).
- [ ] Hold BOOT while plugging in USB and flash it. Without BOOT, how often does flashing work on a node that sleeps: ______
- [ ] With the contact on D0, the AM312 on D1 and the button on D2, all to 3V3: the log shows the version, `board
      xiao-esp32c6, room test`, a line for each sensor, `sent test_door_...` and `awake for ... ms`.
- [ ] The channel in the lines `sent ... on channel` is the one that the access point of the bridge uses: ______ and ______. One
      beside it means that the bridge was heard through a neighbouring channel, which works badly from further away.
- [ ] Longest and shortest time awake, without the 5 seconds: first start ______ door ______ button released ______

### 8.2 Behaviour

Watch the log, and the topics `espnow-bridge/test/<source>/state` at the MQTT broker.

- [ ] Door open and closed: `open` and `closed`, once each. Which pin woke the chip is in the log.
- [ ] Door opened and closed again **within the 5 seconds** that the node stays awake: the next wake-up comes at once, and the
      last message is right.
- [ ] Button: one message per press and none on release. Then with `awake = 0`, twenty short taps two seconds apart: messages:
      ______ of 20. (A tap that begins and ends while the node is awake is not seen, so this fails with `awake = 5000`.)
- [ ] PIR: `on` at the first motion. Walk around for five minutes: no more messages. Leave: `off` after one to two minutes.
- [ ] The PIR does not trigger on the node's own radio. False `on` in an hour in an empty room: ______
- [ ] The node takes the place of a MicroPython `esp32-room-*` device: same room name, and Home Assistant shows the values in the
      same entities, with no change to the bridge.
- [ ] Heartbeat: with `heartbeat = 60`, everything is sent once a minute. Real time between two over an hour: ______
- [ ] **Bridge off:** pull its plug and open the door. `no answer from the bridge`, and new attempts after about 60, 120, 240
      seconds and so on up to the heartbeat. Seconds the radio was on for one attempt: ______
- [ ] Plug it in again: the next attempt brings all states, and the latest one of the door.
- [ ] **Bridge on another channel:** change the channel of the access point. The next message arrives after a search, and the one
      after that at once.
- [ ] If your access point can be on channel 12 or 13: does the search find it there: ______
- [ ] HDC1080 on D4 and D5, `[Hdc1080 hdc1080]` enabled: `temperature` and `humidity` with each heartbeat. Unplug it: the other
      messages still come.
- [ ] Battery divider to the pad GPIO6 and `[Battery battery]` enabled: `battery` in millivolts. Compared with a multimeter:
      ______ and ______
- [ ] A day with `awake = 0`: no missing heartbeats: ______ of 48.

### 8.3 Current

`awake = 0`, `pull_down = false`, and 1 Mohm from each sensor pin to GND. The meter goes **in series with the battery lead, at
the battery pads on the back of the XIAO, at 3.7 to 4.0 V**. Not at 3V3, where the regulator would lack margin, and with USB
unplugged: a USB cable feeds the board past the meter.

| In sleep, in uA | Estimate | Measured |
|---|---|---|
| Nothing connected | 17 | |
| Door contact open | 17 | |
| Door contact closed (3.3 V over 1 Mohm) | 20 | |
| AM312 as well | 35 | |
| Battery divider as well | 37 | |
| HDC1080 as well | 37 | |
| During the hold time after motion, PIR high | | |

| Per wake-up | Duration in ms | Charge in uAh |
|---|---|---|
| One message sent (door) | | |
| No message (button released) | | |
| Heartbeat with everything | | |
| Bridge off: an attempt that fails | | |
| Power-on | | |

- [ ] The estimate assumes about 4 uAh per wake-up with a message. With the numbers above, the battery life for 3000 mAh is
      ______
- [ ] Highest peak while sending: ______ mA. It decides the regulator of `room-sensor-01a`.
- [ ] A supply that gives in: lower the voltage until the node resets when it sends. It starts, waits a minute and tries again,
      and does not go from reset to reset.

### 8.4 If the sleep current is too high

- [ ] With all sensors disconnected and `[Hdc1080]` and `[Battery]` off: ______ uA
- [ ] With the lines `antenna.enable` and `antenna.select` removed from the board profile: ______ uA. If that is lower, one of
      the two pins has to be held at a level in sleep. The radio may not reach the bridge without them.
- [ ] With the pull-ups of the I2C module removed: ______ uA

### 8.5 Updates

Read [Updating a node that sleeps](battery-node.md#updating-a-node-that-sleeps) first. **Steps marked (bridge) need a bridge that answers**:
the one of the C++ firmware, set up as in 8.7. The others are for the MicroPython bridge. Use a key made for this test and no real one.

Prepare: a configuration as in 8.1 with `heartbeat = 60` and `[Ota ota]` enabled, with `pause = 600`, `min_battery = 0`,
`allow_unsigned_images = true` and the `url` of a web server as in part 7. Do not build it in: flash the CI image, then write the
configuration, the key and the WiFi network as in [Preparing a node](battery-node.md#preparing-a-node).

- [ ] The log says `stored configuration` and the right room. (If it is the placeholder error of 8.1, the second file was not written, or was
      written before the first.)
- [ ] The topic `espnow-bridge/test/firmware/state` has the version. The MicroPython bridge prints `Unknown message format` for the
      question and goes on.
- [ ] Nothing else changes with that bridge: 8.2 still holds. The log says `the bridge does not answer questions` once per heartbeat.
- [ ] `awake = 0`, with the current meter: a heartbeat without `[Ota]`, with it, and the difference. The listening is a flat stretch at 70 to
      90 mA after the last peak of sending, **50 ms** long: ______ ms, ______ mA. Charge of a heartbeat without: ______ uAh, with: ______ uAh
      (estimate: 1.3 more)
- [ ] `listen = 200`: the flat stretch gets longer by 150 ms.
- [ ] (bridge) With no update waiting, the flat stretch ends with the answer, after ______ ms (estimate: 10).
- [ ] (bridge) An update waits: `staying awake to update to ...`, the node joins, downloads and restarts. Time awake: ______ s
      (estimate: 30). Charge: ______ mAh (estimate: 0.8). Highest peak: ______ mA. Joining alone: ______ s
- [ ] (bridge) The first heartbeat after it has the new version, and the log says `the new image is confirmed`. Press RESET: the new version
      starts again. Room, key and WiFi are still there.
- [ ] (bridge) A bridge with another key for this node: `ignored a message that is not an answer from the bridge`, and no update.
- [ ] (bridge) Wrong WiFi password: it gives up after 20 s and sleeps. The next attempt is not before 10 minutes, the one after that not before
      20.
- [ ] (bridge) `min_battery` above the voltage of the battery: `not now: the battery is too low`, and the radio is not on for longer.
- [ ] (bridge) The image for the other board at the address: refused after the download, and the old version goes on.
- [ ] (bridge) Pull the power during the download: the old version starts, and does not try again before `pause` is over.

To provoke going back, publish a new version and:

- [ ] (bridge) **Bridge away:** pull its plug when the node restarts. 6 attempts, after about 1, 2, 4, 8 and 16 minutes, then `going back to the
      previous one`, and the old version reports as soon as the bridge is there again: ______ minutes. The sleeps in between do not
      make it go back earlier.
- [ ] (bridge) **Reset on trial:** pull the plug of the bridge as before and press RESET on the node: the old version starts at once.
- [ ] (bridge) **A crash:** publish an image with `abort();` at the start of `app_main`. The old version is back after one crash, waits a minute
      without radio, and does not try again before `pause` is over.
- [ ] (bridge) Voltage at 3V3 while joining and downloading, with a battery at 3.6 V: lowest ______ V. If the node resets, `min_battery` has to be
      higher: ______ mV

### 8.6 The same on room-sensor-01a

Not before the board has been reviewed and built; see its
[README](../src/pcb/room-sensor-01a/README.md). Its serial port is J2, 3.3 V: hold BOOT, tap RESET, flash.

- [ ] It starts with the door contact closed, the PIR high and the button pressed, each in turn: none of them blocks the start.
- [ ] 8.1 and 8.2 with the image for `room-sensor-01a` and its example configuration. The log comes on J2.
- [ ] `battery` is right to 50 mV at 4.1 V and at 3.4 V: ______ and ______. A value near 0 means that the wrong image drives GPIO3.
- [ ] 8.3 with the meter in the lead to J1. In sleep, nothing connected: ______ uA. With C3 removed: ______ uA
- [ ] Lowest voltage at 3V3 while sending, with a battery at 3.4 V: ______ V. Under 3.0 V the regulator or C3 is too small.

### 8.7 Bridge and node

You need a second board for the bridge, best a NodeMCU-32S, and once each an ESP32-C6 and an ESP32-S31 if there is one. Do not use the MicroPython bridge in
daily use for this: the nodes that report to it would be missing in Home Assistant. Read
[the README of the bridge](../src/firmware/components/prometheus_bridge/README.md) first. Use keys made for this test and no real ones.

Prepare: flash the CI image `bridge-esp32`, give the board a key of its own (part 9) and a network. Its log says `the address for the nodes is ...`; that goes into
the configuration of the node from 8.5, under `[Bridge bridge]`. `n...` are commands of the bridge.

Values:

- [ ] `ns` shows the channel of the access point: ______ and ______, and `messages` goes up with each heartbeat of the node.
- [ ] `nr` has door, battery and firmware of the node with their age, on the console, over HTTP and on the page. `nv` with
      `room=test` and `source=door` follows the door.
- [ ] 100 door messages while a browser reloads the page of the bridge all the time: arrived ______, `lost` in `ns` ______ (expected: 0).
- [ ] The same without the browser, and with the bridge at the far end of the house: tries that the node needs, from its log: ______
- [ ] A MicroPython `esp32-room-*` node with the address of this bridge, on the channel of the access point: its values are in `nr`.
- [ ] `stats`: free memory ______, compared with `nodetest` on the same board ______ (expected: 17 to 20 kB less). Unused stack of the
      task `bridge` after an update of the node: ______

Questions:

- [ ] Before the node has a key on the bridge: `ns` ends in `no key for <node ID>`, and it is the right one.
- [ ] `nodekey <node ID> <key>` on the console shows stars and answers `Key stored`. From another network, `nodekey` is refused. After a restart of the
      bridge `nodekey` still says `1 of 16 keys are set`.
- [ ] `nn` has room, board and version of the node after its next heartbeat, and the last answer is `none`.
- [ ] With the current meter: the flat stretch after the last peak of sending ends with the answer. Shortest ______ ms, longest of 50 ______ ms, how
      often it lasted 50 ms: ______ (estimates: 3, 10, never). Again while the bridge sends its page to a browser: ______ ______ ______
- [ ] `nw` for the board of the node, unsigned: refused. Signed, with the version at the `url`: `ok`.
- [ ] **A whole update.** `nn` says `update` at the next heartbeat, the node joins, downloads, restarts and asks again: `nn` has the new version, and the
      node logs `the new image is confirmed`. From `nw` to that: ______ minutes.
- [ ] Restart the bridge while a version waits: `waits` after the first question, `update` after the second.
- [ ] Pull the plug of the bridge when it has said `update`, and put it back after 5 minutes: the node keeps the new image.
- [ ] **A refused update:** `nw` with a version that is not the one at the `url`, or `min_battery` too high: the node logs why, sleeps, and
      `nn` goes on to show its old version and `update`.
- [ ] Another key for the node on the bridge: no answer, and `wrong signatures` goes up.

The channel:

- [ ] Change the channel of the access point while everything runs. `ns` has the new one within 10 seconds of the bridge being back: ______ s. The next message of the
      node arrives after a search, and `nr` shows it. The one after that needs no search.
- [ ] The same while a new image is on trial: it is still kept, after ______ attempts.
- [ ] Access point off for ten minutes and on again: the bridge is back by itself, values arrive again, and an answer to a question too: ______ minutes.
- [ ] `setup` on the console of the bridge while it is connected: values go on arriving.

## Part 9: signed commands

Once on a NodeMCU-32S and once on an ESP8266. Make the key as in
[command-authentication.md](command-authentication.md#the-key), and send signed
commands with `src/firmware/tools/send_command.py`.

| | ESP32 | ESP8266 |
|---|---|---|
| Without a key, as shipped: the console says `has no key` at the start, `auth` ends in `nokey`, `reset`, `ota` and `die` over UDP, TCP and HTTP answer `Refused:` (HTTP 403), and `reset` on the console works | [ ] | [ ] |
| Phone on the setup network of a new device: the setup page scans and connects, still without a key | [ ] | [ ] |
| `key <64 hex digits>` on the console shows stars, answers `Key stored`, and `auth` ends in `key` | [ ] | [ ] |
| The device ID in `auth` is the MAC address that the router shows | [ ] | [ ] |
| With the key set, also after a restart: `reset` without a signature is refused; signed, over UDP and over HTTP, it answers `ok` and the board restarts | [ ] | [ ] |
| The same signed datagram again, before and after the restart: `Refused: number already used` | [ ] | [ ] |
| `auth` after the restart: the number is at most 64 higher than the one used, and the key is still there | [ ] | [ ] |
| Power cut right after a signed command, ten times: the number in `auth` never goes down | [ ] | [ ] |
| Setup network opened with `setup` on a connected board: `wf` from the normal network is refused, and works from the setup network | [ ] | [ ] |
| 1,000 wrong signatures in a row (a loop with `curl`): other commands still answer, a good one works at once, and the log has a line a minute at most | [ ] | [ ] |
| `stats` after that: unused stack of the server task ______ (ESP8266: about 2,100 expected), lowest free memory ______ | [ ] | [ ] |
| Page of the device: the card "Access" takes the key, "Restart device" works, and after "Remove key" it is refused with the reason | [ ] | [ ] |
| The same through the hub | [ ] | [ ] |
| A device without a key gets one from a phone on its setup network, on the card "Access" | [ ] | [ ] |
| Writing a new image without `erase-flash` keeps the key and the number | [ ] | [ ] |
| Optional, after `key none`, with your own build that has `allow_unsigned = true`: the console says `is OPEN` at the start, `auth` ends in `unsigned`, and `reset` over the network works. With the key set again it is refused without a signature | [ ] | [ ] |

## What to report back

- Which boxes failed, with the console output around the failure.
- The memory numbers from 1.1, 1.5, part 3 and 6.4 to 6.6, with the output of `stats`
  from 1.5, 1.9 and 6.4 to 6.6.
- The whole boot log of the first boot in part 1, with the setup password
  removed.
- The two tables in 8.3, and the numbers from 8.5.
