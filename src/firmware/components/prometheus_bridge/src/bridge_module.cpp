// The bridge as a module: its section in the configuration and its commands.
#include <atomic>
#include <cstring>
#include <new>

#include "prometheus/bridge.hpp"

namespace prometheus {

namespace {

constexpr char kKeyCommand[] = "nodekey";
constexpr size_t kKeyCommandLength = sizeof kKeyCommand - 1;

BridgeHal* g_hal = nullptr;
BridgeStore* g_store = nullptr;
Bridge* g_bridge = nullptr;  // changes only while the configuration is loaded or unloaded
std::atomic<uint8_t> g_channel{0};
std::atomic<uint32_t> g_lost{0};

Bridge& of(lanot_node_t* node) { return *static_cast<Bridge*>(lanot_node_ctx(node)); }
Reply& cpp(lanot_reply_t* reply) { return *static_cast<Reply*>(reply); }

lanot_err_t start_index(const lanot_args_t* args, size_t* from) {
  int32_t index = 0;
  const lanot_err_t error = lanot_args_int(args, "from", &index);
  if (error != LANOT_OK && error != LANOT_ERR_NOT_FOUND) return error;
  if (index < 0) return LANOT_ERR_INVALID_ARG;
  *from = static_cast<size_t>(index);
  return LANOT_OK;
}

lanot_err_t readings(lanot_node_t* node, const lanot_args_t* args, lanot_reply_t* reply) {
  size_t from = 0;
  const lanot_err_t error = start_index(args, &from);
  if (error == LANOT_OK) of(node).readings(from, cpp(reply));
  return error;
}

lanot_err_t nodes(lanot_node_t* node, const lanot_args_t* args, lanot_reply_t* reply) {
  size_t from = 0;
  const lanot_err_t error = start_index(args, &from);
  if (error == LANOT_OK) of(node).nodes(from, cpp(reply));
  return error;
}

lanot_err_t value(lanot_node_t* node, const lanot_args_t* args, lanot_reply_t* reply) {
  const char* const room = lanot_args_str(args, "room");
  const char* const source = lanot_args_str(args, "source");
  if (room == nullptr || source == nullptr) return LANOT_ERR_INVALID_ARG;
  of(node).value(room, source, cpp(reply));
  return LANOT_OK;
}

lanot_err_t status(lanot_node_t* node, const lanot_args_t*, lanot_reply_t* reply) {
  of(node).status(g_channel, g_lost, cpp(reply));
  return LANOT_OK;
}

lanot_err_t wanted(lanot_node_t* node, const lanot_args_t* args, lanot_reply_t* reply) {
  of(node).wanted(lanot_args_str(args, "board"), lanot_args_str(args, "room"), lanot_args_str(args, "version"), cpp(reply));
  return LANOT_OK;
}

const lanot_arg_t kFromArgs[] = {{"from", LANOT_TYPE_INT, false, nullptr}, LANOT_ARG_END};
const lanot_arg_t kValueArgs[] = {
    {"room", LANOT_TYPE_STRING, true, nullptr}, {"source", LANOT_TYPE_STRING, true, nullptr}, LANOT_ARG_END};
const lanot_arg_t kWantedArgs[] = {{"board", LANOT_TYPE_STRING, false, nullptr},
                                   {"room", LANOT_TYPE_STRING, false, nullptr},
                                   {"version", LANOT_TYPE_STRING, false, nullptr},
                                   LANOT_ARG_END};

const lanot_command_t kCommands[] = {
    {"readings", "r", true, LANOT_OPEN, readings, LANOT_READ, LANOT_TYPE_STRING, nullptr, kFromArgs},
    {"value", "v", true, LANOT_OPEN, value, LANOT_READ, LANOT_TYPE_STRING, nullptr, kValueArgs},
    {"nodes", "n", true, LANOT_OPEN, nodes, LANOT_READ, LANOT_TYPE_STRING, nullptr, kFromArgs},
    {"status", "s", true, LANOT_OPEN, status, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr},
    {"wanted", "w", true, LANOT_SIGNED_ARGS, wanted, LANOT_WRITE, LANOT_TYPE_STRING, nullptr, kWantedArgs},
    LANOT_COMMAND_END,
};

lanot_err_t probe(const lanot_config_t* cfg, lanot_node_t* parent);

void remove(lanot_node_t* node) {
  Bridge* const bridge = &of(node);
  if (g_bridge == bridge) g_bridge = nullptr;
  bridge->~Bridge();
  lanot_free(bridge);
}

const lanot_module_t kModule = {"NodeBridge", 1, LANOT_ABI_VERSION, probe, remove, kCommands, nullptr};

lanot_err_t probe(const lanot_config_t* cfg, lanot_node_t* parent) {
  if (g_bridge != nullptr) return LANOT_ERR_INVALID_STATE;  // there is one radio
  void* const memory = lanot_alloc(sizeof(Bridge));
  if (memory == nullptr) return LANOT_ERR_NO_MEM;
  Bridge* const bridge = new (memory) Bridge(*g_hal, *g_store);
  const lanot_err_t error =
      lanot_node_create(parent, &kModule, lanot_config_name(cfg), lanot_config_prefix(cfg), bridge, nullptr);
  if (error != LANOT_OK) {
    bridge->~Bridge();
    lanot_free(memory);
    return error;
  }
  g_bridge = bridge;
  return LANOT_OK;
}

// `nodekey`, `nodekey <node ID> <key>`, and over HTTP nodekey?node=...&value=...
bool run_key_command(const char* command, const lanot_args_t* args, bool at_device, lanot_reply_t* reply) {
  if (strncmp(command, kKeyCommand, kKeyCommandLength) != 0) return false;
  const char* rest = command + kKeyCommandLength;
  if (*rest != '\0' && *rest != ' ') return false;
  if (g_bridge == nullptr) {
    lanot_reply_str(reply, "The configuration has no [NodeBridge]");
    return true;
  }
  if (*rest == '\0') {
    g_bridge->node_key(args != nullptr ? lanot_args_str(args, "node") : nullptr,
                       args != nullptr ? lanot_args_str(args, "value") : nullptr, at_device, cpp(reply));
    return true;
  }
  ++rest;
  const char* const space = strchr(rest, ' ');
  char node[16] = "";  // one that is too long stays empty, which is no node ID
  const size_t length = space != nullptr ? static_cast<size_t>(space - rest) : strlen(rest);
  if (length < sizeof node) {
    memcpy(node, rest, length);
    node[length] = '\0';
  }
  g_bridge->node_key(node, space != nullptr ? space + 1 : nullptr, at_device, cpp(reply));
  return true;
}

// From the dispatcher, which does not tell where a command comes from. The console never gets here: it runs
// bridge_local_command() first. So this is the setup network.
bool key_command(void*, const char* command, const lanot_args_t* args, lanot_reply_t* reply) {
  return run_key_command(command, args, false, reply);
}

}  // namespace

lanot_err_t register_bridge(BridgeHal& hal, BridgeStore& store) {
  g_hal = &hal;
  g_store = &store;
  const lanot_err_t error = lanot_module_register(&kModule);
  return error == LANOT_OK ? lanot_custom_command_register(kKeyCommand, LANOT_LOCAL, key_command, nullptr) : error;
}

Bridge* configured_bridge() { return g_bridge; }

void set_bridge_radio(uint8_t channel, uint32_t lost) {
  g_channel = channel;
  g_lost = lost;
}

bool bridge_local_command(const char* line, lanot_reply_t* reply) { return run_key_command(line, nullptr, true, reply); }

bool bridge_hides_input(const char* line, size_t length) {
  return length > kKeyCommandLength && memcmp(line, kKeyCommand, kKeyCommandLength) == 0 &&
         line[kKeyCommandLength] == ' ' &&
         memchr(line + kKeyCommandLength + 1, ' ', length - kKeyCommandLength - 1) != nullptr;
}

}  // namespace prometheus
