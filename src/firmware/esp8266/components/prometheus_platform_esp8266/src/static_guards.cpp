// Initialisation of function-local statics (`static Device device;` in a function), in place of the one in libstdc++.
//
// The compiler calls these three functions around the constructor of such an object. The ones in libstdc++ make their
// lock with pthread_once(), and pthread_once() in ESP8266_RTOS_SDK v3.4 never calls the function it is given. The lock
// is then never made, taking it fails, libstdc++ throws, and the device resets before app_main has done anything. Seen
// on a NodeMCU: `abort() was called` right after the first log lines, in a loop.
//
// These use FreeRTOS directly. One lock for all objects, held while a constructor runs; recursive, because a constructor
// may reach another static. CMakeLists.txt makes the linker take these before it looks in libstdc++.
#include <cxxabi.h>

#include <cstdint>
#include <cstdlib>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace {

SemaphoreHandle_t g_lock = nullptr;

// The guard is 8 bytes. The compiler reads the first to see whether the object is there; the second is ours.
uint8_t& constructed(__cxxabiv1::__guard* guard) { return reinterpret_cast<uint8_t*>(guard)[0]; }
uint8_t& in_progress(__cxxabiv1::__guard* guard) { return reinterpret_cast<uint8_t*>(guard)[1]; }

// Before the scheduler runs there is one thread of execution, and a lock cannot be taken.
bool tasks_run() { return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED; }

void lock() {
  if (!tasks_run()) return;
  if (g_lock == nullptr) {
    // Made outside the critical section, because making it allocates. If two tasks get here at once, one is deleted.
    const SemaphoreHandle_t made = xSemaphoreCreateRecursiveMutex();
    if (made == nullptr) abort();
    portENTER_CRITICAL();
    const bool first = g_lock == nullptr;
    if (first) g_lock = made;
    portEXIT_CRITICAL();
    if (!first) vSemaphoreDelete(made);
  }
  xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
}

void unlock() {
  if (tasks_run() && g_lock != nullptr) xSemaphoreGiveRecursive(g_lock);
}

}  // namespace

extern "C" {

// 1: the caller constructs the object, then calls release (or abort, if the constructor throws). 0: it is there.
int __cxa_guard_acquire(__cxxabiv1::__guard* guard) {
  lock();
  if (constructed(guard) != 0) {
    unlock();
    return 0;
  }
  if (in_progress(guard) != 0) abort();  // the constructor of this object reached itself
  in_progress(guard) = 1;
  return 1;
}

void __cxa_guard_release(__cxxabiv1::__guard* guard) {
  constructed(guard) = 1;
  in_progress(guard) = 0;
  unlock();
}

void __cxa_guard_abort(__cxxabiv1::__guard* guard) {
  in_progress(guard) = 0;
  unlock();
}

}  // extern "C"
