# prometheus_server

The network servers of a device: UDP and TCP on 9195, HTTP/JSON on 8080. One loop around `select()` serves
all three, on non-blocking BSD sockets, so it needs one task and also runs on Linux for the tests. All
buffers have a fixed size (`server_limits.hpp`) and nothing is allocated while it runs.

```cpp
static prometheus::NetworkServer server(dispatcher, root);  // about 21 kB, so not on a stack
prometheus::start_server_task(server);                      // ESP-IDF; elsewhere call server.run()
```

`start_server_task()` in `server_task.hpp` is the only part that needs FreeRTOS. `ServerOptions` has the
ports, timeouts and the cross-origin switch.

## HTTP

| Request | Answer |
|---|---|
| `/api/<path>/<method>?key=value` | `{"value": ...}` |
| `/<command>`, such as `/version` or `/bv` | the same |
| `/schema`, `/schemauri` | as in the Python version |
| `/schema/v2` | the extended schema for the web UI, see `prometheus/schema.hpp`; no JSONP |
| `/favicon.ico` | the icon |
| `/`, `/index.html` | the [web UI](../../../ui/README.md), when the image has it; otherwise 404 |

One request per connection. Only GET, and HEAD for the web UI.

**Arguments are percent-decoded**, names and values, after splitting at `&` and `=`:

| In the URL | Result |
|---|---|
| `text=bl%C3%A5%20b%C3%A6r%20%26%20%3D` | `blå bær & =` |
| `text=a+b` | `a+b`. A `+` is a plus, as in RFC 3986 and for clients from before the decoding. Send a space as `%20`, which is what `encodeURIComponent()` does; HTML forms and `URLSearchParams` write `+`. |
| `%`, `%4`, `%zz` | 400 |
| Bytes that are not UTF-8, encoded or not | 400 |
| `%00`, `%0A` and other control characters (U+0000 to U+001F, U+007F to U+009F) | 400. They could end a command or a line where the text goes next. |

A request that gets 400 runs nothing. The 512 bytes of the arguments are counted as sent, and `æ` takes six of them.

The path is not decoded: names of nodes and methods are plain identifiers, and one spelling for each command is easier
to filter and log. A path with `%` is an unknown URL, 404.

A client that has read `/schema/v2` needs no other check: no firmware with that schema was released without the
decoding. MicroPython devices have no `/schema/v2` and do not decode.

**Cross-origin access.** As the plan says, the answers carry `Access-Control-Allow-Origin: *` and JSONP
(`callback=`) works, because html5ui needs both. Any web page that is open on the network can therefore read
and control the device. `ServerOptions::cross_origin = false` turns both off: no header, and a request with
`callback` gets 403 without running. That does not stop a page from *sending* a GET without seeing the
answer; only network separation does, and for the commands that need one, [the signature](../../../../docs/command-authentication.md).

## The web UI

`ServerOptions::page` is one gzipped HTML file. On a device `embedded_page()` has the one that `CMakeLists.txt` put in the
image; [the firmware README](../../README.md#the-web-ui) tells how it gets there.

- It is sent from flash through the reply buffer that the connection has anyway, so it takes no extra RAM.
- Always gzipped, whatever the request accepts: use `curl --compressed`. All browsers accept it.
- `Cache-Control: no-cache` with an `ETag`: a browser asks each time and gets 304 until an update brings another page. The
  ETag is the checksum and length at the end of the gzip file.
- No other path gives the page. In particular `hub/v1/devices` is 404, which is how the page knows that it came from a
  device.
- **It needs nothing from the cross-origin settings.** The page and the answers have the same origin, so it uses neither
  JSONP nor `Access-Control-Allow-Origin`, and works with `cross_origin = false`. The page itself is sent without the header.
  When html5ui is no longer in use, `cross_origin` can be turned off on devices that serve the page.

## Limits

| What | Default | Beyond it |
|---|---|---|
| TCP clients | 3, of which 2 from one address | takes the place of the client that has been silent longest, if that is at least 60 s; otherwise closed at once. An address with 2 can only replace its own |
| HTTP clients | 3, of which 2 from one address | waits, up to 10 s |
| HTTP clients waiting | 5, of which 4 from one address | closed; with all 5 taken, waits in the queue of the socket |
| Datagrams and new connections from one address | 100 per second, after a burst of 200 | dropped, closed; logged once |
| UDP senders with an unfinished frame | 3 | the one heard from least recently is forgotten |
| Datagram | 1024 bytes | dropped |
| Frame (command and arguments) | 512 bytes | dropped |
| HTTP request line, headers | 640 and 8192 bytes | 414, 431 |
| Time to send an HTTP request, to take the response | 5 s, 10 s | 408, closed |
| Time for a TCP client to take an answer | 10 s | closed |
| Answer to one command | 2048 bytes, about 1800 over HTTP | not sent and logged; 500 over HTTP |

Schemas can be longer than the buffer: they are generated again for each part that is sent. There is no
limit on commands over an open TCP connection; each client gets its turn.

The limits per address keep one host from taking all the places, and are in `ServerOptions`, where 0 turns one off. Two
connections and four waiting are the six that a browser opens at once. They count addresses: clients behind one proxy,
such as a hub, share them, and several hosts together, or someone who fakes the sender of datagrams, get past them. The
rate is above what the MicroPython version could answer, so existing clients should not notice it.

A command that needs a signature and has none, or a wrong one, gets `Refused:` and the reason, over HTTP with status 403. There
is no limit on wrong attempts: a key cannot be guessed, and a limit would let anyone lock the owner out. Starting an update has a limit of its own, see
[prometheus_ota](../prometheus_ota/README.md).

The task of the servers is watched by the task watchdog: a single command that takes longer than
`CONFIG_ESP_TASK_WDT_TIMEOUT_S`, 5 seconds, resets the chip. `IdfPlatform::lock()` starts the time again for each command,
so many slow ones in a row are not a problem.

## Differences from the Python version

- `shell` on TCP is gone, and so are `eval`, `tftpd` and the file commands. A test checks that they get no answer.
- An unknown URL gets a complete 404 response. Python sends a status line and nothing else.
- Bad requests get 400, 405, 408, 414, 431 or 505 instead of 404.
- TCP clients are limited in number. In Python they are not, and one that never closes stays forever.
- Arguments over HTTP are percent-decoded, see above.
- A datagram over the limit is dropped; Python cuts it at 500 bytes and runs what is left.
- Kept the same: a command whose arguments are not valid UTF-8 is dropped without an answer, as in the Python version
  with #34. Without that fix the Python server stops.
- A frame split over datagrams has to be complete within 10 seconds.

Kept, because the generated clients depend on it:

- They end an HTTP request after the `Host` header, without the empty line. When a request pauses for 200 ms
  after a complete line, it is answered.
- They read the head and the body of a response with one `recv(200)`. So the head has exactly the bytes of the
  Python version, without a `Connection: close`, and is sent together with the body.
- A TCP command that ends in `\r` runs at once if nothing follows it, so arguments that arrive in a later
  segment than the `\r` are lost. Send a frame with one call.
