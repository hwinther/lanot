/*
 * SSD1306 OLED display on I2C, the counterpart of pssd1306.py.
 *
 * Command values from the Solomon Systech SSD1306 datasheet, rev 1.1, chapter 9 and 10. The sequence and the values are
 * those of ssd1306.py in micropython-lib, so a display that worked with MicroPython gets the same settings.
 */
#include <string.h>

#include "driver.h"

enum {
    CONTROL_COMMANDS = 0x00, /* nothing but command bytes follow */
    CONTROL_DATA = 0x40,     /* nothing but display memory follows */
};

typedef struct {
    lanot_i2c_t i2c; /* first, for driver_i2c_check */
    int width;
    int height;
    bool lost; /* the last transfer failed, so the display may have lost its settings with its power */
    /* The control byte and then the pixels, so that they go out in one transfer. One byte is a column of 8 pixels. */
    uint8_t frame[];
} ssd1306_t;

static size_t frame_size(int width, int height) {
    return 1 + (size_t)width * (size_t)height / 8;
}

static lanot_err_t init_display(const ssd1306_t *display) {
    const uint8_t commands[] = {
        CONTROL_COMMANDS,
        0xae,                                                        /* off */
        0x20, 0x00,                                                  /* memory goes left to right, then down */
        0x40,                                                        /* start at line 0 */
        0xa1,                                                        /* column 127 is SEG0 */
        0xa8, (uint8_t)(display->height - 1),                        /* number of lines */
        0xc8,                                                        /* scan from the last line up */
        0xd3, 0x00,                                                  /* no offset */
        0xda, display->width > 2 * display->height ? 0x02 : 0x12,    /* how the lines are wired */
        0xd5, 0x80,                                                  /* clock */
        0xd9, 0xf1,                                                  /* precharge, for the internal supply */
        0xdb, 0x30,                                                  /* VCOMH 0.83 VCC */
        0x81, 0xff,                                                  /* full contrast */
        0xa4,                                                        /* show the memory */
        0xa6,                                                        /* not inverted */
        0xad, 0x30,                                                  /* internal current reference, SSD1306B only */
        0x8d, 0x14,                                                  /* charge pump on */
        0xaf,                                                        /* on */
    };
    return lanot_i2c_write(&display->i2c, commands, sizeof commands);
}

static lanot_err_t transfer(const ssd1306_t *display) {
    /* narrow displays use the columns in the middle */
    const uint8_t first = (uint8_t)((128 - display->width) / 2);
    const uint8_t window[] = {
        CONTROL_COMMANDS, 0x21, first, (uint8_t)(first + display->width - 1), 0x22, 0, (uint8_t)(display->height / 8 - 1),
    };
    const lanot_err_t err = lanot_i2c_write(&display->i2c, window, sizeof window);
    return err == LANOT_OK
               ? lanot_i2c_write(&display->i2c, display->frame, frame_size(display->width, display->height))
               : err;
}

static lanot_err_t show(ssd1306_t *display) {
    lanot_err_t err = display->lost ? init_display(display) : LANOT_OK;
    if (err == LANOT_OK) {
        err = transfer(display);
    }
    display->lost = err != LANOT_OK;
    return err;
}

static void set_pixel(void *ctx, int x, int y) {
    ssd1306_t *display = (ssd1306_t *)ctx;
    display->frame[1 + y / 8 * display->width + x] |= (uint8_t)(1u << (y % 8));
}

static void clear(ssd1306_t *display) {
    memset(display->frame + 1, 0, frame_size(display->width, display->height) - 1);
}

static lanot_err_t write_text(ssd1306_t *display, const char *text, int32_t x, int32_t y) {
    clear(display);
    driver_draw_text(text, x, y, display->width, display->height, set_pixel, display);
    return show(display);
}

void lanot_ssd1306_size(const lanot_node_t *node, int *width, int *height) {
    const ssd1306_t *display = (const ssd1306_t *)lanot_node_ctx(node);
    *width = display->width;
    *height = display->height;
}

static void draw_picture(ssd1306_t *display, const lanot_picture_t *picture) {
    for (int y = 0; y < picture->height; ++y) {
        for (int x = 0; x < picture->width; ++x) {
            const int column = picture->x + x;
            const int line = picture->y + y;
            if (column >= 0 && column < display->width && line >= 0 && line < display->height &&
                picture->lit(picture->ctx, x, y)) {
                set_pixel(display, column, line);
            }
        }
    }
}

lanot_err_t lanot_ssd1306_draw(lanot_node_t *node, const lanot_picture_t *picture, const lanot_text_t *texts,
                               size_t count) {
    ssd1306_t *display = (ssd1306_t *)lanot_node_ctx(node);
    clear(display);
    if (picture != NULL) {
        draw_picture(display, picture);
    }
    for (size_t i = 0; i < count; ++i) {
        driver_draw_text(texts[i].text, texts[i].x, texts[i].y, display->width, display->height, set_pixel, display);
    }
    return show(display);
}

/* Replaces what is on the display. Answers with the text. */
static lanot_err_t ssd1306_text(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    const char *text = lanot_args_str(args, "text");
    int32_t x = 0;
    int32_t y = 0;
    lanot_err_t err = driver_args_int(args, "x", INT32_MIN, INT32_MAX, &x);
    if (err == LANOT_OK) {
        err = driver_args_int(args, "y", INT32_MIN, INT32_MAX, &y);
    }
    if (text == NULL) {
        text = "No text set";
    }
    if (err == LANOT_OK) {
        err = write_text((ssd1306_t *)lanot_node_ctx(node), text, x, y);
    }
    if (err == LANOT_OK) {
        lanot_reply_str(reply, text);
    }
    return err;
}

static const lanot_arg_t text_args[] = {
    {"text", LANOT_TYPE_STRING, false, NULL},
    {"x", LANOT_TYPE_INT, false, "px"},
    {"y", LANOT_TYPE_INT, false, "px"},
    LANOT_ARG_END,
};

static const lanot_command_t ssd1306_commands[] = {
    {"text", "t", true, LANOT_OPEN, ssd1306_text, LANOT_WRITE, LANOT_TYPE_STRING, NULL, text_args},
    LANOT_COMMAND_END,
};

/* Options: `addr` (0x3c), `width` (128) and `height` (64). */
static lanot_err_t ssd1306_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    int32_t width = 128;
    int32_t height = 64;
    lanot_err_t err = driver_config_int(cfg, "width", 8, 128, &width);
    if (err == LANOT_OK) {
        err = driver_config_int(cfg, "height", 8, 64, &height);
    }
    if (err == LANOT_OK && height % 8 != 0) {
        err = LANOT_ERR_INVALID_ARG;
    }
    ssd1306_t header = {.width = (int)width, .height = (int)height};
    if (err == LANOT_OK) {
        err = driver_i2c_open(cfg, 0x3c, 400000, &header.i2c);
    }
    if (err != LANOT_OK) {
        return err;
    }

    ssd1306_t *display = (ssd1306_t *)lanot_alloc(sizeof *display + frame_size(header.width, header.height));
    if (display == NULL) {
        return LANOT_ERR_NO_MEM;
    }
    *display = header;
    display->frame[0] = CONTROL_DATA;
    err = lanot_node_create(parent, &lanot_ssd1306_module, lanot_config_name(cfg), lanot_config_prefix(cfg), display,
                            NULL);
    if (err != LANOT_OK) {
        lanot_free(display);
        return err;
    }
    err = init_display(display);
    /* as LanotPcb does, and a way to see that it works before anything is connected to the network */
    return err == LANOT_OK ? write_text(display, "init", 0, 0) : err;
}

const lanot_module_t lanot_ssd1306_module = {
    "SSD1306", 1, LANOT_ABI_VERSION, ssd1306_probe, driver_remove, ssd1306_commands, driver_i2c_check,
};
