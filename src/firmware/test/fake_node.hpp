// A sleeping node with its code from prometheus_battery, for tests of what it and a bridge say to each other. What the chip
// does when it starts, the bootloader included, is played by Chip. Include it in one file of a program.
#pragma once

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <cstdio>
#include <cstring>
#include <sstream>

#include "check.hpp"
#include "fake_devices.hpp"
#include "fake_low_power.hpp"
#include "prometheus/battery_node.hpp"
#include "prometheus/node_updater.hpp"

using namespace prometheus;


constexpr int64_t kSecond = FakeLowPowerHal::kSecond;
constexpr int64_t kDay = 86400;
constexpr int kDoor = 0;
constexpr int kBattery = 6;
const char kNodeId[] = "a0b1c2d3e4f5";
const char kBoardText[] = "board = test\ndoor0 = 0\nbattery0 = 6\n";
const char kBase[] =
    "device = room-sensor\nroom = office\n[Bridge bridge]\naddress = 02:00:00:00:00:01\n[Contact door]\npin = door0\n"
    "[Battery battery]\npin = battery0\n";
const char kOta[] = "[Ota ota]\nurl = https://example.com/{board}.ota.bin\n";
// The first message set of every heartbeat
const char kReport[] = "office_door_open office_battery_4000 office_firmware_";

// Test keys, for nothing else
inline std::string test_key(int first) {
  std::string key;
  for (int i = 0; i < 32; ++i) key += static_cast<char>(first + i);
  return key;
}

inline std::string mac(const std::string& key, const std::vector<std::string>& parts) {
  std::string text;
  for (const std::string& part : parts) text += std::to_string(part.size()) + ":" + part + ",";
  unsigned char digest[32];
  unsigned size = sizeof digest;
  HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), reinterpret_cast<const unsigned char*>(text.data()),
       text.size(), digest, &size);
  std::string hex;
  char two[3];
  for (const unsigned char byte : digest) {
    snprintf(two, sizeof two, "%02x", byte);
    hex += two;
  }
  return hex;
}

inline std::vector<std::string> words(const std::string& text) {
  std::istringstream stream(text);
  std::vector<std::string> result;
  for (std::string word; stream >> word;) result.push_back(word);
  return result;
}

inline std::string no_update(const std::string& key, const std::string& id, const std::string& nonce) {
  return "lanot1 none " + mac(key, {"lanot1-node", "none", id, nonce});
}
inline std::string update_to(const std::string& version, const std::string& key, const std::string& id,
                      const std::string& nonce) {
  return "lanot1 update " + version + " " + mac(key, {"lanot1-node", "update", id, nonce, version});
}

struct PowerCut {};
struct Restart {};

// What stays when the power goes, the two slots and the state that the bootloader keeps of the running one.
struct Flash {
  enum class Trial { kNone, kNew, kPending };
  std::string running = "v1.0.0";
  std::string other;  // empty: nothing to go back to
  Trial trial = Trial::kNone;
  std::string key = test_key(1);  // empty: none
  UpdateRecord record = {};
};

class FakeUpdateHal final : public UpdateHal {
 public:
  FakeUpdateHal(Flash& memory, FakeLowPowerHal& chip) : flash(memory), room(chip) {}

  bool checks_signatures() override { return has_public_key; }
  bool load_key(uint8_t (&key)[kDeviceKeySize]) override {
    if (flash.key.empty() || (loses_key && flash.running == "v1.1.0")) return false;
    flash.key.copy(reinterpret_cast<char*>(key), sizeof key);
    return true;
  }
  void load_record(UpdateRecord* record) override { *record = flash.record; }
  bool save_record(const UpdateRecord& record) override {
    step();
    if (flash_broken) return false;
    flash.record = record;
    ++saves;
    step();
    return true;
  }
  bool on_trial() override { return flash.trial == Flash::Trial::kPending; }
  bool confirm() override {
    step();
    if (cannot_confirm) return false;
    flash.trial = Flash::Trial::kNone;
    step();
    return true;
  }
  void go_back() override {
    if (flash.other.empty()) return;
    std::swap(flash.running, flash.other);
    flash.trial = Flash::Trial::kNone;
    throw Restart();
  }
  const char* join_network() override {
    ++joins;
    step();
    room.clock_us += 3 * kSecond;
    return join_error;
  }
  const char* install(const char* source) override {
    ++downloads;
    url = source;
    step();
    room.clock_us += 30 * kSecond;
    if (install_error != nullptr) return install_error;
    flash.other = flash.running;
    flash.running = offered_image;
    flash.trial = Flash::Trial::kNew;
    step();
    throw Restart();
  }

  Flash& flash;
  FakeLowPowerHal& room;
  bool has_public_key = true;
  bool flash_broken = false;
  bool cannot_confirm = false;
  bool loses_key = false;  // the new image cannot read it
  const char* join_error = nullptr;
  const char* install_error = nullptr;
  std::string offered_image = "v1.1.0";
  std::string url;
  int saves = 0;
  int joins = 0;
  int downloads = 0;
  int cut_after = -1;  // the power goes at the n-th step from now
  int steps = 0;

 private:
  void step() {
    ++steps;
    if (cut_after == 0) {
      cut_after = -1;
      throw PowerCut();
    }
    if (cut_after > 0) --cut_after;
  }
};

class Chip {
 public:
  explicit Chip(const std::string& text = std::string(kBase) + kOta) : update_hal(flash, room) {
    core_init(&platform, &hal);
    room.levels[kDoor] = false;
    room.millivolts[kBattery] = 2000;
    CHECK_EQ(board.parse(kBoardText, strlen(kBoardText), nullptr), LANOT_OK);
    BatteryConfigError error;
    CHECK_EQ(device.parse(text.data(), text.size(), nullptr), LANOT_OK);
    const bool ok = load_battery_config(device, board, kEsp32C6Pins, &config, &error) == LANOT_OK;
    check::that(ok, __FILE__, __LINE__, error.message);
    room.answer = [this](const std::string& message) { return bridge(message); };
  }

  // One time awake, and every start that follows at once from it. Returns what the bridge got, without the questions.
  std::string run() {
    questions.clear();
    room.received.clear();
    room.radio_starts = 0;
    room.listened_us = 0;
    std::string result;
    restarts = 0;
    while (true) {
      const std::string version = flash.running;
      const NodeIdentity node = {id.c_str(), "test", version.c_str()};
      NodeUpdater updater(room, update_hal, config, node, state.update);
      BatteryNode battery_node(room, config, state, nullptr, &updater);
      bool restarted = true;
      try {
        plan = battery_node.wake_up();
        restarted = false;
      } catch (const Restart&) {
        reset(false);
      } catch (const PowerCut&) {
        reset(false);
      }
      if (!restarted) break;
      if (++restarts > 5) {
        CHECK(!"restarts for ever");
        break;
      }
    }
    for (const std::string& message : room.received) {
      if (message.compare(0, 6, "lanot1") == 0) continue;
      result += (result.empty() ? "" : " ") + message;
    }
    return result;
  }
  std::string next() {
    room.deep_sleep(plan);
    return run();
  }
  // Heartbeats and retries for so many seconds.
  void pass(int64_t seconds) {
    const int64_t end = room.clock_us + seconds * kSecond;
    while (plan.wake_at_us < end) next();
  }
  // Anything but a deep sleep. The bootloader goes back when the image is on trial already.
  void reset(bool fault) {
    state = {};
    room.reset(fault);
    if (flash.trial == Flash::Trial::kPending) {
      std::swap(flash.running, flash.other);
      flash.trial = Flash::Trial::kNone;
    } else if (flash.trial == Flash::Trial::kNew) {
      flash.trial = Flash::Trial::kPending;
    }
  }

  // The bridge
  std::vector<std::pair<int64_t, std::string>> bridge(const std::string& message) {
    if (message.compare(0, 11, "lanot1 ask ") != 0) return {};
    const std::vector<std::string> parts = words(message);
    CHECK_EQ(parts.size(), size_t{7});
    if (parts.size() != 7) return {};
    questions.push_back(message);
    nonce = parts[5];
    nonces.push_back(nonce);
    version_seen = parts[4];
    CHECK_STR(parts[6], mac(flash.key, {"lanot1-node", "ask", kNodeId, parts[2], parts[3], parts[4], nonce}));
    CHECK_STR(parts[2] + " " + parts[3], "office test");
    if (forged) return forged(nonce);
    if (!answers) return {};
    if (offer.empty() || offer == version_seen) return {{answer_after_us, no_update(flash.key, kNodeId, nonce)}};
    return {{answer_after_us, update_to(offer, flash.key, kNodeId, nonce)}};
  }
  bool answers = true;
  std::string offer;  // the version that this node should have
  int64_t answer_after_us = 5000;
  std::function<std::vector<std::pair<int64_t, std::string>>(const std::string& nonce)> forged;
  std::string nonce;
  std::vector<std::string> nonces;
  std::vector<std::string> questions;
  std::string version_seen;
  std::string id = kNodeId;

  FakePlatform platform;
  FakeHal hal;
  FakeLowPowerHal room;
  Flash flash;
  FakeUpdateHal update_hal;
  DeviceConfig device;
  BoardProfile board;
  BatteryConfig config;
  RetainedState state = {};
  SleepPlan plan = {};
  int restarts = 0;
};
