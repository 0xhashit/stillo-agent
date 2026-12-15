/* Quick answers and the "while you were away" list.
 *
 * A quick answer is one model turn about a piece of text (the selection, or text the right-click Translate
 * item sent): Explain, Rewrite, Translate or Summarize. It streams into the compact bar and is not saved
 * unless the person keeps it as a chat. */
#include "agent.h"
#include <string.h>

/* ---------------------------------------------------------------- languages */

static const struct {
    const char *code, *name;
} languages[] = {
    {"ar", "Arabic"}, {"bg", "Bulgarian"}, {"ca", "Catalan"}, {"cs", "Czech"}, {"da", "Danish"}, {"de", "German"},
    {"el", "Greek"}, {"en", "English"}, {"es", "Spanish"}, {"et", "Estonian"}, {"fa", "Persian"}, {"fi", "Finnish"},
    {"fr", "French"}, {"he", "Hebrew"}, {"hi", "Hindi"}, {"hr", "Croatian"}, {"hu", "Hungarian"}, {"id", "Indonesian"},
    {"it", "Italian"}, {"ja", "Japanese"}, {"ko", "Korean"}, {"lt", "Lithuanian"}, {"lv", "Latvian"},
    {"nb", "Norwegian"}, {"nl", "Dutch"}, {"pl", "Polish"}, {"pt", "Portuguese"}, {"ro", "Romanian"},
    {"ru", "Russian"}, {"sk", "Slovak"}, {"sl", "Slovenian"}, {"sr", "Serbian"}, {"sv", "Swedish"}, {"th", "Thai"},
    {"tr", "Turkish"}, {"uk", "Ukrainian"}, {"vi", "Vietnamese"}, {"zh", "Chinese"},
};

char *translate_language(void) {
    GSettings *s = agent_settings();
    char *chosen = s ? g_settings_get_string(s, "translate-language") : g_strdup("");
    if (*chosen) return chosen;
    g_free(chosen);
    const char *const *names = g_get_language_names();
    for (int i = 0; names[i]; i++) {
        if (strlen(names[i]) < 2 || g_str_equal(names[i], "C") || g_str_has_prefix(names[i], "C.")) continue;
        for (size_t k = 0; k < G_N_ELEMENTS(languages); k++)
            if (strncmp(names[i], languages[k].code, 2) == 0) return g_strdup(languages[k].name);
    }
    return g_strdup("English");
}

/* ---------------------------------------------------------------- quick answers */

static struct {
    AgentRun run;
    char *action, *text, *prompt;
    GString *answer;
    gboolean busy;
} quick;

static char *instructions(const char *action) {
    if (g_strcmp0(action, "translate") == 0) {
        char *to = translate_language();
        GSettings *s = agent_settings();
        char *fallback = s ? g_settings_get_string(s, "translate-fallback") : g_strdup("English");
        if (!*fallback || g_ascii_strcasecmp(fallback, to) == 0) {
            g_free(fallback);
            fallback = g_strdup(g_ascii_strcasecmp(to, "English") == 0 ? "German" : "English");
        }
        char *s2 = g_strdup_printf("Translate the person's text into %s. If it is already in %s, translate it into %s "
                                   "instead. Reply with only the translation and keep the formatting: no notes, no "
                                   "quotes around it.", to, to, fallback);
        g_free(to);
        g_free(fallback);
        return s2;
    }
    if (g_strcmp0(action, "rewrite") == 0)
        return g_strdup("Rewrite the person's text so it reads clearly and naturally. Keep its meaning, tone and "
                        "language. Reply with only the rewritten text.");
    if (g_strcmp0(action, "summarize") == 0)
        return g_strdup("Summarize the person's text in a few short bullet points, in the text's own language.");
    return g_strdup("Explain the person's text clearly and briefly: what it says and anything that needs context. "
                    "Answer in the language of the text.");
}

/* The question as it reads in a chat, when the quick answer is kept. */
static char *chat_question(const char *action, const char *text) {
    const char *verb = g_strcmp0(action, "translate") == 0 ? "Translate this:" :
                       g_strcmp0(action, "rewrite") == 0   ? "Rewrite this:" :
                       g_strcmp0(action, "summarize") == 0 ? "Summarize this:" : "Explain this:";
    return g_strdup_printf("%s\n\n%s", verb, text);
}

static void q_text(AgentRun *run, const char *delta) {
    if (run != &quick.run || !quick.busy) return;
    g_string_append(quick.answer, delta);
    ui_event("quick_delta", "text", delta, NULL);
}

static void q_thinking(AgentRun *run, const char *delta) {
    (void)run;
    (void)delta;
}

static void q_tool(AgentRun *run, const char *id, const char *name) {
    (void)run;
    (void)id;
    (void)name;
}

static void q_finished(AgentRun *run, JsonArray *content, const char *stop, const char *error) {
    (void)stop;
    if (run != &quick.run) return;
    if (!quick.answer->len && content) {
        for (guint i = 0; i < json_array_get_length(content); i++) {
            JsonObject *b = json_array_get_object_element(content, i);
            if (g_strcmp0(aj_str(b, "type"), "text") == 0 && aj_str(b, "text")) g_string_append(quick.answer, aj_str(b, "text"));
        }
    }
    quick.busy = FALSE;
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "quick_done");
    json_object_set_string_member(e, "text", quick.answer->str);
    if (error && !g_cancellable_is_cancelled(quick.run.cancel)) json_object_set_string_member(e, "error", error);
    ui_send(e);
}

static const TurnCallbacks quick_callbacks = {q_text, q_thinking, q_tool, q_finished};

void quick_stop(void) {
    if (quick.busy && quick.run.cancel) g_cancellable_cancel(quick.run.cancel);
    quick.busy = FALSE;
}

void quick_start(const char *action, const char *text) {
    if (!text || !*text) return;
    quick_stop();
    g_free(quick.action);
    g_free(quick.text);
    g_free(quick.prompt);
    quick.action = g_strdup(action);
    quick.text = g_strdup(text);
    quick.prompt = instructions(action);
    if (!quick.answer) quick.answer = g_string_new(NULL);
    g_string_truncate(quick.answer, 0);
    g_clear_object(&quick.run.cancel);
    quick.run.cancel = g_cancellable_new();
    g_free(quick.run.id);
    quick.run.id = g_strdup("quick");
    Provider *p = provider_current();
    char *why = NULL;
    if (!p || !provider_ready(p, &why)) {
        JsonObject *e = json_object_new();
        json_object_set_string_member(e, "type", "quick_done");
        json_object_set_string_member(e, "text", "");
        json_object_set_string_member(e, "error", why ? why : "Connect a model in Settings > Agent first.");
        ui_send(e);
        g_free(why);
        return;
    }
    JsonArray *messages = json_array_new();
    JsonObject *m = json_object_new();
    json_object_set_string_member(m, "role", "user");
    JsonArray *content = json_array_new();
    JsonObject *b = json_object_new();
    json_object_set_string_member(b, "type", "text");
    json_object_set_string_member(b, "text", text);
    json_array_add_object_element(content, b);
    json_object_set_array_member(m, "content", content);
    json_array_add_object_element(messages, m);
    JsonArray *tools = json_array_new();
    quick.busy = TRUE;
    ui_event("quick_started", "action", action, NULL);
    provider_stream_turn(p, p->model, quick.prompt, messages, tools, quick.run.cancel, &quick.run, &quick_callbacks);
    json_array_unref(tools);
    json_array_unref(messages);
}

void quick_to_chat(void) {
    if (!quick.text || quick.busy) return;
    Conversation *c = store_new_conversation(NULL);
    char *question = chat_question(quick.action, quick.text);
    JsonObject *u = json_object_new();
    json_object_set_string_member(u, "role", "user");
    JsonArray *uc = json_array_new();
    JsonObject *ut = json_object_new();
    json_object_set_string_member(ut, "type", "text");
    json_object_set_string_member(ut, "text", question);
    json_array_add_object_element(uc, ut);
    json_object_set_array_member(u, "content", uc);
    json_array_add_object_element(c->messages, u);
    JsonObject *a = json_object_new();
    json_object_set_string_member(a, "role", "assistant");
    JsonArray *ac = json_array_new();
    JsonObject *at = json_object_new();
    json_object_set_string_member(at, "type", "text");
    json_object_set_string_member(at, "text", quick.answer->str);
    json_array_add_object_element(ac, at);
    json_object_set_array_member(a, "content", ac);
    json_array_add_object_element(c->messages, a);
    char *line = g_strndup(question, strcspn(question, "\n"));
    char *snippet = g_strndup(quick.text, MIN(strcspn(quick.text, "\n"), 40));
    g_free(c->title);
    c->title = g_strdup_printf("%s %s", line, snippet);
    Provider *p = provider_current();
    if (p) {
        c->provider = g_strdup(p->id);
        c->model = g_strdup(p->model);
    }
    store_save_conversation(c);
    ui_refresh_index();
    ui_conversation_changed(c);
    g_free(line);
    g_free(snippet);
    g_free(question);
}

/* ---------------------------------------------------------------- while you were away */

static JsonArray *away;

static char *last_answer(Conversation *c) {
    for (guint i = json_array_get_length(c->messages); i > 0; i--) {
        JsonObject *m = json_array_get_object_element(c->messages, i - 1);
        if (g_strcmp0(aj_str(m, "role"), "assistant") != 0) continue;
        JsonArray *content = aj_arr(m, "content");
        GString *s = g_string_new(NULL);
        for (guint k = 0; content && k < json_array_get_length(content); k++) {
            JsonObject *b = json_array_get_object_element(content, k);
            if (g_strcmp0(aj_str(b, "type"), "text") == 0 && aj_str(b, "text")) g_string_append(s, aj_str(b, "text"));
        }
        if (s->len) return g_string_free(s, FALSE);
        g_string_free(s, TRUE);
    }
    return NULL;
}

void away_add(Conversation *c, const char *error) {
    if (!c) return;
    if (!away) away = json_array_new();
    for (guint i = json_array_get_length(away); i > 0; i--)
        if (g_strcmp0(aj_str(json_array_get_object_element(away, i - 1), "conv"), c->id) == 0)
            json_array_remove_element(away, i - 1);
    JsonObject *o = json_object_new();
    json_object_set_string_member(o, "conv", c->id);
    json_object_set_string_member(o, "title", c->title ? c->title : "Chat");
    if (error) json_object_set_string_member(o, "error", error);
    char *answer = last_answer(c);
    if (answer && !error) json_object_set_string_member(o, "answer", answer);
    g_free(answer);
    int helpers = c->subagents ? (int)json_object_get_size(c->subagents) : 0;
    json_object_set_int_member(o, "helpers", helpers);
    json_object_set_int_member(o, "at", g_get_real_time() / 1000);
    json_array_add_object_element(away, o);
}

JsonNode *away_json(void) {
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_take_array(n, away ? json_array_ref(away) : json_array_new());
    return n;
}

void away_clear(void) {
    g_clear_pointer(&away, json_array_unref);
}

/* ---------------------------------------------------------------- answers for other apps */

/* One model turn for another app, such as Stillo Notes summarizing a note. The answer goes back to the caller
 * instead of the overlay, and several requests can run at once. */
typedef struct {
    AgentRun run; /* first, so the callbacks' AgentRun is the request */
    GString *answer;
    char *system;
    void (*done)(const char *text, const char *error, gpointer data);
    gpointer data;
} Completion;

static void c_text(AgentRun *run, const char *delta) {
    g_string_append(((Completion *)run)->answer, delta);
}

static void c_finished(AgentRun *run, JsonArray *content, const char *stop, const char *error) {
    (void)stop;
    Completion *c = (Completion *)run;
    if (!c->answer->len && content) {
        for (guint i = 0; i < json_array_get_length(content); i++) {
            JsonObject *b = json_array_get_object_element(content, i);
            if (g_strcmp0(aj_str(b, "type"), "text") == 0 && aj_str(b, "text")) g_string_append(c->answer, aj_str(b, "text"));
        }
    }
    c->done(c->answer->str, error, c->data);
    g_string_free(c->answer, TRUE);
    g_clear_object(&c->run.cancel);
    g_free(c->run.id);
    g_free(c->system);
    g_free(c);
}

static const TurnCallbacks completion_callbacks = {c_text, q_thinking, q_tool, c_finished};

void quick_complete(const char *system, const char *text, void (*done)(const char *, const char *, gpointer),
                    gpointer data) {
    Provider *p = provider_current();
    char *why = NULL;
    if (!text || !*text) {
        done("", "There is no text to work on.", data);
        return;
    }
    if (!p || !provider_ready(p, &why)) {
        done("", why ? why : "Connect a model in Settings > Agent first.", data);
        g_free(why);
        return;
    }
    Completion *c = g_new0(Completion, 1);
    c->answer = g_string_new(NULL);
    c->system = g_strdup(system && *system ? system : "Answer briefly.");
    c->done = done;
    c->data = data;
    c->run.id = g_strdup("complete");
    c->run.cancel = g_cancellable_new();
    JsonArray *messages = json_array_new();
    JsonObject *m = json_object_new();
    json_object_set_string_member(m, "role", "user");
    JsonArray *content = json_array_new();
    JsonObject *b = json_object_new();
    json_object_set_string_member(b, "type", "text");
    json_object_set_string_member(b, "text", text);
    json_array_add_object_element(content, b);
    json_object_set_array_member(m, "content", content);
    json_array_add_object_element(messages, m);
    JsonArray *tools = json_array_new();
    provider_stream_turn(p, p->model, c->system, messages, tools, c->run.cancel, &c->run, &completion_callbacks);
    json_array_unref(tools);
    json_array_unref(messages);
}
