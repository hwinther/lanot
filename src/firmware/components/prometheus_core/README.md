# prometheus_core

The part of the firmware that does not know what it runs on: node tree, commands, frame parser, replies,
schema, configuration and modules. No ESP-IDF, FreeRTOS or sockets. C11 and C++17, no exceptions or RTTI,
and fixed buffers for everything that comes from the network (sizes in `limits.hpp`). `snprintf` has to support
64-bit integers and floats, which newlib's "nano" variant does not.

| Header | Content |
|---|---|
| `lanot/lanot_core.h` | The C interface. The only header a module may include. |
| `prometheus/dispatcher.hpp` | Runs commands: `cap`, `uname`, ..., the node tree, `reset`/`die`, custom commands |
| `prometheus/auth.hpp`, `sha256.hpp` | [Who may run which command](../../../../docs/command-authentication.md): signatures, the counter and the device key |
| `prometheus/device_name.hpp` | [The name of one device](../../README.md#a-name-for-each-device): what is allowed, and the command `name` |
| `prometheus/json_api.hpp` | HTTP/JSON requests without the HTTP |
| `prometheus/frame.hpp`, `args.hpp` | `command\rkey=value&flag\n` |
| `prometheus/url_decode.hpp` | Percent-decoding of HTTP arguments |
| `prometheus/node.hpp`, `command_table.hpp` | Node tree, command keys and URLs |
| `prometheus/schema.hpp` | `schema`, `schemauri` and the extended schema |
| `prometheus/config.hpp` | Device configuration and board profiles |
| `prometheus/modules.hpp` | Registered modules, and starting the configured ones |
| `prometheus/qr.hpp` | QR codes with up to 106 bytes, for a display |
| `prometheus/stats.hpp` | The text of `stats`; the platform has the numbers |
| `prometheus/platform.hpp` | What the platform has to implement |

`src/builtin_nodes.c` (Led, Digital, Adc) is written as a module and is the example to copy.

## Starting a device

```cpp
prometheus::core_init(&platform, &hal);
lanot_register_builtin_modules();
config.parse(config_text, config_length, &error);
board.parse(board_text, board_length, &error);

static prometheus::Node root("NodeTest");  // the class name shows up in uname
static prometheus::ModuleManager modules(root);
modules.load(config, board);
static prometheus::Dispatcher dispatcher(root, platform);  // one for all servers
dispatcher.auth().begin(store, device_id);  // or signed commands only run on the console
dispatcher.name().begin(name_store);  // or it has no name of its own
```

These objects are several kilobytes; make them static rather than putting them on a task stack.

## Modules

A module that is not in this component registers itself with `LANOT_MODULE_AUTOREGISTER`. The linker drops
unreferenced objects from static libraries, so its ESP-IDF component needs `WHOLE_ARCHIVE`:

```cmake
idf_component_register(SRCS my_module.c REQUIRES prometheus_core WHOLE_ARCHIVE)
```

Every command in a table says who may run it, right after `replies`: `LANOT_OPEN`, `LANOT_SIGNED` or another value of
`lanot_auth_t` in `lanot_core.h`. A command that loses a setting, stops or restarts the device, or changes what runs on it, is
not open. The core checks it before it calls the handler, and `/schema/v2` tells clients.

### Devices that come and go

A driver returns `LANOT_ERR_NO_RESPONSE` from `probe` when its device is not connected. The device then starts without
it: the module is logged, and is not an error. The command `rescan` tries those modules again, and removes the ones
whose `check` says that the device is gone. Which addresses to look at follows from the configuration, so there is no
list of known addresses in the code.

### Buses

`lanot_core.h` has I2C, 1-Wire, a pulse recorder for DHT sensors, and pixels. The I2C pins come from the board profile
(`i2c0.sda`, `i2c0.scl`), and all modules on a bus share it. There is no SPI yet: MAX7219 is slow enough for GPIO, and a
display will need it.

`Hal` in `platform.hpp` has only the parts that depend on the chip, so that a port stays small: the I2C transfer, the
three time slots of 1-Wire, one function for pulses and one for pixels.

### ABI version

`LANOT_ABI_VERSION` is 3. A module built for another version is refused with `LANOT_ERR_INVALID_VERSION`. The history and
the rule for when to increase it are at the top of `lanot_core.h`.

## Tests

From the root of the repository:

```
docker build --target test -f src/firmware/test/Dockerfile .
```

The files in `src/firmware/test/golden` hold what the MicroPython version answers, written by
`src/firmware/test/dump_golden.py`. The build fails if they no longer match `src/core`; run the script again
and check the difference. `--target gcc8` compiles the core with GCC 8, for the ESP8266 toolchain later.

`golden/qr.txt` is not from the MicroPython version, which has no QR codes. It comes from another encoder, see `dump_qr.py`.

## Differences from the MicroPython version

- `eval`, the file commands, `shell`, `tftpd` and `connect` are not here. `connect` belongs in the network
  component, as a custom command.
- Commands, arguments and names have a maximum size. A frame over 512 bytes, or with more than 16
  arguments, is dropped. The Python version cuts an unfinished frame to 20 bytes and keeps going.
- `cap` lists commands in registration order. So does the Python version on CPython, but MicroPython does
  not keep the order of a dict.
- The command table follows the node tree, so nodes added after startup work. The Python version builds it once.
- A command that answers nothing gives `{"value": null}` over HTTP when it is called by its key (`/b1`),
  as it does by its URL. The Python version runs it and then answers 404.
- The JSONP callback has to look like a JavaScript name. Anything else gives status 400.
- HTTP arguments are percent-decoded, names and values, so text with spaces, `&` or `æ` can be sent. The Python
  version passes `a%20b` on as it is. The rules are under [HTTP](../prometheus_server/README.md#http) in the
  README of the servers. Frames over UDP, TCP and serial are not decoded, as in Python.
- Invalid UTF-8 in an answer becomes `\ufffd` in JSON; the Python version rejects the request. NaN and infinity become
  `null`, since `NaN` is not valid JSON.
- A node cannot be registered in two places.

Kept on purpose, because clients may depend on it: `Led.value` takes only `true` as on, so `value=1` turns it
off; the schema key drops every `root.`, so `root.subroot.a` becomes `suba`.
