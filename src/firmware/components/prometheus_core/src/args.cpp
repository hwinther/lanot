#include "prometheus/args.hpp"

#include <cstring>

namespace prometheus {

bool Args::parse(const char* text, size_t length) {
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
    const char* value = equals != nullptr ? equals + 1 : nullptr;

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

}  // namespace prometheus
