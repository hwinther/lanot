#include "prometheus/device_name.hpp"

#include <strings.h>

#include <cstdint>
#include <cstring>

#include "prometheus/args.hpp"

namespace prometheus {

namespace {

struct Range {
  uint32_t first;
  uint32_t last;
};

static_assert(kMaxDeviceName == 48, "device_name_problem() has the number in its text");

// Control characters, spaces other than the ordinary one, what has no width or changes the direction of a text, and what is
// not for text at all. The hub refuses these too, see printable() in src/hub/status.go.
constexpr Range kRefused[] = {
    {0x00, 0x1F},       {0x7F, 0xA0},       {0xAD, 0xAD},       {0x61C, 0x61C},     {0x1680, 0x1680},
    {0x180E, 0x180E},   {0x2000, 0x200F},   {0x2028, 0x202F},   {0x205F, 0x206F},   {0x3000, 0x3000},
    {0xE000, 0xF8FF},   {0xFEFF, 0xFEFF},   {0xFFF0, 0xFFFB},   {0xFFFE, 0xFFFF},   {0xE0000, 0xE00FF},
    {0xE01F0, 0x10FFFF}};

// The next character of valid UTF-8.
uint32_t next_character(const char*& text) {
  const auto byte = [&text] { return static_cast<unsigned char>(*text++); };
  const uint32_t lead = byte();
  if (lead < 0x80) return lead;
  const int more = lead < 0xE0 ? 1 : lead < 0xF0 ? 2 : 3;
  uint32_t character = lead & (0x3Fu >> more);
  for (int i = 0; i < more; ++i) character = character << 6 | (byte() & 0x3Fu);
  return character;
}

}  // namespace

const char* device_name_problem(const char* text) {
  const size_t length = strlen(text);
  if (length == 0) return "A name cannot be empty";
  if (length > kMaxDeviceName) return "A name has at most 48 bytes, and letters like \u00e6 take two or more";
  if (!valid_utf8(text, length)) return "A name has to be UTF-8";
  if (text[0] == ' ' || text[length - 1] == ' ') return "A name cannot start or end with a space";
  for (const char* p = text; *p != '\0';) {
    const uint32_t character = next_character(p);
    for (const Range& range : kRefused) {
      if (character >= range.first && character <= range.last) return "A name cannot have control or invisible characters";
    }
  }
  return nullptr;
}

void DeviceName::begin(NameStore& store, OnChange on_change) {
  store_ = &store;
  on_change_ = on_change;
  store.load(name_);
  name_[kMaxDeviceName] = '\0';
  // From a firmware with other rules, for example
  if (device_name_problem(name_) != nullptr) name_[0] = '\0';
}

void DeviceName::command(const char* argument, Reply& reply) {
  if (argument == nullptr) {
    if (name_[0] == '\0') return reply.none();
    return reply.string(name_);
  }
  // Pasted and typed text often has spaces around it
  while (*argument == ' ') ++argument;
  size_t length = strlen(argument);
  while (length > 0 && argument[length - 1] == ' ') --length;
  char name[kMaxDeviceName + 2];  // one more than allowed, to see that it is too long
  if (length > kMaxDeviceName + 1) length = kMaxDeviceName + 1;
  memcpy(name, argument, length);
  name[length] = '\0';
  if (strcasecmp(name, "none") == 0) name[0] = '\0';

  if (name[0] != '\0') {
    const char* problem = device_name_problem(name);
    if (problem != nullptr) return reply.string(problem);
  }
  // Setting the same name again does not wear the flash
  if (strcmp(name, name_) != 0) {
    if (store_ == nullptr || !store_->save(name)) return reply.string("Cannot store the name");
    strcpy(name_, name);
    if (on_change_ != nullptr) on_change_(name_);
  }
  reply.string("ok");
}

}  // namespace prometheus
