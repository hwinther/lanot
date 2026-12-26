#include "prometheus/stats.hpp"

#include <cstdio>

namespace prometheus {

void write_stats(const MemoryStats& memory, const TaskStats* tasks, size_t count, Reply& reply,
                 StatsExtra extra) {
  char text[80];
  const auto number = [&](const char* before, size_t value, const char* after) {
    snprintf(text, sizeof text, "%s%u%s", before, static_cast<unsigned>(value), after);
    reply.write(text);
  };
  reply.begin_string();
  number("", memory.free, " free, ");
  number("", memory.lowest, " lowest");
  if (memory.largest_block != 0) number(", ", memory.largest_block, " largest block");
  if (memory.with_instruction_memory != 0) number(", ", memory.with_instruction_memory, " with instruction memory");
  for (size_t i = 0; i < count; ++i) {
    snprintf(text, sizeof text, "%s%.*s %u", i == 0 ? "; unused stack: " : ", ", static_cast<int>(kMaxTaskName),
             tasks[i].name, static_cast<unsigned>(tasks[i].unused_stack));
    reply.write(text);
  }
  if (extra != nullptr) extra(&reply);
  reply.end_string();
}

}  // namespace prometheus
