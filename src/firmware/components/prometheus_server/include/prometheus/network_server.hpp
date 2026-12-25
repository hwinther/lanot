// The UDP, TCP and HTTP servers of a device in one loop: UdpSocketServer, TcpSocketServer, JsonRestServer
// and MultiServer in the Python version. BSD sockets only, all of them non-blocking.
#pragma once

#include <atomic>
#include <cstdint>

#include "prometheus/http_client.hpp"
#include "prometheus/rate_limiter.hpp"
#include "prometheus/tcp_client.hpp"

namespace prometheus {

// About 21 kB with the default limits: make it static. Everything runs in the task that calls start(),
// run_once(), run() and stop(), command handlers included. Only request_stop() may be called from anywhere.
class NetworkServer {
 public:
  // `root` is the node the dispatcher was made for.
  NetworkServer(Dispatcher& dispatcher, const Node& root, const ServerOptions& options = ServerOptions())
      : dispatcher_(dispatcher), options_(options), http_context_{dispatcher, root, options_},
        limiter_(options.attempts_per_second, options.attempts_burst) {}
  ~NetworkServer() { stop(); }
  NetworkServer(const NetworkServer&) = delete;
  NetworkServer& operator=(const NetworkServer&) = delete;

  // Opens the ports. On failure nothing stays open and the reason has been logged.
  bool start();
  void stop();
  // Whether the ports are open. May be called from anywhere.
  bool started() const { return started_; }

  // Waits for at most `timeout_ms` for something to do, and does it. False when the server is not running,
  // or has stopped because the sockets broke.
  bool run_once(uint32_t timeout_ms);

  // start(), run_once() until request_stop(), stop(). False if it ended for another reason.
  bool run();
  // For Platform::request_stop(), the `die` command. The answer to the current command is still sent.
  // start() forgets earlier requests.
  void request_stop() { stop_requested_ = true; }
  bool stop_requested() const { return stop_requested_; }

  // The ports in use, 0 for a server that is not running.
  uint16_t udp_port() const { return port_of(udp_fd_); }
  uint16_t tcp_port() const { return port_of(tcp_fd_); }
  uint16_t http_port() const { return port_of(http_fd_); }

 private:
  struct Peer {
    uint32_t address = 0;  // address and port in network byte order
    uint16_t port = 0;
    bool used = false;
    uint32_t last_active = 0;
    FrameParser parser;
  };

  // An HTTP connection without a place yet
  struct Waiting {
    int fd = -1;
    uint32_t address = 0;
    uint32_t since = 0;
    uint32_t number = 0;  // tells who came first
  };

  static uint16_t port_of(int fd);
  int open_port(int type, int port, const char* name);
  Peer& find_peer(uint32_t address, uint16_t port, uint32_t now);
  void receive_datagrams(uint32_t now);
  bool allow_attempt(uint32_t address, uint32_t now);
  HttpClient* find_http_place(uint32_t address);
  void serve_waiting(uint32_t now);
  uint32_t check_waiting(uint32_t now);
  void accept_tcp(uint32_t now);
  void accept_http(uint32_t now);
  int accept_client(int listener, uint32_t now, uint32_t& address);
  void log(lanot_log_level_t level, const char* what, int error);

  Dispatcher& dispatcher_;
  const ServerOptions options_;
  const HttpContext http_context_;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> started_{false};
  int udp_fd_ = -1;
  int tcp_fd_ = -1;
  int http_fd_ = -1;
  bool accept_paused_ = false;
  uint32_t accept_paused_at_ = 0;

  Peer peers_[kUdpPeers];
  TcpClient tcp_clients_[kTcpClients];
  HttpClient http_clients_[kHttpClients];
  Waiting waiting_[kHttpWaiting];
  uint32_t next_number_ = 0;
  RateLimiter limiter_;
  char datagram_[kMaxDatagram + 1];  // one more, to notice what does not fit
  char reply_[kMaxReply];
};

}  // namespace prometheus
