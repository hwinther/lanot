/*
 * PC test for the sensor state machines. From this directory:
 *   gcc -Wall -Wextra -I../main test_sensor_logic.c ../main/sensor_logic.c -o test_sensor_logic
 *   ./test_sensor_logic
 */
#include <stdio.h>

#include "sensor_logic.h"

#define S 1000000LL
#define HOLD (60 * S)

static int failures;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            failures++;                                                \
        }                                                              \
    } while (0)

static void test_level(void)
{
    sensor_state_t s;
    sensor_reset(&s, false);
    CHECK(sensor_update(SENSOR_LEVEL, &s, false, false, 0, HOLD) == ARM_HIGH);
    CHECK(!s.state);
    CHECK(sensor_update(SENSOR_LEVEL, &s, true, true, 1 * S, HOLD) == ARM_LOW);
    CHECK(s.state);
    /* Woke on the pin, but it had already changed back: nothing to report. */
    CHECK(sensor_update(SENSOR_LEVEL, &s, true, true, 2 * S, HOLD) == ARM_LOW);
    CHECK(s.state);
    CHECK(s.deadline_us == 0);
}

static void test_button(void)
{
    sensor_state_t s;
    sensor_reset(&s, false);
    CHECK(sensor_update(SENSOR_BUTTON, &s, false, false, 0, HOLD) == ARM_HIGH);
    CHECK(!s.state);

    /* Press: one flip, then wait for release. */
    CHECK(sensor_update(SENSOR_BUTTON, &s, true, true, 1 * S, HOLD) == ARM_LOW);
    CHECK(s.state);
    /* Heartbeat while still held: no second flip. */
    CHECK(sensor_update(SENSOR_BUTTON, &s, true, false, 2 * S, HOLD) == ARM_LOW);
    CHECK(s.state);
    /* Release: no flip. */
    CHECK(sensor_update(SENSOR_BUTTON, &s, false, true, 3 * S, HOLD) == ARM_HIGH);
    CHECK(s.state);

    /* Second press flips back. */
    CHECK(sensor_update(SENSOR_BUTTON, &s, true, true, 4 * S, HOLD) == ARM_LOW);
    CHECK(!s.state);
    CHECK(sensor_update(SENSOR_BUTTON, &s, false, true, 5 * S, HOLD) == ARM_HIGH);

    /* Tap so short the button is released before the pin is read. */
    CHECK(sensor_update(SENSOR_BUTTON, &s, false, true, 6 * S, HOLD) == ARM_HIGH);
    CHECK(s.state);

    /* Timer wake-up with the button untouched: nothing happens. */
    CHECK(sensor_update(SENSOR_BUTTON, &s, false, false, 7 * S, HOLD) == ARM_HIGH);
    CHECK(s.state);
}

static void test_button_held_at_power_on(void)
{
    sensor_state_t s;
    sensor_reset(&s, true);
    CHECK(sensor_update(SENSOR_BUTTON, &s, true, false, 0, HOLD) == ARM_LOW);
    CHECK(!s.state); /* not counted as a press */
    CHECK(sensor_update(SENSOR_BUTTON, &s, false, true, 1 * S, HOLD) == ARM_HIGH);
    CHECK(!s.state);
}

static void test_motion_single(void)
{
    sensor_state_t s;
    sensor_reset(&s, false);
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 0, HOLD) == ARM_HIGH);
    CHECK(!s.state && s.deadline_us == 0);

    /* Motion: on, PIR ignored for one hold period. */
    CHECK(sensor_update(SENSOR_MOTION, &s, true, true, 10 * S, HOLD) == ARM_NONE);
    CHECK(s.state && s.deadline_us == 70 * S);

    /* Heartbeat during hold: unchanged, even with the PIR high. */
    CHECK(sensor_update(SENSOR_MOTION, &s, true, false, 30 * S, HOLD) == ARM_NONE);
    CHECK(s.state && s.deadline_us == 70 * S);

    /* Hold over, PIR quiet: watch it for another period, still on. */
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 70 * S, HOLD) == ARM_HIGH);
    CHECK(s.state && s.deadline_us == 130 * S);

    /* Heartbeat during watch: unchanged. */
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 100 * S, HOLD) == ARM_HIGH);
    CHECK(s.state && s.deadline_us == 130 * S);

    /* Watch over with no motion: off. */
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 130 * S, HOLD) == ARM_HIGH);
    CHECK(!s.state && s.deadline_us == 0);
}

static void test_motion_continuous(void)
{
    sensor_state_t s;
    sensor_reset(&s, false);
    sensor_update(SENSOR_MOTION, &s, true, true, 0, HOLD);
    CHECK(s.state);

    /* PIR still high when the hold ends: straight into a new hold. */
    CHECK(sensor_update(SENSOR_MOTION, &s, true, false, 60 * S, HOLD) == ARM_NONE);
    CHECK(s.state && s.deadline_us == 120 * S);

    /* Hold ends quiet, then motion while watching: back to hold, still on. */
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 120 * S, HOLD) == ARM_HIGH);
    CHECK(sensor_update(SENSOR_MOTION, &s, true, true, 150 * S, HOLD) == ARM_NONE);
    CHECK(s.state && s.deadline_us == 210 * S);

    /* State never went off, so nothing was sent in between. */
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 210 * S, HOLD) == ARM_HIGH);
    CHECK(s.state);
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 270 * S, HOLD) == ARM_HIGH);
    CHECK(!s.state);

    /* And it starts over. */
    CHECK(sensor_update(SENSOR_MOTION, &s, true, true, 300 * S, HOLD) == ARM_NONE);
    CHECK(s.state && s.deadline_us == 360 * S);
}

static void test_motion_late_wakeup(void)
{
    /* The timer fired late (after both deadlines): hold must still be
     * followed by a full watch period before "off". */
    sensor_state_t s;
    sensor_reset(&s, false);
    sensor_update(SENSOR_MOTION, &s, true, true, 0, HOLD);
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 500 * S, HOLD) == ARM_HIGH);
    CHECK(s.state && s.deadline_us == 560 * S);
    CHECK(sensor_update(SENSOR_MOTION, &s, false, false, 560 * S, HOLD) == ARM_HIGH);
    CHECK(!s.state);
}

int main(void)
{
    test_level();
    test_button();
    test_button_held_at_power_on();
    test_motion_single();
    test_motion_continuous();
    test_motion_late_wakeup();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all sensor logic tests passed\n");
    return 0;
}
