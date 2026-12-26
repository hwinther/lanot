/*
 * WiFi bring-up and provisioning. Plain C11 without ESP-IDF types, so that another platform can
 * implement the same interface.
 *
 * Every function is safe to call from any task, and none of them waits for the network: changes are
 * carried out by a task of the component's own.
 */
#ifndef LANOT_NET_H
#define LANOT_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lanot/lanot_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Buffer sizes, including the terminating zero. */
#define LANOT_NET_SSID_SIZE 33
#define LANOT_NET_PASSWORD_SIZE 65
#define LANOT_NET_HOSTNAME_SIZE 33
#define LANOT_NET_IP_SIZE 16

/* Of the device on its setup network, the default of both SDKs. `ip` in the status is the other address when it is also
 * on another network. */
#define LANOT_NET_SETUP_ADDRESS "192.168.4.1"

#define LANOT_NET_SETUP_WINDOW_DEFAULT_S 300u
#define LANOT_NET_SETUP_WINDOW_FOREVER UINT32_MAX

typedef enum {
    LANOT_NET_OFF = 0,        /* no credentials, and the setup network has closed */
    LANOT_NET_CONNECTING = 1, /* trying, or waiting to try again */
    LANOT_NET_CONNECTED = 2,  /* has an IP address on the configured network */
    LANOT_NET_SETUP = 3,      /* only the setup network is up */
} lanot_net_mode_t;

/* Why the last attempt to connect failed. */
typedef enum {
    LANOT_NET_ERROR_NONE = 0,
    LANOT_NET_ERROR_NOT_FOUND = 1, /* no such network in range */
    LANOT_NET_ERROR_AUTH = 2,      /* most likely a wrong password */
    LANOT_NET_ERROR_TIMEOUT = 3,   /* no IP address in time */
    LANOT_NET_ERROR_OTHER = 4,
} lanot_net_error_t;

typedef enum {
    LANOT_NET_EVENT_UP = 0,           /* connected with an IP address: servers are needed */
    LANOT_NET_EVENT_DOWN = 1,         /* the connection was lost; it reconnects by itself */
    LANOT_NET_EVENT_SETUP_OPENED = 2, /* the setup network is up: servers are needed here too */
    LANOT_NET_EVENT_SETUP_CLOSED = 3,
} lanot_net_event_t;

/* Runs in the network task, without the core lock. It may block for a moment and may call the functions
 * below, but WiFi events wait until it returns. */
typedef void (*lanot_net_callback_t)(void *ctx, lanot_net_event_t event);

/* Whether the radio sleeps between the beacons of the access point while it is connected. */
typedef enum {
    LANOT_NET_POWER_SAVE_SDK = 0, /* whatever the SDK does by itself: `min` with ESP-IDF, `off` on ESP8266 */
    LANOT_NET_POWER_SAVE_OFF = 1, /* always listening, for a device with mains power */
    LANOT_NET_POWER_SAVE_MIN = 2, /* wakes for every DTIM beacon, so it misses no broadcasts */
    LANOT_NET_POWER_SAVE_MAX = 3, /* wakes for every third beacon, and can miss broadcasts */
} lanot_net_power_save_t;

typedef struct {
    /* Copied. Gives the hostname and, with the end of the MAC address, the name of the setup network. */
    const char *device_name;
    /* Copied. The name that the owner gave this one device, in UTF-8. The host name is made of it when it is set, with the
     * letters that a host name can have. NULL or empty when there is none. The setup network keeps the other name, so that
     * it is what the documentation says, and tells the neighbours nothing. */
    const char *own_name;
    /* How long the setup network stays open. 0 is LANOT_NET_SETUP_WINDOW_DEFAULT_S. */
    uint32_t setup_window_s;
    /* For a battery node that joins for a minute: never opens the setup network, waits up to 60 seconds between attempts
     * instead of 30, and does not look at the signal. Without credentials nothing happens. */
    bool station_only;
    lanot_net_power_save_t power_save;
    lanot_net_callback_t callback; /* may be NULL */
    void *callback_ctx;
} lanot_net_config_t;

typedef struct {
    lanot_net_mode_t mode;
    lanot_net_error_t error;
    bool setup_open;                  /* credentials can be changed over the network */
    bool credentials_unusable;        /* something was stored at startup, but this firmware cannot use it */
    char ssid[LANOT_NET_SSID_SIZE];   /* the network it is on or tries to join; empty without credentials */
    char setup_ssid[LANOT_NET_SSID_SIZE];
    char hostname[LANOT_NET_HOSTNAME_SIZE];
    char ip[LANOT_NET_IP_SIZE];       /* its own address, on the setup network when not connected; may be empty */
    int rssi;                         /* dBm; 0 when not connected */
} lanot_net_status_t;

/* How steady the connection has been since the start, in RAM only. A disconnect is a connection that was lost: neither an attempt that
 * failed, nor one that a command ended. */
typedef struct {
    bool connected;
    uint32_t connected_s;       /* how long now; 0 when not connected */
    uint32_t disconnects;
    uint32_t last_disconnect_s; /* how long ago. This and the rest only when there was one */
    int lowest_rssi;            /* dBm, since the start; 0 when not known, as always with station_only */
    int last_rssi;              /* dBm, at most 5 seconds before the last disconnect; 0 when not known */
    uint8_t reason;             /* why, a number of the SDK (wifi_err_reason_t); 0 when only the address was lost */
    const char *reason_name;    /* static, NULL when there was none */
} lanot_net_link_t;

/* Call once, after nvs_flash_init(). Connects with the stored credentials, or opens the setup network. */
lanot_err_t lanot_net_start(const lanot_net_config_t *config);

/* The functions below return LANOT_ERR_INVALID_STATE before lanot_net_start has succeeded. */

lanot_err_t lanot_net_get_status(lanot_net_status_t *status);
lanot_err_t lanot_net_get_link(lanot_net_link_t *link);

/* Tries the credentials, and stores them once they have worked. If they do not, it goes back to what it
 * did before. `password` is NULL or empty for an open network. LANOT_ERR_INVALID_ARG if either has an
 * impossible length. This is for the console, a button or a display, and works at any time. */
lanot_err_t lanot_net_set_credentials(const char *ssid, const char *password);

/* Another own_name, NULL or empty for none. The device has the new host name from the next time it joins a network. */
lanot_err_t lanot_net_set_own_name(const char *own_name);

/* Erases the stored credentials and opens the setup network. */
lanot_err_t lanot_net_forget(void);

/* Opens the setup network for one window, for example when a button is pressed. Keeps the connection. */
lanot_err_t lanot_net_open_setup(void);

/* Looks for networks in range, which takes about 3 seconds; it does not wait for that. LANOT_OK also when a scan is
 * under way. LANOT_ERR_INVALID_STATE while the setup network is closed, or the device is trying to join a network. The
 * setup network stays up, but the radio is on other channels in between. */
lanot_err_t lanot_net_scan(void);

/* The name of a network that the last scan found, the strongest first, each name once. Only names in UTF-8 without
 * control characters. LANOT_ERR_NOT_FOUND after the last one, and when the scan found nothing or failed.
 * LANOT_ERR_INVALID_STATE from the moment a scan is asked for until it is over, and when there was none since the setup
 * network opened. */
lanot_err_t lanot_net_network(size_t index, char (*name)[LANOT_NET_SSID_SIZE]);

/* The password of the setup network, for a local display. Never send it over the network or log it.
 * LANOT_ERR_NOT_FOUND until the setup network has been opened for the first time. */
lanot_err_t lanot_net_setup_password(char *buffer, size_t size);

/* Registers the module "Network" and the command `connect <ssid>:<password>`. Call it once, after
 * core_init and before the configuration is loaded. */
lanot_err_t lanot_net_register(void);

/* The option `power_save` of the module "Network", for lanot_net_start. LANOT_NET_POWER_SAVE_OFF when it is not set, makes no
 * sense, or there is no such module. */
lanot_net_power_save_t lanot_net_configured_power_save(void);

/* For register_stats_command: "; WiFi: connected for 812 s, lowest signal -78 dBm, 2 disconnects, the last 874 s ago at -76
 * dBm: 200 beacon timeout". Between
 * lanot_reply_begin and lanot_reply_end. */
void lanot_net_write_link(lanot_reply_t *reply);

/* Whether a TCP connection comes from a client of the setup network: the address of the client and the one of the device
 * that it uses, in network byte order. For ServerOptions::is_setup_client. No for all of them when the other network has
 * the same addresses, because they do not tell then. Useless for UDP, where a sender can write any address. */
bool lanot_net_is_setup_client(uint32_t client, uint32_t local);

/* For a console that only someone at the device can use. Never call these for input from the network. */

/* Runs `connect <ssid>:<password>`, `forget` or `setup` (opens the setup network), whether the setup network
 * is open or not. False, without an answer, when the line is something else. */
bool lanot_net_local_command(const char *line, lanot_reply_t *reply);

/* Whether the next character typed after `line` belongs to a password and must not be shown. */
bool lanot_net_hides_input(const char *line, size_t length);

#ifdef __cplusplus
}
#endif

#endif
