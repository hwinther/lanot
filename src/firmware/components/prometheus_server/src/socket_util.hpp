#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/dispatcher.hpp"
#include "prometheus/frame.hpp"
#include "prometheus/server_options.hpp"

namespace prometheus {

// Milliseconds since some point in the past; wraps around, so only differences mean anything.
uint32_t now_ms();

// How much of `timeout` is left at `now`, 0 when it has passed.
inline uint32_t time_left(uint32_t since, uint32_t timeout, uint32_t now) {
  const uint32_t elapsed = now - since;
  return elapsed < timeout ? timeout - elapsed : 0;
}

bool set_nonblocking(int fd);
// The last call failed only because there was nothing to do.
bool would_block();

// Where a TCP connection comes from. `address` is that of the client, in network byte order.
Origin origin_of(int fd, uint32_t address, const ServerOptions& options);

// Runs one frame from UDP or TCP. The answer is in `sink`, empty if there is none.
void run_frame(Dispatcher& dispatcher, const Frame& frame, BufferSink& sink, Origin origin);

}  // namespace prometheus
