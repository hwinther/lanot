/*
 * HDC1080 humidity and temperature sensor on I2C, the counterpart of phdc1080.py.
 *
 * Registers and formulas from the Texas Instruments HDC1080 datasheet (SNAS672).
 */
#include <string.h>

#include "driver.h"

_Static_assert(LANOT_HDC1080_TEXT_SIZE >= DRIVER_FIXED_SIZE, "a value has to fit");

enum {
    REG_TEMPERATURE = 0x00, /* humidity follows in 0x01 */
    REG_CONFIG = 0x02,
    REG_DEVICE = 0xff,
    CONFIG_BOTH = 0x10,     /* upper byte: one trigger measures both, at 14 bits */
    CONVERSION_MS = 15,     /* 6.35 ms for temperature and 6.5 ms for humidity */
};

typedef struct {
    lanot_i2c_t i2c;
} hdc1080_t;

lanot_err_t lanot_hdc1080_read(lanot_node_t *node, int decimals, char temperature[LANOT_HDC1080_TEXT_SIZE],
                               char humidity[LANOT_HDC1080_TEXT_SIZE]) {
    const hdc1080_t *sensor = (const hdc1080_t *)lanot_node_ctx(node);
    /* Setting the pointer starts the measurement. A read before it is ready is not acknowledged. */
    const uint8_t reg = REG_TEMPERATURE;
    lanot_err_t err = lanot_i2c_write(&sensor->i2c, &reg, 1);
    uint8_t data[4];
    if (err == LANOT_OK) {
        lanot_delay_ms(CONVERSION_MS);
        err = lanot_i2c_read(&sensor->i2c, data, sizeof data);
    }
    if (err != LANOT_OK) {
        return err;
    }
    /* raw / 65536 * 165 - 40 degrees, and raw / 65536 * 100 percent */
    driver_format_fixed(temperature, (data[0] << 8 | data[1]) * INT64_C(165) - 40 * 65536, 65536, decimals);
    driver_format_fixed(humidity, (data[2] << 8 | data[3]) * INT64_C(100), 65536, decimals);
    return LANOT_OK;
}

/* Temperature in degrees and relative humidity in percent. */
static lanot_err_t hdc1080_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    char temperature[LANOT_HDC1080_TEXT_SIZE];
    char humidity[LANOT_HDC1080_TEXT_SIZE];
    const lanot_err_t err = lanot_hdc1080_read(node, 6, temperature, humidity);
    if (err != LANOT_OK) {
        return err;
    }
    lanot_reply_begin(reply);
    lanot_reply_write(reply, temperature, strlen(temperature));
    lanot_reply_write(reply, " ", 1);
    lanot_reply_write(reply, humidity, strlen(humidity));
    lanot_reply_end(reply);
    return LANOT_OK;
}

static const lanot_command_t hdc1080_commands[] = {
    {"value", "v", true, LANOT_OPEN, hdc1080_value, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    LANOT_COMMAND_END,
};

static lanot_err_t hdc1080_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    hdc1080_t sensor;
    lanot_err_t err = driver_i2c_open(cfg, 0x40, 400000, &sensor.i2c);
    uint8_t id[2] = {0};
    if (err == LANOT_OK) {
        err = driver_i2c_read_register(&sensor.i2c, REG_DEVICE, id, sizeof id);
    }
    if (err != LANOT_OK) {
        return err;
    }
    /* INA219, Si7021 and HTU21D have the same address. HDC1000 (0x1000) works the same way. */
    if (id[0] != 0x10 || (id[1] != 0x50 && id[1] != 0x00)) {
        lanot_log(LANOT_LOG_WARN, "the device at the address of the HDC1080 is something else");
        return LANOT_ERR_NO_RESPONSE;
    }
    static const uint8_t config[] = {REG_CONFIG, CONFIG_BOTH, 0};
    err = lanot_i2c_write(&sensor.i2c, config, sizeof config);
    return err == LANOT_OK ? driver_create(cfg, parent, &lanot_hdc1080_module, &sensor, sizeof sensor, NULL) : err;
}

const lanot_module_t lanot_hdc1080_module = {
    "Hdc1080", 1, LANOT_ABI_VERSION, hdc1080_probe, driver_remove, hdc1080_commands, driver_i2c_check,
};
