#include "prometheus/args.hpp"

#include <cstring>

#include "prometheus/url_decode.hpp"

namespace prometheus {

bool Args::parse(const char* text, size_t length, ArgsFormat format) {
  size_ = 0;
  if (length == 0) return true;
  if (length > kMaxFrame) return false;
  memcpy(storage_, text, length);
  storage_[length] = '\0';

  char* const end = storage_ + length;
  char* segment = storage_;
  while (true) {
    char* segment_end = segment;
    char* equals = nullptr;
    while (segment_end != end && *segment_end != '&') {
      if (*segment_end == '=' && equals == nullptr) equals = segment_end;
      ++segment_end;
    }
    const bool last = segment_end == end;
    *segment_end = '\0';
    if (equals != nullptr) *equals = '\0';
    char* value = equals != nullptr ? equals + 1 : nullptr;
    // Before names are compared, so that %61=1 is the same argument as a=1
    if (format == ArgsFormat::kUrl && !(url_decode(segment) && (value == nullptr || url_decode(value)))) {
      size_ = 0;
      return false;
    }

    size_t i = 0;
    while (i < size_ && strcmp(entries_[i].key, segment) != 0) ++i;
    if (i == kMaxArgs) {
      size_ = 0;
      return false;
    }
    if (i == size_) entries_[size_++].key = segment;
    entries_[i].value = value;

    if (last) return true;
    segment = segment_end + 1;
  }
}

const Args::Entry* Args::find(const char* key) const {
  for (size_t i = 0; i < size_; ++i) {
    if (strcmp(entries_[i].key, key) == 0) return &entries_[i];
  }
  return nullptr;
}

const char* Args::string(const char* key) const {
  const Entry* entry = find(key);
  return entry != nullptr ? entry->value : nullptr;
}

bool Args::is_flag(const char* key) const {
  const Entry* entry = find(key);
  return entry != nullptr && entry->value == nullptr;
}

bool valid_utf8(const char* text, size_t length) {
  for (size_t i = 0; i < length;) {
    const unsigned char lead = static_cast<unsigned char>(text[i++]);
    if (lead < 0x80) continue;
    if (lead < 0xC2 || lead > 0xF4) return false;
    const size_t more = lead < 0xE0 ? 1 : lead < 0xF0 ? 2 : 3;
    if (length - i < more) return false;
    // Only the first byte after these has a smaller range
    unsigned char low = 0x80;
    unsigned char high = 0xBF;
    if (lead == 0xE0) low = 0xA0;
    if (lead == 0xED) high = 0x9F;
    if (lead == 0xF0) low = 0x90;
    if (lead == 0xF4) high = 0x8F;
    for (size_t j = 0; j < more; ++j) {
      const unsigned char byte = static_cast<unsigned char>(text[i++]);
      if (byte < low || byte > high) return false;
      low = 0x80;
      high = 0xBF;
    }
  }
  return true;
}

}  // namespace prometheus
