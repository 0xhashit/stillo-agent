/* Model providers: their settings, keys, and one streamed turn of each API.
 *
 * Conversations are kept in the Messages API's shape (content blocks: text, thinking, tool_use, tool_result,
 * image). Requests to OpenAI-style APIs are converted on the way out and answers converted back. */
#include "agent.h"
#include <libsecret/secret.h>
#include <string.h>

static GPtrArray *providers;
static char *current_id;

static const SecretSchema secret_schema = {
    "org.stillo.Agent.Secret", SECRET_SCHEMA_NONE,
    {{"provider", SECRET_SCHEMA_ATTRIBUTE_STRING}, {NULL, 0}},
    0, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
};

SoupSession *agent_http(void) {
    static SoupSession *session;
    if (!session) {
        session = soup_session_new();
        soup_session_set_user_agent(session, "stillo-agent/1");
        soup_session_set_timeout(session, 0); /* streams can run for many minutes */
        soup_session_set_idle_timeout(session, 120);
    }
    return session;
}

/* ---------------------------------------------------------------- the provider list */

static void provider_free(Provider *p) {
    g_free(p->id);
    g_free(p->name);
    g_free(p->base_url);
    g_free(p->model);
    g_strfreev(p->models);
    g_free(p);
}

static Provider *provider_new(const char *id, const char *name, ProviderKind kind, const char *url,
                              const char *model, const char *const *models, gboolean vision) {
    Provider *p = g_new0(Provider, 1);
    p->id = g_strdup(id);
    p->name = g_strdup(name);
    p->kind = kind;
    p->base_url = g_strdup(url);
    p->model = g_strdup(model);
    p->models = g_strdupv((char **)models);
    p->vision = vision;
    return p;
}

static const char *const claude_models[] = {"claude-opus-5-5", "claude-sonnet-5-5", "claude-haiku-5-5",
                                            "claude-fable-5-2", NULL};
static const char *const cli_models[] = {"opus", "sonnet", "haiku", NULL};
static const char *const none[] = {NULL};

/* The providers offered out of the box. The person turns on the ones they use in Settings > Agent. */
static void add_presets(void) {
    struct {
        const char *id, *name;
        ProviderKind kind;
        const char *url, *model;
        const char *const *models;
        gboolean vision;
    } presets[] = {
        {"anthropic", "Claude", PROVIDER_ANTHROPIC, "https://api.anthropic.com", "claude-opus-5-5", claude_models, TRUE},
        {"chatgpt", "ChatGPT plan", PROVIDER_CHATGPT, "https://api.openai.com/v1", "", none, TRUE},
        {"openai", "OpenAI API", PROVIDER_OPENAI_CHAT, "https://api.openai.com/v1", "", none, TRUE},
        {"claude-cli", "Claude Code", PROVIDER_CLAUDE_CLI, "", "opus", cli_models, FALSE},
        {"venice", "Venice", PROVIDER_OPENAI_CHAT, "https://api.venice.ai/api/v1", "", none, FALSE},
        {"subq", "Subquadratic", PROVIDER_OPENAI_CHAT, "https://api.subq.ai/v1", "", none, FALSE},
        {"openrouter", "OpenRouter", PROVIDER_OPENAI_CHAT, "https://openrouter.ai/api/v1", "", none, TRUE},
        {"ollama", "Ollama (on this computer)", PROVIDER_OPENAI_CHAT, "http://127.0.0.1:11434/v1", "", none, FALSE},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++) {
        if (provider_find(presets[i].id)) continue;
        g_ptr_array_add(providers, provider_new(presets[i].id, presets[i].name, presets[i].kind, presets[i].url,
                                                presets[i].model, presets[i].models, presets[i].vision));
    }
}

static const char *kind_name(ProviderKind k) {
    switch (k) {
    case PROVIDER_ANTHROPIC: return "anthropic";
    case PROVIDER_OPENAI_CHAT: return "openai-chat";
    case PROVIDER_CHATGPT: return "chatgpt";
    case PROVIDER_CLAUDE_CLI: return "claude-cli";
    }
    return "openai-chat";
}

static ProviderKind kind_from(const char *s) {
    if (g_strcmp0(s, "anthropic") == 0) return PROVIDER_ANTHROPIC;
    if (g_strcmp0(s, "chatgpt") == 0) return PROVIDER_CHATGPT;
    if (g_strcmp0(s, "claude-cli") == 0) return PROVIDER_CLAUDE_CLI;
    return PROVIDER_OPENAI_CHAT;
}

static char *providers_path(void) {
    char *dir = agent_config_dir();
    char *path = g_build_filename(dir, "providers.json", NULL);
    g_free(dir);
    return path;
}

static char **strv_from(JsonArray *a) {
    GPtrArray *list = g_ptr_array_new();
    for (guint i = 0; a && i < json_array_get_length(a); i++) {
        JsonNode *n = json_array_get_element(a, i);
        if (JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING)
            g_ptr_array_add(list, g_strdup(json_node_get_string(n)));
    }
    g_ptr_array_add(list, NULL);
    return (char **)g_ptr_array_free(list, FALSE);
}

static void provider_update_from(Provider *p, JsonObject *o) {
    if (aj_str(o, "name")) { g_free(p->name); p->name = g_strdup(aj_str(o, "name")); }
    if (aj_str(o, "kind")) p->kind = kind_from(aj_str(o, "kind"));
    if (aj_str(o, "base_url")) { g_free(p->base_url); p->base_url = g_strdup(aj_str(o, "base_url")); }
    if (aj_str(o, "model")) { g_free(p->model); p->model = g_strdup(aj_str(o, "model")); }
    if (aj_arr(o, "models")) {
        char **models = strv_from(aj_arr(o, "models"));
        if (models[0] || p->kind != PROVIDER_ANTHROPIC) { g_strfreev(p->models); p->models = models; }
        else g_strfreev(models);
    }
    p->enabled = aj_bool(o, "enabled", p->enabled);
    p->vision = aj_bool(o, "vision", p->vision);
    p->daily_token_limit = aj_int(o, "daily_token_limit", p->daily_token_limit);
}

void providers_load(void) {
    if (!providers) providers = g_ptr_array_new_with_free_func((GDestroyNotify)provider_free);
    g_ptr_array_set_size(providers, 0);
    g_clear_pointer(&current_id, g_free);
    char *path = providers_path();
    char *text = NULL;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        JsonNode *root = aj_parse(text, -1, NULL);
        JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
        current_id = g_strdup(aj_str(o, "current"));
        JsonArray *list = aj_arr(o, "providers");
        for (guint i = 0; list && i < json_array_get_length(list); i++) {
            JsonObject *e = json_array_get_object_element(list, i);
            if (!e || !aj_str(e, "id")) continue;
            Provider *p = provider_new(aj_str(e, "id"), aj_str(e, "id"), PROVIDER_OPENAI_CHAT, "", "", none, FALSE);
            provider_update_from(p, e);
            g_ptr_array_add(providers, p);
        }
        if (root) json_node_unref(root);
    }
    g_free(text);
    g_free(path);
    add_presets();
}

JsonNode *providers_to_json(void) {
    JsonObject *o = json_object_new();
    if (current_id) json_object_set_string_member(o, "current", current_id);
    JsonArray *list = json_array_new();
    for (guint i = 0; i < providers->len; i++) {
        Provider *p = providers->pdata[i];
        JsonObject *e = json_object_new();
        json_object_set_string_member(e, "id", p->id);
        json_object_set_string_member(e, "name", p->name);
        json_object_set_string_member(e, "kind", kind_name(p->kind));
        json_object_set_string_member(e, "base_url", p->base_url ? p->base_url : "");
        json_object_set_string_member(e, "model", p->model ? p->model : "");
        JsonArray *models = json_array_new();
        for (char **m = p->models; m && *m; m++) json_array_add_string_element(models, *m);
        json_object_set_array_member(e, "models", models);
        json_object_set_boolean_member(e, "enabled", p->enabled);
        json_object_set_boolean_member(e, "vision", p->vision);
        json_object_set_int_member(e, "daily_token_limit", p->daily_token_limit);
        json_array_add_object_element(list, e);
    }
    json_object_set_array_member(o, "providers", list);
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, o);
    return n;
}

void providers_save(void) {
    JsonNode *n = providers_to_json();
    char *text = aj_to_string(n, TRUE);
    char *path = providers_path();
    GError *error = NULL;
    if (!agent_write_private(path, text, &error)) {
        g_warning("%s", error->message);
        g_error_free(error);
    }
    g_free(path);
    g_free(text);
    json_node_unref(n);
}

GPtrArray *providers_all(void) { return providers; }

Provider *provider_find(const char *id) {
    for (guint i = 0; id && providers && i < providers->len; i++)
        if (g_strcmp0(((Provider *)providers->pdata[i])->id, id) == 0) return providers->pdata[i];
    return NULL;
}

Provider *provider_current(void) {
    Provider *p = provider_find(current_id);
    if (p && p->enabled) return p;
    for (guint i = 0; i < providers->len; i++)
        if (((Provider *)providers->pdata[i])->enabled) return providers->pdata[i];
    return NULL;
}

void provider_set_current(const char *id, const char *model) {
    Provider *p = provider_find(id);
    if (!p) return;
    g_free(current_id);
    current_id = g_strdup(id);
    if (model && *model) {
        g_free(p->model);
        p->model = g_strdup(model);
    }
    providers_save();
}

/* Settings > Agent: {"action": "remove"|"current"|"update", "id", "provider": {fields}} */
void providers_apply_json(JsonObject *o) {
    const char *op = aj_str(o, "action");
    const char *id = aj_str(o, "id");
    if (g_strcmp0(op, "remove") == 0 && id) {
        for (guint i = 0; i < providers->len; i++)
            if (g_strcmp0(((Provider *)providers->pdata[i])->id, id) == 0) {
                g_ptr_array_remove_index(providers, i);
                break;
            }
        provider_clear_secret(id);
    } else if (g_strcmp0(op, "current") == 0) {
        provider_set_current(id, aj_str(o, "model"));
        return;
    } else {
        Provider *p = provider_find(id);
        if (!p) {
            char *new_id = id ? g_strdup(id) : aj_random_id("custom-");
            p = provider_new(new_id, "Custom", PROVIDER_OPENAI_CHAT, "", "", none, FALSE);
            g_free(new_id);
            g_ptr_array_add(providers, p);
        }
        provider_update_from(p, aj_obj(o, "provider") ? aj_obj(o, "provider") : o);
    }
    providers_save();
}

char *provider_secret(const char *id) {
    GError *error = NULL;
    char *secret = secret_password_lookup_sync(&secret_schema, NULL, &error, "provider", id, NULL);
    if (error) {
        g_warning("Could not read the key of %s from the keyring: %s", id, error->message);
        g_error_free(error);
    }
    char *copy = g_strdup(secret);
    if (secret) secret_password_free(secret);
    return copy;
}

gboolean provider_set_secret(const char *id, const char *secret, GError **error) {
    char *label = g_strdup_printf("Stillo Agent: %s", id);
    gboolean ok = secret_password_store_sync(&secret_schema, SECRET_COLLECTION_DEFAULT, label, secret, NULL, error,
                                             "provider", id, NULL);
    g_free(label);
    return ok;
}

void provider_clear_secret(const char *id) {
    secret_password_clear_sync(&secret_schema, NULL, NULL, "provider", id, NULL);
}

static gboolean needs_key(Provider *p) {
    if (p->kind == PROVIDER_CHATGPT || p->kind == PROVIDER_CLAUDE_CLI) return FALSE;
    /* A model server on this computer usually takes no key. */
    return !(p->base_url && (g_str_has_prefix(p->base_url, "http://127.0.0.1") ||
                             g_str_has_prefix(p->base_url, "http://localhost")));
}

gboolean provider_ready(Provider *p, char **why) {
    if (!p) {
        if (why) *why = g_strdup("No model provider is set up. Open Settings > Agent to connect one.");
        return FALSE;
    }
    if (p->kind == PROVIDER_CLAUDE_CLI) {
        char *path = g_find_program_in_path("claude");
        gboolean ok = path != NULL;
        g_free(path);
        if (!ok && why) *why = g_strdup("Claude Code is not installed (the claude command was not found).");
        return ok;
    }
    if (p->kind == PROVIDER_CHATGPT) {
        gboolean ok = chatgpt_signed_in(NULL);
        if (!ok && why) *why = g_strdup("Sign in with ChatGPT in Settings > Agent.");
        return ok;
    }
    if (needs_key(p)) {
        char *key = provider_secret(p->id);
        gboolean ok = key && *key;
        g_free(key);
        if (!ok) {
            if (why) *why = g_strdup_printf("%s has no API key. Add one in Settings > Agent.", p->name);
            return FALSE;
        }
    }
    if (!p->model || !*p->model) {
        if (why) *why = g_strdup_printf("Choose a model for %s.", p->name);
        return FALSE;
    }
    return TRUE;
}

/* ---------------------------------------------------------------- usage */

static JsonObject *usage_doc;
static char *usage_path(void) {
    char *dir = agent_state_dir();
    char *path = g_build_filename(dir, "usage.json", NULL);
    g_free(dir);
    return path;
}

static char *today(void) {
    GDateTime *now = g_date_time_new_now_local();
    char *s = g_date_time_format(now, "%Y-%m-%d");
    g_date_time_unref(now);
    return s;
}

static JsonObject *usage_load(void) {
    if (usage_doc) return usage_doc;
    char *path = usage_path();
    char *text = NULL;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        JsonNode *root = aj_parse(text, -1, NULL);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) usage_doc = json_object_ref(json_node_get_object(root));
        if (root) json_node_unref(root);
    }
    g_free(text);
    g_free(path);
    if (!usage_doc) usage_doc = json_object_new();
    return usage_doc;
}

void usage_add(const char *provider, gint64 input, gint64 output) {
    JsonObject *doc = usage_load();
    char *day = today();
    JsonObject *d = aj_obj(doc, day);
    if (!d) {
        /* Keep only today. */
        GList *members = json_object_get_members(doc);
        for (GList *l = members; l; l = l->next) json_object_remove_member(doc, l->data);
        g_list_free(members);
        d = json_object_new();
        json_object_set_object_member(doc, day, d);
    }
    JsonObject *p = aj_obj(d, provider);
    if (!p) {
        p = json_object_new();
        json_object_set_object_member(d, provider, p);
    }
    json_object_set_int_member(p, "input", aj_int(p, "input", 0) + input);
    json_object_set_int_member(p, "output", aj_int(p, "output", 0) + output);
    char *text = aj_object_to_string(doc);
    char *path = usage_path();
    agent_write_private(path, text, NULL);
    g_free(path);
    g_free(text);
    g_free(day);
}

gint64 usage_today(const char *provider) {
    char *day = today();
    JsonObject *p = aj_obj(aj_obj(usage_load(), day), provider);
    g_free(day);
    return aj_int(p, "input", 0) + aj_int(p, "output", 0);
}

/* ---------------------------------------------------------------- streaming turns */

typedef struct {
    Provider *provider;
    AgentRun *run;
    const TurnCallbacks *cb;
    GCancellable *cancel;
    SoupMessage *msg;
    GDataInputStream *lines;
    GString *event, *data, *body;
    JsonArray *content;       /* the finished blocks */
    GHashTable *open_blocks;  /* index -> JsonObject* being built (Anthropic) */
    GHashTable *partial_json; /* index -> GString* of a tool's input (Anthropic) or call id -> GString (OpenAI) */
    GString *text;            /* OpenAI: the answer's text */
    GString *reasoning;       /* OpenAI: reasoning summary */
    GPtrArray *calls;         /* OpenAI: JsonObject* {id, name} in order */
    char *stop;
    char *error;
    gint64 input_tokens, output_tokens;
    gboolean done;
    int status;
} Turn;

static void turn_free(Turn *t) {
    g_clear_object(&t->msg);
    g_clear_object(&t->lines);
    g_clear_object(&t->cancel);
    g_string_free(t->event, TRUE);
    g_string_free(t->data, TRUE);
    g_string_free(t->body, TRUE);
    if (t->content) json_array_unref(t->content);
    g_hash_table_destroy(t->open_blocks);
    g_hash_table_destroy(t->partial_json);
    g_string_free(t->text, TRUE);
    g_string_free(t->reasoning, TRUE);
    g_ptr_array_unref(t->calls);
    g_free(t->stop);
    g_free(t->error);
    g_free(t);
}

static void partial_free(gpointer s) { g_string_free(s, TRUE); }

static Turn *turn_new(Provider *p, AgentRun *run, const TurnCallbacks *cb, GCancellable *cancel) {
    Turn *t = g_new0(Turn, 1);
    t->provider = p;
    t->run = run;
    t->cb = cb;
    t->cancel = cancel ? g_object_ref(cancel) : g_cancellable_new();
    t->event = g_string_new(NULL);
    t->data = g_string_new(NULL);
    t->body = g_string_new(NULL);
    t->content = json_array_new();
    t->open_blocks = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)json_object_unref);
    t->partial_json = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, partial_free);
    t->text = g_string_new(NULL);
    t->reasoning = g_string_new(NULL);
    t->calls = g_ptr_array_new_with_free_func((GDestroyNotify)json_object_unref);
    return t;
}

static void turn_finish(Turn *t) {
    if (t->input_tokens || t->output_tokens) usage_add(t->provider->id, t->input_tokens, t->output_tokens);
    const char *error = t->error;
    if (!error && g_cancellable_is_cancelled(t->cancel)) error = "Stopped.";
    t->cb->finished(t->run, t->content, t->stop ? t->stop : (error ? "error" : "end_turn"), error);
    turn_free(t);
}

static void set_error(Turn *t, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void set_error(Turn *t, const char *fmt, ...) {
    if (t->error) return;
    va_list ap;
    va_start(ap, fmt);
    t->error = g_strdup_vprintf(fmt, ap);
    va_end(ap);
}

/* --- Anthropic Messages API events */

static void anthropic_event(Turn *t, const char *type, JsonObject *o) {
    if (g_strcmp0(type, "message_start") == 0) {
        JsonObject *usage = aj_obj(aj_obj(o, "message"), "usage");
        t->input_tokens += aj_int(usage, "input_tokens", 0) + aj_int(usage, "cache_read_input_tokens", 0) +
                           aj_int(usage, "cache_creation_input_tokens", 0);
    } else if (g_strcmp0(type, "content_block_start") == 0) {
        gint64 index = aj_int(o, "index", 0);
        JsonObject *block = aj_obj(o, "content_block");
        if (!block) return;
        JsonObject *copy = aj_object_copy(block);
        g_hash_table_replace(t->open_blocks, GINT_TO_POINTER(index), copy);
        const char *bt = aj_str(copy, "type");
        if (g_strcmp0(bt, "tool_use") == 0) {
            char *key = g_strdup_printf("%" G_GINT64_FORMAT, index);
            g_hash_table_replace(t->partial_json, key, g_string_new(NULL));
            if (t->cb->tool_started) t->cb->tool_started(t->run, aj_str(copy, "id"), aj_str(copy, "name"));
        }
    } else if (g_strcmp0(type, "content_block_delta") == 0) {
        gint64 index = aj_int(o, "index", 0);
        JsonObject *block = g_hash_table_lookup(t->open_blocks, GINT_TO_POINTER(index));
        JsonObject *delta = aj_obj(o, "delta");
        const char *dt = aj_str(delta, "type");
        if (!block || !dt) return;
        if (g_strcmp0(dt, "text_delta") == 0) {
            const char *s = aj_str(delta, "text");
            char *joined = g_strconcat(aj_str(block, "text") ? aj_str(block, "text") : "", s ? s : "", NULL);
            json_object_set_string_member(block, "text", joined);
            g_free(joined);
            if (s && t->cb->text) t->cb->text(t->run, s);
        } else if (g_strcmp0(dt, "thinking_delta") == 0) {
            const char *s = aj_str(delta, "thinking");
            char *joined = g_strconcat(aj_str(block, "thinking") ? aj_str(block, "thinking") : "", s ? s : "", NULL);
            json_object_set_string_member(block, "thinking", joined);
            g_free(joined);
            if (s && t->cb->thinking) t->cb->thinking(t->run, s);
        } else if (g_strcmp0(dt, "signature_delta") == 0) {
            const char *s = aj_str(delta, "signature");
            char *joined = g_strconcat(aj_str(block, "signature") ? aj_str(block, "signature") : "", s ? s : "", NULL);
            json_object_set_string_member(block, "signature", joined);
            g_free(joined);
        } else if (g_strcmp0(dt, "input_json_delta") == 0) {
            char key[32];
            g_snprintf(key, sizeof key, "%" G_GINT64_FORMAT, index);
            GString *partial = g_hash_table_lookup(t->partial_json, key);
            if (partial && aj_str(delta, "partial_json")) g_string_append(partial, aj_str(delta, "partial_json"));
        }
    } else if (g_strcmp0(type, "content_block_stop") == 0) {
        gint64 index = aj_int(o, "index", 0);
        JsonObject *block = g_hash_table_lookup(t->open_blocks, GINT_TO_POINTER(index));
        if (!block) return;
        if (g_strcmp0(aj_str(block, "type"), "tool_use") == 0) {
            char key[32];
            g_snprintf(key, sizeof key, "%" G_GINT64_FORMAT, index);
            GString *partial = g_hash_table_lookup(t->partial_json, key);
            JsonNode *input = partial && partial->len ? aj_parse(partial->str, (gssize)partial->len, NULL) : NULL;
            if (!input || !JSON_NODE_HOLDS_OBJECT(input)) {
                if (input) json_node_unref(input);
                input = json_node_new(JSON_NODE_OBJECT);
                json_node_take_object(input, json_object_new());
                /* An unparsable input is reported to the model as an error when the tool runs. */
                if (partial && partial->len) json_object_set_boolean_member(block, "_invalid_input", TRUE);
            }
            json_object_set_member(block, "input", input);
        }
        json_array_add_object_element(t->content, json_object_ref(block));
        g_hash_table_remove(t->open_blocks, GINT_TO_POINTER(index));
    } else if (g_strcmp0(type, "message_delta") == 0) {
        const char *stop = aj_str(aj_obj(o, "delta"), "stop_reason");
        if (stop) {
            g_free(t->stop);
            t->stop = g_strdup(stop);
        }
        t->output_tokens += aj_int(aj_obj(o, "usage"), "output_tokens", 0);
    } else if (g_strcmp0(type, "message_stop") == 0) {
        t->done = TRUE;
    } else if (g_strcmp0(type, "error") == 0) {
        JsonObject *e = aj_obj(o, "error");
        set_error(t, "%s", aj_str(e, "message") ? aj_str(e, "message") : "The model service reported an error.");
    }
}

/* --- OpenAI Chat Completions events */

static void openai_chat_event(Turn *t, JsonObject *o) {
    JsonObject *usage = aj_obj(o, "usage");
    if (usage) {
        t->input_tokens = aj_int(usage, "prompt_tokens", t->input_tokens);
        t->output_tokens = aj_int(usage, "completion_tokens", t->output_tokens);
    }
    if (aj_obj(o, "error")) {
        set_error(t, "%s", aj_str(aj_obj(o, "error"), "message") ? aj_str(aj_obj(o, "error"), "message")
                                                                   : "The model service reported an error.");
        return;
    }
    JsonArray *choices = aj_arr(o, "choices");
    if (!choices || !json_array_get_length(choices)) return;
    JsonObject *choice = json_array_get_object_element(choices, 0);
    JsonObject *delta = aj_obj(choice, "delta");
    const char *s = aj_str(delta, "content");
    if (s && *s) {
        g_string_append(t->text, s);
        if (t->cb->text) t->cb->text(t->run, s);
    }
    const char *r = aj_str(delta, "reasoning_content") ? aj_str(delta, "reasoning_content") : aj_str(delta, "reasoning");
    if (r && *r) {
        g_string_append(t->reasoning, r);
        if (t->cb->thinking) t->cb->thinking(t->run, r);
    }
    JsonArray *calls = aj_arr(delta, "tool_calls");
    for (guint i = 0; calls && i < json_array_get_length(calls); i++) {
        JsonObject *call = json_array_get_object_element(calls, i);
        gint64 index = aj_int(call, "index", (gint64)i);
        while ((gint64)t->calls->len <= index) g_ptr_array_add(t->calls, json_object_new());
        JsonObject *entry = t->calls->pdata[index];
        if (aj_str(call, "id") && !aj_str(entry, "id")) json_object_set_string_member(entry, "id", aj_str(call, "id"));
        JsonObject *fn = aj_obj(call, "function");
        if (aj_str(fn, "name") && !aj_str(entry, "name")) {
            json_object_set_string_member(entry, "name", aj_str(fn, "name"));
            if (!aj_str(entry, "id")) {
                char *id = aj_random_id("call_");
                json_object_set_string_member(entry, "id", id);
                g_free(id);
            }
            if (t->cb->tool_started) t->cb->tool_started(t->run, aj_str(entry, "id"), aj_str(entry, "name"));
        }
        if (aj_str(fn, "arguments")) {
            char key[32];
            g_snprintf(key, sizeof key, "%" G_GINT64_FORMAT, index);
            GString *partial = g_hash_table_lookup(t->partial_json, key);
            if (!partial) {
                partial = g_string_new(NULL);
                g_hash_table_replace(t->partial_json, g_strdup(key), partial);
            }
            g_string_append(partial, aj_str(fn, "arguments"));
        }
    }
    const char *finish = aj_str(choice, "finish_reason");
    if (finish) {
        g_free(t->stop);
        t->stop = g_strdup(g_strcmp0(finish, "tool_calls") == 0 ? "tool_use"
                           : g_strcmp0(finish, "length") == 0  ? "max_tokens"
                           : g_strcmp0(finish, "content_filter") == 0 ? "refusal"
                                                                       : "end_turn");
    }
}

/* Builds the canonical assistant blocks from an OpenAI-style answer. */
static void openai_collect(Turn *t) {
    if (t->reasoning->len) {
        JsonObject *b = json_object_new();
        json_object_set_string_member(b, "type", "openai_reasoning"); /* shown, never sent back */
        json_object_set_string_member(b, "text", t->reasoning->str);
        json_array_add_object_element(t->content, b);
    }
    if (t->text->len) {
        JsonObject *b = json_object_new();
        json_object_set_string_member(b, "type", "text");
        json_object_set_string_member(b, "text", t->text->str);
        json_array_add_object_element(t->content, b);
    }
    for (guint i = 0; i < t->calls->len; i++) {
        JsonObject *entry = t->calls->pdata[i];
        if (!aj_str(entry, "name")) continue;
        char key[32];
        g_snprintf(key, sizeof key, "%u", i);
        GString *args = g_hash_table_lookup(t->partial_json, key);
        if (!args) args = g_hash_table_lookup(t->partial_json, aj_str(entry, "id"));
        JsonObject *b = json_object_new();
        json_object_set_string_member(b, "type", "tool_use");
        json_object_set_string_member(b, "id", aj_str(entry, "id"));
        json_object_set_string_member(b, "name", aj_str(entry, "name"));
        JsonNode *input = args && args->len ? aj_parse(args->str, (gssize)args->len, NULL) : NULL;
        if (!input || !JSON_NODE_HOLDS_OBJECT(input)) {
            if (input) json_node_unref(input);
            if (args && args->len) json_object_set_boolean_member(b, "_invalid_input", TRUE);
            input = json_node_new(JSON_NODE_OBJECT);
            json_node_take_object(input, json_object_new());
        }
        json_object_set_member(b, "input", input);
        json_array_add_object_element(t->content, b);
    }
    if (t->calls->len && (!t->stop || g_strcmp0(t->stop, "end_turn") == 0)) {
        g_free(t->stop);
        t->stop = g_strdup("tool_use");
    }
}

/* --- OpenAI Responses API events (the ChatGPT plan) */

static void responses_event(Turn *t, const char *type, JsonObject *o) {
    if (!type) type = aj_str(o, "type");
    if (g_strcmp0(type, "response.output_text.delta") == 0) {
        const char *s = aj_str(o, "delta");
        if (s) {
            g_string_append(t->text, s);
            if (t->cb->text) t->cb->text(t->run, s);
        }
    } else if (g_strcmp0(type, "response.reasoning_summary_text.delta") == 0) {
        const char *s = aj_str(o, "delta");
        if (s) {
            g_string_append(t->reasoning, s);
            if (t->cb->thinking) t->cb->thinking(t->run, s);
        }
    } else if (g_strcmp0(type, "response.output_item.added") == 0) {
        JsonObject *item = aj_obj(o, "item");
        if (g_strcmp0(aj_str(item, "type"), "function_call") == 0) {
            JsonObject *entry = json_object_new();
            json_object_set_string_member(entry, "id", aj_str(item, "call_id") ? aj_str(item, "call_id") : "call");
            json_object_set_string_member(entry, "item", aj_str(item, "id") ? aj_str(item, "id") : "");
            json_object_set_string_member(entry, "name", aj_str(item, "name") ? aj_str(item, "name") : "");
            g_ptr_array_add(t->calls, entry);
            char key[32];
            g_snprintf(key, sizeof key, "%u", t->calls->len - 1);
            g_hash_table_replace(t->partial_json, g_strdup(key), g_string_new(NULL));
            if (t->cb->tool_started) t->cb->tool_started(t->run, aj_str(entry, "id"), aj_str(entry, "name"));
        }
    } else if (g_strcmp0(type, "response.function_call_arguments.delta") == 0) {
        const char *item = aj_str(o, "item_id");
        for (guint i = 0; i < t->calls->len; i++)
            if (g_strcmp0(aj_str(t->calls->pdata[i], "item"), item) == 0 || t->calls->len == 1) {
                char key[32];
                g_snprintf(key, sizeof key, "%u", i);
                GString *partial = g_hash_table_lookup(t->partial_json, key);
                if (partial && aj_str(o, "delta")) g_string_append(partial, aj_str(o, "delta"));
                break;
            }
    } else if (g_strcmp0(type, "response.output_item.done") == 0) {
        JsonObject *item = aj_obj(o, "item");
        if (g_strcmp0(aj_str(item, "type"), "function_call") == 0 && aj_str(item, "arguments")) {
            for (guint i = 0; i < t->calls->len; i++)
                if (g_strcmp0(aj_str(t->calls->pdata[i], "id"), aj_str(item, "call_id")) == 0) {
                    char key[32];
                    g_snprintf(key, sizeof key, "%u", i);
                    g_hash_table_replace(t->partial_json, g_strdup(key), g_string_new(aj_str(item, "arguments")));
                }
        }
    } else if (g_strcmp0(type, "response.completed") == 0) {
        JsonObject *usage = aj_obj(aj_obj(o, "response"), "usage");
        t->input_tokens = aj_int(usage, "input_tokens", 0);
        t->output_tokens = aj_int(usage, "output_tokens", 0);
        t->done = TRUE;
    } else if (g_strcmp0(type, "response.incomplete") == 0) {
        g_free(t->stop);
        t->stop = g_strdup("max_tokens");
        t->done = TRUE;
    } else if (g_strcmp0(type, "response.failed") == 0 || g_strcmp0(type, "error") == 0) {
        JsonObject *e = aj_obj(aj_obj(o, "response"), "error");
        if (!e) e = aj_obj(o, "error");
        if (!e) e = o;
        const char *code = aj_str(e, "code");
        if (g_strcmp0(code, "subscription_sharing_usage_limit_exceeded") == 0)
            set_error(t, "Your ChatGPT plan's usage limit is reached. Manage usage at https://chatgpt.com/settings/usage");
        else if (g_strcmp0(code, "subscription_sharing_usage_unavailable") == 0)
            set_error(t, "Your ChatGPT plan can't be used by apps right now. See https://chatgpt.com/settings/usage");
        else set_error(t, "%s", aj_str(e, "message") ? aj_str(e, "message") : "ChatGPT reported an error.");
        t->done = TRUE;
    }
}

/* --- reading the event stream */

static void dispatch(Turn *t) {
    if (!t->data->len) {
        g_string_truncate(t->event, 0);
        return;
    }
    if (strcmp(t->data->str, "[DONE]") == 0) {
        t->done = TRUE;
    } else {
        JsonNode *node = aj_parse(t->data->str, (gssize)t->data->len, NULL);
        if (node && JSON_NODE_HOLDS_OBJECT(node)) {
            JsonObject *o = json_node_get_object(node);
            const char *type = t->event->len ? t->event->str : aj_str(o, "type");
            switch (t->provider->kind) {
            case PROVIDER_ANTHROPIC: anthropic_event(t, type, o); break;
            case PROVIDER_CHATGPT: responses_event(t, type, o); break;
            default: openai_chat_event(t, o); break;
            }
        }
        if (node) json_node_unref(node);
    }
    g_string_truncate(t->event, 0);
    g_string_truncate(t->data, 0);
}

static void read_line(Turn *t);

static void line_ready(GObject *source, GAsyncResult *result, gpointer data) {
    Turn *t = data;
    GError *error = NULL;
    gsize length = 0;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(source), result, &length, &error);
    if (error) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) set_error(t, "Connection lost: %s", error->message);
        g_error_free(error);
        if (t->provider->kind != PROVIDER_ANTHROPIC) openai_collect(t);
        turn_finish(t);
        return;
    }
    if (!line) { /* end of the stream */
        dispatch(t);
        if (t->status >= 400 || (!t->done && !t->error && t->body->len && !json_array_get_length(t->content) && !t->text->len)) {
            /* An error answer is plain JSON rather than events. */
            JsonNode *node = aj_parse(t->body->str, (gssize)t->body->len, NULL);
            JsonObject *o = node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
            JsonObject *e = aj_obj(o, "error");
            const char *message = e ? aj_str(e, "message") : aj_str(o, "message");
            if (!message && o && aj_str(o, "detail")) message = aj_str(o, "detail");
            set_error(t, "%s (HTTP %d)", message ? message : (t->body->len < 300 ? t->body->str : "The request failed"),
                      t->status);
            if (node) json_node_unref(node);
        }
        if (t->provider->kind != PROVIDER_ANTHROPIC) openai_collect(t);
        turn_finish(t);
        return;
    }
    if (t->status >= 400) {
        g_string_append(t->body, line);
    } else if (!*line) {
        dispatch(t);
    } else if (g_str_has_prefix(line, "event:")) {
        g_string_assign(t->event, g_strstrip(line + 6));
    } else if (g_str_has_prefix(line, "data:")) {
        const char *d = line + 5;
        if (*d == ' ') d++;
        if (t->data->len) g_string_append_c(t->data, '\n');
        g_string_append(t->data, d);
    } else if (*line != ':') {
        g_string_append(t->body, line); /* not an event stream: keep for the error message */
    }
    g_free(line);
    read_line(t);
}

static void read_line(Turn *t) {
    g_data_input_stream_read_line_async(t->lines, G_PRIORITY_DEFAULT, t->cancel, line_ready, t);
}

static void sent(GObject *source, GAsyncResult *result, gpointer data) {
    Turn *t = data;
    GError *error = NULL;
    GInputStream *stream = soup_session_send_finish(SOUP_SESSION(source), result, &error);
    if (!stream) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            set_error(t, "Could not reach %s: %s", t->provider->name, error->message);
        g_error_free(error);
        turn_finish(t);
        return;
    }
    t->status = (int)soup_message_get_status(t->msg);
    t->lines = g_data_input_stream_new(stream);
    g_data_input_stream_set_newline_type(t->lines, G_DATA_STREAM_NEWLINE_TYPE_ANY);
    g_object_unref(stream);
    read_line(t);
}

static void post_json(Turn *t, const char *url, JsonObject *body, const char *const *headers) {
    t->msg = soup_message_new("POST", url);
    if (!t->msg) {
        set_error(t, "The address of %s is not valid: %s", t->provider->name, url);
        json_object_unref(body);
        turn_finish(t);
        return;
    }
    SoupMessageHeaders *h = soup_message_get_request_headers(t->msg);
    for (const char *const *p = headers; p && p[0] && p[1]; p += 2) soup_message_headers_replace(h, p[0], p[1]);
    soup_message_headers_replace(h, "Accept", "text/event-stream");
    char *text = aj_object_to_string(body);
    json_object_unref(body);
    GBytes *bytes = g_bytes_new_take(text, strlen(text));
    soup_message_set_request_body_from_bytes(t->msg, "application/json", bytes);
    g_bytes_unref(bytes);
    soup_session_send_async(agent_http(), t->msg, G_PRIORITY_DEFAULT, t->cancel, sent, t);
}

/* ---------------------------------------------------------------- request bodies */

static gboolean modern_claude(const char *model) {
    return model && (strstr(model, "-5") || strstr(model, "4-6") || strstr(model, "4-7") || strstr(model, "4-8")) &&
           !strstr(model, "haiku-4");
}

static gboolean fallback_model(const char *model) {
    static const char *const ids[] = {"claude-fable-5-2", "claude-fable-5-1", "claude-opus-5-5", "claude-opus-5",
                                      "claude-sonnet-5-5", NULL};
    return model && g_strv_contains(ids, model);
}

/* Messages for the Messages API: blocks this app adds for its own display are left out. */
static JsonArray *anthropic_messages(JsonArray *messages) {
    JsonArray *out = json_array_new();
    for (guint i = 0; i < json_array_get_length(messages); i++) {
        JsonObject *m = json_array_get_object_element(messages, i);
        JsonNode *content = json_object_get_member(m, "content");
        JsonObject *copy = json_object_new();
        json_object_set_string_member(copy, "role", aj_str(m, "role"));
        if (content && JSON_NODE_HOLDS_ARRAY(content)) {
            JsonArray *blocks = json_array_new();
            JsonArray *src = json_node_get_array(content);
            for (guint j = 0; j < json_array_get_length(src); j++) {
                JsonObject *b = json_array_get_object_element(src, j);
                const char *type = aj_str(b, "type");
                if (!type || g_str_has_prefix(type, "openai_") || g_str_has_prefix(type, "cli_") ||
                    g_strcmp0(type, "note") == 0)
                    continue;
                JsonObject *bc = aj_object_copy(b);
                json_object_remove_member(bc, "_invalid_input");
                json_object_remove_member(bc, "_ui");
                json_array_add_object_element(blocks, bc);
            }
            if (!json_array_get_length(blocks)) {
                json_array_unref(blocks);
                json_object_unref(copy);
                continue;
            }
            json_object_set_array_member(copy, "content", blocks);
        } else if (content) {
            json_object_set_member(copy, "content", json_node_copy(content));
        }
        json_array_add_object_element(out, copy);
    }
    return out;
}

static void anthropic_turn(Turn *t, const char *model, const char *system, JsonArray *messages, JsonArray *tools) {
    char *key = provider_secret(t->provider->id);
    JsonObject *body = json_object_new();
    json_object_set_string_member(body, "model", model);
    json_object_set_int_member(body, "max_tokens", 64000);
    json_object_set_boolean_member(body, "stream", TRUE);
    if (system && *system) json_object_set_string_member(body, "system", system);
    json_object_set_array_member(body, "messages", anthropic_messages(messages));
    if (tools && json_array_get_length(tools)) {
        JsonArray *defs = json_array_new();
        for (guint i = 0; i < json_array_get_length(tools); i++) {
            JsonObject *d = aj_object_copy(json_array_get_object_element(tools, i));
            json_object_set_boolean_member(d, "eager_input_streaming", TRUE);
            json_array_add_object_element(defs, d);
        }
        json_object_set_array_member(body, "tools", defs);
    }
    if (modern_claude(model)) {
        JsonObject *thinking = json_object_new();
        json_object_set_string_member(thinking, "type", "adaptive");
        json_object_set_string_member(thinking, "display", "summarized");
        json_object_set_object_member(body, "thinking", thinking);
        GSettings *s = agent_settings();
        char *effort = s ? g_settings_get_string(s, "effort") : g_strdup("high");
        JsonObject *output = json_object_new();
        json_object_set_string_member(output, "effort", effort && *effort ? effort : "high");
        json_object_set_object_member(body, "output_config", output);
        g_free(effort);
    }
    gboolean fallbacks = fallback_model(model);
    if (fallbacks) json_object_set_string_member(body, "fallbacks", "default");
    char *url = g_strdup_printf("%s/v1/messages", t->provider->base_url && *t->provider->base_url
                                                      ? t->provider->base_url : "https://api.anthropic.com");
    const char *headers[] = {"x-api-key", key ? key : "", "anthropic-version", "2026-10-21",
                             fallbacks ? "anthropic-beta" : NULL, fallbacks ? "server-side-fallback-2026-07-01" : NULL,
                             NULL, NULL};
    post_json(t, url, body, headers);
    g_free(url);
    if (key) memset(key, 0, strlen(key));
    g_free(key);
}

/* The text of a tool result, for APIs whose tool results are plain strings. */
static char *result_text(JsonObject *block, GPtrArray *images) {
    JsonNode *content = json_object_get_member(block, "content");
    if (!content) return g_strdup("");
    if (JSON_NODE_HOLDS_VALUE(content)) return g_strdup(json_node_get_string(content));
    GString *s = g_string_new(NULL);
    if (JSON_NODE_HOLDS_ARRAY(content)) {
        JsonArray *a = json_node_get_array(content);
        for (guint i = 0; i < json_array_get_length(a); i++) {
            JsonObject *b = json_array_get_object_element(a, i);
            if (g_strcmp0(aj_str(b, "type"), "text") == 0) {
                if (s->len) g_string_append_c(s, '\n');
                g_string_append(s, aj_str(b, "text") ? aj_str(b, "text") : "");
            } else if (g_strcmp0(aj_str(b, "type"), "image") == 0 && images) {
                g_ptr_array_add(images, json_object_ref(b));
                if (s->len) g_string_append_c(s, '\n');
                g_string_append(s, "[image attached below]");
            }
        }
    }
    return g_string_free(s, FALSE);
}

static char *data_url(JsonObject *image) {
    JsonObject *src = aj_obj(image, "source");
    return g_strdup_printf("data:%s;base64,%s", aj_str(src, "media_type") ? aj_str(src, "media_type") : "image/png",
                           aj_str(src, "data") ? aj_str(src, "data") : "");
}

static JsonArray *chat_messages(const char *system, JsonArray *messages, gboolean vision) {
    JsonArray *out = json_array_new();
    if (system && *system) {
        JsonObject *s = json_object_new();
        json_object_set_string_member(s, "role", "system");
        json_object_set_string_member(s, "content", system);
        json_array_add_object_element(out, s);
    }
    for (guint i = 0; i < json_array_get_length(messages); i++) {
        JsonObject *m = json_array_get_object_element(messages, i);
        const char *role = aj_str(m, "role");
        JsonNode *content = json_object_get_member(m, "content");
        if (content && JSON_NODE_HOLDS_VALUE(content)) {
            JsonObject *o = json_object_new();
            json_object_set_string_member(o, "role", role);
            json_object_set_string_member(o, "content", json_node_get_string(content));
            json_array_add_object_element(out, o);
            continue;
        }
        if (!content || !JSON_NODE_HOLDS_ARRAY(content)) continue;
        JsonArray *blocks = json_node_get_array(content);
        if (g_strcmp0(role, "assistant") == 0) {
            GString *text = g_string_new(NULL);
            JsonArray *calls = json_array_new();
            for (guint j = 0; j < json_array_get_length(blocks); j++) {
                JsonObject *b = json_array_get_object_element(blocks, j);
                const char *type = aj_str(b, "type");
                if (g_strcmp0(type, "text") == 0) g_string_append(text, aj_str(b, "text") ? aj_str(b, "text") : "");
                else if (g_strcmp0(type, "tool_use") == 0) {
                    JsonObject *call = json_object_new();
                    json_object_set_string_member(call, "id", aj_str(b, "id"));
                    json_object_set_string_member(call, "type", "function");
                    JsonObject *fn = json_object_new();
                    json_object_set_string_member(fn, "name", aj_str(b, "name"));
                    JsonObject *input = aj_obj(b, "input");
                    char *args = input ? aj_object_to_string(input) : g_strdup("{}");
                    json_object_set_string_member(fn, "arguments", args);
                    g_free(args);
                    json_object_set_object_member(call, "function", fn);
                    json_array_add_object_element(calls, call);
                }
            }
            JsonObject *o = json_object_new();
            json_object_set_string_member(o, "role", "assistant");
            if (text->len) json_object_set_string_member(o, "content", text->str);
            else json_object_set_null_member(o, "content");
            if (json_array_get_length(calls)) json_object_set_array_member(o, "tool_calls", calls);
            else json_array_unref(calls);
            g_string_free(text, TRUE);
            json_array_add_object_element(out, o);
            continue;
        }
        /* user: tool results become "tool" messages; text and images one user message */
        JsonArray *parts = json_array_new();
        GPtrArray *images = g_ptr_array_new_with_free_func((GDestroyNotify)json_object_unref);
        for (guint j = 0; j < json_array_get_length(blocks); j++) {
            JsonObject *b = json_array_get_object_element(blocks, j);
            const char *type = aj_str(b, "type");
            if (g_strcmp0(type, "tool_result") == 0) {
                char *text = result_text(b, vision ? images : NULL);
                JsonObject *o = json_object_new();
                json_object_set_string_member(o, "role", "tool");
                json_object_set_string_member(o, "tool_call_id", aj_str(b, "tool_use_id"));
                json_object_set_string_member(o, "content", text);
                json_array_add_object_element(out, o);
                g_free(text);
            } else if (g_strcmp0(type, "text") == 0) {
                JsonObject *p = json_object_new();
                json_object_set_string_member(p, "type", "text");
                json_object_set_string_member(p, "text", aj_str(b, "text") ? aj_str(b, "text") : "");
                json_array_add_object_element(parts, p);
            } else if (g_strcmp0(type, "image") == 0 && vision) {
                g_ptr_array_add(images, json_object_ref(b));
            }
        }
        for (guint j = 0; j < images->len; j++) {
            JsonObject *p = json_object_new();
            json_object_set_string_member(p, "type", "image_url");
            JsonObject *u = json_object_new();
            char *url = data_url(images->pdata[j]);
            json_object_set_string_member(u, "url", url);
            g_free(url);
            json_object_set_object_member(p, "image_url", u);
            json_array_add_object_element(parts, p);
        }
        g_ptr_array_unref(images);
        if (json_array_get_length(parts)) {
            JsonObject *o = json_object_new();
            json_object_set_string_member(o, "role", "user");
            json_object_set_array_member(o, "content", parts);
            json_array_add_object_element(out, o);
        } else json_array_unref(parts);
    }
    return out;
}

static JsonArray *function_tools(JsonArray *tools, gboolean responses) {
    JsonArray *out = json_array_new();
    for (guint i = 0; tools && i < json_array_get_length(tools); i++) {
        JsonObject *d = json_array_get_object_element(tools, i);
        JsonObject *f = json_object_new();
        json_object_set_string_member(f, "name", aj_str(d, "name"));
        json_object_set_string_member(f, "description", aj_str(d, "description") ? aj_str(d, "description") : "");
        JsonObject *schema = aj_obj(d, "input_schema");
        json_object_set_object_member(f, "parameters", schema ? aj_object_copy(schema) : json_object_new());
        if (responses) {
            json_object_set_string_member(f, "type", "function");
            json_array_add_object_element(out, f);
        } else {
            JsonObject *t = json_object_new();
            json_object_set_string_member(t, "type", "function");
            json_object_set_object_member(t, "function", f);
            json_array_add_object_element(out, t);
        }
    }
    return out;
}

static void chat_turn(Turn *t, const char *model, const char *system, JsonArray *messages, JsonArray *tools) {
    char *key = provider_secret(t->provider->id);
    JsonObject *body = json_object_new();
    json_object_set_string_member(body, "model", model);
    json_object_set_boolean_member(body, "stream", TRUE);
    json_object_set_array_member(body, "messages", chat_messages(system, messages, t->provider->vision));
    if (tools && json_array_get_length(tools)) json_object_set_array_member(body, "tools", function_tools(tools, FALSE));
    if (t->provider->base_url && (strstr(t->provider->base_url, "api.openai.com") || strstr(t->provider->base_url, "openrouter"))) {
        JsonObject *opts = json_object_new();
        json_object_set_boolean_member(opts, "include_usage", TRUE);
        json_object_set_object_member(body, "stream_options", opts);
    }
    char *url = g_strdup_printf("%s/chat/completions", t->provider->base_url);
    char *auth = key && *key ? g_strdup_printf("Bearer %s", key) : NULL;
    const char *headers[] = {auth ? "Authorization" : NULL, auth, NULL, NULL};
    post_json(t, url, body, headers);
    g_free(url);
    if (auth) memset(auth, 0, strlen(auth));
    g_free(auth);
    if (key) memset(key, 0, strlen(key));
    g_free(key);
}

static JsonArray *responses_input(JsonArray *messages) {
    JsonArray *out = json_array_new();
    for (guint i = 0; i < json_array_get_length(messages); i++) {
        JsonObject *m = json_array_get_object_element(messages, i);
        const char *role = aj_str(m, "role");
        JsonNode *content = json_object_get_member(m, "content");
        gboolean assistant = g_strcmp0(role, "assistant") == 0;
        JsonArray *parts = json_array_new();
        GPtrArray *images = g_ptr_array_new_with_free_func((GDestroyNotify)json_object_unref);
        JsonArray *blocks = NULL;
        if (content && JSON_NODE_HOLDS_VALUE(content)) {
            JsonObject *p = json_object_new();
            json_object_set_string_member(p, "type", assistant ? "output_text" : "input_text");
            json_object_set_string_member(p, "text", json_node_get_string(content));
            json_array_add_object_element(parts, p);
        } else if (content && JSON_NODE_HOLDS_ARRAY(content)) blocks = json_node_get_array(content);
        for (guint j = 0; blocks && j < json_array_get_length(blocks); j++) {
            JsonObject *b = json_array_get_object_element(blocks, j);
            const char *type = aj_str(b, "type");
            if (g_strcmp0(type, "text") == 0) {
                JsonObject *p = json_object_new();
                json_object_set_string_member(p, "type", assistant ? "output_text" : "input_text");
                json_object_set_string_member(p, "text", aj_str(b, "text") ? aj_str(b, "text") : "");
                json_array_add_object_element(parts, p);
            } else if (g_strcmp0(type, "image") == 0 && !assistant) {
                g_ptr_array_add(images, json_object_ref(b));
            } else if (g_strcmp0(type, "tool_use") == 0) {
                JsonObject *call = json_object_new();
                json_object_set_string_member(call, "type", "function_call");
                json_object_set_string_member(call, "call_id", aj_str(b, "id"));
                json_object_set_string_member(call, "name", aj_str(b, "name"));
                JsonObject *input = aj_obj(b, "input");
                char *args = input ? aj_object_to_string(input) : g_strdup("{}");
                json_object_set_string_member(call, "arguments", args);
                g_free(args);
                json_array_add_object_element(out, call);
            } else if (g_strcmp0(type, "tool_result") == 0) {
                char *text = result_text(b, images);
                JsonObject *o = json_object_new();
                json_object_set_string_member(o, "type", "function_call_output");
                json_object_set_string_member(o, "call_id", aj_str(b, "tool_use_id"));
                json_object_set_string_member(o, "output", text);
                json_array_add_object_element(out, o);
                g_free(text);
            }
        }
        for (guint j = 0; j < images->len; j++) {
            JsonObject *p = json_object_new();
            json_object_set_string_member(p, "type", "input_image");
            char *url = data_url(images->pdata[j]);
            json_object_set_string_member(p, "image_url", url);
            g_free(url);
            json_array_add_object_element(parts, p);
        }
        g_ptr_array_unref(images);
        if (json_array_get_length(parts)) {
            JsonObject *o = json_object_new();
            json_object_set_string_member(o, "role", assistant ? "assistant" : "user");
            json_object_set_array_member(o, "content", parts);
            json_array_add_object_element(out, o);
        } else json_array_unref(parts);
    }
    return out;
}

typedef struct {
    Turn *turn;
    char *model, *system;
    JsonArray *messages, *tools;
} ResponsesJob;

static void responses_token(const char *token, const char *error, gpointer data) {
    ResponsesJob *job = data;
    Turn *t = job->turn;
    if (!token) {
        set_error(t, "%s", error ? error : "Sign in with ChatGPT again in Settings > Agent.");
        turn_finish(t);
    } else {
        JsonObject *body = json_object_new();
        json_object_set_string_member(body, "model", job->model);
        if (job->system && *job->system) json_object_set_string_member(body, "instructions", job->system);
        json_object_set_array_member(body, "input", responses_input(job->messages));
        if (job->tools && json_array_get_length(job->tools))
            json_object_set_array_member(body, "tools", function_tools(job->tools, TRUE));
        /* Required on every request that uses the ChatGPT plan. */
        json_object_set_boolean_member(body, "store", FALSE);
        json_object_set_boolean_member(body, "stream", TRUE);
        JsonObject *reasoning = json_object_new();
        json_object_set_string_member(reasoning, "summary", "auto");
        json_object_set_object_member(body, "reasoning", reasoning);
        char *auth = g_strdup_printf("Bearer %s", token);
        const char *headers[] = {"Authorization", auth, NULL, NULL};
        post_json(t, "https://api.openai.com/v1/responses", body, headers);
        memset(auth, 0, strlen(auth));
        g_free(auth);
    }
    g_free(job->model);
    g_free(job->system);
    json_array_unref(job->messages);
    if (job->tools) json_array_unref(job->tools);
    g_free(job);
}

/* ---------------------------------------------------------------- the person's own Claude Code */

typedef struct {
    Turn *turn;
    GSubprocess *proc;
    GDataInputStream *out;
    GString *err;
    GString *answer;
    char *session;
} CliJob;

static void cli_read(CliJob *job);

static void cli_tool_note(CliJob *job, JsonObject *block, gboolean result) {
    JsonObject *n = json_object_new();
    json_object_set_string_member(n, "type", result ? "cli_tool_result" : "cli_tool_use");
    if (result) {
        json_object_set_string_member(n, "tool_use_id", aj_str(block, "tool_use_id") ? aj_str(block, "tool_use_id") : "");
        GPtrArray *none_images = NULL;
        char *text = result_text(block, none_images);
        if (strlen(text) > 4000) {
            /* Cut at a character boundary so the note stays valid UTF-8. */
            const char *end = g_utf8_find_prev_char(text, text + 4001);
            if (end) *(char *)end = 0;
        }
        json_object_set_string_member(n, "text", text);
        json_object_set_boolean_member(n, "is_error", aj_bool(block, "is_error", FALSE));
        g_free(text);
    } else {
        json_object_set_string_member(n, "id", aj_str(block, "id") ? aj_str(block, "id") : "");
        json_object_set_string_member(n, "name", aj_str(block, "name") ? aj_str(block, "name") : "");
        JsonObject *input = aj_obj(block, "input");
        if (input) json_object_set_object_member(n, "input", aj_object_copy(input));
        if (job->turn->cb->tool_started) job->turn->cb->tool_started(job->turn->run, aj_str(n, "id"), aj_str(n, "name"));
    }
    json_array_add_object_element(job->turn->content, n);
}

static void cli_event(CliJob *job, JsonObject *o) {
    Turn *t = job->turn;
    const char *type = aj_str(o, "type");
    if (g_strcmp0(type, "system") == 0 && aj_str(o, "session_id")) {
        g_free(job->session);
        job->session = g_strdup(aj_str(o, "session_id"));
    } else if (g_strcmp0(type, "stream_event") == 0) {
        JsonObject *e = aj_obj(o, "event");
        JsonObject *delta = aj_obj(e, "delta");
        if (g_strcmp0(aj_str(e, "type"), "content_block_delta") == 0) {
            if (g_strcmp0(aj_str(delta, "type"), "text_delta") == 0 && aj_str(delta, "text")) {
                g_string_append(job->answer, aj_str(delta, "text"));
                if (t->cb->text) t->cb->text(t->run, aj_str(delta, "text"));
            } else if (g_strcmp0(aj_str(delta, "type"), "thinking_delta") == 0 && aj_str(delta, "thinking")) {
                if (t->cb->thinking) t->cb->thinking(t->run, aj_str(delta, "thinking"));
            }
        }
    } else if (g_strcmp0(type, "assistant") == 0 || g_strcmp0(type, "user") == 0) {
        JsonArray *blocks = aj_arr(aj_obj(o, "message"), "content");
        for (guint i = 0; blocks && i < json_array_get_length(blocks); i++) {
            JsonObject *b = json_array_get_object_element(blocks, i);
            if (g_strcmp0(aj_str(b, "type"), "tool_use") == 0) {
                /* Text said before a tool call ends one paragraph of the answer. */
                if (job->answer->len) {
                    JsonObject *tb = json_object_new();
                    json_object_set_string_member(tb, "type", "text");
                    json_object_set_string_member(tb, "text", job->answer->str);
                    json_array_add_object_element(t->content, tb);
                    g_string_truncate(job->answer, 0);
                    if (t->cb->text) t->cb->text(t->run, "\n\n");
                }
                cli_tool_note(job, b, FALSE);
            } else if (g_strcmp0(aj_str(b, "type"), "tool_result") == 0) cli_tool_note(job, b, TRUE);
        }
    } else if (g_strcmp0(type, "result") == 0) {
        if (aj_str(o, "session_id")) {
            g_free(job->session);
            job->session = g_strdup(aj_str(o, "session_id"));
        }
        JsonObject *usage = aj_obj(o, "usage");
        t->input_tokens += aj_int(usage, "input_tokens", 0);
        t->output_tokens += aj_int(usage, "output_tokens", 0);
        if (aj_bool(o, "is_error", FALSE))
            set_error(t, "%s", aj_str(o, "result") ? aj_str(o, "result") : "Claude Code reported an error.");
        else if (!job->answer->len && aj_str(o, "result") && !json_array_get_length(t->content))
            g_string_append(job->answer, aj_str(o, "result"));
        t->done = TRUE;
    }
}

static void cli_finish(CliJob *job) {
    Turn *t = job->turn;
    if (job->answer->len) {
        JsonObject *b = json_object_new();
        json_object_set_string_member(b, "type", "text");
        json_object_set_string_member(b, "text", job->answer->str);
        json_array_add_object_element(t->content, b);
    }
    if (job->session && t->run->conv && !t->run->parent) {
        g_free(t->run->conv->cli_session);
        t->run->conv->cli_session = g_strdup(job->session);
    }
    if (!t->done && !t->error && !g_cancellable_is_cancelled(t->cancel))
        set_error(t, "Claude Code stopped: %s", job->err->len ? job->err->str : "no answer");
    g_free(t->stop);
    t->stop = g_strdup("end_turn");
    g_clear_object(&job->proc);
    g_clear_object(&job->out);
    g_string_free(job->err, TRUE);
    g_string_free(job->answer, TRUE);
    g_free(job->session);
    g_free(job);
    turn_finish(t);
}

static void cli_line(GObject *source, GAsyncResult *result, gpointer data) {
    CliJob *job = data;
    GError *error = NULL;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(source), result, NULL, &error);
    if (!line) {
        if (error) g_error_free(error);
        if (g_cancellable_is_cancelled(job->turn->cancel)) g_subprocess_force_exit(job->proc);
        cli_finish(job);
        return;
    }
    JsonNode *node = *line == '{' ? aj_parse(line, -1, NULL) : NULL;
    if (node && JSON_NODE_HOLDS_OBJECT(node)) cli_event(job, json_node_get_object(node));
    else if (*line) {
        if (job->err->len < 2000) g_string_append_printf(job->err, "%s\n", line);
    }
    if (node) json_node_unref(node);
    g_free(line);
    cli_read(job);
}

static void cli_read(CliJob *job) {
    g_data_input_stream_read_line_async(job->out, G_PRIORITY_DEFAULT, job->turn->cancel, cli_line, job);
}

/* The newest user text, which is what Claude Code receives; it keeps the rest in its own session. */
static char *last_user_text(JsonArray *messages) {
    for (guint i = json_array_get_length(messages); i > 0; i--) {
        JsonObject *m = json_array_get_object_element(messages, i - 1);
        if (g_strcmp0(aj_str(m, "role"), "user") != 0) continue;
        JsonNode *content = json_object_get_member(m, "content");
        if (content && JSON_NODE_HOLDS_VALUE(content)) return g_strdup(json_node_get_string(content));
        GString *s = g_string_new(NULL);
        JsonArray *blocks = content && JSON_NODE_HOLDS_ARRAY(content) ? json_node_get_array(content) : NULL;
        for (guint j = 0; blocks && j < json_array_get_length(blocks); j++) {
            JsonObject *b = json_array_get_object_element(blocks, j);
            if (g_strcmp0(aj_str(b, "type"), "text") == 0) g_string_append(s, aj_str(b, "text"));
        }
        if (s->len) return g_string_free(s, FALSE);
        g_string_free(s, TRUE);
    }
    return g_strdup("");
}

char *mcp_config_for_run(AgentRun *run); /* mcp.c */

static void cli_turn(Turn *t, const char *model, const char *system, JsonArray *messages) {
    char *claude = g_find_program_in_path("claude");
    if (!claude) {
        set_error(t, "Claude Code is not installed (the claude command was not found).");
        turn_finish(t);
        return;
    }
    GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(argv, claude);
    const char *fixed[] = {"-p", "--output-format", "stream-json", "--verbose", "--include-partial-messages",
                           "--input-format", "text", "--tools", "", "--strict-mcp-config",
                           "--allowedTools", "mcp__stillo", "--permission-mode", "dontAsk", NULL};
    for (const char **a = fixed; *a; a++) g_ptr_array_add(argv, g_strdup(*a));
    if (model && *model) {
        g_ptr_array_add(argv, g_strdup("--model"));
        g_ptr_array_add(argv, g_strdup(model));
    }
    if (system && *system) {
        g_ptr_array_add(argv, g_strdup("--append-system-prompt"));
        g_ptr_array_add(argv, g_strdup(system));
    }
    char *mcp = mcp_config_for_run(t->run);
    if (mcp) {
        g_ptr_array_add(argv, g_strdup("--mcp-config"));
        g_ptr_array_add(argv, mcp);
    }
    const char *session = t->run->conv && !t->run->parent ? t->run->conv->cli_session : NULL;
    if (session) {
        g_ptr_array_add(argv, g_strdup("--resume"));
        g_ptr_array_add(argv, g_strdup(session));
    }
    g_ptr_array_add(argv, NULL);
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDERR_MERGE);
    Project *project = t->run->conv ? store_project(t->run->conv->project) : NULL;
    g_subprocess_launcher_set_cwd(launcher, project && project->folder ? project->folder : g_get_home_dir());
    GError *error = NULL;
    GSubprocess *proc = g_subprocess_launcher_spawnv(launcher, (const char *const *)argv->pdata, &error);
    g_object_unref(launcher);
    g_ptr_array_unref(argv);
    if (!proc) {
        set_error(t, "Could not start Claude Code: %s", error->message);
        g_error_free(error);
        turn_finish(t);
        return;
    }
    char *prompt = last_user_text(messages);
    GOutputStream *in = g_subprocess_get_stdin_pipe(proc);
    g_output_stream_write_all(in, prompt, strlen(prompt), NULL, NULL, NULL);
    g_output_stream_close(in, NULL, NULL);
    g_free(prompt);
    CliJob *job = g_new0(CliJob, 1);
    job->turn = t;
    job->proc = proc;
    job->out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
    job->err = g_string_new(NULL);
    job->answer = g_string_new(NULL);
    g_signal_connect_swapped(t->cancel, "cancelled", G_CALLBACK(g_subprocess_force_exit), proc);
    cli_read(job);
}

/* ---------------------------------------------------------------- entry points */

void provider_stream_turn(Provider *p, const char *model, const char *system, JsonArray *messages, JsonArray *tools,
                          GCancellable *cancel, AgentRun *run, const TurnCallbacks *cb) {
    Turn *t = turn_new(p, run, cb, cancel);
    if (p->daily_token_limit > 0 && usage_today(p->id) >= p->daily_token_limit) {
        set_error(t, "%s reached today's limit of %" G_GINT64_FORMAT " tokens (Settings > Agent).", p->name,
                  p->daily_token_limit);
        turn_finish(t);
        return;
    }
    switch (p->kind) {
    case PROVIDER_ANTHROPIC: anthropic_turn(t, model, system, messages, tools); break;
    case PROVIDER_OPENAI_CHAT: chat_turn(t, model, system, messages, tools); break;
    case PROVIDER_CLAUDE_CLI: cli_turn(t, model, system, messages); break;
    case PROVIDER_CHATGPT: {
        ResponsesJob *job = g_new0(ResponsesJob, 1);
        job->turn = t;
        job->model = g_strdup(model);
        job->system = g_strdup(system);
        job->messages = json_array_ref(messages);
        job->tools = tools ? json_array_ref(tools) : NULL;
        chatgpt_access_token(t->cancel, responses_token, job);
        break;
    }
    }
}

/* ---------------------------------------------------------------- model lists */

typedef struct {
    Provider *p;
    void (*done)(Provider *, char **, const char *, gpointer);
    gpointer data;
    char *token;
} ModelsJob;

static gint model_cmp(gconstpointer a, gconstpointer b) {
    return g_strcmp0(*(char *const *)a, *(char *const *)b);
}

static void models_got(GObject *source, GAsyncResult *result, gpointer data) {
    ModelsJob *job = data;
    GError *error = NULL;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    char **models = NULL;
    char *message = NULL;
    if (!bytes) {
        message = g_strdup(error->message);
        g_error_free(error);
    } else {
        gsize size;
        const char *text = g_bytes_get_data(bytes, &size);
        JsonNode *root = aj_parse(text, (gssize)size, NULL);
        JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
        JsonArray *list = aj_arr(o, "data") ? aj_arr(o, "data") : aj_arr(o, "models");
        if (!list) {
            JsonObject *e = aj_obj(o, "error");
            message = g_strdup(e && aj_str(e, "message") ? aj_str(e, "message") : "No model list came back.");
        } else {
            GPtrArray *names = g_ptr_array_new();
            for (guint i = 0; i < json_array_get_length(list); i++) {
                JsonObject *m = json_array_get_object_element(list, i);
                /* ChatGPT plans list models with a visibility. */
                if (aj_str(m, "visibility") && g_strcmp0(aj_str(m, "visibility"), "list") != 0) continue;
                const char *id = aj_str(m, "id") ? aj_str(m, "id") : aj_str(m, "slug");
                if (!id) continue;
                /* Leave out models that can't chat (embeddings, speech, images). */
                if (strstr(id, "embed") || strstr(id, "whisper") || strstr(id, "tts") || strstr(id, "dall-e") ||
                    strstr(id, "moderation") || strstr(id, "image") || strstr(id, "transcribe"))
                    continue;
                g_ptr_array_add(names, g_strdup(id));
            }
            g_ptr_array_sort(names, model_cmp);
            g_ptr_array_add(names, NULL);
            models = (char **)g_ptr_array_free(names, FALSE);
        }
        if (root) json_node_unref(root);
        g_bytes_unref(bytes);
    }
    if (models && models[0]) {
        g_strfreev(job->p->models);
        job->p->models = g_strdupv(models);
        if (!job->p->model || !*job->p->model || !g_strv_contains((const char *const *)models, job->p->model)) {
            g_free(job->p->model);
            job->p->model = g_strdup(models[0]);
        }
        providers_save();
    }
    job->done(job->p, models, message, job->data);
    g_strfreev(models);
    g_free(message);
    g_free(job->token);
    g_free(job);
}

static void models_request(ModelsJob *job, const char *auth_header, const char *auth_value) {
    Provider *p = job->p;
    char *url = p->kind == PROVIDER_ANTHROPIC
                    ? g_strdup_printf("%s/v1/models?limit=100", p->base_url && *p->base_url ? p->base_url : "https://api.anthropic.com")
                    : g_strdup_printf("%s/models", p->base_url);
    SoupMessage *msg = soup_message_new("GET", url);
    g_free(url);
    if (!msg) {
        job->done(p, NULL, "The address is not valid.", job->data);
        g_free(job);
        return;
    }
    SoupMessageHeaders *h = soup_message_get_request_headers(msg);
    if (auth_header && auth_value) soup_message_headers_replace(h, auth_header, auth_value);
    if (p->kind == PROVIDER_ANTHROPIC) soup_message_headers_replace(h, "anthropic-version", "2026-10-21");
    soup_session_send_and_read_async(agent_http(), msg, G_PRIORITY_DEFAULT, NULL, models_got, job);
    g_object_unref(msg);
}

static void models_token(const char *token, const char *error, gpointer data) {
    ModelsJob *job = data;
    if (!token) {
        job->done(job->p, NULL, error, job->data);
        g_free(job);
        return;
    }
    char *auth = g_strdup_printf("Bearer %s", token);
    models_request(job, "Authorization", auth);
    g_free(auth);
}

void provider_fetch_models(Provider *p, void (*done)(Provider *, char **, const char *, gpointer), gpointer data) {
    ModelsJob *job = g_new0(ModelsJob, 1);
    job->p = p;
    job->done = done;
    job->data = data;
    if (p->kind == PROVIDER_CLAUDE_CLI) {
        done(p, p->models, NULL, data);
        g_free(job);
        return;
    }
    if (p->kind == PROVIDER_CHATGPT) {
        chatgpt_access_token(NULL, models_token, job);
        return;
    }
    char *key = provider_secret(p->id);
    if (p->kind == PROVIDER_ANTHROPIC) models_request(job, key ? "x-api-key" : NULL, key);
    else {
        char *auth = key && *key ? g_strdup_printf("Bearer %s", key) : NULL;
        models_request(job, auth ? "Authorization" : NULL, auth);
        g_free(auth);
    }
    g_free(key);
}
