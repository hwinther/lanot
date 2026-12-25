#include "prometheus_ota/update_rules.hpp"

#include <cstring>
#include <initializer_list>

namespace prometheus::ota {

namespace {

constexpr char kTarget[] = "{target}";
constexpr char kBoard[] = "{board}";

bool allowed(char c) { return c > ' ' && c < 0x7F && strchr("\"<>\\^`{|}#", c) == nullptr; }

// Reads a number and moves `text` behind it. At most 9 digits, so that it fits.
bool read_number(const char*& text, uint32_t& out) {
  const char* start = text;
  out = 0;
  while (*text >= '0' && *text <= '9') {
    if (text - start == 9) return false;
    out = out * 10 + static_cast<uint32_t>(*text++ - '0');
  }
  return text != start;
}

bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

const char* describe_other_board(const char* running, const char* offered, char (&text)[LANOT_OTA_ERROR_SIZE]) {
  size_t length = 0;
  for (const char* part : {"the image is for another board: ", offered, ", not ", running}) {
    while (*part != '\0' && length < sizeof text - 1) text[length++] = *part++;
  }
  text[length] = '\0';
  return text;
}

}  // namespace

bool make_source_url(const char* url, const char* target, const char* board, char (&out)[kMaxSourceUrl],
                     Scheme scheme) {
  out[0] = '\0';
  const char* prefix = scheme == Scheme::kHttp ? "http://" : "https://";
  if (strncmp(url, prefix, strlen(prefix)) != 0) return false;
  const char* host = url + strlen(prefix);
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
    if (strncmp(p, kTarget, sizeof kTarget - 1) == 0) {
      piece = target;
      piece_length = strlen(target);
      p += sizeof kTarget - 1;
    } else if (strncmp(p, kBoard, sizeof kBoard - 1) == 0) {
      piece = board;
      piece_length = strlen(board);
      p += sizeof kBoard - 1;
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

bool split_http_url(const char* url, HttpUrl& out) {
  constexpr char kPrefix[] = "http://";
  if (strncmp(url, kPrefix, sizeof kPrefix - 1) != 0) return false;
  const char* host = url + sizeof kPrefix - 1;
  const size_t length = strcspn(host, ":/?");
  if (length == 0 || length >= sizeof out.host || host[0] == '[') return false;
  memcpy(out.host, host, length);
  out.host[length] = '\0';
  const char* rest = host + length;
  out.port = 80;
  if (*rest == ':') {
    uint32_t port = 0;
    if (!read_number(++rest, port) || port == 0 || port > 65535) return false;
    out.port = static_cast<uint16_t>(port);
  }
  if (*rest != '\0' && *rest != '/' && *rest != '?') return false;
  out.path = rest;
  return true;
}

bool parse_release(const char* version, Release& out) {
  const char* p = version;
  if (*p == 'v') ++p;
  out.numbers[3] = 0;
  for (int i = 0; i < 3; ++i) {
    if (i > 0 && *p++ != '.') return false;
    if (!read_number(p, out.numbers[i])) return false;
  }
  if (p[0] == '-' && p[1] >= '0' && p[1] <= '9') {
    if (!read_number(++p, out.numbers[3]) || p[0] != '-' || p[1] != 'g' || !is_hex(p[2])) return false;
    p += 2;
    while (is_hex(*p)) ++p;
  }
  return *p == '\0' || strcmp(p, "-dirty") == 0;
}

const char* reject_board(const BoardRecord& running, const BoardRecord& offered, char (&text)[LANOT_OTA_ERROR_SIZE]) {
  if (memcmp(running.magic, offered.magic, sizeof running.magic) != 0) return nullptr;
  if (strncmp(running.name, offered.name, sizeof running.name) == 0) return nullptr;
  char name[LANOT_OTA_VERSION_SIZE];
  static_assert(sizeof offered.name < sizeof name, "it may lack a zero at the end");
  copy_version(name, offered.name);
  return describe_other_board(running.name, name, text);
}

// The board before the version: images of one release for two boards have the same version, and "already installed" would
// hide the mistake.
const char* reject_release(const ReleaseInfo& running, const ReleaseInfo& offered, char (&text)[LANOT_OTA_ERROR_SIZE]) {
  if (strcmp(running.project, offered.project) != 0) return "the image is for another device";
  if (strcmp(running.board, offered.board) != 0) return describe_other_board(running.board, offered.board, text);
  if (strcmp(running.version, offered.version) == 0) return "already installed";
  Release mine;
  Release theirs;
  if (!parse_release(running.version, mine)) return "the running version has no order";
  if (!parse_release(offered.version, theirs)) return "the offered version has no order";
  for (int i = 0; i < 4; ++i) {
    if (theirs.numbers[i] > mine.numbers[i]) return nullptr;
    if (theirs.numbers[i] < mine.numbers[i]) return "the image is older than the running one";
  }
  return "the image is not newer than the running one";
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
