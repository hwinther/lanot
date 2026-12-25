/*
 * CCS811 gas sensor on I2C, the counterpart of pccs811.py. Its WAKE pin has to be connected to ground.
 *
 * Registers from the ams CCS811 datasheet (DS000459) and the start-up sequence from its programming guide (AN000369).
 */
#include <stdio.h>

#include "driver.h"

enum {
    REG_STATUS = 0x00,
    REG_MODE = 0x01,
    REG_RESULT = 0x02,
    REG_ID = 0x20,
    REG_APP_START = 0xf4,
    HARDWARE_ID = 0x81,
    STATUS_FIRMWARE = 0x80,
    STATUS_APP_VALID = 0x10,
    STATUS_DATA_READY = 0x08,
    MODE_EVERY_SECOND = 0x18, /* and the interrupt pin, as in the Python version */
    APP_START_MS = 2,         /* 1 ms */
};

typedef struct {
    lanot_i2c_t i2c;
} ccs811_t;

/* CO2 equivalent in ppm and organic compounds in ppb. None when nothing was measured since the last time. */
static lanot_err_t ccs811_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    const ccs811_t *sensor = (const ccs811_t *)lanot_node_ctx(node);
    uint8_t status = 0;
    lanot_err_t err = driver_i2c_read_register(&sensor->i2c, REG_STATUS, &status, 1);
    if (err != LANOT_OK) {
        return err;
    }
    if ((status & STATUS_DATA_READY) == 0) {
        lanot_reply_none(reply);
        return LANOT_OK;
    }
    uint8_t data[4];
    err = driver_i2c_read_register(&sensor->i2c, REG_RESULT, data, sizeof data);
    if (err == LANOT_OK) {
        char text[16];
        snprintf(text, sizeof text, "%d %d", data[0] << 8 | data[1], data[2] << 8 | data[3]);
        lanot_reply_str(reply, text);
    }
    return err;
}

static const lanot_command_t ccs811_commands[] = {
    {"value", "v", true, LANOT_OPEN, ccs811_value, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    LANOT_COMMAND_END,
};

static lanot_err_t start(const lanot_i2c_t *i2c) {
    uint8_t id = 0;
    lanot_err_t err = driver_i2c_read_register(i2c, REG_ID, &id, 1);
    uint8_t status = 0;
    if (err == LANOT_OK) {
        err = driver_i2c_read_register(i2c, REG_STATUS, &status, 1);
    }
    if (err != LANOT_OK) {
        return err;
    }
    if (id != HARDWARE_ID) {
        lanot_log(LANOT_LOG_WARN, "the device at the address of the CCS811 is something else");
        return LANOT_ERR_NO_RESPONSE;
    }
    if ((status & STATUS_APP_VALID) == 0) {
        return LANOT_ERR_INVALID_STATE; /* no firmware in the sensor */
    }
    /* It keeps running when only the chip was reset, and this command is only for its boot loader. */
    if ((status & STATUS_FIRMWARE) == 0) {
        const uint8_t start_command = REG_APP_START;
        err = lanot_i2c_write(i2c, &start_command, 1);
        lanot_delay_ms(APP_START_MS);
    }
    static const uint8_t mode[] = {REG_MODE, MODE_EVERY_SECOND};
    return err == LANOT_OK ? lanot_i2c_write(i2c, mode, sizeof mode) : err;
}

static lanot_err_t ccs811_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    ccs811_t sensor;
    lanot_err_t err = driver_i2c_open(cfg, 0x5a, 100000, &sensor.i2c);
    if (err == LANOT_OK) {
        err = start(&sensor.i2c);
    }
    return err == LANOT_OK ? driver_create(cfg, parent, &lanot_ccs811_module, &sensor, sizeof sensor, NULL) : err;
}

const lanot_module_t lanot_ccs811_module = {
    "Ccs811", 1, LANOT_ABI_VERSION, ccs811_probe, driver_remove, ccs811_commands, driver_i2c_check,
};
