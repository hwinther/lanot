#include "prometheus/auth.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace prometheus {

namespace {

constexpr char kScheme[] = "lanot1";
constexpr char kNumber[] = "_n";
constexpr char kMac[] = "_mac";

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool parse_hex(const char* text, uint8_t (&out)[32]) {
  if (strlen(text) != 2 * sizeof out) return false;
  for (size_t i = 0; i < sizeof out; ++i) {
    const int high = hex_digit(text[2 * i]);
    const int low = hex_digit(text[2 * i + 1]);
    if (high < 0 || low < 0) return false;
    out[i] = static_cast<uint8_t>(high << 4 | low);
  }
  return true;
}

bool parse_number(const char* text, uint32_t* out) {
  uint64_t number = 0;
  const char* p = text;
  for (; *p >= '0' && *p <= '9' && number <= UINT32_MAX; ++p) number = number * 10 + static_cast<unsigned>(*p - '0');
  if (p == text || *p != '\0' || number > UINT32_MAX) return false;
  *out = static_cast<uint32_t>(number);
  return true;
}

void add(HmacSha256& hash, const char* text) {
  char length[12];
  const size_t size = strlen(text);
  const int digits = snprintf(length, sizeof length, "%u:", static_cast<unsigned>(size));
  hash.update(length, static_cast<size_t>(digits));
  hash.update(text, size);
  hash.update(",", 1);
}

}  // namespace

void sign_command(const uint8_t (&key)[kDeviceKeySize], const char* device_id, const char* command, const Args& args,
                  uint8_t (&mac)[HmacSha256::kSize]) {
  HmacSha256 hash(key, sizeof key);
  add(hash, kScheme);
  add(hash, device_id);
  add(hash, command);
  // There are at most kMaxArgs, each name once, so look for the next one every time instead of sorting a copy
  const char* previous = nullptr;
  while (true) {
    size_t next = args.size();
    for (size_t i = 0; i < args.size(); ++i) {
      if (strcmp(args.key(i), kMac) == 0) continue;
      if (previous != nullptr && strcmp(args.key(i), previous) <= 0) continue;
      if (next == args.size() || strcmp(args.key(i), args.key(next)) < 0) next = i;
    }
    if (next == args.size()) break;
    previous = args.key(next);
    add(hash, previous);
    if (args.value(next) != nullptr) {
      add(hash, args.value(next));
    } else {
      hash.update("-,", 2);
    }
  }
  hash.finish(mac);
}

void Authenticator::begin(AuthStore& store, const char* device_id, bool allow_unsigned) {
  snprintf(device_id_, sizeof device_id_, "%s", device_id);
  allow_unsigned_ = allow_unsigned;
  record_ = {};
  const bool loaded = store.load(&record_);
  store_ = loaded ? &store : nullptr;
  if (!loaded) record_ = {};
  // Any number up to the stored one may have been used before the power went
  last_ = record_.counter;
}

const char* Authenticator::check(const char* command, const Args& args, lanot_auth_t auth, Origin origin) {
  if (auth == LANOT_OPEN || origin == Origin::kConsole) return nullptr;
  if (origin == Origin::kSetup && (auth == LANOT_SIGNED_OR_SETUP || auth == LANOT_KEY_OR_SETUP || auth == LANOT_LOCAL)) {
    return nullptr;
  }
  if (auth == LANOT_LOCAL) return "only on the setup network or the serial console";
  if (store_ == nullptr) return "the device cannot read its key";
  if (!record_.has_key) return allow_unsigned_ && auth != LANOT_KEY_OR_SETUP ? nullptr : "this device has no key yet";
  return check_signature(command, args);
}

const char* Authenticator::check_signature(const char* command, const Args& args) {
  const char* number_text = args.string(kNumber);
  const char* mac_text = args.string(kMac);
  if (number_text == nullptr || mac_text == nullptr) return "needs a signature";
  uint32_t number = 0;
  uint8_t given[HmacSha256::kSize];
  if (!parse_number(number_text, &number) || !parse_hex(mac_text, given)) return "wrong signature";
  // Not a secret, `auth` tells it. And it is cheaper than the MAC.
  if (number <= last_) return "number already used";
  if (number - last_ > kWindow) return "number too far ahead";
  uint8_t expected[HmacSha256::kSize];
  sign_command(record_.key, device_id_, command, args, expected);
  if (!equal_constant_time(given, expected, sizeof expected)) return "wrong signature";

  // Only now, so nobody without the key can cause a write. Before the command runs, so that it cannot run again after a
  // power failure.
  if (number > record_.counter) {
    const uint32_t reserved = number > UINT32_MAX - kReserve ? UINT32_MAX : number + kReserve - 1;
    if (!store_->save_counter(reserved)) return "the device cannot store the number";
    record_.counter = reserved;
  }
  last_ = number;
  return nullptr;
}

void Authenticator::describe(Reply& reply) const {
  const char* state = store_ == nullptr ? "error" : record_.has_key ? "key" : allow_unsigned_ ? "unsigned" : "nokey";
  char text[64];
  snprintf(text, sizeof text, "%s %s %" PRIu32 " %s", kScheme, device_id_[0] != '\0' ? device_id_ : "-", last_, state);
  reply.string(text);
}

void Authenticator::key_command(const char* argument, Origin origin, Reply& reply) {
  if (argument == nullptr) return reply.string(record_.has_key ? "A key is set" : "No key is set");
  if (store_ == nullptr) return reply.string("Cannot read the storage");
  // Someone on the setup network is not always the owner: its password is on the display
  if (origin != Origin::kConsole && record_.has_key) {
    return reply.string("A key is set already, it can only be changed on the serial console");
  }
  uint8_t key[kDeviceKeySize] = {};
  const bool remove = origin == Origin::kConsole && strcmp(argument, "none") == 0;
  if (!remove && !parse_hex(argument, key)) return reply.string("A key is 64 hex digits");
  if (!store_->save_key(remove ? nullptr : key)) return reply.string("Cannot store the key");
  record_.has_key = !remove;
  memcpy(record_.key, key, sizeof key);
  reply.string(remove ? "Key removed" : "Key stored");
}

bool hides_key_input(const char* line, size_t length) { return length >= 4 && memcmp(line, "key ", 4) == 0; }

}  // namespace prometheus
