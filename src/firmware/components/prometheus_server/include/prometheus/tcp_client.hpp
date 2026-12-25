// One connection to the TCP server.
#pragma once

#include <cstdint>

#include "prometheus/dispatcher.hpp"
#include "prometheus/frame.hpp"
#include "prometheus/send_buffer.hpp"
#include "prometheus/server_options.hpp"

namespace prometheus {

class TcpClient {
 public:
  bool is_open() const { return fd_ >= 0; }
  int fd() const { return fd_; }
  void open(int fd, uint32_t address, uint32_t now);
  uint32_t address() const { return address_; }
  void close();

  // Nothing is read while an answer waits to be sent.
  bool wants_write() const { return out_.pending(); }
  void step(Dispatcher& dispatcher, const ServerOptions& options, bool readable, uint32_t now);
  // Closes a client that does not read; otherwise how long until that has to be checked again.
  uint32_t check_time(const ServerOptions& options, uint32_t now);
  uint32_t idle(uint32_t now) const { return now - last_active_; }

 private:
  static constexpr size_t kChunk = 128;

  bool receive(uint32_t now);
  void handle(Dispatcher& dispatcher, const ServerOptions& options, const Frame& frame);

  int fd_ = -1;
  uint32_t address_ = 0;  // in network byte order
  bool closing_ = false;
  uint32_t last_active_ = 0;
  const char* input_ = nullptr;  // what is left of chunk_
  size_t input_length_ = 0;
  char chunk_[kChunk + 1];
  FrameParser parser_;
  SendBuffer out_;
};

}  // namespace prometheus
