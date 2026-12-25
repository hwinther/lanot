/*
 * DS18S20, DS1822 and DS18B20 thermometers on 1-Wire, the counterpart of pds18x20.py.
 *
 * Commands and scratchpad layout from the Maxim DS18B20 and DS18S20 datasheets.
 */
#include <string.h>

#include "driver.h"

enum {
    MAX_DEVICES = LANOT_DS18X20_MAX_DEVICES,
    SKIP_ROM = 0xcc,
    MATCH_ROM = 0x55,
    CONVERT = 0x44,
    READ_SCRATCHPAD = 0xbe,
    CONVERSION_MS = LANOT_DS18X20_CONVERSION_MS, /* at 12 bits, the slowest and the default */
    FAMILY_DS18S20 = 0x10,
    FAMILY_DS1822 = 0x22,
    FAMILY_DS18B20 = 0x28,
};

typedef struct {
    int gpio;
    size_t count;
    uint8_t roms[MAX_DEVICES][8];
} ds18x20_t;

/* The thermometers on the line. The search in MicroPython takes the branches the other way around, and clients know the
 * thermometers by their place in the answer, so this goes from the last to the first. */
static lanot_err_t scan(ds18x20_t *line) {
    uint8_t roms[2 * MAX_DEVICES][8];
    size_t found = 0;
    const lanot_err_t err = lanot_onewire_scan(line->gpio, roms, 2 * MAX_DEVICES, &found);
    if (err != LANOT_OK) {
        return err;
    }
    line->count = 0;
    for (size_t i = found; i-- > 0 && line->count < MAX_DEVICES;) {
        const uint8_t family = roms[i][0];
        if (family == FAMILY_DS18S20 || family == FAMILY_DS1822 || family == FAMILY_DS18B20) {
            memcpy(line->roms[line->count++], roms[i], 8);
        }
    }
    return line->count > 0 ? LANOT_OK : LANOT_ERR_NO_RESPONSE;
}

static lanot_err_t convert(int gpio) {
    static const uint8_t command[] = {SKIP_ROM, CONVERT}; /* all of them at once */
    const lanot_err_t err = lanot_onewire_reset(gpio);
    return err == LANOT_OK ? lanot_onewire_write(gpio, command, sizeof command) : err;
}

/* *numerator / *denominator degrees */
static lanot_err_t read_temperature(int gpio, const uint8_t rom[8], int32_t *numerator, int32_t *denominator) {
    uint8_t command[10] = {MATCH_ROM};
    memcpy(command + 1, rom, 8);
    command[9] = READ_SCRATCHPAD;
    uint8_t data[9];
    lanot_err_t err = lanot_onewire_reset(gpio);
    if (err == LANOT_OK) {
        err = lanot_onewire_write(gpio, command, sizeof command);
    }
    if (err == LANOT_OK) {
        err = lanot_onewire_read(gpio, data, sizeof data);
    }
    if (err != LANOT_OK) {
        return err;
    }
    /* the configuration byte, or a constant on DS18S20, is never 0, so only zeros means a line that is stuck low */
    if (lanot_onewire_crc8(data, sizeof data) != 0 || (data[4] == 0 && data[5] == 0 && data[7] == 0)) {
        return LANOT_FAIL;
    }
    const int raw = (int16_t)(uint16_t)(data[1] << 8 | data[0]);
    if (rom[0] == FAMILY_DS18S20) {
        if (data[7] == 0) {
            return LANOT_FAIL;
        }
        /* half degrees, and the rest of the last one from the counter, as the datasheet describes:
         * whole - 0.25 + (per degree - remaining) / per degree */
        const int whole = (raw - (raw & 1)) / 2;
        *numerator = (4 * whole - 1) * data[7] + 4 * (data[7] - data[6]);
        *denominator = 4 * data[7];
    } else {
        *numerator = raw;
        *denominator = 16;
    }
    return LANOT_OK;
}

/* Four decimals each, with commas between them. One that does not answer is left out. */
static lanot_err_t ds18x20_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    const ds18x20_t *line = (const ds18x20_t *)lanot_node_ctx(node);
    char text[MAX_DEVICES * 12 + DRIVER_FIXED_SIZE];
    size_t length = 0;
    if (convert(line->gpio) == LANOT_OK) {
        lanot_delay_ms(CONVERSION_MS);
        for (size_t i = 0; i < line->count; ++i) {
            int32_t numerator = 0;
            int32_t denominator = 1;
            if (read_temperature(line->gpio, line->roms[i], &numerator, &denominator) == LANOT_OK) {
                if (length > 0) {
                    text[length++] = ',';
                }
                length += driver_format_fixed(text + length, numerator, denominator, 4);
            }
        }
    }
    lanot_reply_str(reply, length > 0 ? text : "timeout");
    return LANOT_OK;
}

lanot_err_t lanot_ds18x20_start(lanot_node_t *thermometers) {
    return convert(((const ds18x20_t *)lanot_node_ctx(thermometers))->gpio);
}

_Static_assert(LANOT_DS18X20_TEXT_SIZE >= DRIVER_FIXED_SIZE, "too small for a number");

lanot_err_t lanot_ds18x20_read(lanot_node_t *thermometers, size_t index, char text[LANOT_DS18X20_TEXT_SIZE]) {
    const ds18x20_t *line = (const ds18x20_t *)lanot_node_ctx(thermometers);
    if (index >= line->count) {
        return LANOT_ERR_NOT_FOUND;
    }
    int32_t numerator = 0;
    int32_t denominator = 1;
    const lanot_err_t err = read_temperature(line->gpio, line->roms[index], &numerator, &denominator);
    if (err == LANOT_OK) {
        driver_format_fixed(text, numerator, denominator, 4);
    }
    return err;
}

static const lanot_command_t ds18x20_commands[] = {
    {"value", "v", true, LANOT_OPEN, ds18x20_value, LANOT_READ, LANOT_TYPE_STRING, DRIVER_CELSIUS, NULL},
    LANOT_COMMAND_END,
};

/* Option: `pin`, such as ow0. */
static lanot_err_t ds18x20_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    ds18x20_t line = {0};
    lanot_err_t err = lanot_config_pin(cfg, "pin", &line.gpio);
    if (err == LANOT_OK) {
        err = lanot_onewire_open(line.gpio);
    }
    if (err == LANOT_OK) {
        err = scan(&line);
    }
    return err == LANOT_OK ? driver_create(cfg, parent, &lanot_ds18x20_module, &line, sizeof line, NULL) : err;
}

/* `rescan` also finds thermometers that were added to the line or taken off it. */
static lanot_err_t ds18x20_check(lanot_node_t *node) {
    return scan((ds18x20_t *)lanot_node_ctx(node));
}

const lanot_module_t lanot_ds18x20_module = {
    "Ds18x20", 1, LANOT_ABI_VERSION, ds18x20_probe, driver_remove, ds18x20_commands, ds18x20_check,
};
