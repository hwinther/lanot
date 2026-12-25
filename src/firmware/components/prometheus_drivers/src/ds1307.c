/*
 * DS1307 real-time clock on I2C, the counterpart of pds1307.py.
 *
 * Registers from the Maxim DS1307 datasheet: 0 to 6 are seconds, minutes, hours, weekday, day, month and year in BCD.
 * Bit 7 of the seconds stops the clock.
 */
#include <stdio.h>
#include <string.h>

#include "driver.h"

typedef struct {
    lanot_i2c_t i2c;
} ds1307_t;

static uint8_t to_bcd(int value) {
    return (uint8_t)(value / 10 << 4 | value % 10);
}

static int from_bcd(uint8_t value) {
    return (value >> 4) * 10 + (value & 0x0f);
}

/* A number up to `end`, and what comes after it. */
static bool parse_part(const char **text, char end, int min, int max, int *value) {
    int number = 0;
    int digits = 0;
    const char *p = *text;
    for (; *p >= '0' && *p <= '9' && digits < 4; ++p, ++digits) {
        number = number * 10 + (*p - '0');
    }
    if (digits == 0 || *p != end || number < min || number > max) {
        return false;
    }
    *text = p + 1;
    *value = number;
    return true;
}

/* 2018-09-28T18:33:35Z, with or without zeros in front. */
static lanot_err_t set_time(const ds1307_t *clock, const char *text) {
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (!parse_part(&text, '-', 2000, 2099, &year) || !parse_part(&text, '-', 1, 12, &month) ||
        !parse_part(&text, 'T', 1, 31, &day) || !parse_part(&text, ':', 0, 23, &hour) ||
        !parse_part(&text, ':', 0, 59, &minute) || !parse_part(&text, 'Z', 0, 59, &second) || *text != '\0') {
        return LANOT_ERR_INVALID_ARG;
    }
    /* The weekday is always 1, as in the Python version; nothing reads it. A second without bit 7 starts the clock. */
    const uint8_t data[] = {
        0, to_bcd(second), to_bcd(minute), to_bcd(hour), 1, to_bcd(day), to_bcd(month), to_bcd(year - 2000),
    };
    return lanot_i2c_write(&clock->i2c, data, sizeof data);
}

/* Sets the clock when `value` looks like a time, and answers with what the clock says. */
static lanot_err_t ds1307_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    const ds1307_t *clock = (const ds1307_t *)lanot_node_ctx(node);
    const char *value = lanot_args_str(args, "value");
    lanot_err_t err = LANOT_OK;
    if (value != NULL && strchr(value, 'T') != NULL && strchr(value, 'Z') != NULL) {
        err = set_time(clock, value);
    }
    uint8_t data[7];
    if (err == LANOT_OK) {
        err = driver_i2c_read_register(&clock->i2c, 0, data, sizeof data);
    }
    if (err != LANOT_OK) {
        return err;
    }
    char text[32];
    snprintf(text, sizeof text, "%d-%d-%dT%02d:%02d:%02dZ", from_bcd(data[6]) + 2000, from_bcd(data[5]),
             from_bcd(data[4]), from_bcd(data[2]), from_bcd(data[1]), from_bcd(data[0] & 0x7f));
    lanot_reply_str(reply, text);
    return LANOT_OK;
}

static const lanot_arg_t value_args[] = {
    {"value", LANOT_TYPE_STRING, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t ds1307_commands[] = {
    {"value", "v", true, LANOT_SIGNED_ARGS, ds1307_value, LANOT_WRITE, LANOT_TYPE_STRING, NULL, value_args},
    LANOT_COMMAND_END,
};

/* 100 kHz is the most that it can do. */
static lanot_err_t ds1307_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    ds1307_t clock;
    const lanot_err_t err = driver_i2c_open(cfg, 0x68, 100000, &clock.i2c);
    return err == LANOT_OK ? driver_create(cfg, parent, &lanot_ds1307_module, &clock, sizeof clock, NULL) : err;
}

const lanot_module_t lanot_ds1307_module = {
    "DS1307", 1, LANOT_ABI_VERSION, ds1307_probe, driver_remove, ds1307_commands, driver_i2c_check,
};
