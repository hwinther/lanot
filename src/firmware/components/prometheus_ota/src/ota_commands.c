/*
 * The command `ota`, and the module "Ota" with the option `url`.
 *
 * Starting an update needs a signature. `source` stores another address, for which `allow_unsigned` is not enough: without
 * a public key in the image, whoever chooses the address chooses the firmware. No other command takes an address.
 */
#include <string.h>

#include "lanot/lanot_ota.h"

static void start(lanot_reply_t *reply) {
    switch (lanot_ota_start()) {
        case LANOT_OTA_STARTED: lanot_reply_str(reply, "Update started"); return;
        case LANOT_OTA_NO_SOURCE: lanot_reply_str(reply, "No update source configured"); return;
        case LANOT_OTA_BUSY: lanot_reply_str(reply, "An update is running already"); return;
        case LANOT_OTA_ON_TRIAL: lanot_reply_str(reply, "The running image is still on trial"); return;
        case LANOT_OTA_TOO_SOON: lanot_reply_str(reply, "Too soon after the last attempt"); return;
        case LANOT_OTA_NO_KEY: lanot_reply_str(reply, "Updates are off, this image has no public key"); return;
        case LANOT_OTA_FAILED: break;
    }
    lanot_reply_str(reply, "Out of memory");
}

static bool ota_command(void *ctx, const char *command, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)ctx;
    (void)args;
    if (strcmp(command, "ota") != 0) {
        return false;
    }
    start(reply);
    return true;
}

static const char *state_name(lanot_ota_state_t state) {
    switch (state) {
        case LANOT_OTA_IDLE: return "idle";
        case LANOT_OTA_CONNECTING: return "connecting";
        case LANOT_OTA_DOWNLOADING: return "downloading";
        case LANOT_OTA_VERIFYING: return "verifying";
        case LANOT_OTA_RESTARTING: return "restarting";
    }
    return "unknown";
}

static lanot_err_t ota_start(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    start(reply);
    return LANOT_OK;
}

static lanot_err_t ota_mode(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_ota_status_t status;
    lanot_ota_get_status(&status);
    lanot_reply_str(reply, state_name(status.state));
    return LANOT_OK;
}

static lanot_err_t ota_progress(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_ota_status_t status;
    lanot_ota_get_status(&status);
    lanot_reply_int(reply, status.percent);
    return LANOT_OK;
}

static lanot_err_t ota_error(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_ota_status_t status;
    lanot_ota_get_status(&status);
    lanot_reply_str(reply, status.error[0] != '\0' ? status.error : "none");
    return LANOT_OK;
}

/* None before the source has offered one. */
static lanot_err_t ota_version(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_ota_status_t status;
    lanot_ota_get_status(&status);
    if (status.version[0] != '\0') {
        lanot_reply_str(reply, status.version);
    }
    return LANOT_OK;
}

/* A reading of its own and not a state of `mode`, which is about an update and says "idle" for all of the trial. */
static lanot_err_t ota_trial(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_reply_bool(reply, lanot_ota_on_trial());
    return LANOT_OK;
}

/* Open, so that a client can tell whether an update makes sense at all. Not where the address points to. */
static lanot_err_t ota_has_source(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_reply_bool(reply, strcmp(lanot_ota_describe_source(), "none") != 0);
    return LANOT_OK;
}

/* Without `url` it tells where the address comes from. Never the address itself, not even to someone who may change it: over
 * the network the answer is readable for others. The serial console shows it when it is stored and at the start. */
static lanot_err_t ota_source(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    if (!lanot_args_has(args, "url")) {
        lanot_reply_str(reply, lanot_ota_describe_source());
        return LANOT_OK;
    }
    const char *url = lanot_args_str(args, "url");
    const char *problem = lanot_ota_change_source(url != NULL ? url : "");
    lanot_reply_str(reply, problem != NULL ? problem : "ok");
    return LANOT_OK;
}

static const lanot_arg_t ota_source_args[] = {
    {"url", LANOT_TYPE_STRING, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t ota_commands[] = {
    {"start", "s", true, LANOT_SIGNED, ota_start, LANOT_ACTION, LANOT_TYPE_STRING, NULL, NULL},
    {"mode", "m", true, LANOT_OPEN, ota_mode, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"progress", "p", true, LANOT_OPEN, ota_progress, LANOT_READ, LANOT_TYPE_INT, "%", NULL},
    {"error", "e", true, LANOT_OPEN, ota_error, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"version", "v", true, LANOT_OPEN, ota_version, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"trial", "t", true, LANOT_OPEN, ota_trial, LANOT_READ, LANOT_TYPE_BOOL, NULL, NULL},
    {"has_source", "h", true, LANOT_OPEN, ota_has_source, LANOT_READ, LANOT_TYPE_BOOL, NULL, NULL},
    {"source", "u", true, LANOT_KEY_OR_SETUP, ota_source, LANOT_ACTION, LANOT_TYPE_STRING, NULL, ota_source_args},
    LANOT_COMMAND_END,
};

static lanot_err_t ota_probe(const lanot_config_t *cfg, lanot_node_t *parent);

static const lanot_module_t ota_module = {
    .name = "Ota",
    .version = 1,
    .abi_version = LANOT_ABI_VERSION,
    .probe = ota_probe,
    .commands = ota_commands,
};

static lanot_err_t ota_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    const char *url = lanot_config_str(cfg, "url");
    if (url != NULL) {
        const lanot_err_t err = lanot_ota_set_source(url);
        if (err != LANOT_OK) {
            return err;
        }
    }
    return lanot_node_create(parent, &ota_module, lanot_config_name(cfg), lanot_config_prefix(cfg), NULL, NULL);
}

lanot_err_t lanot_ota_register(void) {
    const lanot_err_t err = lanot_module_register(&ota_module);
    return err == LANOT_OK ? lanot_custom_command_register("ota", LANOT_SIGNED, ota_command, NULL) : err;
}
