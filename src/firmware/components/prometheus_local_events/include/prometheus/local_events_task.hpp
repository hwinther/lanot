// Runs LocalEvents in a FreeRTOS task. Nothing else in this component needs FreeRTOS.
#pragma once

#include "prometheus/local_events.hpp"

namespace prometheus {

// `events` must live as long as the device: the task never ends. LANOT_ERR_NO_MEM when there is no memory for it.
lanot_err_t start_local_events_task(LocalEvents& events);

}  // namespace prometheus
