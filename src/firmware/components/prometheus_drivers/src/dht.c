/*
 * DHT11 and DHT22 (AM2302) temperature and humidity sensors, the counterpart of dht11.py and dht22.py.
 *
 * The sensor answers a low pulse with 80 us low, 80 us high, and 40 bits of 50 us low followed by 26 to 28 us high for a
 * 0 and 70 us high for a 1 (Aosong datasheets for DHT11 and AM2302). The start pulse of 18 ms and the limit of 48 us
 * between 0 and 1 are those of drivers/dht/dht.c in MicroPython.
 */
#include <string.h>

#include "driver.h"

enum {
    START_LOW_MS = 18,
    ONE_MIN_US = 49,
    BIT_MAX_US = 100,
    /* the datasheets ask for 1 s between measurements with DHT11, and 2 s with DHT22 */
    FRESH_MS = 2000,
};

typedef struct {
    int gpio;
    bool dht22;
    uint8_t data[5];
    uint32_t measured_at;
} dht_t;

/* The last 40 high pulses that are followed by a low one. Counting from the end makes it unimportant whether the edges
 * before the first bit were recorded. */
static bool decode(const uint16_t *lengths, size_t count, uint8_t data[5]) {
    const size_t highs = count / 2; /* a high level at the end was not finished */
    if (highs < 41) {
        return false; /* 40 bits, and the 80 us before them */
    }
    memset(data, 0, 5);
    for (size_t bit = 0; bit < 40; ++bit) {
        const uint16_t length = lengths[2 * (highs - 40 + bit)];
        if (length > BIT_MAX_US) {
            return false;
        }
        data[bit / 8] = (uint8_t)(data[bit / 8] << 1 | (length >= ONE_MIN_US ? 1 : 0));
    }
    return (uint8_t)(data[0] + data[1] + data[2] + data[3]) == data[4];
}

/* An old value stays when it fails. */
static lanot_err_t measure(dht_t *dht) {
    uint16_t lengths[96];
    size_t count = 0;
    const lanot_err_t err = lanot_pulse_read(dht->gpio, START_LOW_MS, lengths, sizeof lengths / sizeof lengths[0], &count);
    if (err != LANOT_OK) {
        return err;
    }
    if (count < 2) {
        return LANOT_ERR_NO_RESPONSE;
    }
    uint8_t data[5];
    if (!decode(lengths, count, data)) {
        return LANOT_FAIL;
    }
    memcpy(dht->data, data, sizeof data);
    dht->measured_at = lanot_millis();
    return LANOT_OK;
}

/* In tenths. DHT11 only shows whole numbers, as in MicroPython; the tenths that newer ones send are left out. */
static int humidity_of(const dht_t *dht) {
    return dht->dht22 ? dht->data[0] << 8 | dht->data[1] : dht->data[0] * 10;
}

static int temperature_of(const dht_t *dht) {
    if (!dht->dht22) {
        return dht->data[2] * 10;
    }
    const int tenths = (dht->data[2] & 0x7f) << 8 | dht->data[3];
    return (dht->data[2] & 0x80) != 0 ? -tenths : tenths;
}

static void reply_tenths(const dht_t *dht, int tenths, lanot_reply_t *reply) {
    if (dht->dht22) {
        lanot_reply_float(reply, tenths / 10.0);
    } else {
        lanot_reply_int(reply, tenths / 10);
    }
}

static lanot_err_t dht_measure(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    (void)reply;
    (void)measure((dht_t *)lanot_node_ctx(node)); /* temperature and humidity then give the previous values */
    return LANOT_OK;
}

static lanot_err_t dht_temperature(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    const dht_t *dht = (const dht_t *)lanot_node_ctx(node);
    reply_tenths(dht, temperature_of(dht), reply);
    return LANOT_OK;
}

static lanot_err_t dht_humidity(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    const dht_t *dht = (const dht_t *)lanot_node_ctx(node);
    reply_tenths(dht, humidity_of(dht), reply);
    return LANOT_OK;
}

static size_t format_tenths(const dht_t *dht, int tenths, char *text) {
    char digits[8];
    size_t count = 0;
    size_t length = 0;
    unsigned value = (unsigned)(tenths < 0 ? -tenths : tenths);
    if (dht->dht22) {
        digits[count++] = (char)('0' + value % 10);
        digits[count++] = '.';
    }
    value /= 10;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    if (tenths < 0) {
        text[length++] = '-';
    }
    while (count > 0) {
        text[length++] = digits[--count];
    }
    return length;
}

/* Temperature and humidity, for example 23c40. */
static lanot_err_t dht_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    dht_t *dht = (dht_t *)lanot_node_ctx(node);
    if (measure(dht) != LANOT_OK) {
        lanot_reply_str(reply, "timeout");
        return LANOT_OK;
    }
    char text[24];
    size_t length = format_tenths(dht, temperature_of(dht), text);
    text[length++] = 'c';
    length += format_tenths(dht, humidity_of(dht), text + length);
    text[length] = '\0';
    lanot_reply_str(reply, text);
    return LANOT_OK;
}

static const lanot_command_t dht11_commands[] = {
    {"measure", "m", false, dht_measure, LANOT_ACTION, LANOT_TYPE_NONE, NULL, NULL},
    {"temperature", "t", true, dht_temperature, LANOT_READ, LANOT_TYPE_INT, DRIVER_CELSIUS, NULL},
    {"humidity", "h", true, dht_humidity, LANOT_READ, LANOT_TYPE_INT, "%", NULL},
    {"value", "v", true, dht_value, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    LANOT_COMMAND_END,
};

static const lanot_command_t dht22_commands[] = {
    {"measure", "m", false, dht_measure, LANOT_ACTION, LANOT_TYPE_NONE, NULL, NULL},
    {"temperature", "t", true, dht_temperature, LANOT_READ, LANOT_TYPE_FLOAT, DRIVER_CELSIUS, NULL},
    {"humidity", "h", true, dht_humidity, LANOT_READ, LANOT_TYPE_FLOAT, "%", NULL},
    {"value", "v", true, dht_value, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    LANOT_COMMAND_END,
};

/* There is nothing to detect but an answer. The sensor may be busy or the line disturbed, so it gets a second chance. */
static lanot_err_t detect(dht_t *dht) {
    lanot_err_t err = measure(dht);
    if (err == LANOT_ERR_NO_RESPONSE || err == LANOT_FAIL) {
        lanot_delay_ms(FRESH_MS / 2);
        err = measure(dht);
    }
    return err;
}

/* Option: `pin`, such as dht0. */
static lanot_err_t dht_probe(const lanot_config_t *cfg, lanot_node_t *parent, const lanot_module_t *module, bool dht22) {
    dht_t dht = {.dht22 = dht22};
    lanot_err_t err = lanot_config_pin(cfg, "pin", &dht.gpio);
    if (err == LANOT_OK) {
        err = detect(&dht);
        if (err == LANOT_FAIL) {
            lanot_log(LANOT_LOG_WARN, "a DHT sensor answers, but not as it should; is it the right type?");
        }
    }
    return err == LANOT_OK ? driver_create(cfg, parent, module, &dht, sizeof dht, NULL) : err;
}

static lanot_err_t dht_check(lanot_node_t *node) {
    dht_t *dht = (dht_t *)lanot_node_ctx(node);
    /* it does not answer when it is asked too often */
    return lanot_millis() - dht->measured_at < FRESH_MS ? LANOT_OK : detect(dht);
}

static lanot_err_t dht11_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    return dht_probe(cfg, parent, &lanot_dht11_module, false);
}

static lanot_err_t dht22_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    return dht_probe(cfg, parent, &lanot_dht22_module, true);
}

const lanot_module_t lanot_dht11_module = {
    "Dht11", 1, LANOT_ABI_VERSION, dht11_probe, driver_remove, dht11_commands, dht_check,
};

const lanot_module_t lanot_dht22_module = {
    "Dht22", 1, LANOT_ABI_VERSION, dht22_probe, driver_remove, dht22_commands, dht_check,
};
