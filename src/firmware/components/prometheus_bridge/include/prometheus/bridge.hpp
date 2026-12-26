// The bridge for nodes that sleep: takes their ESP-NOW messages, keeps the latest values, and answers when a node asks
// whether an update waits. docs/battery-node.md has the design, node_protocol.hpp the messages. Without FreeRTOS and
// ESP-IDF, so that the host tests run all of it.
//
// Everything that arrives over the radio may come from anyone. So all sizes are fixed, nothing is allocated for a message,
// nothing is logged for one, and only a question that is signed with the key of its node gets an answer.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"
#include "prometheus/node_protocol.hpp"
#include "prometheus/reply.hpp"

namespace prometheus {

constexpr size_t kNodeAddressSize = 6;
constexpr size_t kMaxBridgeNodes = 16;     // with a key. ESP-NOW can send to 20
constexpr size_t kMaxBridgeReadings = 48;
constexpr size_t kMaxWantedVersions = 8;
constexpr size_t kMaxState = 33;           // with the terminating zero. The longest one that a node sends is a version

struct NodeKey {
  bool used;
  uint8_t address[kNodeAddressSize];
  uint8_t key[kDeviceKeySize];
};
struct NodeKeys {
  NodeKey nodes[kMaxBridgeNodes];
};

enum class WantedFor : uint8_t { kNothing, kBoard, kRoom };
struct WantedVersion {
  WantedFor kind;
  char name[kMaxName];  // of the board or the room, as in a question
  char version[kVersionSize];
};
struct WantedVersions {
  WantedVersion rules[kMaxWantedVersions];
};
static_assert(sizeof(NodeKeys) == 624 && sizeof(WantedVersions) == 464, "they are stored");

// Keeps the keys and the wanted versions while the power is off. Each save is complete or has not happened.
class BridgeStore {
 public:
  // Without anything stored: all zero. False only if something may be there that cannot be read.
  virtual bool load(NodeKeys* keys, WantedVersions* wanted) = 0;
  virtual bool save_keys(const NodeKeys& keys) = 0;
  virtual bool save_wanted(const WantedVersions& wanted) = 0;

 protected:
  ~BridgeStore() = default;
};

class BridgeHal {
 public:
  virtual int64_t now_us() = 0;  // since the start
  // Sends once and does not wait. True when it is on its way; Bridge::delivered() tells that it has arrived.
  virtual bool send(const uint8_t (&node)[kNodeAddressSize], const char* data, size_t length) = 0;
  // False while the image of the bridge itself is on trial: the previous one may come back, and may be no bridge.
  virtual bool settled() = 0;
  // Around the tables, for less than a millisecond at a time. Another lock than the one of the core, which a slow command
  // can hold for longer than a node listens.
  virtual void lock() {}
  virtual void unlock() {}

 protected:
  ~BridgeHal() = default;
};

class Bridge {
 public:
  Bridge(BridgeHal& hal, BridgeStore& store) : hal_(hal), store_(store) {}
  Bridge(const Bridge&) = delete;
  Bridge& operator=(const Bridge&) = delete;

  // Reads the store. Before that nothing can be changed, and no question is answered.
  void begin();

  // --- The radio. Always from the same task ---

  // A message to this device alone, from the address `from`, which can be forged.
  void receive(const uint8_t (&from)[kNodeAddressSize], const char* data, size_t length);
  // The radio of a node has acknowledged an answer.
  void delivered(const uint8_t (&node)[kNodeAddressSize]);

  // --- The commands. With the core lock held ---

  // From entry `from` on, as many as fit: "office_door_open 12, ..." with the age in seconds. When there are more,
  // "from=<index>" follows.
  void readings(size_t from, Reply& reply);
  // The latest state, or None.
  void value(const char* room, const char* source, Reply& reply);
  // The nodes with a key, in the same way: ID, room, board, version, seconds since the last question, last answer.
  void nodes(size_t from, Reply& reply);
  void status(uint8_t channel, uint32_t lost, Reply& reply);
  // One of `board` and `room` with a version, or "none" to forget it. All nullptr: lists them.
  void wanted(const char* board, const char* room, const char* version, Reply& reply);
  // `node` nullptr: how many keys there are. `key` is 64 hex digits, or "none" to remove it. Without `at_device` a key can
  // only be added. Never answers with a key.
  void node_key(const char* node, const char* key, bool at_device, Reply& reply);

  // Longer than that an answer to `readings` or `nodes` does not get. The servers have room for 2048 bytes.
  static constexpr size_t kMaxList = 1400;
  // Answers to one node: so many at once, then one per kAnswerPauseS. A real node asks at most every 10 seconds.
  static constexpr uint8_t kAnswerBurst = 4;
  static constexpr uint32_t kAnswerPauseS = 5;

 private:
  static constexpr size_t kUnknown = kMaxBridgeNodes;  // the owner of readings from nodes without a key
  static constexpr size_t kNonces = 4;

  struct Reading {
    bool used;
    uint8_t owner;  // index of the node with a key, or kUnknown
    char room[kMaxName];
    char source[kMaxName];
    char state[kMaxState];
    uint32_t seen_s;
    uint32_t number;  // of the message. Many come within a second, and the oldest one has to go first
  };
  // kHeldBack: nothing was said to wait, although another version is wanted
  enum class Answer : uint8_t { kNone, kNothing, kHeldBack, kUpdate };
  struct NodeState {
    bool asked;
    bool reached;  // it has acknowledged an answer since the bridge started
    Answer answer;
    uint8_t allowance;  // answers that it may still get
    uint32_t allowance_s;
    uint32_t asked_s;
    char room[kMaxName];
    char board[kMaxName];
    char version[kVersionSize];
    char nonces[kNonces][16];  // how the last ones began, to tell a repetition
    uint8_t next_nonce;
  };
  class Guard;

  uint32_t now_s() { return static_cast<uint32_t>(hal_.now_us() / 1000000); }
  size_t find_node(const uint8_t (&address)[kNodeAddressSize]) const;
  void store_reading(size_t owner, const char* data, size_t length);
  Reading& place_for(size_t owner);
  size_t answer(size_t index, const char* node_id, const char* data, size_t length, char (&out)[kMaxNodeMessage + 1]);
  const char* wanted_version(const NodeQuestion& question) const;
  void list_wanted(Reply& reply);

  BridgeHal& hal_;
  BridgeStore& store_;
  bool ready_ = false;  // the store has been read. What is in memory is what is stored
  NodeKeys keys_ = {};
  WantedVersions wanted_ = {};
  Reading readings_[kMaxBridgeReadings] = {};
  NodeState nodes_[kMaxBridgeNodes] = {};

  uint32_t messages_ = 0;
  uint32_t ignored_ = 0;   // neither a value nor a question
  uint32_t refused_ = 0;   // questions with a wrong signature
  uint32_t repeated_ = 0;  // and signed ones that were repeated or too many
  uint32_t answers_ = 0;
  bool stranger_asked_ = false;
  uint8_t stranger_[kNodeAddressSize] = {};  // the last one that asked without a key here

  // Changes are made here, stored, and then taken over. Only for commands, so the core lock guards them.
  union Draft {
    NodeKeys keys;
    WantedVersions wanted;
  } draft_ = {};
};

// Registers the module "NodeBridge" and the command `nodekey`. Call it before the configuration is loaded. `hal` and
// `store` have to live as long as the device.
lanot_err_t register_bridge(BridgeHal& hal, BridgeStore& store);
// What the module made from the section [NodeBridge ...] of the configuration, or nullptr without one.
Bridge* configured_bridge();
// For `status`. The platform sets them, from any task.
void set_bridge_radio(uint8_t channel, uint32_t lost);

// For a console that only someone at the device can use, never for input from the network: `nodekey <node ID> <key>`, which
// may also replace a key, and `nodekey <node ID> none`. Hold the core lock. False when the line is something else.
bool bridge_local_command(const char* line, lanot_reply_t* reply);
// Whether the next character typed after `line` belongs to a key and must not be shown.
bool bridge_hides_input(const char* line, size_t length);

}  // namespace prometheus
