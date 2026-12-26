// What an update may come from and what may be installed. No platform dependencies.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_ota.h"
#include "prometheus_ota/board.hpp"
#include "prometheus_ota/ota_limits.hpp"

namespace prometheus::ota {

// kHttp is only for a device that installs nothing without a signature, because then nothing protects the way there.
enum class Scheme { kHttps, kHttp };

// Checks the URL from the configuration and writes it with `{target}` and `{board}` replaced. False if it cannot be used:
// another scheme, no host, a user name or password in it, characters that do not belong in a URL, or too long. `out` is
// empty then, and must not be `url`.
bool make_source_url(const char* url, const char* target, const char* board, char (&out)[kMaxSourceUrl],
                     Scheme scheme = Scheme::kHttps);

// The parts of an http:// URL that make_source_url() has accepted, for a request.
struct HttpUrl {
  char host[64];
  uint16_t port;
  const char* path;  // in the URL; empty means "/", and it can start with '?'
};
// False for a host that is too long or an IPv6 address, and for a bad port.
bool split_http_url(const char* url, HttpUrl& out);

// What esp_app_desc_t says about an image. The strings do not have to end with a zero.
struct ImageInfo {
  const char* project;  // 32 bytes
  const char* version;  // 32 bytes
  const uint8_t* elf_sha256;  // 32 bytes
};

// Why the image must not be installed, or nullptr. An older version is accepted: going back is how a bad release is
// handled until the release profile has anti-rollback.
const char* reject_image(const ImageInfo& running, const ImageInfo& offered);

// A version as `git describe` writes it: v1.2.3 or v1.2.3-45-gabcdef0, with or without -dirty.
struct Release {
  uint32_t numbers[4];  // major, minor, patch, commits since then
};
// False for anything else, a bare commit for one, because that has no order.
bool parse_release(const char* version, Release& out);

// Why an image for another board must not be installed, or nullptr: the pins are different, and it would be kept, because
// it still gets on the network. `text` is where the answer is written if it needs to be. An image without the magic of a
// record was built before there was one, and is accepted.
const char* reject_board(const BoardRecord& running, const BoardRecord& offered, char (&text)[LANOT_OTA_ERROR_SIZE]);

struct ReleaseInfo {
  const char* project;
  const char* version;
  const char* board;
};
// The rule of devices that fetch without TLS, where someone else may choose which signed image they get: only this device,
// only this board, and only a newer version than the running one. Returns why not, in `text` if it needs to be, or nullptr.
const char* reject_release(const ReleaseInfo& running, const ReleaseInfo& offered, char (&text)[LANOT_OTA_ERROR_SIZE]);

// Copies a version from an image, without anything that is not printable ASCII.
void copy_version(char (&out)[LANOT_OTA_VERSION_SIZE], const char* version);

}  // namespace prometheus::ota
