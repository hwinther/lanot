/*
 * ADS1115 analog input on I2C, 4 channels, the counterpart of pads1115.py.
 *
 * Registers from the Texas Instruments ADS1115 datasheet (SBAS444): 0 is the last conversion, 1 the configuration.
 */
#include <stdio.h>

#include "driver.h"

enum {
    REG_CONVERSION = 0,
    REG_CONFIG = 1,
    CONFIG_START = 0x8000,   /* reads as 1 when no conversion is running */
    CONFIG_SINGLE = 0x4000,  /* channel 0 against ground; the channel is 2 bits from bit 12 */
    CONFIG_4V = 0x0200,      /* 32767 is 4.096 V, as in the Python version */
    CONFIG_ONE_SHOT = 0x0100,
    CONFIG_128SPS = 0x0080,
    CONFIG_NO_ALERT = 0x0003,
    CONVERSION_MS = 9,       /* 1/128 s, plus the 10% that the clock may be slow and the time to wake up */
    EXTRA_TRIES = 5,
};

typedef struct {
    lanot_i2c_t i2c;
} ads1115_t;

static lanot_err_t convert(const ads1115_t *adc, int channel, int *value) {
    const uint16_t config = (uint16_t)(CONFIG_START | CONFIG_SINGLE | channel << 12 | CONFIG_4V | CONFIG_ONE_SHOT |
                                       CONFIG_128SPS | CONFIG_NO_ALERT);
    const uint8_t command[] = {REG_CONFIG, (uint8_t)(config >> 8), (uint8_t)config};
    lanot_err_t err = lanot_i2c_write(&adc->i2c, command, sizeof command);
    if (err != LANOT_OK) {
        return err;
    }
    lanot_delay_ms(CONVERSION_MS);
    uint8_t data[2];
    for (int i = 0; i <= EXTRA_TRIES; ++i) {
        err = driver_i2c_read_register(&adc->i2c, REG_CONFIG, data, sizeof data);
        if (err != LANOT_OK) {
            return err;
        }
        if ((data[0] & (CONFIG_START >> 8)) != 0) {
            err = driver_i2c_read_register(&adc->i2c, REG_CONVERSION, data, sizeof data);
            *value = (int16_t)(uint16_t)(data[0] << 8 | data[1]);
            return err;
        }
        lanot_delay_ms(1);
    }
    return LANOT_ERR_TIMEOUT;
}

/* One channel, or all four with a space between them. */
static lanot_err_t ads1115_read(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    const ads1115_t *adc = (const ads1115_t *)lanot_node_ctx(node);
    int32_t channel = -1;
    lanot_err_t err = driver_args_int(args, "channel", 0, 3, &channel);
    int values[4] = {0};
    const int first = channel < 0 ? 0 : (int)channel;
    const int last = channel < 0 ? 3 : (int)channel;
    for (int i = first; i <= last && err == LANOT_OK; ++i) {
        err = convert(adc, i, &values[i]);
    }
    if (err != LANOT_OK) {
        return err;
    }
    char text[32];
    if (channel < 0) {
        snprintf(text, sizeof text, "%d %d %d %d", values[0], values[1], values[2], values[3]);
    } else {
        snprintf(text, sizeof text, "%d", values[channel]);
    }
    lanot_reply_str(reply, text);
    return LANOT_OK;
}

static const lanot_arg_t read_args[] = {
    {"channel", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t ads1115_commands[] = {
    {"read", "v", true, LANOT_OPEN, ads1115_read, LANOT_READ, LANOT_TYPE_STRING, NULL, read_args},
    LANOT_COMMAND_END,
};

static lanot_err_t ads1115_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    ads1115_t adc;
    const lanot_err_t err = driver_i2c_open(cfg, 0x48, 400000, &adc.i2c);
    return err == LANOT_OK ? driver_create(cfg, parent, &lanot_ads1115_module, &adc, sizeof adc, NULL) : err;
}

const lanot_module_t lanot_ads1115_module = {
    "ADS1115", 1, LANOT_ABI_VERSION, ads1115_probe, driver_remove, ads1115_commands, driver_i2c_check,
};
