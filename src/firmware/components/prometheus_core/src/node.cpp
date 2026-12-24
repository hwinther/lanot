#include "prometheus/node.hpp"

#include <cstring>

#include "core_state.hpp"

namespace prometheus {

bool valid_name(const char* name, size_t capacity) {
  if (name == nullptr || name[0] == '\0') return false;
  size_t length = 0;
  for (const char* p = name; *p != '\0'; ++p) {
    const char c = *p;
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    if (!ok || ++length >= capacity) return false;
  }
  return true;
}

uint32_t tree_generation() { return g_core.tree_generation; }

Node::Node(const char* class_name, const lanot_command_t* commands, void* ctx)
    : class_name_(class_name), commands_(commands), ctx_(ctx) {}

Node::~Node() {
  detach();
  while (first_child_ != nullptr) first_child_->detach();
}

size_t Node::depth() const {
  size_t result = 0;
  for (const Node* node = parent_; node != nullptr; node = node->parent_) ++result;
  return result;
}

size_t Node::height() const {
  const size_t base = depth();
  size_t result = 0;
  for (const Node* node = this; node != nullptr; node = node->next(this)) {
    const size_t below = node->depth() - base;
    if (below > result) result = below;
  }
  return result;
}

lanot_err_t Node::register_child(const char* prefix, const char* name, Node& child) {
  if (!valid_name(name, kMaxName)) return LANOT_ERR_INVALID_ARG;
  if (prefix != nullptr && prefix[0] != '\0' && !valid_name(prefix, kMaxPrefix)) return LANOT_ERR_INVALID_ARG;
  if (child.parent_ != nullptr) return LANOT_ERR_INVALID_STATE;
  for (const Node* node = this; node != nullptr; node = node->parent_) {
    if (node == &child) return LANOT_ERR_INVALID_ARG;
  }
  if (depth() + 1 + child.height() > kMaxDepth) return LANOT_ERR_INVALID_SIZE;

  Node** link = &first_child_;
  while (*link != nullptr && strcmp((*link)->name_, name) != 0) link = &(*link)->next_sibling_;
  Node* replaced = *link;
  child.next_sibling_ = nullptr;
  if (replaced != nullptr) {
    child.next_sibling_ = replaced->next_sibling_;
    replaced->next_sibling_ = nullptr;
    replaced->parent_ = nullptr;
    replaced->name_[0] = '\0';
  }
  *link = &child;

  child.parent_ = this;
  strcpy(child.name_, name);  // valid_name checked the length
  child.has_prefix_ = prefix != nullptr;
  strcpy(child.prefix_, prefix != nullptr ? prefix : "");
  ++g_core.tree_generation;
  return LANOT_OK;
}

void Node::detach() {
  // also when it has no parent: it may be the root of a table
  ++g_core.tree_generation;
  if (parent_ == nullptr) return;
  Node** link = &parent_->first_child_;
  while (*link != this) link = &(*link)->next_sibling_;
  *link = next_sibling_;
  next_sibling_ = nullptr;
  parent_ = nullptr;
  name_[0] = '\0';
}

Node* Node::find_child(const char* name) const {
  Node* child = first_child_;
  while (child != nullptr && strcmp(child->name_, name) != 0) child = child->next_sibling_;
  return child;
}

Node* Node::next(const Node* top) const {
  if (first_child_ != nullptr) return first_child_;
  for (const Node* node = this; node != top && node != nullptr; node = node->parent_) {
    if (node->next_sibling_ != nullptr) return node->next_sibling_;
  }
  return nullptr;
}

size_t Node::join_path(char* buffer, size_t capacity, char separator, const char* root_name) const {
  const Node* chain[kMaxDepth + 1];
  size_t count = 0;
  for (const Node* node = this; node != nullptr && count <= kMaxDepth; node = node->parent_) chain[count++] = node;

  size_t length = 0;
  while (count > 0) {
    const Node* node = chain[--count];
    const char* part = node->parent_ == nullptr ? root_name : node->name_;
    const size_t part_length = strlen(part);
    const size_t needed = part_length + (length != 0 ? 1 : 0);
    if (length + needed >= capacity) break;
    if (length != 0) buffer[length++] = separator;
    memcpy(buffer + length, part, part_length);
    length += part_length;
  }
  if (capacity != 0) buffer[length] = '\0';
  return length;
}

}  // namespace prometheus
