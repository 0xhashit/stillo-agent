/* Desktop control on Stillo's Wayland session: stillo-agent-input-v1, a private protocol that the compositor
 * offers to the stillo-agent program only. A short-lived connection of its own per action keeps it simple. */
#include "agent.h"
#include <string.h>
#include <wayland-client.h>
#include "stillo-agent-input-v1-client-protocol.h"

typedef struct {
    struct stillo_agent_input_v1 *input;
    char *focused;
} Conn;

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *iface, uint32_t version) {
    (void)version;
    Conn *c = data;
    if (strcmp(iface, stillo_agent_input_v1_interface.name) == 0)
        c->input = wl_registry_bind(registry, name, &stillo_agent_input_v1_interface, 1);
}

static void global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data, (void)registry, (void)name;
}

static const struct wl_registry_listener registry_listener = {global, global_remove};

static void focused(void *data, struct stillo_agent_input_v1 *input, const char *app) {
    (void)input;
    Conn *c = data;
    g_free(c->focused);
    c->focused = g_strdup(app);
}

static const struct stillo_agent_input_v1_listener input_listener = {focused};

/* op: "query", "click", "type" or "key". Returns FALSE when Stillo's compositor does not offer the protocol. */
static gboolean run(const char *op, int x, int y, unsigned button, const char *text, char **app) {
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) return FALSE;
    Conn c = {0};
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, &c);
    wl_display_roundtrip(display);
    gboolean ok = c.input != NULL;
    if (ok) {
        stillo_agent_input_v1_add_listener(c.input, &input_listener, &c);
        if (g_str_equal(op, "query")) stillo_agent_input_v1_query(c.input);
        else if (g_str_equal(op, "click")) stillo_agent_input_v1_click(c.input, x, y, button);
        else if (g_str_equal(op, "type")) stillo_agent_input_v1_type(c.input, text);
        else stillo_agent_input_v1_key(c.input, text);
        ok = wl_display_roundtrip(display) >= 0;
        if (app) *app = g_steal_pointer(&c.focused);
        stillo_agent_input_v1_destroy(c.input);
        wl_display_roundtrip(display);
    }
    g_free(c.focused);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return ok;
}

gboolean wl_input_available(void) { return run("query", 0, 0, 0, NULL, NULL); }

char *wl_input_focused_app(void) {
    char *app = NULL;
    if (!run("query", 0, 0, 0, NULL, &app)) return NULL;
    if (app && !*app) g_clear_pointer(&app, g_free);
    return app;
}

gboolean wl_input_click(int x, int y, unsigned button) { return run("click", x, y, button, NULL, NULL); }
gboolean wl_input_type(const char *text) { return run("type", 0, 0, 0, text, NULL); }
gboolean wl_input_key(const char *combo) { return run("key", 0, 0, 0, combo, NULL); }
