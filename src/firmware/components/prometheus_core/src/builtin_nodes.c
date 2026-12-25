/*
 * Led, Digital and Adc from prometheus/__init__.py, as built-in modules.
 *
 * Uses the core C interface and nothing else, so it doubles as an example of a module.
 */
#include "lanot/lanot_core.h"

typedef struct {
    int gpio;
    bool inverted;
} pin_node_t;

static const pin_node_t *pin_of(const lanot_node_t *node) {
    return (const pin_node_t *)lanot_node_ctx(node);
}

static void pin_remove(lanot_node_t *node) {
    lanot_free(lanot_node_ctx(node));
}

/* Creates a node from the options `pin` (required) and `inverted`. */
static lanot_err_t pin_create(const lanot_config_t *cfg, lanot_node_t *parent, const lanot_module_t *module,
                              pin_node_t **out) {
    int gpio = 0;
    bool inverted = false;
    lanot_err_t err = lanot_config_pin(cfg, "pin", &gpio);
    if (err != LANOT_OK) {
        return err;
    }
    err = lanot_config_bool(cfg, "inverted", &inverted);
    if (err != LANOT_OK && err != LANOT_ERR_NOT_FOUND) {
        return err;
    }

    pin_node_t *pin = (pin_node_t *)lanot_alloc(sizeof *pin);
    if (pin == NULL) {
        return LANOT_ERR_NO_MEM;
    }
    pin->gpio = gpio;
    pin->inverted = inverted;
    err = lanot_node_create(parent, module, lanot_config_name(cfg), lanot_config_prefix(cfg), pin, NULL);
    if (err != LANOT_OK) {
        lanot_free(pin);
        return err;
    }
    *out = pin;
    return LANOT_OK;
}

static lanot_err_t read_pin(const lanot_node_t *node, bool *value) {
    const pin_node_t *pin = pin_of(node);
    bool level = false;
    const lanot_err_t err = lanot_gpio_read(pin->gpio, &level);
    *value = level != pin->inverted;
    return err;
}

/* --- Led --- */

static lanot_err_t led_set(const pin_node_t *pin, bool value) {
    return lanot_gpio_write(pin->gpio, value != pin->inverted);
}

static lanot_err_t led_on(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    (void)reply;
    return led_set(pin_of(node), true);
}

static lanot_err_t led_off(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    (void)reply;
    return led_set(pin_of(node), false);
}

/* Without an argument it reads. With one it sets, and answers what it was asked to set. */
static lanot_err_t led_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    bool value = false;
    lanot_err_t err = lanot_args_bool(args, "value", &value);
    err = err == LANOT_OK ? led_set(pin_of(node), value) : read_pin(node, &value);
    if (err == LANOT_OK) {
        lanot_reply_bool(reply, value);
    }
    return err;
}

static const lanot_arg_t led_value_args[] = {
    {"value", LANOT_TYPE_BOOL, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t led_commands[] = {
    {"on", "1", false, LANOT_OPEN, led_on, LANOT_ACTION, LANOT_TYPE_NONE, NULL, NULL},
    {"off", "0", false, LANOT_OPEN, led_off, LANOT_ACTION, LANOT_TYPE_NONE, NULL, NULL},
    {"value", "v", true, LANOT_OPEN, led_value, LANOT_WRITE, LANOT_TYPE_BOOL, NULL, led_value_args},
    LANOT_COMMAND_END,
};

static lanot_err_t led_probe(const lanot_config_t *cfg, lanot_node_t *parent);

static const lanot_module_t led_module = {
    "Led", 1, LANOT_ABI_VERSION, led_probe, pin_remove, led_commands, NULL,
};

/* Extra option: `state`, the value to set at startup. */
static lanot_err_t led_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    bool state = false;
    const lanot_err_t state_err = lanot_config_bool(cfg, "state", &state);
    if (state_err != LANOT_OK && state_err != LANOT_ERR_NOT_FOUND) {
        return state_err;
    }
    pin_node_t *pin = NULL;
    lanot_err_t err = pin_create(cfg, parent, &led_module, &pin);
    if (err == LANOT_OK) {
        err = lanot_gpio_mode(pin->gpio, LANOT_GPIO_OUTPUT);
    }
    if (err == LANOT_OK && state_err == LANOT_OK) {
        err = led_set(pin, state);
    }
    return err;
}

/* --- Digital --- */

static lanot_err_t digital_value(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    bool value = false;
    const lanot_err_t err = read_pin(node, &value);
    if (err == LANOT_OK) {
        lanot_reply_bool(reply, value);
    }
    return err;
}

static const lanot_command_t digital_commands[] = {
    {"value", "v", true, LANOT_OPEN, digital_value, LANOT_READ, LANOT_TYPE_BOOL, NULL, NULL},
    LANOT_COMMAND_END,
};

static lanot_err_t digital_probe(const lanot_config_t *cfg, lanot_node_t *parent);

static const lanot_module_t digital_module = {
    "Digital", 1, LANOT_ABI_VERSION, digital_probe, pin_remove, digital_commands, NULL,
};

static lanot_err_t digital_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    pin_node_t *pin = NULL;
    const lanot_err_t err = pin_create(cfg, parent, &digital_module, &pin);
    return err == LANOT_OK ? lanot_gpio_mode(pin->gpio, LANOT_GPIO_INPUT) : err;
}

/* --- Adc --- */

static lanot_err_t adc_read(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    int32_t value = 0;
    const lanot_err_t err = lanot_adc_read(pin_of(node)->gpio, &value);
    if (err == LANOT_OK) {
        lanot_reply_int(reply, value);
    }
    return err;
}

static const lanot_command_t adc_commands[] = {
    {"read", "r", true, LANOT_OPEN, adc_read, LANOT_READ, LANOT_TYPE_INT, NULL, NULL},
    LANOT_COMMAND_END,
};

static lanot_err_t adc_probe(const lanot_config_t *cfg, lanot_node_t *parent);

static const lanot_module_t adc_module = {
    "Adc", 1, LANOT_ABI_VERSION, adc_probe, pin_remove, adc_commands, NULL,
};

static lanot_err_t adc_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    pin_node_t *pin = NULL;
    return pin_create(cfg, parent, &adc_module, &pin);
}

/* --- Registration --- */

lanot_err_t lanot_register_builtin_modules(void);

lanot_err_t lanot_register_builtin_modules(void) {
    static const lanot_module_t *const modules[] = {&led_module, &digital_module, &adc_module};
    lanot_err_t result = LANOT_OK;
    for (size_t i = 0; i < sizeof modules / sizeof modules[0]; ++i) {
        const lanot_err_t err = lanot_module_register(modules[i]);
        if (result == LANOT_OK) {
            result = err;
        }
    }
    return result;
}
