#include "agent.h"
#include <string.h>

JsonNode *aj_parse(const char *text, gssize length, GError **error) {
    JsonParser *parser = json_parser_new();
    JsonNode *node = NULL;
    if (json_parser_load_from_data(parser, text, length, error)) {
        JsonNode *root = json_parser_get_root(parser);
        node = root ? json_node_copy(root) : NULL;
    }
    g_object_unref(parser);
    return node;
}

char *aj_to_string(JsonNode *node, gboolean pretty) {
    JsonGenerator *gen = json_generator_new();
    json_generator_set_root(gen, node);
    json_generator_set_pretty(gen, pretty);
    char *text = json_generator_to_data(gen, NULL);
    g_object_unref(gen);
    return text;
}

char *aj_object_to_string(JsonObject *object) {
    JsonNode *node = json_node_new(JSON_NODE_OBJECT);
    json_node_set_object(node, object);
    char *text = aj_to_string(node, FALSE);
    json_node_unref(node);
    return text;
}

const char *aj_str(JsonObject *o, const char *member) {
    if (!o || !json_object_has_member(o, member)) return NULL;
    JsonNode *n = json_object_get_member(o, member);
    if (!JSON_NODE_HOLDS_VALUE(n) || json_node_get_value_type(n) != G_TYPE_STRING) return NULL;
    return json_node_get_string(n);
}

gint64 aj_int(JsonObject *o, const char *member, gint64 fallback) {
    if (!o || !json_object_has_member(o, member)) return fallback;
    JsonNode *n = json_object_get_member(o, member);
    if (!JSON_NODE_HOLDS_VALUE(n)) return fallback;
    GType t = json_node_get_value_type(n);
    if (t == G_TYPE_INT64) return json_node_get_int(n);
    if (t == G_TYPE_DOUBLE) return (gint64)json_node_get_double(n);
    if (t == G_TYPE_BOOLEAN) return json_node_get_boolean(n);
    return fallback;
}

gboolean aj_bool(JsonObject *o, const char *member, gboolean fallback) {
    if (!o || !json_object_has_member(o, member)) return fallback;
    JsonNode *n = json_object_get_member(o, member);
    if (!JSON_NODE_HOLDS_VALUE(n) || json_node_get_value_type(n) != G_TYPE_BOOLEAN) return fallback;
    return json_node_get_boolean(n);
}

JsonObject *aj_obj(JsonObject *o, const char *member) {
    if (!o || !json_object_has_member(o, member)) return NULL;
    JsonNode *n = json_object_get_member(o, member);
    return JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
}

JsonArray *aj_arr(JsonObject *o, const char *member) {
    if (!o || !json_object_has_member(o, member)) return NULL;
    JsonNode *n = json_object_get_member(o, member);
    return JSON_NODE_HOLDS_ARRAY(n) ? json_node_get_array(n) : NULL;
}

JsonObject *aj_object_copy(JsonObject *o) {
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_set_object(n, o);
    JsonNode *copy = json_node_copy(n);
    JsonObject *result = json_object_ref(json_node_get_object(copy));
    json_node_unref(copy);
    json_node_unref(n);
    return result;
}

JsonArray *aj_array_copy(JsonArray *a) {
    JsonNode *n = json_node_new(JSON_NODE_ARRAY);
    json_node_set_array(n, a);
    JsonNode *copy = json_node_copy(n);
    JsonArray *result = json_array_ref(json_node_get_array(copy));
    json_node_unref(copy);
    json_node_unref(n);
    return result;
}

char *aj_random_id(const char *prefix) {
    char *uuid = g_uuid_string_random();
    char *id = g_strdup_printf("%s%s", prefix ? prefix : "", uuid);
    g_free(uuid);
    return id;
}
