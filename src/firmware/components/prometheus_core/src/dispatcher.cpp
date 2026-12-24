#include "prometheus/dispatcher.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "core_state.hpp"

namespace prometheus {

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

DispatchResult Dispatcher::handle(const char* command, size_t length, const Args& args, Reply& reply) {
  if (length == 0) return DispatchResult::kIgnored;
  if (length >= kMaxCommandLine || memchr(command, '\0', length) != nullptr) return DispatchResult::kUnknown;
  char text[kMaxCommandLine];
  memcpy(text, command, length);
  text[length] = '\0';

  LockGuard guard(platform_);
  if (builtin(text, reply)) return DispatchResult::kReplied;

  const CommandEntry* entry = table().find_key(text, length);
  if (entry != nullptr) return run(*entry, args, reply);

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

  for (size_t i = 0; i < g_core.custom_command_count; ++i) {
    const CustomCommand custom = g_core.custom_commands[i];
    if (custom.handler(custom.ctx, text, &args, &reply)) {
      reply.finish();
      return reply.sent() ? DispatchResult::kReplied : DispatchResult::kNoReply;
    }
  }
  return DispatchResult::kUnknown;
}

}  // namespace prometheus
