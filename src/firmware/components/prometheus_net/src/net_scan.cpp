#include "net_scan.hpp"

#include <cstring>
#include <new>

#include "prometheus/args.hpp"
#include "prometheus/url_decode.hpp"

namespace prometheus::net {

void NetworkList::add(const char* ssid, int rssi) {
  const size_t length = strlen(ssid);
  if (length == 0 || length >= sizeof Entry::ssid || !valid_utf8(ssid, length) || has_control(ssid, length)) return;
  if (rssi < -128) rssi = -128;
  if (rssi > 0) rssi = 0;

  // Where the name is, or else a new place at the end, or the place of the weakest
  size_t place = 0;
  while (place < size_ && strcmp(entries_[place].ssid, ssid) != 0) ++place;
  if (place < size_ || size_ == kCapacity) {
    if (place == kCapacity) --place;
    if (entries_[place].rssi >= rssi) return;
  } else {
    ++size_;
  }
  for (; place > 0 && entries_[place - 1].rssi < rssi; --place) entries_[place] = entries_[place - 1];
  memcpy(entries_[place].ssid, ssid, length + 1);
  entries_[place].rssi = static_cast<signed char>(rssi);
}

lanot_err_t Scan::request() {
  if (!possible_) return LANOT_ERR_INVALID_STATE;
  if (list_ == nullptr) list_ = new (std::nothrow) NetworkList;
  if (list_ == nullptr) return LANOT_ERR_NO_MEM;
  list_->clear();
  requested_ = true;
  return LANOT_OK;
}

void Scan::update(bool running, bool possible, bool setup_open) {
  running_ = running;
  possible_ = possible;
  if (setup_open) return;
  delete list_;
  list_ = nullptr;
}

}  // namespace prometheus::net
