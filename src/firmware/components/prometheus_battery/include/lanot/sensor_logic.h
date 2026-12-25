/*
 * Per-sensor state machines. Pure logic with no ESP-IDF dependencies, so it
 * can be compiled and tested on a PC.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SENSOR_LEVEL,  /* state follows the pin (door contact, toggle switch) */
    SENSOR_MOTION, /* PIR: "on" at first motion, "off" after a quiet period */
    SENSOR_BUTTON, /* momentary push button: state flips on each press */
} sensor_kind_t;

/* How the pin should wake the chip from the next deep sleep. */
typedef enum {
    ARM_NONE, /* ignore the pin */
    ARM_HIGH, /* wake when it goes high */
    ARM_LOW,  /* wake when it goes low */
} arm_t;

typedef enum {
    MOTION_IDLE,  /* no motion; waiting for the PIR */
    MOTION_HOLD,  /* motion reported; PIR ignored until the deadline */
    MOTION_WATCH, /* PIR armed again; "off" if it stays quiet until the deadline */
} motion_phase_t;

/* Kept in RTC memory so it survives deep sleep. */
typedef struct {
    bool state;          /* logical state reported to the bridge */
    bool button_down;    /* SENSOR_BUTTON: pin level at the previous wake-up */
    uint8_t phase;       /* SENSOR_MOTION: motion_phase_t */
    int64_t deadline_us; /* SENSOR_MOTION: next time to wake up, 0 = none */
} sensor_state_t;

/* Call once after power-on, with the current pin level. */
void sensor_reset(sensor_state_t *s, bool level);

/*
 * Call once per wake-up.
 *   level   current pin level
 *   woke    this pin caused the wake-up (it may already have changed back)
 *   now_us  current time
 *   hold_us SENSOR_MOTION quiet period
 * Updates s->state and s->deadline_us, and returns how to arm the pin.
 */
arm_t sensor_update(sensor_kind_t kind, sensor_state_t *s, bool level, bool woke, int64_t now_us, int64_t hold_us);

#ifdef __cplusplus
}
#endif
