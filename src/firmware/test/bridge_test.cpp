// The bridge for sleeping nodes: with the real code of a node at the other end of a made-up radio, and with everything that
// someone else may send. OpenSSL checks the signatures of both, see fake_node.hpp.
#include <chrono>
#include <map>
#include <memory>
#include <random>

#include "fake_bridge.hpp"
#include "fake_node.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/schema.hpp"

namespace {

const uint8_t kNodeAddress[kNodeAddressSize] = {0xa0, 0xb1, 0xc2, 0xd3, 0xe4, 0xf5};  // kNodeId
const uint8_t kStranger[kNodeAddressSize] = {0x02, 0, 0, 0, 0, 0x77};
constexpr char kOtherKey[] = "ff02030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20";

std::string hex(const std::string& bytes) {
  std::string text;
  char two[3];
  for (const char byte : bytes) {
    snprintf(two, sizeof two, "%02x", static_cast<unsigned char>(byte));
    text += two;
  }
  return text;
}

template <typename Command>
std::string answer_of(Command command) {
  StringSink sink;
  Reply reply(sink, ReplyFormat::kText);
  command(reply);
  reply.finish();
  while (!sink.text.empty() && (sink.text.back() == '\n' || sink.text.back() == '\r')) sink.text.pop_back();
  return sink.text;
}

// A bridge that can lose its power.
class Station {
 public:
  Station() { restart(); }
  void restart() {
    bridge = std::make_unique<Bridge>(hal, store);
    bridge->begin();
  }
  std::string set_key(const std::string& id, const std::string& key, bool at_device = true) {
    return answer_of([&](Reply& reply) { bridge->node_key(id.c_str(), key.c_str(), at_device, reply); });
  }
  std::string want(const char* board, const char* room, const char* version) {
    return answer_of([&](Reply& reply) { bridge->wanted(board, room, version, reply); });
  }
  std::string readings(size_t from = 0) {
    return answer_of([&](Reply& reply) { bridge->readings(from, reply); });
  }
  std::string nodes(size_t from = 0) {
    return answer_of([&](Reply& reply) { bridge->nodes(from, reply); });
  }
  std::string value(const char* room, const char* source) {
    return answer_of([&](Reply& reply) { bridge->value(room, source, reply); });
  }
  std::string status() {
    return answer_of([&](Reply& reply) { bridge->status(6, 0, reply); });
  }
  void hear(const uint8_t (&from)[kNodeAddressSize], const std::string& message) {
    // On the heap in its exact size, so that a sanitizer sees a read behind the end
    const std::vector<char> data(message.begin(), message.end());
    bridge->receive(from, data.data(), data.size());
  }

  FakeBridgeHal hal;
  FakeBridgeStore store;
  std::unique_ptr<Bridge> bridge;
};

// The node and the bridge in the same room.
class Pair {
 public:
  Pair() {
    chip.room.answer = nullptr;
    chip.room.heard = [this](const std::string& message) {
      station.hear(kNodeAddress, message);
      all.push_back(message);
    };
    station.hal.clock = [this] { return chip.room.clock_us; };
    station.hal.on_send = [this](const std::string& message) {
      answers.push_back(message);
      if (chip.room.to_node(message, 5000)) station.bridge->delivered(kNodeAddress);
    };
    CHECK_STR(station.set_key(kNodeId, hex(chip.flash.key)), "Key stored");
  }
  std::string last_answer() const { return answers.empty() ? "" : answers.back().substr(0, answers.back().rfind(' ')); }

  Chip chip;
  Station station;
  std::vector<std::string> all;
  std::vector<std::string> answers;
};

std::string question(const std::string& key, const std::string& id, const std::string& room, const std::string& board,
                     const std::string& version, unsigned number) {
  char nonce[33];
  snprintf(nonce, sizeof nonce, "%08x%024x", number, number);
  return "lanot1 ask " + room + " " + board + " " + version + " " + nonce + " " +
         mac(key, {"lanot1-node", "ask", id, room, board, version, nonce});
}

// The examples in docs/battery-node.md, made with another implementation.
void test_format() {
  uint8_t key[kDeviceKeySize];
  for (size_t i = 0; i < sizeof key; ++i) key[i] = static_cast<uint8_t>(i);
  const std::string ask =
      "lanot1 ask office xiao-esp32c6 v1.2.3 00112233445566778899aabbccddeeff "
      "2dfb97eebedf882350296e4587adc9a66dde4a5e10148de9a2eb9f77eb95fd9f";
  NodeQuestion got;
  CHECK(read_question(key, kNodeId, ask.data(), ask.size(), &got));
  CHECK_STR(std::string(got.room) + " " + got.board + " " + got.version, "office xiao-esp32c6 v1.2.3");
  char out[kMaxNodeMessage + 1];
  size_t length = write_answer(key, kNodeId, got.nonce, nullptr, out);
  CHECK_STR(std::string(out, length), "lanot1 none 00e991c592b9a1326bf9ce963bf3a765fc9d705911d0813937ae8c115441935f");
  length = write_answer(key, kNodeId, got.nonce, "v1.3.0", out);
  CHECK_STR(std::string(out, length),
            "lanot1 update v1.3.0 f8d1654b716818bd0e7e4f0cdb482122e3e86d53b4dfd83058a20aa7741fa4a1");

  CHECK(!read_question(key, "a0b1c2d3e4f6", ask.data(), ask.size(), &got));
  for (size_t i = 0; i < ask.size(); ++i) {
    std::string bad = ask;
    bad[i] = bad[i] == '0' ? '1' : '0';
    CHECK(!read_question(key, kNodeId, bad.data(), bad.size(), &got));
    CHECK(!read_question(key, kNodeId, ask.data(), i, &got));
    // Something in a word that a function for strings would not see
    bad = ask;
    bad.insert(i, std::string("\0x", 2));
    CHECK(!read_question(key, kNodeId, bad.data(), bad.size(), &got));
  }
  for (const char* more : {" ", "0", " 0"}) {
    const std::string longer = ask + more;
    CHECK(!read_question(key, kNodeId, longer.data(), longer.size(), &got));
  }
}

void test_values() {
  Pair pair;
  CHECK_STR(pair.chip.run(), std::string(kReport) + "v1.0.0");
  CHECK_STR(pair.station.value("office", "door"), "open");
  CHECK_STR(pair.station.value("office", "battery"), "4000");
  CHECK_STR(pair.station.value("office", "firmware"), "v1.0.0");
  CHECK_STR(pair.station.value("office", "window"), "None");
  CHECK_STR(pair.station.value("kitchen", "door"), "None");
  pair.chip.room.change(100, kDoor, true);
  pair.chip.next();
  CHECK_STR(pair.station.value("office", "door"), "closed");
  // In the place it had, with the age of each
  CHECK_STR(pair.station.readings(), "office_door_closed 0, office_battery_4000 100, office_firmware_v1.0.0 100");
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK_EQ(pair.chip.room.listened_us, int64_t{0});
  CHECK_STR(pair.station.nodes(), "a0b1c2d3e4f5 office test v1.0.0 100 none");
  CHECK(!pair.station.hal.sent_with_lock);
  CHECK_EQ(pair.station.hal.locked, 0);
}

void test_update() {
  Pair pair;
  pair.chip.run();
  CHECK_EQ(pair.chip.room.listened_us, int64_t{5000});
  CHECK_STR(pair.station.want("test", nullptr, "v1.1.0"), "ok");
  CHECK_STR(pair.chip.next(), std::string(kReport) + "v1.0.0 " + kReport + "v1.1.0");
  CHECK_STR(pair.chip.flash.running, "v1.1.0");
  CHECK(pair.chip.flash.trial == Flash::Trial::kNone);  // confirmed by the answer of the bridge to the new image
  CHECK_EQ(pair.answers.size(), size_t{3});
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK_STR(pair.station.nodes(), "a0b1c2d3e4f5 office test v1.1.0 0 none");
  pair.chip.pass(3 * kDay);
  CHECK_EQ(pair.chip.update_hal.joins, 1);

  // Back again, for this room only
  CHECK_STR(pair.station.want(nullptr, "office", "v1.0.0"), "ok");
  pair.chip.update_hal.offered_image = "v1.0.0";
  pair.chip.next();
  CHECK_STR(pair.chip.flash.running, "v1.0.0");
  CHECK(pair.chip.flash.trial == Flash::Trial::kNone);
  // No rule, no update
  CHECK_STR(pair.station.want(nullptr, "office", "none"), "ok");
  CHECK_STR(pair.station.want("test", nullptr, "none"), "ok");
  pair.chip.pass(3 * kDay);
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK_EQ(pair.chip.update_hal.joins, 2);
}

// Updates are only offered when the node can expect an answer to the new image as well.
void test_held_back() {
  Pair pair;
  pair.station.want("test", nullptr, "v1.1.0");
  pair.chip.run();  // whether the node can hear this bridge is not known before
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK_STR(pair.station.nodes(), "a0b1c2d3e4f5 office test v1.0.0 0 waits");
  // The bridge is on trial itself
  pair.station.hal.image_settled = false;
  pair.chip.next();
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK_EQ(pair.chip.update_hal.joins, 0);
  pair.station.hal.image_settled = true;
  // It has restarted, and has to hear of the node again first
  pair.station.restart();
  pair.chip.next();
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK_EQ(pair.chip.update_hal.joins, 0);
  pair.chip.next();
  CHECK_EQ(pair.chip.update_hal.joins, 1);
  CHECK_STR(pair.chip.flash.running, "v1.1.0");

  // A node that does not hear the answers is never told
  Pair deaf;
  deaf.station.want("test", nullptr, "v1.1.0");
  deaf.station.hal.on_send = [&](const std::string& message) { deaf.answers.push_back(message); };
  deaf.chip.run();
  for (int i = 0; i < 5; ++i) deaf.chip.next();
  CHECK_EQ(deaf.answers.size(), size_t{6});
  for (const std::string& answer : deaf.answers) CHECK_STR(answer.substr(0, 12), "lanot1 none ");
}

void test_restart_during_trial() {
  // The bridge loses its power while the node installs the image, and is back for the third attempt
  for (const int back_after : {0, 2, 5, 6}) {
    Pair pair;
    pair.chip.run();
    pair.station.want("test", nullptr, "v1.1.0");
    const auto on_send = pair.station.hal.on_send;
    pair.station.hal.on_send = [&](const std::string& message) {
      on_send(message);
      if (message.compare(0, 14, "lanot1 update ") == 0) pair.chip.room.bridge_on = back_after == 0;
    };
    pair.chip.next();
    pair.station.restart();
    for (int i = 1; i < back_after; ++i) pair.chip.next();
    pair.chip.room.bridge_on = true;
    if (back_after > 0) pair.chip.next();
    // Six attempts have to be enough. After that it has gone back
    CHECK_STR(pair.chip.flash.running, back_after < 6 ? "v1.1.0" : "v1.0.0");
    CHECK(pair.chip.flash.trial == Flash::Trial::kNone);
  }

  // The key is gone when it comes back, or cannot be read: the new image is not kept
  for (const bool readable : {true, false}) {
    Pair pair;
    pair.chip.run();
    pair.station.want("test", nullptr, "v1.1.0");
    const auto on_send = pair.station.hal.on_send;
    pair.station.hal.on_send = [&](const std::string& message) {
      on_send(message);
      if (message.compare(0, 14, "lanot1 update ") != 0) return;
      pair.station.store.readable = readable;
      if (readable) pair.station.store.keys = {};
      pair.chip.room.bridge_on = false;
    };
    pair.chip.next();
    pair.station.restart();
    pair.chip.room.bridge_on = true;
    pair.chip.pass(3600);
    CHECK_STR(pair.chip.flash.running, "v1.0.0");
    if (!readable) {
      CHECK_STR(pair.station.status(), "cannot read the keys of the nodes");
      CHECK_STR(pair.station.set_key(kNodeId, kOtherKey), "Cannot read the storage");
      CHECK_STR(pair.station.want("test", nullptr, "v9"), "Cannot read the storage");
    }
  }
}

void test_wrong_key() {
  Pair pair;
  pair.station.set_key(kNodeId, kOtherKey);
  pair.station.want("test", nullptr, "v1.1.0");
  CHECK_STR(pair.chip.run(), std::string(kReport) + "v1.0.0");
  pair.chip.next();
  CHECK_EQ(pair.answers.size(), size_t{0});
  CHECK_EQ(pair.chip.room.listened_us, int64_t{50000});
  CHECK_STR(pair.station.value("office", "door"), "open");
  CHECK_STR(pair.station.nodes(), "a0b1c2d3e4f5 - - - - -");
  CHECK_STR(pair.station.status(),
            "channel 6, messages 8, lost 0, ignored 0, answers 0, wrong signatures 2, repeated 0");

  // Without one, its owner can see that it needs one
  pair.station.set_key(kNodeId, "none");
  pair.chip.next();
  CHECK_EQ(pair.answers.size(), size_t{0});
  CHECK_STR(pair.station.nodes(), "");
  CHECK_STR(pair.station.status(),
            "channel 6, messages 12, lost 0, ignored 0, answers 0, wrong signatures 2, repeated 0, no key for a0b1c2d3e4f5");
  // And a new key is used at once
  CHECK_STR(pair.station.set_key(kNodeId, hex(pair.chip.flash.key)), "Key stored");
  pair.chip.next();
  CHECK_STR(pair.last_answer(), "lanot1 none");
  CHECK(pair.station.status().find("no key") == std::string::npos);

  // A bridge that gets another key during the trial cannot confirm
  pair.chip.update_hal.offered_image = "v1.1.0";
  const auto on_send = pair.station.hal.on_send;
  pair.station.hal.on_send = [&](const std::string& message) {
    on_send(message);
    pair.chip.room.bridge_on = message.compare(0, 14, "lanot1 update ") != 0;
  };
  pair.chip.next();
  CHECK_STR(pair.chip.flash.running, "v1.1.0");
  pair.station.set_key(kNodeId, kOtherKey);
  pair.chip.room.bridge_on = true;
  pair.chip.pass(3600);
  CHECK_STR(pair.chip.flash.running, "v1.0.0");
}

void test_replay() {
  Pair pair;
  pair.chip.run();
  const std::string recorded = pair.all.back();
  CHECK_STR(recorded.substr(0, 11), "lanot1 ask ");
  const std::string before = pair.station.nodes();
  // To the bridge, at once and later
  for (int i = 0; i < 100; ++i) pair.station.hear(kNodeAddress, recorded);
  CHECK_EQ(pair.answers.size(), size_t{1});
  CHECK_STR(pair.station.nodes(), before);
  // From another address, and as if from another node with a key
  pair.station.hear(kStranger, recorded);
  pair.station.set_key("020000000077", hex(pair.chip.flash.key));
  pair.station.hear(kStranger, recorded);
  CHECK_EQ(pair.answers.size(), size_t{1});

  // An answer to the node, instead of the one of the bridge
  pair.station.want("test", nullptr, "v1.1.0");
  std::string update;
  const auto on_send = pair.station.hal.on_send;
  pair.station.hal.on_send = [&](const std::string& message) { update = message; };
  pair.chip.next();
  CHECK_STR(update.substr(0, 21), "lanot1 update v1.1.0 ");
  pair.station.hal.on_send = [&](const std::string&) { pair.chip.room.to_node(update, 1000); };
  pair.chip.next();
  CHECK_EQ(pair.chip.update_hal.joins, 0);
  // And to a new image on trial
  pair.station.hal.on_send = on_send;
  pair.chip.next();
  CHECK_STR(pair.chip.flash.running, "v1.1.0");
  Pair trial;
  trial.chip.run();
  trial.station.want("test", nullptr, "v1.1.0");
  const auto trial_send = trial.station.hal.on_send;
  std::string none;
  trial.station.hal.on_send = [&](const std::string& message) {
    if (!none.empty()) {
      trial.chip.room.to_node(none, 1000);
    } else {
      trial_send(message);
      if (message.compare(0, 14, "lanot1 update ") == 0) none = trial.answers.front();
    }
  };
  trial.chip.next();
  trial.chip.pass(3600);
  CHECK_STR(trial.chip.flash.running, "v1.0.0");

  // Old recordings that the bridge has forgotten cannot make it send without limit
  Station station;
  const std::string key = test_key(1);
  station.set_key(kNodeId, hex(key));
  std::vector<std::string> recordings;
  for (unsigned i = 0; i < 50; ++i) recordings.push_back(question(key, kNodeId, "office", "test", "v1", i));
  for (int i = 0; i < 360000; ++i) {  // 100 a second for an hour
    station.hal.clock_us = int64_t{i} * 10000;
    station.hear(kNodeAddress, recordings[static_cast<size_t>(i) % recordings.size()]);
  }
  const size_t most = Bridge::kAnswerBurst + 3600 / Bridge::kAnswerPauseS;
  CHECK(station.hal.sent.size() <= most && station.hal.sent.size() > most / 2);
  // And the node gets its answers again soon after
  station.hal.clock_us += 5 * kSecond;
  const size_t so_far = station.hal.sent.size();
  station.hear(kNodeAddress, question(key, kNodeId, "office", "test", "v1", 999));
  CHECK_EQ(station.hal.sent.size(), so_far + 1);
}

std::string id_of(int number) {
  char text[13];
  snprintf(text, sizeof text, "02000000%04x", number);
  return text;
}
void address_of(int number, uint8_t (&address)[kNodeAddressSize]) {
  const uint8_t bytes[] = {2, 0, 0, 0, static_cast<uint8_t>(number >> 8), static_cast<uint8_t>(number)};
  memcpy(address, bytes, sizeof address);
}

size_t count(const std::string& text, const std::string& part) {
  size_t found = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++found;
  return found;
}

// Every page of a list.
std::string all_pages(const std::function<std::string(size_t)>& list) {
  std::string all;
  size_t from = 0;
  while (true) {
    std::string page = list(from);
    CHECK(page.size() <= Bridge::kMaxList);
    const size_t more = page.rfind(", from=");
    all += (all.empty() ? "" : ", ") + page.substr(0, more);
    if (more == std::string::npos) return all;
    const size_t next = static_cast<size_t>(atoi(page.c_str() + more + 7));
    CHECK(next > from);
    from = next;
  }
}

void test_full_tables() {
  Station station;
  const std::string key = test_key(1);
  uint8_t address[kNodeAddressSize];
  // Three nodes with a key and one without, of what a node can report at most
  for (int node = 0; node < 3; ++node) CHECK_STR(station.set_key(id_of(node), hex(key)), "Key stored");
  for (int node = 0; node < 4; ++node) {
    address_of(node, address);
    for (int i = 0; i < 8; ++i) {
      station.hal.clock_us += kSecond;
      station.hear(address, "room" + std::to_string(node) + "_s" + std::to_string(i) + "_on");
    }
  }
  const auto kept = [&](int node) {
    return count(all_pages([&](size_t from) { return station.readings(from); }), "room" + std::to_string(node) + "_");
  };
  // Someone without a key makes up names. The nodes with a key keep theirs, the one without does not
  for (int i = 0; i < 5000; ++i) station.hear(kStranger, "x" + std::to_string(i) + "_y_z");
  CHECK_EQ(kept(0) + kept(1) + kept(2), size_t{24});
  CHECK_EQ(kept(3), size_t{0});
  // Also with the names of a real node, whose readings can be overwritten but not pushed out
  for (int i = 0; i < 8; ++i) station.hear(kStranger, "room0_s" + std::to_string(i) + "_off");
  for (int i = 0; i < 5000; ++i) station.hear(kStranger, "x" + std::to_string(i) + "_y_z");
  CHECK_EQ(kept(0), size_t{8});
  // With the address of a node, only that one loses anything
  address_of(1, address);
  for (int i = 0; i < 5000; ++i) station.hear(address, "x" + std::to_string(i) + "_y_z");
  CHECK_EQ(kept(1), size_t{0});
  CHECK_EQ(kept(0) + kept(2), size_t{16});
  // And gets it back with the next heartbeat
  for (int i = 0; i < 8; ++i) station.hear(address, "room1_s" + std::to_string(i) + "_on");
  CHECK_EQ(kept(1), size_t{8});
  // The oldest goes first
  Station other;
  for (int i = 0; i < static_cast<int>(kMaxBridgeReadings) + 1; ++i) {
    other.hal.clock_us += kSecond;
    other.hear(kStranger, "r_" + std::to_string(i) + "_on");
    if (i == 10) other.hear(kStranger, "r_0_off");
  }
  CHECK_STR(other.value("r", "0"), "off");
  CHECK_STR(other.value("r", "1"), "None");
  CHECK_STR(other.value("r", "2"), "on");

  // Keys
  Station keys;
  for (int i = 0; i < static_cast<int>(kMaxBridgeNodes); ++i) CHECK_STR(keys.set_key(id_of(i), hex(key)), "Key stored");
  CHECK_STR(keys.set_key(id_of(99), hex(key)), "No room for another node");
  CHECK_STR(keys.set_key(id_of(3), kOtherKey), "Key stored");
  CHECK_STR(keys.set_key(id_of(3), "none"), "Key removed");
  CHECK_STR(keys.set_key(id_of(99), hex(key)), "Key stored");
  // The longest lists that there can be
  const std::string room(kMaxName - 1, 'r');
  const std::string board(kMaxName - 1, 'b');
  const std::string version(kVersionSize - 1, 'v');
  for (int i = 0; i < 100; ++i) {
    address_of(i, address);
    keys.hear(address, question(key, id_of(i), room, board, version, 1));
    char source[kMaxName];
    snprintf(source, sizeof source, "%023d", i);
    keys.hear(address, room + "_" + source + "_" + std::string(kMaxState - 1, 's'));
  }
  keys.hal.clock_us += int64_t{4000000000} * kSecond;
  CHECK_EQ(count(all_pages([&](size_t from) { return keys.nodes(from); }), version), kMaxBridgeNodes);
  CHECK_EQ(count(all_pages([&](size_t from) { return keys.readings(from); }), room), kMaxBridgeReadings);
  CHECK_STR(keys.readings(1000), "");
  CHECK_EQ(keys.hal.sent.size(), kMaxBridgeNodes);
}

// What the MicroPython bridge does with a message: msg.split(b"_", 2)
bool split(const std::string& message, std::string (&parts)[3]) {
  const size_t first = message.find('_');
  const size_t second = first == std::string::npos ? first : message.find('_', first + 1);
  if (second == std::string::npos) return false;
  parts[0] = message.substr(0, first);
  parts[1] = message.substr(first + 1, second - first - 1);
  parts[2] = message.substr(second + 1);
  return true;
}

void test_messages() {
  Station station;
  // More underscores belong to the state, as there
  for (const std::string message : {"storage_infra_on", "a_b_c_d__", "a_b__", "office_firmware_v1.2.3-4-gabc", "r_s_-1.5",
                                    "lanot1_ask_x", "1_2_3"}) {
    std::string parts[3];
    CHECK(split(message, parts));
    station.hear(kStranger, message);
    CHECK_STR(station.value(parts[0].c_str(), parts[1].c_str()), parts[2]);
  }
  const std::string before = station.readings();
  const std::string long_name(kMaxName, 'n');
  for (const std::string& message : std::vector<std::string>{
           "end", "init office", "unknown", "a_b", "_b_c", "a__c", "a_b_", "__", "", "a b_c_d", "a_b_c d", "a_b_\"", "a_b_\\",
           "a_b_\n", "a_b_\x7f", "a_b_\xc3\xa5", std::string("a_b_c\0d", 7), long_name + "_b_c", "a_" + long_name + "_c",
           "a_b_" + std::string(kMaxState, 'x'), std::string(250, '_'), std::string(250, 'a'), "lanot1 ask", "lanot1 ask ",
           "lanot1 none 0", "lanot1 update v1 0"}) {
    station.hear(kStranger, message);
    CHECK_STR(station.readings(), before);
  }
  CHECK(station.status().find("ignored 25,") != std::string::npos);  // all but the question
  for (const char* message : {"ping", "init"}) station.hear(kStranger, message);
  CHECK(station.status().find("ignored 25,") != std::string::npos);
  CHECK_EQ(station.hal.sent.size(), size_t{0});
}

// Random changes to good messages, and random bytes. The bridge must take no harm, and answer only what is signed.
void test_fuzz() {
  std::mt19937 random(20261226);
  Station station;
  const std::string key = test_key(1);
  station.set_key(kNodeId, hex(key));
  station.want("test", nullptr, "v2");
  const std::string good[] = {question(key, kNodeId, "office", "test", "v1", 1), "office_door_open", "office_firmware_v1.2.3",
                              "lanot1 update v1.3.0 " + std::string(64, 'a')};
  for (int i = 0; i < 300000; ++i) {
    std::string message = good[random() % 4];
    for (unsigned changes = 1 + random() % 4; changes > 0; --changes) {
      const size_t at = message.empty() ? 0 : random() % message.size();
      switch (random() % 5) {
        case 0: if (!message.empty()) message[at] = static_cast<char>(random()); break;
        case 1: message.insert(at, 1, " _\0:"[random() % 4]); break;
        case 2: message.erase(at, random() % 8); break;
        case 3: message.insert(at, message.substr(random() % (message.size() + 1), random() % 40)); break;
        case 4: message = message.substr(0, at); break;
      }
    }
    if (message.size() > kMaxNodeMessage) message.resize(kMaxNodeMessage);
    station.hal.clock_us += kSecond;
    // The unchanged question may come out of this as well
    if (message == good[0]) continue;
    station.hear(random() % 2 == 0 ? kNodeAddress : kStranger, message);
  }
  CHECK_EQ(station.hal.sent.size(), size_t{0});
  const std::string readings = all_pages([&](size_t from) { return station.readings(from); });
  for (const char c : readings) CHECK(c >= ' ' && c < 0x7f && c != '"' && c != '\\');
  CHECK_EQ(count(readings, " ") % 2, size_t{1});  // two words for each, however they were made up
}

// As from a server and a console, with who may do what.
void test_commands() {
  FakePlatform platform;
  FakeHal chip;
  core_init(&platform, &chip);
  FakeBridgeHal hal;
  FakeBridgeStore store;
  CHECK_EQ(register_bridge(hal, store), LANOT_OK);
  CHECK(configured_bridge() == nullptr);
  const auto console = [](const std::string& line) {
    StringSink sink;
    Reply reply(sink, ReplyFormat::kText);
    return bridge_local_command(line.c_str(), &reply) ? sink.text : "?";
  };
  CHECK_STR(console("nodekey"), "The configuration has no [NodeBridge]\r\n");

  Node root("Bridge");
  CHECK_EQ(start_module(root, "NodeBridge", "bridge", "prefix = n\n"), LANOT_OK);
  CHECK_EQ(start_module(root, "NodeBridge", "second", "prefix = m\n"), LANOT_ERR_INVALID_STATE);
  Bridge* const bridge = configured_bridge();
  CHECK(bridge != nullptr);
  Dispatcher dispatcher(root, platform);
  FakeAuthStore auth;
  auth.record.has_key = true;
  for (size_t i = 0; i < sizeof auth.record.key; ++i) auth.record.key[i] = static_cast<uint8_t>(i);
  dispatcher.auth().begin(auth, kNodeId);
  FrameParser parser;
  unsigned number = 0;
  const auto send = [&](const std::string& text, Origin origin = Origin::kNetwork) {
    return send_datagram(dispatcher, parser, text + (text.find('\r') == std::string::npos ? "\r\n" : "\n"), origin);
  };
  const auto send_signed = [&](const std::string& command, const std::string& arguments) {
    Args args;
    const std::string all = arguments + "&_n=" + std::to_string(++number);
    CHECK(args.parse(all.data(), all.size()));
    uint8_t code[HmacSha256::kSize];
    sign_command(auth.record.key, kNodeId, command.c_str(), args, code);
    return send(command + "\r" + all + "&_mac=" + hex(std::string(reinterpret_cast<char*>(code), sizeof code)));
  };

  // Nothing before the storage has been read
  CHECK_STR(console("nodekey " + std::string(kNodeId) + " " + kTestKey), "Cannot read the storage\r\n");
  bridge->begin();

  // Keys: never from the network, only new ones from the setup network, anything on the console
  const std::string set = "nodekey " + std::string(kNodeId) + " ";
  const std::string over_http = "nodekey\rnode=" + std::string(kNodeId) + "&value=";
  CHECK_STR(send(set + kTestKey), "Refused: only on the setup network or the serial console\r\n");
  CHECK_STR(send(over_http + kTestKey), "Refused: only on the setup network or the serial console\r\n");
  CHECK_STR(send_signed("nodekey", "node=" + std::string(kNodeId) + "&value=" + kTestKey),
            "Refused: only on the setup network or the serial console\r\n");
  CHECK_EQ(store.writes, 0);
  CHECK_STR(send(over_http + kTestKey, Origin::kSetup), "Key stored\r\n");
  CHECK_STR(send(over_http + kOtherKey, Origin::kSetup),
            "A key can only be changed or removed on the serial console\r\n");
  CHECK_STR(send(over_http + "none", Origin::kSetup), "A key can only be changed or removed on the serial console\r\n");
  CHECK_EQ(store.writes, 1);
  CHECK_STR(send("nodekey", Origin::kSetup), "1 of 16 keys are set\r\n");
  CHECK_STR(console("nodekey"), "1 of 16 keys are set\r\n");
  CHECK_STR(console(set + kOtherKey), "Key stored\r\n");
  CHECK_STR(hex(std::string(reinterpret_cast<char*>(store.keys.nodes[0].key), kDeviceKeySize)), kOtherKey);
  CHECK_STR(console(set + "none"), "Key removed\r\n");
  CHECK_STR(console(set + "none"), "There is no key for this node\r\n");
  CHECK_STR(console(set + "0102"), "A key is 64 hex digits\r\n");
  CHECK_STR(console("nodekey 0102 " + std::string(kTestKey)), "A node ID is 12 hex digits\r\n");
  CHECK_STR(console("nodekey " + std::string(300, '0') + " x"), "A node ID is 12 hex digits\r\n");
  CHECK_STR(console("nodekey " + std::string(kNodeId)), "Takes a node ID and a key\r\n");
  CHECK_STR(console("nodekeys"), "?");
  CHECK_STR(console("key"), "?");
  store.writable = false;
  CHECK_STR(console(set + kTestKey), "Cannot store the key\r\n");
  CHECK_STR(console("nodekey"), "0 of 16 keys are set\r\n");  // so it is not used either
  store.writable = true;
  CHECK_STR(console(set + kTestKey), "Key stored\r\n");

  // What the console shows as stars
  CHECK(bridge_hides_input("nodekey a0b1c2d3e4f5 ", 21));
  CHECK(bridge_hides_input("nodekey a0b1c2d3e4f5 00", 23));
  CHECK(!bridge_hides_input("nodekey a0b1c2d3e4f5", 20));
  CHECK(!bridge_hides_input("nodekey", 7));
  CHECK(!bridge_hides_input("nodekeys a b", 12));

  // Wanted versions
  CHECK_STR(send("nw"), "\r\n");
  CHECK_STR(send("nw\rboard=xiao-esp32c6&version=v1.3.0"), "Refused: needs a signature\r\n");
  CHECK_STR(send("nw\rversion=v1.3.0"), "Refused: needs a signature\r\n");
  CHECK_STR(send_signed("nw", "board=xiao-esp32c6&version=v1.3.0"), "ok\r\n");
  const int writes = store.writes;
  CHECK_STR(send_signed("nw", "board=xiao-esp32c6&version=v1.3.0"), "ok\r\n");
  CHECK_EQ(store.writes, writes);  // nothing new
  CHECK_STR(send_signed("nw", "room=office&version=v1_2"), "ok\r\n");
  CHECK_STR(send("nw"), "board xiao-esp32c6 v1.3.0, room office v1-2\r\n");
  for (const char* bad : {"board=x", "version=v1", "board=x&room=y&version=v1", "board&version=v1"}) {
    CHECK_STR(send_signed("nw", bad), "Takes board or room, and a version or none\r\n");
  }
  for (const std::string& bad : {std::string("board=&version=v1"), std::string("board=x&version="),
                                 "board=" + std::string(kMaxName, 'x') + "&version=v1",
                                 "board=x&version=" + std::string(kVersionSize, 'v')}) {
    CHECK_STR(send_signed("nw", bad), "Too long or empty\r\n");
  }
  for (size_t i = 2; i < kMaxWantedVersions; ++i) {
    CHECK_STR(send_signed("nw", "room=r" + std::to_string(i) + "&version=v1"), "ok\r\n");
  }
  CHECK_STR(send_signed("nw", "room=more&version=v1"), "No room for another one\r\n");
  CHECK_STR(send_signed("nw", "room=more&version=none"), "ok\r\n");
  CHECK_STR(send_signed("nw", "room=office&version=v1.2.1"), "ok\r\n");
  store.writable = false;
  CHECK_STR(send_signed("nw", "room=office&version=none"), "Cannot store it\r\n");
  store.writable = true;
  CHECK(send("nw").find("room office v1.2.1") != std::string::npos);

  // Values. A reading may have any name, so look for characters that JSON or a list would trip over
  const uint8_t address[] = {0xa0, 0xb1, 0xc2, 0xd3, 0xe4, 0xf5};
  bridge->receive(address, "office_door_open", 16);
  CHECK_STR(send("nr"), "office_door_open 0\r\n");
  CHECK_STR(send("nr\rfrom=5"), "\r\n");
  CHECK_STR(send("nr\rfrom=-1"), "");
  CHECK_STR(send("nr\rfrom=x"), "");
  CHECK_STR(send("nv\rroom=office&source=door"), "open\r\n");
  CHECK_STR(send("nv\rroom=office"), "");
  CHECK_STR(send("nn"), "a0b1c2d3e4f5 - - - - -\r\n");
  set_bridge_radio(11, 3);
  CHECK_STR(send("ns"), "channel 11, messages 1, lost 3, ignored 0, answers 0, wrong signatures 0, repeated 0\r\n");

  // No way to a key
  StringSink schema;
  write_extended_schema(dispatcher, schema);
  for (const char* command : {"\"readings\"", "\"nodes\"", "\"wanted\"", "\"signed_args\""}) {
    CHECK(schema.text.find(command) != std::string::npos);
  }
  std::string everything = schema.text;
  for (const char* command : {"nr", "nn", "ns", "nw", "nv\rroom=a0b1c2d3e4f5&source=key", "nodekey", "cap", "auth"}) {
    everything += send(command, Origin::kSetup);
  }
  CHECK(everything.find(std::string(kTestKey).substr(0, 16)) == std::string::npos);
  for (const std::string& line : platform.logged) CHECK(line.find("0001020304") == std::string::npos);

  Node* const node = root.find_child("bridge");
  find_module("NodeBridge")->remove(node);
  CHECK_EQ(lanot_node_destroy(node), LANOT_OK);
  CHECK(configured_bridge() == nullptr);
}

// How long the bridge computes for an answer. On this computer: the chips have to be measured.
void measure() {
  Station station;
  const std::string key = test_key(1);
  station.set_key(kNodeId, hex(key));
  std::vector<std::string> questions;
  constexpr int kRounds = 2000;
  for (unsigned i = 0; i < kRounds; ++i) {
    questions.push_back(question(key, kNodeId, "office", "xiao-esp32c6", "v1.2.3-45-gabcdef0", i));
  }
  const auto start = std::chrono::steady_clock::now();
  for (const std::string& text : questions) {
    station.hal.clock_us += 10 * kSecond;
    station.hear(kNodeAddress, text);
  }
  const std::chrono::duration<double, std::micro> passed = std::chrono::steady_clock::now() - start;
  CHECK_EQ(station.hal.sent.size(), size_t{kRounds});
  printf("%.1f us for a question of %zu bytes and its answer; %zu bytes of memory for the bridge\n",
         passed.count() / kRounds, questions[0].size(), sizeof(Bridge));
}

}  // namespace

int main() {
  test_format();
  test_values();
  test_update();
  test_held_back();
  test_restart_during_trial();
  test_wrong_key();
  test_replay();
  test_full_tables();
  test_messages();
  test_fuzz();
  test_commands();
  measure();
  return check::report();
}
