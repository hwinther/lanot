#include "prometheus/dispatcher.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "core_state.hpp"

namespace prometheus {

namespace {

struct SystemCommand {
  const char* name;
  lanot_auth_t auth;
};

// `die` and `reset` first: they can be turned off
constexpr SystemCommand kSystemCommands[] = {{"die", LANOT_SIGNED}, {"reset", LANOT_SIGNED}, {"key", LANOT_LOCAL},
                                             {"name", LANOT_SIGNED_OR_SETUP}};
constexpr size_t kResetCommands = 2;
constexpr size_t kSystemCommandCount = sizeof kSystemCommands / sizeof kSystemCommands[0];

constexpr uint64_t kRefusalMessagePause = 60;

// Whether the first word of `text` is `name`.
bool first_word_is(const char* text, const char* name) {
  const size_t length = strlen(name);
  return strncmp(text, name, length) == 0 && (text[length] == '\0' || text[length] == ' ');
}

lanot_auth_t needed_auth(const lanot_command_t& command, const Args& args) {
  if (command.auth != LANOT_SIGNED_ARGS) return static_cast<lanot_auth_t>(command.auth);
  for (const lanot_arg_t* arg = command.args; arg != nullptr && arg->name != nullptr; ++arg) {
    if (args.has(arg->name)) return LANOT_SIGNED;
  }
  return LANOT_OPEN;
}

}  // namespace

const char* Dispatcher::other_command(size_t index, lanot_auth_t* auth) const {
  if (!options_.reset_enabled) index += kResetCommands;
  if (index < kSystemCommandCount) {
    *auth = kSystemCommands[index].auth;
    return kSystemCommands[index].name;
  }
  index -= kSystemCommandCount;
  if (index >= g_core.custom_command_count) return nullptr;
  *auth = g_core.custom_commands[index].auth;
  return g_core.custom_commands[index].name;
}

bool Dispatcher::refused(const char* command, const Args& args, lanot_auth_t auth, Origin origin, Reply& reply) {
  const char* reason = auth_.check(command, args, auth, origin);
  if (reason == nullptr) return false;
  char text[96];
  snprintf(text, sizeof text, "Refused: %s", reason);
  reply.string(text);
  // Anyone can cause these, so they must not fill the log. Nor is there a limit on wrong attempts, which would let anyone
  // lock the owner out: a key of 256 bits cannot be guessed, and an attempt costs less than most commands.
  ++refusals_;
  const uint64_t now = platform_.uptime_seconds();
  if (now >= next_message_at_) {
    snprintf(text, sizeof text, "refused %" PRIu32 " commands, the last one: %s", refusals_, reason);
    platform_.log(LANOT_LOG_WARN, text);
    refusals_ = 0;
    next_message_at_ = now + kRefusalMessagePause;
  }
  return true;
}

const CommandTable& Dispatcher::table() {
  if (table_.stale()) {
    const lanot_err_t error = table_.rebuild(root_);
    if (error != LANOT_OK) {
      char message[64];
      snprintf(message, sizeof message, "some commands were left out: error 0x%x", static_cast<unsigned>(error));
      platform_.log(LANOT_LOG_ERROR, message);
    }
  }
  return table_;
}

bool Dispatcher::builtin(const char* command, Reply& reply) {
  char text[160];
  if (strcmp(command, "cap") == 0) {
    const CommandTable& commands = table();
    reply.begin_string();
    for (size_t i = 0; i < commands.size(); ++i) {
      if (i != 0) reply.write(" ");
      reply.write(commands[i].key);
    }
    reply.end_string();
    return true;
  }
  if (strcmp(command, "uname") == 0) {
    const SystemInfo& info = platform_.info();
    snprintf(text, sizeof text, "%s %s %s %s %s %s", info.sysname, root_.class_name(), info.release, info.version,
             info.machine, info.implementation);
    reply.string(text);
    return true;
  }
  if (strcmp(command, "version") == 0) {
    const SystemInfo& info = platform_.info();
    snprintf(text, sizeof text, "%s/%s", info.server_version, info.core_version);
    reply.string(text);
    return true;
  }
  if (strcmp(command, "sysinfo") == 0) {
    uint64_t filesystem = 0;
    uint64_t memory = 0;
    if (platform_.free_space(&filesystem, &memory)) {
      snprintf(text, sizeof text, "%.2fMB vfs free, %.2fKB mem free", static_cast<double>(filesystem) / 1048576.0,
               static_cast<double>(memory) / 1024.0);
      reply.string(text);
    } else {
      reply.string("Not implemented for this platform");
    }
    return true;
  }
  if (strcmp(command, "uptime") == 0) {
    snprintf(text, sizeof text, "%" PRIu64 " seconds", platform_.uptime_seconds());
    reply.string(text);
    return true;
  }
  if (strcmp(command, "auth") == 0) {
    auth_.describe(reply);
    return true;
  }
  return false;
}

DispatchResult Dispatcher::run(const CommandEntry& entry, const Args& args, Reply& reply) {
  // The handler may change the tree, and with it the table that `entry` points into.
  const lanot_command_t* command = entry.command;
  const bool replies = command->replies;
  char key[kMaxKey];
  strcpy(key, entry.key);

  reply.set_muted(!replies);
  const lanot_err_t error =
      command->handler != nullptr ? command->handler(entry.node, &args, &reply) : LANOT_ERR_NOT_SUPPORTED;
  reply.set_muted(false);

  if (error != LANOT_OK) {
    char message[64];
    snprintf(message, sizeof message, "command %s failed: error 0x%x", key, static_cast<unsigned>(error));
    platform_.log(LANOT_LOG_ERROR, message);
  }
  if (!replies) return DispatchResult::kNoReply;
  reply.finish();
  if (!reply.sent()) {
    // Python: returning nothing answers None, an exception answers nothing
    if (error != LANOT_OK) return DispatchResult::kNoReply;
    reply.none();
  }
  return DispatchResult::kReplied;
}

DispatchResult Dispatcher::handle(const char* command, size_t length, const Args& args, Reply& reply,
                                  Origin origin) {
  if (length == 0) return DispatchResult::kIgnored;
  if (length >= kMaxCommandLine || memchr(command, '\0', length) != nullptr) return DispatchResult::kUnknown;
  char text[kMaxCommandLine];
  memcpy(text, command, length);
  text[length] = '\0';

  LockGuard guard(platform_);
  if (builtin(text, reply)) return DispatchResult::kReplied;

  const CommandEntry* entry = table().find_key(text, length);
  if (entry != nullptr) {
    if (refused(text, args, needed_auth(*entry->command, args), origin, reply)) return DispatchResult::kRefused;
    return run(*entry, args, reply);
  }

  if (strcmp(text, "name") == 0 && !args.has("value")) {  // anyone may read it
    name_.command(nullptr, reply);
    return DispatchResult::kReplied;
  }

  lanot_auth_t auth = LANOT_SIGNED;
  const char* name = nullptr;
  for (size_t i = 0; (name = other_command(i, &auth)) != nullptr && !first_word_is(text, name);) ++i;
  if (name == nullptr) return DispatchResult::kUnknown;
  if (refused(text, args, auth, origin, reply)) return DispatchResult::kRefused;

  if (strcmp(name, "key") == 0) {
    auth_.key_command(text[3] == ' ' ? text + 4 : args.string("value"), origin, reply);
    return DispatchResult::kReplied;
  }
  if (strcmp(name, "name") == 0) {
    // A flag without = is an empty name, not a question: it needed a signature
    const char* value = args.string("value");
    name_.command(text[4] == ' ' ? text + 5 : value != nullptr ? value : "", reply);
    return DispatchResult::kReplied;
  }
  if (options_.reset_enabled) {
    if (strcmp(text, "die") == 0) {
      platform_.log(LANOT_LOG_WARN, "die command received");
      reply.string("ok");
      platform_.request_stop();
      return DispatchResult::kReplied;
    }
    if (strcmp(text, "reset") == 0) {
      platform_.log(LANOT_LOG_WARN, "reset command received");
      reply.string("ok");
      platform_.request_reset();
      return DispatchResult::kReplied;
    }
  }

  // The same one whose lanot_auth_t was checked, also if two have this name
  for (size_t i = 0; i < g_core.custom_command_count; ++i) {
    const CustomCommand custom = g_core.custom_commands[i];
    if (custom.name != name) continue;
    if (!custom.handler(custom.ctx, text, &args, &reply)) return DispatchResult::kUnknown;
    reply.finish();
    return reply.sent() ? DispatchResult::kReplied : DispatchResult::kNoReply;
  }
  return DispatchResult::kUnknown;
}

}  // namespace prometheus
