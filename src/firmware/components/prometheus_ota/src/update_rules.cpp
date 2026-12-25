#include "prometheus_ota/update_rules.hpp"

#include <cstring>

namespace prometheus::ota {

namespace {

constexpr char kScheme[] = "https://";
constexpr size_t kSchemeLength = sizeof kScheme - 1;
constexpr char kTarget[] = "{target}";
constexpr size_t kTargetLength = sizeof kTarget - 1;

bool allowed(char c) { return c > ' ' && c < 0x7F && strchr("\"<>\\^`{|}#", c) == nullptr; }

}  // namespace

bool make_source_url(const char* url, const char* target, char (&out)[kMaxSourceUrl]) {
  out[0] = '\0';
  if (strncmp(url, kScheme, kSchemeLength) != 0) return false;
  const char* host = url + kSchemeLength;
  const size_t host_length = strcspn(host, "/?");
  if (host_length == 0 || host[0] == ':' || memchr(host, '@', host_length) != nullptr ||
      memchr(host, '{', host_length) != nullptr) {
    return false;
  }

  char result[kMaxSourceUrl];
  size_t length = 0;
  for (const char* p = url; *p != '\0';) {
    const char* piece = p;
    size_t piece_length = 1;
    if (strncmp(p, kTarget, kTargetLength) == 0) {
      piece = target;
      piece_length = strlen(target);
      p += kTargetLength;
    } else if (allowed(*p)) {
      ++p;
    } else {
      return false;
    }
    if (length + piece_length >= sizeof result) return false;
    memcpy(result + length, piece, piece_length);
    length += piece_length;
  }
  memcpy(out, result, length);
  out[length] = '\0';
  return true;
}

const char* reject_image(const ImageInfo& running, const ImageInfo& offered) {
  if (strncmp(running.project, offered.project, 32) != 0) return "the image is for another device";
  if (memcmp(running.elf_sha256, offered.elf_sha256, 32) == 0) return "already installed";
  return nullptr;
}

void copy_version(char (&out)[LANOT_OTA_VERSION_SIZE], const char* version) {
  size_t i = 0;
  for (; i < sizeof out - 1 && version[i] != '\0'; ++i) out[i] = version[i] > ' ' && version[i] < 0x7F ? version[i] : '?';
  out[i] = '\0';
}

}  // namespace prometheus::ota
