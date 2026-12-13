/* Voice input with Vosk, which runs offline. It is optional: Settings > Agent > Voice input sets it up by
 * downloading the vosk Python package into a private virtual environment and a speech model into
 * ~/.local/share/stillo/agent/vosk. Speech goes from the microphone (parecord) to the recognizer
 * (stillo-agent-vosk), which prints partial and final text as JSON lines. */
#include "agent.h"
#include <glib/gstdio.h>
#include <string.h>

#ifndef STILLO_LIBEXEC
#define STILLO_LIBEXEC "/usr/lib/stillo"
#endif

static char *vosk_dir(void) {
    char *data = agent_data_dir();
    char *dir = g_build_filename(data, "vosk", NULL);
    g_free(data);
    return dir;
}

static char *model_name(void) {
    GSettings *s = agent_settings();
    char *m = s ? g_settings_get_string(s, "voice-model") : NULL;
    if (!m || !*m) {
        g_free(m);
        m = g_strdup("vosk-model-small-en-us-0.15");
    }
    return m;
}

static char *python_path(void) {
    char *dir = vosk_dir();
    char *py = g_build_filename(dir, "venv", "bin", "python3", NULL);
    g_free(dir);
    return py;
}

static char *model_path(void) {
    char *dir = vosk_dir();
    char *name = model_name();
    char *path = g_build_filename(dir, name, NULL);
    g_free(name);
    g_free(dir);
    return path;
}

static char *helper_path(void) {
    const char *dev = g_getenv("STILLO_AGENT_VOSK_HELPER");
    if (dev && g_file_test(dev, G_FILE_TEST_EXISTS)) return g_strdup(dev);
    return g_build_filename(STILLO_LIBEXEC, "stillo-agent-vosk", NULL);
}

gboolean voice_available(char **why) {
    GSettings *s = agent_settings();
    if (s && !g_settings_get_boolean(s, "voice-enabled")) {
        if (why) *why = g_strdup("Voice input is off. Turn it on in Settings > Agent.");
        return FALSE;
    }
    char *py = python_path(), *model = model_path();
    gboolean ok = g_file_test(py, G_FILE_TEST_IS_EXECUTABLE) && g_file_test(model, G_FILE_TEST_IS_DIR);
    g_free(py);
    g_free(model);
    if (!ok && why) *why = g_strdup("Voice input is not set up yet. Set it up in Settings > Agent.");
    return ok;
}

/* ---------------------------------------------------------------- listening */

static GSubprocess *listener;
static void (*on_text)(const char *, gboolean, gpointer);
static gpointer on_text_data;

static void listen_line(GObject *source, GAsyncResult *result, gpointer data) {
    GDataInputStream *in = G_DATA_INPUT_STREAM(source);
    GSubprocess *proc = data;
    char *line = g_data_input_stream_read_line_finish_utf8(in, result, NULL, NULL);
    if (!line) {
        g_object_unref(in);
        if (proc == listener) {
            g_clear_object(&listener);
            if (on_text) on_text(NULL, TRUE, on_text_data);
        }
        g_object_unref(proc);
        return;
    }
    JsonNode *n = aj_parse(line, -1, NULL);
    JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
    if (o && proc == listener && on_text) {
        if (aj_str(o, "partial")) on_text(aj_str(o, "partial"), FALSE, on_text_data);
        else if (aj_str(o, "text")) on_text(aj_str(o, "text"), TRUE, on_text_data);
    }
    if (n) json_node_unref(n);
    g_free(line);
    g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, listen_line, proc);
}

void voice_start(void (*partial)(const char *, gboolean, gpointer), gpointer data) {
    voice_stop();
    on_text = partial;
    on_text_data = data;
    char *py = python_path(), *model = model_path(), *helper = helper_path();
    /* parecord (PipeWire's Pulse server or PulseAudio) gives 16 kHz mono 16-bit samples, which Vosk wants. */
    char *q_py = g_shell_quote(py), *q_helper = g_shell_quote(helper), *q_model = g_shell_quote(model);
    char *pipeline = g_strdup_printf("exec parecord --raw --rate=16000 --channels=1 --format=s16le "
                                     "--client-name='Stillo Agent' | exec %s %s %s",
                                     q_py, q_helper, q_model);
    GError *error = NULL;
    listener = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error, "bash",
                                "-c", pipeline, NULL);
    if (!listener) {
        g_warning("Could not start voice input: %s", error->message);
        g_error_free(error);
        if (on_text) on_text(NULL, TRUE, on_text_data);
    } else {
        GDataInputStream *in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(listener));
        g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, listen_line, g_object_ref(listener));
    }
    g_free(pipeline);
    g_free(q_py);
    g_free(q_helper);
    g_free(q_model);
    g_free(py);
    g_free(model);
    g_free(helper);
}

void voice_stop(void) {
    if (!listener) return;
    /* SIGINT ends parecord; the recognizer then prints the final text and exits. */
    const char *id = g_subprocess_get_identifier(listener);
    if (id) {
        char *cmd = g_strdup_printf("pkill -INT -P %s parecord", id);
        g_spawn_command_line_async(cmd, NULL);
        g_free(cmd);
    }
}

/* ---------------------------------------------------------------- setting up */

typedef struct {
    void (*progress)(const char *, double, gboolean, gpointer);
    gpointer data;
    int step;
    char *dir;
} Install;

static void install_step(Install *in);

static void install_end(Install *in, const char *status, gboolean ok) {
    in->progress(status, ok ? 1.0 : -1.0, TRUE, in->data);
    g_free(in->dir);
    g_free(in);
}

static void step_done(GObject *source, GAsyncResult *result, gpointer data) {
    Install *in = data;
    char *out = NULL;
    GError *error = NULL;
    GSubprocess *p = G_SUBPROCESS(source);
    if (!g_subprocess_communicate_utf8_finish(p, result, &out, NULL, &error) || !g_subprocess_get_successful(p)) {
        char *tail = out ? g_strstrip(out) : NULL;
        if (tail && strlen(tail) > 300) tail += strlen(tail) - 300;
        char *msg = g_strdup_printf("Setting up voice input failed: %s", error ? error->message : (tail && *tail ? tail : "unknown error"));
        g_clear_error(&error);
        g_free(out);
        install_end(in, msg, FALSE);
        g_free(msg);
        return;
    }
    g_free(out);
    in->step++;
    install_step(in);
}

static void run_step(Install *in, const char *status, double fraction, const char *script) {
    in->progress(status, fraction, FALSE, in->data);
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
    g_subprocess_launcher_set_cwd(l, in->dir);
    GError *error = NULL;
    GSubprocess *p = g_subprocess_launcher_spawn(l, &error, "bash", "-c", script, NULL);
    g_object_unref(l);
    if (!p) {
        install_end(in, error->message, FALSE);
        g_error_free(error);
        return;
    }
    g_subprocess_communicate_utf8_async(p, NULL, NULL, step_done, in);
    g_object_unref(p);
}

static void install_step(Install *in) {
    char *model = model_name();
    char *py = python_path();
    switch (in->step) {
    case 0:
        if (g_file_test(py, G_FILE_TEST_IS_EXECUTABLE)) {
            in->step = 2;
            install_step(in);
            break;
        }
        run_step(in, "Creating a private Python environment…", 0.05, "python3 -m venv venv");
        break;
    case 1:
        run_step(in, "Downloading Vosk…", 0.2, "venv/bin/python3 -m pip install --disable-pip-version-check --quiet vosk");
        break;
    case 2: {
        char *path = model_path();
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            g_free(path);
            in->step = 4;
            install_step(in);
            break;
        }
        g_free(path);
        if (!g_regex_match_simple("^vosk-model-[A-Za-z0-9.-]+$", model, 0, 0)) {
            install_end(in, "The speech model's name is not valid.", FALSE);
            break;
        }
        char *script = g_strdup_printf("curl -fsSL --retry 3 -o %s.zip https://alphacephei.com/vosk/models/%s.zip",
                                       model, model);
        run_step(in, "Downloading the speech model…", 0.45, script);
        g_free(script);
        break;
    }
    case 3: {
        char *script = g_strdup_printf("venv/bin/python3 -m zipfile -e %s.zip . && rm -f %s.zip", model, model);
        run_step(in, "Unpacking the speech model…", 0.85, script);
        g_free(script);
        break;
    }
    default:
        install_end(in, "Voice input is ready.", TRUE);
        break;
    }
    g_free(py);
    g_free(model);
}

void voice_install(void (*progress)(const char *, double, gboolean, gpointer), gpointer data) {
    Install *in = g_new0(Install, 1);
    in->progress = progress;
    in->data = data;
    in->dir = vosk_dir();
    g_mkdir_with_parents(in->dir, 0700);
    install_step(in);
}
