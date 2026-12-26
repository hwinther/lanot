/*
 * Updating the firmware over the network. Plain C11 without ESP-IDF types, like lanot_net.h.
 *
 * Every function is safe to call from any task, and none of them waits for the network: the update runs in a
 * task of its own.
 */
#ifndef LANOT_OTA_H
#define LANOT_OTA_H

#include "lanot/lanot_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Buffer sizes, including the terminating zero. */
#define LANOT_OTA_VERSION_SIZE 33
#define LANOT_OTA_ERROR_SIZE 96 /* the longest text has the names of two boards in it */

/* Between the end of one attempt and the next. Each attempt costs a TLS handshake and may rewrite the flash, and a
 * device without a key can be set to let anyone start one. */
#define LANOT_OTA_PAUSE_S 60

typedef enum {
    LANOT_OTA_IDLE = 0,
    LANOT_OTA_CONNECTING = 1,
    LANOT_OTA_DOWNLOADING = 2,
    LANOT_OTA_VERIFYING = 3,
    LANOT_OTA_RESTARTING = 4, /* installed; the new image starts in a moment */
} lanot_ota_state_t;

typedef struct {
    lanot_ota_state_t state;
    int percent;                          /* of the download */
    char version[LANOT_OTA_VERSION_SIZE]; /* of the image last offered by the source; empty before that */
    char error[LANOT_OTA_ERROR_SIZE];     /* why the last update was not installed, or not kept; empty if it was */
} lanot_ota_status_t;

typedef enum {
    LANOT_OTA_STARTED = 0,
    LANOT_OTA_NO_SOURCE = 1, /* no `url` in the configuration and none stored */
    LANOT_OTA_BUSY = 2,      /* one is running already */
    LANOT_OTA_ON_TRIAL = 3,  /* the running image is not confirmed, and may still have to go back to the other one */
    LANOT_OTA_TOO_SOON = 4,  /* less than LANOT_OTA_PAUSE_S since the last attempt */
    LANOT_OTA_FAILED = 5,    /* out of memory */
    LANOT_OTA_NO_KEY = 6,    /* ESP8266: built without a public key, so there is nothing to check an image with */
} lanot_ota_start_t;

/* Where updates come from according to the configuration in the image. https:// only, or http:// only on
 * ESP8266, which has no TLS and always asks for a signature; `{target}` becomes the name of the chip and `{board}` the
 * name of the board profile. LANOT_ERR_INVALID_ARG if the URL cannot be used, LANOT_ERR_INVALID_STATE if there is a source
 * already. Call it at startup; `url` is not copied. An address that is stored on the device goes first, see
 * prometheus_ota/update_source.hpp. */
lanot_err_t lanot_ota_set_source(const char *url);

/* Stores another address on the device, which counts at once. Empty or "none" removes it, and the one in the configuration
 * is used again. The rules are the same. NULL, or what is wrong. Hold the platform lock, as every command does. */
const char *lanot_ota_change_source(const char *url);
/* Where the address comes from, "none" without one, but not the address: anyone who may ask over the network could read it. */
const char *lanot_ota_describe_source(void);

/* Fetches the image of the source, and restarts into it if it is a different one. */
lanot_ota_start_t lanot_ota_start(void);

void lanot_ota_get_status(lanot_ota_status_t *status);

/* Whether the running image came over the network and is not confirmed yet, so that the previous one may still come back.
 * False for an image that was flashed over USB. */
bool lanot_ota_on_trial(void);

/* Whether this firmware has a public key, so that it only installs images that are signed with it. */
bool lanot_ota_checks_signatures(void);

/* Registers the module "Ota" and the command `ota`. Call it once, after core_init and before the configuration is
 * loaded. */
lanot_err_t lanot_ota_register(void);

#ifdef __cplusplus
}
#endif

#endif
