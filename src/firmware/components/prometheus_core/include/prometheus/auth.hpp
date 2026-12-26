// Which commands may run: signed ones with a counter, and the exceptions for the console and the setup network.
//
// A signed command has two more arguments, `_n` and `_mac`:
//
//   _n    a decimal number above every one that the device has accepted, by at most kWindow
//   _mac  HMAC-SHA-256 with the device key, as 64 hex digits, of these strings, each written as
//         <length in bytes>:<bytes>,
//           lanot1, the device ID, the command, and then for every argument but _mac, sorted by the bytes of its name:
//           the name, and the value, or only "-," for an argument without =
//
// So the signature is over what the command means and not how it was sent: the order of arguments and percent-encoding do
// not matter, and it is the same over UDP, TCP and HTTP. The command is the key (`os`), also when it is called by its URL.
// `auth` tells what a client needs: "lanot1 <device ID> <last number> <key, nokey, unsigned or error>".
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/args.hpp"
#include "prometheus/platform.hpp"
#include "prometheus/reply.hpp"
#include "prometheus/sha256.hpp"

namespace prometheus {

// Where a command comes from. When in doubt it is kNetwork.
enum class Origin : uint8_t {
  kNetwork,
  kSetup,    // over TCP from a client of the device's own setup network, who had to know its password
  kConsole,  // from someone at the device
};

constexpr size_t kDeviceKeySize = 32;

struct AuthRecord {
  bool has_key;
  uint8_t key[kDeviceKeySize];
  uint32_t counter;
};

// Keeps the key and the counter while the power is off. Each save is complete or has not happened, also when the power
// fails during it. NVS works like that.
class AuthStore {
 public:
  // Without a key or a counter: no key and 0. False only if something may be there that cannot be read.
  virtual bool load(AuthRecord* record) = 0;
  // nullptr removes the key. The counter stays.
  virtual bool save_key(const uint8_t* key) = 0;
  virtual bool save_counter(uint32_t counter) = 0;

 protected:
  ~AuthStore() = default;
};

// Call it with the platform lock held, except begin(), which comes before the servers and the console start.
class Authenticator {
 public:
  // The counter in the store is always this far ahead or less, so there is one write for this many commands.
  static constexpr uint32_t kReserve = 64;
  // How far a number may be ahead. A client with a mistake cannot use up all numbers at once.
  static constexpr uint32_t kWindow = 65536;

  // `allow_unsigned` opens every command but LANOT_KEY_OR_SETUP while there is no key. Without begin() signed commands run on the console only.
  void begin(AuthStore& store, const char* device_id, bool allow_unsigned = false);

  // nullptr when the command may run, or the reason why not. A number is used up when it returns nullptr for it.
  const char* check(const char* command, const Args& args, lanot_auth_t auth, Origin origin);

  // The answer to `auth`.
  void describe(Reply& reply) const;
  // `key` tells if there is one. `key <64 hex digits>`, or key?value=, sets it: on the console always, on the setup
  // network only the first one. `key none` removes it, on the console.
  void key_command(const char* argument, Origin origin, Reply& reply);

  bool has_key() const { return record_.has_key; }

 private:
  const char* check_signature(const char* command, const Args& args);

  AuthStore* store_ = nullptr;  // also nullptr when it could not be read
  bool allow_unsigned_ = false;
  char device_id_[17] = "";
  AuthRecord record_ = {};  // the counter is what is in the store
  uint32_t last_ = 0;
};

// The MAC of a command as described above. `_mac` in the arguments is ignored.
void sign_command(const uint8_t (&key)[kDeviceKeySize], const char* device_id, const char* command, const Args& args,
                  uint8_t (&mac)[HmacSha256::kSize]);

// Whether the next character after `line` is part of a key and must not be shown.
bool hides_key_input(const char* line, size_t length);

}  // namespace prometheus
