/*
 * The network commands: `connect <ssid>:<password>` as in the Python version, and the module "Network".
 *
 * Credentials can only be changed while the setup network is open, and the core lets only its clients and signed requests
 * do that. A password that comes over another network is readable for everyone there, signed or not. The exception is
 * lanot_net_local_command(), for a console on the device itself.
 * No answer or log message contains a password.
 */
#include <stdio.h>
#include <string.h>

#include "lanot/lanot_net.h"

static const char *const SETUP_ONLY = "Only available in setup mode";

static bool setup_open(void) {
    lanot_net_status_t status;
    return lanot_net_get_status(&status) == LANOT_OK && status.setup_open;
}

bool lanot_net_is_setup_client(uint32_t client, uint32_t local) {
    static const uint8_t own[4] = {192, 168, 4, 1}; /* LANOT_NET_SETUP_ADDRESS */
    static const char prefix[] = "192.168.4.";
    lanot_net_status_t status;
    if (lanot_net_get_status(&status) != LANOT_OK || !status.setup_open) {
        return false;
    }
    /* The address is the one on the setup network unless it is connected */
    if (status.mode != LANOT_NET_SETUP && strncmp(status.ip, prefix, sizeof prefix - 1) == 0) {
        return false;
    }
    /* Packets for the setup address also arrive over the other network, so both have to fit. The answers go to the setup
     * network then, and a TCP connection needs them. */
    return memcmp(&local, own, 4) == 0 && memcmp(&client, own, 3) == 0 && client != local;
}

/* Answers with a text whether it worked or not, so that the user sees the reason. */
static void connect_to(const char *ssid, const char *password, lanot_reply_t *reply) {
    const lanot_err_t err = lanot_net_set_credentials(ssid, password);
    if (err == LANOT_ERR_INVALID_ARG) {
        lanot_reply_str(reply, "Invalid ssid or password length");
    } else if (err != LANOT_OK) {
        lanot_reply_str(reply, "Busy, try again");
    } else {
        char text[LANOT_NET_SSID_SIZE + 16];
        snprintf(text, sizeof text, "Connecting to %s", ssid);
        lanot_reply_str(reply, text);
    }
}

/* --- connect <ssid>:<password> --- */

static const char CONNECT[] = "connect ";
#define CONNECT_LENGTH (sizeof CONNECT - 1)

static bool is_connect(const char *command) {
    return strncmp(command, CONNECT, CONNECT_LENGTH) == 0;
}

static void run_connect(const char *command, lanot_reply_t *reply) {
    const char *ssid = command + CONNECT_LENGTH;
    const char *colon = strchr(ssid, ':');
    if (colon == NULL) {
        lanot_reply_str(reply, "Missing : between ssid and password");
        return;
    }
    char name[LANOT_NET_SSID_SIZE];
    const size_t length = (size_t)(colon - ssid);
    if (length >= sizeof name) {
        lanot_reply_str(reply, "Invalid ssid or password length");
        return;
    }
    memcpy(name, ssid, length);
    name[length] = '\0';
    connect_to(name, colon + 1, reply);
}

static bool connect_command(void *ctx, const char *command, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)ctx;
    (void)args;
    if (!is_connect(command)) {
        return false;
    }
    if (setup_open()) {
        run_connect(command, reply);
    } else {
        lanot_reply_str(reply, SETUP_ONLY);
    }
    return true;
}

/* --- On the device itself --- */

static void answer_request(lanot_err_t err, lanot_reply_t *reply) {
    lanot_reply_str(reply, err == LANOT_OK ? "ok" : "Busy, try again");
}

bool lanot_net_local_command(const char *line, lanot_reply_t *reply) {
    if (is_connect(line)) {
        run_connect(line, reply);
    } else if (strcmp(line, "forget") == 0) {
        answer_request(lanot_net_forget(), reply);
    } else if (strcmp(line, "setup") == 0) {
        answer_request(lanot_net_open_setup(), reply);
    } else {
        return false;
    }
    return true;
}

bool lanot_net_hides_input(const char *line, size_t length) {
    static const char option[] = "password=";
    const size_t option_length = sizeof option - 1;
    if (length >= CONNECT_LENGTH && memcmp(line, CONNECT, CONNECT_LENGTH) == 0) {
        return memchr(line, ':', length) != NULL;
    }
    for (size_t i = 0; i + option_length <= length; ++i) {
        if (memcmp(line + i, option, option_length) == 0) {
            return true;
        }
    }
    return false;
}

/* --- Network --- */

static const char *mode_name(lanot_net_mode_t mode) {
    switch (mode) {
        case LANOT_NET_OFF: return "off";
        case LANOT_NET_CONNECTING: return "connecting";
        case LANOT_NET_CONNECTED: return "connected";
        case LANOT_NET_SETUP: return "setup";
    }
    return "unknown";
}

static const char *error_name(lanot_net_error_t error) {
    switch (error) {
        case LANOT_NET_ERROR_NONE: return "none";
        case LANOT_NET_ERROR_NOT_FOUND: return "not found";
        case LANOT_NET_ERROR_AUTH: return "wrong password";
        case LANOT_NET_ERROR_TIMEOUT: return "timeout";
        case LANOT_NET_ERROR_OTHER: return "failed";
    }
    return "unknown";
}

static lanot_err_t network_mode(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_status_t status;
    const lanot_err_t err = lanot_net_get_status(&status);
    if (err == LANOT_OK) {
        lanot_reply_str(reply, mode_name(status.mode));
    }
    return err;
}

static lanot_err_t network_error(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_status_t status;
    const lanot_err_t err = lanot_net_get_status(&status);
    if (err == LANOT_OK) {
        lanot_reply_str(reply, error_name(status.error));
    }
    return err;
}

static lanot_err_t network_ssid(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_status_t status;
    const lanot_err_t err = lanot_net_get_status(&status);
    if (err == LANOT_OK) {
        lanot_reply_str(reply, status.ssid);
    }
    return err;
}

static lanot_err_t network_ip(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_status_t status;
    const lanot_err_t err = lanot_net_get_status(&status);
    if (err == LANOT_OK) {
        lanot_reply_str(reply, status.ip);
    }
    return err;
}

/* None when it is not connected. */
static lanot_err_t network_rssi(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_status_t status;
    const lanot_err_t err = lanot_net_get_status(&status);
    if (err == LANOT_OK && status.rssi != 0) {
        lanot_reply_int(reply, status.rssi);
    }
    return err;
}

static void write_text(lanot_reply_t *reply, const char *text) {
    lanot_reply_write(reply, text, strlen(text));
}

static void write_number(lanot_reply_t *reply, const char *before, uint32_t number, const char *after) {
    char digits[11];
    snprintf(digits, sizeof digits, "%lu", (unsigned long)number);
    write_text(reply, before);
    write_text(reply, digits);
    write_text(reply, after);
}

static void write_reason(lanot_reply_t *reply, const lanot_net_link_t *link) {
    write_number(reply, "", link->reason, " ");
    write_text(reply, link->reason_name);
}

static void write_signal(lanot_reply_t *reply, const char *before, int rssi) {
    write_text(reply, before);
    write_number(reply, "-", (uint32_t)-rssi, " dBm");
}

void lanot_net_write_link(lanot_reply_t *reply) {
    lanot_net_link_t link;
    if (lanot_net_get_link(&link) != LANOT_OK) {
        return;
    }
    if (link.connected) {
        write_number(reply, "; WiFi: connected for ", link.connected_s, " s");
    } else {
        write_text(reply, "; WiFi: not connected");
    }
    if (link.lowest_rssi != 0) {
        write_signal(reply, ", lowest signal ", link.lowest_rssi);
    }
    write_number(reply, ", ", link.disconnects, link.disconnects == 1 ? " disconnect" : " disconnects");
    if (link.reason_name != NULL) {
        write_number(reply, ", the last ", link.last_disconnect_s, " s ago");
        if (link.last_rssi != 0) {
            write_signal(reply, " at ", link.last_rssi);
        }
        write_text(reply, ": ");
        write_reason(reply, &link);
    }
}

static lanot_err_t network_disconnects(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_link_t link;
    const lanot_err_t err = lanot_net_get_link(&link);
    if (err == LANOT_OK) {
        lanot_reply_int(reply, link.disconnects);
    }
    return err;
}

/* The next two answer None when there was none. */
static lanot_err_t network_last_disconnect(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_link_t link;
    const lanot_err_t err = lanot_net_get_link(&link);
    if (err == LANOT_OK && link.reason_name != NULL) {
        lanot_reply_int(reply, link.last_disconnect_s);
    }
    return err;
}

static lanot_err_t network_disconnect_reason(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_link_t link;
    const lanot_err_t err = lanot_net_get_link(&link);
    if (err == LANOT_OK && link.reason_name != NULL) {
        lanot_reply_begin(reply);
        write_reason(reply, &link);
        lanot_reply_end(reply);
    }
    return err;
}

/* The next two answer None until something has been measured, and the second one until there was a disconnect. */
static lanot_err_t network_lowest_rssi(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_link_t link;
    const lanot_err_t err = lanot_net_get_link(&link);
    if (err == LANOT_OK && link.lowest_rssi != 0) {
        lanot_reply_int(reply, link.lowest_rssi);
    }
    return err;
}

static lanot_err_t network_disconnect_rssi(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_link_t link;
    const lanot_err_t err = lanot_net_get_link(&link);
    if (err == LANOT_OK && link.last_rssi != 0) {
        lanot_reply_int(reply, link.last_rssi);
    }
    return err;
}

/* None when it is not connected. */
static lanot_err_t network_connected_for(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_net_link_t link;
    const lanot_err_t err = lanot_net_get_link(&link);
    if (err == LANOT_OK && link.connected) {
        lanot_reply_int(reply, link.connected_s);
    }
    return err;
}

/* For the web UI, which offers its setup page then. `mode` does not tell: it is `connected` when the setup network was
 * opened by hand on a device that is on a network. */
static lanot_err_t network_setup_open(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    lanot_reply_bool(reply, setup_open());
    return LANOT_OK;
}

static lanot_err_t network_connect(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    const char *ssid = lanot_args_str(args, "ssid");
    if (ssid == NULL) {
        lanot_reply_str(reply, "Missing ssid");
        return LANOT_OK;
    }
    if (setup_open()) {
        connect_to(ssid, lanot_args_str(args, "password"), reply);
    } else {
        lanot_reply_str(reply, SETUP_ONLY);
    }
    return LANOT_OK;
}

static lanot_err_t network_forget(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    if (!setup_open()) {
        lanot_reply_str(reply, SETUP_ONLY);
        return LANOT_OK;
    }
    answer_request(lanot_net_forget(), reply);
    return LANOT_OK;
}

/* --- Networks in range --- */

/* What the names may take in JSON, so that the answer fits on every chip: the ESP8266 has the smallest buffer for answers,
 * 1088 bytes, of which HTTP needs up to 304 for the rest. */
#define NETWORKS_SIZE 720

static size_t json_length(const char *text) {
    size_t length = 0;
    for (; *text != '\0'; ++text) {
        const unsigned char c = (unsigned char)*text;
        /* \u00e6 for two bytes, and at most as much for longer characters */
        length += c >= 0x80 ? 3 : c == '"' || c == '\\' ? 2 : 1;
    }
    return length;
}

static lanot_err_t network_scan(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    if (!setup_open()) {
        lanot_reply_str(reply, SETUP_ONLY);
        return LANOT_OK;
    }
    answer_request(lanot_net_scan(), reply);
    return LANOT_OK;
}

/* None until the scan is over. Then the names with a tab between them, which no name has in it. */
static lanot_err_t network_networks(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)node;
    (void)args;
    if (!setup_open()) {
        lanot_reply_str(reply, SETUP_ONLY);
        return LANOT_OK;
    }
    char name[LANOT_NET_SSID_SIZE];
    lanot_err_t err = lanot_net_network(0, &name);
    if (err == LANOT_ERR_INVALID_STATE) {
        lanot_reply_none(reply);
        return LANOT_OK;
    }
    size_t used = 0;
    lanot_reply_begin(reply);
    for (size_t i = 0; err == LANOT_OK; err = lanot_net_network(++i, &name)) {
        used += json_length(name) + 2;
        if (used > NETWORKS_SIZE) {
            break;
        }
        if (i > 0) {
            lanot_reply_write(reply, "\t", 1);
        }
        lanot_reply_write(reply, name, strlen(name));
    }
    lanot_reply_end(reply);
    return LANOT_OK;
}

static const lanot_arg_t connect_args[] = {
    {"ssid", LANOT_TYPE_STRING, true, NULL},
    {"password", LANOT_TYPE_STRING, false, NULL},
    LANOT_ARG_END,
};

static const lanot_command_t network_commands[] = {
    {"mode", "m", true, LANOT_OPEN, network_mode, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"error", "e", true, LANOT_OPEN, network_error, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"ssid", "s", true, LANOT_OPEN, network_ssid, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"ip", "i", true, LANOT_OPEN, network_ip, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"rssi", "r", true, LANOT_OPEN, network_rssi, LANOT_READ, LANOT_TYPE_INT, "dBm", NULL},
    {"setup_open", "o", true, LANOT_OPEN, network_setup_open, LANOT_READ, LANOT_TYPE_BOOL, NULL, NULL},
    {"connected_for", "t", true, LANOT_OPEN, network_connected_for, LANOT_READ, LANOT_TYPE_INT, "s", NULL},
    {"disconnects", "d", true, LANOT_OPEN, network_disconnects, LANOT_READ, LANOT_TYPE_INT, NULL, NULL},
    {"last_disconnect", "l", true, LANOT_OPEN, network_last_disconnect, LANOT_READ, LANOT_TYPE_INT, "s", NULL},
    {"disconnect_reason", "y", true, LANOT_OPEN, network_disconnect_reason, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"disconnect_rssi", "x", true, LANOT_OPEN, network_disconnect_rssi, LANOT_READ, LANOT_TYPE_INT, "dBm", NULL},
    {"lowest_rssi", "b", true, LANOT_OPEN, network_lowest_rssi, LANOT_READ, LANOT_TYPE_INT, "dBm", NULL},
    {"connect", "c", true, LANOT_SIGNED_OR_SETUP, network_connect, LANOT_ACTION, LANOT_TYPE_STRING, NULL, connect_args},
    {"scan", "a", true, LANOT_SIGNED_OR_SETUP, network_scan, LANOT_ACTION, LANOT_TYPE_STRING, NULL, NULL},
    {"networks", "n", true, LANOT_OPEN, network_networks, LANOT_READ, LANOT_TYPE_STRING, NULL, NULL},
    {"forget", "f", true, LANOT_SIGNED_OR_SETUP, network_forget, LANOT_ACTION, LANOT_TYPE_STRING, NULL, NULL},
    LANOT_COMMAND_END,
};

static lanot_err_t network_probe(const lanot_config_t *cfg, lanot_node_t *parent);

static const lanot_module_t network_module = {
    "Network", 1, LANOT_ABI_VERSION, network_probe, NULL, network_commands, NULL,
};

static lanot_net_power_save_t power_save = LANOT_NET_POWER_SAVE_OFF;

lanot_net_power_save_t lanot_net_configured_power_save(void) {
    return power_save;
}

/* A mistake is no reason to go without the module: the device has to stay reachable. */
static lanot_net_power_save_t read_power_save(const char *value) {
    if (value == NULL || strcmp(value, "off") == 0) {
        return LANOT_NET_POWER_SAVE_OFF;
    }
    if (strcmp(value, "min") == 0) {
        return LANOT_NET_POWER_SAVE_MIN;
    }
    if (strcmp(value, "max") == 0) {
        return LANOT_NET_POWER_SAVE_MAX;
    }
    lanot_log(LANOT_LOG_ERROR, "Network: power_save is none of off, min and max, taking it as off");
    return LANOT_NET_POWER_SAVE_OFF;
}

static lanot_err_t network_probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    power_save = read_power_save(lanot_config_str(cfg, "power_save"));
    return lanot_node_create(parent, &network_module, lanot_config_name(cfg), lanot_config_prefix(cfg), NULL, NULL);
}

lanot_err_t lanot_net_register(void) {
    const lanot_err_t err = lanot_module_register(&network_module);
    if (err != LANOT_OK) {
        return err;
    }
    return lanot_custom_command_register("connect", LANOT_SIGNED_OR_SETUP, connect_command, NULL);
}
