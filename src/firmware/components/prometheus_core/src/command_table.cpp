#include "prometheus/command_table.hpp"

#include <cstring>

namespace prometheus {

namespace {

// The Python version goes through the commands of a class sorted by method name. This finds the one that
// comes after `previous` without needing memory for a sorted copy.
const lanot_command_t* next_by_name(const lanot_command_t* table, const lanot_command_t* previous) {
  const lanot_command_t* best = nullptr;
  for (const lanot_command_t* command = table; command->name != nullptr; ++command) {
    if (previous != nullptr && strcmp(command->name, previous->name) <= 0) continue;
    if (best == nullptr || strcmp(command->name, best->name) < 0) best = command;
  }
  return best;
}

}  // namespace

size_t CommandEntry::url(char* buffer, size_t capacity) const {
  size_t length = node->url_path(buffer, capacity);
  const size_t method_length = strlen(command->name);
  if (length + 1 + method_length < capacity) {
    buffer[length++] = '/';
    memcpy(buffer + length, command->name, method_length + 1);
    length += method_length;
  }
  return length;
}

lanot_err_t CommandTable::rebuild(Node& root) {
  struct CachedPrefix {
    const char* class_name;
    const char* prefix;
  };
  CachedPrefix cache[kMaxNodes];
  size_t cached = 0;

  size_ = 0;
  built_ = true;
  generation_ = tree_generation();
  lanot_err_t result = add_node(root, nullptr);

  for (Node* node = root.next(&root); node != nullptr; node = node->next(&root)) {
    const char* prefix = node->prefix();
    if (prefix != nullptr) {
      size_t i = 0;
      while (i < cached && strcmp(cache[i].class_name, node->class_name()) != 0) ++i;
      if (i < kMaxNodes) {
        cache[i] = {node->class_name(), prefix};
        if (i == cached) ++cached;
      } else {
        result = LANOT_ERR_NO_MEM;
      }
    } else {
      // The first cached class whose name is part of this class name, so an "RgbLed" gets the prefix of "Led".
      for (size_t i = 0; i < cached; ++i) {
        if (strstr(node->class_name(), cache[i].class_name) != nullptr) {
          prefix = cache[i].prefix;
          break;
        }
      }
    }
    const lanot_err_t error = add_node(*node, prefix);
    if (error != LANOT_OK) result = error;
  }
  return result;
}

lanot_err_t CommandTable::add_node(Node& node, const char* prefix) {
  if (node.commands() == nullptr) return LANOT_OK;
  lanot_err_t result = LANOT_OK;
  const size_t prefix_length = prefix != nullptr ? strlen(prefix) : 0;

  for (const lanot_command_t* command = next_by_name(node.commands(), nullptr); command != nullptr;
       command = next_by_name(node.commands(), command)) {
    const size_t data_length = command->data != nullptr ? strlen(command->data) : 0;
    const size_t length = prefix_length + data_length;
    if (length == 0 || length >= kMaxKey || strlen(command->name) >= kMaxMethod) {
      result = LANOT_ERR_INVALID_SIZE;
      continue;
    }
    char key[kMaxKey];
    memcpy(key, prefix != nullptr ? prefix : "", prefix_length);
    memcpy(key + prefix_length, command->data, data_length + 1);

    // A key that is taken goes to the later command but keeps its position, like a Python dict.
    size_t i = 0;
    while (i < size_ && strcmp(entries_[i].key, key) != 0) ++i;
    if (i == size_) {
      if (size_ == kMaxCommands) {
        result = LANOT_ERR_NO_MEM;
        continue;
      }
      ++size_;
    }
    memcpy(entries_[i].key, key, length + 1);
    entries_[i].node = &node;
    entries_[i].command = command;
  }
  return result;
}

const CommandEntry* CommandTable::find_key(const char* key, size_t length) const {
  for (size_t i = 0; i < size_; ++i) {
    if (strlen(entries_[i].key) == length && memcmp(entries_[i].key, key, length) == 0) return &entries_[i];
  }
  return nullptr;
}

const CommandEntry* CommandTable::find_url(const char* url, size_t length) const {
  char candidate[kMaxUrl];
  for (size_t i = 0; i < size_; ++i) {
    if (entries_[i].url(candidate, sizeof candidate) == length && memcmp(candidate, url, length) == 0) {
      return &entries_[i];
    }
  }
  return nullptr;
}

}  // namespace prometheus
