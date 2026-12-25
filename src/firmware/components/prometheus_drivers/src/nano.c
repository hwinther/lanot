/*
 * An Arduino Nano as an I/O extension on I2C, the counterpart of pnano.py. It takes text commands and has its answer
 * ready a moment later. The program for it is not in this repository, so the protocol is what pnano.py does.
 */
#include <stdio.h>
#include <string.h>

#include "driver.h"

enum {
    ANSWER_MS = 200,
    INFRARED_LENGTH = 9,
};

typedef struct {
    lanot_i2c_t i2c;
} nano_t;

static const nano_t *nano_of(const lanot_node_t *node) {
    return (const nano_t *)lanot_node_ctx(node);
}

static lanot_err_t send(const nano_t *nano, const char *command) {
    return lanot_i2c_write(&nano->i2c, (const uint8_t *)command, strlen(command));
}

static lanot_err_t nano_digital_out(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)reply;
    int32_t pin = 4;
    int32_t value = 1;
    lanot_err_t err = driver_args_int(args, "pin", 0, 255, &pin);
    if (err == LANOT_OK) {
        err = driver_args_int(args, "value", 0, 255, &value);
    }
    if (err != LANOT_OK) {
        return err;
    }
    char command[16];
    snprintf(command, sizeof command, "DO %d %d", (int)pin, (int)value);
    return send(nano_of(node), command);
}

static lanot_err_t nano_digital_in(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    int32_t pin = 4;
    lanot_err_t err = driver_args_int(args, "pin", 0, 11, &pin);
    if (err != LANOT_OK) {
        return err;
    }
    char command[8];
    snprintf(command, sizeof command, "DI %d", (int)pin);
    err = send(nano_of(node), command);
    uint8_t level = 0;
    if (err == LANOT_OK) {
        lanot_delay_ms(ANSWER_MS);
        err = lanot_i2c_read(&nano_of(node)->i2c, &level, 1);
    }
    if (err == LANOT_OK) {
        lanot_reply_bool(reply, level == 1);
    }
    return err;
}

/* The bytes as Python writes them, b'...', without a terminating zero. That is what clients of the Python version see. */
static size_t quote(const uint8_t *data, size_t length, char *text) {
    char *out = text;
    /* like Python: double quotes only when that saves an escape */
    const bool single = memchr(data, '\'', length) == NULL || memchr(data, '"', length) != NULL;
    const char mark = single ? '\'' : '"';
    out += sprintf(out, "b%c", mark);
    for (size_t i = 0; i < length; ++i) {
        const uint8_t byte = data[i];
        const char *escape = byte == '\\' ? "\\\\" : byte == '\'' && single ? "\\'" : byte == '\n' ? "\\n" : byte == '\r' ? "\\r"
                             : byte == '\t' ? "\\t" : NULL;
        if (escape != NULL) {
            out += sprintf(out, "%s", escape);
        } else {
            out += sprintf(out, byte >= 0x20 && byte < 0x7f ? "%c" : "\\x%02x", byte);
        }
    }
    *out++ = mark;
    return (size_t)(out - text);
}

/* "type code length" when the Nano has received something. *found tells. */
static lanot_err_t read_infrared(const nano_t *nano, char *text, bool *found) {
    uint8_t data[INFRARED_LENGTH];
    const lanot_err_t err = lanot_i2c_read(&nano->i2c, data, sizeof data);
    *found = false;
    if (err != LANOT_OK) {
        return err;
    }
    size_t spaces = 0;
    for (size_t i = 0; i < sizeof data; ++i) {
        spaces += data[i] == ' ' ? 1 : 0;
    }
    if (spaces != 2) {
        return LANOT_OK;
    }
    *found = true;
    size_t start = 0;
    for (size_t i = 0; i <= sizeof data; ++i) {
        if (i == sizeof data || data[i] == ' ') {
            text += quote(data + start, i - start, text);
            *text++ = i == sizeof data ? '\0' : ' ';
            start = i + 1;
        }
    }
    return LANOT_OK;
}

static lanot_err_t nano_infrain(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    const nano_t *nano = nano_of(node);
    char text[4 * INFRARED_LENGTH + 16];
    bool found = false;
    lanot_err_t err = read_infrared(nano, text, &found);
    if (err == LANOT_OK && !found) {
        err = send(nano, "RECV");
        if (err == LANOT_OK) {
            lanot_delay_ms(ANSWER_MS);
            err = read_infrared(nano, text, &found);
        }
    }
    if (err == LANOT_OK) {
        lanot_reply_str(reply, found ? text : "None None None");
    }
    return err;
}

static lanot_err_t nano_infraout(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)reply;
    const char *device = lanot_args_str(args, "device");
    if (device == NULL) {
        lanot_log(LANOT_LOG_WARN, "infraout did not get device");
        return LANOT_OK;
    }
    int32_t code = 0;
    int32_t bits = 20;
    lanot_err_t err = driver_args_int(args, "code", 0, INT32_MAX, &code);
    if (err == LANOT_OK) {
        err = driver_args_int(args, "bitlength", 0, 255, &bits);
    }
    if (err != LANOT_OK) {
        return err;
    }
    char command[32]; /* the receive buffer of the Nano, in the Wire library */
    const int length = snprintf(command, sizeof command, "%s %x %d", device, (unsigned)code, (int)bits);
    return length < (int)sizeof command ? send(nano_of(node), command) : LANOT_ERR_INVALID_SIZE;
}

static const lanot_arg_t out_args[] = {
    {"pin", LANOT_TYPE_INT, false, NULL},
    {"value", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};
static const lanot_arg_t in_args[] = {
    {"pin", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};
static const lanot_arg_t infraout_args[] = {
    {"device", LANOT_TYPE_STRING, true, NULL},
    {"code", LANOT_TYPE_INT, false, NULL},
    {"bitlength", LANOT_TYPE_INT, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t nano_commands[] = {
    {"digital_out", "do", false, LANOT_OPEN, nano_digital_out, LANOT_ACTION, LANOT_TYPE_NONE, NULL, out_args},
    {"digital_in", "di", true, LANOT_OPEN, nano_digital_in, LANOT_READ, LANOT_TYPE_BOOL, NULL, in_args},
    {"infrain", "ii", true, LANOT_OPEN, nano_infrain, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"infraout", "io", false, LANOT_OPEN, nano_infraout, LANOT_ACTION, LANOT_TYPE_NONE, NULL, infraout_args},
    LANOT_COMMAND_END,
};

static lanot_err_t nano_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    nano_t nano;
    const lanot_err_t err = driver_i2c_open(cfg, 0x08, 100000, &nano.i2c);
    return err == LANOT_OK ? driver_create(cfg, parent, &lanot_nano_module, &nano, sizeof nano, NULL) : err;
}

const lanot_module_t lanot_nano_module = {
    "NanoI2C", 1, LANOT_ABI_VERSION, nano_probe, driver_remove, nano_commands, driver_i2c_check,
};
