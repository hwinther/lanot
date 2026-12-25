// Which board an image is for: a record in the image, so that the running firmware, an update and tools/ota_image.py all
// read the same name. No platform dependencies.
#pragma once

#include <cstddef>

#include "prometheus/limits.hpp"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

namespace prometheus::ota {

struct BoardRecord {
  char magic[8];
  char name[32];  // of the profile in boards/, followed by zeros
};
static_assert(sizeof(BoardRecord) == 40, "tools/ota_image.py reads it");

// What BoardProfile takes, without the zero
constexpr size_t kMaxBoardName = kMaxName - 1;

// With an empty name if the name cannot be used, to stop the build with a static_assert.
constexpr BoardRecord board_record(const char* name) {
  BoardRecord record = {{'L', 'A', 'N', 'O', 'T', 'B', 'R', 'D'}, {}};
  size_t length = 0;
  for (; name[length] != '\0'; ++length) {
    const char c = name[length];
    const bool usable = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                        c == '_' || c == '.';
    if (!usable || length == kMaxBoardName) return {{}, {}};
    record.name[length] = c;
  }
  return record;
}

// The running image. The main program defines it, because that is what selects the board profile.
extern const BoardRecord kBoardRecord;

// Goes in front of that definition. On ESP-IDF it puts the record right behind esp_app_desc_t, so at a fixed place in the
// image. ESP8266_RTOS_SDK has no such place; there the name comes from the trailer.
#ifdef CONFIG_IDF_TARGET_ESP8266
#define LANOT_BOARD_RECORD
#else
#define LANOT_BOARD_RECORD __attribute__((section(".rodata_custom_desc")))
#endif

}  // namespace prometheus::ota
