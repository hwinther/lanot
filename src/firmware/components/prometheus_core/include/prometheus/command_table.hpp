// Command keys and URLs of a node tree: recursive_remap() and update_urls() in the Python version.
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/limits.hpp"
#include "prometheus/node.hpp"

namespace prometheus {

struct CommandEntry {
  char key[kMaxKey];
  Node* node;
  const lanot_command_t* command;

  // "api/hub/led/value". Returns the length.
  size_t url(char* buffer, size_t capacity) const;
};

class CommandTable {
 public:
  // Commands that do not fit are left out and reported with an error; the rest still works.
  lanot_err_t rebuild(Node& root);

  // True when a tree has changed since rebuild(); the entries may then point to nodes that are gone.
  bool stale() const { return !built_ || generation_ != tree_generation(); }

  size_t size() const { return size_; }
  const CommandEntry& operator[](size_t index) const { return entries_[index]; }
  const CommandEntry* find_key(const char* key, size_t length) const;
  const CommandEntry* find_url(const char* url, size_t length) const;

 private:
  lanot_err_t add_node(Node& node, const char* prefix);

  CommandEntry entries_[kMaxCommands];
  size_t size_ = 0;
  uint32_t generation_ = 0;
  bool built_ = false;
};

}  // namespace prometheus
