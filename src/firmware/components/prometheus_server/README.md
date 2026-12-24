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

One request per connection. Only GET.

**Cross-origin access.** As the plan says, the answers carry `Access-Control-Allow-Origin: *` and JSONP
(`callback=`) works, because html5ui needs both. Any web page that is open on the network can therefore read
and control the device. `ServerOptions::cross_origin = false` turns both off: no header, and a request with
`callback` gets 403 without running. That does not stop a page from *sending* a GET without seeing the
answer; only network separation or, later, signed commands do.

## Limits

| What | Default | Beyond it |
|---|---|---|
| TCP clients | 3 | takes the place of the client that has been silent longest, if that is at least 60 s; otherwise closed at once |
| HTTP clients | 3 | waits in the queue of the socket |
| UDP senders with an unfinished frame | 3 | the one heard from least recently is forgotten |
| Datagram | 1024 bytes | dropped |
| Frame (command and arguments) | 512 bytes | dropped |
| HTTP request line, headers | 640 and 8192 bytes | 414, 431 |
| Time to send an HTTP request, to take the response | 5 s, 10 s | 408, closed |
| Time for a TCP client to take an answer | 10 s | closed |
| Answer to one command | 2048 bytes, about 1800 over HTTP | not sent and logged; 500 over HTTP |

Schemas can be longer than the buffer: they are generated again for each part that is sent. There is no
limit per address yet, so one host can take all the places.

## Differences from the Python version

- `shell` on TCP is gone, like the other admin commands.
- An unknown URL gets a complete 404 response. Python sends a status line and nothing else.
- Bad requests get 400, 405, 408, 414, 431 or 505 instead of 404.
- TCP clients are limited in number. In Python they are not, and one that never closes stays forever.
- A datagram over the limit is dropped; Python cuts it at 500 bytes and runs what is left.
- A frame split over datagrams has to be complete within 10 seconds.

Kept, because the generated clients depend on it:

- They end an HTTP request after the `Host` header, without the empty line. When a request pauses for 200 ms
  after a complete line, it is answered.
- They read the head and the body of a response with one `recv(200)`. So the head has exactly the bytes of the
  Python version, without a `Connection: close`, and is sent together with the body.
- A TCP command that ends in `\r` runs at once if nothing follows it, so arguments that arrive in a later
  segment than the `\r` are lost. Send a frame with one call.
