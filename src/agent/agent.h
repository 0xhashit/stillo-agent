/* stillo-agent: an AI agent overlay for the Stillo desktop (the optional stillo-agent package).
 *
 * The overlay is a GTK window holding a WebKit view (ui/), which draws the chat. This process keeps the
 * conversations, talks to the model providers, runs tools and asks before anything that needs approval. */
#ifndef STILLO_AGENT_H
#define STILLO_AGENT_H
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#define AGENT_APP_ID "org.stillo.Agent"
#define AGENT_SCHEMA "org.stillo.agent"

/* ---- JSON helpers (json.c) ---- */
JsonNode *aj_parse(const char *text, gssize length, GError **error);
char *aj_to_string(JsonNode *node, gboolean pretty);
char *aj_object_to_string(JsonObject *object);
const char *aj_str(JsonObject *o, const char *member); /* NULL when missing or not a string */
gint64 aj_int(JsonObject *o, const char *member, gint64 fallback);
gboolean aj_bool(JsonObject *o, const char *member, gboolean fallback);
JsonObject *aj_obj(JsonObject *o, const char *member);
JsonArray *aj_arr(JsonObject *o, const char *member);
JsonObject *aj_object_copy(JsonObject *o);
JsonArray *aj_array_copy(JsonArray *a);
char *aj_random_id(const char *prefix);

/* ---- Paths and settings (store.c) ---- */
char *agent_data_dir(void);   /* ~/.local/share/stillo/agent, created */
char *agent_config_dir(void); /* ~/.config/stillo/agent, created */
char *agent_state_dir(void);  /* ~/.local/state/stillo/agent, created */
GSettings *agent_settings(void);
gboolean agent_write_private(const char *path, const char *contents, GError **error); /* atomic, 0600 */

/* ---- Providers (providers.c) ---- */
typedef enum {
    PROVIDER_ANTHROPIC,    /* Messages API with an API key */
    PROVIDER_OPENAI_CHAT,  /* OpenAI-compatible Chat Completions: OpenAI keys, Venice, SubQ, OpenRouter, Ollama */
    PROVIDER_CHATGPT,      /* "Continue with ChatGPT" OAuth: Responses API on the person's ChatGPT plan */
    PROVIDER_CLAUDE_CLI,   /* the person's own installed Claude Code (claude -p), signed in by itself */
} ProviderKind;

typedef struct {
    char *id;          /* "anthropic", "openai", "venice", "custom-1", ... */
    char *name;        /* shown in the model picker */
    ProviderKind kind;
    char *base_url;    /* for API providers */
    char *model;       /* the chosen model */
    char **models;     /* models offered (from the models endpoint, or defaults) */
    gboolean enabled;
    gboolean vision;   /* accepts images */
    gint64 daily_token_limit; /* 0 = none */
} Provider;

void providers_load(void);
void providers_save(void);
GPtrArray *providers_all(void); /* Provider* */
Provider *provider_find(const char *id);
Provider *provider_current(void);
void provider_set_current(const char *id, const char *model);
/* Secrets live in the Secret Service (GNOME Keyring). The key is the provider id. */
char *provider_secret(const char *id);
gboolean provider_set_secret(const char *id, const char *secret, GError **error);
void provider_clear_secret(const char *id);
gboolean provider_ready(Provider *p, char **why); /* has what it needs to run */
JsonNode *providers_to_json(void);
void providers_apply_json(JsonObject *o); /* from Settings over D-Bus: add, edit, remove */
/* Tokens used today per provider (usage.json), for limits and the Settings page. */
void usage_add(const char *provider, gint64 input, gint64 output);
gint64 usage_today(const char *provider);

/* ---- A streamed model turn (providers.c) ---- */
typedef struct AgentRun AgentRun;
typedef struct {
    void (*text)(AgentRun *run, const char *delta);
    void (*thinking)(AgentRun *run, const char *delta);
    void (*tool_started)(AgentRun *run, const char *id, const char *name);
    /* content: the assistant message's blocks in the canonical (Messages API) form; stop: "end_turn",
     * "tool_use", "max_tokens", "refusal", ...; error is set when the turn failed. */
    void (*finished)(AgentRun *run, JsonArray *content, const char *stop, const char *error);
} TurnCallbacks;

/* Sends the conversation and streams the answer. tools is a JsonArray of {name, description, input_schema}. */
void provider_stream_turn(Provider *p, const char *model, const char *system, JsonArray *messages, JsonArray *tools,
                          GCancellable *cancel, AgentRun *run, const TurnCallbacks *cb);
/* Fetches the provider's model list; the callback gets a NULL-terminated array or an error. */
void provider_fetch_models(Provider *p, void (*done)(Provider *p, char **models, const char *error, gpointer data),
                           gpointer data);
SoupSession *agent_http(void);

/* ---- ChatGPT sign-in (oauth.c) ---- */
void chatgpt_sign_in(void (*done)(gboolean ok, const char *message, gpointer data), gpointer data);
void chatgpt_sign_out(void);
gboolean chatgpt_signed_in(char **email);
/* A valid access token, refreshed when near expiry. */
void chatgpt_access_token(GCancellable *cancel, void (*done)(const char *token, const char *error, gpointer data),
                          gpointer data);

/* ---- Conversations and projects (store.c) ---- */
typedef struct {
    char *id;
    char *title;
    char *project;   /* project id or NULL */
    char *provider;
    char *model;
    gint64 created, updated;
    JsonArray *messages;  /* canonical messages */
    JsonObject *subagents; /* tool_use id -> {title, messages, status} */
    char *cli_session;    /* the Claude Code session that continues this conversation */
} Conversation;

typedef struct {
    char *id;
    char *name;
    char *folder;       /* where commands run; NULL = home */
    char *instructions; /* added to the system prompt */
} Project;

void store_load(void);
GPtrArray *store_conversations(void); /* newest first */
Conversation *store_conversation(const char *id);
Conversation *store_new_conversation(const char *project);
void store_save_conversation(Conversation *c);
void store_delete_conversation(const char *id);
GPtrArray *store_projects(void);
Project *store_project(const char *id);
Project *store_save_project(const char *id, const char *name, const char *folder, const char *instructions);
void store_delete_project(const char *id);
JsonNode *store_index_json(void);           /* conversations (without messages) and projects */
JsonNode *store_conversation_json(Conversation *c);
GPtrArray *store_search(const char *query); /* Conversation* whose title or text matches */

/* ---- Agent runs (run.c) ---- */
struct AgentRun {
    char *id;
    Conversation *conv;
    JsonArray *messages;   /* the conversation's, or a sub-agent's own */
    AgentRun *parent;
    char *parent_tool;     /* the delegate tool call that started this sub-agent */
    char *title;           /* sub-agent title */
    char *system;
    GCancellable *cancel;
    int pending;           /* tool calls not finished yet */
    JsonArray *results;    /* tool_result blocks collected for the next user message */
    int children;          /* sub-agents still running */
    int turns;
    gboolean busy;
    GString *final_text;   /* a sub-agent's last answer */
};

void run_send(Conversation *c, const char *text, JsonArray *images);
void run_send_hinted(Conversation *c, const char *text, JsonArray *images, const char *hint);
void run_stop(Conversation *c);
gboolean run_rewind(Conversation *c, guint index, const char *text);
gboolean run_busy(Conversation *c);
void run_approval_answer(const char *approval_id, const char *decision, const char *pattern);
AgentRun *run_lookup(const char *run_id);
void run_delegate(AgentRun *run, const char *tool_id, JsonObject *input);

/* ---- Tools (tools.c) ---- */
JsonArray *tools_definitions(gboolean subagent);
typedef void (*ToolDone)(AgentRun *run, const char *tool_id, JsonNode *content, gboolean is_error);
void tools_execute(AgentRun *run, const char *tool_id, const char *name, JsonObject *input, ToolDone done);
/* Local commands: the allowlist and the decision. */
gboolean commands_allowed(const char *command);
void commands_allow(const char *pattern);
void tools_ask(AgentRun *run, const char *kind, const char *title, const char *detail, const char *pattern,
               void (*done)(AgentRun *run, gboolean yes, gpointer data), gpointer data);
void audit_log(const char *run, const char *tool, const char *summary, const char *decision);

/* ---- The VM (vm.c) ---- */
gboolean vm_available(char **why);
gboolean vm_running(void);
void vm_start(void (*done)(gboolean ok, const char *error, gpointer data), gpointer data);
void vm_stop(void);
/* One control request: {"action": ..., ...}. done gets the parsed response or an error. */
void vm_control(JsonObject *request, GCancellable *cancel,
                void (*done)(JsonObject *result, const char *error, gpointer data), gpointer data);
JsonNode *vm_status_json(void);
void vm_open_viewer(void);
char *vm_flint_path(void);
/* flint doctor's checks as [{name, ok, detail, fix}]. */
void vm_doctor(void (*done)(JsonNode *checks, gpointer data), gpointer data);

/* ---- Access rules (rules.c): what browser and computer use may touch. Default deny. ---- */
typedef enum { RULE_DENY, RULE_ASK, RULE_ALLOW } RuleDecision;
RuleDecision rules_url(const char *url);
RuleDecision rules_app(const char *app);
gboolean rules_desktop_control(void); /* may control the person's own desktop at all */
JsonNode *rules_json(void);
void rules_allow_site(const char *pattern);
/* Desktop control: trust one app for the rest of a conversation. */
void input_trust(const char *conv, const char *app);

/* ---- The UI bridge (main.c) ---- */
void ui_send(JsonObject *event); /* takes ownership */
void ui_event(const char *type, const char *first_member, ...) G_GNUC_NULL_TERMINATED; /* string members */
void ui_show(void);
/* A desktop notification when a reply finished while the agent was hidden; clicking it opens that chat. */
void ui_notify_done(Conversation *c, const char *error);
/* wlinput.c: desktop control through Stillo's compositor (stillo-agent-input-v1). */
gboolean wl_input_available(void);
char *wl_input_focused_app(void);
gboolean wl_input_click(int x, int y, unsigned button);
gboolean wl_input_type(const char *text);
gboolean wl_input_key(const char *combo);
void ui_hide(void);
gboolean ui_visible(void);
/* Asks the person in the chat; the answer comes back through run_approval_answer. */
void ui_ask_approval(AgentRun *run, const char *approval_id, const char *kind, const char *title, const char *detail,
                     const char *suggested_pattern);
void ui_refresh_index(void);
void ui_conversation_changed(Conversation *c);

/* ---- Images (images.c) ---- */
typedef void (*ImageDone)(const char *name, const char *path, const char *error, gpointer data);
char *images_dir(void);
gboolean images_valid_name(const char *name);
gboolean images_ready(char **why);
void images_generate(const char *prompt, const char *size, GCancellable *cancel, ImageDone done, gpointer data);
void images_models(const char *provider_id, void (*done)(JsonNode *models, const char *error, gpointer data),
                   gpointer data);

/* ---- Quick answers (quick.c): one-off Explain, Rewrite, Translate and Summarize outside the chats ---- */
void quick_start(const char *action, const char *text);
void quick_stop(void);
/* Keeps the last quick answer as a new chat and opens it. */
void quick_to_chat(void);
/* One model turn for another app (Stillo Notes): system instructions and text in, the answer to done(). */
void quick_complete(const char *system, const char *text, void (*done)(const char *text, const char *error, gpointer data),
                    gpointer data);
char *translate_language(void); /* the target, never empty */
/* While the agent was hidden: chats that finished, for the summary shown when it opens again. */
void away_add(Conversation *c, const char *error);
JsonNode *away_json(void);
void away_clear(void);

/* ---- Screen context and voice (context.c, voice.c) ---- */
void context_capture_screen(void (*done)(const char *png_base64, const char *error, gpointer data), gpointer data);
gboolean voice_available(char **why);
void voice_start(void (*partial)(const char *text, gboolean final, gpointer data), gpointer data);
void voice_stop(void);
void voice_install(void (*progress)(const char *status, double fraction, gboolean done, gpointer data),
                   gpointer data);

#endif
