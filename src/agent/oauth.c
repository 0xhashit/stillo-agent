/* "Continue with ChatGPT": OpenAI's sign-in for open-source and local apps, which lets the agent use the
 * person's ChatGPT plan. Authorization code flow with PKCE, a loopback redirect, and a client ID that OpenAI
 * issues at the first sign-in. See https://developers.openai.com/siwc/token-sharing-open-source/sign-in
 *
 * The tokens are kept in ~/.config/stillo/agent/chatgpt-auth.json (mode 0600) and never logged. */
#include "agent.h"
#include <glib/gstdio.h>
#include <string.h>

#define AUTHORIZE_URL "https://auth.openai.com/api/accounts/authorize"
#define TOKEN_URL "https://auth.openai.com/api/accounts/oauth/token"
#define DISCOVERY_URL "https://auth.openai.com/.well-known/openid-configuration"
#define ISSUER "https://auth.openai.com"
#define RESOURCE "https://api.openai.com/v1"
#define SCOPES "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct"
#define REDIRECT_PATH "/auth/callback"

static char *auth_path(void) {
    char *dir = agent_config_dir();
    char *path = g_build_filename(dir, "chatgpt-auth.json", NULL);
    g_free(dir);
    return path;
}

static JsonObject *auth_load(void) {
    char *path = auth_path();
    char *text = NULL;
    JsonObject *o = NULL;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        JsonNode *root = aj_parse(text, -1, NULL);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) o = json_object_ref(json_node_get_object(root));
        if (root) json_node_unref(root);
        memset(text, 0, strlen(text));
    }
    g_free(text);
    g_free(path);
    return o ? o : json_object_new();
}

static void auth_save(JsonObject *o) {
    char *text = aj_object_to_string(o);
    char *path = auth_path();
    GError *error = NULL;
    if (!agent_write_private(path, text, &error)) {
        g_warning("Could not save the ChatGPT sign-in: %s", error->message);
        g_error_free(error);
    }
    memset(text, 0, strlen(text));
    g_free(text);
    g_free(path);
}

gboolean chatgpt_signed_in(char **email) {
    JsonObject *o = auth_load();
    gboolean ok = aj_str(o, "refresh_token") != NULL && aj_str(o, "client_id") != NULL;
    if (ok) {
        /* Plan usage needs this scope; an identity-only sign-in is not enough. */
        JsonArray *scopes = aj_arr(o, "scopes");
        gboolean direct = FALSE;
        for (guint i = 0; scopes && i < json_array_get_length(scopes); i++)
            if (g_strcmp0(json_array_get_string_element(scopes, i), "chatgpt.tokens.use.direct") == 0) direct = TRUE;
        ok = direct;
    }
    if (ok && email) *email = g_strdup(aj_str(o, "email"));
    json_object_unref(o);
    return ok;
}

/* A stable, opaque identifier of this computer's agent, sent with every sign-in. */
static char *host_id(JsonObject *o) {
    if (aj_str(o, "ext_agent_host_id")) return g_strdup(aj_str(o, "ext_agent_host_id"));
    char *uuid = g_uuid_string_random();
    char *id = g_strdup_printf("urn:uuid:%s", uuid);
    g_free(uuid);
    json_object_set_string_member(o, "ext_agent_host_id", id);
    return id;
}

static char *random_b64url(gsize bytes) {
    guchar *buf = g_malloc(bytes);
    for (gsize i = 0; i < bytes; i += 4) {
        guint32 r = g_random_int();
        memcpy(buf + i, &r, MIN(4, bytes - i));
    }
    char *b64 = g_base64_encode(buf, bytes);
    g_free(buf);
    for (char *p = b64; *p; p++) {
        if (*p == '+') *p = '-';
        else if (*p == '/') *p = '_';
        else if (*p == '=') { *p = 0; break; }
    }
    return b64;
}

static char *s256(const char *verifier) {
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    g_checksum_update(sum, (const guchar *)verifier, (gssize)strlen(verifier));
    guint8 digest[32];
    gsize len = sizeof digest;
    g_checksum_get_digest(sum, digest, &len);
    g_checksum_free(sum);
    char *b64 = g_base64_encode(digest, len);
    for (char *p = b64; *p; p++) {
        if (*p == '+') *p = '-';
        else if (*p == '/') *p = '_';
        else if (*p == '=') { *p = 0; break; }
    }
    return b64;
}

/* The claims of a JWT, without checking its signature: the token came straight from OpenAI's token endpoint
 * over TLS, which OpenID Connect accepts for the code flow; the issuer, audience, expiry and nonce are checked. */
static JsonObject *jwt_claims(const char *jwt) {
    if (!jwt) return NULL;
    char **parts = g_strsplit(jwt, ".", 3);
    JsonObject *claims = NULL;
    if (parts[0] && parts[1]) {
        GString *b = g_string_new(parts[1]);
        for (gsize i = 0; i < b->len; i++) {
            if (b->str[i] == '-') b->str[i] = '+';
            else if (b->str[i] == '_') b->str[i] = '/';
        }
        while (b->len % 4) g_string_append_c(b, '=');
        gsize len = 0;
        guchar *json = g_base64_decode(b->str, &len);
        JsonNode *n = aj_parse((const char *)json, (gssize)len, NULL);
        if (n && JSON_NODE_HOLDS_OBJECT(n)) claims = json_object_ref(json_node_get_object(n));
        if (n) json_node_unref(n);
        g_free(json);
        g_string_free(b, TRUE);
    }
    g_strfreev(parts);
    return claims;
}

static gboolean audience_has(JsonObject *claims, const char *client) {
    if (g_strcmp0(aj_str(claims, "aud"), client) == 0) return TRUE;
    JsonArray *aud = aj_arr(claims, "aud");
    for (guint i = 0; aud && i < json_array_get_length(aud); i++)
        if (g_strcmp0(json_array_get_string_element(aud, i), client) == 0) return TRUE;
    return FALSE;
}

/* ---------------------------------------------------------------- sign in */

typedef struct {
    SoupServer *server;
    int port;
    char *state, *nonce, *verifier, *redirect;
    gboolean reauth;
    void (*done)(gboolean, const char *, gpointer);
    gpointer data;
    guint timeout;
    gboolean finished;
} SignIn;

static SignIn *active;

static void sign_in_end(SignIn *s, gboolean ok, const char *message) {
    if (s->finished) return;
    s->finished = TRUE;
    if (s->timeout) g_source_remove(s->timeout);
    if (s->done) s->done(ok, message, s->data);
    /* Let the browser's page finish before the listener goes. */
    SoupServer *server = s->server;
    g_timeout_add_seconds_once(2, (GSourceOnceFunc)g_object_unref, server);
    g_free(s->state);
    g_free(s->nonce);
    if (s->verifier) memset(s->verifier, 0, strlen(s->verifier));
    g_free(s->verifier);
    g_free(s->redirect);
    if (active == s) active = NULL;
    g_free(s);
}

static void exchanged(GObject *source, GAsyncResult *result, gpointer data) {
    SignIn *s = data;
    GError *error = NULL;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    if (!bytes) {
        sign_in_end(s, FALSE, error->message);
        g_error_free(error);
        return;
    }
    gsize size;
    const char *text = g_bytes_get_data(bytes, &size);
    JsonNode *root = aj_parse(text, (gssize)size, NULL);
    JsonObject *r = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
    JsonObject *auth = auth_load();
    const char *client = aj_str(auth, "pending_client_id") ? aj_str(auth, "pending_client_id") : aj_str(auth, "client_id");
    const char *message = NULL;
    if (!r || !aj_str(r, "access_token") || !aj_str(r, "refresh_token")) {
        message = aj_str(r, "error_description") ? aj_str(r, "error_description")
                  : aj_str(r, "error")           ? aj_str(r, "error")
                                                 : "OpenAI did not return a sign-in.";
    } else {
        JsonObject *claims = jwt_claims(aj_str(r, "id_token"));
        gint64 now = g_get_real_time() / G_USEC_PER_SEC;
        if (!claims || g_strcmp0(aj_str(claims, "iss"), ISSUER) != 0 || !audience_has(claims, client) ||
            aj_int(claims, "exp", 0) < now || g_strcmp0(aj_str(claims, "nonce"), s->nonce) != 0) {
            message = "The sign-in could not be verified. Try again.";
        } else {
            char **granted = g_strsplit(aj_str(r, "scope") ? aj_str(r, "scope") : "", " ", -1);
            if (!g_strv_contains((const char *const *)granted, "chatgpt.tokens.use.direct")) {
                message = "ChatGPT did not allow plan usage for Stillo Agent. Sign in again and allow it.";
            } else {
                json_object_set_string_member(auth, "client_id", client);
                json_object_remove_member(auth, "pending_client_id");
                json_object_set_string_member(auth, "issuer", ISSUER);
                json_object_set_string_member(auth, "subject", aj_str(claims, "sub") ? aj_str(claims, "sub") : "");
                if (aj_str(claims, "email")) json_object_set_string_member(auth, "email", aj_str(claims, "email"));
                json_object_set_string_member(auth, "id_token", aj_str(r, "id_token"));
                json_object_set_string_member(auth, "access_token", aj_str(r, "access_token"));
                json_object_set_string_member(auth, "refresh_token", aj_str(r, "refresh_token"));
                json_object_set_string_member(auth, "token_type", "Bearer");
                json_object_set_int_member(auth, "expires_at", now + aj_int(r, "expires_in", 3600));
                JsonArray *scopes = json_array_new();
                for (char **g = granted; *g; g++)
                    if (**g) json_array_add_string_element(scopes, *g);
                json_object_set_array_member(auth, "scopes", scopes);
                json_object_set_int_member(auth, "saved_at", now);
                auth_save(auth);
            }
            g_strfreev(granted);
        }
        if (claims) json_object_unref(claims);
    }
    json_object_unref(auth);
    if (root) json_node_unref(root);
    g_bytes_unref(bytes);
    sign_in_end(s, message == NULL, message ? message : "Signed in with ChatGPT.");
}

static void exchange(SignIn *s, const char *code, const char *client) {
    char *body = soup_form_encode("grant_type", "authorization_code", "client_id", client, "code", code,
                                  "code_verifier", s->verifier, "redirect_uri", s->redirect, "resource", RESOURCE, NULL);
    SoupMessage *msg = soup_message_new("POST", TOKEN_URL);
    GBytes *bytes = g_bytes_new_take(body, strlen(body));
    soup_message_set_request_body_from_bytes(msg, "application/x-www-form-urlencoded", bytes);
    g_bytes_unref(bytes);
    soup_session_send_and_read_async(agent_http(), msg, G_PRIORITY_DEFAULT, NULL, exchanged, s);
    g_object_unref(msg);
}

static const char *page =
    "<!doctype html><meta charset=utf-8><title>Stillo Agent</title>"
    "<body style=\"font:16px Inter,system-ui,sans-serif;background:#f2f2f4;color:#1d1d1f;display:grid;"
    "place-items:center;height:90vh\"><div style=\"text-align:center\"><h2 style=\"font-weight:600\">%s</h2>"
    "<p style=\"color:#6e6e73\">You can close this tab and go back to Stillo Agent.</p></div>";

static void callback(SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data) {
    (void)server;
    SignIn *s = data;
    if (g_strcmp0(path, REDIRECT_PATH) != 0 || s->finished) {
        soup_server_message_set_status(msg, SOUP_STATUS_NOT_FOUND, NULL);
        return;
    }
    const char *state = query ? g_hash_table_lookup(query, "state") : NULL;
    const char *code = query ? g_hash_table_lookup(query, "code") : NULL;
    const char *error = query ? g_hash_table_lookup(query, "error") : NULL;
    const char *issued = query ? g_hash_table_lookup(query, "client_id") : NULL;
    const char *headline;
    if (g_strcmp0(state, s->state) != 0) {
        headline = "This sign-in link is not the one Stillo Agent started.";
        soup_server_message_set_status(msg, SOUP_STATUS_BAD_REQUEST, NULL);
    } else if (error) {
        headline = g_strcmp0(error, "access_denied") == 0 ? "Sign-in cancelled." : "Sign-in failed.";
        soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
        sign_in_end(s, FALSE, g_strcmp0(error, "access_denied") == 0 ? "Sign-in was cancelled." : error);
        s = NULL;
    } else if (!code) {
        headline = "Sign-in failed.";
        soup_server_message_set_status(msg, SOUP_STATUS_BAD_REQUEST, NULL);
    } else {
        JsonObject *auth = auth_load();
        const char *saved = aj_str(auth, "client_id") ? aj_str(auth, "client_id") : aj_str(auth, "pending_client_id");
        if (!s->reauth && (!issued || g_strcmp0(issued, "dynamic_agent_client") == 0)) {
            headline = "Sign-in failed: OpenAI did not register Stillo Agent.";
            soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
            sign_in_end(s, FALSE, "OpenAI did not issue a client ID. Try again.");
            s = NULL;
        } else if (s->reauth && issued && saved && g_strcmp0(issued, saved) != 0) {
            headline = "Sign-in failed.";
            soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
            sign_in_end(s, FALSE, "OpenAI returned a different client ID than the saved one.");
            s = NULL;
        } else {
            /* Keep the issued client ID before the exchange, so a failed exchange does not register again. */
            const char *client = issued ? issued : saved;
            if (issued && !aj_str(auth, "client_id")) {
                json_object_set_string_member(auth, "pending_client_id", issued);
                auth_save(auth);
            }
            headline = "Signed in with ChatGPT.";
            soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
            exchange(s, code, client);
        }
        json_object_unref(auth);
    }
    char *html = g_strdup_printf(page, headline);
    soup_server_message_set_response(msg, "text/html; charset=utf-8", SOUP_MEMORY_TAKE, html, strlen(html));
}

static gboolean sign_in_timeout(gpointer data) {
    SignIn *s = data;
    s->timeout = 0;
    sign_in_end(s, FALSE, "The sign-in took too long. Try again.");
    return G_SOURCE_REMOVE;
}

void chatgpt_sign_in(void (*done)(gboolean, const char *, gpointer), gpointer data) {
    if (active) sign_in_end(active, FALSE, "Another sign-in started.");
    SignIn *s = g_new0(SignIn, 1);
    s->done = done;
    s->data = data;
    s->server = soup_server_new("server-header", "stillo-agent", NULL);
    GError *error = NULL;
    /* Start listening before the browser opens. OpenAI's example port first, then a few others. */
    for (int port = 1455; port < 1470; port++) {
        GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
        GSocketAddress *addr = g_inet_socket_address_new(lo, (guint16)port);
        gboolean ok = soup_server_listen(s->server, addr, 0, error ? NULL : &error);
        g_object_unref(addr);
        g_object_unref(lo);
        if (ok) {
            s->port = port;
            g_clear_error(&error);
            break;
        }
    }
    if (!s->port) {
        char *message = g_strdup_printf("Could not listen for the sign-in on 127.0.0.1: %s",
                                        error ? error->message : "no free port");
        g_clear_error(&error);
        s->finished = TRUE;
        done(FALSE, message, data);
        g_free(message);
        g_object_unref(s->server);
        g_free(s);
        return;
    }
    soup_server_add_handler(s->server, REDIRECT_PATH, callback, s, NULL);
    active = s;
    s->redirect = g_strdup_printf("http://127.0.0.1:%d%s", s->port, REDIRECT_PATH);
    s->state = random_b64url(24);
    s->nonce = random_b64url(24);
    s->verifier = random_b64url(48);
    char *challenge = s256(s->verifier);
    JsonObject *auth = auth_load();
    char *host = host_id(auth);
    auth_save(auth);
    const char *client = aj_str(auth, "client_id") ? aj_str(auth, "client_id") : aj_str(auth, "pending_client_id");
    s->reauth = client != NULL;
    GHashTable *q = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(q, "client_id", (gpointer)(client ? client : "dynamic_agent_client"));
    if (!client) g_hash_table_insert(q, "agent_name_hint", "Stillo Agent");
    g_hash_table_insert(q, "ext_agent_host_id", host);
    if (client && aj_str(auth, "id_token")) g_hash_table_insert(q, "id_token_hint", (gpointer)aj_str(auth, "id_token"));
    if (client && aj_str(auth, "email")) g_hash_table_insert(q, "login_hint", (gpointer)aj_str(auth, "email"));
    g_hash_table_insert(q, "response_type", "code");
    g_hash_table_insert(q, "redirect_uri", s->redirect);
    g_hash_table_insert(q, "scope", SCOPES);
    g_hash_table_insert(q, "resource", RESOURCE);
    g_hash_table_insert(q, "state", s->state);
    g_hash_table_insert(q, "nonce", s->nonce);
    g_hash_table_insert(q, "code_challenge_method", "S256");
    g_hash_table_insert(q, "code_challenge", challenge);
    char *query = soup_form_encode_hash(q);
    g_hash_table_destroy(q);
    char *url = g_strdup_printf("%s?%s", AUTHORIZE_URL, query);
    g_free(query);
    g_free(challenge);
    g_free(host);
    json_object_unref(auth);
    s->timeout = g_timeout_add_seconds(600, sign_in_timeout, s);
    if (!g_app_info_launch_default_for_uri(url, NULL, &error)) {
        char *message = g_strdup_printf("Could not open the browser: %s", error->message);
        g_error_free(error);
        sign_in_end(s, FALSE, message);
        g_free(message);
    }
    g_free(url);
}

/* ---------------------------------------------------------------- tokens */

typedef struct Waiter {
    void (*done)(const char *, const char *, gpointer);
    gpointer data;
} Waiter;

static GPtrArray *waiters; /* refreshes are serialised: the refresh token rotates */

static void answer_waiters(const char *token, const char *error) {
    GPtrArray *list = waiters;
    waiters = NULL;
    for (guint i = 0; list && i < list->len; i++) {
        Waiter *w = list->pdata[i];
        w->done(token, error, w->data);
        g_free(w);
    }
    if (list) g_ptr_array_unref(list);
}

static void refreshed(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    GError *error = NULL;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    if (!bytes) {
        char *message = g_strdup_printf("Could not refresh the ChatGPT sign-in: %s", error->message);
        g_error_free(error);
        answer_waiters(NULL, message);
        g_free(message);
        return;
    }
    gsize size;
    const char *text = g_bytes_get_data(bytes, &size);
    JsonNode *root = aj_parse(text, (gssize)size, NULL);
    JsonObject *r = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
    if (!r || !aj_str(r, "access_token")) {
        const char *err = aj_str(r, "error");
        answer_waiters(NULL, g_strcmp0(err, "invalid_grant") == 0
                                 ? "The ChatGPT sign-in has ended. Sign in again in Settings > Agent."
                                 : "Could not refresh the ChatGPT sign-in.");
    } else {
        JsonObject *auth = auth_load();
        gint64 now = g_get_real_time() / G_USEC_PER_SEC;
        json_object_set_string_member(auth, "access_token", aj_str(r, "access_token"));
        if (aj_str(r, "refresh_token")) json_object_set_string_member(auth, "refresh_token", aj_str(r, "refresh_token"));
        if (aj_str(r, "id_token")) json_object_set_string_member(auth, "id_token", aj_str(r, "id_token"));
        json_object_set_int_member(auth, "expires_at", now + aj_int(r, "expires_in", 3600));
        if (aj_str(r, "scope")) {
            char **granted = g_strsplit(aj_str(r, "scope"), " ", -1);
            JsonArray *scopes = json_array_new();
            for (char **g = granted; *g; g++)
                if (**g) json_array_add_string_element(scopes, *g);
            json_object_set_array_member(auth, "scopes", scopes);
            g_strfreev(granted);
        }
        json_object_set_int_member(auth, "saved_at", now);
        auth_save(auth);
        char *token = g_strdup(aj_str(auth, "access_token"));
        json_object_unref(auth);
        answer_waiters(token, NULL);
        memset(token, 0, strlen(token));
        g_free(token);
    }
    if (root) json_node_unref(root);
    g_bytes_unref(bytes);
}

void chatgpt_access_token(GCancellable *cancel, void (*done)(const char *, const char *, gpointer), gpointer data) {
    (void)cancel;
    JsonObject *auth = auth_load();
    if (!aj_str(auth, "refresh_token") || !aj_str(auth, "client_id")) {
        json_object_unref(auth);
        done(NULL, "Sign in with ChatGPT in Settings > Agent.", data);
        return;
    }
    gint64 now = g_get_real_time() / G_USEC_PER_SEC;
    if (aj_str(auth, "access_token") && aj_int(auth, "expires_at", 0) > now + 120) {
        char *token = g_strdup(aj_str(auth, "access_token"));
        json_object_unref(auth);
        done(token, NULL, data);
        g_free(token);
        return;
    }
    Waiter *w = g_new0(Waiter, 1);
    w->done = done;
    w->data = data;
    if (waiters) {
        g_ptr_array_add(waiters, w);
        json_object_unref(auth);
        return;
    }
    waiters = g_ptr_array_new();
    g_ptr_array_add(waiters, w);
    char *body = soup_form_encode("grant_type", "refresh_token", "client_id", aj_str(auth, "client_id"),
                                  "refresh_token", aj_str(auth, "refresh_token"), "resource", RESOURCE, NULL);
    json_object_unref(auth);
    SoupMessage *msg = soup_message_new("POST", TOKEN_URL);
    GBytes *bytes = g_bytes_new_take(body, strlen(body));
    soup_message_set_request_body_from_bytes(msg, "application/x-www-form-urlencoded", bytes);
    g_bytes_unref(bytes);
    soup_session_send_and_read_async(agent_http(), msg, G_PRIORITY_DEFAULT, NULL, refreshed, NULL);
    g_object_unref(msg);
}

/* ---------------------------------------------------------------- sign out */

typedef struct {
    char *refresh, *client;
} Revoke;

static void revoked(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);
    if (bytes) g_bytes_unref(bytes);
}

static void discovered(GObject *source, GAsyncResult *result, gpointer data) {
    Revoke *r = data;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);
    const char *endpoint = NULL;
    JsonNode *root = NULL;
    if (bytes) {
        gsize size;
        const char *text = g_bytes_get_data(bytes, &size);
        root = aj_parse(text, (gssize)size, NULL);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) endpoint = aj_str(json_node_get_object(root), "revocation_endpoint");
    }
    if (endpoint && g_str_has_prefix(endpoint, "https://")) {
        char *body = soup_form_encode("token", r->refresh, "token_type_hint", "refresh_token", "client_id", r->client, NULL);
        SoupMessage *msg = soup_message_new("POST", endpoint);
        GBytes *b = g_bytes_new_take(body, strlen(body));
        soup_message_set_request_body_from_bytes(msg, "application/x-www-form-urlencoded", b);
        g_bytes_unref(b);
        soup_session_send_and_read_async(agent_http(), msg, G_PRIORITY_DEFAULT, NULL, revoked, NULL);
        g_object_unref(msg);
    }
    if (root) json_node_unref(root);
    if (bytes) g_bytes_unref(bytes);
    memset(r->refresh, 0, strlen(r->refresh));
    g_free(r->refresh);
    g_free(r->client);
    g_free(r);
}

void chatgpt_sign_out(void) {
    JsonObject *auth = auth_load();
    if (aj_str(auth, "refresh_token") && aj_str(auth, "client_id")) {
        Revoke *r = g_new0(Revoke, 1);
        r->refresh = g_strdup(aj_str(auth, "refresh_token"));
        r->client = g_strdup(aj_str(auth, "client_id"));
        SoupMessage *msg = soup_message_new("GET", DISCOVERY_URL);
        soup_session_send_and_read_async(agent_http(), msg, G_PRIORITY_DEFAULT, NULL, discovered, r);
        g_object_unref(msg);
    }
    /* Keep the issued client ID and the host ID so the next sign-in reuses the registration. */
    JsonObject *keep = json_object_new();
    if (aj_str(auth, "client_id")) json_object_set_string_member(keep, "client_id", aj_str(auth, "client_id"));
    if (aj_str(auth, "ext_agent_host_id"))
        json_object_set_string_member(keep, "ext_agent_host_id", aj_str(auth, "ext_agent_host_id"));
    auth_save(keep);
    json_object_unref(keep);
    json_object_unref(auth);
}
