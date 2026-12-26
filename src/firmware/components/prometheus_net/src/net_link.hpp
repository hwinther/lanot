// What `disconnects` and `stats` tell about the connection. No platform dependencies.
#pragma once

#include <cstdint>

#include "lanot/lanot_net.h"

namespace prometheus::net {

// Since the start, in RAM only. Times in milliseconds.
struct LinkHistory {
  uint32_t disconnects = 0;
  int64_t lost_at = 0;       // the last one
  int64_t connected_at = 0;  // the last time that it got an address
  uint8_t reason = 0;        // of the last one, a number of the SDK; 0 when it was not the radio but the address
  bool connected = false;
  // dBm, 0 when not known
  int8_t rssi = 0;         // the last one of this connection
  int8_t lowest_rssi = 0;  // since the start
  int8_t lost_rssi = 0;    // the last one before the last disconnect
};

// How often a device with mains power asks the driver for the signal, in milliseconds. The driver answers from memory with
// the last beacon. More often than the 6 seconds without beacons after which it gives up, so that the last sample before
// that is the last beacon that was heard.
constexpr int64_t kSignalInterval = 5000;

// Both SDKs have the numbers of IEEE 802.11 below 200 and the same ones of their own up to 206, but not after that.
enum class Sdk { kIdf, kEsp8266 };

// "other" for those that are not in it. The network layers check the numbers against the SDK they are built with.
const char* reason_name(uint8_t reason, Sdk sdk);

lanot_net_link_t describe_link(const LinkHistory& history, int64_t now, Sdk sdk);

}  // namespace prometheus::net
