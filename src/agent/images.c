/* Image creation: one request to the image provider chosen in Settings > Agent > Images.
 *
 * OpenAI, Venice and most others offer the OpenAI images endpoint (POST {base}/images/generations), which
 * answers with base64 data. Pictures are kept in ~/.local/share/stillo/agent/images and shown in the chat
 * through stillo-agent://app/images/<file>. */
#include "agent.h"
#include <string.h>

char *images_dir(void) {
    char *data = agent_data_dir();
    char *dir = g_build_filename(data, "images", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_free(data);
    return dir;
}

/* A file name the image route may serve: our own ids only. */
gboolean images_valid_name(const char *name) {
    if (!name || !g_str_has_prefix(name, "img_") || strlen(name) > 64) return FALSE;
    for (const char *c = name; *c; c++)
        if (!g_ascii_isalnum(*c) && *c != '_' && *c != '-' && *c != '.') return FALSE;
    return g_str_has_suffix(name, ".png") || g_str_has_suffix(name, ".jpg") || g_str_has_suffix(name, ".webp");
}

static char *image_setting(const char *key) {
    GSettings *s = agent_settings();
    return s ? g_settings_get_string(s, key) : g_strdup("");
}

gboolean images_ready(char **why) {
    char *id = image_setting("image-provider");
    char *model = image_setting("image-model");
    Provider *p = *id ? provider_find(id) : NULL;
    const char *problem = NULL;
    if (!*id) problem = "Image creation is off. Choose an image provider in Settings > Agent > Images.";
    else if (!p || p->kind != PROVIDER_OPENAI_CHAT)
        problem = "The image provider is not one with an OpenAI-style images endpoint.";
    else if (!*model) problem = "Choose an image model in Settings > Agent > Images.";
    else {
        char *key = provider_secret(id);
        gboolean local = p->base_url && (g_str_has_prefix(p->base_url, "http://127.") ||
                                         g_str_has_prefix(p->base_url, "http://localhost"));
        if (!key && !local) problem = "The image provider has no API key yet. Add it in Settings > Agent.";
        g_free(key);
    }
    if (why) *why = problem ? g_strdup(problem) : NULL;
    g_free(id);
    g_free(model);
    return problem == NULL;
}

typedef struct {
    ImageDone done;
    gpointer data;
    SoupMessage *msg;
    GCancellable *cancel;
    char *base_url;
    char *key;
} ImageJob;

static void job_free(ImageJob *j) {
    g_clear_object(&j->msg);
    g_clear_object(&j->cancel);
    g_free(j->base_url);
    g_free(j->key);
    g_free(j);
}

static const char *extension_for(const guchar *d, gsize n) {
    if (n > 8 && memcmp(d, "\x89PNG", 4) == 0) return "png";
    if (n > 3 && d[0] == 0xff && d[1] == 0xd8) return "jpg";
    if (n > 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0) return "webp";
    return NULL;
}

static void job_finish(ImageJob *j, GBytes *bytes, const char *error) {
    char *name = NULL, *path = NULL, *message = error ? g_strdup(error) : NULL;
    if (bytes) {
        gsize n = 0;
        const guchar *d = g_bytes_get_data(bytes, &n);
        const char *ext = extension_for(d, n);
        if (!ext) message = g_strdup("The image provider answered with something that is not a picture.");
        else {
            char *id = aj_random_id("img_");
            name = g_strdup_printf("%s.%s", id, ext);
            char *dir = images_dir();
            path = g_build_filename(dir, name, NULL);
            GError *e = NULL;
            if (!g_file_set_contents(path, (const char *)d, (gssize)n, &e)) {
                message = g_strdup_printf("Could not save the image: %s", e->message);
                g_error_free(e);
                g_clear_pointer(&name, g_free);
                g_clear_pointer(&path, g_free);
            }
            g_free(dir);
            g_free(id);
        }
    }
    j->done(name, path, message, j->data);
    g_free(name);
    g_free(path);
    g_free(message);
    job_free(j);
}

static void url_downloaded(GObject *source, GAsyncResult *result, gpointer data) {
    ImageJob *j = data;
    GError *error = NULL;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    if (!bytes) {
        char *m = g_strdup_printf("Could not download the image: %s", error->message);
        g_error_free(error);
        job_finish(j, NULL, m);
        g_free(m);
        return;
    }
    job_finish(j, bytes, NULL);
    g_bytes_unref(bytes);
}

static void generated(GObject *source, GAsyncResult *result, gpointer data) {
    ImageJob *j = data;
    GError *error = NULL;
    GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    if (!body) {
        char *m = g_strdup_printf("The image request failed: %s", error->message);
        g_error_free(error);
        job_finish(j, NULL, m);
        g_free(m);
        return;
    }
    gsize n = 0;
    const char *text = g_bytes_get_data(body, &n);
    JsonNode *root = aj_parse(text, (gssize)n, NULL);
    JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
    guint status = soup_message_get_status(j->msg);
    JsonArray *list = aj_arr(o, "data");
    JsonObject *first = list && json_array_get_length(list) ? json_array_get_object_element(list, 0) : NULL;
    if (status >= 300 || !first) {
        JsonObject *err = aj_obj(o, "error");
        const char *why = err ? aj_str(err, "message") : aj_str(o, "error");
        if (!why) why = aj_str(o, "message");
        char *m = g_strdup_printf("The image provider refused (HTTP %u)%s%s", status, why ? ": " : ".", why ? why : "");
        job_finish(j, NULL, m);
        g_free(m);
    } else if (aj_str(first, "b64_json")) {
        gsize len = 0;
        guchar *raw = g_base64_decode(aj_str(first, "b64_json"), &len);
        GBytes *bytes = g_bytes_new_take(raw, len);
        job_finish(j, bytes, NULL);
        g_bytes_unref(bytes);
    } else if (aj_str(first, "url") && g_str_has_prefix(aj_str(first, "url"), "https://")) {
        SoupMessage *get = soup_message_new("GET", aj_str(first, "url"));
        if (!get) job_finish(j, NULL, "The image provider gave an address that could not be read.");
        else {
            g_clear_object(&j->msg);
            j->msg = get;
            soup_session_send_and_read_async(agent_http(), get, G_PRIORITY_DEFAULT, j->cancel, url_downloaded, j);
        }
    } else job_finish(j, NULL, "The image provider sent no picture.");
    if (root) json_node_unref(root);
    g_bytes_unref(body);
}

void images_generate(const char *prompt, const char *size, GCancellable *cancel, ImageDone done, gpointer data) {
    ImageJob *j = g_new0(ImageJob, 1);
    j->done = done;
    j->data = data;
    j->cancel = cancel ? g_object_ref(cancel) : g_cancellable_new();
    char *why = NULL;
    if (!images_ready(&why)) {
        job_finish(j, NULL, why);
        g_free(why);
        return;
    }
    char *id = image_setting("image-provider");
    char *model = image_setting("image-model");
    char *default_size = image_setting("image-size");
    Provider *p = provider_find(id);
    j->key = provider_secret(id);
    JsonObject *body = json_object_new();
    json_object_set_string_member(body, "model", model);
    json_object_set_string_member(body, "prompt", prompt);
    json_object_set_int_member(body, "n", 1);
    const char *want = size && *size ? size : default_size;
    if (want && *want) json_object_set_string_member(body, "size", want);
    /* OpenAI's GPT image models always answer with base64 and refuse response_format; others need it asked. */
    if (!strstr(p->base_url, "api.openai.com")) json_object_set_string_member(body, "response_format", "b64_json");
    char *url = g_strdup_printf("%s/images/generations", p->base_url);
    j->msg = soup_message_new("POST", url);
    if (!j->msg) {
        job_finish(j, NULL, "The image provider's address is not valid.");
    } else {
        char *json = aj_object_to_string(body);
        GBytes *b = g_bytes_new_take(json, strlen(json));
        soup_message_set_request_body_from_bytes(j->msg, "application/json", b);
        g_bytes_unref(b);
        if (j->key) {
            char *auth = g_strdup_printf("Bearer %s", j->key);
            soup_message_headers_replace(soup_message_get_request_headers(j->msg), "Authorization", auth);
            g_free(auth);
        }
        soup_session_send_and_read_async(agent_http(), j->msg, G_PRIORITY_DEFAULT, j->cancel, generated, j);
    }
    json_object_unref(body);
    g_free(url);
    g_free(id);
    g_free(model);
    g_free(default_size);
}

/* ---------------------------------------------------------------- the provider's image models, for Settings */

typedef struct {
    void (*done)(JsonNode *models, const char *error, gpointer data);
    gpointer data;
    SoupMessage *msg;
} ModelsJob;

static gboolean image_model_name(const char *id) {
    return strstr(id, "image") || strstr(id, "dall-e") || strstr(id, "flux") || strstr(id, "sdxl") ||
           strstr(id, "stable-diffusion") || strstr(id, "imagen") || strstr(id, "hidream") || strstr(id, "qwen-image");
}

static void models_got(GObject *source, GAsyncResult *result, gpointer data) {
    ModelsJob *j = data;
    GError *error = NULL;
    GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    JsonArray *out = json_array_new();
    char *message = NULL;
    if (!body) {
        message = g_strdup(error->message);
        g_error_free(error);
    } else {
        gsize n = 0;
        const char *text = g_bytes_get_data(body, &n);
        JsonNode *root = aj_parse(text, (gssize)n, NULL);
        JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
        JsonArray *list = aj_arr(o, "data");
        char *uri = g_uri_to_string(soup_message_get_uri(j->msg));
        gboolean typed = strstr(uri, "type=image") != NULL; /* Venice lists only image models then */
        g_free(uri);
        for (guint i = 0; list && i < json_array_get_length(list); i++) {
            JsonObject *m = json_array_get_object_element(list, i);
            const char *id = aj_str(m, "id");
            if (!id) continue;
            if (typed || g_strcmp0(aj_str(m, "type"), "image") == 0 || image_model_name(id)) json_array_add_string_element(out, id);
        }
        if (soup_message_get_status(j->msg) >= 300) message = g_strdup_printf("HTTP %u", soup_message_get_status(j->msg));
        if (root) json_node_unref(root);
        g_bytes_unref(body);
    }
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_take_array(n, out);
    j->done(n, message, j->data);
    json_node_unref(n);
    g_free(message);
    g_object_unref(j->msg);
    g_free(j);
}

void images_models(const char *provider_id, void (*done)(JsonNode *models, const char *error, gpointer data),
                   gpointer data) {
    Provider *p = provider_find(provider_id);
    if (!p || p->kind != PROVIDER_OPENAI_CHAT || !p->base_url) {
        JsonNode *n = json_node_new(JSON_NODE_ARRAY);
        json_node_take_array(n, json_array_new());
        done(n, "This provider has no images endpoint.", data);
        json_node_unref(n);
        return;
    }
    ModelsJob *j = g_new0(ModelsJob, 1);
    j->done = done;
    j->data = data;
    char *url = g_strdup_printf("%s/models%s", p->base_url, strstr(p->base_url, "venice.ai") ? "?type=image" : "");
    j->msg = soup_message_new("GET", url);
    g_free(url);
    char *key = provider_secret(provider_id);
    if (key) {
        char *auth = g_strdup_printf("Bearer %s", key);
        soup_message_headers_replace(soup_message_get_request_headers(j->msg), "Authorization", auth);
        g_free(auth);
        g_free(key);
    }
    soup_session_send_and_read_async(agent_http(), j->msg, G_PRIORITY_DEFAULT, NULL, models_got, j);
}
