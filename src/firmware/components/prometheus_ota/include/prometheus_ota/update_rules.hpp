// What an update may come from and what may be installed. No platform dependencies.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_ota.h"
#include "prometheus_ota/ota_limits.hpp"

namespace prometheus::ota {

// Checks the URL from the configuration and writes it with `{target}` replaced. False if it cannot be used:
// not https://, no host, a user name or password in it, characters that do not belong in a URL, or too long.
bool make_source_url(const char* url, const char* target, char (&out)[kMaxSourceUrl]);

// What esp_app_desc_t says about an image. The strings do not have to end with a zero.
struct ImageInfo {
  const char* project;  // 32 bytes
  const char* version;  // 32 bytes
  const uint8_t* elf_sha256;  // 32 bytes
};

// Why the image must not be installed, or nullptr. An older version is accepted: going back is how a bad release is
// handled until the release profile has anti-rollback.
const char* reject_image(const ImageInfo& running, const ImageInfo& offered);

// Copies a version from an image, without anything that is not printable ASCII.
void copy_version(char (&out)[LANOT_OTA_VERSION_SIZE], const char* version);

}  // namespace prometheus::ota
