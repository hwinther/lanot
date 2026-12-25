/*
 * BMP280 pressure and temperature sensor on I2C, the counterpart of pbmp280.py.
 *
 * Registers and the integer compensation formulas from the Bosch BMP280 datasheet (BST-BMP280-DS001), chapters 3.11.3
 * and 8.2. The settings are those of the bmp280.py that the Python version uses.
 */
#include <math.h>

#include "driver.h"

enum {
    REG_CALIBRATION = 0x88,
    REG_ID = 0xd0,
    REG_CONTROL = 0xf4,
    REG_CONFIG = 0xf5,
    REG_DATA = 0xf7,
    CONTROL_NORMAL = 0x2f, /* temperature once, pressure 4 times, all the time */
    CONFIG_FILTER = 0x0c,  /* filter over 8 measurements, 0.5 ms between them */
    FIRST_VALUE_MS = 14,   /* chapter 3.8.1: 13.3 ms at most with this oversampling */
};

typedef struct {
    lanot_i2c_t i2c;
    uint16_t t1;
    int16_t t[2]; /* dig_T2 and dig_T3 */
    uint16_t p1;
    int16_t p[10]; /* p[2] is dig_P2, and so on */
} bmp280_t;

static uint16_t little_endian(const uint8_t *data) {
    return (uint16_t)(data[1] << 8 | data[0]);
}

/* 64 bits, like the integers in Python: with a calibration that makes sense 32 are enough, but overflow is undefined in
 * C and the calibration comes from the bus. Right shifts of negative numbers round down with GCC, as in Python. */
static int32_t compensate_temperature(const bmp280_t *sensor, int32_t raw, int64_t *fine) {
    const int64_t t1 = sensor->t1;
    const int64_t var1 = (((raw >> 3) - t1 * 2) * sensor->t[0]) >> 11;
    const int64_t var2 = ((((raw >> 4) - t1) * ((raw >> 4) - t1) >> 12) * sensor->t[1]) >> 14;
    *fine = var1 + var2;
    return (int32_t)((*fine * 5 + 128) >> 8); /* hundredths of a degree */
}

static int32_t compensate_pressure(const bmp280_t *sensor, int32_t raw, int64_t fine) {
    const int16_t *p = sensor->p;
    int64_t var1 = (fine >> 1) - 64000;
    int64_t var2 = (((var1 >> 2) * (var1 >> 2)) >> 11) * p[6];
    var2 += var1 * p[5] * 2;
    var2 = (var2 >> 2) + p[4] * INT64_C(65536);
    var1 = (((p[3] * ((var1 >> 2) * (var1 >> 2)) >> 13) >> 3) + ((p[2] * var1) >> 1)) >> 18;
    var1 = ((32768 + var1) * sensor->p1) >> 15;
    if (var1 == 0) {
        return 0;
    }
    int64_t pressure = ((1048576 - (int64_t)raw) - (var2 >> 12)) * 3125;
    pressure = pressure < INT64_C(0x80000000) ? pressure * 2 / var1 : pressure / var1 * 2;
    var1 = (p[9] * (((pressure >> 3) * (pressure >> 3)) >> 13)) >> 12;
    var2 = ((pressure >> 2) * p[8]) >> 13;
    return (int32_t)(pressure + ((var1 + var2 + p[7]) >> 4)); /* Pa */
}

/* Temperature in degrees, pressure in Pa and altitude in metres, the last one for 1013.25 hPa at sea level. */
static lanot_err_t bmp280_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    const bmp280_t *sensor = (const bmp280_t *)lanot_node_ctx(node);
    /* in one transfer, so that all bytes are from the same measurement */
    uint8_t data[6];
    const lanot_err_t err = driver_i2c_read_register(&sensor->i2c, REG_DATA, data, sizeof data);
    if (err != LANOT_OK) {
        return err;
    }
    const int32_t raw_pressure = (int32_t)data[0] << 12 | (int32_t)data[1] << 4 | data[2] >> 4;
    const int32_t raw_temperature = (int32_t)data[3] << 12 | (int32_t)data[4] << 4 | data[5] >> 4;
    int64_t fine = 0;
    const int32_t temperature = compensate_temperature(sensor, raw_temperature, &fine);
    const int32_t pressure = compensate_pressure(sensor, raw_pressure, fine);
    if (pressure < 0) {
        return LANOT_FAIL;
    }
    const double altitude = 44330 * (1 - pow(pressure / 101325.0, 1 / 5.255));
    char text[3 * DRIVER_FIXED_SIZE];
    size_t length = driver_format_fixed(text, temperature, 100, 6);
    text[length++] = ' ';
    length += driver_format_fixed(text + length, pressure, 1, 6);
    text[length++] = ' ';
    driver_format_fixed(text + length, llrint(altitude * 1e6), 1000000, 6);
    lanot_reply_str(reply, text);
    return LANOT_OK;
}

static const lanot_command_t bmp280_commands[] = {
    {"value", "v", true, LANOT_OPEN, bmp280_value, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    LANOT_COMMAND_END,
};

static lanot_err_t bmp280_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    bmp280_t sensor;
    lanot_err_t err = driver_i2c_open(cfg, 0x76, 400000, &sensor.i2c);
    uint8_t id = 0;
    if (err == LANOT_OK) {
        err = driver_i2c_read_register(&sensor.i2c, REG_ID, &id, 1);
    }
    if (err != LANOT_OK) {
        return err;
    }
    /* 0x56 and 0x57 are samples. BME280 (0x60) has the same registers for these two values. */
    if (id != 0x56 && id != 0x57 && id != 0x58 && id != 0x60) {
        lanot_log(LANOT_LOG_WARN, "the device at the address of the BMP280 is something else");
        return LANOT_ERR_NO_RESPONSE;
    }

    uint8_t data[24];
    err = driver_i2c_read_register(&sensor.i2c, REG_CALIBRATION, data, sizeof data);
    static const uint8_t control[] = {REG_CONTROL, CONTROL_NORMAL};
    static const uint8_t config[] = {REG_CONFIG, CONFIG_FILTER};
    if (err == LANOT_OK) {
        err = lanot_i2c_write(&sensor.i2c, control, sizeof control);
    }
    if (err == LANOT_OK) {
        err = lanot_i2c_write(&sensor.i2c, config, sizeof config);
    }
    if (err != LANOT_OK) {
        return err;
    }
    sensor.t1 = little_endian(data);
    sensor.t[0] = (int16_t)little_endian(data + 2);
    sensor.t[1] = (int16_t)little_endian(data + 4);
    sensor.p1 = little_endian(data + 6);
    for (size_t i = 2; i < 10; ++i) {
        sensor.p[i] = (int16_t)little_endian(data + 4 + 2 * i);
    }
    lanot_delay_ms(FIRST_VALUE_MS);
    return driver_create(cfg, parent, &lanot_bmp280_module, &sensor, sizeof sensor, NULL);
}

const lanot_module_t lanot_bmp280_module = {
    "Bmp280", 1, LANOT_ABI_VERSION, bmp280_probe, driver_remove, bmp280_commands, driver_i2c_check,
};
