// The HTTP/JSON interface without the HTTP: handle_request() of JsonRestServer in the Python version.
#pragma once

#include <cstddef>

#include "prometheus/dispatcher.hpp"

namespace prometheus {

enum class HttpStatus {
  kOk = 200,
  kBadRequest = 400,
  kNotFound = 404,
};

class JsonApi {
 public:
  explicit JsonApi(Dispatcher& dispatcher) : dispatcher_(dispatcher) {}

  // `target` is the request target without the leading slash: "api/led/value?value=true&callback=f". Arguments
  // are percent-decoded; the path is not, and one with a % is unknown.
  // Writes the body to `sink`, and nothing unless the result is kOk. Commands have side effects, so a
  // server that needs Content-Length has to buffer the body rather than ask twice. The content type is
  // kContentType. favicon.ico belongs to the server.
  HttpStatus handle(const char* target, size_t length, TextSink& sink);

  static constexpr const char* kContentType = "application/vnd.api+json";

 private:
  Dispatcher& dispatcher_;
};

}  // namespace prometheus
