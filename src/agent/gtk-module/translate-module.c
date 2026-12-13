/* stillo-agent-translate: a GTK 3 module that adds "Translate" to the right-click menu of text fields, text
 * views and selectable labels in GTK 3 apps. Stillo's session loads it (GTK_MODULES) when stillo-agent is
 * installed. The selected text goes to Stillo Agent over D-Bus, which shows the translation in its compact
 * bar; nothing else happens here, and only when the person picks the item.
 *
 * Settings > Agent turns the item off (org.stillo.agent context-menu-translate). */
#include <gtk/gtk.h>
#include <string.h>

static GSettings *settings;

static gboolean enabled(void) {
    static gboolean looked;
    if (!looked) {
        looked = TRUE;
        GSettingsSchemaSource *src = g_settings_schema_source_get_default();
        GSettingsSchema *schema = src ? g_settings_schema_source_lookup(src, "org.stillo.agent", TRUE) : NULL;
        if (schema && g_settings_schema_has_key(schema, "context-menu-translate"))
            settings = g_settings_new("org.stillo.agent");
        if (schema) g_settings_schema_unref(schema);
    }
    return settings && g_settings_get_boolean(settings, "context-menu-translate");
}

static char *json_string(const char *s) {
    GString *out = g_string_new("\"");
    for (const unsigned char *c = (const unsigned char *)s; *c; c++) {
        switch (*c) {
        case '"': g_string_append(out, "\\\""); break;
        case '\\': g_string_append(out, "\\\\"); break;
        case '\n': g_string_append(out, "\\n"); break;
        case '\r': g_string_append(out, "\\r"); break;
        case '\t': g_string_append(out, "\\t"); break;
        default:
            if (*c < 0x20) g_string_append_printf(out, "\\u%04x", *c);
            else g_string_append_c(out, (char)*c);
        }
    }
    g_string_append_c(out, '"');
    return g_string_free(out, FALSE);
}

static void translate(GtkMenuItem *item, gpointer data) {
    (void)data;
    const char *text = g_object_get_data(G_OBJECT(item), "stillo-text");
    GDBusConnection *bus = text ? g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL) : NULL;
    if (!bus) return;
    char *quoted = json_string(text);
    char *request = g_strdup_printf("{\"op\":\"quick\",\"action\":\"translate\",\"text\":%s}", quoted);
    /* Starts the agent through D-Bus activation when it is not running yet. */
    g_dbus_connection_call(bus, "org.stillo.Agent", "/org/stillo/Agent", "org.stillo.Agent.Settings", "Call",
                           g_variant_new("(s)", request), NULL, G_DBUS_CALL_FLAGS_NONE, 20000, NULL, NULL, NULL);
    g_free(request);
    g_free(quoted);
    g_object_unref(bus);
}

static char *selected_text(GObject *widget) {
    if (GTK_IS_ENTRY(widget)) {
        int start, end;
        if (gtk_editable_get_selection_bounds(GTK_EDITABLE(widget), &start, &end) && end > start &&
            gtk_entry_get_visibility(GTK_ENTRY(widget))) /* never a password field */
            return gtk_editable_get_chars(GTK_EDITABLE(widget), start, end);
    } else if (GTK_IS_TEXT_VIEW(widget)) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(widget));
        GtkTextIter start, end;
        if (gtk_text_buffer_get_selection_bounds(b, &start, &end)) return gtk_text_iter_get_text(&start, &end);
    } else if (GTK_IS_LABEL(widget)) {
        int start, end;
        if (gtk_label_get_selection_bounds(GTK_LABEL(widget), &start, &end) && end > start) {
            const char *t = gtk_label_get_text(GTK_LABEL(widget));
            const char *a = g_utf8_offset_to_pointer(t, start), *z = g_utf8_offset_to_pointer(t, end);
            return g_strndup(a, (gsize)(z - a));
        }
    }
    return NULL;
}

static gboolean populate_popup(GSignalInvocationHint *hint, guint n, const GValue *values, gpointer data) {
    (void)hint;
    (void)data;
    if (n < 2 || !G_VALUE_HOLDS_OBJECT(&values[0]) || !G_VALUE_HOLDS_OBJECT(&values[1])) return TRUE;
    GObject *widget = g_value_get_object(&values[0]);
    GObject *popup = g_value_get_object(&values[1]);
    if (!GTK_IS_MENU_SHELL(popup) || !enabled()) return TRUE; /* touch popovers stay as they are */
    char *text = selected_text(widget);
    if (!text || !*g_strstrip(text)) {
        g_free(text);
        return TRUE;
    }
    GtkWidget *sep = gtk_separator_menu_item_new();
    GtkWidget *item = gtk_menu_item_new_with_mnemonic("_Translate");
    g_object_set_data_full(G_OBJECT(item), "stillo-text", text, g_free);
    g_signal_connect(item, "activate", G_CALLBACK(translate), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(popup), sep);
    gtk_menu_shell_append(GTK_MENU_SHELL(popup), item);
    gtk_widget_show(sep);
    gtk_widget_show(item);
    return TRUE;
}

static void hook(GType type) {
    g_type_class_unref(g_type_class_ref(type)); /* the signal exists once the class does */
    guint id = g_signal_lookup("populate-popup", type);
    if (id) g_signal_add_emission_hook(id, 0, populate_popup, NULL, NULL);
}

G_MODULE_EXPORT void gtk_module_init(gint *argc, gchar ***argv);
G_MODULE_EXPORT void gtk_module_init(gint *argc, gchar ***argv) {
    (void)argc;
    (void)argv;
    hook(GTK_TYPE_ENTRY);
    hook(GTK_TYPE_TEXT_VIEW);
    hook(GTK_TYPE_LABEL);
}

G_MODULE_EXPORT const char *g_module_check_init(GModule *module);
G_MODULE_EXPORT const char *g_module_check_init(GModule *module) {
    g_module_make_resident(module); /* the hooks stay for the app's lifetime */
    return NULL;
}
