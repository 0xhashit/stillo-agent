/* stillo-agent: the overlay window, the bridge between its web view and the agent, and the small D-Bus
 * interface Settings > Agent uses.
 *
 *   stillo-agent            start in the background (the overlay stays hidden)
 *   stillo-agent --toggle   show or hide the overlay (double Shift runs this)
 *   stillo-agent --window   open it as an ordinary app window (the app library's launcher)
 *   stillo-agent --show / --hide
 *   stillo-agent --mcp SOCKET RUN TOKEN   the MCP server Claude Code starts (mcp.c) */
#include "agent.h"
#include <gtk/gtk.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <webkit2/webkit2.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#include <gtk-layer-shell.h>
#endif

int mcp_main(const char *socket, const char *run, const char *token);

static GtkApplication *app;
static GtkWidget *window;   /* the window that holds the web view now: the overlay or the app window */
static GtkWidget *overlay;  /* double Shift: a layer surface on Stillo's Wayland session, else a floating window */
static GtkWidget *app_window;
typedef enum { MODE_OVERLAY, MODE_APP } Mode;
static Mode mode = MODE_OVERLAY;
static gint64 shown_at;      /* when the overlay last appeared, so the focus change of showing it is not a loss */
static gboolean dialog_open; /* our own folder chooser has the focus */
static WebKitWebView *view;
static gboolean page_ready;
static GPtrArray *queued; /* events sent before the page was ready */
static gboolean layer;    /* the overlay is a full-screen layer surface (Wayland) */
static char *current_conv;
static GDBusConnection *bus;
static guint settings_object;

/* ---------------------------------------------------------------- C -> JS */

static void eval(const char *script) {
    webkit_web_view_evaluate_javascript(view, script, -1, NULL, NULL, NULL, NULL, NULL);
}

static void emit_settings_signal(JsonObject *event);

void ui_send(JsonObject *event) {
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, event);
    char *json = aj_to_string(n, FALSE);
    json_node_unref(n);
    if (!page_ready) {
        if (!queued) queued = g_ptr_array_new_with_free_func(g_free);
        g_ptr_array_add(queued, json);
        return;
    }
    char *script = g_strdup_printf("window.agentReceive && window.agentReceive(%s)", json);
    eval(script);
    g_free(script);
    g_free(json);
}

void ui_event(const char *type, const char *first, ...) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", type);
    va_list ap;
    va_start(ap, first);
    for (const char *key = first; key; key = va_arg(ap, const char *)) {
        const char *value = va_arg(ap, const char *);
        json_object_set_string_member(e, key, value ? value : "");
    }
    va_end(ap);
    ui_send(e);
}

void ui_refresh_index(void) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "index");
    json_object_set_member(e, "index", store_index_json());
    ui_send(e);
}

void ui_conversation_changed(Conversation *c) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "conversation");
    json_object_set_member(e, "conversation", store_conversation_json(c));
    ui_send(e);
}

void ui_ask_approval(AgentRun *run, const char *id, const char *kind, const char *title, const char *detail,
                     const char *pattern) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "approval");
    json_object_set_string_member(e, "conv", run->conv->id);
    json_object_set_string_member(e, "run", run->id);
    json_object_set_string_member(e, "id", id);
    json_object_set_string_member(e, "kind", kind);
    json_object_set_string_member(e, "title", title ? title : "");
    json_object_set_string_member(e, "detail", detail ? detail : "");
    if (pattern) json_object_set_string_member(e, "pattern", pattern);
    ui_send(e);
}

static JsonNode *providers_summary(void) {
    JsonNode *n = providers_to_json();
    JsonObject *o = json_node_get_object(n);
    Provider *cur = provider_current();
    if (cur) json_object_set_string_member(o, "current", cur->id);
    JsonArray *list = aj_arr(o, "providers");
    for (guint i = 0; list && i < json_array_get_length(list); i++) {
        JsonObject *e = json_array_get_object_element(list, i);
        char *why = NULL;
        json_object_set_boolean_member(e, "ready", provider_ready(provider_find(aj_str(e, "id")), &why));
        if (why) json_object_set_string_member(e, "why", why);
        g_free(why);
    }
    return n;
}

static void send_providers(void) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "providers");
    json_object_set_member(e, "providers", providers_summary());
    ui_send(e);
}

static gboolean dark_theme(void) {
    GSettingsSchemaSource *src = g_settings_schema_source_get_default();
    GSettingsSchema *schema = src ? g_settings_schema_source_lookup(src, "org.gnome.desktop.interface", TRUE) : NULL;
    gboolean dark = FALSE;
    if (schema) {
        GSettings *s = g_settings_new("org.gnome.desktop.interface");
        if (g_settings_schema_has_key(schema, "color-scheme")) {
            char *scheme = g_settings_get_string(s, "color-scheme");
            dark = g_strcmp0(scheme, "prefer-dark") == 0;
            g_free(scheme);
        }
        g_object_unref(s);
        g_settings_schema_unref(schema);
    }
    return dark;
}

static void send_theme(void) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "theme");
    json_object_set_boolean_member(e, "dark", dark_theme());
    json_object_set_boolean_member(e, "layer", layer && mode == MODE_OVERLAY);
    json_object_set_string_member(e, "mode", mode == MODE_APP ? "app" : "overlay");
    GtkSettings *gs = gtk_settings_get_default();
    char *font = NULL;
    g_object_get(gs, "gtk-font-name", &font, NULL);
    if (font) {
        PangoFontDescription *d = pango_font_description_from_string(font);
        json_object_set_string_member(e, "font", pango_font_description_get_family(d) ? pango_font_description_get_family(d) : "Inter");
        pango_font_description_free(d);
        g_free(font);
    }
    GSettings *s = agent_settings();
    json_object_set_boolean_member(e, "reduce_motion", s ? !g_settings_get_boolean(s, "animations") : FALSE);
    ui_send(e);
}

static void send_status(void) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "status");
    char *why = NULL;
    json_object_set_boolean_member(e, "voice", voice_available(&why));
    if (why) json_object_set_string_member(e, "voice_why", why);
    g_free(why);
    json_object_set_member(e, "vm", vm_status_json());
    json_object_set_member(e, "rules", rules_json());
    ui_send(e);
}

/* ---------------------------------------------------------------- showing and hiding */

static GdkMonitor *pointer_monitor(void) {
    GdkDisplay *display = gdk_display_get_default();
    GdkSeat *seat = gdk_display_get_default_seat(display);
    GdkDevice *pointer = seat ? gdk_seat_get_pointer(seat) : NULL;
    int x = 0, y = 0;
    if (pointer) gdk_device_get_position(pointer, NULL, &x, &y);
    GdkMonitor *m = gdk_display_get_monitor_at_point(display, x, y);
    return m ? m : gdk_display_get_primary_monitor(display);
}

gboolean ui_visible(void) { return window && gtk_widget_get_visible(window); }

static void build_app_window(void);
static void set_panel_rect(JsonObject *m);
static void use_mode(Mode m);
static void present(void);

/* What the page needs when it appears: the mode, how double Shift opens (compact bar or full chat) and the
 * chats that finished while it was hidden. */
static void send_shown(void) {
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "shown");
    json_object_set_string_member(e, "mode", mode == MODE_APP ? "app" : "overlay");
    GSettings *s = agent_settings();
    char *style = s ? g_settings_get_string(s, "overlay-style") : g_strdup("compact");
    json_object_set_string_member(e, "style", style);
    g_free(style);
    json_object_set_member(e, "away", away_json());
    char *lang = translate_language();
    json_object_set_string_member(e, "translate_to", lang);
    g_free(lang);
    json_object_set_boolean_member(e, "images", images_ready(NULL));
    ui_send(e);
}

/* ---------------------------------------------------------------- the selection and quick answers
 *
 * When the overlay opens, the text selected in the app the person came from (the primary selection) is
 * offered with Explain, Rewrite, Translate and Summarize. Stillo's compositor gives the overlay the keyboard
 * as it maps, so the selection offer reaches it a moment later. The text stays here until an action is
 * picked. A request from the right-click Translate item or the Translate shortcut waits for the same moment. */
static char *pending_action; /* run this on the selection (or pending_text) once it is read */
static char *pending_text;
static char *last_offered;   /* the selection shown last time: an old selection is not offered again */
static guint selection_timer;

static void selection_read(GtkClipboard *clip, const char *text, gpointer data) {
    (void)clip;
    (void)data;
    char *t = text ? g_strstrip(g_strdup(text)) : NULL;
    if (t && g_utf8_strlen(t, -1) > 20000) *g_utf8_offset_to_pointer(t, 20000) = 0;
    if (pending_action) {
        const char *use = pending_text ? pending_text : t;
        JsonObject *e = json_object_new();
        json_object_set_string_member(e, "type", "quick_request");
        json_object_set_string_member(e, "action", pending_action);
        json_object_set_string_member(e, "text", use ? use : "");
        ui_send(e);
        if (use && *use) quick_start(pending_action, use);
        g_clear_pointer(&pending_action, g_free);
        g_clear_pointer(&pending_text, g_free);
    } else {
        GSettings *s = agent_settings();
        gboolean offer = (!s || g_settings_get_boolean(s, "selection-actions")) && t && *t &&
                         g_strcmp0(t, last_offered) != 0;
        if (offer) {
            g_free(last_offered);
            last_offered = g_strdup(t);
            ui_event("selection", "text", t, NULL);
        }
    }
    g_free(t);
}

static gboolean read_selection(gpointer data) {
    (void)data;
    selection_timer = 0;
    if (!ui_visible()) return G_SOURCE_REMOVE;
    if (pending_action && pending_text) selection_read(NULL, NULL, NULL);
    else gtk_clipboard_request_text(gtk_clipboard_get(GDK_SELECTION_PRIMARY), selection_read, NULL);
    return G_SOURCE_REMOVE;
}

static void read_selection_soon(void) {
    if (selection_timer) g_source_remove(selection_timer);
    selection_timer = g_timeout_add(140, read_selection, NULL);
}

/* Opens the compact bar and runs a quick action: on text, or on the selection when text is NULL. */
static void quick_request(const char *action, const char *text) {
    g_free(pending_action);
    g_free(pending_text);
    pending_action = g_strdup(action);
    pending_text = text && *text ? g_strdup(text) : NULL;
    if (app_window && gtk_widget_get_visible(app_window)) {
        use_mode(MODE_APP);
        present();
        read_selection_soon();
    } else {
        use_mode(MODE_OVERLAY);
        present();
    }
}

/* ---------------------------------------------------------------- generated images: save and copy */

static char *image_path(const char *name) {
    if (!images_valid_name(name)) return NULL;
    char *dir = images_dir();
    char *path = g_build_filename(dir, name, NULL);
    g_free(dir);
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) g_clear_pointer(&path, g_free);
    return path;
}

static void image_saved(GtkNativeDialog *dialog, int response, gpointer data) {
    char *from = data;
    if (response == GTK_RESPONSE_ACCEPT) {
        GFile *to = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog));
        GFile *src = g_file_new_for_path(from);
        GError *error = NULL;
        if (!g_file_copy(src, to, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &error)) {
            ui_event("toast", "text", error->message, NULL);
            g_error_free(error);
        } else ui_event("toast", "text", "Image saved", NULL);
        g_object_unref(src);
        g_object_unref(to);
    }
    dialog_open = FALSE;
    g_free(from);
    g_object_unref(dialog);
}

static void image_save(const char *name) {
    char *path = image_path(name);
    if (!path) return;
    GtkFileChooserNative *d = gtk_file_chooser_native_new("Save Image", GTK_WINDOW(window),
                                                          GTK_FILE_CHOOSER_ACTION_SAVE, "_Save", "_Cancel");
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d), TRUE);
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    if (pictures) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d), pictures);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), name);
    dialog_open = TRUE;
    g_signal_connect(d, "response", G_CALLBACK(image_saved), path);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(d));
}

static void image_copy(const char *name) {
    char *path = image_path(name);
    if (!path) return;
    GError *error = NULL;
    GdkPixbuf *pix = gdk_pixbuf_new_from_file(path, &error);
    if (pix) {
        gtk_clipboard_set_image(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), pix);
        g_object_unref(pix);
        ui_event("toast", "text", "Image copied", NULL);
    } else {
        ui_event("toast", "text", error->message, NULL);
        g_error_free(error);
    }
    g_free(path);
}

/* Moves the web view into the window of the mode: one page, one state, two ways to look at it. */
static void use_mode(Mode m) {
    if (m == MODE_APP && !app_window) build_app_window();
    GtkWidget *target = m == MODE_APP ? app_window : overlay;
    GtkWidget *other = m == MODE_APP ? overlay : app_window;
    if (other && gtk_widget_get_visible(other)) {
        if (other == window) ui_event("hidden", NULL, NULL);
        gtk_widget_hide(other);
    }
    GtkWidget *parent = gtk_widget_get_parent(GTK_WIDGET(view));
    if (parent != target) {
        g_object_ref(view);
        if (parent) gtk_container_remove(GTK_CONTAINER(parent), GTK_WIDGET(view));
        gtk_container_add(GTK_CONTAINER(target), GTK_WIDGET(view));
        g_object_unref(view);
    }
    window = target;
    mode = m;
    if (page_ready) send_theme();
}

static void present(void) {
    if (mode == MODE_OVERLAY) {
#ifdef GDK_WINDOWING_WAYLAND
        if (layer) {
            GdkMonitor *m = pointer_monitor();
            if (m) gtk_layer_set_monitor(GTK_WINDOW(window), m);
        }
#endif
        if (!layer) {
            GdkMonitor *m = pointer_monitor();
            if (m) {
                GdkRectangle area;
                gdk_monitor_get_workarea(m, &area);
                int w = MIN(1100, area.width - 80), h = MIN(780, area.height - 80);
                gtk_window_resize(GTK_WINDOW(window), w, h);
                gtk_window_move(GTK_WINDOW(window), area.x + (area.width - w) / 2, area.y + (area.height - h) / 2);
            }
        }
        shown_at = g_get_monotonic_time();
    }
    gtk_widget_show(window);
    gtk_window_present_with_time(GTK_WINDOW(window), GDK_CURRENT_TIME);
    gtk_widget_grab_focus(GTK_WIDGET(view));
    send_shown();
    if (mode == MODE_OVERLAY) read_selection_soon();
}

/* Shows the agent where it is now: the app window when that is open, else the overlay. */
void ui_show(void) {
    if (!overlay) return;
    use_mode(app_window && gtk_widget_get_visible(app_window) ? MODE_APP : MODE_OVERLAY);
    present();
}

static void show_app(void) {
    if (!overlay) return;
    use_mode(MODE_APP);
    present();
}

void ui_hide(void) {
    if (!window || !gtk_widget_get_visible(window)) return;
    ui_event("hidden", NULL, NULL);
    gtk_widget_hide(window);
}

static void open_chat_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action;
    (void)data;
    const char *id = g_variant_get_string(param, NULL);
    if (store_conversation(id)) {
        g_free(current_conv);
        current_conv = g_strdup(id);
        ui_conversation_changed(store_conversation(id));
    }
    ui_show();
}

void ui_notify_done(Conversation *c, const char *error) {
    if (!c) return;
    GNotification *n = g_notification_new(error ? "The agent stopped" : "The agent replied");
    g_notification_set_body(n, error ? error : (c->title ? c->title : "Your chat"));
    GIcon *icon = g_themed_icon_new("org.stillo.Agent");
    g_notification_set_icon(n, icon);
    g_object_unref(icon);
    g_notification_set_default_action_and_target(n, "app.open-chat", "s", c->id);
    g_application_send_notification(G_APPLICATION(app), "reply", n);
    g_object_unref(n);
}

static void toggle(void) {
    if (mode == MODE_OVERLAY && ui_visible()) ui_hide();
    else if (app_window && gtk_widget_get_visible(app_window)) show_app(); /* the open window comes forward */
    else {
        use_mode(MODE_OVERLAY);
        present();
    }
}

/* ---------------------------------------------------------------- JS -> C */

static Conversation *conv_for(JsonObject *m, gboolean create) {
    Conversation *c = store_conversation(aj_str(m, "conv"));
    if (!c && create) {
        c = store_new_conversation(aj_str(m, "project"));
        g_free(current_conv);
        current_conv = g_strdup(c->id);
    }
    return c;
}

static void screen_done(const char *png, const char *error, gpointer data) {
    (void)data;
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "screen");
    if (png) json_object_set_string_member(e, "data", png);
    if (error) json_object_set_string_member(e, "error", error);
    ui_send(e);
}

static void voice_text(const char *text, gboolean final, gpointer data) {
    (void)data;
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "voice");
    if (text) json_object_set_string_member(e, "text", text);
    json_object_set_boolean_member(e, "final", final);
    json_object_set_boolean_member(e, "ended", text == NULL);
    ui_send(e);
}

/* The live view of the VM: screenshots while the panel is open. */
static guint live_timer;
static gboolean live_busy;

static void live_frame(JsonObject *result, const char *error, gpointer data) {
    (void)data;
    live_busy = FALSE;
    if (!result || !aj_str(result, "data")) {
        if (error) ui_event("vm_frame_error", "error", error, NULL);
        return;
    }
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "vm_frame");
    json_object_set_string_member(e, "data", aj_str(result, "data"));
    ui_send(e);
}

static gboolean live_tick(gpointer data) {
    (void)data;
    if (!ui_visible()) return G_SOURCE_CONTINUE;
    if (live_busy || !vm_running()) return G_SOURCE_CONTINUE;
    live_busy = TRUE;
    JsonObject *req = json_object_new();
    json_object_set_string_member(req, "action", "desktop.screenshot");
    vm_control(req, NULL, live_frame, NULL);
    json_object_unref(req);
    return G_SOURCE_CONTINUE;
}

static void vm_started(gboolean ok, const char *error, gpointer data) {
    (void)data;
    (void)ok;
    (void)error;
    send_status();
}

static void vm_input_done(JsonObject *result, const char *error, gpointer data) {
    (void)result;
    (void)data;
    if (error) ui_event("vm_frame_error", "error", error, NULL);
    else live_tick(NULL);
}

static void folder_chosen(GtkNativeDialog *dialog, int response, gpointer data) {
    (void)data;
    dialog_open = FALSE;
    if (response == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        ui_event("folder", "path", path ? path : "", NULL);
        g_free(path);
    }
    g_object_unref(dialog);
}

static void models_fetched(Provider *p, char **models, const char *error, gpointer data) {
    (void)p;
    (void)models;
    (void)data;
    if (error) ui_event("notice", "text", error, NULL);
    send_providers();
}

static void handle(JsonObject *m) {
    const char *type = aj_str(m, "type");
    if (!type) return;
    if (g_strcmp0(type, "ready") == 0) {
        page_ready = TRUE;
        for (guint i = 0; queued && i < queued->len; i++) {
            char *script = g_strdup_printf("window.agentReceive && window.agentReceive(%s)", (char *)queued->pdata[i]);
            eval(script);
            g_free(script);
        }
        g_clear_pointer(&queued, g_ptr_array_unref);
        send_theme();
        send_providers();
        send_status();
        ui_refresh_index();
        Conversation *c = store_conversation(current_conv);
        if (c) ui_conversation_changed(c);
        if (ui_visible()) send_shown();
    } else if (g_strcmp0(type, "hide") == 0) {
        ui_hide();
    } else if (g_strcmp0(type, "panel_rect") == 0) {
        set_panel_rect(m);
    } else if (g_strcmp0(type, "open_window") == 0) {
        show_app();
    } else if (g_strcmp0(type, "move_window") == 0) {
        if (mode == MODE_APP && app_window) {
            GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
            GdkDevice *pointer = seat ? gdk_seat_get_pointer(seat) : NULL;
            int x = 0, y = 0;
            if (pointer) gdk_device_get_position(pointer, NULL, &x, &y);
            gtk_window_begin_move_drag(GTK_WINDOW(app_window), 1, x, y, gtk_get_current_event_time());
        }
    } else if (g_strcmp0(type, "minimize_window") == 0) {
        if (mode == MODE_APP && app_window) gtk_window_iconify(GTK_WINDOW(app_window));
    } else if (g_strcmp0(type, "maximize_window") == 0) {
        if (mode == MODE_APP && app_window) {
            if (gtk_window_is_maximized(GTK_WINDOW(app_window))) gtk_window_unmaximize(GTK_WINDOW(app_window));
            else gtk_window_maximize(GTK_WINDOW(app_window));
        }
    } else if (g_strcmp0(type, "new_chat") == 0) {
        g_clear_pointer(&current_conv, g_free);
        ui_event("cleared", "project", aj_str(m, "project"), NULL);
    } else if (g_strcmp0(type, "open") == 0) {
        Conversation *c = conv_for(m, FALSE);
        if (c) {
            g_free(current_conv);
            current_conv = g_strdup(c->id);
            ui_conversation_changed(c);
        }
    } else if (g_strcmp0(type, "send") == 0) {
        Conversation *c = conv_for(m, TRUE);
        if (aj_str(m, "provider")) {
            g_free(c->provider);
            c->provider = g_strdup(aj_str(m, "provider"));
            g_free(c->model);
            c->model = g_strdup(aj_str(m, "model"));
        }
        JsonArray *images = json_array_new();
        JsonArray *in = aj_arr(m, "images");
        for (guint i = 0; in && i < json_array_get_length(in); i++) {
            JsonObject *img = json_array_get_object_element(in, i);
            if (!aj_str(img, "data")) continue;
            JsonObject *b = json_object_new();
            json_object_set_string_member(b, "type", "image");
            JsonObject *src = json_object_new();
            json_object_set_string_member(src, "type", "base64");
            json_object_set_string_member(src, "media_type", aj_str(img, "media_type") ? aj_str(img, "media_type") : "image/png");
            json_object_set_string_member(src, "data", aj_str(img, "data"));
            json_object_set_object_member(b, "source", src);
            json_array_add_object_element(images, b);
        }
        gboolean fresh = json_array_get_length(c->messages) == 0;
        run_send_hinted(c, aj_str(m, "text"), images, aj_bool(m, "make_image", FALSE) ?
                        "The person used the image button: create the picture they describe with generate_image." : NULL);
        json_array_unref(images);
        if (fresh) ui_conversation_changed(c);
        else {
            JsonObject *e = json_object_new();
            json_object_set_string_member(e, "type", "user_message");
            json_object_set_string_member(e, "conv", c->id);
            guint n = json_array_get_length(c->messages);
            if (n) json_object_set_object_member(e, "message", aj_object_copy(json_array_get_object_element(c->messages, n - 1)));
            ui_send(e);
        }
    } else if (g_strcmp0(type, "quick") == 0) {
        quick_start(aj_str(m, "action"), aj_str(m, "text"));
    } else if (g_strcmp0(type, "quick_stop") == 0) {
        quick_stop();
    } else if (g_strcmp0(type, "quick_to_chat") == 0) {
        quick_to_chat();
    } else if (g_strcmp0(type, "away_seen") == 0) {
        away_clear();
    } else if (g_strcmp0(type, "image_save") == 0) {
        image_save(aj_str(m, "file"));
    } else if (g_strcmp0(type, "image_copy") == 0) {
        image_copy(aj_str(m, "file"));
    } else if (g_strcmp0(type, "selection_dismissed") == 0) {
        /* last_offered keeps it from coming back */
    } else if (g_strcmp0(type, "rewind") == 0) {
        Conversation *c = conv_for(m, FALSE);
        if (c && run_rewind(c, (guint)aj_int(m, "index", 0), aj_str(m, "text"))) ui_conversation_changed(c);
    } else if (g_strcmp0(type, "stop") == 0) {
        run_stop(conv_for(m, FALSE));
    } else if (g_strcmp0(type, "approve") == 0) {
        const char *decision = aj_str(m, "decision");
        const char *kind = aj_str(m, "kind");
        if (g_strcmp0(decision, "always") == 0 && g_strcmp0(kind, "url") == 0) rules_allow_site(aj_str(m, "pattern"));
        if (g_strcmp0(decision, "always") == 0 && g_strcmp0(kind, "desktop") == 0 && aj_str(m, "conv"))
            input_trust(aj_str(m, "conv"), aj_str(m, "pattern"));
        run_approval_answer(aj_str(m, "id"), decision, g_strcmp0(kind, "command") == 0 ? aj_str(m, "pattern") : NULL);
        send_status();
    } else if (g_strcmp0(type, "delete") == 0) {
        Conversation *c = conv_for(m, FALSE);
        if (c && !run_busy(c)) {
            if (g_strcmp0(current_conv, c->id) == 0) g_clear_pointer(&current_conv, g_free);
            store_delete_conversation(c->id);
            ui_refresh_index();
        }
    } else if (g_strcmp0(type, "rename") == 0) {
        Conversation *c = conv_for(m, FALSE);
        if (c && aj_str(m, "title") && *aj_str(m, "title")) {
            g_free(c->title);
            c->title = g_strdup(aj_str(m, "title"));
            store_save_conversation(c);
            ui_refresh_index();
        }
    } else if (g_strcmp0(type, "move") == 0) {
        Conversation *c = conv_for(m, FALSE);
        if (c) {
            g_free(c->project);
            c->project = g_strdup(aj_str(m, "project") && *aj_str(m, "project") ? aj_str(m, "project") : NULL);
            store_save_conversation(c);
            ui_refresh_index();
        }
    } else if (g_strcmp0(type, "set_model") == 0) {
        Conversation *c = conv_for(m, FALSE);
        if (c) {
            g_free(c->provider);
            c->provider = g_strdup(aj_str(m, "provider"));
            g_free(c->model);
            c->model = g_strdup(aj_str(m, "model"));
            store_save_conversation(c);
        }
        provider_set_current(aj_str(m, "provider"), aj_str(m, "model"));
        send_providers();
    } else if (g_strcmp0(type, "fetch_models") == 0) {
        Provider *p = provider_find(aj_str(m, "provider"));
        if (p) provider_fetch_models(p, models_fetched, NULL);
    } else if (g_strcmp0(type, "project_save") == 0) {
        Project *p = store_save_project(aj_str(m, "id"), aj_str(m, "name"), aj_str(m, "folder"), aj_str(m, "instructions"));
        ui_refresh_index();
        ui_event("project_saved", "id", p->id, NULL);
    } else if (g_strcmp0(type, "project_delete") == 0) {
        store_delete_project(aj_str(m, "id"));
        ui_refresh_index();
    } else if (g_strcmp0(type, "pick_folder") == 0) {
        GtkFileChooserNative *d = gtk_file_chooser_native_new("Project folder", GTK_WINDOW(window),
                                                              GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Choose", "Cancel");
        g_signal_connect(d, "response", G_CALLBACK(folder_chosen), NULL);
        dialog_open = TRUE;
        gtk_native_dialog_show(GTK_NATIVE_DIALOG(d));
    } else if (g_strcmp0(type, "search") == 0) {
        GPtrArray *hits = store_search(aj_str(m, "query"));
        JsonObject *e = json_object_new();
        json_object_set_string_member(e, "type", "search_results");
        json_object_set_string_member(e, "query", aj_str(m, "query") ? aj_str(m, "query") : "");
        JsonArray *ids = json_array_new();
        for (guint i = 0; i < hits->len; i++) json_array_add_string_element(ids, ((Conversation *)hits->pdata[i])->id);
        json_object_set_array_member(e, "ids", ids);
        g_ptr_array_unref(hits);
        ui_send(e);
    } else if (g_strcmp0(type, "screen") == 0) {
        context_capture_screen(screen_done, NULL);
    } else if (g_strcmp0(type, "voice_start") == 0) {
        char *why = NULL;
        if (voice_available(&why)) voice_start(voice_text, NULL);
        else ui_event("notice", "text", why, NULL);
        g_free(why);
    } else if (g_strcmp0(type, "voice_stop") == 0) {
        voice_stop();
    } else if (g_strcmp0(type, "vm_start") == 0) {
        vm_start(vm_started, NULL);
    } else if (g_strcmp0(type, "vm_stop") == 0) {
        vm_stop();
    } else if (g_strcmp0(type, "vm_viewer") == 0) {
        vm_open_viewer();
    } else if (g_strcmp0(type, "vm_view") == 0) {
        gboolean on = aj_bool(m, "on", FALSE);
        if (on && !live_timer) {
            live_timer = g_timeout_add(700, live_tick, NULL);
            live_tick(NULL);
        } else if (!on && live_timer) {
            g_source_remove(live_timer);
            live_timer = 0;
        }
    } else if (g_str_has_prefix(type, "vm_input")) {
        /* The person's own clicks and keys in the live view. */
        JsonObject *req = json_object_new();
        const char *action = aj_str(m, "action");
        static const char *const allowed[] = {"desktop.click", "desktop.move", "desktop.type", "desktop.key",
                                              "desktop.scroll", NULL};
        if (action && g_strv_contains(allowed, action)) {
            GList *members = json_object_get_members(m);
            for (GList *l = members; l; l = l->next)
                if (g_strcmp0(l->data, "type") != 0)
                    json_object_set_member(req, l->data, json_node_copy(json_object_get_member(m, l->data)));
            g_list_free(members);
            vm_control(req, NULL, vm_input_done, NULL);
        }
        json_object_unref(req);
    } else if (g_strcmp0(type, "open_settings") == 0) {
        const char *argv[] = {"stillo-settings", "--page", "agent", NULL};
        g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
        ui_hide();
    } else if (g_strcmp0(type, "open_url") == 0) {
        const char *url = aj_str(m, "url");
        if (url && (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://") || g_str_has_prefix(url, "mailto:"))) {
            g_app_info_launch_default_for_uri(url, NULL, NULL);
            ui_hide();
        }
    } else if (g_strcmp0(type, "copy") == 0) {
        GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_text(cb, aj_str(m, "text") ? aj_str(m, "text") : "", -1);
        gtk_clipboard_store(cb);
    } else if (g_strcmp0(type, "status") == 0) {
        send_status();
        send_providers();
    }
}

static void script_message(WebKitUserContentManager *ucm, WebKitJavascriptResult *result, gpointer data) {
    (void)ucm;
    (void)data;
    JSCValue *value = webkit_javascript_result_get_js_value(result);
    char *json = jsc_value_to_json(value, 0);
    JsonNode *n = json ? aj_parse(json, -1, NULL) : NULL;
    if (n && JSON_NODE_HOLDS_OBJECT(n)) handle(json_node_get_object(n));
    if (n) json_node_unref(n);
    g_free(json);
}

/* Only the app's own page loads in the view; links open in the person's browser. */
static gboolean decide_policy(WebKitWebView *v, WebKitPolicyDecision *decision, WebKitPolicyDecisionType type, gpointer data) {
    (void)v;
    (void)data;
    if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION)
        return FALSE;
    WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision));
    const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
    if (uri && g_str_has_prefix(uri, "stillo-agent://app/") && type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION)
        return FALSE;
    webkit_policy_decision_ignore(decision);
    if (uri && (g_str_has_prefix(uri, "https://") || g_str_has_prefix(uri, "http://")) &&
        webkit_navigation_action_is_user_gesture(action)) {
        g_app_info_launch_default_for_uri(uri, NULL, NULL);
        ui_hide();
    }
    return TRUE;
}

/* The page and its files come from the app's own resources (or STILLO_AGENT_UI, a folder, while developing),
 * served in this process under stillo-agent://app/. Nothing else can be loaded. */
static void debug_size(GtkWidget *w, GdkRectangle *a, gpointer data) {
    (void)w;
    (void)data;
    g_message("window allocation %dx%d at %d,%d", a->width, a->height, a->x, a->y);
}

static void serve_ui(WebKitURISchemeRequest *request, gpointer data) {
    (void)data;
    const char *path = webkit_uri_scheme_request_get_path(request);
    GBytes *bytes = NULL;
    GError *error = NULL;
    const char *image = path && g_str_has_prefix(path, "/images/") ? path + 8 : NULL;
    char *image_file = image ? image_path(image) : NULL;
    if (image) {
        char *text = NULL;
        gsize len = 0;
        if (image_file && g_file_get_contents(image_file, &text, &len, &error)) bytes = g_bytes_new_take(text, len);
        else if (!error) error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No such image");
    } else if (!path || strstr(path, "..") || !g_regex_match_simple("^/[a-z0-9_-]+\\.(html|css|js|svg)$", path, 0, 0)) {
        error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Not part of the agent's page");
    } else {
        const char *dev = g_getenv("STILLO_AGENT_UI");
        if (dev && *dev) {
            char *file = g_build_filename(dev, path, NULL);
            char *text = NULL;
            gsize len = 0;
            if (g_file_get_contents(file, &text, &len, &error)) bytes = g_bytes_new_take(text, len);
            g_free(file);
        } else {
            char *res = g_strconcat("/org/stillo/Agent/ui", path, NULL);
            bytes = g_resources_lookup_data(res, G_RESOURCE_LOOKUP_FLAGS_NONE, &error);
            g_free(res);
        }
    }
    g_free(image_file);
    if (!bytes) {
        webkit_uri_scheme_request_finish_error(request, error);
        g_error_free(error);
        return;
    }
    const char *type = image ? (g_str_has_suffix(path, ".png") ? "image/png" : g_str_has_suffix(path, ".jpg") ? "image/jpeg" : "image/webp")
                     : g_str_has_suffix(path, ".html") ? "text/html" : g_str_has_suffix(path, ".css") ? "text/css"
                     : g_str_has_suffix(path, ".js") ? "text/javascript" : "image/svg+xml";
    GInputStream *in = g_memory_input_stream_new_from_bytes(bytes);
    webkit_uri_scheme_request_finish(request, in, (gint64)g_bytes_get_size(bytes), type);
    g_object_unref(in);
    g_bytes_unref(bytes);
}

static gboolean no_context_menu(WebKitWebView *v, WebKitContextMenu *menu, GdkEvent *event, WebKitHitTestResult *hit,
                                gpointer data) {
    (void)v;
    (void)event;
    (void)hit;
    (void)data;
    /* Keep Copy and Paste; leave out Reload, Back and Inspect. */
    GList *items = g_list_copy(webkit_context_menu_get_items(menu));
    for (GList *l = items; l; l = l->next) {
        WebKitContextMenuAction a = webkit_context_menu_item_get_stock_action(l->data);
        if (a != WEBKIT_CONTEXT_MENU_ACTION_COPY && a != WEBKIT_CONTEXT_MENU_ACTION_PASTE &&
            a != WEBKIT_CONTEXT_MENU_ACTION_CUT && a != WEBKIT_CONTEXT_MENU_ACTION_SELECT_ALL &&
            a != WEBKIT_CONTEXT_MENU_ACTION_COPY_LINK_TO_CLIPBOARD)
            webkit_context_menu_remove(menu, l->data);
    }
    g_list_free(items);
    return webkit_context_menu_get_n_items(menu) == 0;
}

static void theme_changed(GSettings *s, const char *key, gpointer data) {
    (void)s;
    (void)data;
    if (g_strcmp0(key, "color-scheme") == 0 || g_strcmp0(key, "font-name") == 0) send_theme();
}

/* The overlay goes away when another window gets the focus: a click on a window outside the panel, Alt+Tab,
 * the dock. Checked a moment later, so focus that moves to the agent's own dialog does not count. */
static gboolean focus_check(gpointer data) {
    (void)data;
    if (mode != MODE_OVERLAY || !ui_visible() || dialog_open) return G_SOURCE_REMOVE;
    if (gtk_window_is_active(GTK_WINDOW(overlay))) return G_SOURCE_REMOVE;
    GSettings *s = agent_settings();
    if (!s || g_settings_get_boolean(s, "hide-on-focus-loss")) ui_hide();
    return G_SOURCE_REMOVE;
}

static gboolean focus_out(GtkWidget *w, GdkEvent *e, gpointer data) {
    (void)e;
    (void)data;
    if (w != overlay || g_get_monotonic_time() - shown_at < 300000) return FALSE;
    g_timeout_add(150, focus_check, NULL);
    return FALSE;
}

/* On the layer surface only the panel takes clicks: outside it, they reach the windows underneath. */
static void set_panel_rect(JsonObject *m) {
    if (!layer || !overlay || !gtk_widget_get_realized(overlay)) return;
    cairo_rectangle_int_t r = {(int)aj_int(m, "x", 0), (int)aj_int(m, "y", 0), (int)aj_int(m, "width", 0),
                               (int)aj_int(m, "height", 0)};
    cairo_region_t *region = r.width > 0 && r.height > 0 ? cairo_region_create_rectangle(&r) : NULL;
    gdk_window_input_shape_combine_region(gtk_widget_get_window(overlay), region, 0, 0);
    if (region) cairo_region_destroy(region);
}

static gboolean app_window_closed(GtkWidget *w, GdkEvent *e, gpointer data) {
    (void)e;
    (void)data;
    ui_event("hidden", NULL, NULL);
    gtk_widget_hide(w);
    return TRUE;
}

static gboolean app_window_state(GtkWidget *w, GdkEventWindowState *e, gpointer data) {
    (void)w;
    (void)data;
    if (e->changed_mask & GDK_WINDOW_STATE_MAXIMIZED)
        ui_event("window_state", "maximized", e->new_window_state & GDK_WINDOW_STATE_MAXIMIZED ? "1" : "0", NULL);
    return FALSE;
}

static void build_app_window(void) {
    app_window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(app_window), "Stillo Agent");
    gtk_window_set_icon_name(GTK_WINDOW(app_window), "org.stillo.Agent");
    /* No title bar of GTK's own: the page's header is the title bar (drag to move, double-click to maximize),
     * and the window keeps its shadow and resize edges. */
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(bar, "agent-titlebar");
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, "#agent-titlebar { min-height: 0; padding: 0; margin: 0; border: 0; "
                                         "background: none; box-shadow: none; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(app_window), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    gtk_widget_show(bar);
    gtk_window_set_titlebar(GTK_WINDOW(app_window), bar);
    gtk_window_set_default_size(GTK_WINDOW(app_window), 1180, 800);
    gtk_window_set_position(GTK_WINDOW(app_window), GTK_WIN_POS_CENTER);
    g_signal_connect(app_window, "delete-event", G_CALLBACK(app_window_closed), NULL);
    g_signal_connect(app_window, "window-state-event", G_CALLBACK(app_window_state), NULL);
}

static void build_window(void) {
    overlay = window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Stillo Agent");
    gtk_window_set_icon_name(GTK_WINDOW(window), "org.stillo.Agent");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_DIALOG);
    GdkScreen *screen = gtk_widget_get_screen(window);
    GdkVisual *rgba = gdk_screen_get_rgba_visual(screen);
    if (rgba && gdk_screen_is_composited(screen)) gtk_widget_set_visual(window, rgba);
    gtk_widget_set_app_paintable(window, TRUE);
#ifdef GDK_WINDOWING_WAYLAND
    if (GDK_IS_WAYLAND_DISPLAY(gdk_display_get_default()) && gtk_layer_is_supported()) {
        layer = TRUE;
        gtk_layer_init_for_window(GTK_WINDOW(window));
        gtk_layer_set_namespace(GTK_WINDOW(window), "stillo-agent");
        gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_OVERLAY);
        for (int edge = 0; edge < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; edge++)
            gtk_layer_set_anchor(GTK_WINDOW(window), edge, TRUE);
        gtk_layer_set_exclusive_zone(GTK_WINDOW(window), -1);
        /* On demand, so a click on another window can take the keyboard (and so close the overlay). */
        gtk_layer_set_keyboard_mode(GTK_WINDOW(window), GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    }
#endif
    if (!layer) gtk_window_set_default_size(GTK_WINDOW(window), 1100, 760);
    if (g_getenv("STILLO_AGENT_DEBUG")) g_signal_connect(window, "size-allocate", G_CALLBACK(debug_size), NULL);
    g_signal_connect(window, "focus-out-event", G_CALLBACK(focus_out), NULL);
    g_signal_connect(window, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), NULL);

    WebKitUserContentManager *ucm = webkit_user_content_manager_new();
    webkit_user_content_manager_register_script_message_handler(ucm, "agent");
    g_signal_connect(ucm, "script-message-received::agent", G_CALLBACK(script_message), NULL);
    WebKitWebContext *ctx = webkit_web_context_new_ephemeral();
    webkit_web_context_set_cache_model(ctx, WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER);
    webkit_web_context_register_uri_scheme(ctx, "stillo-agent", serve_ui, NULL, NULL);
    webkit_security_manager_register_uri_scheme_as_secure(webkit_web_context_get_security_manager(ctx), "stillo-agent");
    view = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", ctx, "user-content-manager", ucm, NULL));
    g_object_unref(ctx);
    WebKitSettings *ws = webkit_web_view_get_settings(view);
    webkit_settings_set_enable_developer_extras(ws, g_getenv("STILLO_AGENT_DEBUG") != NULL);
    webkit_settings_set_allow_file_access_from_file_urls(ws, FALSE);
    webkit_settings_set_allow_universal_access_from_file_urls(ws, FALSE);
    webkit_settings_set_enable_javascript_markup(ws, TRUE);
    webkit_settings_set_javascript_can_open_windows_automatically(ws, FALSE);
    webkit_settings_set_enable_webaudio(ws, FALSE);
    webkit_settings_set_enable_media(ws, FALSE);
    webkit_settings_set_enable_back_forward_navigation_gestures(ws, FALSE);
    GdkRGBA clear = {0, 0, 0, 0};
    webkit_web_view_set_background_color(view, &clear);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide_policy), NULL);
    g_signal_connect(view, "context-menu", G_CALLBACK(no_context_menu), NULL);
    gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(view));
    gtk_widget_show(GTK_WIDGET(view));
    webkit_web_view_load_uri(view, "stillo-agent://app/index.html");

    GSettingsSchemaSource *src = g_settings_schema_source_get_default();
    GSettingsSchema *schema = src ? g_settings_schema_source_lookup(src, "org.gnome.desktop.interface", TRUE) : NULL;
    if (schema) {
        GSettings *iface = g_settings_new("org.gnome.desktop.interface");
        g_signal_connect(iface, "changed", G_CALLBACK(theme_changed), NULL);
        g_settings_schema_unref(schema);
    }
}

/* ---------------------------------------------------------------- Settings > Agent over D-Bus */

static const char introspection[] =
    "<node><interface name='org.stillo.Agent.Settings'>"
    "<method name='Call'><arg type='s' name='request' direction='in'/><arg type='s' name='reply' direction='out'/></method>"
    "<signal name='Changed'><arg type='s' name='event'/></signal>"
    "</interface></node>";

static void reply_json(GDBusMethodInvocation *inv, JsonObject *o) {
    char *text = aj_object_to_string(o);
    g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", text));
    g_free(text);
    json_object_unref(o);
}

static void emit_settings_signal(JsonObject *event) {
    if (!bus) {
        json_object_unref(event);
        return;
    }
    char *text = aj_object_to_string(event);
    g_dbus_connection_emit_signal(bus, NULL, "/org/stillo/Agent", "org.stillo.Agent.Settings", "Changed",
                                  g_variant_new("(s)", text), NULL);
    g_free(text);
    json_object_unref(event);
}

static JsonObject *status_object(void) {
    JsonObject *o = json_object_new();
    json_object_set_member(o, "providers", providers_summary());
    char *email = NULL;
    JsonObject *gpt = json_object_new();
    json_object_set_boolean_member(gpt, "signed_in", chatgpt_signed_in(&email));
    if (email) json_object_set_string_member(gpt, "email", email);
    g_free(email);
    json_object_set_object_member(o, "chatgpt", gpt);
    char *claude = g_find_program_in_path("claude");
    json_object_set_boolean_member(o, "claude_cli", claude != NULL);
    g_free(claude);
    char *why = NULL;
    JsonObject *voice = json_object_new();
    json_object_set_boolean_member(voice, "ready", voice_available(&why));
    if (why) json_object_set_string_member(voice, "why", why);
    g_free(why);
    char *parecord = g_find_program_in_path("parecord"), *py = g_find_program_in_path("python3");
    json_object_set_boolean_member(voice, "parecord", parecord != NULL);
    json_object_set_boolean_member(voice, "python", py != NULL);
    g_free(parecord);
    g_free(py);
    json_object_set_object_member(o, "voice", voice);
    json_object_set_member(o, "vm", vm_status_json());
    char *flint = vm_flint_path();
    if (flint) json_object_set_string_member(o, "flint", flint);
    g_free(flint);
    JsonObject *desk = json_object_new();
    gboolean wl = g_getenv("WAYLAND_DISPLAY") != NULL;
    const char *tools[] = {wl ? "grim" : "import", wl ? NULL : "xdotool", NULL};
    for (int i = 0; i < 2; i++) {
        if (!tools[i]) continue;
        char *p = g_find_program_in_path(tools[i]);
        json_object_set_boolean_member(desk, tools[i], p != NULL);
        g_free(p);
    }
    /* On Wayland the agent clicks and types through Stillo's compositor, which offers it only to this program. */
    json_object_set_boolean_member(desk, "control", wl ? wl_input_available() : json_object_get_boolean_member(desk, "xdotool"));
    json_object_set_boolean_member(desk, "wayland", wl);
    json_object_set_object_member(o, "desktop", desk);
    JsonObject *usage = json_object_new();
    GPtrArray *all = providers_all();
    for (guint i = 0; i < all->len; i++) {
        Provider *p = all->pdata[i];
        json_object_set_int_member(usage, p->id, usage_today(p->id));
    }
    json_object_set_object_member(o, "usage_today", usage);
    JsonObject *img = json_object_new();
    char *img_why = NULL;
    json_object_set_boolean_member(img, "ready", images_ready(&img_why));
    if (img_why) json_object_set_string_member(img, "why", img_why);
    g_free(img_why);
    json_object_set_object_member(o, "images", img);
    char *lang = translate_language();
    json_object_set_string_member(o, "translate_to", lang);
    g_free(lang);
    return o;
}

static void signin_done(gboolean ok, const char *message, gpointer data) {
    GDBusMethodInvocation *inv = data;
    JsonObject *o = status_object();
    json_object_set_boolean_member(o, "ok", ok);
    json_object_set_string_member(o, "message", message ? message : "");
    reply_json(inv, o);
    send_providers();
}

static void settings_models(Provider *p, char **models, const char *error, gpointer data) {
    (void)p;
    (void)models;
    GDBusMethodInvocation *inv = data;
    JsonObject *o = status_object();
    json_object_set_boolean_member(o, "ok", error == NULL);
    if (error) json_object_set_string_member(o, "message", error);
    reply_json(inv, o);
    send_providers();
}

static void voice_progress(const char *status, double fraction, gboolean done, gpointer data) {
    (void)data;
    JsonObject *e = json_object_new();
    json_object_set_string_member(e, "type", "voice_install");
    json_object_set_string_member(e, "status", status);
    json_object_set_double_member(e, "fraction", fraction);
    json_object_set_boolean_member(e, "done", done);
    emit_settings_signal(e);
    if (done) send_status();
}

static void doctor_done(JsonNode *checks, gpointer data) {
    GDBusMethodInvocation *inv = data;
    JsonObject *o = status_object();
    json_object_set_member(o, "checks", json_node_copy(checks));
    reply_json(inv, o);
}

static void image_models_done(JsonNode *models, const char *error, gpointer data) {
    JsonObject *o = json_object_new();
    json_object_set_member(o, "models", json_node_copy(models));
    if (error) json_object_set_string_member(o, "message", error);
    reply_json(data, o);
}

static void complete_done(const char *text, const char *error, gpointer data) {
    JsonObject *o = json_object_new();
    json_object_set_string_member(o, "text", text ? text : "");
    if (error) json_object_set_string_member(o, "error", error);
    reply_json(data, o);
}

static void settings_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
                          GVariant *params, GDBusMethodInvocation *inv, gpointer data) {
    (void)c;
    (void)sender;
    (void)path;
    (void)iface;
    (void)method;
    (void)data;
    const char *text = NULL;
    g_variant_get(params, "(&s)", &text);
    JsonNode *n = aj_parse(text, -1, NULL);
    JsonObject *req = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
    const char *op = aj_str(req, "op");
    if (g_strcmp0(op, "set_key") == 0 && aj_str(req, "provider")) {
        GError *error = NULL;
        const char *key = aj_str(req, "key");
        gboolean ok = TRUE;
        if (key && *key) ok = provider_set_secret(aj_str(req, "provider"), key, &error);
        else provider_clear_secret(aj_str(req, "provider"));
        JsonObject *o = status_object();
        json_object_set_boolean_member(o, "ok", ok);
        if (error) json_object_set_string_member(o, "message", error->message);
        g_clear_error(&error);
        reply_json(inv, o);
        send_providers();
    } else if (g_strcmp0(op, "provider") == 0) {
        providers_apply_json(req);
        reply_json(inv, status_object());
        send_providers();
    } else if (g_strcmp0(op, "fetch_models") == 0) {
        Provider *p = provider_find(aj_str(req, "provider"));
        if (p) provider_fetch_models(p, settings_models, inv);
        else reply_json(inv, status_object());
    } else if (g_strcmp0(op, "chatgpt_sign_in") == 0) {
        chatgpt_sign_in(signin_done, inv);
    } else if (g_strcmp0(op, "chatgpt_sign_out") == 0) {
        chatgpt_sign_out();
        reply_json(inv, status_object());
        send_providers();
    } else if (g_strcmp0(op, "voice_install") == 0) {
        voice_install(voice_progress, NULL);
        reply_json(inv, status_object());
    } else if (g_strcmp0(op, "vm_doctor") == 0) {
        vm_doctor(doctor_done, inv);
    } else if (g_strcmp0(op, "vm_start") == 0) {
        vm_start(vm_started, NULL);
        reply_json(inv, status_object());
    } else if (g_strcmp0(op, "vm_stop") == 0) {
        vm_stop();
        reply_json(inv, status_object());
    } else if (g_strcmp0(op, "show") == 0) {
        ui_show();
        reply_json(inv, status_object());
    } else if (g_strcmp0(op, "quick") == 0) {
        /* The right-click Translate item in apps (stillo-agent-gtk module), and Settings' preview. */
        const char *action = aj_str(req, "action");
        if (g_strcmp0(action, "translate") == 0 || g_strcmp0(action, "explain") == 0 ||
            g_strcmp0(action, "rewrite") == 0 || g_strcmp0(action, "summarize") == 0)
            quick_request(action, aj_str(req, "text"));
        reply_json(inv, json_object_new());
    } else if (g_strcmp0(op, "complete") == 0) {
        /* Another app's request, such as Stillo Notes' Summarize: {system, text} -> {text} or {text, error}. */
        quick_complete(aj_str(req, "system"), aj_str(req, "text"), complete_done, inv);
    } else if (g_strcmp0(op, "image_models") == 0) {
        images_models(aj_str(req, "provider"), image_models_done, inv);
    } else {
        reply_json(inv, status_object());
    }
    if (n) json_node_unref(n);
}

static const GDBusInterfaceVTable settings_vtable = {settings_call, NULL, NULL, {0}};

static void dbus_register(GApplication *application) {
    GDBusConnection *connection = g_application_get_dbus_connection(application);
    if (!connection) return;
    bus = g_object_ref(connection);
    GError *error = NULL;
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(introspection, &error);
    if (info) {
        settings_object = g_dbus_connection_register_object(connection, "/org/stillo/Agent", info->interfaces[0],
                                                            &settings_vtable, NULL, NULL, &error);
        g_dbus_node_info_unref(info);
    }
    if (error) {
        g_warning("Settings cannot reach the agent: %s", error->message);
        g_error_free(error);
    }
}

/* ---------------------------------------------------------------- the application */

static GFileMonitor *providers_monitor;

static void providers_file_changed(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer data) {
    (void)m;
    (void)f;
    (void)o;
    (void)data;
    if (e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || e == G_FILE_MONITOR_EVENT_CREATED) {
        providers_load();
        send_providers();
    }
}

static void agent_settings_changed(GSettings *s, const char *key, gpointer data) {
    (void)s;
    (void)key;
    (void)data;
    send_status();
}

static void startup(GApplication *application, gpointer data) {
    (void)data;
    g_application_hold(application); /* keep running while hidden */
    GSimpleAction *open_chat = g_simple_action_new("open-chat", G_VARIANT_TYPE_STRING);
    g_signal_connect(open_chat, "activate", G_CALLBACK(open_chat_action), NULL);
    g_action_map_add_action(G_ACTION_MAP(application), G_ACTION(open_chat));
    g_object_unref(open_chat);
    dbus_register(application);
    store_load();
    providers_load();
    build_window();
    char *dir = agent_config_dir();
    char *path = g_build_filename(dir, "providers.json", NULL);
    GFile *file = g_file_new_for_path(path);
    providers_monitor = g_file_monitor_file(file, G_FILE_MONITOR_NONE, NULL, NULL);
    if (providers_monitor) g_signal_connect(providers_monitor, "changed", G_CALLBACK(providers_file_changed), NULL);
    g_object_unref(file);
    g_free(path);
    g_free(dir);
    GSettings *s = agent_settings();
    if (s) g_signal_connect(s, "changed", G_CALLBACK(agent_settings_changed), NULL);
}

/* The agent keeps running between openings, so after a package upgrade the old program (and its old page and
 * WebKit settings) would stay in use until the next login. When the binary on disk has been replaced and nothing
 * is visible or running, the agent restarts itself as the new program and handles the request there. */
static char *replaced_exe(void) {
    char *link = g_file_read_link("/proc/self/exe", NULL);
    if (!link || !g_str_has_suffix(link, " (deleted)")) {
        g_free(link);
        return NULL;
    }
    link[strlen(link) - strlen(" (deleted)")] = '\0';
    if (!g_file_test(link, G_FILE_TEST_IS_EXECUTABLE)) {
        g_free(link);
        return NULL;
    }
    return link;
}

static gboolean any_run_busy(void) {
    GPtrArray *list = store_conversations();
    gboolean busy = FALSE;
    for (guint i = 0; i < list->len && !busy; i++) busy = run_busy(g_ptr_array_index(list, i));
    g_ptr_array_free(list, TRUE);
    return busy;
}

static char **restart_argv;

static gboolean restart_now(gpointer data) {
    char *exe = data;
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(app));
    if (bus) g_dbus_connection_flush_sync(bus, NULL, NULL); /* let the caller get its reply first */
    g_message("stillo-agent was upgraded; restarting as %s", exe);
    execv(exe, restart_argv);
    g_warning("could not restart stillo-agent: %s", g_strerror(errno));
    g_free(exe);
    g_clear_pointer(&restart_argv, g_strfreev);
    return G_SOURCE_REMOVE;
}

static gboolean restart_if_upgraded(const char *what) {
    if (restart_argv || ui_visible() || dialog_open || any_run_busy()) return restart_argv != NULL;
    char *exe = replaced_exe();
    if (!exe) return FALSE;
    restart_argv = g_new0(char *, 3);
    restart_argv[0] = g_strdup(exe);
    restart_argv[1] = *what ? g_strdup(what) : NULL;
    g_idle_add(restart_now, exe);
    return TRUE;
}

static int command_line(GApplication *application, GApplicationCommandLine *cl, gpointer data) {
    (void)application;
    (void)data;
    int argc = 0;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    const char *what = argc > 1 ? argv[1] : "";
    if (g_strcmp0(what, "--quit") != 0 && g_strcmp0(what, "--hide") != 0 && restart_if_upgraded(what)) {
        g_strfreev(argv);
        return 0;
    }
    if (g_strcmp0(what, "--toggle") == 0) toggle();
    else if (g_strcmp0(what, "--show") == 0) ui_show();
    else if (g_strcmp0(what, "--window") == 0) show_app();
    else if (g_strcmp0(what, "--translate") == 0) quick_request("translate", NULL);
    else if (g_strcmp0(what, "--hide") == 0) ui_hide();
    else if (g_strcmp0(what, "--quit") == 0) g_application_quit(G_APPLICATION(app));
    g_strfreev(argv);
    return 0;
}

static void activate(GApplication *application, gpointer data) {
    (void)application;
    (void)data;
    show_app();
}

int main(int argc, char **argv) {
    if (argc == 5 && strcmp(argv[1], "--mcp") == 0) return mcp_main(argv[2], argv[3], argv[4]);
    if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        printf("Usage: stillo-agent [--toggle | --window | --translate | --show | --hide | --quit]\n"
               "  --translate  translates the selected text into the language set in Settings > Agent\n");
        return 0;
    }
    /* On NVIDIA's driver the GTK 3 window showing WebKit's GPU buffers flickers while text streams. WebKit still
     * draws on the GPU here, but hands the window shared-memory frames that GTK paints without GL. (Turning the
     * DMA-BUF renderer off leaves WebKit 2.54 blank.) An explicit setting in the environment wins. */
    if (g_file_test("/proc/driver/nvidia/version", G_FILE_TEST_EXISTS))
        g_setenv("WEBKIT_DMABUF_RENDERER_FORCE_SHM", "1", FALSE);
    g_set_prgname("org.stillo.Agent");
    g_set_application_name("Stillo Agent");
    app = gtk_application_new(AGENT_APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(app, "startup", G_CALLBACK(startup), NULL);
    g_signal_connect(app, "command-line", G_CALLBACK(command_line), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
