/* What the drivers have in common. Drivers use this and lanot_core.h, and nothing from the chip or ESP-IDF. */
#ifndef LANOT_DRIVER_H
#define LANOT_DRIVER_H

#include "lanot/lanot_core.h"

/* What a small chip may want less of. Each can be replaced with a compile definition. */
#ifndef LANOT_DS18X20_MAX_DEVICES
#define LANOT_DS18X20_MAX_DEVICES 8 /* 8 bytes each in the node, and 28 on the stack during a command */
#endif
#ifndef LANOT_NEOPIXEL_MAX_COUNT
#define LANOT_NEOPIXEL_MAX_COUNT 1024 /* the highest `count`; 3 bytes each on the heap for those that are configured */
#endif
#ifndef LANOT_MAX7219_MAX_COUNT
#define LANOT_MAX7219_MAX_COUNT 32 /* the highest `count`; 8 bytes each, in the same way */
#endif

#define DRIVER_CELSIUS "\xc2\xb0" "C" /* two strings, or the C would belong to the number before it */

extern const lanot_module_t lanot_ads1115_module;
extern const lanot_module_t lanot_bmp280_module;
extern const lanot_module_t lanot_ccs811_module;
extern const lanot_module_t lanot_dht11_module;
extern const lanot_module_t lanot_dht22_module;
extern const lanot_module_t lanot_ds1307_module;
extern const lanot_module_t lanot_ds18x20_module;
extern const lanot_module_t lanot_hdc1080_module;
extern const lanot_module_t lanot_max7219_module;
extern const lanot_module_t lanot_nano_module;
extern const lanot_module_t lanot_neopixel_module;
extern const lanot_module_t lanot_ssd1306_module;

/* Creates the only node of a module instance, with a copy of `ctx`. *copy, which may be NULL, points to it. */
lanot_err_t driver_create(const lanot_config_t *cfg, lanot_node_t *parent, const lanot_module_t *module,
                          const void *ctx, size_t size, void **copy);
/* `remove` for a node from driver_create. */
void driver_remove(lanot_node_t *node);

/* Opens the I2C device of a module and checks that somebody answers at its address. */
lanot_err_t driver_i2c_open(const lanot_config_t *cfg, uint8_t address, uint32_t hz, lanot_i2c_t *device);
/* `check` for a node whose context starts with its lanot_i2c_t. */
lanot_err_t driver_i2c_check(lanot_node_t *node);
lanot_err_t driver_i2c_read_register(const lanot_i2c_t *device, uint8_t reg, uint8_t *data, size_t length);

/* An optional integer option or argument: *value is left alone when it is missing, and has to be within the limits. */
lanot_err_t driver_config_int(const lanot_config_t *cfg, const char *key, int32_t min, int32_t max, int32_t *value);
lanot_err_t driver_args_int(const lanot_args_t *args, const char *key, int32_t min, int32_t max, int32_t *value);

/*
 * Writes numerator / denominator with a fixed number of decimals, as %.*f does with the same value, and returns the
 * length. With integers, because the printf of some chips has no floating point. The denominator is positive, and the
 * numerator times 10^decimals has to fit in 63 bits. DRIVER_FIXED_SIZE is enough for any result.
 */
#define DRIVER_FIXED_SIZE 32
size_t driver_format_fixed(char *text, int64_t numerator, int64_t denominator, int decimals);

/*
 * Text as FrameBuffer.text() in MicroPython draws it: characters of 8 by 8 pixels, with (x, y) at the top left. What
 * falls outside is left out, and there is no line wrap. A byte that is not printable ASCII gets the box at the end of the
 * font, so a letter outside ASCII becomes two or more boxes.
 */
typedef void (*driver_pixel_t)(void *ctx, int x, int y);
void driver_draw_text(const char *text, int32_t x, int32_t y, int width, int height, driver_pixel_t set, void *ctx);

/* 32 to 127. Eight columns per character, the leftmost first, with the top pixel in the lowest bit. */
extern const uint8_t driver_font8x8[96][8];

#endif
