/*
 * A chain of 8x8 LED matrices with MAX7219, the counterpart of pmax7219.py. There is no way to tell if any are there.
 *
 * Registers from the Maxim MAX7219 datasheet. It takes 16 bits, the register first and the highest bit first, and reads
 * a bit when the clock goes up. All chips take their 16 bits when CS goes up. A clock of up to 10 MHz is allowed and there
 * is no lower limit, so this uses GPIO instead of an SPI controller: a chain of 4 needs 512 bits for a new picture.
 */
#include <string.h>

#include "driver.h"

enum {
    REG_ROW0 = 1,
    REG_DECODE = 9,
    REG_INTENSITY = 10,
    REG_SCAN_LIMIT = 11,
    REG_RUNNING = 12,
    REG_TEST = 15,
};

typedef struct {
    int clock;
    int data;
    int select;
    int count;
    uint8_t rows[]; /* 8 rows of `count` bytes, the leftmost pixel in the highest bit */
} max7219_t;

static lanot_err_t shift_out(const max7219_t *max, uint8_t byte) {
    lanot_err_t err = LANOT_OK;
    for (int bit = 7; bit >= 0 && err == LANOT_OK; --bit) {
        err = lanot_gpio_write(max->data, (byte >> bit & 1) != 0);
        if (err == LANOT_OK) {
            err = lanot_gpio_write(max->clock, true);
        }
        if (err == LANOT_OK) {
            err = lanot_gpio_write(max->clock, false);
        }
    }
    return err;
}

/* One register in all chips. `values` has one byte for each, or is NULL when they all get `value`. */
static lanot_err_t write_register(const max7219_t *max, uint8_t reg, const uint8_t *values, uint8_t value) {
    lanot_err_t err = lanot_gpio_write(max->select, false);
    for (int i = 0; i < max->count && err == LANOT_OK; ++i) {
        err = shift_out(max, reg);
        if (err == LANOT_OK) {
            err = shift_out(max, values != NULL ? values[i] : value);
        }
    }
    const lanot_err_t end = lanot_gpio_write(max->select, true);
    return err == LANOT_OK ? end : err;
}

static void set_pixel(void *ctx, int x, int y) {
    max7219_t *max = (max7219_t *)ctx;
    max->rows[y * max->count + x / 8] |= (uint8_t)(0x80u >> (x % 8));
}

static lanot_err_t write_text(max7219_t *max, const char *text, int32_t x, int32_t y, bool dark_background) {
    const size_t size = 8 * (size_t)max->count;
    memset(max->rows, 0, size);
    driver_draw_text(text, x, y, 8 * max->count, 8, set_pixel, max);
    if (!dark_background) {
        for (size_t i = 0; i < size; ++i) {
            max->rows[i] = (uint8_t)~max->rows[i];
        }
    }
    lanot_err_t err = LANOT_OK;
    for (int row = 0; row < 8 && err == LANOT_OK; ++row) {
        err = write_register(max, (uint8_t)(REG_ROW0 + row), max->rows + row * max->count, 0);
    }
    return err;
}

/* `value` 0 is dark text on a lit background. Answers with the text. */
static lanot_err_t max7219_text(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    const char *text = lanot_args_str(args, "text");
    int32_t x = 0;
    int32_t y = 0;
    int32_t value = 1;
    lanot_err_t err = driver_args_int(args, "x", INT32_MIN, INT32_MAX, &x);
    if (err == LANOT_OK) {
        err = driver_args_int(args, "y", INT32_MIN, INT32_MAX, &y);
    }
    if (err == LANOT_OK) {
        err = driver_args_int(args, "value", 0, 1, &value);
    }
    if (text == NULL) {
        text = "No text set";
    }
    if (err == LANOT_OK) {
        err = write_text((max7219_t *)lanot_node_ctx(node), text, x, y, value == 1);
    }
    if (err == LANOT_OK) {
        lanot_reply_str(reply, text);
    }
    return err;
}

static lanot_err_t max7219_brightness(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    int32_t value = 0;
    lanot_err_t err = driver_args_int(args, "value", 0, 15, &value);
    if (err == LANOT_OK) {
        err = write_register((const max7219_t *)lanot_node_ctx(node), REG_INTENSITY, NULL, (uint8_t)value);
    }
    if (err == LANOT_OK) {
        lanot_reply_int(reply, value);
    }
    return err;
}

static const lanot_arg_t text_args[] = {
    {"text", LANOT_TYPE_STRING, false, NULL}, {"x", LANOT_TYPE_INT, false, "px"},
    {"y", LANOT_TYPE_INT, false, "px"},       {"value", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};
static const lanot_arg_t brightness_args[] = {
    {"value", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t max7219_commands[] = {
    {"text", "t", true, LANOT_OPEN, max7219_text, LANOT_WRITE, LANOT_TYPE_STRING, NULL, text_args},
    {"brightness", "b", true, LANOT_OPEN, max7219_brightness, LANOT_WRITE, LANOT_TYPE_INT, NULL, brightness_args},
    LANOT_COMMAND_END,
};

static lanot_err_t init_chain(max7219_t *max) {
    static const uint8_t setup[][2] = {
        {REG_RUNNING, 0}, {REG_TEST, 0}, {REG_SCAN_LIMIT, 7}, {REG_DECODE, 0}, {REG_RUNNING, 1}, {REG_INTENSITY, 0},
    };
    const int pins[] = {max->select, max->clock, max->data};
    lanot_err_t err = LANOT_OK;
    for (size_t i = 0; i < sizeof pins / sizeof pins[0] && err == LANOT_OK; ++i) {
        err = lanot_gpio_mode(pins[i], LANOT_GPIO_OUTPUT);
        if (err == LANOT_OK) {
            err = lanot_gpio_write(pins[i], pins[i] == max->select);
        }
    }
    for (size_t i = 0; i < sizeof setup / sizeof setup[0] && err == LANOT_OK; ++i) {
        err = write_register(max, setup[i][0], NULL, setup[i][1]);
    }
    return err == LANOT_OK ? write_text(max, "init", 0, 0, true) : err;
}

/* Options: `count` (4), and the logical pins `sck` (spi0.sck), `mosi` (spi0.mosi) and `cs` (spi0.cs). */
static lanot_err_t max7219_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    static const char *const keys[] = {"sck", "mosi", "cs"};
    static const char *const defaults[] = {"spi0.sck", "spi0.mosi", "spi0.cs"};
    int pins[3];
    for (size_t i = 0; i < 3; ++i) {
        const lanot_err_t err = lanot_config_str(cfg, keys[i]) != NULL
                                    ? lanot_config_pin(cfg, keys[i], &pins[i])
                                    : lanot_config_board_pin(cfg, defaults[i], &pins[i]);
        if (err != LANOT_OK) {
            return err;
        }
    }
    int32_t count = 4;
    lanot_err_t err = driver_config_int(cfg, "count", 1, LANOT_MAX7219_MAX_COUNT, &count);
    if (err != LANOT_OK) {
        return err;
    }
    max7219_t *max = (max7219_t *)lanot_alloc(sizeof *max + 8 * (size_t)count);
    if (max == NULL) {
        return LANOT_ERR_NO_MEM;
    }
    max->clock = pins[0];
    max->data = pins[1];
    max->select = pins[2];
    max->count = (int)count;
    err = lanot_node_create(parent, &lanot_max7219_module, lanot_config_name(cfg), lanot_config_prefix(cfg), max, NULL);
    if (err != LANOT_OK) {
        lanot_free(max);
        return err;
    }
    return init_chain(max);
}

const lanot_module_t lanot_max7219_module = {
    "MAX7219", 1, LANOT_ABI_VERSION, max7219_probe, driver_remove, max7219_commands, NULL,
};
