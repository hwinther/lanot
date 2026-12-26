/*
 * The core C interface: the only functions and types a module may use from the firmware core.
 *
 * Everything here is plain C11 without C++ types, so a module can be compiled separately and loaded
 * later. Changing a struct layout, an enum value or the meaning of a function changes the ABI:
 * increase LANOT_ABI_VERSION when you do. Adding a function does not: a module that needs a function the
 * core does not have fails to link or to load, and says which one is missing.
 *
 * ABI versions:
 *   1  the first one
 *   2  lanot_module_t has `check`; LANOT_ERR_NO_RESPONSE; I2C, 1-Wire, pulses, pixels and time
 *   3  lanot_command_t has `auth`; a custom command is registered with its name and who may run it
 *
 * Calls are not thread safe by themselves. The core runs command handlers, probe and remove with its
 * lock held; code running in a task of its own must not call into the core from there.
 */
#ifndef LANOT_CORE_H
#define LANOT_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LANOT_ABI_VERSION 3u

/* Same type and values as esp_err_t, without depending on ESP-IDF. */
typedef int lanot_err_t;
#define LANOT_OK 0
#define LANOT_FAIL (-1)
#define LANOT_ERR_NO_MEM 0x101
#define LANOT_ERR_INVALID_ARG 0x102
#define LANOT_ERR_INVALID_STATE 0x103
#define LANOT_ERR_INVALID_SIZE 0x104
#define LANOT_ERR_NOT_FOUND 0x105
#define LANOT_ERR_NOT_SUPPORTED 0x106
#define LANOT_ERR_TIMEOUT 0x107
/* The bus works, but the device does not answer. From probe it means "not connected", which is not an error. */
#define LANOT_ERR_NO_RESPONSE 0x108
#define LANOT_ERR_INVALID_VERSION 0x10A

typedef struct lanot_node lanot_node_t;     /* a node in the device tree */
typedef struct lanot_args lanot_args_t;     /* the arguments of one command */
typedef struct lanot_reply lanot_reply_t;   /* where the answer to one command goes */
typedef struct lanot_config lanot_config_t; /* the configuration of one module instance */

/* --- Commands ----------------------------------------------------------------------------- */

typedef enum {
    LANOT_READ = 0,   /* returns a value, changes nothing */
    LANOT_WRITE = 1,  /* a value that can be set with an argument; without arguments it reads */
    LANOT_ACTION = 2, /* does something */
} lanot_kind_t;

/* Who may run a command. The serial console may run all of them. "Signed" is with the key of the device, see
 * prometheus/auth.hpp. A command that loses a setting, stops or restarts the device, or changes what runs on it, is not
 * LANOT_OPEN. */
typedef enum {
    LANOT_OPEN = 0,            /* anyone who can reach the device */
    LANOT_SIGNED = 1,          /* only signed */
    LANOT_SIGNED_ARGS = 2,     /* signed when it has one of the arguments in its table; without them it only reads */
    LANOT_SIGNED_OR_SETUP = 3, /* signed, or by someone on the device's own setup network */
    LANOT_LOCAL = 4,           /* only on the setup network or the console. A signature does not help */
    LANOT_KEY_OR_SETUP = 5,    /* as LANOT_SIGNED_OR_SETUP, but `allow_unsigned` does not open it: without a key only the
                                * setup network and the console are left. For what decides which firmware is installed */
} lanot_auth_t;

typedef enum {
    LANOT_TYPE_NONE = 0,
    LANOT_TYPE_BOOL = 1,
    LANOT_TYPE_INT = 2,
    LANOT_TYPE_FLOAT = 3,
    LANOT_TYPE_STRING = 4,
    LANOT_TYPE_ANY = 5,
} lanot_type_t;

typedef struct {
    const char *name; /* NULL ends the table */
    lanot_type_t type;
    bool required;
    const char *unit; /* NULL when there is none */
} lanot_arg_t;

#define LANOT_ARG_END {NULL, LANOT_TYPE_NONE, false, NULL}

/*
 * Runs a command. A command with `replies` set answers once: the first lanot_reply_* call counts, and
 * "None"/null is sent if there was none. If it returns an error without having answered, UDP and TCP
 * clients get no answer and HTTP clients get null. Without `replies`, anything it answers is dropped.
 */
typedef lanot_err_t (*lanot_handler_t)(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply);

typedef struct {
    const char *name; /* method name, the last part of the URL; unique in the table. NULL ends the table */
    const char *data; /* data value; the command key is the prefix of the node followed by this */
    bool replies;     /* the third argument of Registry.register in the Python version */
    uint8_t auth;     /* lanot_auth_t */
    lanot_handler_t handler;
    /* The rest only describes the command, in the extended schema. */
    lanot_kind_t kind;
    lanot_type_t type;       /* type of the reply */
    const char *unit;        /* unit of the reply, NULL when there is none */
    const lanot_arg_t *args; /* NULL when it takes no arguments */
} lanot_command_t;

#define LANOT_COMMAND_END {NULL, NULL, false, LANOT_OPEN, NULL, LANOT_READ, LANOT_TYPE_NONE, NULL, NULL}

/* --- Modules ------------------------------------------------------------------------------ */

typedef struct {
    const char *name; /* class name of its nodes, for example "Led"; also the name used in the configuration */
    uint32_t version;
    uint32_t abi_version; /* LANOT_ABI_VERSION */
    /* Called once per configured instance; creates its nodes with lanot_node_create. If it fails after
     * creating nodes, `remove` is called for those, so only clean up what no node holds. A driver returns
     * LANOT_ERR_NO_RESPONSE when its device is not there; `rescan` tries again later. */
    lanot_err_t (*probe)(const lanot_config_t *cfg, lanot_node_t *parent);
    /* Releases what the node context holds. The core destroys the node itself afterwards. May be NULL. */
    void (*remove)(lanot_node_t *node);
    const lanot_command_t *commands; /* NULL when its nodes have no commands */
    /* Is the device still connected? Called by `rescan` for every node, which is removed after two errors in a
     * row. NULL for a module that cannot tell. */
    lanot_err_t (*check)(lanot_node_t *node);
} lanot_module_t;

/* The descriptor is not copied. A higher version replaces a registered module with the same name;
 * otherwise a name that is taken gives LANOT_ERR_INVALID_STATE. Safe to call before main(). */
lanot_err_t lanot_module_register(const lanot_module_t *module);

/*
 * Registers a module at startup without a central list. It uses a constructor function rather than a
 * linker section, so it works the same on the host and on the device. The linker drops unreferenced
 * objects from static libraries, constructors included: an ESP-IDF component that uses this macro
 * must pass WHOLE_ARCHIVE to idf_component_register.
 */
#define LANOT_MODULE_AUTOREGISTER(module)                                          \
    __attribute__((constructor)) static void lanot_autoregister_##module(void) {   \
        (void)lanot_module_register(&module);                                      \
    }

/* --- Nodes -------------------------------------------------------------------------------- */

/* Creates a node of the class `module` below `parent`. `prefix` NULL inherits the prefix of an earlier
 * node of the same class, as in the Python version. `name` and `prefix` are copied, `ctx` is not. */
lanot_err_t lanot_node_create(lanot_node_t *parent, const lanot_module_t *module, const char *name,
                              const char *prefix, void *ctx, lanot_node_t **out);
/* Only for nodes from lanot_node_create, and only when they have no children. Does not call remove. */
lanot_err_t lanot_node_destroy(lanot_node_t *node);
void *lanot_node_ctx(const lanot_node_t *node);
const char *lanot_node_name(const lanot_node_t *node);

/* --- Arguments: "key=value&flag" ------------------------------------------------------------ */

bool lanot_args_has(const lanot_args_t *args, const char *key);
/* The value, valid during the command; NULL when the key is missing or is a flag without a value. */
const char *lanot_args_str(const lanot_args_t *args, const char *key);
/* These two leave *value alone and return LANOT_ERR_NOT_FOUND when the key is missing. */
lanot_err_t lanot_args_int(const lanot_args_t *args, const char *key, int32_t *value);
/* A flag is true. A string is true only when it is "true" in any case, so "1" is false, as in Led.value. */
lanot_err_t lanot_args_bool(const lanot_args_t *args, const char *key, bool *value);

/* --- Replies ------------------------------------------------------------------------------ */

void lanot_reply_none(lanot_reply_t *reply);
void lanot_reply_bool(lanot_reply_t *reply, bool value);
void lanot_reply_int(lanot_reply_t *reply, int64_t value);
/* Written with the fewest digits that give the same double back. A value computed as float shows its
 * rounding error (23.4f is 23.399999618530273); format those with lanot_reply_str instead. */
void lanot_reply_float(lanot_reply_t *reply, double value);
void lanot_reply_str(lanot_reply_t *reply, const char *text);
/* A string in pieces, for answers that should not be built in memory first. */
void lanot_reply_begin(lanot_reply_t *reply);
void lanot_reply_write(lanot_reply_t *reply, const char *data, size_t length);
void lanot_reply_end(lanot_reply_t *reply);

/* --- Commands outside the table ------------------------------------------------------------- */

/*
 * Gets the commands that nothing else recognises and whose first word is `name`, which is not copied: `connect a:b` goes to
 * the handler for "connect". `command` is all of it. Returns true when it handled it. The core has checked `auth` before.
 */
typedef bool (*lanot_custom_command_t)(void *ctx, const char *command, const lanot_args_t *args,
                                       lanot_reply_t *reply);
lanot_err_t lanot_custom_command_register(const char *name, lanot_auth_t auth, lanot_custom_command_t handler,
                                          void *ctx);
lanot_err_t lanot_custom_command_unregister(lanot_custom_command_t handler, void *ctx);

/* --- Configuration -------------------------------------------------------------------------- */

const char *lanot_config_name(const lanot_config_t *cfg);   /* node name */
const char *lanot_config_prefix(const lanot_config_t *cfg); /* command prefix, NULL when not set */
const char *lanot_config_str(const lanot_config_t *cfg, const char *key); /* NULL when not set */
/* LANOT_ERR_NOT_FOUND when not set, and *value is left alone. */
lanot_err_t lanot_config_int(const lanot_config_t *cfg, const char *key, int32_t *value);
lanot_err_t lanot_config_bool(const lanot_config_t *cfg, const char *key, bool *value);
/* GPIO of the logical pin named by the option `key`, looked up in the board profile. LANOT_ERR_INVALID_STATE when a module
 * before this one uses the same GPIO under another name: a pin has one use, and a board with few pins has several names
 * for some. Modules that use the same name share the pin, as on an I2C bus. */
lanot_err_t lanot_config_pin(const lanot_config_t *cfg, const char *key, int *gpio);
/* GPIO of a logical pin such as "i2c0.sda". "gpio5" is always GPIO 5. */
lanot_err_t lanot_config_board_pin(const lanot_config_t *cfg, const char *logical, int *gpio);

/* --- Hardware ------------------------------------------------------------------------------- */

typedef enum {
    LANOT_GPIO_INPUT = 0,
    LANOT_GPIO_OUTPUT = 1,
} lanot_gpio_mode_t;

lanot_err_t lanot_gpio_mode(int gpio, lanot_gpio_mode_t mode);
lanot_err_t lanot_gpio_write(int gpio, bool level);
lanot_err_t lanot_gpio_read(int gpio, bool *level);
lanot_err_t lanot_adc_read(int gpio, int32_t *value);

/* At least this long. Every other command waits meanwhile. */
void lanot_delay_ms(uint32_t milliseconds);
/* Since the start. Wraps around after 49 days, so only compare differences. */
uint32_t lanot_millis(void);

/*
 * I2C, as the master. All functions wait until the transfer is done, and give up after a time that follows from its
 * length. They return LANOT_ERR_NO_RESPONSE when the device does not acknowledge, and LANOT_ERR_TIMEOUT when the bus
 * is stuck, which is what missing pull-ups look like.
 */
typedef struct {
    uint8_t bus;
    uint8_t address; /* 7 bits */
    uint32_t hz;
} lanot_i2c_t;

/*
 * Fills in *device from the configuration of a module and starts the bus if no other device has done so. Options:
 * `bus` (default i2c0), whose pins the board profile has as "i2c0.sda" and "i2c0.scl"; `addr`, such as 0x3c, and `hz`,
 * which replace the two arguments. Does not talk to the device.
 */
lanot_err_t lanot_i2c_open(const lanot_config_t *cfg, uint8_t address, uint32_t hz, lanot_i2c_t *device);
/* Only addresses the device. */
lanot_err_t lanot_i2c_probe(const lanot_i2c_t *device);
lanot_err_t lanot_i2c_write(const lanot_i2c_t *device, const uint8_t *data, size_t length);
lanot_err_t lanot_i2c_read(const lanot_i2c_t *device, uint8_t *data, size_t length);
/* A write and a read with a repeated start between them: how most devices read a register. */
lanot_err_t lanot_i2c_write_read(const lanot_i2c_t *device, const uint8_t *out, size_t out_length, uint8_t *in,
                                 size_t in_length);

/*
 * 1-Wire, at standard speed. The pin needs a pull-up, 4.7 kohm; the one in the chip is too weak for more than a short
 * wire. There is no strong pull-up, so devices need their own supply and cannot run on parasitic power.
 */
lanot_err_t lanot_onewire_open(int gpio);
/* Starts a transaction. LANOT_ERR_NO_RESPONSE when there is no device. */
lanot_err_t lanot_onewire_reset(int gpio);
lanot_err_t lanot_onewire_write(int gpio, const uint8_t *data, size_t length);
lanot_err_t lanot_onewire_read(int gpio, uint8_t *data, size_t length);
/* Finds the addresses of the devices, the family code first. More than `capacity` are ignored. */
lanot_err_t lanot_onewire_scan(int gpio, uint8_t (*roms)[8], size_t capacity, size_t *count);
/* 0 when `data` ends with a correct checksum. */
uint8_t lanot_onewire_crc8(const uint8_t *data, size_t length);

/*
 * For DHT11 and similar: holds an open-drain pin low for `low_ms`, lets go and measures how long the line stays high,
 * low, high and so on, in microseconds. lengths[0] is always a high level. Stops when the line is still for more than
 * half a millisecond, and leaves out that last level. A line that never moves gives *count 0; one that stays low gives
 * LANOT_ERR_TIMEOUT.
 */
lanot_err_t lanot_pulse_read(int gpio, uint32_t low_ms, uint16_t *lengths, size_t capacity, size_t *count);

/* Sends bytes to a chain of WS2812 or SK6812 LEDs, in the order the LEDs want them (green, red, blue). */
lanot_err_t lanot_pixels_write(int gpio, const uint8_t *data, size_t length);

/* --- Other ---------------------------------------------------------------------------------- */

typedef enum {
    LANOT_LOG_ERROR = 0,
    LANOT_LOG_WARN = 1,
    LANOT_LOG_INFO = 2,
} lanot_log_level_t;

void lanot_log(lanot_log_level_t level, const char *message);
void *lanot_alloc(size_t size); /* zeroed; NULL when out of memory */
void lanot_free(void *memory);

#ifdef __cplusplus
}
#endif

#endif
