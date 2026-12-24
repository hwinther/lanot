#include "net_text.hpp"

#include <cstdio>
#include <cstring>

namespace prometheus::net {

namespace {

bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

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

void make_hostname(const char* device_name, char (&out)[LANOT_NET_HOSTNAME_SIZE]) {
  size_t used = 0;
  bool hyphen = false;
  for (const char* p = device_name; *p != '\0'; ++p) {
    char c = *p;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
      hyphen = used > 0;
      continue;
    }
    if (used + (hyphen ? 2 : 1) >= sizeof out) break;
    if (hyphen) out[used++] = '-';
    hyphen = false;
    out[used++] = c;
  }
  out[used] = '\0';
  if (used == 0) strcpy(out, "lanot");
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
