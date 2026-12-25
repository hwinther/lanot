#include "prometheus/local_events_task.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace prometheus {

namespace {

#ifndef LANOT_EVENTS_STACK
#define LANOT_EVENTS_STACK 4096
#endif
constexpr uint32_t kStack = LANOT_EVENTS_STACK;  // the commands of the drivers run on it
// Below the servers, so that a client that waits for the lock gets it first. The mutex raises the priority of this task
// while one waits.
constexpr UBaseType_t kPriority = tskIDLE_PRIORITY + 1;

// Not watched by the task watchdog. This task may have to wait longer than that for the lock, when a client sends many
// slow commands, and that is not a fault. If it hangs with the lock itself, the server task stops, and that is watched.
void events_task(void* argument) {
  LocalEvents& events = *static_cast<LocalEvents*>(argument);
  for (;;) vTaskDelay(pdMS_TO_TICKS(events.step()) + 1);  // at least that long, and never 0
}

}  // namespace

lanot_err_t start_local_events_task(LocalEvents& events) {
  const BaseType_t created = xTaskCreate(events_task, "events", kStack, &events, kPriority, nullptr);
  return created == pdPASS ? LANOT_OK : LANOT_ERR_NO_MEM;
}

}  // namespace prometheus
