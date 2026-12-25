// The names that a scan for networks found, and whether there is something to tell yet. No platform dependencies.
#pragma once

#include <cstddef>

#include "lanot/lanot_net.h"

namespace prometheus::net {

// The strongest networks, one entry for each name.
class NetworkList {
 public:
  static constexpr size_t kCapacity = 20;

  void clear() { size_ = 0; }
  // Leaves out names that nobody could pick: empty ones, which is how a hidden network shows up, and those that are not
  // UTF-8 or have control characters, which HTTP refuses as an argument. So a list can use a tab between names.
  void add(const char* ssid, int rssi);
  size_t size() const { return size_; }
  // The strongest first.
  const char* name(size_t index) const { return entries_[index].ssid; }

 private:
  struct Entry {
    char ssid[LANOT_NET_SSID_SIZE];
    signed char rssi;
  };
  Entry entries_[kCapacity];
  size_t size_ = 0;
};

// A scan is asked for in one task and done in another. This is what both look at, so the platform guards it with a mutex.
//
// From request() on there is no result until that scan is over, however it ended. So whoever sees one after asking for a
// scan knows that it is new.
class Scan {
 public:
  Scan() = default;
  ~Scan() { delete list_; }
  Scan(const Scan&) = delete;
  Scan& operator=(const Scan&) = delete;

  // The task that wants a scan. With pending() there is one already, and nothing to do.
  bool pending() const { return requested_ || running_; }
  // LANOT_OK: tell the network task, or withdraw() if that does not work.
  lanot_err_t request();
  void withdraw() { requested_ = false; }
  // nullptr when there is none. Empty when nothing was found, or the scan failed.
  const NetworkList* result() const { return pending() ? nullptr : list_; }

  // The network task. The request has reached it.
  void taken() { requested_ = false; }
  // After every change, with what the state machine says. Without the setup network the memory of the list is freed.
  void update(bool running, bool possible, bool setup_open);
  void add(const char* ssid, int rssi) {
    if (list_ != nullptr) list_->add(ssid, rssi);
  }

 private:
  NetworkList* list_ = nullptr;
  bool requested_ = false;
  bool running_ = false;
  bool possible_ = false;
};

}  // namespace prometheus::net
