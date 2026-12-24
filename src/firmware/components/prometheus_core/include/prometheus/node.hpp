// The node tree: the counterpart of the Prometheus class and its register().
#pragma once

#include <cstdint>

#include "lanot/lanot_core.h"
#include "prometheus/limits.hpp"

struct lanot_node {};

namespace prometheus {

// Letters, digits and underscore, and short enough. Names end up in paths and URLs.
bool valid_name(const char* name, size_t capacity);

class Node : public lanot_node {
 public:
  // `class_name` and `commands` must outlive the node. `commands` ends with LANOT_COMMAND_END.
  explicit Node(const char* class_name, const lanot_command_t* commands = nullptr, void* ctx = nullptr);
  ~Node();
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;

  // Python: parent.register(prefix=prefix, name=child). `prefix` nullptr is Python's None: inherit the
  // prefix of an earlier class. A name that is in use is replaced in place and the old child detached.
  lanot_err_t register_child(const char* prefix, const char* name, Node& child);
  void detach();

  const char* class_name() const { return class_name_; }
  const lanot_command_t* commands() const { return commands_; }
  void* ctx() const { return ctx_; }
  const char* name() const { return name_[0] != '\0' ? name_ : "root"; }
  const char* prefix() const { return has_prefix_ ? prefix_ : nullptr; }
  Node* parent() const { return parent_; }
  Node* first_child() const { return first_child_; }
  Node* find_child(const char* name) const;

  // Next node, depth first with parents before children, inside the tree below `top`.
  Node* next(const Node* top) const;

  // "root.hub.led". Returns the length.
  size_t logical_path(char* buffer, size_t capacity) const { return join_path(buffer, capacity, '.', "root"); }
  // "api/hub/led"
  size_t url_path(char* buffer, size_t capacity) const { return join_path(buffer, capacity, '/', "api"); }

 private:
  size_t join_path(char* buffer, size_t capacity, char separator, const char* root_name) const;
  size_t depth() const;
  size_t height() const;

  const char* class_name_;
  const lanot_command_t* commands_;
  void* ctx_;
  Node* parent_ = nullptr;
  Node* first_child_ = nullptr;
  Node* next_sibling_ = nullptr;
  char name_[kMaxName] = {};
  char prefix_[kMaxPrefix] = {};
  bool has_prefix_ = false;
};

// Changes whenever any tree changes; tells a CommandTable when to rebuild.
uint32_t tree_generation();

}  // namespace prometheus
