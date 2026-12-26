// Decides when to connect, when to give up and when the setup network is open. No platform dependencies:
// the platform passes in events and the time in milliseconds, and implements Radio.
//
// Not thread safe; the platform calls it from one task.
#pragma once

#include <cstdint>

#include "lanot/lanot_net.h"
#include "net_link.hpp"
#include "net_text.hpp"

namespace prometheus::net {

class Radio {
 public:
  // Which parts of the radio are on. Neither: the radio is off. Calling it again with the same values is fine.
  virtual void set_radio(bool station, bool setup) = 0;
  // One attempt to join a network. False when it could not be started.
  virtual bool connect(const Credentials& credentials) = 0;
  // Ends an attempt or a connection. The event that follows is ignored by the machine.
  virtual void disconnect() = 0;
  // Looks for networks. False when it could not be started. Machine::on_scan_done() when it is over.
  virtual bool start_scan() = 0;
  // Ends a scan. The machine does not wait for an event.
  virtual void stop_scan() = 0;
  // nullptr erases them.
  virtual void store(const Credentials* credentials) = 0;
  virtual void notify(lanot_net_event_t event) = 0;

 protected:
  ~Radio() = default;
};

class Machine {
 public:
  static constexpr int64_t kNever = INT64_MAX;
  static constexpr int64_t kConnectTimeout = 30000;  // including DHCP; the same as in pnetwork.py
  static constexpr int64_t kFirstRetry = 1000;       // doubles for every failure
  static constexpr int64_t kLastRetry = 30000;
  static constexpr int64_t kLastRetryStationOnly = 60000;  // every attempt costs a battery node a scan of all channels
  static constexpr int64_t kSetupRetry = 60000;            // an attempt disturbs the setup network
  static constexpr int kTrialAttempts = 3;     // before new credentials are given up
  static constexpr int kFallbackAttempts = 5;  // before the setup network opens
  static constexpr int64_t kSetupGrace = 10000;  // so that whoever set it up can read the new address
  static constexpr int64_t kScanTimeout = 10000;  // it takes about 3 seconds

  // `setup_window` in milliseconds, or kNever. `station_only` is for battery nodes: the setup network never opens, and
  // the pauses between attempts get longer.
  Machine(Radio& radio, int64_t setup_window, bool station_only = false)
      : radio_(radio), window_(setup_window), station_only_(station_only) {}

  // `stored` is nullptr without credentials.
  void start(const Credentials* stored, int64_t now);

  // From the platform.
  void on_connected(int64_t now);  // has an IP address
  // `reason` is the number of the SDK, only for link().
  void on_disconnected(lanot_net_error_t error, int64_t now, uint8_t reason = 0);
  void on_signal(int rssi);  // dBm, of the network it is connected to
  void on_address_lost(int64_t now);
  void on_setup_client(bool joined, int64_t now);
  void on_scan_done();

  // From the user.
  void set_credentials(const Credentials& credentials, int64_t now);
  void forget(int64_t now);
  void open_setup(int64_t now);
  // Looks for networks once, if can_scan().
  void scan(int64_t now);

  // Call tick() no later than at next().
  int64_t next() const {
    const int64_t first = step_at_ < setup_until_ ? step_at_ : setup_until_;
    return first < scan_until_ ? first : scan_until_;
  }
  void tick(int64_t now);

  lanot_net_mode_t mode() const;
  lanot_net_error_t error() const { return error_; }
  const LinkHistory& link() const { return link_; }
  bool setup_open() const { return setup_ && !setup_closing_; }
  bool scanning() const { return scan_until_ != kNever; }
  // The radio cannot look for networks and join one at the same time, and joining comes first.
  bool can_scan() const {
    return setup_open() && !scanning() && !trial_ && station_ != Station::kConnecting;
  }
  // nullptr without credentials.
  const Credentials* active() const { return trial_ ? &candidate_ : has_stored_ ? &stored_ : nullptr; }

 private:
  enum class Station {
    kIdle,
    kWaiting,     // until step_at_; events from the radio are ignored
    kConnecting,  // until step_at_, when it has taken too long
    kConnected,
  };

  void attempt(int64_t now);
  void failed(lanot_net_error_t error, int64_t now);
  void wait(int64_t delay, int64_t now);
  void resume_stored(int64_t now);
  void show_setup(bool manual, int64_t now);
  void close_setup(int64_t now);
  void cancel_scan();
  void restart_window(int64_t now) { setup_until_ = window_ == kNever ? kNever : now + window_; }
  // Only the station can scan.
  void update_radio() { radio_.set_radio(station_ != Station::kIdle || scanning(), setup_); }

  Radio& radio_;
  const int64_t window_;
  const bool station_only_;

  Station station_ = Station::kIdle;
  int64_t step_at_ = kNever;
  int failures_ = 0;
  lanot_net_error_t error_ = LANOT_NET_ERROR_NONE;
  LinkHistory link_;

  Credentials stored_ = {};
  Credentials candidate_ = {};
  bool has_stored_ = false;
  bool trial_ = false;     // candidate_ is being tried
  bool has_worked_ = false;  // the stored credentials, since startup

  bool setup_ = false;
  bool setup_manual_ = false;   // opened by the user, so connecting does not close it
  bool setup_closing_ = false;  // connected, and open only for the grace period
  bool setup_fallback_used_ = false;
  int setup_clients_ = 0;
  int64_t setup_until_ = kNever;

  int64_t scan_until_ = kNever;  // when it has taken too long; kNever when there is none
};

}  // namespace prometheus::net
