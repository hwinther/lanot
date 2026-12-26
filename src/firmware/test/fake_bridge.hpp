// What the bridge needs from the chip.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "prometheus/bridge.hpp"

// What stays when the power goes.
class FakeBridgeStore final : public prometheus::BridgeStore {
 public:
  prometheus::NodeKeys keys = {};
  prometheus::WantedVersions wanted = {};
  bool readable = true;
  bool writable = true;
  int writes = 0;

  bool load(prometheus::NodeKeys* out_keys, prometheus::WantedVersions* out_wanted) override {
    *out_keys = keys;
    *out_wanted = wanted;
    return readable;
  }
  bool save_keys(const prometheus::NodeKeys& in) override {
    if (writable) keys = in;
    writes += writable ? 1 : 0;
    return writable;
  }
  bool save_wanted(const prometheus::WantedVersions& in) override {
    if (writable) wanted = in;
    writes += writable ? 1 : 0;
    return writable;
  }
};

class FakeBridgeHal final : public prometheus::BridgeHal {
 public:
  std::function<int64_t()> clock;
  int64_t clock_us = 0;  // without `clock`
  bool image_settled = true;
  int locked = 0;
  bool sent_with_lock = false;
  std::vector<std::pair<std::string, std::string>> sent;  // the address, 6 bytes, and the message
  std::function<void(const std::string& message)> on_send;

  int64_t now_us() override { return clock ? clock() : clock_us; }
  bool send(const uint8_t (&node)[prometheus::kNodeAddressSize], const char* data, size_t length) override {
    sent_with_lock |= locked != 0;
    sent.push_back({std::string(reinterpret_cast<const char*>(node), sizeof node), std::string(data, length)});
    if (on_send) on_send(sent.back().second);
    return true;
  }
  bool settled() override { return image_settled; }
  void lock() override { ++locked; }
  void unlock() override { --locked; }
};
