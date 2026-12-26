# prometheus_platform_idf

What [prometheus_core](../prometheus_core/README.md) needs from the chip, on ESP-IDF.

| Header | Content |
|---|---|
| `prometheus_idf/platform.hpp` | `IdfPlatform`: `uname`, uptime, free memory, `reset`, logging and the core lock |
| `prometheus_idf/hal.hpp` | `IdfHal`: GPIO, ADC, I2C, 1-Wire, pulses and pixels |
| `prometheus_idf/console.hpp` | `SerialConsole`: commands from the default console |
| `prometheus_idf/auth_store.hpp` | Keeps the [device key and the counter](../../../../docs/command-authentication.md) in NVS |
| `prometheus_idf/name_store.hpp` | Keeps the [name of the device](../../README.md#a-name-for-each-device) in NVS |
| `prometheus_idf/stats.hpp` | The command `stats` |

`auth_store.cpp`, `console.cpp` and `stats.cpp` also build with ESP8266_RTOS_SDK, for the [ESP8266 project](../../esp8266/README.md). The rest does not.

## Console

Type a command and press Enter. The line becomes a frame and goes through `FrameParser` and `Dispatcher`, as a UDP
datagram does. A terminal cannot send the `\r` between command and arguments, so a space takes its place when the
first word is a command of the node tree:

```
cap
bv
bv value=true
```

Any other line is one command, spaces included, because that is what `connect ssid:password` looks like. Arguments
are separated by `&`. A frame typed in its network form, `bv\rvalue=true\n`, does not work here: `\r` is Enter.

Unlike the network servers, the console says so when a command is unknown, and it runs every command without a signature:
whoever is at the cable can also write other firmware.

`ConsoleHooks` adds commands that only the console has, and tells which input is a password and shows as stars. The
device connects them to [prometheus_net](../prometheus_net/README.md), so that WiFi can be set up at any time from here.

## Behaviour to know about

- `die` stops the network servers, through the handler given to `IdfPlatform::set_stop_handler()`. The console keeps
  running, as the REPL did after `die` in the MicroPython version. Only a reset starts the servers again.
- Every command takes the core lock, a mutex, whichever task it comes from. `ConsoleHooks::run` is the exception.
- `reset` restarts the chip after half a second, so that the reply gets out first.
- An output is also readable, so `Led.value` without arguments gives the level on the pin. Inputs get no pull-up or
  pull-down.
- Pins that ESP-IDF has reserved, such as those of the flash, are refused. So is a pin that is already used for something
  else, for example an LED on a pin of the I2C bus. A pin keeps its use until the next reset.
- `adc_read` answers 0 to 4095 on every chip, like `ADC.read()` in MicroPython on ESP32, but 4095 is a different voltage
  on each. On ESP32-S31 it is 2 V. The reading is not calibrated, except on ESP32-S31 where there is no usable raw value.
- `stats` answers in one line, on the console and over the network:
  `168488 free, 154176 lowest, 110580 largest block; unused stack: console 4408, net 2172, ...`. All in bytes. An application can
  add to it: `nodetest` ends with [the state of the WiFi](../prometheus_net/README.md#a-device-keeps-dropping-off). Looking at the
  stacks turns interrupts off, for a millisecond or so by estimate. It needs `CONFIG_FREERTOS_USE_TRACE_FACILITY`.
- `sysinfo` reports 0 MB of free file system until something is mounted.

## Buses

Nothing here has been tried on hardware. QEMU has none of it either.

| Bus | How | Where the timing comes from |
|---|---|---|
| I2C | The `i2c_master` driver, one handle per bus and speed | Speed set by each driver. The internal pull-ups are on, so that an empty bus answers "nobody there"; a bus in use needs real ones |
| 1-Wire | GPIO, one bit at a time, with interrupts off for at most 70 us | Maxim application note 126, standard speed. The same values as MicroPython |
| Pulses (DHT) | RMT receiver at 1 us, one channel only while measuring | Ends after 500 us without a change; the longest level of a DHT is about 200 us |
| Pixels (WS2812) | RMT transmitter, one channel only while sending | 0.3/0.9 us for a 0 and 0.8/0.4 us for a 1 |

Why not the same method for both of the slow ones:

- A DHT sends for 5 ms without a pause. Reading it with GPIO, as MicroPython does, means 5 ms without interrupts, and
  WiFi does not like that. The RMT peripheral measures it in hardware. All three chips have it, and one block of channel
  memory (64 symbols on ESP32, 48 on the others) holds the 42 symbols of an answer.
- 1-Wire is a dialogue: the search for devices has to look at two bits before it can send the next. Each bit is its own
  time slot with no upper limit on the pause between them, so interrupts are only off within a slot. With RMT every bit
  would be a transfer with an interrupt and two channels, for no gain in accuracy that matters at 15 us.

A command that uses a bus holds the core lock until it is done, as every command does.
