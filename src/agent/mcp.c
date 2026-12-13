/* Stillo Agent's tools for Claude Code. When the person uses their own installed Claude Code as the model,
 * it gets this app's tools (commands with approval, the VM, the screen) as an MCP server:
 * `stillo-agent --mcp SOCKET RUN TOKEN` speaks MCP on stdin/stdout and passes each call to the running app over
 * a private Unix socket, where the same approvals and access rules apply. */
#include "agent.h"
#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>


static GSocketService *service;
static char *socket_path;
static GHashTable *tokens; /* run id -> token */

typedef struct {
    GSocketConnection *conn;
    GDataInputStream *in;
} Client;

typedef struct {
    Client *client;
    char *call_id;
} Pending;

static void client_free(Client *c) {
    g_clear_object(&c->in);
    g_clear_object(&c->conn);
    g_free(c);
}

static void reply(Client *c, JsonObject *o) {
    char *text = aj_object_to_string(o);
    char *line = g_strconcat(text, "\n", NULL);
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(c->conn));
    g_output_stream_write_all(out, line, strlen(line), NULL, NULL, NULL);
    g_free(line);
    g_free(text);
}

static void call_done(AgentRun *run, const char *tool_id, JsonNode *content, gboolean is_error) {
    (void)run;
    (void)tool_id;
    Pending *p = g_object_get_data(G_OBJECT(run->cancel), tool_id);
    if (!p) {
        if (content) json_node_unref(content);
        return;
    }
    JsonArray *mcp = json_array_new();
    if (content && JSON_NODE_HOLDS_VALUE(content)) {
        JsonObject *t = json_object_new();
        json_object_set_string_member(t, "type", "text");
        json_object_set_string_member(t, "text", json_node_get_string(content));
        json_array_add_object_element(mcp, t);
    } else if (content && JSON_NODE_HOLDS_ARRAY(content)) {
        JsonArray *a = json_node_get_array(content);
        for (guint i = 0; i < json_array_get_length(a); i++) {
            JsonObject *b = json_array_get_object_element(a, i);
            JsonObject *t = json_object_new();
            if (g_strcmp0(aj_str(b, "type"), "image") == 0) {
                JsonObject *src = aj_obj(b, "source");
                json_object_set_string_member(t, "type", "image");
                json_object_set_string_member(t, "data", aj_str(src, "data") ? aj_str(src, "data") : "");
                json_object_set_string_member(t, "mimeType", aj_str(src, "media_type") ? aj_str(src, "media_type") : "image/png");
            } else {
                json_object_set_string_member(t, "type", "text");
                json_object_set_string_member(t, "text", aj_str(b, "text") ? aj_str(b, "text") : "");
            }
            json_array_add_object_element(mcp, t);
        }
    }
    JsonObject *o = json_object_new();
    json_object_set_string_member(o, "id", p->call_id);
    json_object_set_array_member(o, "content", mcp);
    json_object_set_boolean_member(o, "isError", is_error);
    reply(p->client, o);
    json_object_unref(o);
    if (content) json_node_unref(content);
    g_object_set_data(G_OBJECT(run->cancel), tool_id, NULL);
}

static void pending_free(gpointer data) {
    Pending *p = data;
    g_free(p->call_id);
    g_free(p);
}

static void client_line(GObject *source, GAsyncResult *result, gpointer data);

static void client_next(Client *c) {
    g_data_input_stream_read_line_async(c->in, G_PRIORITY_DEFAULT, NULL, client_line, c);
}

static void client_line(GObject *source, GAsyncResult *result, gpointer data) {
    Client *c = data;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(source), result, NULL, NULL);
    if (!line) {
        client_free(c);
        return;
    }
    JsonNode *n = aj_parse(line, -1, NULL);
    g_free(line);
    JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
    const char *run_id = aj_str(o, "run"), *token = aj_str(o, "token");
    const char *expected = run_id && tokens ? g_hash_table_lookup(tokens, run_id) : NULL;
    AgentRun *run = expected && g_strcmp0(expected, token) == 0 ? run_lookup(run_id) : NULL;
    JsonObject *r = json_object_new();
    if (aj_str(o, "id")) json_object_set_string_member(r, "id", aj_str(o, "id"));
    if (!run) {
        json_object_set_string_member(r, "error", "This Stillo Agent conversation is no longer running.");
        reply(c, r);
    } else if (g_strcmp0(aj_str(o, "op"), "list") == 0) {
        json_object_set_array_member(r, "tools", tools_definitions(TRUE));
        reply(c, r);
    } else if (g_strcmp0(aj_str(o, "op"), "call") == 0 && aj_str(o, "name") && aj_str(o, "id")) {
        Pending *p = g_new0(Pending, 1);
        p->client = c;
        p->call_id = g_strdup(aj_str(o, "id"));
        char *tool_id = aj_random_id("mcp-");
        g_object_set_data_full(G_OBJECT(run->cancel), tool_id, p, pending_free);
        JsonObject *args = aj_obj(o, "arguments");
        tools_execute(run, tool_id, aj_str(o, "name"), args ? args : json_object_new(), call_done);
        g_free(tool_id);
    } else {
        json_object_set_string_member(r, "error", "Unknown request.");
        reply(c, r);
    }
    json_object_unref(r);
    if (n) json_node_unref(n);
    client_next(c);
}

static gboolean incoming(GSocketService *svc, GSocketConnection *conn, GObject *source, gpointer data) {
    (void)svc;
    (void)source;
    (void)data;
    /* Only this user's processes may connect. */
    GCredentials *cred = g_socket_get_credentials(g_socket_connection_get_socket(conn), NULL);
    gboolean ok = cred && g_credentials_get_unix_user(cred, NULL) == getuid();
    if (cred) g_object_unref(cred);
    if (!ok) return TRUE;
    Client *c = g_new0(Client, 1);
    c->conn = g_object_ref(conn);
    c->in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(conn)));
    client_next(c);
    return TRUE;
}

static gboolean service_start(void) {
    if (service) return TRUE;
    char *dir = g_build_filename(g_get_user_runtime_dir(), "stillo-agent", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_chmod(dir, 0700);
    char *name = g_strdup_printf("tools-%d.sock", (int)getpid());
    socket_path = g_build_filename(dir, name, NULL);
    g_free(name);
    g_free(dir);
    g_unlink(socket_path);
    service = g_socket_service_new();
    GSocketAddress *addr = g_unix_socket_address_new(socket_path);
    GError *error = NULL;
    gboolean ok = g_socket_listener_add_address(G_SOCKET_LISTENER(service), addr, G_SOCKET_TYPE_STREAM,
                                                G_SOCKET_PROTOCOL_DEFAULT, NULL, NULL, &error);
    g_object_unref(addr);
    if (!ok) {
        g_warning("Could not offer tools to Claude Code: %s", error->message);
        g_error_free(error);
        g_clear_object(&service);
        return FALSE;
    }
    g_chmod(socket_path, 0600);
    g_signal_connect(service, "incoming", G_CALLBACK(incoming), NULL);
    g_socket_service_start(service);
    return TRUE;
}

char *mcp_config_for_run(AgentRun *run) {
    if (!service_start()) return NULL;
    if (!tokens) tokens = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char *token = g_strdup(g_hash_table_lookup(tokens, run->id));
    if (!token) {
        token = aj_random_id("");
        g_hash_table_replace(tokens, g_strdup(run->id), g_strdup(token));
    }
    char *self = g_file_read_link("/proc/self/exe", NULL);
    JsonObject *server = json_object_new();
    json_object_set_string_member(server, "type", "stdio");
    json_object_set_string_member(server, "command", self ? self : "stillo-agent");
    JsonArray *args = json_array_new();
    json_array_add_string_element(args, "--mcp");
    json_array_add_string_element(args, socket_path);
    json_array_add_string_element(args, run->id);
    json_array_add_string_element(args, token);
    json_object_set_array_member(server, "args", args);
    JsonObject *servers = json_object_new();
    json_object_set_object_member(servers, "stillo", server);
    JsonObject *root = json_object_new();
    json_object_set_object_member(root, "mcpServers", servers);
    char *text = aj_object_to_string(root);
    json_object_unref(root);
    g_free(self);
    g_free(token);
    return text;
}

/* ---------------------------------------------------------------- the MCP server process */

static GSocketConnection *app;
static GDataInputStream *app_in;
static const char *mcp_run, *mcp_token;

static JsonObject *ask_app(JsonObject *request) {
    json_object_set_string_member(request, "run", mcp_run);
    json_object_set_string_member(request, "token", mcp_token);
    char *text = aj_object_to_string(request);
    char *line = g_strconcat(text, "\n", NULL);
    g_free(text);
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(app));
    gboolean ok = g_output_stream_write_all(out, line, strlen(line), NULL, NULL, NULL);
    g_free(line);
    if (!ok) return NULL;
    char *answer = g_data_input_stream_read_line_utf8(app_in, NULL, NULL, NULL);
    if (!answer) return NULL;
    JsonNode *n = aj_parse(answer, -1, NULL);
    g_free(answer);
    JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_object_ref(json_node_get_object(n)) : NULL;
    if (n) json_node_unref(n);
    return o;
}

static void respond(JsonNode *id, JsonObject *result, const char *error) {
    JsonObject *o = json_object_new();
    json_object_set_string_member(o, "jsonrpc", "2.0");
    json_object_set_member(o, "id", id ? json_node_copy(id) : json_node_new(JSON_NODE_NULL));
    if (error) {
        JsonObject *e = json_object_new();
        json_object_set_int_member(e, "code", -32603);
        json_object_set_string_member(e, "message", error);
        json_object_set_object_member(o, "error", e);
    } else json_object_set_object_member(o, "result", result ? result : json_object_new());
    char *text = aj_object_to_string(o);
    fprintf(stdout, "%s\n", text);
    fflush(stdout);
    g_free(text);
    json_object_unref(o);
}

int mcp_main(const char *socket, const char *run, const char *token) {
    mcp_run = run;
    mcp_token = token;
    GSocketClient *client = g_socket_client_new();
    GSocketAddress *addr = g_unix_socket_address_new(socket);
    GError *error = NULL;
    app = g_socket_client_connect(client, G_SOCKET_CONNECTABLE(addr), NULL, &error);
    g_object_unref(addr);
    g_object_unref(client);
    if (!app) {
        fprintf(stderr, "stillo-agent --mcp: %s\n", error->message);
        return 1;
    }
    app_in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(app)));
    char buf[1 << 16];
    GString *line = g_string_new(NULL);
    while (fgets(buf, sizeof buf, stdin)) {
        g_string_append(line, buf);
        if (!line->len || line->str[line->len - 1] != '\n') continue;
        JsonNode *n = aj_parse(line->str, (gssize)line->len, NULL);
        g_string_truncate(line, 0);
        JsonObject *m = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
        const char *method = aj_str(m, "method");
        JsonNode *id = m ? json_object_get_member(m, "id") : NULL;
        JsonObject *params = aj_obj(m, "params");
        if (!method || !id) { /* notifications need no answer */
        } else if (g_strcmp0(method, "initialize") == 0) {
            JsonObject *r = json_object_new();
            const char *version = aj_str(params, "protocolVersion");
            json_object_set_string_member(r, "protocolVersion", version ? version : "2025-06-18");
            JsonObject *caps = json_object_new();
            json_object_set_object_member(caps, "tools", json_object_new());
            json_object_set_object_member(r, "capabilities", caps);
            JsonObject *info = json_object_new();
            json_object_set_string_member(info, "name", "stillo");
            json_object_set_string_member(info, "version", "1");
            json_object_set_object_member(r, "serverInfo", info);
            respond(id, r, NULL);
        } else if (g_strcmp0(method, "ping") == 0) {
            respond(id, json_object_new(), NULL);
        } else if (g_strcmp0(method, "tools/list") == 0) {
            JsonObject *req = json_object_new();
            json_object_set_string_member(req, "op", "list");
            JsonObject *a = ask_app(req);
            json_object_unref(req);
            JsonArray *defs = aj_arr(a, "tools");
            JsonArray *tools = json_array_new();
            for (guint i = 0; defs && i < json_array_get_length(defs); i++) {
                JsonObject *d = json_array_get_object_element(defs, i);
                JsonObject *t = json_object_new();
                json_object_set_string_member(t, "name", aj_str(d, "name"));
                json_object_set_string_member(t, "description", aj_str(d, "description"));
                json_object_set_object_member(t, "inputSchema", aj_object_copy(aj_obj(d, "input_schema")));
                json_array_add_object_element(tools, t);
            }
            JsonObject *r = json_object_new();
            json_object_set_array_member(r, "tools", tools);
            respond(id, r, a ? aj_str(a, "error") : "Stillo Agent is not running.");
            if (a) json_object_unref(a);
        } else if (g_strcmp0(method, "tools/call") == 0) {
            JsonObject *req = json_object_new();
            json_object_set_string_member(req, "op", "call");
            char *call_id = aj_random_id("");
            json_object_set_string_member(req, "id", call_id);
            g_free(call_id);
            json_object_set_string_member(req, "name", aj_str(params, "name") ? aj_str(params, "name") : "");
            JsonObject *args = aj_obj(params, "arguments");
            json_object_set_object_member(req, "arguments", args ? aj_object_copy(args) : json_object_new());
            JsonObject *a = ask_app(req);
            json_object_unref(req);
            if (!a || aj_str(a, "error")) respond(id, NULL, a ? aj_str(a, "error") : "Stillo Agent is not running.");
            else {
                JsonObject *r = json_object_new();
                JsonArray *content = aj_arr(a, "content");
                json_object_set_array_member(r, "content", content ? aj_array_copy(content) : json_array_new());
                json_object_set_boolean_member(r, "isError", aj_bool(a, "isError", FALSE));
                respond(id, r, NULL);
            }
            if (a) json_object_unref(a);
        } else {
            respond(id, NULL, "Method not found");
        }
        if (n) json_node_unref(n);
    }
    g_string_free(line, TRUE);
    return 0;
}
