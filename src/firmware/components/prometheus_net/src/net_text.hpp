// Names, credentials and passwords. No platform dependencies.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_net.h"

namespace prometheus::net {

struct Credentials {
  char ssid[LANOT_NET_SSID_SIZE];
  char password[LANOT_NET_PASSWORD_SIZE];
};

// False when a length is impossible: 1 to 32 bytes for the name; none, 8 to 63 characters or 64 hex
// digits for the password.
bool make_credentials(const char* ssid, const char* password, Credentials* out);

// Lower case letters, digits and single hyphens, as host names require: "Kjøkken 2" becomes kjokken-2. `own_name` may be
// nullptr or empty. If nothing is left of it, it is made from `device_name`, and then it is "lanot".
void make_hostname(const char* own_name, const char* device_name, char (&out)[LANOT_NET_HOSTNAME_SIZE]);

// "<device name>-<last three bytes of the MAC address>"
void make_setup_ssid(const char* device_name, const uint8_t (&mac)[6], char (&out)[LANOT_NET_SSID_SIZE]);

// 12 characters of 5 bits: 60 bits, without characters that are easily mistaken for each other.
constexpr size_t kSetupPasswordLength = 12;
void make_setup_password(const uint8_t (&random)[kSetupPasswordLength], char (&out)[kSetupPasswordLength + 1]);

}  // namespace prometheus::net
