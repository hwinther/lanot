#include "prometheus/network_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>

#include "socket_util.hpp"

namespace prometheus {

namespace {

constexpr int kBacklog = 4;
constexpr int kDatagramsPerRound = 4;
constexpr uint32_t kAcceptPause = 100;

void close_fd(int& fd) {
  if (fd >= 0) close(fd);
  fd = -1;
}

}  // namespace

void NetworkServer::log(lanot_log_level_t level, const char* what, int error) {
  char message[80];
  snprintf(message, sizeof message, "server: %s, error %d", what, error);
  dispatcher_.platform().log(level, message);
}

uint16_t NetworkServer::port_of(int fd) {
  sockaddr_in address = {};
  socklen_t length = sizeof address;
  if (fd < 0 || getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0) return 0;
  return ntohs(address.sin_port);
}

int NetworkServer::open_port(int type, int port, const char* name) {
  int fd = socket(AF_INET, type, 0);
  if (fd >= 0) {
    // Without this a restarted TCP server cannot have its port back for a while. Not for UDP: there it would
    // let a second socket take over the port without an error.
    const int on = 1;
    if (type == SOCK_STREAM) setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(options_.bind_address);
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (fd < FD_SETSIZE && set_nonblocking(fd) &&
        bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 &&
        (type != SOCK_STREAM || listen(fd, kBacklog) == 0)) {
      return fd;
    }
  }
  const int error = errno;
  close_fd(fd);
  char what[48];
  snprintf(what, sizeof what, "cannot open %s port %d", name, port);
  log(LANOT_LOG_ERROR, what, error);
  return -1;
}

bool NetworkServer::start() {
  if (started_) return true;
  stop_requested_ = false;
  accept_paused_ = false;
  for (Peer& peer : peers_) peer.used = false;
  if (options_.udp_port >= 0) udp_fd_ = open_port(SOCK_DGRAM, options_.udp_port, "udp");
  if (options_.tcp_port >= 0) tcp_fd_ = open_port(SOCK_STREAM, options_.tcp_port, "tcp");
  if (options_.http_port >= 0) http_fd_ = open_port(SOCK_STREAM, options_.http_port, "http");
  started_ = (udp_fd_ >= 0 || options_.udp_port < 0) && (tcp_fd_ >= 0 || options_.tcp_port < 0) &&
             (http_fd_ >= 0 || options_.http_port < 0);
  if (!started_) {
    stop();
    return false;
  }
  char message[80];
  snprintf(message, sizeof message, "server: listening on udp %u, tcp %u, http %u", udp_port(), tcp_port(),
           http_port());
  dispatcher_.platform().log(LANOT_LOG_INFO, message);
  return true;
}

void NetworkServer::stop() {
  for (TcpClient& client : tcp_clients_) client.close();
  for (HttpClient& client : http_clients_) client.close();
  close_fd(udp_fd_);
  close_fd(tcp_fd_);
  close_fd(http_fd_);
  started_ = false;
}

bool NetworkServer::run() {
  bool running = start();
  while (running && !stop_requested_) running = run_once(500);
  stop();
  return running;
}

NetworkServer::Peer& NetworkServer::find_peer(uint32_t address, uint16_t port, uint32_t now) {
  Peer* chosen = &peers_[0];
  for (Peer& peer : peers_) {
    if (peer.used && peer.address == address && peer.port == port) {
      // An old piece of a frame would end up in front of the next command
      if (now - peer.last_active >= options_.udp_fragment_timeout) peer.parser = FrameParser();
      peer.last_active = now;
      return peer;
    }
    if (chosen->used && (!peer.used || now - peer.last_active > now - chosen->last_active)) chosen = &peer;
  }
  chosen->address = address;
  chosen->port = port;
  chosen->used = true;
  chosen->last_active = now;
  chosen->parser = FrameParser();
  return *chosen;
}

void NetworkServer::receive_datagrams(uint32_t now) {
  for (int i = 0; i < kDatagramsPerRound; ++i) {
    sockaddr_in from = {};
    socklen_t from_length = sizeof from;
    const ssize_t count =
        recvfrom(udp_fd_, datagram_, sizeof datagram_, 0, reinterpret_cast<sockaddr*>(&from), &from_length);
    // Errors belong to a datagram sent earlier; the socket itself is fine
    if (count < 0) return;
    if (count == 0 || static_cast<size_t>(count) > kMaxDatagram) continue;

    Peer& peer = find_peer(from.sin_addr.s_addr, from.sin_port, now);
    const char* data = datagram_;
    size_t length = static_cast<size_t>(count);
    Frame frame;
    while (peer.parser.next(data, length, frame)) {
      BufferSink sink(reply_, sizeof reply_);
      run_frame(dispatcher_, frame, sink);
      if (sink.length() == 0) continue;
      // One datagram per answer. If it cannot be sent it is lost, as datagrams are.
      sendto(udp_fd_, reply_, sink.length(), MSG_NOSIGNAL, reinterpret_cast<const sockaddr*>(&from), from_length);
    }
  }
}

int NetworkServer::accept_client(int listener, uint32_t now) {
  const int fd = accept(listener, nullptr, nullptr);
  if (fd < 0) {
    if (!would_block() && errno != ECONNABORTED) {
      // Out of sockets or memory. The connection may still be waiting, and select() would return at once.
      accept_paused_ = true;
      accept_paused_at_ = now;
      log(LANOT_LOG_WARN, "cannot accept a connection", errno);
    }
    return -1;
  }
  const int on = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
  if (fd >= FD_SETSIZE || !set_nonblocking(fd)) {
    close(fd);
    return -1;
  }
  return fd;
}

void NetworkServer::accept_tcp(uint32_t now) {
  const int fd = accept_client(tcp_fd_, now);
  if (fd < 0) return;
  TcpClient* place = &tcp_clients_[0];
  for (TcpClient& client : tcp_clients_) {
    if (!place->is_open()) break;
    if (!client.is_open() || client.idle(now) > place->idle(now)) place = &client;
  }
  if (place->is_open()) {
    if (place->idle(now) < options_.tcp_idle) {
      dispatcher_.platform().log(LANOT_LOG_WARN, "server: too many tcp clients, turned one away");
      close(fd);
      return;
    }
    place->close();
  }
  place->open(fd, now);
}

bool NetworkServer::http_has_place() const {
  for (const HttpClient& client : http_clients_) {
    if (!client.is_open() || client.is_lingering()) return true;
  }
  return false;
}

void NetworkServer::accept_http(uint32_t now) {
  const int fd = accept_client(http_fd_, now);
  if (fd < 0) return;
  HttpClient* place = nullptr;
  for (HttpClient& client : http_clients_) {
    if (!client.is_open()) {
      place = &client;
      break;
    }
    if (client.is_lingering()) place = &client;
  }
  if (place == nullptr) {
    close(fd);
    return;
  }
  place->close();
  place->open(fd, now);
}

bool NetworkServer::run_once(uint32_t timeout_ms) {
  if (!started_) return false;
  uint32_t now = now_ms();
  uint32_t wait = timeout_ms;
  for (TcpClient& client : tcp_clients_) wait = std::min(wait, client.check_time(options_, now));
  for (HttpClient& client : http_clients_) wait = std::min(wait, client.check_time(http_context_, now));
  if (accept_paused_) {
    const uint32_t left = time_left(accept_paused_at_, kAcceptPause, now);
    accept_paused_ = left != 0;
    if (accept_paused_) wait = std::min(wait, left);
  }

  fd_set readable;
  fd_set writable;
  FD_ZERO(&readable);
  FD_ZERO(&writable);
  int highest = -1;
  const auto add = [&highest](int fd, fd_set& set) {
    if (fd < 0) return;
    FD_SET(fd, &set);
    highest = std::max(highest, fd);
  };
  add(udp_fd_, readable);
  if (!accept_paused_) {
    add(tcp_fd_, readable);
    // Requests are short, so a client that finds all places taken waits in the queue of the socket
    if (http_has_place()) add(http_fd_, readable);
  }
  for (TcpClient& client : tcp_clients_) add(client.fd(), client.wants_write() ? writable : readable);
  for (HttpClient& client : http_clients_) add(client.fd(), client.wants_write() ? writable : readable);

  timeval timeout = {};
  timeout.tv_sec = static_cast<decltype(timeout.tv_sec)>(wait / 1000);
  timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(wait % 1000 * 1000);
  const int ready = select(highest + 1, &readable, &writable, nullptr, &timeout);
  if (ready < 0) {
    if (errno == EINTR) return true;
    log(LANOT_LOG_ERROR, "select failed, stopping", errno);
    stop();
    return false;
  }
  if (ready == 0) return true;

  now = now_ms();
  for (TcpClient& client : tcp_clients_) {
    if (!client.is_open()) continue;
    const bool can_read = FD_ISSET(client.fd(), &readable);
    if (can_read || FD_ISSET(client.fd(), &writable)) client.step(dispatcher_, can_read, now);
  }
  for (HttpClient& client : http_clients_) {
    if (!client.is_open()) continue;
    const bool can_read = FD_ISSET(client.fd(), &readable);
    if (can_read || FD_ISSET(client.fd(), &writable)) client.step(http_context_, can_read, now);
  }
  if (udp_fd_ >= 0 && FD_ISSET(udp_fd_, &readable)) receive_datagrams(now);
  if (tcp_fd_ >= 0 && FD_ISSET(tcp_fd_, &readable)) accept_tcp(now);
  if (http_fd_ >= 0 && FD_ISSET(http_fd_, &readable)) accept_http(now);
  return true;
}

}  // namespace prometheus
