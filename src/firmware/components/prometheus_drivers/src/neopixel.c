/* WS2812 and similar LEDs with 3 colours, the counterpart of pneopixel.py. There is no way to tell if any are there. */
#include "driver.h"

typedef struct {
    int gpio;
    size_t count;
    uint8_t colours[]; /* green, red, blue */
} neopixel_t;

static lanot_err_t write_all(const neopixel_t *pixels) {
    return lanot_pixels_write(pixels->gpio, pixels->colours, pixels->count * 3);
}

static lanot_err_t neopixel_set(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)reply;
    neopixel_t *pixels = (neopixel_t *)lanot_node_ctx(node);
    int32_t pixel = 0;
    int32_t red = 0;
    int32_t green = 0;
    int32_t blue = 0;
    lanot_err_t err = driver_args_int(args, "pixel", 0, (int32_t)pixels->count - 1, &pixel);
    if (err == LANOT_OK) {
        err = driver_args_int(args, "r", 0, 255, &red);
    }
    if (err == LANOT_OK) {
        err = driver_args_int(args, "g", 0, 255, &green);
    }
    if (err == LANOT_OK) {
        err = driver_args_int(args, "b", 0, 255, &blue);
    }
    if (err == LANOT_OK) {
        uint8_t *colour = pixels->colours + 3 * (size_t)pixel;
        colour[0] = (uint8_t)green;
        colour[1] = (uint8_t)red;
        colour[2] = (uint8_t)blue;
    }
    return err;
}

static lanot_err_t neopixel_write(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    (void)reply;
    return write_all((const neopixel_t *)lanot_node_ctx(node));
}

static lanot_err_t neopixel_set_pixel(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    const lanot_err_t err = neopixel_set(node, args, reply);
    return err == LANOT_OK ? neopixel_write(node, args, reply) : err;
}

static const lanot_arg_t set_args[] = {
    {"pixel", LANOT_TYPE_INT, false, NULL},
    {"r", LANOT_TYPE_INT, false, NULL},
    {"g", LANOT_TYPE_INT, false, NULL},
    {"b", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t neopixel_commands[] = {
    {"set_pixel", "sp", false, LANOT_OPEN, neopixel_set_pixel, LANOT_ACTION, LANOT_TYPE_NONE, NULL, set_args},
    {"set", "s", false, LANOT_OPEN, neopixel_set, LANOT_ACTION, LANOT_TYPE_NONE, NULL, set_args},
    {"write", "wr", false, LANOT_OPEN, neopixel_write, LANOT_ACTION, LANOT_TYPE_NONE, NULL, NULL},
    LANOT_COMMAND_END,
};

/* Options: `pin`, such as np0, and `count` (1). */
static lanot_err_t neopixel_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    int gpio = 0;
    int32_t count = 1;
    lanot_err_t err = lanot_config_pin(cfg, "pin", &gpio);
    if (err == LANOT_OK) {
        err = driver_config_int(cfg, "count", 1, LANOT_NEOPIXEL_MAX_COUNT, &count);
    }
    if (err != LANOT_OK) {
        return err;
    }
    neopixel_t *pixels = (neopixel_t *)lanot_alloc(sizeof *pixels + 3 * (size_t)count);
    if (pixels == NULL) {
        return LANOT_ERR_NO_MEM;
    }
    pixels->gpio = gpio;
    pixels->count = (size_t)count;
    err = lanot_node_create(parent, &lanot_neopixel_module, lanot_config_name(cfg), lanot_config_prefix(cfg), pixels,
                            NULL);
    if (err != LANOT_OK) {
        lanot_free(pixels);
        return err;
    }
    return write_all(pixels); /* off: they keep their colour when only the chip is reset */
}

const lanot_module_t lanot_neopixel_module = {
    "NeoPixel", 1, LANOT_ABI_VERSION, neopixel_probe, driver_remove, neopixel_commands, NULL,
};
