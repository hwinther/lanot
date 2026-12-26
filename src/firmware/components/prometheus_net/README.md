# prometheus_net

WiFi bring-up and provisioning, the successor of `src/core/prometheus/pnetwork.py`. The interface is
`include/lanot/lanot_net.h`: plain C, without ESP-IDF types.

| File | Content |
|---|---|
| `src/net_machine.*` | When to connect, retry, give up and open the setup network. No platform dependencies. |
| `src/net_link.*` | Disconnects: how many, when and why, with names for the reasons. No platform dependencies. |
| `src/net_scan.*` | The networks in range that a scan found. No platform dependencies. |
| `src/net_text.*` | Checks of credentials; host name, setup network name and password |
| `src/net_commands.c` | The commands below |
| `src/net_idf.cpp` | ESP-IDF: radio, NVS, and the task that runs the state machine |
| `src/net_esp8266.cpp` | The same on ESP8266_RTOS_SDK. The setup network is WPA2 only there |

## Behaviour

- With stored credentials it connects. A failed attempt is repeated after 1, 2, 4, ... and at most 30 seconds, 60 on
  battery nodes (`station_only`).
- Without credentials it opens the setup network, `<device name>-<end of the MAC address>`, WPA2/WPA3, at
  192.168.4.1.
- The setup network also opens when the stored credentials fail five times and have not worked since startup.
  This happens once per startup. While it is open, the stored credentials are still tried once a minute, unless
  someone is connected to it.
- Once connected, losing the connection never opens the setup network. Otherwise anyone who can disturb the WiFi
  could open it, and so could a restarted access point.
- The setup network closes after 5 minutes (`setup_window_s`), counted from the last time someone joined it or
  sent credentials. Without credentials the radio is then off, until a restart or `lanot_net_open_setup()`.
- The first attempt after a lost connection comes after 1 second, and then the pauses start from 1 second again.
- With `station_only`, which the [battery nodes](../../../../docs/battery-node.md) use, the setup network never opens.
- New credentials are stored after they have worked. If they fail three times, the device goes back to what it
  did before. The setup network stays up meanwhile, and for 10 seconds after, so that the new address can be read.

## Names

- The setup network is called after `device_name`, which comes from the configuration, so it is the same for every device with that
  firmware up to the end of the MAC address.
- The host name is made of `own_name` when the owner has [named the device](../../README.md#a-name-for-each-device), else of
  `device_name`. `lanot_net_set_own_name()` changes it, from the next time the device joins a network.

## Power save

`power_save` in the configuration says what the radio does between two beacons while the device is connected:

| `power_save` | The radio | ESP-IDF, and ESP8266 |
|---|---|---|
| `off`, the default | Always listens | `WIFI_PS_NONE` |
| `min` | Sleeps, and wakes for every DTIM beacon, the ones that announce broadcasts. The access point sets how often that is | `WIFI_PS_MIN_MODEM` |
| `max` | Sleeps, and wakes for every third beacon. Broadcasts can get lost | `WIFI_PS_MAX_MODEM` |

- ESP-IDF itself starts with `min`, ESP8266_RTOS_SDK with `off` (`esp_wifi_set_ps()` in `esp_wifi.h` of each).
- Asleep, the device notices data for it only at the next beacon that it wakes for, so commands take that much longer.
- **`off` costs about 50 mA on an ESP32-C6, 0.17 W at 3.3 V.** That is an estimate from two numbers of Espressif: 78 mA while receiving
  (datasheet 1.6, table 5-7, with an idle CPU), and 27.5 mA on average in modem sleep with DTIM 1 at 160 MHz (ESP-IDF 6.1.1, "Low Power
  Mode in Wi-Fi Scenarios"). On an ESP32 it is about 65 mA by the same sum: 95 to 100 mA (datasheet 5.3, table 5-4) and 31 mA.
- An unknown value is logged as an error and taken as `off`.
- It is set each time the radio starts and logged once, as `power save off`. The driver keeps it when the connection is lost.
- **With Bluetooth or 802.15.4 in use as well**, which this firmware does not do, WiFi sleeps outside its share of the time even with `off`,
  says ESP-IDF. The image for ESP32-C6 has the code for sharing the radio, because ESP-IDF turns `CONFIG_IEEE802154_ENABLED` on by itself
  there, but nothing starts 802.15.4. If the driver refuses the setting, the log says so and the old one stays.
- `lanot_net_config_t::power_save` is what counts. When it is zero, as for the [battery nodes](../../../../docs/battery-node.md), the
  driver is left alone.

## The signal

A device with mains power looks at the signal every 5 seconds while it is connected, for `lowest_rssi` and `disconnect_rssi`. The driver
has the number from the last beacon that it received, so the radio does nothing for it, and nothing is written to flash.

- It costs one short wake-up of the network task. On ESP8266 `esp_wifi_sta_get_ap_info()` copies a structure, with interrupts off for
  the length of two short copies. Neither time was measured.
- The driver gives up after 6 seconds without a beacon, so with `beacon timeout` the last sample is the last beacon that was heard.
  With other reasons it is up to 5 seconds older than the disconnect. A dip between two samples is not seen.
- Battery nodes do not look, and always answer `None`.

## A device keeps dropping off

Look at these in order:

1. **`stats`**, on the console or over the network. It ends with
   `WiFi: connected for 812 s, lowest signal -78 dBm, 2 disconnects, the last 874 s ago at -76 dBm: 200 beacon timeout`. The counters start at zero with the device,
   so a short time without any disconnects can also mean that the device has restarted; the log tells.

   | Reason | Usually |
   |---|---|
   | `200 beacon timeout` | The access point was not heard for 6 seconds: weak signal, interference, or it is off |
   | `2`, `3`, `4`, `6`, `7`, `8` | The access point ended it, or had already forgotten the device |
   | `15 4-way handshake timeout`, `202 auth fail`, `204 handshake timeout` | A wrong password, but also a weak signal: answers got lost |
   | `0 address lost` | The radio was connected, but the address was not renewed: look at the DHCP server |

   Numbers are those of the SDK, `wifi_err_reason_t`. ESP-IDF and the ESP8266 SDK agree up to 206; 207 is `roaming` in the first and `basic rate not
   supported` in the second. The reasons of failed attempts to get back, often `201 no AP found`, are only in the log.
2. **The signal at both ends.** `rssi` is how well the device hears the access point. The access point has its own number for the device, and
   the two can differ much: a device that sends weakly still hears well. As a rule of thumb, below about -70 dBm expect trouble, and look
   for a number that falls before each disconnect. `lowest_rssi` and `disconnect_rssi` tell that for the device: when they are good and
   the access point still sees a weak signal, the device sends badly.
3. **Power.** Sending takes short peaks of hundreds of mA. Try another USB port, cable and supply, not a hub.
4. **Placement.** Turn the board, move it away from metal, other boards and USB 3 cables, and swap places with one that works. If the
   trouble stays at the place it is not the board.
5. **`power_save`**, if it is not `off`.

## Passwords

- The password of the setup network is random (60 bits), made the first time that network opens, after the radio
  has started, since the random number generator gets its entropy from it. It is stored in NVS.
- It is printed on the serial console every time the setup network opens. It is printed with `printf` and not
  logged, so that a log handler cannot send it elsewhere. `lanot_net_setup_password()` is for a local display; `nodetest`
  uses it for [the SSD1306](../prometheus_local_events/README.md#the-setup-network).
- No command answers with a password, and none is logged.
- NVS is not encrypted yet, so someone with the device in hand can read both passwords. That belongs to the release
  profile in [the firmware plan](../../../../docs/cpp-firmware-plan.md).
- With a password, only networks with WPA2 or newer are joined.

## Commands

`connect <ssid>:<password>` works as in the Python version, but answers `Connecting to <ssid>` where the Python
version answers nothing. The network name cannot contain a colon; the password can.

The module `Network` adds a node when the configuration has one:

```ini
[Network net]
prefix = w
# or min, max
power_save = off
```

| Method | Key | Answer |
|---|---|---|
| `mode` | `wm` | `off`, `connecting`, `connected` or `setup` |
| `error` | `we` | Why the last attempt failed: `none`, `not found`, `wrong password`, `timeout`, `failed` |
| `ssid`, `ip` | `ws`, `wi` | The network and the address |
| `rssi` | `wr` | dBm, `None` when not connected |
| `connected_for` | `wt` | Seconds since it got its address, `None` when not connected |
| `disconnects` | `wd` | Connections lost since the start. Not attempts that failed, nor what `connect` and `forget` end |
| `last_disconnect` | `wl` | How many seconds ago the last one was, `None` when there was none |
| `disconnect_reason` | `wy` | Why, such as `200 beacon timeout`, `None` when there was none |
| `lowest_rssi` | `wb` | The weakest signal since the start, dBm |
| `disconnect_rssi` | `wx` | The last signal before the last disconnect, dBm. `None` when there was none, or nothing was measured in time |
| `setup_open` | `wo` | Whether the setup network is open, so that `connect` and `forget` work |
| `connect` | `wc` | Takes `ssid` and `password` |
| `forget` | `wf` | Erases the credentials and opens the setup network |
| `scan` | `wa` | Starts to look for networks: `ok`, or `Busy, try again` while the device tries to join one |
| `networks` | `wn` | What the last scan found, see below |

The [web UI](../../../ui/README.md#wifi-setup) has a setup page made of these commands. Over HTTP, `connect` is a GET with the
password in the address. The setup network is encrypted with its own password, and the firmware does not log addresses, but on any other network the password would be readable on the way.

`connect`, `forget`, `scan` and `networks` only work while the setup network is open. The first three also need a
[signature](../../../../docs/command-authentication.md), except over TCP or HTTP from a client of the setup network itself: it had to
know the password of that network. **Over UDP they always need one**, because the sender of a datagram can be made up. The C
functions work at any time; they are for the console, a button or a display.

`lanot_net_is_setup_client()` tells the servers who is on the setup network. It says no for everybody when the other network of
the device has the same addresses, 192.168.4.x.

`lanot_net_local_command()` runs `connect <ssid>:<password>`, `forget` and `setup` without that limit, for a serial
console: whoever can type there can also read or replace the flash. `lanot_net_hides_input()` tells the console which
characters to hide. Never connect either to input from the network.

Over HTTP, names and passwords are percent-encoded. UDP and TCP do not decode, so there a password with `&` has to be
sent with `connect <ssid>:<password>`.

### Networks in range

```
wa                 ok
wn                 None                        still looking
wn                 Home<tab>Blåbær & co<tab>Guest
```

A scan takes about 3 seconds, and all servers share one task that must not wait. So one command starts the scan and another
reads the result:

- **`networks` answers `None` (`null` over HTTP) from the moment `scan` was accepted until that scan is over**, so the next
  list is always new. A scan that fails or finds nothing gives an empty text. `scan` during a scan answers `ok` and does not
  start another. Before the first one, `networks` answers `None` too.
- It is one line of text, as every answer: the names, the strongest first, with a tab between them. Each name comes once, also
  when several access points have it.
- **Names that could not be sent back are left out:** those with control characters, tabs and line breaks among them, or
  that are not UTF-8. HTTP refuses both in arguments. So are hidden networks, which have no name. Everything else is in the
  answer as it is, such as `&`, `=`, quotes and spaces at the ends, and JSON escapes what it has to.
- At most 20 names, and at most 720 bytes of JSON, which fits in the answers of the ESP8266. The weakest are left out.
- Joining a network comes first. New credentials end a scan, and none starts until the attempts are over. An attempt with the
  stored credentials waits for a scan. The setup network stays up during a scan, but the radio leaves its channel for 0.1
  to 0.4 seconds at a time. Scanning does not keep it open for longer.
- The list takes 700 bytes, from the first scan until the setup network closes. The ESP8266 scans one channel at a time, so that
  the driver does not have all networks in memory at once.

## Using it

```c
ESP_ERROR_CHECK(nvs_flash_init());
/* after prometheus::core_init, before the configuration is loaded */
lanot_net_register();

const lanot_net_config_t net = {.device_name = "nodetest", .callback = on_network};
lanot_net_start(&net);
```

[prometheus_ota](../prometheus_ota/README.md) decides when to confirm an OTA image. Servers are needed after both
`LANOT_NET_EVENT_UP` and `LANOT_NET_EVENT_SETUP_OPENED`. The callback runs in the network task, which has a 4 KiB stack.

## Tests

```sh
docker build -f src/firmware/components/prometheus_net/test/Dockerfile .
```

This covers everything but `net_idf.cpp` and `net_esp8266.cpp`, which need a chip with a radio.
