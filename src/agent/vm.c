/* The agent's own VM: a FlintVM "ai-desktop" environment (Firecracker microVM with XFCE and Chromium).
 *
 * `flint desktop NAME --endpoint-file FILE` runs the desktop and publishes a private control socket. Each
 * control request is one JSON line on that socket and one JSON line back (see FlintVM's
 * skills/flint-environments/references/controls.md). The overlay's live view polls screenshots through the
 * same socket, and the person's clicks and keys in the view are sent as control requests too. */
#include "agent.h"
#include <glib/gstdio.h>
#include <string.h>

static GSubprocess *desktop;
static char *control_socket;
static char *viewer_json;
static char *state; /* "stopped", "starting", "running", "failed" */
static char *last_error;
static GPtrArray *start_waiters;

static void set_state(const char *s, const char *error) {
    g_free(state);
    state = g_strdup(s);
    g_free(last_error);
    last_error = g_strdup(error);
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "vm");
    json_object_set_member(e, "status", vm_status_json());
    ui_send(e);
}

char *vm_flint_path(void) {
    GSettings *s = agent_settings();
    char *configured = s ? g_settings_get_string(s, "flint-binary") : NULL;
    if (configured && *configured && g_file_test(configured, G_FILE_TEST_IS_EXECUTABLE)) return configured;
    g_free(configured);
    /* Once stillo-flint-setup has run, go through stillo-flint: it runs flint in a delegated, capped cgroup with
     * the bounded storage and the verified Firecracker pins, which flint doctor and flint desktop require. */
    char *env = g_build_filename(g_get_user_config_dir(), "stillo", "flint.env", NULL);
    gboolean set_up = g_file_test(env, G_FILE_TEST_IS_REGULAR);
    g_free(env);
    char *found = g_find_program_in_path("flint");
    char *bounded = set_up && found ? g_find_program_in_path("stillo-flint") : NULL;
    if (bounded) {
        g_free(found);
        return bounded;
    }
    if (found) return found;
    char *local = g_build_filename(g_get_home_dir(), ".local", "bin", "flint", NULL);
    if (g_file_test(local, G_FILE_TEST_IS_EXECUTABLE)) return local;
    g_free(local);
    return NULL;
}

static char *vm_name(void) {
    GSettings *s = agent_settings();
    char *name = s ? g_settings_get_string(s, "vm-name") : NULL;
    if (!name || !*name) {
        g_free(name);
        name = g_strdup("stillo-agent");
    }
    return name;
}

gboolean vm_available(char **why) {
    char *flint = vm_flint_path();
    if (!flint) {
        if (why) *why = g_strdup("FlintVM is not installed. Settings > Agent shows how to set it up.");
        return FALSE;
    }
    g_free(flint);
    if (!g_file_test("/dev/kvm", G_FILE_TEST_EXISTS)) {
        if (why) *why = g_strdup("This computer has no /dev/kvm, which the VM needs.");
        return FALSE;
    }
    return TRUE;
}

gboolean vm_running(void) { return g_strcmp0(state, "running") == 0 && control_socket; }

JsonNode *vm_status_json(void) {
    JsonObject *o = json_object_new();
    json_object_set_string_member(o, "state", state ? state : "stopped");
    if (last_error) json_object_set_string_member(o, "error", last_error);
    char *why = NULL;
    json_object_set_boolean_member(o, "available", vm_available(&why));
    if (why) json_object_set_string_member(o, "why", why);
    g_free(why);
    char *name = vm_name();
    json_object_set_string_member(o, "name", name);
    g_free(name);
    json_object_set_boolean_member(o, "viewer", viewer_json != NULL);
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, o);
    return n;
}

typedef struct {
    void (*done)(gboolean, const char *, gpointer);
    gpointer data;
} StartWaiter;

static void answer_start(gboolean ok, const char *error) {
    GPtrArray *list = start_waiters;
    start_waiters = NULL;
    for (guint i = 0; list && i < list->len; i++) {
        StartWaiter *w = list->pdata[i];
        if (w->done) w->done(ok, error, w->data);
        g_free(w);
    }
    if (list) g_ptr_array_unref(list);
}

static void desktop_exited(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    GSubprocess *proc = G_SUBPROCESS(source);
    g_subprocess_wait_finish(proc, result, NULL);
    if (proc != desktop) {
        g_object_unref(proc);
        return;
    }
    /* `desktop` held the only reference: drop it once, at the end (g_clear_object here unref'd it twice and
     * crashed the agent whenever the VM stopped). */
    desktop = NULL;
    g_clear_pointer(&control_socket, g_free);
    g_clear_pointer(&viewer_json, g_free);
    if (g_strcmp0(state, "starting") == 0) {
        set_state("failed", last_error ? last_error : "The VM stopped while starting.");
        answer_start(FALSE, last_error);
    } else if (g_strcmp0(state, "stopping") == 0) set_state("stopped", NULL);
    else set_state("stopped", NULL);
    g_object_unref(proc);
}

static void read_desktop_line(GDataInputStream *out);

static void desktop_line(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    GDataInputStream *out = G_DATA_INPUT_STREAM(source);
    char *line = g_data_input_stream_read_line_finish_utf8(out, result, NULL, NULL);
    if (!line) {
        g_object_unref(out);
        return;
    }
    if (*line == '{' && !control_socket) {
        JsonNode *n = aj_parse(line, -1, NULL);
        JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
        if (aj_str(o, "controlSocket")) {
            control_socket = g_strdup(aj_str(o, "controlSocket"));
            JsonArray *viewer = aj_arr(o, "viewer");
            if (viewer) {
                JsonNode *vn = json_node_new(JSON_NODE_ARRAY);
                json_node_set_array(vn, viewer);
                viewer_json = aj_to_string(vn, FALSE);
                json_node_unref(vn);
            }
            set_state("running", NULL);
            answer_start(TRUE, NULL);
        }
        if (n) json_node_unref(n);
    } else if (*line && g_strcmp0(state, "starting") == 0) {
        /* Diagnostics: keep the last line as the reason if the start fails. */
        g_free(last_error);
        last_error = g_strdup(line);
    }
    g_free(line);
    read_desktop_line(out);
}

static void read_desktop_line(GDataInputStream *out) {
    g_data_input_stream_read_line_async(out, G_PRIORITY_DEFAULT, NULL, desktop_line, NULL);
}

static void launch_desktop(void) {
    char *flint = vm_flint_path();
    char *name = vm_name();
    char *dir = agent_state_dir();
    char *endpoint = g_build_filename(dir, "vm-endpoint.json", NULL);
    g_unlink(endpoint); /* flint refuses to overwrite one; a left-over file is from a crash */
    GSettings *s = agent_settings();
    int width = s ? g_settings_get_int(s, "vm-width") : 1280, height = s ? g_settings_get_int(s, "vm-height") : 800;
    char *w = g_strdup_printf("%d", width), *h = g_strdup_printf("%d", height);
    GError *error = NULL;
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
    desktop = g_subprocess_launcher_spawn(l, &error, flint, "desktop", name, "--protocol", "vnc", "--width", w,
                                          "--height", h, "--endpoint-file", endpoint, NULL);
    g_object_unref(l);
    if (!desktop) {
        set_state("failed", error->message);
        answer_start(FALSE, error->message);
        g_error_free(error);
    } else {
        GDataInputStream *out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(desktop));
        read_desktop_line(out);
        g_subprocess_wait_async(desktop, NULL, desktop_exited, NULL);
    }
    g_free(w);
    g_free(h);
    g_free(endpoint);
    g_free(dir);
    g_free(name);
    g_free(flint);
}

static void created(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    GError *error = NULL;
    char *out = NULL;
    GSubprocess *proc = G_SUBPROCESS(source);
    if (!g_subprocess_communicate_utf8_finish(proc, result, &out, NULL, &error) || !g_subprocess_get_successful(proc)) {
        char *message = g_strdup_printf("Could not create the VM: %s",
                                        error ? error->message : (out && *out ? g_strstrip(out) : "flint create failed"));
        set_state("failed", message);
        answer_start(FALSE, message);
        g_free(message);
        g_clear_error(&error);
    } else launch_desktop();
    g_free(out);
}

static void listed(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    char *out = NULL;
    GSubprocess *proc = G_SUBPROCESS(source);
    g_subprocess_communicate_utf8_finish(proc, result, &out, NULL, NULL);
    char *name = vm_name();
    gboolean exists = FALSE;
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (char **l = lines; *l && !exists; l++) {
        char **words = g_strsplit_set(g_strstrip(*l), " \t", 2);
        exists = words[0] && g_strcmp0(words[0], name) == 0;
        g_strfreev(words);
    }
    g_strfreev(lines);
    g_free(out);
    if (exists) launch_desktop();
    else {
        char *flint = vm_flint_path();
        GSubprocess *create = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE, NULL,
                                               flint, "create", name, "--from", "ai-desktop", NULL);
        if (create) g_subprocess_communicate_utf8_async(create, NULL, NULL, created, NULL);
        else {
            set_state("failed", "Could not run flint create.");
            answer_start(FALSE, "Could not run flint create.");
        }
        g_free(flint);
    }
    g_free(name);
}

void vm_start(void (*done)(gboolean, const char *, gpointer), gpointer data) {
    if (vm_running()) {
        if (done) done(TRUE, NULL, data);
        return;
    }
    StartWaiter *w = g_new0(StartWaiter, 1);
    w->done = done;
    w->data = data;
    gboolean already = start_waiters != NULL;
    if (!start_waiters) start_waiters = g_ptr_array_new();
    g_ptr_array_add(start_waiters, w);
    if (already) return;
    char *why = NULL;
    if (!vm_available(&why)) {
        set_state("failed", why);
        answer_start(FALSE, why);
        g_free(why);
        return;
    }
    set_state("starting", NULL);
    char *flint = vm_flint_path();
    GSubprocess *list = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
                                         flint, "list", NULL);
    g_free(flint);
    if (list) g_subprocess_communicate_utf8_async(list, NULL, NULL, listed, NULL);
    else launch_desktop();
}

void vm_stop(void) {
    if (!desktop) return;
    set_state("stopping", NULL);
    /* flint desktop stops the whole VM on SIGTERM. */
    g_subprocess_send_signal(desktop, SIGTERM);
}

void vm_open_viewer(void) {
    if (!viewer_json) return;
    JsonNode *n = aj_parse(viewer_json, -1, NULL);
    if (!n || !JSON_NODE_HOLDS_ARRAY(n)) {
        if (n) json_node_unref(n);
        return;
    }
    JsonArray *a = json_node_get_array(n);
    GPtrArray *argv = g_ptr_array_new();
    for (guint i = 0; i < json_array_get_length(a); i++) g_ptr_array_add(argv, (gpointer)json_array_get_string_element(a, i));
    g_ptr_array_add(argv, NULL);
    GError *error = NULL;
    GSubprocess *p = g_subprocess_newv((const char *const *)argv->pdata, G_SUBPROCESS_FLAGS_NONE, &error);
    if (p) g_object_unref(p);
    else {
        g_warning("Could not open the VM viewer: %s", error->message);
        g_error_free(error);
    }
    g_ptr_array_unref(argv);
    json_node_unref(n);
}

/* ---------------------------------------------------------------- control requests */

typedef struct {
    JsonObject *request;
    GCancellable *cancel;
    void (*done)(JsonObject *, const char *, gpointer);
    gpointer data;
    GSocketConnection *conn;
    GDataInputStream *in;
} Control;

static void control_free(Control *c) {
    if (c->request) json_object_unref(c->request);
    g_clear_object(&c->cancel);
    g_clear_object(&c->in);
    g_clear_object(&c->conn);
    g_free(c);
}

static void control_answer(Control *c, JsonObject *result, const char *error) {
    c->done(result, error, c->data);
    control_free(c);
}

static void control_read(GObject *source, GAsyncResult *result, gpointer data) {
    Control *c = data;
    GError *error = NULL;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(source), result, NULL, &error);
    if (!line) {
        char *msg = g_strdup_printf("The VM did not answer: %s", error ? error->message : "connection closed");
        g_clear_error(&error);
        control_answer(c, NULL, msg);
        g_free(msg);
        return;
    }
    JsonNode *n = aj_parse(line, -1, NULL);
    g_free(line);
    JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
    if (!o) control_answer(c, NULL, "The VM sent an answer that could not be read.");
    else if (!aj_bool(o, "ok", FALSE)) {
        JsonObject *e = aj_obj(o, "error");
        const char *msg = e ? aj_str(e, "message") : aj_str(o, "error");
        control_answer(c, NULL, msg ? msg : "The VM could not do that.");
    } else {
        JsonObject *r = aj_obj(o, "result");
        control_answer(c, r ? r : o, NULL);
    }
    if (n) json_node_unref(n);
}

static void control_connected(GObject *source, GAsyncResult *result, gpointer data) {
    Control *c = data;
    GError *error = NULL;
    c->conn = g_socket_client_connect_finish(G_SOCKET_CLIENT(source), result, &error);
    if (!c->conn) {
        char *msg = g_strdup_printf("Could not reach the VM: %s", error->message);
        g_error_free(error);
        control_answer(c, NULL, msg);
        g_free(msg);
        return;
    }
    char *text = aj_object_to_string(c->request);
    char *line = g_strconcat(text, "\n", NULL);
    g_free(text);
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(c->conn));
    gboolean ok = g_output_stream_write_all(out, line, strlen(line), NULL, c->cancel, &error);
    g_free(line);
    if (!ok) {
        char *msg = g_strdup_printf("Could not talk to the VM: %s", error->message);
        g_error_free(error);
        control_answer(c, NULL, msg);
        g_free(msg);
        return;
    }
    c->in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(c->conn)));
    g_data_input_stream_set_newline_type(c->in, G_DATA_STREAM_NEWLINE_TYPE_LF);
    g_data_input_stream_read_line_async(c->in, G_PRIORITY_DEFAULT, c->cancel, control_read, c);
}

static void control_send(Control *c) {
    if (!json_object_has_member(c->request, "version")) json_object_set_int_member(c->request, "version", 1);
    GSocketClient *client = g_socket_client_new();
    g_socket_client_set_timeout(client, 40);
    GSocketAddress *addr = g_unix_socket_address_new(control_socket);
    g_socket_client_connect_async(client, G_SOCKET_CONNECTABLE(addr), c->cancel, control_connected, c);
    g_object_unref(addr);
    g_object_unref(client);
}

static void started_for_control(gboolean ok, const char *error, gpointer data) {
    Control *c = data;
    if (!ok) {
        char *msg = g_strdup_printf("The VM could not start: %s", error ? error : "unknown reason");
        control_answer(c, NULL, msg);
        g_free(msg);
    } else control_send(c);
}

void vm_control(JsonObject *request, GCancellable *cancel, void (*done)(JsonObject *, const char *, gpointer),
                gpointer data) {
    Control *c = g_new0(Control, 1);
    c->request = json_object_ref(request);
    c->cancel = cancel ? g_object_ref(cancel) : NULL;
    c->done = done;
    c->data = data;
    if (vm_running()) control_send(c);
    else vm_start(started_for_control, c);
}

/* ---------------------------------------------------------------- host checks for Settings */

typedef struct {
    void (*done)(JsonNode *, gpointer);
    gpointer data;
} Doctor;

static void doctor_ran(GObject *source, GAsyncResult *result, gpointer data) {
    Doctor *d = data;
    char *out = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &out, NULL, NULL);
    JsonArray *checks = json_array_new();
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    JsonObject *last = NULL;
    for (char **l = lines; *l; l++) {
        char *line = g_strstrip(*l);
        gboolean ok = g_str_has_prefix(line, "[OK]"), bad = g_str_has_prefix(line, "[XX]"),
                 warn = g_str_has_prefix(line, "[!!]") || g_str_has_prefix(line, "[WARN]");
        if (ok || bad || warn) {
            last = json_object_new();
            json_object_set_string_member(last, "status", ok ? "ok" : bad ? "fail" : "warn");
            char *rest = g_strstrip(g_strdup(strchr(line, ']') + 1));
            json_object_set_string_member(last, "text", rest);
            g_free(rest);
            json_array_add_object_element(checks, last);
        } else if (last && g_str_has_prefix(line, "Fix:")) {
            json_object_set_string_member(last, "fix", g_strstrip(line + 4));
        }
    }
    g_strfreev(lines);
    g_free(out);
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_take_array(n, checks);
    d->done(n, d->data);
    json_node_unref(n);
    g_free(d);
}

void vm_doctor(void (*done)(JsonNode *checks, gpointer data), gpointer data) {
    char *flint = vm_flint_path();
    if (!flint) {
        JsonNode *n = json_node_new(JSON_NODE_ARRAY);
        json_node_take_array(n, json_array_new());
        done(n, data);
        json_node_unref(n);
        return;
    }
    Doctor *d = g_new0(Doctor, 1);
    d->done = done;
    d->data = data;
    GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE, NULL, flint,
                                      "doctor", "--backend", "firecracker", "--network", "user", NULL);
    g_free(flint);
    if (p) {
        g_subprocess_communicate_utf8_async(p, NULL, NULL, doctor_ran, d);
        return;
    }
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_take_array(n, json_array_new());
    done(n, data);
    json_node_unref(n);
    g_free(d);
}
