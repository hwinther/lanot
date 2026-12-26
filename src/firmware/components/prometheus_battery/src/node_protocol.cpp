#include "prometheus/node_protocol.hpp"

#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace prometheus {

namespace {

constexpr char kHexDigits[] = "0123456789abcdef";
constexpr size_t kMacText = 2 * HmacSha256::kSize;

void write_hex(const uint8_t* data, size_t size, char* out) {
  for (size_t i = 0; i < size; ++i) {
    *out++ = kHexDigits[data[i] >> 4];
    *out++ = kHexDigits[data[i] & 15];
  }
  *out = '\0';
}

void sign(const uint8_t (&key)[kDeviceKeySize], std::initializer_list<const char*> parts, char (&out)[kMacText + 1]) {
  HmacSha256 hash(key, sizeof key);
  for (const char* part : parts) {
    char length[12];
    const size_t size = strlen(part);
    const int digits = snprintf(length, sizeof length, "%u:", static_cast<unsigned>(size));
    hash.update(length, static_cast<size_t>(digits));
    hash.update(part, size);
    hash.update(",", 1);
  }
  uint8_t mac[HmacSha256::kSize];
  hash.finish(mac);
  write_hex(mac, sizeof mac, out);
}

bool is_word_character(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-';
}

// The word up to the next space or the end, and moves behind the space. False if it is empty or does not fit, or if nothing
// comes after the space.
template <size_t kSize>
bool next_word(const char*& data, size_t& length, char (&out)[kSize]) {
  size_t size = 0;
  while (size < length && data[size] != ' ') ++size;
  if (size == 0 || size >= kSize) return false;
  memcpy(out, data, size);
  out[size] = '\0';
  data += size;
  length -= size;
  if (length == 0) return true;
  ++data;
  return --length != 0;
}

}  // namespace

void copy_word(const char* text, char* out, size_t size) {
  size_t i = 0;
  for (; i + 1 < size && text[i] != '\0'; ++i) out[i] = is_word_character(text[i]) ? text[i] : '-';
  if (i == 0 && size > 1) out[i++] = '-';  // an empty word would move the ones behind it
  out[i] = '\0';
}

void NodeNonce::set(const uint8_t (&random)[kNonceSize]) { write_hex(random, sizeof random, text); }

size_t write_question(const uint8_t (&key)[kDeviceKeySize], const NodeIdentity& node, const char* room,
                      const NodeNonce& nonce, char (&out)[kMaxNodeMessage + 1]) {
  char board[kMaxName];
  char version[kVersionSize];
  copy_word(node.board, board, sizeof board);
  copy_word(node.version, version, sizeof version);
  char mac[kMacText + 1];
  sign(key, {"lanot1-node", "ask", node.id, room, board, version, nonce.text}, mac);
  const int length = snprintf(out, sizeof out, "lanot1 ask %s %s %s %s %s", room, board, version, nonce.text, mac);
  return length > 0 && static_cast<size_t>(length) < sizeof out ? static_cast<size_t>(length) : 0;
}

bool read_answer(const uint8_t (&key)[kDeviceKeySize], const NodeIdentity& node, const NodeNonce& nonce,
                 const char* data, size_t length, NodeAnswer* out) {
  char word[8];
  char mac[kMacText + 1];
  NodeAnswer answer = {};
  if (!next_word(data, length, word) || strcmp(word, "lanot1") != 0 || !next_word(data, length, word)) return false;
  answer.update = strcmp(word, "update") == 0;
  if (!answer.update && strcmp(word, "none") != 0) return false;
  if (answer.update && !next_word(data, length, answer.version)) return false;
  if (!next_word(data, length, mac) || length != 0 || strlen(mac) != kMacText) return false;

  char expected[kMacText + 1];
  if (answer.update) {
    sign(key, {"lanot1-node", "update", node.id, nonce.text, answer.version}, expected);
  } else {
    sign(key, {"lanot1-node", "none", node.id, nonce.text}, expected);
  }
  if (!equal_constant_time(reinterpret_cast<const uint8_t*>(mac), reinterpret_cast<const uint8_t*>(expected), kMacText)) {
    return false;
  }
  *out = answer;
  return true;
}

namespace {
constexpr char kAsk[] = "lanot1 ask ";
constexpr size_t kAskLength = sizeof kAsk - 1;
}  // namespace

bool is_question(const char* data, size_t length) {
  return length >= kAskLength && memcmp(data, kAsk, kAskLength) == 0;
}

bool read_question(const uint8_t (&key)[kDeviceKeySize], const char* node_id, const char* data, size_t length,
                   NodeQuestion* out) {
  if (!is_question(data, length)) return false;
  // Also no zero, which would end a word before the end that the sender has signed
  for (size_t i = 0; i < length; ++i) {
    if (data[i] != ' ' && !is_word_character(data[i])) return false;
  }
  data += kAskLength;
  length -= kAskLength;
  NodeQuestion question = {};
  char mac[kMacText + 1];
  if (!next_word(data, length, question.room) || !next_word(data, length, question.board) ||
      !next_word(data, length, question.version) || !next_word(data, length, question.nonce.text) ||
      !next_word(data, length, mac) || length != 0) {
    return false;
  }
  if (strlen(question.nonce.text) != 2 * kNonceSize || strlen(mac) != kMacText) return false;

  char expected[kMacText + 1];
  sign(key, {"lanot1-node", "ask", node_id, question.room, question.board, question.version, question.nonce.text},
       expected);
  if (!equal_constant_time(reinterpret_cast<const uint8_t*>(mac), reinterpret_cast<const uint8_t*>(expected), kMacText)) {
    return false;
  }
  *out = question;
  return true;
}

size_t write_answer(const uint8_t (&key)[kDeviceKeySize], const char* node_id, const NodeNonce& nonce,
                    const char* version, char (&out)[kMaxNodeMessage + 1]) {
  char mac[kMacText + 1];
  int length = 0;
  if (version == nullptr) {
    sign(key, {"lanot1-node", "none", node_id, nonce.text}, mac);
    length = snprintf(out, sizeof out, "lanot1 none %s", mac);
  } else {
    sign(key, {"lanot1-node", "update", node_id, nonce.text, version}, mac);
    length = snprintf(out, sizeof out, "lanot1 update %s %s", version, mac);
  }
  return length > 0 && static_cast<size_t>(length) < sizeof out ? static_cast<size_t>(length) : 0;
}

}  // namespace prometheus
