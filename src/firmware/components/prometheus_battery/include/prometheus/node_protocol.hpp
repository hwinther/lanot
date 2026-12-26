// What a sleeping node and a bridge that can answer say to each other. docs/battery-node.md has the format and the
// reasons. No platform dependencies.
//
//   node to bridge   lanot1 ask <room> <board> <version> <nonce> <mac>
//   bridge to node   lanot1 none <mac>
//                    lanot1 update <version> <mac>
//
// The nonce is 32 hex digits, new for every question. A MAC is 64 hex digits, HMAC-SHA-256 with the device key over these
// strings, each written as <length in bytes>:<bytes>, as in a signed command (prometheus/auth.hpp). The first one is
// another, so that neither can be taken for the other:
//
//   lanot1-node, ask, <node id>, <room>, <board>, <version>, <nonce>
//   lanot1-node, none, <node id>, <nonce>
//   lanot1-node, update, <node id>, <nonce>, <version>
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/auth.hpp"

namespace prometheus {

constexpr size_t kMaxNodeMessage = 250;  // what every version of ESP-NOW can carry
constexpr size_t kVersionSize = 33;      // with the terminating zero
constexpr size_t kNonceSize = 16;

struct NodeIdentity {
  const char* id;       // the MAC address as 12 lower case hex digits, the device ID of signed commands
  const char* board;    // of the board profile
  const char* version;  // of the running image
};

// Copies a version or a board name for a message. The bridge splits at underscores, and MQTT and JSON have characters of
// their own, so everything but letters, digits, . + and - becomes a -.
void copy_word(const char* text, char* out, size_t size);

struct NodeNonce {
  char text[2 * kNonceSize + 1];
  void set(const uint8_t (&random)[kNonceSize]);
};

// Returns the length, or 0 if it does not fit. There is never an underscore in it, so a bridge that only knows
// <room>_<source>_<state> ignores it.
size_t write_question(const uint8_t (&key)[kDeviceKeySize], const NodeIdentity& node, const char* room,
                      const NodeNonce& nonce, char (&out)[kMaxNodeMessage + 1]);

struct NodeAnswer {
  bool update;
  char version[kVersionSize];  // of the image that waits
};
// False unless it is an answer to this question, made with the key.
bool read_answer(const uint8_t (&key)[kDeviceKeySize], const NodeIdentity& node, const NodeNonce& nonce,
                 const char* data, size_t length, NodeAnswer* out);

// The other end, for the bridge (prometheus_bridge). In this file, so that the two cannot drift apart.

struct NodeQuestion {
  char room[kMaxName];
  char board[kMaxName];
  char version[kVersionSize];
  NodeNonce nonce;
};
// Whether it starts like a question. Everything else that a node sends is a value.
bool is_question(const char* data, size_t length);
// False unless it is a question of this node, made with the key. `node_id` is the address it came from.
bool read_question(const uint8_t (&key)[kDeviceKeySize], const char* node_id, const char* data, size_t length,
                   NodeQuestion* out);
// The answer to that question: `version` waits, or nothing does when it is nullptr. Returns the length, or 0 if it does not fit.
size_t write_answer(const uint8_t (&key)[kDeviceKeySize], const char* node_id, const NodeNonce& nonce,
                    const char* version, char (&out)[kMaxNodeMessage + 1]);

}  // namespace prometheus
