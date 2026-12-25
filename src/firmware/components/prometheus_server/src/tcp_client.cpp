#include "prometheus/tcp_client.hpp"

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstring>

#include "socket_util.hpp"

namespace prometheus {

void TcpClient::open(int fd, uint32_t address, uint32_t now) {
  fd_ = fd;
  address_ = address;
  closing_ = false;
  last_active_ = now;
  input_length_ = 0;
  parser_ = FrameParser();
  out_.clear();
}

void TcpClient::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  out_.clear();
}

void TcpClient::handle(Dispatcher& dispatcher, const ServerOptions& options, const Frame& frame) {
  if (frame.command_length == 4 && memcmp(frame.command, "quit", 4) == 0) {
    closing_ = true;
    return;
  }
  BufferSink sink(out_.data(), SendBuffer::capacity());
  run_frame(dispatcher, frame, sink, origin_of(fd_, address_, options));
  out_.set(0, sink.length());
}

bool TcpClient::receive(uint32_t now) {
  const ssize_t count = recv(fd_, chunk_, kChunk, 0);
  if (count < 0) return would_block();
  if (count == 0) return false;
  input_ = chunk_;
  input_length_ = static_cast<size_t>(count);
  // The parser runs a command when the input ends right after its \r. Do not let the size of the chunk
  // cause that when the arguments are already here.
  if (input_length_ == kChunk && chunk_[kChunk - 1] == '\r' && recv(fd_, chunk_ + kChunk, 1, 0) == 1) ++input_length_;
  last_active_ = now;
  return true;
}

void TcpClient::step(Dispatcher& dispatcher, const ServerOptions& options, bool readable, uint32_t now) {
  while (is_open()) {
    if (out_.pending()) {
      if (!out_.flush(fd_)) return close();
      if (out_.pending()) return;
      last_active_ = now;
    }
    if (closing_) return close();
    Frame frame;
    if (parser_.next(input_, input_length_, frame)) {
      handle(dispatcher, options, frame);
      continue;
    }
    if (!readable) return;
    readable = false;  // once per step, so that one client cannot keep the others waiting
    if (!receive(now)) return close();
  }
}

uint32_t TcpClient::check_time(const ServerOptions& options, uint32_t now) {
  if (!is_open() || !out_.pending()) return UINT32_MAX;
  const uint32_t left = time_left(last_active_, options.tcp_send_timeout, now);
  if (left != 0) return left;
  close();
  return UINT32_MAX;
}

}  // namespace prometheus
