/* Screen context: a screenshot of the person's own screen, with the overlay out of the way.
 * Large screens are scaled down; the scale is kept so that clicks at screenshot coordinates land right. */
#include "agent.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>

#define MAX_EDGE 1568

double context_scale = 1.0; /* screen pixels per screenshot pixel, of the last capture */

typedef struct {
    void (*done)(const char *, const char *, gpointer);
    gpointer data;
    gboolean was_visible;
} Capture;

static void captured(GObject *source, GAsyncResult *result, gpointer data) {
    Capture *c = data;
    GError *error = NULL;
    GBytes *out = NULL;
    GSubprocess *proc = G_SUBPROCESS(source);
    char *b64 = NULL;
    char *message = NULL;
    if (!g_subprocess_communicate_finish(proc, result, &out, NULL, &error) || !g_subprocess_get_successful(proc) ||
        !out || !g_bytes_get_size(out)) {
        message = g_strdup_printf("Could not capture the screen%s%s", error ? ": " : ".", error ? error->message : "");
        g_clear_error(&error);
    } else {
        GInputStream *in = g_memory_input_stream_new_from_bytes(out);
        GdkPixbuf *pix = gdk_pixbuf_new_from_stream(in, NULL, &error);
        g_object_unref(in);
        if (!pix) {
            message = g_strdup_printf("Could not read the screenshot: %s", error->message);
            g_error_free(error);
        } else {
            int w = gdk_pixbuf_get_width(pix), h = gdk_pixbuf_get_height(pix);
            double scale = MAX(w, h) > MAX_EDGE ? (double)MAX(w, h) / MAX_EDGE : 1.0;
            GdkPixbuf *small = scale > 1.0 ? gdk_pixbuf_scale_simple(pix, (int)(w / scale), (int)(h / scale),
                                                                     GDK_INTERP_BILINEAR)
                                           : g_object_ref(pix);
            context_scale = scale;
            char *png = NULL;
            gsize size = 0;
            if (gdk_pixbuf_save_to_buffer(small, &png, &size, "png", NULL, NULL)) b64 = g_base64_encode((guchar *)png, size);
            g_free(png);
            g_object_unref(small);
            g_object_unref(pix);
        }
    }
    if (out) g_bytes_unref(out);
    if (c->was_visible) ui_show();
    c->done(b64, message, c->data);
    g_free(b64);
    g_free(message);
    g_free(c);
}

static gboolean capture_now(gpointer data) {
    Capture *c = data;
    gboolean wayland = g_getenv("WAYLAND_DISPLAY") != NULL;
    GError *error = NULL;
    GSubprocess *p = wayland
        ? g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error, "grim", "-t", "png", "-", NULL)
        : g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error, "import",
                           "-silent", "-window", "root", "png:-", NULL);
    if (!p) {
        char *msg = g_strdup_printf("Could not capture the screen: %s (install %s)", error->message,
                                    wayland ? "grim" : "imagemagick");
        g_error_free(error);
        if (c->was_visible) ui_show();
        c->done(NULL, msg, c->data);
        g_free(msg);
        g_free(c);
        return G_SOURCE_REMOVE;
    }
    g_subprocess_communicate_async(p, NULL, NULL, captured, c);
    g_object_unref(p);
    return G_SOURCE_REMOVE;
}

void context_capture_screen(void (*done)(const char *, const char *, gpointer), gpointer data) {
    Capture *c = g_new0(Capture, 1);
    c->done = done;
    c->data = data;
    c->was_visible = ui_visible();
    if (c->was_visible) {
        ui_hide();
        /* Give the compositor a frame or two to take the overlay away. */
        g_timeout_add(250, capture_now, c);
    } else capture_now(c);
}
