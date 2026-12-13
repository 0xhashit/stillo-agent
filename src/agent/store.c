/* Conversations and projects, kept as JSON files in ~/.local/share/stillo/agent. */
#include "agent.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>
#include <string.h>

static char *ensure_dir(const char *base, const char *sub) {
    char *dir = g_build_filename(base, "stillo", sub, NULL);
    g_mkdir_with_parents(dir, 0700);
    return dir;
}

char *agent_data_dir(void) { return ensure_dir(g_get_user_data_dir(), "agent"); }
char *agent_config_dir(void) { return ensure_dir(g_get_user_config_dir(), "agent"); }
char *agent_state_dir(void) { return ensure_dir(g_get_user_state_dir(), "agent"); }

GSettings *agent_settings(void) {
    static GSettings *settings;
    if (!settings) {
        GSettingsSchemaSource *source = g_settings_schema_source_get_default();
        GSettingsSchema *schema = source ? g_settings_schema_source_lookup(source, AGENT_SCHEMA, TRUE) : NULL;
        if (schema) {
            settings = g_settings_new(AGENT_SCHEMA);
            g_settings_schema_unref(schema);
        } else {
            g_warning("The %s schema is not installed; using defaults", AGENT_SCHEMA);
        }
    }
    return settings;
}

gboolean agent_write_private(const char *path, const char *contents, GError **error) {
    char *tmp = g_strdup_printf("%s.tmp-%d", path, (int)getpid());
    int fd = g_open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "Could not write %s: %s", tmp, g_strerror(errno));
        g_free(tmp);
        return FALSE;
    }
    size_t len = strlen(contents), done = 0;
    while (done < len) {
        ssize_t n = write(fd, contents + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "Could not write %s: %s", tmp,
                        g_strerror(errno));
            close(fd);
            g_unlink(tmp);
            g_free(tmp);
            return FALSE;
        }
        done += (size_t)n;
    }
    fsync(fd);
    close(fd);
    if (g_rename(tmp, path) != 0) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "Could not save %s: %s", path, g_strerror(errno));
        g_unlink(tmp);
        g_free(tmp);
        return FALSE;
    }
    g_free(tmp);
    return TRUE;
}

static GHashTable *conversations; /* id -> Conversation* */
static GPtrArray *projects;

static void conversation_free(Conversation *c) {
    if (!c) return;
    g_free(c->id);
    g_free(c->title);
    g_free(c->project);
    g_free(c->provider);
    g_free(c->model);
    g_free(c->cli_session);
    if (c->messages) json_array_unref(c->messages);
    if (c->subagents) json_object_unref(c->subagents);
    g_free(c);
}

static void project_free(Project *p) {
    g_free(p->id);
    g_free(p->name);
    g_free(p->folder);
    g_free(p->instructions);
    g_free(p);
}

static char *conversations_dir(void) {
    char *data = agent_data_dir();
    char *dir = g_build_filename(data, "conversations", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_free(data);
    return dir;
}

static Conversation *conversation_from_json(JsonObject *o) {
    const char *id = aj_str(o, "id");
    if (!id) return NULL;
    Conversation *c = g_new0(Conversation, 1);
    c->id = g_strdup(id);
    c->title = g_strdup(aj_str(o, "title") ? aj_str(o, "title") : "New chat");
    c->project = g_strdup(aj_str(o, "project"));
    c->provider = g_strdup(aj_str(o, "provider"));
    c->model = g_strdup(aj_str(o, "model"));
    c->cli_session = g_strdup(aj_str(o, "cli_session"));
    c->created = aj_int(o, "created", 0);
    c->updated = aj_int(o, "updated", c->created);
    JsonArray *m = aj_arr(o, "messages");
    c->messages = m ? aj_array_copy(m) : json_array_new();
    JsonObject *s = aj_obj(o, "subagents");
    c->subagents = s ? aj_object_copy(s) : json_object_new();
    return c;
}

static void projects_load(void) {
    projects = g_ptr_array_new_with_free_func((GDestroyNotify)project_free);
    char *data = agent_data_dir();
    char *path = g_build_filename(data, "projects.json", NULL);
    char *text = NULL;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        JsonNode *root = aj_parse(text, -1, NULL);
        if (root && JSON_NODE_HOLDS_ARRAY(root)) {
            JsonArray *a = json_node_get_array(root);
            for (guint i = 0; i < json_array_get_length(a); i++) {
                JsonObject *o = json_array_get_object_element(a, i);
                if (!aj_str(o, "id")) continue;
                Project *p = g_new0(Project, 1);
                p->id = g_strdup(aj_str(o, "id"));
                p->name = g_strdup(aj_str(o, "name") ? aj_str(o, "name") : "Project");
                p->folder = g_strdup(aj_str(o, "folder"));
                p->instructions = g_strdup(aj_str(o, "instructions"));
                g_ptr_array_add(projects, p);
            }
        }
        if (root) json_node_unref(root);
    }
    g_free(text);
    g_free(path);
    g_free(data);
}

static void projects_save(void) {
    JsonArray *a = json_array_new();
    for (guint i = 0; i < projects->len; i++) {
        Project *p = projects->pdata[i];
        JsonObject *o = json_object_new();
        json_object_set_string_member(o, "id", p->id);
        json_object_set_string_member(o, "name", p->name);
        if (p->folder) json_object_set_string_member(o, "folder", p->folder);
        if (p->instructions) json_object_set_string_member(o, "instructions", p->instructions);
        json_array_add_object_element(a, o);
    }
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_take_array(n, a);
    char *text = aj_to_string(n, TRUE);
    char *data = agent_data_dir();
    char *path = g_build_filename(data, "projects.json", NULL);
    GError *error = NULL;
    if (!agent_write_private(path, text, &error)) {
        g_warning("%s", error->message);
        g_error_free(error);
    }
    g_free(path);
    g_free(data);
    g_free(text);
    json_node_unref(n);
}

void store_load(void) {
    if (conversations) return;
    conversations = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)conversation_free);
    char *dir = conversations_dir();
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *name;
    while (d && (name = g_dir_read_name(d))) {
        if (!g_str_has_suffix(name, ".json")) continue;
        char *path = g_build_filename(dir, name, NULL);
        char *text = NULL;
        if (g_file_get_contents(path, &text, NULL, NULL)) {
            JsonNode *root = aj_parse(text, -1, NULL);
            if (root && JSON_NODE_HOLDS_OBJECT(root)) {
                Conversation *c = conversation_from_json(json_node_get_object(root));
                if (c) g_hash_table_replace(conversations, c->id, c);
            }
            if (root) json_node_unref(root);
        }
        g_free(text);
        g_free(path);
    }
    if (d) g_dir_close(d);
    g_free(dir);
    projects_load();
}

static gint newest_first(gconstpointer a, gconstpointer b) {
    const Conversation *x = *(Conversation *const *)a, *y = *(Conversation *const *)b;
    return x->updated < y->updated ? 1 : x->updated > y->updated ? -1 : 0;
}

GPtrArray *store_conversations(void) {
    GPtrArray *list = g_ptr_array_new();
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, conversations);
    while (g_hash_table_iter_next(&it, NULL, &value)) g_ptr_array_add(list, value);
    g_ptr_array_sort(list, newest_first);
    return list;
}

Conversation *store_conversation(const char *id) {
    return id ? g_hash_table_lookup(conversations, id) : NULL;
}

Conversation *store_new_conversation(const char *project) {
    Conversation *c = g_new0(Conversation, 1);
    c->id = aj_random_id("c-");
    c->title = g_strdup("New chat");
    c->project = g_strdup(project && *project ? project : NULL);
    c->created = c->updated = g_get_real_time() / 1000;
    c->messages = json_array_new();
    c->subagents = json_object_new();
    Provider *p = provider_current();
    if (p) {
        c->provider = g_strdup(p->id);
        c->model = g_strdup(p->model);
    }
    g_hash_table_replace(conversations, c->id, c);
    return c;
}

static JsonObject *conversation_json(Conversation *c, gboolean with_messages) {
    JsonObject *o = json_object_new();
    json_object_set_string_member(o, "id", c->id);
    json_object_set_string_member(o, "title", c->title);
    if (c->project) json_object_set_string_member(o, "project", c->project);
    if (c->provider) json_object_set_string_member(o, "provider", c->provider);
    if (c->model) json_object_set_string_member(o, "model", c->model);
    if (c->cli_session) json_object_set_string_member(o, "cli_session", c->cli_session);
    json_object_set_int_member(o, "created", c->created);
    json_object_set_int_member(o, "updated", c->updated);
    if (with_messages) {
        json_object_set_array_member(o, "messages", aj_array_copy(c->messages));
        json_object_set_object_member(o, "subagents", aj_object_copy(c->subagents));
    }
    return o;
}

void store_save_conversation(Conversation *c) {
    c->updated = g_get_real_time() / 1000;
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, conversation_json(c, TRUE));
    char *text = aj_to_string(n, FALSE);
    char *dir = conversations_dir();
    char *file = g_strdup_printf("%s.json", c->id);
    char *path = g_build_filename(dir, file, NULL);
    GError *error = NULL;
    if (!agent_write_private(path, text, &error)) {
        g_warning("%s", error->message);
        g_error_free(error);
    }
    g_free(path);
    g_free(file);
    g_free(dir);
    g_free(text);
    json_node_unref(n);
}

void store_delete_conversation(const char *id) {
    if (!id || !g_hash_table_contains(conversations, id)) return;
    char *dir = conversations_dir();
    char *file = g_strdup_printf("%s.json", id);
    char *path = g_build_filename(dir, file, NULL);
    g_unlink(path);
    g_free(path);
    g_free(file);
    g_free(dir);
    g_hash_table_remove(conversations, id);
}

GPtrArray *store_projects(void) { return projects; }

Project *store_project(const char *id) {
    for (guint i = 0; id && i < projects->len; i++)
        if (g_strcmp0(((Project *)projects->pdata[i])->id, id) == 0) return projects->pdata[i];
    return NULL;
}

Project *store_save_project(const char *id, const char *name, const char *folder, const char *instructions) {
    Project *p = store_project(id);
    if (!p) {
        p = g_new0(Project, 1);
        p->id = aj_random_id("p-");
        g_ptr_array_add(projects, p);
    }
    g_free(p->name);
    p->name = g_strdup(name && *name ? name : "Project");
    g_free(p->folder);
    p->folder = g_strdup(folder && *folder ? folder : NULL);
    g_free(p->instructions);
    p->instructions = g_strdup(instructions && *instructions ? instructions : NULL);
    projects_save();
    return p;
}

void store_delete_project(const char *id) {
    for (guint i = 0; i < projects->len; i++)
        if (g_strcmp0(((Project *)projects->pdata[i])->id, id) == 0) {
            g_ptr_array_remove_index(projects, i);
            break;
        }
    /* Its chats stay, outside any project. */
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, conversations);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        Conversation *c = value;
        if (g_strcmp0(c->project, id) == 0) {
            g_clear_pointer(&c->project, g_free);
            store_save_conversation(c);
        }
    }
    projects_save();
}

JsonNode *store_index_json(void) {
    JsonObject *o = json_object_new();
    JsonArray *convs = json_array_new();
    GPtrArray *list = store_conversations();
    for (guint i = 0; i < list->len; i++) {
        Conversation *c = list->pdata[i];
        JsonObject *e = conversation_json(c, FALSE);
        json_object_set_boolean_member(e, "busy", run_busy(c));
        json_array_add_object_element(convs, e);
    }
    g_ptr_array_unref(list);
    json_object_set_array_member(o, "conversations", convs);
    JsonArray *projs = json_array_new();
    for (guint i = 0; i < projects->len; i++) {
        Project *p = projects->pdata[i];
        JsonObject *e = json_object_new();
        json_object_set_string_member(e, "id", p->id);
        json_object_set_string_member(e, "name", p->name);
        json_object_set_string_member(e, "folder", p->folder ? p->folder : "");
        json_object_set_string_member(e, "instructions", p->instructions ? p->instructions : "");
        json_array_add_object_element(projs, e);
    }
    json_object_set_array_member(o, "projects", projs);
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, o);
    return n;
}

JsonNode *store_conversation_json(Conversation *c) {
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    JsonObject *o = conversation_json(c, TRUE);
    json_object_set_boolean_member(o, "busy", run_busy(c));
    json_node_take_object(n, o);
    return n;
}

static gboolean text_matches(JsonArray *messages, const char *needle) {
    for (guint i = 0; i < json_array_get_length(messages); i++) {
        JsonObject *m = json_array_get_object_element(messages, i);
        JsonNode *content = json_object_get_member(m, "content");
        if (!content) continue;
        if (JSON_NODE_HOLDS_VALUE(content)) {
            char *folded = g_utf8_casefold(json_node_get_string(content), -1);
            gboolean hit = strstr(folded, needle) != NULL;
            g_free(folded);
            if (hit) return TRUE;
            continue;
        }
        if (!JSON_NODE_HOLDS_ARRAY(content)) continue;
        JsonArray *blocks = json_node_get_array(content);
        for (guint j = 0; j < json_array_get_length(blocks); j++) {
            const char *text = aj_str(json_array_get_object_element(blocks, j), "text");
            if (!text) continue;
            char *folded = g_utf8_casefold(text, -1);
            gboolean hit = strstr(folded, needle) != NULL;
            g_free(folded);
            if (hit) return TRUE;
        }
    }
    return FALSE;
}

GPtrArray *store_search(const char *query) {
    GPtrArray *result = g_ptr_array_new();
    char *needle = g_utf8_casefold(query ? query : "", -1);
    GPtrArray *list = store_conversations();
    for (guint i = 0; i < list->len; i++) {
        Conversation *c = list->pdata[i];
        char *title = g_utf8_casefold(c->title, -1);
        if (!*needle || strstr(title, needle) || text_matches(c->messages, needle)) g_ptr_array_add(result, c);
        g_free(title);
    }
    g_ptr_array_unref(list);
    g_free(needle);
    return result;
}
