#include "lanot/sensor_logic.h"

void sensor_reset(sensor_state_t *s, bool level)
{
    *s = (sensor_state_t){.button_down = level};
}

arm_t sensor_update(sensor_kind_t kind, sensor_state_t *s, bool level, bool woke, int64_t now_us, int64_t hold_us)
{
    switch (kind) {
    case SENSOR_BUTTON:
        /* A press is the pin going high since the last wake-up. `woke`
         * catches a tap so short the button is already released again. */
        if (!s->button_down && (level || woke)) {
            s->state = !s->state;
        }
        s->button_down = level;
        return level ? ARM_LOW : ARM_HIGH;

    case SENSOR_MOTION: {
        /*
         * A PIR retriggers every few seconds while someone moves. Waking for
         * each trigger would drain the battery, so after reporting motion
         * the pin is ignored for hold_us (HOLD), then watched for another
         * hold_us (WATCH). Motion while watching goes back to HOLD without
         * sending anything; a quiet WATCH reports "off". "Off" therefore
         * comes between one and two hold periods after the last motion.
         */
        bool motion = level || woke;
        if (s->phase == MOTION_HOLD && now_us >= s->deadline_us) {
            s->phase = MOTION_WATCH;
            s->deadline_us = now_us + hold_us;
        }
        if (s->phase != MOTION_HOLD && motion) {
            s->state = true;
            s->phase = MOTION_HOLD;
            s->deadline_us = now_us + hold_us;
        } else if (s->phase == MOTION_WATCH && now_us >= s->deadline_us) {
            s->state = false;
            s->phase = MOTION_IDLE;
            s->deadline_us = 0;
        }
        return s->phase == MOTION_HOLD ? ARM_NONE : ARM_HIGH;
    }

    case SENSOR_LEVEL:
    default:
        s->state = level;
        return level ? ARM_LOW : ARM_HIGH;
    }
}
