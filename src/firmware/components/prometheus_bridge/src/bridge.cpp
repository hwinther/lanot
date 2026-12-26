#include "prometheus/bridge.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace prometheus {

namespace {

constexpr size_t kIdSize = 2 * kNodeAddressSize + 1;

void write_id(const uint8_t (&address)[kNodeAddressSize], char (&out)[kIdSize]) {
  snprintf(out, sizeof out, "%02x%02x%02x%02x%02x%02x", address[0], address[1], address[2], address[3], address[4],
           address[5]);
}

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

template <size_t kSize>
bool parse_hex(const char* text, uint8_t (&out)[kSize]) {
  if (strlen(text) != 2 * kSize) return false;
  for (size_t i = 0; i < kSize; ++i) {
    const int high = hex_digit(text[2 * i]);
    const int low = hex_digit(text[2 * i + 1]);
    if (high < 0 || low < 0) return false;
    out[i] = static_cast<uint8_t>(high << 4 | low);
  }
  return true;
}

// What a value may have: it goes into lists that are separated by spaces, and into JSON.
bool is_value_character(char c) { return c > ' ' && c < 0x7f && c != '"' && c != '\\'; }

template <size_t kSize>
bool copy_part(const char* data, size_t length, char (&out)[kSize]) {
  if (length == 0 || length >= kSize) return false;
  memcpy(out, data, length);
  out[length] = '\0';
  return true;
}

// A list in an answer, that ends before it gets too long.
class List {
 public:
  explicit List(Reply& reply) : reply_(reply) { reply_.begin_string(); }
  // False when there is no more room. Then `index` is where the next call has to go on.
  bool add(const char* text, size_t index) {
    const size_t length = strlen(text);
    if (length_ + length + kMore > Bridge::kMaxList) {
      char more[kMore];
      snprintf(more, sizeof more, ", from=%u", static_cast<unsigned>(index));
      reply_.write(more);
      return false;
    }
    if (length_ != 0) reply_.write(", ");
    reply_.write(text, length);
    length_ += length + 2;
    return true;
  }
  ~List() { reply_.end_string(); }

 private:
  static constexpr size_t kMore = 20;
  Reply& reply_;
  size_t length_ = 0;
};

const char* or_dash(const char* text) { return text[0] != '\0' ? text : "-"; }

}  // namespace

class Bridge::Guard {
 public:
  explicit Guard(BridgeHal& hal) : hal_(hal) { hal_.lock(); }
  ~Guard() { hal_.unlock(); }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;

 private:
  BridgeHal& hal_;
};

void Bridge::begin() {
  NodeKeys& keys = draft_.keys;
  static_assert(sizeof(WantedVersions) < 512, "it is on the stack here");
  WantedVersions wanted = {};
  keys = {};
  if (!store_.load(&keys, &wanted)) {
    lanot_log(LANOT_LOG_ERROR, "bridge: cannot read the keys of the nodes, so no question is answered");
    return;
  }
  for (WantedVersion& rule : wanted.rules) {
    rule.name[sizeof rule.name - 1] = '\0';
    rule.version[sizeof rule.version - 1] = '\0';
  }
  Guard guard(hal_);
  keys_ = keys;
  wanted_ = wanted;
  for (NodeState& node : nodes_) node.allowance = kAnswerBurst;
  ready_ = true;
}

size_t Bridge::find_node(const uint8_t (&address)[kNodeAddressSize]) const {
  size_t i = 0;
  while (i < kMaxBridgeNodes && !(keys_.nodes[i].used && memcmp(keys_.nodes[i].address, address, sizeof address) == 0)) ++i;
  return i;  // kUnknown when there is none
}

// --- The radio ---

void Bridge::receive(const uint8_t (&from)[kNodeAddressSize], const char* data, size_t length) {
  char out[kMaxNodeMessage + 1];
  size_t out_length = 0;
  {
    Guard guard(hal_);
    ++messages_;
    const size_t index = find_node(from);
    if (!is_question(data, length)) {
      store_reading(index, data, length);
    } else if (index == kUnknown) {
      stranger_asked_ = true;
      memcpy(stranger_, from, sizeof stranger_);
    } else {
      char id[kIdSize];
      write_id(from, id);
      out_length = answer(index, id, data, length, out);
    }
  }
  if (out_length != 0 && hal_.send(from, out, out_length)) {
    Guard guard(hal_);
    ++answers_;
  }
}

void Bridge::delivered(const uint8_t (&node)[kNodeAddressSize]) {
  Guard guard(hal_);
  const size_t index = find_node(node);
  if (index != kUnknown) nodes_[index].reached = true;
}

// <room>_<source>_<state>, split at the first two underscores as in the MicroPython bridge. The state may have more of them.
// That bridge also takes empty parts, and any character and length that ESP-NOW can carry.
void Bridge::store_reading(size_t owner, const char* data, size_t length) {
  // From MicroPython nodes, at the start and once a minute
  if ((length == 4 && (memcmp(data, "ping", 4) == 0 || memcmp(data, "init", 4) == 0))) return;
  Reading reading = {};
  const char* const end = data + length;
  const char* const first = length > 0 ? static_cast<const char*>(memchr(data, '_', length)) : nullptr;
  const char* const second =
      first != nullptr ? static_cast<const char*>(memchr(first + 1, '_', static_cast<size_t>(end - first - 1))) : nullptr;
  bool valid = second != nullptr && copy_part(data, static_cast<size_t>(first - data), reading.room) &&
               copy_part(first + 1, static_cast<size_t>(second - first - 1), reading.source) &&
               copy_part(second + 1, static_cast<size_t>(end - second - 1), reading.state);
  for (size_t i = 0; valid && i < length; ++i) valid = is_value_character(data[i]);
  if (!valid) {
    ++ignored_;
    return;
  }

  Reading* place = nullptr;
  for (Reading& known : readings_) {
    if (known.used && strcmp(known.room, reading.room) == 0 && strcmp(known.source, reading.source) == 0) place = &known;
  }
  reading.used = true;
  // Someone without a key can send any name, and must not make a reading of a node with one easier to push out
  reading.owner = static_cast<uint8_t>(owner == kUnknown && place != nullptr ? place->owner : owner);
  reading.seen_s = now_s();
  reading.number = messages_;
  if (place == nullptr) place = &place_for(owner);
  *place = reading;
}

// A free place, or the oldest reading of the sender that has the most, the new one counted. All senders without a key count
// as one. So a flood of made-up names pushes out readings of whoever it claims to be, and not those of the others.
Bridge::Reading& Bridge::place_for(size_t owner) {
  uint8_t counts[kMaxBridgeNodes + 1] = {};
  ++counts[owner];
  for (Reading& reading : readings_) {
    if (!reading.used) return reading;
    ++counts[reading.owner];
  }
  size_t most = owner;
  for (size_t i = 0; i <= kMaxBridgeNodes; ++i) {
    if (counts[i] > counts[most]) most = i;
  }
  Reading* oldest = nullptr;
  for (Reading& reading : readings_) {
    if (reading.owner != most) continue;
    if (oldest == nullptr || messages_ - reading.number > messages_ - oldest->number) oldest = &reading;
  }
  // There is one: `most` has at least as many as `owner` with the new one, and all places are taken
  return *oldest;
}

const char* Bridge::wanted_version(const NodeQuestion& question) const {
  const char* version = nullptr;
  for (const WantedVersion& rule : wanted_.rules) {
    if (rule.kind == WantedFor::kRoom && strcmp(rule.name, question.room) == 0) return rule.version;
    if (rule.kind == WantedFor::kBoard && strcmp(rule.name, question.board) == 0) version = rule.version;
  }
  return version;
}

// Returns the length of the answer, or 0 when there is none.
size_t Bridge::answer(size_t index, const char* node_id, const char* data, size_t length,
                      char (&out)[kMaxNodeMessage + 1]) {
  const NodeKey& key = keys_.nodes[index];
  NodeState& node = nodes_[index];
  NodeQuestion question;
  if (!read_question(key.key, node_id, data, length, &question)) {
    ++refused_;
    return 0;
  }
  // A node never uses a nonce twice, so this is an echo or a recording. It must not change what is known of the node, nor
  // make the bridge send
  for (const char* nonce : node.nonces) {
    if (memcmp(nonce, question.nonce.text, sizeof node.nonces[0]) == 0) {
      ++repeated_;
      return 0;
    }
  }
  // Older recordings get this far. They are limited here
  const uint32_t now = now_s();
  if (node.allowance == kAnswerBurst) {
    node.allowance_s = now;
  } else {
    const uint32_t earned = (now - node.allowance_s) / kAnswerPauseS;
    node.allowance_s += earned * kAnswerPauseS;
    node.allowance = static_cast<uint8_t>(earned + node.allowance < kAnswerBurst ? earned + node.allowance : kAnswerBurst);
  }
  if (node.allowance == 0) {
    ++repeated_;
    return 0;
  }
  --node.allowance;
  memcpy(node.nonces[node.next_nonce], question.nonce.text, sizeof node.nonces[0]);
  node.next_nonce = static_cast<uint8_t>((node.next_nonce + 1) % kNonces);

  node.asked = true;
  node.asked_s = now;
  memcpy(node.room, question.room, sizeof node.room);
  memcpy(node.board, question.board, sizeof node.board);
  memcpy(node.version, question.version, sizeof node.version);

  // After an update the node keeps the new image only when this bridge has answered it. So no update before the node has
  // heard an answer, and none from an image that may be gone by then. The key is stored: see node_key()
  const char* version = wanted_version(question);
  if (version != nullptr && strcmp(version, question.version) == 0) version = nullptr;
  const bool held_back = version != nullptr && (!node.reached || !hal_.settled());
  if (held_back) version = nullptr;
  node.answer = held_back ? Answer::kHeldBack : version != nullptr ? Answer::kUpdate : Answer::kNothing;
  return write_answer(key.key, node_id, question.nonce, version, out);
}

// --- The commands ---

void Bridge::readings(size_t from, Reply& reply) {
  List list(reply);
  for (size_t i = from; i < kMaxBridgeReadings; ++i) {
    Reading reading;
    uint32_t age = 0;
    {
      Guard guard(hal_);
      reading = readings_[i];
      age = now_s() - reading.seen_s;
    }
    if (!reading.used) continue;
    char text[2 * kMaxName + kMaxState + 12];
    snprintf(text, sizeof text, "%s_%s_%s %" PRIu32, reading.room, reading.source, reading.state, age);
    if (!list.add(text, i)) return;
  }
}

void Bridge::value(const char* room, const char* source, Reply& reply) {
  char state[kMaxState];
  bool found = false;
  {
    Guard guard(hal_);
    for (const Reading& reading : readings_) {
      if (!reading.used || strcmp(reading.room, room) != 0 || strcmp(reading.source, source) != 0) continue;
      memcpy(state, reading.state, sizeof state);
      found = true;
    }
  }
  found ? reply.string(state) : reply.none();
}

void Bridge::nodes(size_t from, Reply& reply) {
  List list(reply);
  for (size_t i = from; i < kMaxBridgeNodes; ++i) {
    bool used = false;
    char id[kIdSize];
    NodeState node;
    uint32_t age = 0;
    {
      Guard guard(hal_);
      used = keys_.nodes[i].used;
      write_id(keys_.nodes[i].address, id);
      node = nodes_[i];
      age = now_s() - node.asked_s;
    }
    if (!used) continue;
    char seconds[12] = "-";
    if (node.asked) snprintf(seconds, sizeof seconds, "%" PRIu32, age);
    static const char* const kAnswers[] = {"-", "none", "waits", "update"};
    const char* const answer = kAnswers[static_cast<size_t>(node.answer)];
    char text[kIdSize + 2 * kMaxName + kVersionSize + sizeof seconds + 8];
    snprintf(text, sizeof text, "%s %s %s %s %s %s", id, or_dash(node.room), or_dash(node.board), or_dash(node.version),
             seconds, answer);
    if (!list.add(text, i)) return;
  }
}

void Bridge::status(uint8_t channel, uint32_t lost, Reply& reply) {
  char text[224];
  Guard guard(hal_);
  const int length = snprintf(
      text, sizeof text,
      "channel %u, messages %" PRIu32 ", lost %" PRIu32 ", ignored %" PRIu32 ", answers %" PRIu32
      ", wrong signatures %" PRIu32 ", repeated %" PRIu32,
      channel, messages_, lost, ignored_, answers_, refused_, repeated_);
  if (stranger_asked_ && length > 0 && static_cast<size_t>(length) < sizeof text) {
    char id[kIdSize];
    write_id(stranger_, id);
    snprintf(text + length, sizeof text - static_cast<size_t>(length), ", no key for %s", id);
  }
  reply.string(ready_ ? text : "cannot read the keys of the nodes");
}

void Bridge::list_wanted(Reply& reply) {
  // Only commands change it, so the core lock is enough for reading it
  List list(reply);
  for (size_t i = 0; i < kMaxWantedVersions; ++i) {
    const WantedVersion& rule = wanted_.rules[i];
    if (rule.kind == WantedFor::kNothing) continue;
    char text[kMaxName + kVersionSize + 8];
    snprintf(text, sizeof text, "%s %s %s", rule.kind == WantedFor::kRoom ? "room" : "board", rule.name, rule.version);
    if (!list.add(text, i)) return;
  }
}

void Bridge::wanted(const char* board, const char* room, const char* version, Reply& reply) {
  if (board == nullptr && room == nullptr && version == nullptr) return list_wanted(reply);
  if (!ready_) return reply.string("Cannot read the storage");
  if ((board != nullptr) == (room != nullptr) || version == nullptr) {
    return reply.string("Takes board or room, and a version or none");
  }
  // As the node writes them in its question
  WantedVersion rule = {};
  const char* const name = board != nullptr ? board : room;
  if (name[0] == '\0' || strlen(name) >= sizeof rule.name || version[0] == '\0' || strlen(version) >= sizeof rule.version) {
    return reply.string("Too long or empty");
  }
  rule.kind = board != nullptr ? WantedFor::kBoard : WantedFor::kRoom;
  copy_word(name, rule.name, sizeof rule.name);
  copy_word(version, rule.version, sizeof rule.version);

  size_t place = kMaxWantedVersions;
  for (size_t i = kMaxWantedVersions; i-- > 0;) {
    if (wanted_.rules[i].kind == WantedFor::kNothing) place = i;
  }
  for (size_t i = 0; i < kMaxWantedVersions; ++i) {
    if (wanted_.rules[i].kind == rule.kind && strcmp(wanted_.rules[i].name, rule.name) == 0) place = i;
  }
  const bool forget = strcmp(version, "none") == 0;
  if (place == kMaxWantedVersions) return reply.string(forget ? "ok" : "No room for another one");
  draft_.wanted = wanted_;
  draft_.wanted.rules[place] = forget ? WantedVersion{} : rule;
  // A hub may say the same again and again, and that must not wear the flash
  if (memcmp(&draft_.wanted, &wanted_, sizeof wanted_) != 0) {
    if (!store_.save_wanted(draft_.wanted)) return reply.string("Cannot store it");
    Guard guard(hal_);
    wanted_ = draft_.wanted;
  }
  reply.string("ok");
}

void Bridge::node_key(const char* node, const char* key, bool at_device, Reply& reply) {
  if (!ready_) return reply.string("Cannot read the storage");
  if (node == nullptr) {
    unsigned count = 0;
    for (const NodeKey& known : keys_.nodes) count += known.used ? 1 : 0;
    char text[32];
    snprintf(text, sizeof text, "%u of %u keys are set", count, static_cast<unsigned>(kMaxBridgeNodes));
    return reply.string(text);
  }
  NodeKey entry = {};
  entry.used = true;
  if (!parse_hex(node, entry.address)) return reply.string("A node ID is 12 hex digits");
  if (key == nullptr) return reply.string("Takes a node ID and a key");
  const bool remove = strcmp(key, "none") == 0;
  if (!remove && !parse_hex(key, entry.key)) return reply.string("A key is 64 hex digits");

  size_t place = find_node(entry.address);
  const bool known = place != kUnknown;
  if (!at_device && (known || remove)) {
    return reply.string("A key can only be changed or removed on the serial console");
  }
  if (remove && !known) return reply.string("There is no key for this node");
  for (size_t i = 0; place == kUnknown && i < kMaxBridgeNodes; ++i) {
    if (!keys_.nodes[i].used) place = i;
  }
  if (place == kUnknown) return reply.string("No room for another node");
  // Stored before it is used: a key that is gone after a restart could start an update and not confirm it
  draft_.keys = keys_;
  draft_.keys.nodes[place] = remove ? NodeKey{} : entry;
  const bool stored = store_.save_keys(draft_.keys);
  if (stored) {
    Guard guard(hal_);
    keys_ = draft_.keys;
    nodes_[place] = {};
    nodes_[place].allowance = kAnswerBurst;
    for (Reading& reading : readings_) {
      if (remove && reading.owner == place) reading.owner = kUnknown;
    }
    if (memcmp(stranger_, entry.address, sizeof stranger_) == 0) stranger_asked_ = false;
  }
  reply.string(!stored ? "Cannot store the key" : remove ? "Key removed" : "Key stored");
}

}  // namespace prometheus
