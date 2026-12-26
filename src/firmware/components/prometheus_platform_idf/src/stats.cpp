#include "prometheus_idf/stats.hpp"

#include <cstring>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "prometheus/stats.hpp"
#include "sdkconfig.h"

// ESP8266 builds this file as well, see prometheus_platform_esp8266

namespace prometheus {

namespace {

StatsExtra g_extra = nullptr;

// Looking at the stacks turns interrupts off on ESP-IDF, for about a millisecond.
bool stats_command(void*, const char* command, const lanot_args_t*, lanot_reply_t* reply) {
  if (strcmp(command, "stats") != 0) return false;

  MemoryStats memory = {};
  memory.free = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  memory.lowest = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
#if CONFIG_IDF_TARGET_ESP8266
  memory.with_instruction_memory = heap_caps_get_free_size(MALLOC_CAP_32BIT);
#else
  memory.largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
#endif

  const UBaseType_t capacity = uxTaskGetNumberOfTasks() + 2;  // a task may start in the meantime
  auto* states = static_cast<TaskStatus_t*>(lanot_alloc(capacity * sizeof(TaskStatus_t)));
  auto* tasks = static_cast<TaskStats*>(lanot_alloc(capacity * sizeof(TaskStats)));
  UBaseType_t count = 0;  // no tasks in the answer when there is no memory to list them
  if (states != nullptr && tasks != nullptr) count = uxTaskGetSystemState(states, capacity, nullptr);
  for (UBaseType_t i = 0; i < count; ++i) tasks[i] = {states[i].pcTaskName, states[i].usStackHighWaterMark};
  write_stats(memory, tasks, count, *static_cast<Reply*>(reply), g_extra);
  lanot_free(tasks);
  lanot_free(states);
  return true;
}

}  // namespace

lanot_err_t register_stats_command(StatsExtra extra) {
  g_extra = extra;
  return lanot_custom_command_register("stats", LANOT_OPEN, stats_command, nullptr);
}

}  // namespace prometheus
