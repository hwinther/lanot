# prometheus_net

WiFi bring-up and provisioning, the successor of `src/core/prometheus/pnetwork.py`. The interface is
`include/lanot/lanot_net.h`: plain C, without ESP-IDF types.

| File | Content |
|---|---|
| `src/net_machine.*` | When to connect, retry, give up and open the setup network. No platform dependencies. |
| `src/net_scan.*` | The networks in range that a scan found. No platform dependencies. |
| `src/net_text.*` | Checks of credentials; host name, setup network name and password |
| `src/net_commands.c` | The commands below |
| `src/net_idf.cpp` | ESP-IDF: radio, NVS, and the task that runs the state machine |
| `src/net_esp8266.cpp` | The same on ESP8266_RTOS_SDK. The setup network is WPA2 only there |

## Behaviour

- With stored credentials it connects. A failed attempt is repeated after 1, 2, 4, ... and at most 60 seconds.
- Without credentials it opens the setup network, `<device name>-<end of the MAC address>`, WPA2/WPA3, at
  192.168.4.1.
- The setup network also opens when the stored credentials fail five times and have not worked since startup.
  This happens once per startup. While it is open, the stored credentials are still tried once a minute, unless
  someone is connected to it.
- Once connected, losing the connection never opens the setup network. Otherwise anyone who can disturb the WiFi
  could open it, and so could a restarted access point.
- The setup network closes after 5 minutes (`setup_window_s`), counted from the last time someone joined it or
  sent credentials. Without credentials the radio is then off, until a restart or `lanot_net_open_setup()`.
- With `station_only`, which the [battery nodes](../../../../docs/battery-node.md) use, the setup network never opens.
- New credentials are stored after they have worked. If they fail three times, the device goes back to what it
  did before. The setup network stays up meanwhile, and for 10 seconds after, so that the new address can be read.

## Names

- The setup network is called after `device_name`, which comes from the configuration, so it is the same for every device with that
  firmware up to the end of the MAC address.
- The host name is made of `own_name` when the owner has [named the device](../../README.md#a-name-for-each-device), else of
  `device_name`. `lanot_net_set_own_name()` changes it, from the next time the device joins a network.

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
```

| Method | Key | Answer |
|---|---|---|
| `mode` | `wm` | `off`, `connecting`, `connected` or `setup` |
| `error` | `we` | Why the last attempt failed: `none`, `not found`, `wrong password`, `timeout`, `failed` |
| `ssid`, `ip` | `ws`, `wi` | The network and the address |
| `rssi` | `wr` | dBm, `None` when not connected |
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
