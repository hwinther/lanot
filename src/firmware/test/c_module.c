/* A module in plain C that registers itself. Proves that the header is valid C11 and enough on its own. */
#include "lanot/lanot_core.h"

int c_module_probed; /* contexts in use */

static lanot_err_t name_of(lanot_node_t *node, const lanot_args_t *args, lanot_reply_t *reply) {
    (void)args;
    lanot_reply_str(reply, lanot_node_name(node));
    return LANOT_OK;
}

static const lanot_command_t commands[] = {
    {.name = "name", .data = "n", .replies = true, .handler = name_of, .kind = LANOT_READ, .type = LANOT_TYPE_STRING},
    LANOT_COMMAND_END,
};

static void remove_node(lanot_node_t *node) {
    if (lanot_node_ctx(node) != NULL) {
        lanot_free(lanot_node_ctx(node));
        --c_module_probed;
    }
}

static lanot_err_t probe(const lanot_config_t *cfg, lanot_node_t *parent);

static const lanot_module_t c_module = {
    .name = "CModule",
    .version = 1,
    .abi_version = LANOT_ABI_VERSION,
    .probe = probe,
    .remove = remove_node,
    .commands = commands,
};

static lanot_err_t probe(const lanot_config_t *cfg, lanot_node_t *parent) {
    void *ctx = lanot_alloc(16);
    if (ctx == NULL) {
        return LANOT_ERR_NO_MEM;
    }
    lanot_node_t *node = NULL;
    lanot_err_t err = lanot_node_create(parent, &c_module, lanot_config_name(cfg), lanot_config_prefix(cfg), ctx, &node);
    if (err != LANOT_OK) {
        lanot_free(ctx);
        return err;
    }
    ++c_module_probed;
    err = lanot_node_create(node, &c_module, "child", "h", NULL, NULL);
    if (err != LANOT_OK) {
        return err;
    }
    bool fail = false;
    err = lanot_config_bool(cfg, "fail", &fail);
    if (err != LANOT_OK && err != LANOT_ERR_NOT_FOUND) {
        return err;
    }
    return fail ? LANOT_FAIL : LANOT_OK; /* the core removes the nodes again */
}

LANOT_MODULE_AUTOREGISTER(c_module)
