// A NetworkServer on loopback and clients for it, all in one thread: nothing happens on the server until
// pump() runs its loop.
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <string>
#include <vector>

#include "check.hpp"
#include "prometheus/network_server.hpp"

inline int64_t test_ms() {
  timespec time = {};
  clock_gettime(CLOCK_MONOTONIC, &time);
  return static_cast<int64_t>(time.tv_sec) * 1000 + time.tv_nsec / 1000000;
}

inline prometheus::ServerOptions loopback_options() {
  prometheus::ServerOptions options;
  options.udp_port = options.tcp_port = options.http_port = 0;
  options.bind_address = INADDR_LOOPBACK;
  // All clients come from one address here. The limits per address have tests of their own.
  options.tcp_per_address = options.http_per_address = options.http_waiting_per_address = 0;
  options.attempts_per_second = 0;
  return options;
}

// Runs the loop until there is nothing left to do. Loopback delivers at once, so no waiting is needed.
inline void pump(prometheus::NetworkServer& server, int rounds = 60) {
  for (int i = 0; i < rounds; ++i) CHECK(server.run_once(0));
}

inline void pump_for(prometheus::NetworkServer& server, int milliseconds) {
  const int64_t end = test_ms() + milliseconds;
  while (test_ms() < end) CHECK(server.run_once(5));
}

class TestClient {
 public:
  // `host` is the last number of its own address, 127.0.0.x
  TestClient(int type, uint16_t port, int receive_buffer = 0, uint32_t host = 1) : fd_(socket(AF_INET, type, 0)) {
    CHECK(fd_ >= 0);
    if (receive_buffer != 0) setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &receive_buffer, sizeof receive_buffer);
    const int on = 1;
    if (type == SOCK_STREAM) setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl((INADDR_LOOPBACK & ~0xFFu) | host);
    CHECK_EQ(bind(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address), 0);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    CHECK_EQ(connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address), 0);
    CHECK_EQ(fcntl(fd_, F_SETFL, O_NONBLOCK), 0);
  }
  ~TestClient() { close(); }
  TestClient(const TestClient&) = delete;
  TestClient& operator=(const TestClient&) = delete;

  void close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
  }
  void half_close() { shutdown(fd_, SHUT_WR); }

  // How much was taken; everything, unless the server has stopped reading.
  size_t send(const std::string& data) {
    const ssize_t sent = ::send(fd_, data.data(), data.size(), MSG_NOSIGNAL);
    return sent < 0 ? 0 : static_cast<size_t>(sent);
  }

  // One read: a datagram, or a piece of a stream. Empty when there is nothing.
  std::string read(size_t size = 65536) {
    std::string data(size, '\0');
    const ssize_t count = recv(fd_, &data[0], size, 0);
    if (count == 0) closed_ = true;
    if (count < 0 && errno != EAGAIN) reset_ = closed_ = true;
    data.resize(count > 0 ? static_cast<size_t>(count) : 0);
    return data;
  }
  std::string read_all() {
    std::string all;
    for (std::string part = read(); !part.empty(); part = read()) all += part;
    return all;
  }
  // As read_all(); afterwards these tell whether the server ended the connection, and if it was reset.
  bool closed() const { return closed_; }
  bool was_reset() const { return reset_; }

 private:
  int fd_;
  bool closed_ = false;
  bool reset_ = false;
};

// Sends to the server and returns what comes back.
inline std::string exchange(prometheus::NetworkServer& server, TestClient& client, const std::string& data) {
  CHECK_EQ(client.send(data), data.size());
  pump(server);
  return client.read_all();
}

// One request on a connection of its own, until the server closes it.
inline std::string http_request(prometheus::NetworkServer& server, const std::string& request) {
  TestClient client(SOCK_STREAM, server.http_port());
  CHECK_EQ(client.send(request), request.size());
  std::string response;
  const int64_t end = test_ms() + 5000;
  while (!client.closed() && test_ms() < end) {
    CHECK(server.run_once(5));
    response += client.read_all();
  }
  CHECK(client.closed());
  CHECK(!client.was_reset());
  return response;
}

inline std::string http_get(prometheus::NetworkServer& server, const std::string& target) {
  return http_request(server, "GET /" + target + " HTTP/1.1\r\nHost: test\r\n\r\n");
}

// "200 body", after checking that the response is well-formed.
inline std::string http_result(const std::string& response) {
  const size_t end = response.find("\r\n\r\n");
  CHECK(response.compare(0, 9, "HTTP/1.1 ") == 0 && end != std::string::npos);
  if (response.size() < 12 || end == std::string::npos) return "broken response: " + response;
  const std::string head = response.substr(0, end + 2);
  const std::string body = response.substr(end + 4);
  CHECK(head.find("\r\nContent-Length: " + std::to_string(body.size()) + "\r\n") != std::string::npos);
  return response.substr(9, 3) + " " + body;
}
