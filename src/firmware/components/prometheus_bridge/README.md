# prometheus_bridge

The bridge for [nodes that sleep on a battery](../../../../docs/battery-node.md): it receives their ESP-NOW messages beside its WiFi
connection, keeps the latest values, and answers when a node asks whether an update waits. Used by the device
[`bridge`](../../devices/bridge/), on ESP32, ESP32-C6 and ESP32-S31.

**Tested on a computer, against the real code of the node, and compiled for the three chips. Never run on a chip.**

| File | Content |
|---|---|
| `prometheus/bridge.hpp`, `src/bridge.cpp` | The tables, the rules, the answers. No FreeRTOS and no ESP-IDF |
| `src/bridge_module.cpp` | The module `NodeBridge` with its commands, and `nodekey` |
| `prometheus/bridge_task.hpp`, `src/bridge_task.cpp` | ESP-NOW, the task and NVS, for ESP-IDF |

The messages and their signatures are in `node_protocol.hpp` of [prometheus_battery](../prometheus_battery/README.md), both ends in one file.

## Configuration

```ini
[NodeBridge bridge]
prefix = n
```

There is nothing else to set, and one section at most. It is not called `[Bridge]`, which on a battery node has the address of
the bridge. **The keys of the nodes are not in the configuration**, since that is part of the image.

It is only in the image of `devices/bridge`, a device of its own that is otherwise the same program as `nodetest`:

- An update is only accepted from the same device. If the bridge were an option of `nodetest`, the next image of `nodetest` would end it.
- `nodetest` stays as small as it is, and does not keep its radio on.
- A second bridge would do nothing: a node sends to one address.

It has no `allow_unsigned`, so the bridge wants a [key of its own](../../../../docs/command-authentication.md#the-key) before it takes
`reset`, updates or wanted versions over the network.

## Commands

With the prefix `n`. All of them are in `/schema/v2`.

| Command | Method | Who | Answer |
|---|---|---|---|
| `nr` | `readings` | everyone | `office_door_open 12, office_battery_4000 312`: what arrived, and how many seconds ago |
| `nv` | `value` | everyone | With `room=office&source=door`: `open`, or `None` |
| `nn` | `nodes` | everyone | For each node with a key: ID, room, board, version, seconds since its last question, last answer |
| `ns` | `status` | everyone | WiFi channel, counters, and the last node that asked without having a key here |
| `nw` | `wanted` | reading: everyone, changing: signed | The version that a board or a room should have |
| `nodekey` | | console, setup network | How many keys there are, or sets one. Never shows one |

- **No list is longer than 1,400 bytes.** When there is more, it ends in `from=<number>`, and `nr` or `nn` with that argument goes on there.
  An entry has a space only before its age, so the lists can be split at `, ` and at the space.
- The last answer in `nn` is `none`, `update`, `waits` (another version is wanted, but see
  [below](#when-a-node-is-told-to-update)) or `-`. A node that keeps asking with its old version after `update` has refused or failed.
- Values are gone after a restart of the bridge, until the next heartbeat of each node.

## Keys

The same 32 bytes as [on the node](../../../../docs/battery-node.md#preparing-a-node), one key for each, 16 nodes at most. The node ID is its MAC
address in lower case without colons. `ns` shows it when a node asks and has no key here. On the serial console:

```
nodekey <node ID> <64 hex digits>
nodekey <node ID> none
```

The key shows as stars. Or from the [setup network](../prometheus_net/README.md) of the bridge, for a node that has no key there yet:

```sh
curl --get --data-urlencode "node=<node ID>" --data-urlencode "value=$(cat <key file>)" http://192.168.4.1:8080/nodekey
```

No other network can set a key, signed or not: it would be readable on the way. Keys are stored in NVS (`lanot_bridge/keys`). An update
keeps them, `erase-flash` does not, and no command answers with one. As with the device key, someone with the bridge in their
hands can read the flash. **A stolen bridge means new keys for all of its nodes.**

## Wanted versions

```sh
python3 src/firmware/tools/send_command.py --key-file <key of the bridge> <address of the bridge> nw board=xiao-esp32c6 version=v1.3.0
python3 src/firmware/tools/send_command.py --key-file <key of the bridge> <address of the bridge> nw room=office version=v1.3.0
python3 src/firmware/tools/send_command.py --key-file <key of the bridge> <address of the bridge> nw room=office version=none
```

On the console it is `nw board=xiao-esp32c6&version=v1.3.0`. Up to 8 rules, a room goes before a board, and `none` removes a rule. Without
one, a node is left alone. **Try a version on one room first.** The version has to be the one in the image, as the node reports it: letters,
digits, `.`, `+` and `-`, others count as `-`. What the node downloads is up to the `url` in its own configuration.

### When a node is told to update

When a rule names another version than the node has, and the bridge can expect to confirm the new image afterwards:

- The key of the node is stored, not only in memory. `nodekey` uses a key only after storing it.
- The node has acknowledged an answer since the bridge started. So after a restart of the bridge, the first answer to each node is `none`.
- The image of the bridge itself is confirmed. One on trial may be followed by one that is no bridge.

Any valid answer confirms the new image, `none` too. So the bridge may restart in the middle: all it needs is the key.

**Later the hub** can set the rules by itself. Its catalogue has the published version for each board; it reads `nn`, and sends `nw`. That one is signed,
and the hub has no keys, so the owner signs in the page, or the rule gets a signature of its own. That is to be decided then.

## The radio

From the documentation of ESP-IDF 6.1.1 (`docs/en` in the build image) and `esp_now.h`:

| Fact | Source | So |
|---|---|---|
| A station's home channel is the one of its access point, and a peer with channel 0 uses the current one | `api-guides/wifi-driver/overview.rst`, Home Channel; `api-reference/network/esp_now.rst`, Add Paired Device | **The bridge listens on the channel of its access point**, and nowhere else |
| A station follows an access point that announces another channel. Without that it loses the connection | `overview.rst`, about radar on 5 GHz. For 2.4 GHz it is assumed | Nodes have to look for the bridge again, see below |
| By default, a station sleeps between the beacons (`WIFI_PS_MIN_MODEM`) | `wifi-performance-and-power-save.rst`, Station Sleep; `esp_wifi.h` | `power_save` under `[Network]` has to stay `off`, as in `bridge.conf`: then the radio always listens. The window of ESP-NOW is open all the time by default as well, but this also counts for the traffic of the access point |
| Unencrypted messages to the own address arrive without the sender being known | `esp_now.rst`, Add Paired Device | Any number of nodes can report. 16 can ask |
| 20 peers at most, needed to send | `esp_now.h`, `ESP_NOW_MAX_TOTAL_PEER_NUM` | A node is added with its first answer |
| The sender learns that the radio has acknowledged its message, not that the program got it | `esp_now.rst`, Send ESP-NOW Data | `lost` in `ns` counts what was acknowledged and then dropped |
| Callbacks run in the WiFi task and must be short | `esp_now.rst` | They only copy into a queue |
| ESP-NOW is to be stopped before WiFi and started after it. Peers are forgotten | `esp_now.rst`, Initialization | It is started again each time that the network comes up |

**Which channel the nodes use.** `room-sensor` starts at `channel` in its configuration, 1 by default. After three messages without an
acknowledgement it tries all others from 1 to 13, and remembers the one that worked until the next reset. The MicroPython nodes have a fixed channel in
their code, 1 in some and 6 in others, and never look for another: they reach a bridge only when its access point is on that one.

**Where the bridge can stand:** in range of the nodes and of an access point on 2.4 GHz. Best with a fixed channel. With several access
points of the same name, the bridge takes the strongest when it connects, which can be one on another channel after the next interruption.

- **The access point changes its channel:** the next message of each `room-sensor` node costs a search, and arrives. MicroPython nodes are silent.
- **The connection is lost:** the bridge looks for its access point on all channels and is on each only briefly. Messages get lost, nodes try
  again after 60 seconds or later. One that meets the bridge on such a channel looks again the next time.
- **The setup network is open:** together with a connection the channel stays. Without one, the bridge cannot be reached at its address.
  A scan from the setup page takes the radio away for some 3 seconds (**estimate**).
- Messages to everyone (broadcast) are ignored. No node of ours sends them.

### Answering within 50 ms

The callback copies the message into a queue for 12. A task of its own, with a higher priority than the servers, checks the signature, signs the answer and
sends it. It never waits for the core lock, which a slow command holds for up to 764 ms, but has a lock of its own that is held
for one message or one line of a list.

| Step | Time | |
|---|---|---|
| Two HMACs, 10 to 12 blocks of SHA-256 | 6 to 7 us | measured, on the PC of the test |
| The same on a chip at 160 or 240 MHz | under 1 ms | **estimate**, from 5,000 cycles per block |
| At most 111 bytes at 1 Mbit/s, with everything around them | 1.5 to 2 ms | **estimate** |
| Waiting for a free channel | 0 to some ms | **unknown** |
| **All of it** | **3 to 10 ms** | **estimate** |

It will be late while the flash is erased or written: during an update of the bridge itself, or when a key or version is stored. The
node then asks again at its next heartbeat.

## Who can do what

Anyone in range can send ESP-NOW messages, with any address as the sender. Without a key, someone **can**:

- **Make up values.** Any room, any source, any state, as with the MicroPython bridge. Do not let a door lock or an alarm depend on them.
- Read everything: ESP-NOW is not encrypted here.
- Push out values of nodes that have no key on the bridge, by making up names. Of 48 places, a new value takes the oldest one of the sender that has the most,
  and all senders without a key count as one. So a node with a key loses values only to someone who uses its address, and has them back after a heartbeat.
- Send a recorded question again. The last four are recognised. An older one is answered, to the node, which ignores it, and until the real
  one asks again `nn` shows the version from the recording. The bridge sends at most 4 answers to a node at once, and one every
  5 seconds after that. Whoever uses that up keeps the node from getting answers, and could as well jam the channel.
- Jam, and so keep a new image from being confirmed. The node then goes back to the old one.

And **cannot**: make a node update or keep an image, make the bridge answer a question that no node has asked, change keys or wanted
versions, use more memory (nothing is allocated for a message) or fill the log (nothing is logged for one).

### Not built: signed values

The nodes have a key, so values could be signed as well. What is missing is a proof that a message is new: the node has no
clock, and no number that survives a reset without writing to flash. A proposal without that:

1. The bridge adds a random number of 8 bytes to its answer, new for each. It belongs to the node until the next answer.
2. The node keeps it in RTC memory with a counter, and sends `lanot1 say <room> <source> <state> <counter> <mac>`. The MAC is over the node ID, that number,
   the counter and the values. The bridge takes only counters above the last one.
3. After a reset, of either of them, the node asks first and sends its values after the answer. That costs one more question.
4. An option of the bridge, `signed_only`, refuses `<room>_<source>_<state>` once all nodes can do this.

About 80 bytes more per message, 0.7 ms of sending. It changes the messages of the node, so it is a change of its own.

## What the MicroPython bridge does and this one does not

`src/devices/esp32-espnow-bridge` passes every value on at once: a `PUT` to Node-RED at `/<room>/trigger`, and MQTT to
`espnow-bridge/<room>/<source>/state` with the description that Home Assistant needs to find it. **This one only keeps the
latest value for whoever asks.** The C++ firmware has no MQTT and no HTTP client for this yet.

- **A node that is moved to this bridge disappears from Node-RED and Home Assistant.** Until values are passed on, use it for nodes whose values are
  read by polling, and for trying updates.
- A button that is pressed twice between two polls shows once, or not at all.
- The follow-up is an MQTT client in the C++ firmware, with the same topics. `Bridge::receive` is the place to start from.

Other differences:

- `end` stopped the old bridge until it was restarted, and anyone could send it. Here it is ignored, as is anything of an unknown format.
- Room and source have 23 characters at most, a state 32, none of them empty. Spaces, quotes, backslashes and everything outside ASCII are refused.
  All nodes in this repository fit.
- `ping` and `init` of the MicroPython nodes are accepted and do nothing, as before.

## What it costs

Measured at f051653, in builds without the page, against `nodetest` without this component. Later changes to other parts move all of them:

| | ESP32 | ESP32-C6 | ESP32-S31 |
|---|---|---|---|
| Image of `nodetest`, before and after | 1,017,920 | 1,184,160 | 1,104,368 |
| Image of `bridge` | 1,036,432 (+18,512) | 1,205,744 (+21,584) | 1,124,448 (+20,080) |
| Of which this component and ESP-NOW | 8,175 + 4,995 | 9,566 + 6,079 | 8,470 + 6,079 |
| Static memory of `bridge` against `nodetest` | +384 | +528 | +512 |

Bytes. The two devices have different configurations, but all drivers are in both images. On the heap, **computed and not measured on a chip**:
8.7 kB for the tables, 3.1 kB for the queue and 4.1 kB for the stack, together 16 kB, and what ESP-NOW takes itself. The images of `room-sensor` are
112 bytes larger, since both ends of the protocol share a file, with the same static memory.

## Not on ESP8266

About 16.8 kB of its memory are expected to be free with everything on, 11.9 kB at the lowest point
([README](../../esp8266/README.md)). The bridge takes 16 kB. Its SDK also has an older ESP-NOW with other callbacks.

## Tests

`bridge_test.cpp` in `src/firmware/test`: the real `BatteryNode` and `NodeUpdater` on a made-up radio with the real `Bridge`, and OpenSSL to check both. A
whole update, also with a restart of the bridge at different points of the trial, wrong and missing keys, repeated questions and
answers, full tables, 300,000 damaged messages, and the commands with who may run them. Everything runs with the sanitizers too.

`bridge_task.cpp` is only compiled. Part 8.7 of the [hardware test plan](../../../../docs/hardware-test-plan.md) is for it.
