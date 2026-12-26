#include "net_text.hpp"

#include <cstdio>
#include <cstring>

namespace prometheus::net {

namespace {

bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// What U+00C0 to U+00FF look like without their marks. Others become a hyphen, as spaces do; æ is not one letter.
constexpr char kLatin[] = "aaaaaa-ceeeeiiiidnooooo-ouuuuy--aaaaaa-ceeeeiiiidnooooo-ouuuuy-y";
static_assert(sizeof kLatin == 64 + 1, "one for each");

// False when there is nothing in `name` that can be in a host name.
bool host_name_of(const char* name, char (&out)[LANOT_NET_HOSTNAME_SIZE]) {
  size_t used = 0;
  bool hyphen = false;
  for (const char* p = name; *p != '\0'; ++p) {
    char letters[3] = {*p, '\0', '\0'};
    const auto byte = static_cast<unsigned char>(p[0]);
    const auto next = static_cast<unsigned char>(p[1]);  // the terminating zero at the end
    if (byte >= 'A' && byte <= 'Z') letters[0] = static_cast<char>(byte + ('a' - 'A'));
    const bool pair = next >= 0x80 && next <= 0xBF;
    if (byte == 0xC3 && pair) {
      letters[0] = kLatin[next - 0x80];
      if (next == 0x86 || next == 0xA6) memcpy(letters, "ae", 2);
      ++p;
    } else if (pair && (byte == 0xCC || (byte == 0xCD && next < 0xB0))) {
      ++p;  // a mark on the letter before it, which is how macOS and iOS may write å
      continue;
    }
    const char c = letters[0];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
      hyphen = used > 0;
      continue;
    }
    const size_t length = strlen(letters);
    if (used + (hyphen ? 1 : 0) + length >= sizeof out) break;
    if (hyphen) out[used++] = '-';
    hyphen = false;
    memcpy(out + used, letters, length);
    used += length;
  }
  out[used] = '\0';
  return used != 0;
}

}  // namespace

bool make_credentials(const char* ssid, const char* password, Credentials* out) {
  if (ssid == nullptr) return false;
  if (password == nullptr) password = "";
  const size_t ssid_length = strlen(ssid);
  const size_t password_length = strlen(password);
  if (ssid_length == 0 || ssid_length >= sizeof out->ssid || password_length >= sizeof out->password) return false;
  if (password_length > 0 && password_length < 8) return false;
  if (password_length == 64) {
    for (const char* p = password; *p != '\0'; ++p) {
      if (!is_hex(*p)) return false;
    }
  }
  *out = {};
  memcpy(out->ssid, ssid, ssid_length);
  memcpy(out->password, password, password_length);
  return true;
}

void make_hostname(const char* own_name, const char* device_name, char (&out)[LANOT_NET_HOSTNAME_SIZE]) {
  if (own_name != nullptr && host_name_of(own_name, out)) return;
  if (!host_name_of(device_name, out)) strcpy(out, "lanot");
}

void make_setup_ssid(const char* device_name, const uint8_t (&mac)[6], char (&out)[LANOT_NET_SSID_SIZE]) {
  constexpr int kNameLength = sizeof out - 1 - 7;
  snprintf(out, sizeof out, "%.*s-%02x%02x%02x", kNameLength, *device_name != '\0' ? device_name : "lanot", mac[3],
           mac[4], mac[5]);
}

void make_setup_password(const uint8_t (&random)[kSetupPasswordLength], char (&out)[kSetupPasswordLength + 1]) {
  static const char kAlphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
  static_assert(sizeof kAlphabet - 1 == 32, "every 5 bit value has to be one character");
  for (size_t i = 0; i < kSetupPasswordLength; ++i) out[i] = kAlphabet[random[i] & 31];
  out[kSetupPasswordLength] = '\0';
}

}  // namespace prometheus::net
