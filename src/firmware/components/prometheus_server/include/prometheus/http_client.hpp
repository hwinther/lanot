// One connection to the HTTP server: one request, one response.
#pragma once

#include <cstdint>

#include "prometheus/http_request.hpp"
#include "prometheus/json_api.hpp"
#include "prometheus/send_buffer.hpp"
#include "prometheus/server_options.hpp"

namespace prometheus {

struct HttpContext {
  Dispatcher& dispatcher;
  const Node& root;
  const ServerOptions& options;
};

class HttpClient {
 public:
  bool is_open() const { return fd_ >= 0; }
  int fd() const { return fd_; }
  void open(int fd, uint32_t address, uint32_t now);
  uint32_t address() const { return address_; }
  void close();

  // The response is out, and the connection may be closed if its place is needed.
  bool is_lingering() const { return is_open() && state_ == State::kLinger; }
  bool wants_write() const { return state_ == State::kSend; }
  void step(const HttpContext& context, bool readable, uint32_t now);
  // Acts on timeouts, and returns how long until the next one.
  uint32_t check_time(const HttpContext& context, uint32_t now);

 private:
  enum class State { kReceive, kSend, kLinger };
  enum class Body { kCommand, kSchema, kSchemaUri, kExtended, kPage };

  void receive(const HttpContext& context, uint32_t now);
  void respond(const HttpContext& context, uint32_t now);
  void respond_page(const HttpContext& context, uint32_t now);
  void respond_empty(const HttpContext& context, int status, uint32_t now);
  void begin(const HttpContext& context, int status, const char* content_type, size_t total, size_t buffered,
             uint32_t now, const char* page_headers = nullptr);
  void send(const HttpContext& context, uint32_t now);
  void discard();
  HttpStatus write_body(const HttpContext& context, TextSink& sink);

  int fd_ = -1;
  uint32_t address_ = 0;  // in network byte order
  State state_ = State::kReceive;
  // All of the input has been read. Closing a socket with unread input resets the connection, which can
  // take the response with it.
  bool input_done_ = false;
  Body body_ = Body::kCommand;
  uint32_t generation_ = 0;  // of the node tree when the schema was measured
  size_t body_length_ = 0;
  size_t body_queued_ = 0;
  uint32_t since_ = 0;    // when this state began
  uint32_t last_rx_ = 0;
  HttpRequest request_;
  SendBuffer out_;
};

}  // namespace prometheus
