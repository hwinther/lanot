#pragma once

#include <cstddef>
#include <cstdint>

namespace prometheus {

// The web UI in src/ui, as gzipped HTML. The bytes must stay where they are; they may be in flash.
struct WebPage {
  const unsigned char* data = nullptr;
  size_t size = 0;
};

struct ServerOptions {
  // 0 lets the system pick a port, a negative number leaves the server out.
  int udp_port = 9195;
  int tcp_port = 9195;
  int http_port = 8080;
  // IPv4 address to listen on, in host byte order. 0 is all of them.
  uint32_t bind_address = 0;

  // Lets web pages from other origins read answers: `Access-Control-Allow-Origin: *` and JSONP. On as in
  // the Python version, because html5ui needs it. When off, a request with `callback` gets 403 and does not
  // run. This does not stop a page from sending a GET whose answer it cannot read.
  bool cross_origin = true;

  // Whether a TCP connection comes from a client of the setup network, given its address and the address of the device that
  // it uses, both in network byte order. Such clients may run some commands without a signature, see lanot_auth_t.
  // Without this function nobody is one.
  bool (*is_setup_client)(uint32_t client, uint32_t local) = nullptr;

  // Served at / and /index.html. Without one these are unknown URLs, 404. embedded_page() has the one in the image.
  WebPage page;

  // All in milliseconds.
  uint32_t http_request_timeout = 5000;    // from connect to a complete request
  uint32_t http_response_timeout = 10000;  // to send all of the response
  // The generated Python clients never send the empty line that ends the headers. A request that pauses
  // for this long after a complete line is answered.
  uint32_t http_header_pause = 200;
  uint32_t tcp_send_timeout = 10000;  // for a client that does not read its answers
  // TCP clients may stay connected forever, as existing ones expect. When all places are taken, a new client
  // gets the place of the one that has been silent the longest, if that is at least this long.
  uint32_t tcp_idle = 60000;
  uint32_t http_wait_timeout = 10000;  // for a place to become free
  uint32_t udp_fragment_timeout = 10000;  // for the rest of a frame that was split over datagrams

  // Per client address, so that one host cannot keep the others out. 0 turns a limit off. Clients behind the same
  // address translation or proxy count as one.
  uint32_t tcp_per_address = 2;
  uint32_t http_per_address = 2;      // being answered; more than that wait
  uint32_t http_waiting_per_address = 4;  // with the two above, the 6 connections that a browser opens
  // Datagrams and new connections. Commands on an open TCP connection are not counted.
  uint32_t attempts_per_second = 100;
  uint32_t attempts_burst = 200;
};

}  // namespace prometheus
