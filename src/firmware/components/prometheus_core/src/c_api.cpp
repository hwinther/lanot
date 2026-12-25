// The C interface on top of the C++ core.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "core_state.hpp"
#include "lanot/lanot_core.h"
#include "prometheus/args.hpp"
#include "prometheus/config.hpp"
#include "prometheus/modules.hpp"
#include "prometheus/reply.hpp"

namespace prometheus {

CoreState g_core = {};

void core_init(Platform* platform, Hal* hal) {
  g_core.platform = platform;
  g_core.hal = hal;
  g_core.custom_command_count = 0;
}

namespace {

const Args& cpp(const lanot_args_t* args) { return *static_cast<const Args*>(args); }
const ModuleConfig& cpp(const lanot_config_t* cfg) { return *static_cast<const ModuleConfig*>(cfg); }
Reply& cpp(lanot_reply_t* reply) { return *static_cast<Reply*>(reply); }
const Node& cpp(const lanot_node_t* node) { return *static_cast<const Node*>(node); }

bool is_true(const char* text) {
  static const char kWord[] = "true";
  size_t i = 0;
  for (; text[i] != '\0' && i < 4; ++i) {
    const char lower = text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] + ('a' - 'A')) : text[i];
    if (lower != kWord[i]) return false;
  }
  return i == 4 && text[4] == '\0';
}

// Boards with few pins have more than one name for some of them, for devices that cannot be connected at the same time.
// This finds a configuration that uses both. Modules with the same name for a pin share it, as those on an I2C bus do.
lanot_err_t claim_pin(const BoardProfile& board, const char* logical, int gpio) {
  if (g_core.instance == 0) return LANOT_OK;  // not from a configuration
  const uint8_t name = board.index(logical);
  for (size_t i = 0; i < g_core.pin_use_count; ++i) {
    const PinUse& other = g_core.pin_uses[i];
    if (other.gpio != gpio) continue;
    if (other.name == name) return LANOT_OK;
    char message[96];
    snprintf(message, sizeof message, "GPIO %d is used twice, as %s and as %s", gpio, board.name_at(other.name), logical);
    lanot_log(LANOT_LOG_ERROR, message);
    return LANOT_ERR_INVALID_STATE;
  }
  if (g_core.pin_use_count < kMaxBoardPins) g_core.pin_uses[g_core.pin_use_count++] = {static_cast<uint8_t>(gpio), name};
  return LANOT_OK;
}

}  // namespace
}  // namespace prometheus

using namespace prometheus;

extern "C" {

// --- Modules ---

lanot_err_t lanot_module_register(const lanot_module_t* module) {
  if (module == nullptr || module->probe == nullptr || !valid_name(module->name, kMaxName)) {
    return LANOT_ERR_INVALID_ARG;
  }
  if (module->abi_version != LANOT_ABI_VERSION) return LANOT_ERR_INVALID_VERSION;
  for (size_t i = 0; i < g_core.module_count; ++i) {
    if (strcmp(g_core.modules[i]->name, module->name) != 0) continue;
    if (module->version <= g_core.modules[i]->version) return LANOT_ERR_INVALID_STATE;
    g_core.modules[i] = module;
    return LANOT_OK;
  }
  if (g_core.module_count == kMaxModules) return LANOT_ERR_NO_MEM;
  g_core.modules[g_core.module_count++] = module;
  return LANOT_OK;
}

// --- Nodes ---

lanot_err_t lanot_node_create(lanot_node_t* parent, const lanot_module_t* module, const char* name,
                              const char* prefix, void* ctx, lanot_node_t** out) {
  if (out != nullptr) *out = nullptr;
  if (parent == nullptr || module == nullptr || name == nullptr) return LANOT_ERR_INVALID_ARG;
  Node& parent_node = *static_cast<Node*>(parent);
  // register_child would replace it, and leave the old node without an owner
  if (parent_node.find_child(name) != nullptr) return LANOT_ERR_INVALID_STATE;
  for (NodeSlot& slot : g_core.nodes) {
    if (slot.used) continue;
    Node* node = new (slot.memory) Node(module->name, module->commands, ctx);
    const lanot_err_t error = parent_node.register_child(prefix, name, *node);
    if (error != LANOT_OK) {
      node->~Node();
      return error;
    }
    slot.used = true;
    slot.module = module;
    slot.instance = g_core.instance;
    if (out != nullptr) *out = node;
    return LANOT_OK;
  }
  return LANOT_ERR_NO_MEM;
}

lanot_err_t lanot_node_destroy(lanot_node_t* node) {
  for (NodeSlot& slot : g_core.nodes) {
    if (!slot.used || slot.node() != node) continue;
    if (slot.node()->first_child() != nullptr) return LANOT_ERR_INVALID_STATE;
    slot.node()->~Node();
    slot.used = false;
    return LANOT_OK;
  }
  return LANOT_ERR_INVALID_ARG;
}

void* lanot_node_ctx(const lanot_node_t* node) { return cpp(node).ctx(); }
const char* lanot_node_name(const lanot_node_t* node) { return cpp(node).name(); }

// --- Arguments ---

bool lanot_args_has(const lanot_args_t* args, const char* key) { return cpp(args).has(key); }
const char* lanot_args_str(const lanot_args_t* args, const char* key) { return cpp(args).string(key); }

lanot_err_t lanot_args_int(const lanot_args_t* args, const char* key, int32_t* value) {
  const char* text = cpp(args).string(key);
  if (text != nullptr) return parse_int(text, value) ? LANOT_OK : LANOT_ERR_INVALID_ARG;
  if (!cpp(args).has(key)) return LANOT_ERR_NOT_FOUND;
  *value = 1;  // True is 1 in Python
  return LANOT_OK;
}

lanot_err_t lanot_args_bool(const lanot_args_t* args, const char* key, bool* value) {
  if (!cpp(args).has(key)) return LANOT_ERR_NOT_FOUND;
  const char* text = cpp(args).string(key);
  *value = text == nullptr || is_true(text);
  return LANOT_OK;
}

// --- Replies ---

void lanot_reply_none(lanot_reply_t* reply) { cpp(reply).none(); }
void lanot_reply_bool(lanot_reply_t* reply, bool value) { cpp(reply).boolean(value); }
void lanot_reply_int(lanot_reply_t* reply, int64_t value) { cpp(reply).integer(value); }
void lanot_reply_float(lanot_reply_t* reply, double value) { cpp(reply).number(value); }
void lanot_reply_str(lanot_reply_t* reply, const char* text) { cpp(reply).string(text); }
void lanot_reply_begin(lanot_reply_t* reply) { cpp(reply).begin_string(); }
void lanot_reply_write(lanot_reply_t* reply, const char* data, size_t length) { cpp(reply).write(data, length); }
void lanot_reply_end(lanot_reply_t* reply) { cpp(reply).end_string(); }

// --- Custom commands ---

lanot_err_t lanot_custom_command_register(const char* name, lanot_auth_t auth, lanot_custom_command_t handler,
                                          void* ctx) {
  if (name == nullptr || handler == nullptr) return LANOT_ERR_INVALID_ARG;
  if (g_core.custom_command_count == kMaxCustomCommands) return LANOT_ERR_NO_MEM;
  g_core.custom_commands[g_core.custom_command_count++] = {name, auth, handler, ctx};
  return LANOT_OK;
}

lanot_err_t lanot_custom_command_unregister(lanot_custom_command_t handler, void* ctx) {
  for (size_t i = 0; i < g_core.custom_command_count; ++i) {
    if (g_core.custom_commands[i].handler != handler || g_core.custom_commands[i].ctx != ctx) continue;
    --g_core.custom_command_count;
    for (; i < g_core.custom_command_count; ++i) g_core.custom_commands[i] = g_core.custom_commands[i + 1];
    return LANOT_OK;
  }
  return LANOT_ERR_NOT_FOUND;
}

// --- Configuration ---

const char* lanot_config_name(const lanot_config_t* cfg) { return cpp(cfg).name(); }
const char* lanot_config_prefix(const lanot_config_t* cfg) { return cpp(cfg).option("prefix"); }
const char* lanot_config_str(const lanot_config_t* cfg, const char* key) { return cpp(cfg).option(key); }

lanot_err_t lanot_config_int(const lanot_config_t* cfg, const char* key, int32_t* value) {
  const char* text = cpp(cfg).option(key);
  if (text == nullptr) return LANOT_ERR_NOT_FOUND;
  return parse_int(text, value) ? LANOT_OK : LANOT_ERR_INVALID_ARG;
}

lanot_err_t lanot_config_bool(const lanot_config_t* cfg, const char* key, bool* value) {
  const char* text = cpp(cfg).option(key);
  if (text == nullptr) return LANOT_ERR_NOT_FOUND;
  return parse_bool(text, value) ? LANOT_OK : LANOT_ERR_INVALID_ARG;
}

lanot_err_t lanot_config_pin(const lanot_config_t* cfg, const char* key, int* gpio) {
  const char* logical = cpp(cfg).option(key);
  return logical != nullptr ? lanot_config_board_pin(cfg, logical, gpio) : LANOT_ERR_NOT_FOUND;
}

lanot_err_t lanot_config_board_pin(const lanot_config_t* cfg, const char* logical, int* gpio) {
  const lanot_err_t error = cpp(cfg).board().find(logical, gpio);
  return error == LANOT_OK ? claim_pin(cpp(cfg).board(), logical, *gpio) : error;
}

// --- Hardware ---

lanot_err_t lanot_gpio_mode(int gpio, lanot_gpio_mode_t mode) {
  return g_core.hal != nullptr ? g_core.hal->gpio_mode(gpio, mode) : LANOT_ERR_INVALID_STATE;
}
lanot_err_t lanot_gpio_write(int gpio, bool level) {
  return g_core.hal != nullptr ? g_core.hal->gpio_write(gpio, level) : LANOT_ERR_INVALID_STATE;
}
lanot_err_t lanot_gpio_read(int gpio, bool* level) {
  return g_core.hal != nullptr ? g_core.hal->gpio_read(gpio, level) : LANOT_ERR_INVALID_STATE;
}
lanot_err_t lanot_adc_read(int gpio, int32_t* value) {
  return g_core.hal != nullptr ? g_core.hal->adc_read(gpio, value) : LANOT_ERR_INVALID_STATE;
}

// --- Other ---

void lanot_log(lanot_log_level_t level, const char* message) {
  if (g_core.platform != nullptr) g_core.platform->log(level, message);
}
void* lanot_alloc(size_t size) { return calloc(1, size); }
void lanot_free(void* memory) { free(memory); }

}  // extern "C"
