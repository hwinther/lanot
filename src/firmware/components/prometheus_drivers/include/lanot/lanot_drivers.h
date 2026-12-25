/* The device drivers, as modules on the core C interface. */
#ifndef LANOT_DRIVERS_H
#define LANOT_DRIVERS_H

#include "lanot/lanot_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Registers all drivers. Call it after core_init and before the configuration is loaded. Returns the first error. */
lanot_err_t lanot_drivers_register(void);

/*
 * More than the commands can do, for code in the firmware that shows values on its own. Each function takes a node of the
 * module named before it, and as with every other call into the core, the lock has to be held. A node can be gone after
 * the lock was released, so look it up again.
 */
extern const lanot_module_t lanot_ssd1306_module;

typedef struct {
    int16_t x; /* the top left corner, in pixels */
    int16_t y;
    const char *text;
} lanot_text_t;

/* A picture that is worked out while it is drawn, so that it needs no memory of its own. */
typedef struct {
    int16_t x; /* the top left corner, in pixels */
    int16_t y;
    int16_t width;
    int16_t height;
    bool (*lit)(const void *ctx, int x, int y); /* whether a pixel is on, counted from that corner */
    const void *ctx;
} lanot_picture_t;

/* Pixels, from the configuration. */
void lanot_ssd1306_size(const lanot_node_t *display, int *width, int *height);

/* Replaces what is on the display with a picture, NULL for none, and any number of texts. After an error the next call,
 * or the next `text` command, also sets the display up again, since it may have been without power. */
lanot_err_t lanot_ssd1306_draw(lanot_node_t *display, const lanot_picture_t *picture, const lanot_text_t *texts,
                               size_t count);

/* The two halves of `value`, so that others can use the core while the thermometers measure. */
extern const lanot_module_t lanot_ds18x20_module;
#define LANOT_DS18X20_CONVERSION_MS 750 /* from start until read */
#define LANOT_DS18X20_TEXT_SIZE 32

lanot_err_t lanot_ds18x20_start(lanot_node_t *thermometers);
/* Writes the temperature of one of them, with four decimals. LANOT_ERR_NOT_FOUND when there are not that many. */
lanot_err_t lanot_ds18x20_read(lanot_node_t *thermometers, size_t index, char text[LANOT_DS18X20_TEXT_SIZE]);

/* Measures, which takes 15 ms, and writes degrees and percent with this many decimals, up to 6. */
extern const lanot_module_t lanot_hdc1080_module;
#define LANOT_HDC1080_TEXT_SIZE 32

lanot_err_t lanot_hdc1080_read(lanot_node_t *sensor, int decimals, char temperature[LANOT_HDC1080_TEXT_SIZE],
                               char humidity[LANOT_HDC1080_TEXT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif
