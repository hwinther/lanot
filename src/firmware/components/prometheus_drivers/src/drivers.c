#include <string.h>

#include "driver.h"
#include "lanot/lanot_drivers.h"

lanot_err_t lanot_drivers_register(void) {
    static const lanot_module_t *const modules[] = {
        &lanot_ads1115_module, &lanot_bmp280_module,  &lanot_ccs811_module,   &lanot_dht11_module,
        &lanot_dht22_module,   &lanot_ds1307_module,  &lanot_ds18x20_module,  &lanot_hdc1080_module,
        &lanot_max7219_module, &lanot_nano_module,    &lanot_neopixel_module, &lanot_ssd1306_module,
    };
    lanot_err_t result = LANOT_OK;
    for (size_t i = 0; i < sizeof modules / sizeof modules[0]; ++i) {
        const lanot_err_t err = lanot_module_register(modules[i]);
        if (result == LANOT_OK) {
            result = err;
        }
    }
    return result;
}

lanot_err_t driver_create(const lanot_config_t *cfg, lanot_node_t *parent, const lanot_module_t *module,
                          const void *ctx, size_t size, void **copy) {
    void *memory = lanot_alloc(size);
    if (memory == NULL) {
        return LANOT_ERR_NO_MEM;
    }
    memcpy(memory, ctx, size);
    const lanot_err_t err =
        lanot_node_create(parent, module, lanot_config_name(cfg), lanot_config_prefix(cfg), memory, NULL);
    if (err != LANOT_OK) {
        lanot_free(memory);
        return err;
    }
    if (copy != NULL) {
        *copy = memory;
    }
    return LANOT_OK;
}

void driver_remove(lanot_node_t *node) {
    lanot_free(lanot_node_ctx(node));
}

lanot_err_t driver_i2c_open(const lanot_config_t *cfg, uint8_t address, uint32_t hz, lanot_i2c_t *device) {
    const lanot_err_t err = lanot_i2c_open(cfg, address, hz, device);
    return err == LANOT_OK ? lanot_i2c_probe(device) : err;
}

lanot_err_t driver_i2c_check(lanot_node_t *node) {
    return lanot_i2c_probe((const lanot_i2c_t *)lanot_node_ctx(node));
}

lanot_err_t driver_i2c_read_register(const lanot_i2c_t *device, uint8_t reg, uint8_t *data, size_t length) {
    return lanot_i2c_write_read(device, &reg, 1, data, length);
}

static lanot_err_t optional_int(lanot_err_t err, int32_t number, int32_t min, int32_t max, int32_t *value) {
    if (err == LANOT_ERR_NOT_FOUND) {
        return LANOT_OK;
    }
    if (err != LANOT_OK) {
        return err;
    }
    if (number < min || number > max) {
        return LANOT_ERR_INVALID_ARG;
    }
    *value = number;
    return LANOT_OK;
}

lanot_err_t driver_config_int(const lanot_config_t *cfg, const char *key, int32_t min, int32_t max, int32_t *value) {
    int32_t number = 0;
    const lanot_err_t err = lanot_config_int(cfg, key, &number);
    return optional_int(err, number, min, max, value);
}

lanot_err_t driver_args_int(const lanot_args_t *args, const char *key, int32_t min, int32_t max, int32_t *value) {
    int32_t number = 0;
    const lanot_err_t err = lanot_args_int(args, key, &number);
    return optional_int(err, number, min, max, value);
}

size_t driver_format_fixed(char *text, int64_t numerator, int64_t denominator, int decimals) {
    uint64_t value = numerator < 0 ? 0 - (uint64_t)numerator : (uint64_t)numerator;
    const uint64_t divisor = (uint64_t)denominator;
    for (int i = 0; i < decimals; ++i) {
        value *= 10;
    }
    const uint64_t rest = value % divisor;
    value /= divisor;
    /* to the nearest, and to the even one when it is exactly between two */
    if (rest > divisor - rest || (rest == divisor - rest && (value & 1) != 0)) {
        ++value;
    }
    char digits[DRIVER_FIXED_SIZE];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
        if ((int)count == decimals) {
            digits[count++] = '.';
            if (value == 0) {
                digits[count++] = '0';
            }
        }
    } while (value != 0 || (int)count < decimals);
    size_t length = 0;
    if (numerator < 0) {
        text[length++] = '-';
    }
    while (count > 0) {
        text[length++] = digits[--count];
    }
    text[length] = '\0';
    return length;
}

void driver_draw_text(const char *text, int32_t x, int32_t y, int width, int height, driver_pixel_t set, void *ctx) {
    /* 64 bits, because a client can ask for any position */
    int64_t left = x;
    for (; *text != '\0' && left < width; ++text, left += 8) {
        const unsigned char code = (unsigned char)*text;
        const uint8_t *glyph = driver_font8x8[code < 32 || code > 127 ? 127 - 32 : code - 32];
        for (int column = 0; column < 8; ++column) {
            /* once, because reading a byte from flash is slow on ESP8266 */
            const uint8_t pixels = glyph[column];
            for (int row = 0; row < 8; ++row) {
                const int64_t px = left + column;
                const int64_t py = (int64_t)y + row;
                if ((pixels >> row & 1) != 0 && px >= 0 && px < width && py >= 0 && py < height) {
                    set(ctx, (int)px, (int)py);
                }
            }
        }
    }
}
