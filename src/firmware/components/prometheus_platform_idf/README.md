# prometheus_platform_idf

What [prometheus_core](../prometheus_core/README.md) needs from the chip, on ESP-IDF.

| Header | Content |
|---|---|
| `prometheus_idf/platform.hpp` | `IdfPlatform`: `uname`, uptime, free memory, `reset`, logging and the core lock |
| `prometheus_idf/hal.hpp` | `IdfHal`: GPIO and ADC |
| `prometheus_idf/console.hpp` | `SerialConsole`: commands from the default console |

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

Unlike the network servers, the console says so when a command is unknown.

`ConsoleHooks` adds commands that only the console has, and tells which input is a password and shows as stars. The
device connects them to [prometheus_net](../prometheus_net/README.md), so that WiFi can be set up at any time from here.

## Behaviour to know about

- `die` stops the network servers, through the handler given to `IdfPlatform::set_stop_handler()`. The console keeps
  running, as the REPL did after `die` in the MicroPython version. Only a reset starts the servers again.
- Every command takes the core lock, a mutex, whichever task it comes from. `ConsoleHooks::run` is the exception.
- `reset` restarts the chip after half a second, so that the reply gets out first.
- An output is also readable, so `Led.value` without arguments gives the level on the pin. Inputs get no pull-up or
  pull-down.
- Pins that ESP-IDF has reserved, such as those of the flash, are refused.
- `adc_read` answers 0 to 4095 on every chip, like `ADC.read()` in MicroPython on ESP32, but 4095 is a different voltage
  on each. On ESP32-S31 it is 2 V. The reading is not calibrated, except on ESP32-S31 where there is no usable raw value.
- `sysinfo` reports 0 MB of free file system until something is mounted.
