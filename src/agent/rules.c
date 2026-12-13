/* Access rules: which websites the agent's browser may open and whether it may touch the person's own
 * desktop. Everything not allowed is denied or needs the person's approval. */
#include "agent.h"
#include <string.h>

/* "example.com" matches example.com and its subdomains; "*.example.com" only subdomains; a full URL prefix
 * such as "https://example.com/docs" matches addresses that start with it. */
static gboolean host_matches(const char *pattern, const char *host, const char *url) {
    if (!pattern || !*pattern) return FALSE;
    if (strstr(pattern, "://")) return g_str_has_prefix(url, pattern);
    if (g_str_has_prefix(pattern, "*.")) return g_str_has_suffix(host, pattern + 1);
    if (g_ascii_strcasecmp(pattern, host) == 0) return TRUE;
    size_t hl = strlen(host), pl = strlen(pattern);
    return hl > pl && host[hl - pl - 1] == '.' && g_ascii_strcasecmp(host + hl - pl, pattern) == 0;
}

static gboolean listed(const char *key, const char *host, const char *url) {
    GSettings *s = agent_settings();
    if (!s) return FALSE;
    char **list = g_settings_get_strv(s, key);
    gboolean hit = FALSE;
    for (char **p = list; *p && !hit; p++) hit = host_matches(*p, host, url);
    g_strfreev(list);
    return hit;
}

RuleDecision rules_url(const char *url) {
    GUri *uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    if (!uri || !g_uri_get_host(uri)) {
        if (uri) g_uri_unref(uri);
        return RULE_DENY;
    }
    char *host = g_ascii_strdown(g_uri_get_host(uri), -1);
    g_uri_unref(uri);
    RuleDecision d;
    if (listed("blocked-sites", host, url)) d = RULE_DENY; /* blocks win over allows */
    else if (listed("allowed-sites", host, url)) d = RULE_ALLOW;
    else {
        GSettings *s = agent_settings();
        char *other = s ? g_settings_get_string(s, "other-sites") : g_strdup("ask");
        d = g_strcmp0(other, "allow") == 0 ? RULE_ALLOW : g_strcmp0(other, "block") == 0 ? RULE_DENY : RULE_ASK;
        g_free(other);
    }
    g_free(host);
    return d;
}

void rules_allow_site(const char *pattern) {
    GSettings *s = agent_settings();
    if (!s || !pattern || !*pattern) return;
    char **list = g_settings_get_strv(s, "allowed-sites");
    if (!g_strv_contains((const char *const *)list, pattern)) {
        guint n = g_strv_length(list);
        list = g_renew(char *, list, n + 2);
        list[n] = g_strdup(pattern);
        list[n + 1] = NULL;
        g_settings_set_strv(s, "allowed-sites", (const char *const *)list);
    }
    g_strfreev(list);
}

/* Apps on the person's desktop the agent may type into or click, by app ID or WM class. Empty: none. */
RuleDecision rules_app(const char *app) {
    GSettings *s = agent_settings();
    if (!s || !app || !*app) return RULE_DENY;
    char **list = g_settings_get_strv(s, "desktop-apps");
    RuleDecision d = RULE_DENY;
    for (char **p = list; *p; p++)
        if (g_ascii_strcasecmp(*p, app) == 0 || g_str_has_prefix(app, *p)) d = RULE_ASK;
    g_strfreev(list);
    return d;
}

gboolean rules_desktop_control(void) {
    GSettings *s = agent_settings();
    return s && g_settings_get_boolean(s, "desktop-control");
}

JsonNode *rules_json(void) {
    JsonObject *o = json_object_new();
    GSettings *s = agent_settings();
    const char *lists[] = {"allowed-sites", "blocked-sites", "desktop-apps", "command-allowlist"};
    for (size_t i = 0; i < G_N_ELEMENTS(lists); i++) {
        JsonArray *a = json_array_new();
        char **v = s ? g_settings_get_strv(s, lists[i]) : g_new0(char *, 1);
        for (char **p = v; *p; p++) json_array_add_string_element(a, *p);
        g_strfreev(v);
        json_object_set_array_member(o, lists[i], a);
    }
    char *other = s ? g_settings_get_string(s, "other-sites") : g_strdup("ask");
    json_object_set_string_member(o, "other-sites", other);
    g_free(other);
    json_object_set_boolean_member(o, "desktop-control", rules_desktop_control());
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, o);
    return n;
}
