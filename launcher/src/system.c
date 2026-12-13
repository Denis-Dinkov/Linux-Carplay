#include "system.h"

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* stdout of argv, or NULL (the program is missing or failed). */
static char *out_of(const char *const *argv) {
    char *out = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                      &out, NULL, &status, NULL))
        return NULL;
    if (!g_spawn_check_wait_status(status, NULL)) { g_free(out); return NULL; }
    return out;
}

static void start(const char *const *argv) {
    g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                  G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

/* ------------------------------------------------------------------------------------------- sound */
int sys_volume(gboolean *muted) {
    char *o = out_of((const char *[]){"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL});
    double v = -1;
    if (muted) *muted = FALSE;
    if (o && sscanf(o, "Volume: %lf", &v) == 1 && muted) *muted = strstr(o, "MUTED") != NULL;
    g_free(o);
    return v < 0 ? -1 : (int)(v * 100 + 0.5);
}

void sys_volume_set(int pct) {
    char v[16];
    snprintf(v, sizeof v, "%d%%", CLAMP(pct, 0, 150));
    start((const char *[]){"wpctl", "set-volume", "-l", "1.5", "@DEFAULT_AUDIO_SINK@", v, NULL});
}

void sys_mute_set(gboolean muted) {
    start((const char *[]){"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", muted ? "1" : "0", NULL});
}

int sys_sinks(sys_sink *out, int max) {
    char *o = out_of((const char *[]){"wpctl", "status", NULL});
    int n = 0, in_sinks = 0;
    if (!o) return 0;
    for (char *sv = NULL, *line = strtok_r(o, "\n", &sv); line; line = strtok_r(NULL, "\n", &sv)) {
        if (strstr(line, "Sinks:")) { in_sinks = 1; continue; }
        if (!in_sinks) continue;
        if (strstr(line, "├─") || strstr(line, "└─")) break; /* the next section */
        char *p = line;
        while (*p && !g_ascii_isdigit(*p) && *p != '*') p++;
        gboolean cur = *p == '*';
        while (*p && !g_ascii_isdigit(*p)) p++;
        if (!*p || n >= max) continue;
        int id = atoi(p);
        while (g_ascii_isdigit(*p)) p++;
        if (*p++ != '.') continue;
        char *end = strstr(p, "[vol:");
        if (end) *end = 0;
        out[n].id = id, out[n].current = cur;
        snprintf(out[n].name, sizeof out[n].name, "%s", g_strstrip(p));
        n++;
    }
    g_free(o);
    return n;
}

void sys_sink_set(int id) {
    char v[16];
    snprintf(v, sizeof v, "%d", id);
    start((const char *[]){"wpctl", "set-default", v, NULL});
}

/* ------------------------------------------------------------------------------------------ screen */
gboolean sys_display_get(sys_display *d) {
    memset(d, 0, sizeof *d);
    char *o = out_of((const char *[]){"xrandr", "--current", NULL});
    if (!o) return FALSE;
    int in_out = 0;
    for (char *sv = NULL, *line = strtok_r(o, "\n", &sv); line; line = strtok_r(NULL, "\n", &sv)) {
        if (line[0] != ' ') {
            if (d->output[0]) break; /* the first connected output is ours */
            char name[32];
            in_out = sscanf(line, "%31s connected", name) == 1 && strstr(line, " connected");
            if (in_out) snprintf(d->output, sizeof d->output, "%s", name);
            continue;
        }
        if (!in_out) continue;
        char mode[24], rate[16];
        if (sscanf(line, " %23s %15s", mode, rate) < 1 || !strchr(mode, 'x')) continue;
        if (d->n_modes < 24) {
            gboolean seen = FALSE;
            for (int i = 0; i < d->n_modes; i++) seen |= !strcmp(d->modes[i], mode);
            if (!seen) snprintf(d->modes[d->n_modes++], sizeof d->modes[0], "%s", mode);
        }
        char *star = strchr(line, '*');
        if (star && !d->mode[0]) {
            char *r = star;
            while (r > line && r[-1] != ' ') r--;
            snprintf(d->mode, sizeof d->mode, "%s", mode);
            snprintf(d->rate, sizeof d->rate, "%.*s", (int)(star - r), r);
            sscanf(mode, "%dx%d", &d->w, &d->h);
        }
    }
    g_free(o);
    return d->output[0] && d->mode[0];
}

void sys_display_set_mode(const sys_display *d, const char *mode) {
    char *o = out_of((const char *[]){"xrandr", "--output", d->output, "--mode", mode, NULL});
    g_free(o);
}

/* $1 output, $2 mode, $3 rate or "", $4 log */
static const char refresh_sh[] =
    "o=$1 m=$2 log=${4:-/dev/null}; r=; [ -n \"$3\" ] && r=\"--rate $3\"\n"
    "exec >>\"$log\" 2>&1\n"
    /* "back to console" comes as the VT switches; X only has the screen again once it logs "Resuming": a mode set
     * before that changes nothing, and X's own one then leaves the i915 pipe black */
    "n=${DISPLAY#*:}; n=${n%%.*}; x=/var/log/Xorg.$n.log; [ -r \"$x\" ] || x=$HOME/.local/share/xorg/Xorg.$n.log\n"
    "i=0; while [ $i -lt 30 ] && [ -r \"$x\" ] &&\n"
    "  [ \"$(grep -ac 'Suspending AIGLX' \"$x\")\" -gt \"$(grep -ac 'Resuming AIGLX' \"$x\")\" ]; do sleep 0.1; i=$((i+1)); done\n"
    "[ -r \"$x\" ] || sleep 0.5\n"
    "echo \"$(date +%T) refresh: X has the screen after $((i*100)) ms; $o $m $3\"\n"
    "on() { xrandr --current | grep -Eq \"^$o connected (primary )?[0-9]\"; }\n"
    "xrandr --current --output \"$o\" --off\n"
    "t=0; until xrandr --current --output \"$o\" --mode \"$m\" $r && on; do\n"
    "  t=$((t+1)); [ $t -ge 8 ] && break; sleep 0.25; done\n"
    "on || { echo \"$(date +%T) refresh: still off, --auto\"; xrandr --output \"$o\" --auto; }\n"
    "xset dpms force on\n"
    "on && echo \"$(date +%T) refresh: on ($t retries)\" || echo \"$(date +%T) refresh: FAILED, output off\"\n"
    "[ \"$log\" = /dev/null ] || sync \"$log\"\n";

void sys_display_refresh(const sys_display *d, const char *log) {
    if (!d->output[0] || !d->mode[0]) return; /* without a mode, "off" would be all it did */
    start((const char *[]){"sh", "-c", refresh_sh, "refresh", d->output, d->mode, d->rate, log ? log : "", NULL});
}

static gboolean backlight(char *name, int n, int *max) {
    GDir *dir = g_dir_open("/sys/class/backlight", 0, NULL);
    const char *e = dir ? g_dir_read_name(dir) : NULL;
    gboolean ok = FALSE;
    if (e) {
        char path[300], *text = NULL;
        snprintf(path, sizeof path, "/sys/class/backlight/%s/max_brightness", e);
        if (g_file_get_contents(path, &text, NULL, NULL)) *max = atoi(text), ok = *max > 0;
        g_free(text);
        snprintf(name, n, "%s", e);
    }
    if (dir) g_dir_close(dir);
    return ok;
}

gboolean sys_has_backlight(void) {
    char name[256];
    int max;
    return backlight(name, sizeof name, &max);
}

void sys_brightness_set(const sys_display *d, int pct) {
    pct = CLAMP(pct, 10, 100);
    char name[256];
    int max;
    if (backlight(name, sizeof name, &max)) {
        /* logind lets the seat's user set it without root */
        GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
        if (bus) {
            g_dbus_connection_call(bus, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
                                   "org.freedesktop.login1.Session", "SetBrightness",
                                   g_variant_new("(ssu)", "backlight", name, (guint32)(max * pct / 100)), NULL,
                                   G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
            g_object_unref(bus);
        }
        return;
    }
    if (!d->output[0]) return;
    char v[16];
    g_ascii_formatd(v, sizeof v, "%.2f", pct / 100.0);
    start((const char *[]){"xrandr", "--output", d->output, "--brightness", v, NULL});
}

/* --------------------------------------------------------------------------------------- bluetooth */
gboolean sys_bt_powered(void) {
    char *o = out_of((const char *[]){"bluetoothctl", "show", NULL});
    gboolean on = o && strstr(o, "Powered: yes");
    g_free(o);
    return on;
}

void sys_bt_power(gboolean on) { start((const char *[]){"bluetoothctl", "power", on ? "on" : "off", NULL}); }

/* ------------------------------------------------------------------------------------------- Wi-Fi */
void sys_wifi(char *ssid, int n, gboolean *hotspot) {
    char *o = out_of((const char *[]){"nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device", NULL});
    ssid[0] = 0;
    *hotspot = FALSE;
    if (!o) return;
    for (char *sv = NULL, *line = strtok_r(o, "\n", &sv); line; line = strtok_r(NULL, "\n", &sv)) {
        if (g_str_has_prefix(line, "diplayap:") || strstr(line, ":diplay-hotspot")) *hotspot = TRUE;
        char **f = g_strsplit(line, ":", 4);
        if (g_strv_length(f) == 4 && !strcmp(f[1], "wifi") && !strcmp(f[2], "connected") && !ssid[0] &&
            strcmp(f[3], "diplay-hotspot"))
            snprintf(ssid, n, "%s", f[3]);
        g_strfreev(f);
    }
    g_free(o);
    if (!*hotspot && g_file_test("/run/diplay/hotspot.pid", G_FILE_TEST_EXISTS)) *hotspot = TRUE;
}

void sys_wifi_release(void) {
    start((const char *[]){"pkexec", "/usr/lib/diplay/diplay-helper", "--mode", "release", NULL});
}

/* one field of nmcli -t: up to an unescaped ':' ("\\:" is a ':' in the name) */
static const char *field(const char *p, char *out, int n) {
    int i = 0;
    for (; *p && *p != ':'; p++) {
        if (*p == '\\' && p[1]) p++;
        if (i < n - 1) out[i++] = *p;
    }
    out[i] = 0;
    return *p == ':' ? p + 1 : p;
}

static int by_signal(const void *a, const void *b) {
    const sys_wifi_net *x = a, *y = b;
    if (x->in_use != y->in_use) return y->in_use - x->in_use;
    return y->signal - x->signal;
}

int sys_wifi_parse(const char *text, sys_wifi_net *out, int max) {
    int n = 0;
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        char *l = g_strndup(line, end ? (gsize)(end - line) : strlen(line)), use[4], sig[8], sec[64];
        sys_wifi_net w = {0};
        const char *p = field(l, use, sizeof use);
        p = field(p, w.ssid, sizeof w.ssid);
        p = field(p, sig, sizeof sig);
        field(p, sec, sizeof sec);
        w.in_use = use[0] == '*', w.signal = atoi(sig);
        w.secure = sec[0] && strcmp(sec, "--");
        int i = 0;
        while (i < n && strcmp(out[i].ssid, w.ssid)) i++; /* the same name on several access points */
        if (w.ssid[0] && i < n) {
            out[i].in_use |= w.in_use;
            if (w.signal > out[i].signal) out[i].signal = w.signal;
        } else if (w.ssid[0] && n < max) out[n++] = w;
        g_free(l);
        line = end ? end + 1 : NULL;
    }
    qsort(out, n, sizeof *out, by_signal);
    return n;
}

int sys_wifi_list(sys_wifi_net *out, int max) {
    char *o = out_of((const char *[]){"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list",
                                      "--rescan", "no", NULL});
    int n = o ? sys_wifi_parse(o, out, max) : 0;
    g_free(o);
    /* saved networks (their profile is named after the network, as nmcli and the applets do) */
    char *k = n ? out_of((const char *[]){"nmcli", "-t", "-f", "NAME,TYPE", "connection", "show", NULL}) : NULL;
    for (char *sv = NULL, *line = k ? strtok_r(k, "\n", &sv) : NULL; line; line = strtok_r(NULL, "\n", &sv)) {
        char name[64], type[48];
        field(field(line, name, sizeof name), type, sizeof type);
        for (int i = 0; i < n; i++)
            if (!strcmp(type, "802-11-wireless") && !strcmp(name, out[i].ssid)) out[i].known = TRUE;
    }
    g_free(k);
    return n;
}

void sys_wifi_forget(const char *ssid) {
    g_free(out_of((const char *[]){"nmcli", "connection", "delete", "id", ssid, NULL}));
}

void sys_wifi_rescan(void) { start((const char *[]){"nmcli", "device", "wifi", "rescan", NULL}); }

char **sys_wifi_connect_argv(const char *ssid, const char *password) {
    GStrvBuilder *b = g_strv_builder_new();
    g_strv_builder_add_many(b, "nmcli", "--wait", "30", "device", "wifi", "connect", ssid, NULL);
    if (password) g_strv_builder_add_many(b, "password", password, NULL);
    char **argv = g_strv_builder_end(b);
    g_strv_builder_unref(b);
    return argv;
}

/* ------------------------------------------------------------------------------------------ system */
void sys_memory(int *used_mb, int *total_mb) {
    char *text = NULL;
    long total = 0, avail = 0;
    if (g_file_get_contents("/proc/meminfo", &text, NULL, NULL)) {
        char *t = strstr(text, "MemTotal:"), *a = strstr(text, "MemAvailable:");
        if (t) total = atol(t + 9);
        if (a) avail = atol(a + 13);
    }
    g_free(text);
    *total_mb = (int)(total / 1024), *used_mb = (int)((total - avail) / 1024);
}

int sys_temperature(void) {
    int best = -1;
    for (int i = 0; i < 16; i++) {
        char path[64], *text = NULL;
        snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/temp", i);
        if (!g_file_get_contents(path, &text, NULL, NULL)) continue;
        int t = atoi(text) / 1000;
        g_free(text);
        if (t > best && t < 150) best = t;
    }
    return best;
}

void sys_power(const char *what) { start((const char *[]){"systemctl", what, NULL}); }

void sys_logout(void) {
    const char *id = g_getenv("XDG_SESSION_ID");
    if (id) start((const char *[]){"loginctl", "terminate-session", id, NULL});
}

const char *sys_which(const char *const *names) {
    for (; *names; names++) {
        char *p = g_find_program_in_path(*names);
        if (p) { g_free(p); return *names; }
    }
    return NULL;
}
