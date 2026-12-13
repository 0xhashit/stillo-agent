/* The tools the agent can call, the approvals they need, and the action log. */
#include "agent.h"
#include <errno.h>
#include <fnmatch.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define OUTPUT_LIMIT 30000

/* ---------------------------------------------------------------- definitions */

static void add_tool(JsonArray *tools, const char *name, const char *description, const char *schema_json) {
    JsonObject *t = json_object_new();
    json_object_set_string_member(t, "name", name);
    json_object_set_string_member(t, "description", description);
    JsonNode *schema = aj_parse(schema_json, -1, NULL);
    g_assert(schema && JSON_NODE_HOLDS_OBJECT(schema));
    json_object_set_member(t, "input_schema", schema);
    json_array_add_object_element(tools, t);
}

JsonArray *tools_definitions(gboolean subagent) {
    JsonArray *tools = json_array_new();
    GSettings *s = agent_settings();
    char *policy = s ? g_settings_get_string(s, "command-policy") : g_strdup("ask");
    if (g_strcmp0(policy, "never") != 0)
        add_tool(tools, "run_command",
                 "Run a shell command (bash) on the person's computer and get its output and exit status. The person "
                 "approves each command unless it matches their allowlist. Commands run in the project's folder, or "
                 "the home folder.",
                 "{\"type\":\"object\",\"properties\":{"
                 "\"command\":{\"type\":\"string\",\"description\":\"The command line.\"},"
                 "\"reason\":{\"type\":\"string\",\"description\":\"One short sentence on why, shown to the person.\"},"
                 "\"timeout_seconds\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":600}},"
                 "\"required\":[\"command\",\"reason\"],\"additionalProperties\":false}");
    g_free(policy);
    if (!s || g_settings_get_boolean(s, "vm-enabled")) {
        add_tool(tools, "vm_screenshot", "Take a screenshot of your VM's desktop.",
                 "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}");
        add_tool(tools, "vm_click", "Click in your VM at pixel coordinates of its last screenshot.",
                 "{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},"
                 "\"button\":{\"type\":\"integer\",\"enum\":[1,2,3]},\"count\":{\"type\":\"integer\",\"enum\":[1,2,3]}},"
                 "\"required\":[\"x\",\"y\"],\"additionalProperties\":false}");
        add_tool(tools, "vm_type", "Type text into the focused window of your VM.",
                 "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"],"
                 "\"additionalProperties\":false}");
        add_tool(tools, "vm_key", "Press a key combination in your VM, such as Return, ctrl+l or alt+F2.",
                 "{\"type\":\"object\",\"properties\":{\"key\":{\"type\":\"string\"}},\"required\":[\"key\"],"
                 "\"additionalProperties\":false}");
        add_tool(tools, "vm_scroll", "Scroll at the pointer in your VM.",
                 "{\"type\":\"object\",\"properties\":{\"direction\":{\"type\":\"string\",\"enum\":[\"up\",\"down\",\"left\",\"right\"]},"
                 "\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":20},\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"}},"
                 "\"required\":[\"direction\"],\"additionalProperties\":false}");
        add_tool(tools, "browser_open", "Open a web address in the browser in your VM. Allowed sites depend on the "
                 "person's access rules; others are refused or need their approval.",
                 "{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"}},\"required\":[\"url\"],"
                 "\"additionalProperties\":false}");
        add_tool(tools, "browser_read", "Read the current page in your VM's browser: its address, title and text.",
                 "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}");
        add_tool(tools, "browser_screenshot", "Take a screenshot of the current page in your VM's browser.",
                 "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}");
    }
    if (images_ready(NULL))
        add_tool(tools, "generate_image", "Create a picture from a text description with the person's image model. "
                 "The picture is shown to the person in the chat and saved on their computer.",
                 "{\"type\":\"object\",\"properties\":{"
                 "\"prompt\":{\"type\":\"string\",\"description\":\"A detailed description of the picture.\"},"
                 "\"size\":{\"type\":\"string\",\"description\":\"WIDTHxHEIGHT, such as 1024x1024 or 1536x1024. "
                 "Leave out for the person's default.\"}},"
                 "\"required\":[\"prompt\"],\"additionalProperties\":false}");
    add_tool(tools, "screen_screenshot", "See the person's own screen. Depending on their access rules this needs "
             "their approval.",
             "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}");
    if (rules_desktop_control()) {
        add_tool(tools, "screen_click", "Click on the person's own screen, at pixel coordinates of the last "
                 "screen_screenshot. Needs their approval; limited to apps their access rules allow.",
                 "{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},"
                 "\"button\":{\"type\":\"integer\",\"enum\":[1,2,3]}},\"required\":[\"x\",\"y\"],\"additionalProperties\":false}");
        add_tool(tools, "screen_type", "Type text into the focused window on the person's own screen. Needs their "
                 "approval; limited to apps their access rules allow.",
                 "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"],"
                 "\"additionalProperties\":false}");
        add_tool(tools, "screen_key", "Press a key combination on the person's own screen, such as Return or ctrl+s. "
                 "Needs their approval; limited to apps their access rules allow.",
                 "{\"type\":\"object\",\"properties\":{\"key\":{\"type\":\"string\"}},\"required\":[\"key\"],"
                 "\"additionalProperties\":false}");
    }
    if (!subagent)
        add_tool(tools, "delegate",
                 "Run independent sub-tasks in parallel, each with its own sub-agent that has the same tools. Returns "
                 "each sub-agent's report. Give every task complete instructions: sub-agents don't see this chat.",
                 "{\"type\":\"object\",\"properties\":{\"tasks\":{\"type\":\"array\",\"minItems\":1,\"items\":{"
                 "\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\"},\"instructions\":{\"type\":\"string\"}},"
                 "\"required\":[\"title\",\"instructions\"],\"additionalProperties\":false}}},"
                 "\"required\":[\"tasks\"],\"additionalProperties\":false}");
    return tools;
}

/* ---------------------------------------------------------------- the action log */

void audit_log(const char *run, const char *tool, const char *summary, const char *decision) {
    char *dir = agent_state_dir();
    char *path = g_build_filename(dir, "actions.log", NULL);
    JsonObject *o = json_object_new();
    GDateTime *now = g_date_time_new_now_local();
    char *stamp = g_date_time_format_iso8601(now);
    g_date_time_unref(now);
    json_object_set_string_member(o, "time", stamp);
    json_object_set_string_member(o, "run", run ? run : "");
    json_object_set_string_member(o, "tool", tool ? tool : "");
    json_object_set_string_member(o, "summary", summary ? summary : "");
    json_object_set_string_member(o, "decision", decision ? decision : "");
    char *line = aj_object_to_string(o);
    FILE *f = fopen(path, "a");
    if (f) {
        fchmod(fileno(f), 0600);
        fprintf(f, "%s\n", line);
        fclose(f);
    }
    g_free(line);
    g_free(stamp);
    json_object_unref(o);
    g_free(path);
    g_free(dir);
}

/* ---------------------------------------------------------------- approvals */

typedef void (*Approved)(AgentRun *run, gboolean yes, gpointer data);
typedef struct {
    char *id;
    AgentRun *run;
    Approved done;
    gpointer data;
    char *kind;
    gulong cancel_handler;
} Approval;

static GHashTable *approvals; /* id -> Approval* */

static void approval_resolve(Approval *a, gboolean yes) {
    g_hash_table_steal(approvals, a->id);
    if (a->cancel_handler) g_cancellable_disconnect(a->run->cancel, a->cancel_handler);
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "approval_done");
    json_object_set_string_member(e, "id", a->id);
    json_object_set_string_member(e, "decision", yes ? "allowed" : "denied");
    ui_send(e);
    a->done(a->run, yes, a->data);
    g_free(a->id);
    g_free(a->kind);
    g_free(a);
}

static gboolean deny_later(gpointer data) {
    Approval *a = g_hash_table_lookup(approvals, data);
    if (a) approval_resolve(a, FALSE);
    g_free(data);
    return G_SOURCE_REMOVE;
}

static void approval_cancelled(GCancellable *cancel, gpointer data) {
    (void)cancel;
    /* Not from inside the cancel signal: resolving runs the tool's completion, which can end the run. */
    g_idle_add(deny_later, g_strdup(((Approval *)data)->id));
}

static void ask(AgentRun *run, const char *kind, const char *title, const char *detail, const char *pattern,
                Approved done, gpointer data) {
    if (!approvals) approvals = g_hash_table_new(g_str_hash, g_str_equal);
    Approval *a = g_new0(Approval, 1);
    a->id = aj_random_id("a-");
    a->run = run;
    a->done = done;
    a->data = data;
    a->kind = g_strdup(kind);
    g_hash_table_insert(approvals, a->id, a);
    a->cancel_handler = g_cancellable_connect(run->cancel, G_CALLBACK(approval_cancelled), a, NULL);
    if (!a->cancel_handler && g_cancellable_is_cancelled(run->cancel)) {
        /* g_cancellable_connect already ran the handler. */
        return;
    }
    ui_ask_approval(run, a->id, kind, title, detail, pattern);
    if (!ui_visible()) {
        /* Bring the overlay back so the person sees the question. */
        GSettings *s = agent_settings();
        if (!s || g_settings_get_boolean(s, "show-on-approval")) ui_show();
    }
}

void run_approval_answer(const char *approval_id, const char *decision, const char *pattern) {
    Approval *a = approvals ? g_hash_table_lookup(approvals, approval_id) : NULL;
    if (!a) return;
    gboolean yes = g_strcmp0(decision, "once") == 0 || g_strcmp0(decision, "always") == 0;
    if (g_strcmp0(decision, "always") == 0 && pattern && *pattern) {
        if (g_strcmp0(a->kind, "command") == 0) commands_allow(pattern);
    }
    approval_resolve(a, yes);
}

/* ---------------------------------------------------------------- local commands */

gboolean commands_allowed(const char *command) {
    GSettings *s = agent_settings();
    if (!s || !command) return FALSE;
    /* Lists and command chains are judged as a whole, so a pattern never lets an extra command through. */
    if (strpbrk(command, ";&|`$<>\n(){}")) return FALSE;
    char **list = g_settings_get_strv(s, "command-allowlist");
    gboolean ok = FALSE;
    char *trimmed = g_strstrip(g_strdup(command));
    for (char **p = list; *p && !ok; p++) {
        if (!**p) continue;
        ok = fnmatch(*p, trimmed, 0) == 0 || g_strcmp0(*p, trimmed) == 0;
    }
    g_free(trimmed);
    g_strfreev(list);
    return ok;
}

void commands_allow(const char *pattern) {
    GSettings *s = agent_settings();
    if (!s) return;
    char **list = g_settings_get_strv(s, "command-allowlist");
    if (!g_strv_contains((const char *const *)list, pattern)) {
        guint n = g_strv_length(list);
        list = g_renew(char *, list, n + 2);
        list[n] = g_strdup(pattern);
        list[n + 1] = NULL;
        g_settings_set_strv(s, "command-allowlist", (const char *const *)list);
    }
    g_strfreev(list);
}

/* "git status --short" -> "git status *": the program and its first word, for "Always allow". */
static char *suggest_pattern(const char *command) {
    if (strpbrk(command, ";&|`$<>\n(){}")) return g_strdup(command);
    char **words = g_strsplit_set(g_strstrip(g_strdup(command)), " \t", -1);
    GString *p = g_string_new(NULL);
    int taken = 0;
    for (char **w = words; *w && taken < 2; w++) {
        if (!**w) continue;
        if (taken == 1 && **w == '-') break;
        if (p->len) g_string_append_c(p, ' ');
        g_string_append(p, *w);
        taken++;
    }
    g_string_append(p, " *");
    g_strfreev(words);
    return g_string_free(p, FALSE);
}

typedef struct {
    AgentRun *run;
    char *tool_id;
    ToolDone done;
    char *command;
    int timeout;
    GSubprocess *proc;
    GString *output;
    guint timer;
    gboolean timed_out;
    gulong cancel_handler;
    GCancellable *read_cancel;
} Command;

static void setsid_child(gpointer data) {
    (void)data;
    setsid();
}

static void command_kill(Command *c) {
    if (!c->proc) return;
    const char *id = g_subprocess_get_identifier(c->proc);
    if (id) {
        pid_t pid = (pid_t)atoi(id);
        if (pid > 0) kill(-pid, SIGKILL);
    }
    g_subprocess_force_exit(c->proc);
}

static gboolean command_timeout(gpointer data) {
    Command *c = data;
    c->timer = 0;
    c->timed_out = TRUE;
    command_kill(c);
    return G_SOURCE_REMOVE;
}

static void command_cancelled(GCancellable *cancel, gpointer data) {
    (void)cancel;
    command_kill(data);
}

static void command_waited(GObject *source, GAsyncResult *result, gpointer data) {
    Command *c = data;
    g_subprocess_wait_finish(G_SUBPROCESS(source), result, NULL);
    if (c->timer) g_source_remove(c->timer);
    if (c->cancel_handler) g_cancellable_disconnect(c->run->cancel, c->cancel_handler);
    GString *text = g_string_new(NULL);
    gboolean error = FALSE;
    if (g_cancellable_is_cancelled(c->run->cancel)) {
        g_string_append(text, "The person stopped the agent while this command ran.\n");
        error = TRUE;
    } else if (c->timed_out) {
        g_string_append_printf(text, "The command was stopped after %d seconds.\n", c->timeout);
        error = TRUE;
    } else if (g_subprocess_get_if_exited(c->proc)) {
        int status = g_subprocess_get_exit_status(c->proc);
        g_string_append_printf(text, "Exit status %d\n", status);
        error = status != 0;
    } else {
        g_string_append(text, "The command was killed.\n");
        error = TRUE;
    }
    if (c->output->len > OUTPUT_LIMIT) {
        g_string_append_len(text, c->output->str, OUTPUT_LIMIT / 2);
        g_string_append_printf(text, "\n… (%zu bytes left out) …\n", c->output->len - OUTPUT_LIMIT);
        g_string_append(text, c->output->str + c->output->len - OUTPUT_LIMIT / 2);
    } else g_string_append(text, c->output->str);
    JsonNode *n = json_node_new(JSON_NODE_VALUE);
    /* Command output may hold bytes that are not UTF-8. */
    char *valid = g_utf8_make_valid(text->str, (gssize)text->len);
    json_node_set_string(n, valid);
    g_free(valid);
    g_string_free(text, TRUE);
    c->done(c->run, c->tool_id, n, error);
    g_object_unref(c->proc);
    g_object_unref(c->read_cancel);
    g_string_free(c->output, TRUE);
    g_free(c->tool_id);
    g_free(c->command);
    g_free(c);
}

static void command_read(GObject *source, GAsyncResult *result, gpointer data);

static void command_read_more(Command *c) {
    GInputStream *out = g_subprocess_get_stdout_pipe(c->proc);
    g_input_stream_read_bytes_async(out, 16384, G_PRIORITY_DEFAULT, c->read_cancel, command_read, c);
}

static void command_read(GObject *source, GAsyncResult *result, gpointer data) {
    GBytes *bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), result, NULL);
    Command *c = data;
    if (!bytes || g_bytes_get_size(bytes) == 0) {
        if (bytes) g_bytes_unref(bytes);
        g_subprocess_wait_async(c->proc, NULL, command_waited, c);
        return;
    }
    gsize size;
    const char *chunk = g_bytes_get_data(bytes, &size);
    /* Keep the start and the end of long output. */
    if (c->output->len < (gsize)OUTPUT_LIMIT * 4) g_string_append_len(c->output, chunk, (gssize)size);
    else {
        g_string_erase(c->output, OUTPUT_LIMIT, (gssize)MIN(size, c->output->len - OUTPUT_LIMIT));
        g_string_append_len(c->output, chunk, (gssize)size);
    }
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "tool_output");
    json_object_set_string_member(e, "conv", c->run->conv->id);
    json_object_set_string_member(e, "id", c->tool_id);
    char *valid = g_utf8_make_valid(chunk, (gssize)size);
    json_object_set_string_member(e, "text", valid);
    g_free(valid);
    ui_send(e);
    g_bytes_unref(bytes);
    command_read_more(c);
}

static void command_start(Command *c) {
    Project *p = store_project(c->run->conv->project);
    const char *cwd = p && p->folder && g_file_test(p->folder, G_FILE_TEST_IS_DIR) ? p->folder : g_get_home_dir();
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE |
                                                       G_SUBPROCESS_FLAGS_STDIN_PIPE);
    g_subprocess_launcher_set_cwd(l, cwd);
    g_subprocess_launcher_set_child_setup(l, setsid_child, NULL, NULL);
    g_subprocess_launcher_setenv(l, "STILLO_AGENT", "1", TRUE);
    g_subprocess_launcher_setenv(l, "PAGER", "cat", TRUE);
    g_subprocess_launcher_setenv(l, "GIT_PAGER", "cat", TRUE);
    g_subprocess_launcher_setenv(l, "TERM", "dumb", TRUE);
    GError *error = NULL;
    c->proc = g_subprocess_launcher_spawn(l, &error, "bash", "-c", c->command, NULL);
    g_object_unref(l);
    if (!c->proc) {
        JsonNode *n = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(n, error->message);
        g_error_free(error);
        c->done(c->run, c->tool_id, n, TRUE);
        g_string_free(c->output, TRUE);
        g_free(c->tool_id);
        g_free(c->command);
        g_free(c);
        return;
    }
    g_output_stream_close(g_subprocess_get_stdin_pipe(c->proc), NULL, NULL);
    c->read_cancel = g_cancellable_new();
    c->timer = g_timeout_add_seconds((guint)c->timeout, command_timeout, c);
    c->cancel_handler = g_cancellable_connect(c->run->cancel, G_CALLBACK(command_cancelled), c, NULL);
    command_read_more(c);
}

static void command_decided(AgentRun *run, gboolean yes, gpointer data) {
    (void)run;
    Command *c = data;
    audit_log(run->id, "run_command", c->command, yes ? "approved" : "denied");
    if (yes) {
        command_start(c);
        return;
    }
    JsonNode *n = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(n, g_cancellable_is_cancelled(run->cancel) ? "The person stopped the agent."
                                                                     : "The person did not allow this command.");
    c->done(c->run, c->tool_id, n, TRUE);
    g_string_free(c->output, TRUE);
    g_free(c->tool_id);
    g_free(c->command);
    g_free(c);
}

static void run_command(AgentRun *run, const char *tool_id, JsonObject *input, ToolDone done) {
    const char *command = aj_str(input, "command");
    Command *c = g_new0(Command, 1);
    c->run = run;
    c->tool_id = g_strdup(tool_id);
    c->done = done;
    c->command = g_strdup(command ? command : "");
    c->timeout = (int)CLAMP(aj_int(input, "timeout_seconds", 120), 1, 600);
    c->output = g_string_new(NULL);
    GSettings *s = agent_settings();
    char *policy = s ? g_settings_get_string(s, "command-policy") : g_strdup("ask");
    if (!*c->command || g_strcmp0(policy, "never") == 0) {
        g_free(policy);
        command_decided(run, FALSE, c);
        return;
    }
    if (commands_allowed(c->command)) {
        g_free(policy);
        audit_log(run->id, "run_command", c->command, "allowlist");
        command_start(c);
        return;
    }
    if (g_strcmp0(policy, "allowlist") == 0) {
        g_free(policy);
        audit_log(run->id, "run_command", c->command, "not on the allowlist");
        JsonNode *n = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(n, "This command is not on the person's allowlist, and they allow only listed commands.");
        done(run, tool_id, n, TRUE);
        g_string_free(c->output, TRUE);
        g_free(c->tool_id);
        g_free(c->command);
        g_free(c);
        return;
    }
    g_free(policy);
    char *pattern = suggest_pattern(c->command);
    const char *reason = aj_str(input, "reason");
    ask(run, "command", reason && *reason ? reason : "Run a command", c->command, pattern, command_decided, c);
    g_free(pattern);
}

/* ---------------------------------------------------------------- VM, browser and screen */

typedef struct {
    AgentRun *run;
    char *tool_id;
    ToolDone done;
    char *tool;
    JsonObject *request;
} Remote;

static void remote_free(Remote *r) {
    g_free(r->tool_id);
    g_free(r->tool);
    if (r->request) json_object_unref(r->request);
    g_free(r);
}

static JsonNode *image_result(const char *png_base64, const char *caption) {
    JsonArray *a = json_array_new();
    JsonObject *img = json_object_new();
    json_object_set_string_member(img, "type", "image");
    JsonObject *src = json_object_new();
    json_object_set_string_member(src, "type", "base64");
    json_object_set_string_member(src, "media_type", "image/png");
    json_object_set_string_member(src, "data", png_base64);
    json_object_set_object_member(img, "source", src);
    json_array_add_object_element(a, img);
    if (caption) {
        JsonObject *t = json_object_new();
        json_object_set_string_member(t, "type", "text");
        json_object_set_string_member(t, "text", caption);
        json_array_add_object_element(a, t);
    }
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_take_array(n, a);
    return n;
}

static void remote_answer(JsonObject *result, const char *error, gpointer data) {
    Remote *r = data;
    JsonNode *n;
    gboolean is_error = FALSE;
    if (error) {
        n = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(n, error);
        is_error = TRUE;
    } else if (aj_str(result, "mimeType") && aj_str(result, "data")) {
        n = image_result(aj_str(result, "data"), NULL);
    } else if (g_strcmp0(r->tool, "browser_read") == 0) {
        JsonObject *value = aj_obj(aj_obj(result, "result"), "value");
        if (!value) value = aj_obj(result, "value");
        char *text = value ? aj_object_to_string(value) : aj_object_to_string(result);
        n = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(n, text);
        g_free(text);
    } else {
        char *text = result ? aj_object_to_string(result) : g_strdup("Done.");
        n = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(n, text);
        g_free(text);
    }
    r->done(r->run, r->tool_id, n, is_error);
    remote_free(r);
}

static void remote_send(Remote *r) {
    vm_control(r->request, r->run->cancel, remote_answer, r);
}

static void url_decided(AgentRun *run, gboolean yes, gpointer data) {
    Remote *r = data;
    audit_log(run->id, r->tool, aj_str(r->request, "url"), yes ? "approved" : "denied");
    if (yes) {
        remote_send(r);
        return;
    }
    JsonNode *n = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(n, "The person did not allow opening this address.");
    r->done(run, r->tool_id, n, TRUE);
    remote_free(r);
}

static void vm_tool(AgentRun *run, const char *tool_id, const char *name, JsonObject *input, ToolDone done) {
    Remote *r = g_new0(Remote, 1);
    r->run = run;
    r->tool_id = g_strdup(tool_id);
    r->done = done;
    r->tool = g_strdup(name);
    r->request = json_object_new();
    const char *action = NULL;
    if (g_strcmp0(name, "vm_screenshot") == 0) action = "desktop.screenshot";
    else if (g_strcmp0(name, "vm_click") == 0) action = "desktop.click";
    else if (g_strcmp0(name, "vm_type") == 0) action = "desktop.type";
    else if (g_strcmp0(name, "vm_key") == 0) action = "desktop.key";
    else if (g_strcmp0(name, "vm_scroll") == 0) action = "desktop.scroll";
    else if (g_strcmp0(name, "browser_open") == 0) action = "browser.navigate";
    else if (g_strcmp0(name, "browser_read") == 0) action = "browser.evaluate";
    else if (g_strcmp0(name, "browser_screenshot") == 0) action = "browser.screenshot";
    json_object_set_int_member(r->request, "version", 1);
    json_object_set_string_member(r->request, "action", action);
    GList *members = input ? json_object_get_members(input) : NULL;
    for (GList *l = members; l; l = l->next)
        json_object_set_member(r->request, l->data, json_node_copy(json_object_get_member(input, l->data)));
    g_list_free(members);
    if (g_strcmp0(name, "browser_read") == 0)
        json_object_set_string_member(r->request, "expression",
                                      "({url:location.href,title:document.title,ready:document.readyState,"
                                      "text:document.body?document.body.innerText.slice(0,20000):''})");
    if (g_strcmp0(name, "browser_open") == 0) {
        const char *url = aj_str(input, "url");
        if (!url || !(g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://"))) {
            JsonNode *n = json_node_new(JSON_NODE_VALUE);
            json_node_set_string(n, "Only http and https addresses can be opened.");
            done(run, tool_id, n, TRUE);
            remote_free(r);
            return;
        }
        RuleDecision d = rules_url(url);
        if (d == RULE_DENY) {
            audit_log(run->id, name, url, "blocked by access rules");
            JsonNode *n = json_node_new(JSON_NODE_VALUE);
            json_node_set_string(n, "The person's access rules block this site.");
            done(run, tool_id, n, TRUE);
            remote_free(r);
            return;
        }
        if (d == RULE_ASK) {
            char *host = g_uri_parse_scheme(url) ? NULL : NULL;
            GUri *uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
            char *pattern = uri && g_uri_get_host(uri) ? g_strdup(g_uri_get_host(uri)) : g_strdup(url);
            if (uri) g_uri_unref(uri);
            g_free(host);
            ask(run, "url", "Open a website in the agent's VM", url, pattern, url_decided, r);
            g_free(pattern);
            return;
        }
        audit_log(run->id, name, url, "allowed by access rules");
    } else audit_log(run->id, name, NULL, "own VM");
    remote_send(r);
}

typedef struct {
    AgentRun *run;
    char *tool_id;
    ToolDone done;
} Shot;

static void screen_captured(const char *png, const char *error, gpointer data) {
    Shot *s = data;
    JsonNode *n;
    if (png) n = image_result(png, NULL);
    else {
        n = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(n, error ? error : "Could not capture the screen.");
    }
    s->done(s->run, s->tool_id, n, png == NULL);
    g_free(s->tool_id);
    g_free(s);
}

static void screen_decided(AgentRun *run, gboolean yes, gpointer data) {
    Shot *s = data;
    audit_log(run->id, "screen_screenshot", NULL, yes ? "approved" : "denied");
    if (yes) {
        context_capture_screen(screen_captured, s);
        return;
    }
    JsonNode *n = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(n, "The person did not allow a look at their screen.");
    s->done(run, s->tool_id, n, TRUE);
    g_free(s->tool_id);
    g_free(s);
}

void desktop_input(AgentRun *run, const char *tool_id, const char *name, JsonObject *input, ToolDone done); /* input.c */

typedef struct {
    AgentRun *run;
    char *tool_id;
    ToolDone done;
} ImageCall;

static void image_made(const char *name, const char *path, const char *error, gpointer data) {
    ImageCall *c = data;
    JsonNode *n = json_node_new(JSON_NODE_VALUE);
    if (error) json_node_set_string(n, error);
    else {
        /* The chat finds the picture by its file name in this text (app.js, generatedImage). */
        char *text = g_strdup_printf("Created the image %s and showed it to the person. It is saved at %s.", name, path);
        json_node_set_string(n, text);
        g_free(text);
    }
    audit_log(c->run->id, "generate_image", name ? name : NULL, error ? "failed" : "done");
    c->done(c->run, c->tool_id, n, error != NULL);
    g_free(c->tool_id);
    g_free(c);
}

void tools_execute(AgentRun *run, const char *tool_id, const char *name, JsonObject *input, ToolDone done) {
    if (g_strcmp0(name, "run_command") == 0) {
        run_command(run, tool_id, input, done);
    } else if (g_str_has_prefix(name, "vm_") || g_str_has_prefix(name, "browser_")) {
        vm_tool(run, tool_id, name, input, done);
    } else if (g_strcmp0(name, "screen_screenshot") == 0) {
        Shot *s = g_new0(Shot, 1);
        s->run = run;
        s->tool_id = g_strdup(tool_id);
        s->done = done;
        GSettings *st = agent_settings();
        char *mode = st ? g_settings_get_string(st, "screen-capture") : g_strdup("ask");
        if (g_strcmp0(mode, "allow") == 0) {
            audit_log(run->id, name, NULL, "allowed by access rules");
            context_capture_screen(screen_captured, s);
        } else if (g_strcmp0(mode, "never") == 0) {
            audit_log(run->id, name, NULL, "blocked by access rules");
            screen_decided(run, FALSE, s);
        } else ask(run, "screen", "Look at your screen", "The agent wants to take a screenshot of your screen.", NULL,
                   screen_decided, s);
        g_free(mode);
    } else if (g_str_has_prefix(name, "screen_")) {
        desktop_input(run, tool_id, name, input, done);
    } else if (g_strcmp0(name, "generate_image") == 0) {
        ImageCall *c = g_new0(ImageCall, 1);
        c->run = run;
        c->tool_id = g_strdup(tool_id);
        c->done = done;
        const char *prompt = aj_str(input, "prompt");
        if (!prompt || !*prompt) {
            image_made(NULL, NULL, "The image needs a description (prompt).", c);
            return;
        }
        images_generate(prompt, aj_str(input, "size"), run->cancel, image_made, c);
    } else {
        JsonNode *n = json_node_new(JSON_NODE_VALUE);
        char *msg = g_strdup_printf("There is no tool called %s.", name ? name : "(none)");
        json_node_set_string(n, msg);
        g_free(msg);
        done(run, tool_id, n, TRUE);
    }
}

/* Approval for the desktop input tools (input.c). */
void tools_ask(AgentRun *run, const char *kind, const char *title, const char *detail, const char *pattern,
               void (*done)(AgentRun *, gboolean, gpointer), gpointer data) {
    ask(run, kind, title, detail, pattern, done, data);
}
