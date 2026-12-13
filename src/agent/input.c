/* Clicks and keys on the person's own desktop. Off unless turned on in Settings > Agent; then only in apps
 * the access rules list, and each action needs approval (or approval for the rest of the conversation). */
#include "agent.h"
#include <string.h>

extern double context_scale;

static GHashTable *trusted; /* "conv-id\napp" allowed for the rest of a conversation */

typedef struct {
    AgentRun *run;
    char *tool_id;
    ToolDone done;
    char *name;
    JsonObject *input;
    char *app;
} Action;

static void action_free(Action *a) {
    g_free(a->tool_id);
    g_free(a->name);
    if (a->input) json_object_unref(a->input);
    g_free(a->app);
    g_free(a);
}

static void finish(Action *a, const char *text, gboolean error) {
    JsonNode *n = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(n, text);
    a->done(a->run, a->tool_id, n, error);
    action_free(a);
}

static gboolean wayland(void) { return g_getenv("WAYLAND_DISPLAY") != NULL; }

/* The app that has the keyboard focus: its WM class (X11) or app ID (Wayland, from Stillo's compositor). */
static char *focused_app(void) {
    char *out = NULL;
    if (wayland()) return wl_input_focused_app();
    if (g_spawn_command_line_sync("xdotool getactivewindow getwindowclassname", &out, NULL, NULL, NULL) && out)
        return g_strstrip(out);
    g_free(out);
    return NULL;
}

static gboolean perform_wayland(Action *a) {
    JsonObject *in = a->input;
    if (g_strcmp0(a->name, "screen_click") == 0)
        return wl_input_click((int)(aj_int(in, "x", 0) * context_scale), (int)(aj_int(in, "y", 0) * context_scale),
                              (unsigned)aj_int(in, "button", 1));
    if (g_strcmp0(a->name, "screen_type") == 0) return wl_input_type(aj_str(in, "text") ? aj_str(in, "text") : "");
    return wl_input_key(aj_str(in, "key") ? aj_str(in, "key") : "");
}

/* The overlay covers the screen and holds the keyboard; it steps aside while an action runs. */
static gboolean perform_later(gpointer data);

static void perform(Action *a) {
    ui_hide();
    g_timeout_add(250, perform_later, a);
}

static gboolean perform_later(gpointer data) {
    Action *a = data;
    if (wayland()) {
        if (perform_wayland(a)) finish(a, "Done. Take a screenshot to check the result.", FALSE);
        else finish(a, "Could not control the desktop: this needs Stillo's own Wayland session.", TRUE);
        return G_SOURCE_REMOVE;
    }
    GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
    JsonObject *in = a->input;
    g_ptr_array_add(argv, g_strdup("xdotool"));
    if (g_strcmp0(a->name, "screen_click") == 0) {
        g_ptr_array_add(argv, g_strdup("mousemove"));
        g_ptr_array_add(argv, g_strdup_printf("%d", (int)(aj_int(in, "x", 0) * context_scale)));
        g_ptr_array_add(argv, g_strdup_printf("%d", (int)(aj_int(in, "y", 0) * context_scale)));
        g_ptr_array_add(argv, g_strdup("click"));
        g_ptr_array_add(argv, g_strdup_printf("%d", (int)aj_int(in, "button", 1)));
    } else if (g_strcmp0(a->name, "screen_type") == 0) {
        g_ptr_array_add(argv, g_strdup("type"));
        g_ptr_array_add(argv, g_strdup("--"));
        g_ptr_array_add(argv, g_strdup(aj_str(in, "text") ? aj_str(in, "text") : ""));
    } else {
        g_ptr_array_add(argv, g_strdup("key"));
        g_ptr_array_add(argv, g_strdup("--"));
        g_ptr_array_add(argv, g_strdup(aj_str(in, "key") ? aj_str(in, "key") : ""));
    }
    g_ptr_array_add(argv, NULL);
    GError *error = NULL;
    int status = 0;
    char *err = NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL, NULL,
                               NULL, NULL, &err, &status, &error);
    g_ptr_array_unref(argv);
    if (!ok) {
        char *msg = g_strdup_printf("Could not control the desktop: %s (install xdotool)", error->message);
        g_error_free(error);
        finish(a, msg, TRUE);
        g_free(msg);
    } else if (!g_spawn_check_wait_status(status, NULL)) {
        char *msg = g_strdup_printf("The desktop action failed: %s", err && *err ? g_strstrip(err) : "unknown error");
        finish(a, msg, TRUE);
        g_free(msg);
    } else finish(a, "Done. Take a screenshot to check the result.", FALSE);
    g_free(err);
    return G_SOURCE_REMOVE;
}

static void decided(AgentRun *run, gboolean yes, gpointer data) {
    Action *a = data;
    audit_log(run->id, a->name, a->app, yes ? "approved" : "denied");
    if (!yes) finish(a, "The person did not allow this action on their desktop.", TRUE);
    else perform(a);
}

void input_trust(const char *conv, const char *app) {
    if (!trusted) trusted = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_hash_table_add(trusted, g_strdup_printf("%s\n%s", conv, app));
}

void desktop_input(AgentRun *run, const char *tool_id, const char *name, JsonObject *input, ToolDone done) {
    Action *a = g_new0(Action, 1);
    a->run = run;
    a->tool_id = g_strdup(tool_id);
    a->done = done;
    a->name = g_strdup(name);
    a->input = input ? json_object_ref(input) : json_object_new();
    if (!rules_desktop_control()) {
        audit_log(run->id, name, NULL, "desktop control is off");
        finish(a, "Control of the person's desktop is turned off in Settings > Agent.", TRUE);
        return;
    }
    a->app = focused_app();
    if (!a->app || rules_app(a->app) == RULE_DENY) {
        audit_log(run->id, name, a->app, "app not allowed");
        char *msg = g_strdup_printf("The focused app (%s) is not one the person lets the agent control. "
                                    "Allowed apps are listed in Settings > Agent > Access.",
                                    a->app ? a->app : "unknown");
        finish(a, msg, TRUE);
        g_free(msg);
        return;
    }
    char *key = g_strdup_printf("%s\n%s", run->conv->id, a->app);
    gboolean ok = trusted && g_hash_table_contains(trusted, key);
    g_free(key);
    if (ok) {
        audit_log(run->id, name, a->app, "allowed for this chat");
        perform(a);
        return;
    }
    char *detail;
    if (g_strcmp0(name, "screen_click") == 0)
        detail = g_strdup_printf("Click at %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT " in %s", aj_int(a->input, "x", 0),
                                 aj_int(a->input, "y", 0), a->app);
    else if (g_strcmp0(name, "screen_type") == 0)
        detail = g_strdup_printf("Type into %s: %s", a->app, aj_str(a->input, "text") ? aj_str(a->input, "text") : "");
    else detail = g_strdup_printf("Press %s in %s", aj_str(a->input, "key") ? aj_str(a->input, "key") : "", a->app);
    tools_ask(run, "desktop", "Control your desktop", detail, a->app, decided, a);
    g_free(detail);
}
