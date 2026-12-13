/* Car Launcher: the home screen of a car head unit on a small X session (openbox, no desktop).
 * CarPlay (through DiPlay), a browser, a terminal and the car's own settings, sized for an 800x480 screen
 * and scaled to whatever screen it runs on. GTK 4 draws with the GPU, so the animations stay smooth on a
 * Celeron even at 2560x1440.
 *
 *   car-launcher                  the launcher (one per session; started by car-launcher-session)
 *   car-launcher --home           bring it to the front (the Super key in openbox, the Home pill)
 *   car-launcher --shot 800x480:home.png[:page]   a picture of a page and exit (page: home sound display
 *                                 bluetooth wifi carplay system sheet toast pair password)
 *   car-launcher --window 1024x600   in a window instead of full screen (trying it on a desktop)
 */
#include <glib-unix.h>
#include <gtk/gtk.h>
#ifdef GDK_WINDOWING_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>
#include <gdk/x11/gdkx.h>
#endif
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bluez.h"
#include "carplay.h"
#include "system.h"

#ifndef VERSION
#define VERSION "dev"
#endif
#define APP_ID "io.github.DenisDinkov.CarLauncher"
#define HELPER "/usr/lib/diplay/diplay-helper"

enum { CAT_SOUND, CAT_DISPLAY, CAT_BT, CAT_WIFI, CAT_CARPLAY, CAT_SYSTEM, N_CAT };
enum { CPS_OFF, CPS_STARTING, CPS_WAITING, CPS_LIVE, CPS_HIDDEN };
enum { THEME_DARK, THEME_LIGHT, THEME_AUTO };

static struct {
    GtkApplication *app;
    GtkWidget *win, *pill, *stack, *overlay, *toast, *sheet;
    GtkWidget *clock, *date, *wifi_img, *wifi_text, *bt_text, *vol_img, *vol_text;
    GtkWidget *cp_status, *cp_action, *cp_stop;
    GtkWidget *sub_sound, *sub_display, *sub_bt, *sub_chrome;
    GtkWidget *rail[N_CAT], *cat_stack, *title;
    GtkCssProvider *css;
    char data[512], *css_template;
    double u;
    int w, h, theme, brightness, category, page_serial, last_minute;
    gboolean refresh_after_carplay, light, shot, wifi_scanned; /* wifi: a fresh scan was asked for on this visit */
    guint toast_timer, sheet_timer, volume_timer, brightness_timer;
    int sheet_left;
    char sheet_mode[24];
    /* the status the worker thread read last */
    int volume;
    gboolean muted, bt_on, hotspot;
    char ssid[64];
    sys_display disp;
    /* CarPlay through DiPlay's helper; disp_before: the mode before it took the screen */
    sys_display disp_before;
    FILE *cp_log;
    char cp_log_path[512];
    cp_settings set;
    GSubprocess *cp;
    GOutputStream *cp_in;
    GDataInputStream *cp_out;
    int cps;
    char cp_text[200];
    /* apps started from here */
    GSubprocess *chrome, *term, *other;
} L;

static void build(void);
static void show_category(int cat);
static void refresh_status(void);
static void cp_update(void);
static void pill_update(void);

static int px(double v) { return (int)lrint(v * L.u); }

static char *config_path(const char *app, const char *file) {
    return g_build_filename(g_get_user_config_dir(), app, file, NULL);
}

/* ------------------------------------------------------------------------------------ launcher settings */
static void prefs_load(void) {
    GKeyFile *k = g_key_file_new();
    char *p = config_path("car-launcher", "settings.ini");
    L.theme = THEME_DARK, L.brightness = 100, L.refresh_after_carplay = TRUE;
    if (g_key_file_load_from_file(k, p, G_KEY_FILE_NONE, NULL)) {
        L.theme = CLAMP(g_key_file_get_integer(k, "launcher", "theme", NULL), 0, 2);
        int b = g_key_file_get_integer(k, "launcher", "brightness", NULL);
        L.brightness = b ? CLAMP(b, 10, 100) : 100;
        GError *e = NULL;
        gboolean r = g_key_file_get_boolean(k, "launcher", "refresh_after_carplay", &e);
        if (!e) L.refresh_after_carplay = r;
        g_clear_error(&e);
    }
    g_free(p);
    g_key_file_unref(k);
}

static void prefs_save(void) {
    if (L.shot) return;
    GKeyFile *k = g_key_file_new();
    g_key_file_set_integer(k, "launcher", "theme", L.theme);
    g_key_file_set_integer(k, "launcher", "brightness", L.brightness);
    g_key_file_set_boolean(k, "launcher", "refresh_after_carplay", L.refresh_after_carplay);
    char *dir = g_build_filename(g_get_user_config_dir(), "car-launcher", NULL), *p = config_path("car-launcher", "settings.ini");
    g_mkdir_with_parents(dir, 0700);
    g_key_file_save_to_file(k, p, NULL);
    g_free(dir);
    g_free(p);
    g_key_file_unref(k);
}

/* ----------------------------------------------------------------------------------------------- style */
static const char *palette(const char *name, gboolean light) {
    static const struct { const char *name, *dark, *light; } colors[] = {
        {"bg", "#000000", "#f2f2f7"}, {"card", "#1c1c1e", "#ffffff"}, {"card2", "#2c2c2e", "#e5e5ea"},
        {"label", "#ffffff", "#000000"}, {"label2", "rgba(235,235,245,0.6)", "rgba(60,60,67,0.6)"},
        {"sep", "rgba(84,84,88,0.6)", "rgba(60,60,67,0.25)"}, {"blue", "#0a84ff", "#007aff"},
        {"green", "#30d158", "#34c759"}, {"red", "#ff453a", "#ff3b30"}, {"cpTop", "#173322", "#dff5e5"},
        {"cpBottom", "#1c1c1e", "#ffffff"}, {"cardHover", "#242426", "#f4f4f8"}, {"cpTopHover", "#1d3d2a", "#d2f0db"}, {"segOn", "#636366", "#ffffff"}, {"toast", "#3a3a3c", "#ffffff"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(colors); i++)
        if (!strcmp(colors[i].name, name)) return light ? colors[i].light : colors[i].dark;
    return "#ff00ff";
}

/* style.css with "12u" as pixels of this screen and "$name" as colours of the palette. */
static char *css_expand(const char *t, double u, gboolean light) {
    GString *out = g_string_sized_new(strlen(t) * 2);
    for (const char *p = t; *p;) {
        if (*p == '$') {
            const char *e = p + 1;
            while (g_ascii_isalnum(*e)) e++;
            char name[32];
            snprintf(name, sizeof name, "%.*s", (int)(e - p - 1), p + 1);
            g_string_append(out, palette(name, light));
            p = e;
            continue;
        }
        gboolean starts = g_ascii_isdigit(*p) && (p == t || !(g_ascii_isalnum(p[-1]) || p[-1] == '#' || p[-1] == '.'));
        if (starts) {
            const char *e = p;
            while (g_ascii_isdigit(*e) || *e == '.') e++;
            if (*e == 'u' && !g_ascii_isalnum(e[1])) {
                g_string_append_printf(out, "%dpx", (int)lrint(g_ascii_strtod(p, NULL) * u));
                p = e + 1;
                continue;
            }
            g_string_append_len(out, p, e - p);
            p = e;
            continue;
        }
        g_string_append_c(out, *p++);
    }
    return g_string_free(out, FALSE);
}

static gboolean theme_light(void) {
    if (L.theme != THEME_AUTO) return L.theme == THEME_LIGHT;
    GDateTime *now = g_date_time_new_now_local();
    int h = g_date_time_get_hour(now);
    g_date_time_unref(now);
    return h >= 7 && h < 19;
}

static void style_apply(void) {
    L.light = theme_light();
    char *css = css_expand(L.css_template, L.u, L.light);
    gtk_css_provider_load_from_string(L.css, css);
    g_free(css);
    for (GtkWidget *w = L.win; w; w = w == L.win ? L.pill : NULL) {
        if (L.light) gtk_widget_add_css_class(w, "light");
        else gtk_widget_remove_css_class(w, "light");
    }
}

/* ---------------------------------------------------------------------------------------- small widgets */
static GtkWidget *label(const char *text, const char *cls) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    if (cls) gtk_widget_add_css_class(l, cls);
    return l;
}

static GtkWidget *icon(const char *name, int size_u) {
    GtkWidget *i = gtk_image_new_from_icon_name(name);
    gtk_image_set_pixel_size(GTK_IMAGE(i), px(size_u));
    return i;
}

/* An app-icon square: a white glyph on a coloured gradient. */
static GtkWidget *squircle(const char *name, const char *color, const char *size) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(b, "squircle");
    gtk_widget_add_css_class(b, color);
    if (size) gtk_widget_add_css_class(b, size);
    int glyph = !size ? 40 : !strcmp(size, "small") ? 22 : 64;
    GtkWidget *i = icon(name, glyph);
    gtk_widget_set_vexpand(i, TRUE);
    gtk_box_append(GTK_BOX(b), i);
    gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    return b;
}

static GtkWidget *hbox(int spacing_u) { return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, px(spacing_u)); }
static GtkWidget *vbox(int spacing_u) { return gtk_box_new(GTK_ORIENTATION_VERTICAL, px(spacing_u)); }

static GtkWidget *flat_button(const char *cls, GtkWidget *child, GCallback cb, gpointer data) {
    GtkWidget *b = gtk_button_new();
    gtk_widget_add_css_class(b, cls);
    gtk_widget_set_focus_on_click(b, FALSE);
    if (child) gtk_button_set_child(GTK_BUTTON(b), child);
    if (cb) g_signal_connect_swapped(b, "clicked", cb, data);
    return b;
}

/* ----------------------------------------------------------------------------------------------- toast */
static gboolean toast_hide(gpointer d) {
    (void)d;
    gtk_widget_add_css_class(L.toast, "hidden");
    L.toast_timer = 0;
    return G_SOURCE_REMOVE;
}

static void toast(const char *text) {
    gtk_label_set_text(GTK_LABEL(L.toast), text);
    gtk_widget_remove_css_class(L.toast, "hidden");
    if (L.toast_timer) g_source_remove(L.toast_timer);
    L.toast_timer = g_timeout_add(2800, toast_hide, NULL);
}

/* ----------------------------------------------------------------------------------------------- sheet */
typedef struct { const char *label, *cls; void (*cb)(void); } sheet_button;

static void sheet_close(void) {
    if (L.sheet_timer) g_source_remove(L.sheet_timer), L.sheet_timer = 0;
    if (L.sheet) gtk_overlay_remove_overlay(GTK_OVERLAY(L.overlay), L.sheet), L.sheet = NULL;
    L.sheet_mode[0] = 0;
}

static void sheet_clicked(GtkButton *b, gpointer d) {
    (void)b;
    void (*cb)(void) = (void (*)(void))d;
    sheet_close();
    if (cb) cb();
}

/* A centred card over a dimmed screen: a question and up to three answers. */
static GtkWidget *sheet_open(const char *title, const char *text, const sheet_button *buttons, int n) {
    sheet_close();
    GtkWidget *scrim = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *card = vbox(0);
    gtk_widget_add_css_class(scrim, "scrim");
    gtk_widget_add_css_class(card, "sheet");
    gtk_widget_add_css_class(card, "rise");
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(card, TRUE);
    gtk_widget_set_size_request(card, px(440), -1);
    GtkWidget *t = label(title, "sheettitle"), *x = label(text, "sheettext");
    gtk_label_set_wrap(GTK_LABEL(x), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(x), PANGO_ELLIPSIZE_NONE);
    gtk_box_append(GTK_BOX(card), t);
    gtk_box_append(GTK_BOX(card), x);
    GtkWidget *row = hbox(10);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    gtk_widget_add_css_class(row, "sheetbuttons");
    for (int i = 0; i < n; i++) {
        GtkWidget *b = gtk_button_new_with_label(buttons[i].label);
        gtk_widget_add_css_class(b, "action");
        gtk_widget_add_css_class(b, "sheetbtn");
        if (buttons[i].cls) gtk_widget_add_css_class(b, buttons[i].cls);
        g_signal_connect(b, "clicked", G_CALLBACK(sheet_clicked), (gpointer)buttons[i].cb);
        gtk_box_append(GTK_BOX(row), b);
    }
    gtk_box_append(GTK_BOX(card), row);
    gtk_box_append(GTK_BOX(scrim), card);
    gtk_overlay_add_overlay(GTK_OVERLAY(L.overlay), scrim);
    L.sheet = scrim;
    return x;
}

/* ------------------------------------------------------------------------------------- X11 windows */
#ifdef GDK_WINDOWING_X11
static Display *xdpy(void) {
    GdkDisplay *d = gdk_display_get_default();
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS /* GTK 4.18+ deprecates the X11 backend; it is what this session runs */
    return GDK_IS_X11_DISPLAY(d) ? gdk_x11_display_get_xdisplay(d) : NULL;
    G_GNUC_END_IGNORE_DEPRECATIONS
}

/* A window to the front through the window manager, as a pager asks: openbox always obeys. */
static void x11_activate(Display *dpy, Window w) {
    XEvent e = {0};
    e.xclient.type = ClientMessage;
    e.xclient.window = w;
    e.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = 2;
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(dpy);
}

static Window xid_of(GtkWidget *win) {
    GdkSurface *s = gtk_native_get_surface(GTK_NATIVE(win));
    if (!s || !GDK_IS_X11_SURFACE(s)) return 0;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    return gdk_x11_surface_get_xid(s);
    G_GNUC_END_IGNORE_DEPRECATIONS
}

static void x11_raise_self(void) {
    Display *dpy = xdpy();
    Window w = dpy ? xid_of(L.win) : 0;
    if (w) x11_activate(dpy, w);
}

/* The window of process pid to the front (_NET_ACTIVE_WINDOW): an app started earlier is shown again. */
static gboolean x11_activate_pid(GPid pid) {
    Display *dpy = xdpy();
    if (!dpy || pid <= 0) return FALSE;
    Window root = DefaultRootWindow(dpy), *wins = NULL, found = 0;
    Atom list = XInternAtom(dpy, "_NET_CLIENT_LIST", False), wpid = XInternAtom(dpy, "_NET_WM_PID", False);
    Atom type;
    int fmt;
    unsigned long n = 0, after;
    if (XGetWindowProperty(dpy, root, list, 0, 4096, False, XA_WINDOW, &type, &fmt, &n, &after,
                           (unsigned char **)&wins) != Success || !wins)
        return FALSE;
    for (unsigned long i = 0; i < n && !found; i++) {
        unsigned char *v = NULL;
        unsigned long m;
        if (XGetWindowProperty(dpy, wins[i], wpid, 0, 1, False, XA_CARDINAL, &type, &fmt, &m, &after, &v) == Success &&
            v && m == 1 && (GPid) * (unsigned long *)v == pid)
            found = wins[i];
        if (v) XFree(v);
    }
    XFree(wins);
    if (!found) return FALSE;
    x11_activate(dpy, found);
    return TRUE;
}

/* The pill in the bottom-left corner, above every window. */
static void x11_place_pill(void) {
    Display *dpy = xdpy();
    Window w = dpy ? xid_of(L.pill) : 0;
    if (!w) return;
    int size = px(76), d = px(60) + 2, off = (size - d) / 2;
    XMoveWindow(dpy, w, 0, L.h - size);
    /* round: without a compositor the window's transparent corners would be a black square */
    Pixmap mask = XCreatePixmap(dpy, w, size, size, 1);
    GC gc = XCreateGC(dpy, mask, 0, NULL);
    XSetForeground(dpy, gc, 0);
    XFillRectangle(dpy, mask, gc, 0, 0, size, size);
    XSetForeground(dpy, gc, 1);
    XFillArc(dpy, mask, gc, off, off, d, d, 0, 360 * 64);
    XShapeCombineMask(dpy, w, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, mask);
    XEvent e = {0};
    e.xclient.type = ClientMessage;
    e.xclient.window = w;
    e.xclient.message_type = XInternAtom(dpy, "_NET_WM_STATE", False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = 1; /* add */
    e.xclient.data.l[1] = (long)XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
    e.xclient.data.l[2] = (long)XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    e.xclient.data.l[3] = 2;
    XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(dpy);
}
#else
static gboolean x11_activate_pid(GPid pid) { (void)pid; return FALSE; }
static void x11_raise_self(void) {}
static void x11_place_pill(void) {}
#endif

/* ------------------------------------------------------------------------------------------------ apps */
static GPid sub_pid(GSubprocess *p) {
    const char *id = p ? g_subprocess_get_identifier(p) : NULL;
    return id ? atoi(id) : 0;
}

static void app_exited(GObject *src, GAsyncResult *res, gpointer slot) {
    g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
    GSubprocess **s = slot;
    if (*s == G_SUBPROCESS(src)) g_clear_object(s);
    g_object_unref(src);
    pill_update();
}

/* Starts argv as one of the launcher's apps (slot); when it is already running, shows its window. */
static gboolean app_launch(const char *const *argv, GSubprocess **slot, const char *const *env) {
    if (*slot && x11_activate_pid(sub_pid(*slot))) return TRUE;
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    for (int i = 0; env && env[i]; i += 2) g_subprocess_launcher_setenv(l, env[i], env[i + 1], TRUE);
    GError *e = NULL;
    GSubprocess *p = g_subprocess_launcher_spawnv(l, argv, &e);
    g_object_unref(l);
    if (!p) {
        toast(e ? e->message : "Не тръгна");
        g_clear_error(&e);
        return FALSE;
    }
    if (*slot) g_object_unref(*slot); /* an older one whose window is gone */
    *slot = p;
    g_subprocess_wait_async(p, NULL, app_exited, slot);
    g_object_ref(p); /* app_exited drops it */
    return TRUE;
}

static void app_stop(GSubprocess **slot) {
    if (*slot) g_subprocess_send_signal(*slot, SIGTERM);
}

static char *scale_text(double max) {
    char v[16];
    g_ascii_formatd(v, sizeof v, "%.2f", CLAMP(L.u * 0.67, 1.0, max));
    return g_strdup(v);
}

static void cp_stop(gboolean release);

static void open_browser(void) {
    static const char *const names[] = {"google-chrome-stable", "google-chrome", "chromium", "chromium-browser", NULL};
    const char *bin = sys_which(names);
    if (!bin) {
        static const sheet_button ok[] = {{"Разбрах", "primary", NULL}};
        sheet_open("Chrome не е инсталиран",
                   "Свалете google-chrome-stable_current_amd64.deb от google.com/chrome и го инсталирайте с "
                   "sudo apt install ./google-chrome-stable_current_amd64.deb",
                   ok, 1);
        return;
    }
    if (L.chrome && x11_activate_pid(sub_pid(L.chrome))) return;
    if (L.cp) {
        cp_stop(TRUE); /* RAM for one of them only; and the Wi-Fi card goes back to the home network */
        toast("CarPlay е спрян: Wi-Fi се връща към домашната мрежа");
    }
    char *scale = scale_text(3), *flag = g_strdup_printf("--force-device-scale-factor=%s", scale);
    const char *argv[] = {bin, "--start-maximized", flag, "--process-per-site", "--renderer-process-limit=3",
                          "--disable-features=Translate,MediaRouter,OptimizationHints", "--touch-events=enabled",
                          "--disk-cache-size=52428800", "--password-store=basic", "--no-first-run",
                          "--no-default-browser-check", "--hide-crash-restore-bubble", NULL};
    app_launch(argv, &L.chrome, NULL);
    g_free(flag);
    g_free(scale);
}

static void open_terminal_cmd(const char *cmd) {
    static const char *const names[] = {"qterminal", "x-terminal-emulator", "xterm", NULL};
    const char *bin = sys_which(names);
    if (!bin) { toast("Няма инсталиран терминал (qterminal)"); return; }
    char *scale = scale_text(4);
    const char *env[] = {"QT_SCALE_FACTOR", scale, NULL};
    const char *plain[] = {bin, NULL}, *with[] = {bin, "-e", cmd, NULL};
    app_launch(cmd ? with : plain, cmd ? &L.other : &L.term, env);
    g_free(scale);
}
static void open_terminal(void) { open_terminal_cmd(NULL); }

static void open_carplay_settings(void) {
    const char *argv[] = {"diplay-app", "--settings", NULL};
    app_launch(argv, &L.other, NULL);
}

/* ---------------------------------------------------------------------------------------------- CarPlay */
static void fb_size(int *w, int *h) {
    char *text = NULL;
    *w = L.disp.w, *h = L.disp.h;
    if (g_file_get_contents("/sys/class/graphics/fb0/virtual_size", &text, NULL, NULL)) sscanf(text, "%d,%d", w, h);
    g_free(text);
}

static void cp_read(GObject *src, GAsyncResult *res, gpointer d);

static void cp_next_line(void) {
    if (L.cp_out) g_data_input_stream_read_line_async(L.cp_out, G_PRIORITY_DEFAULT, NULL, cp_read, g_object_ref(L.cp_out));
}

/* ~/.cache/car-launcher/carplay.log (the last run: carplay.log.old): what the helper said and what we did */
static void cp_log(const char *fmt, ...) {
    if (L.shot) return;
    if (!L.cp_log) {
        char *dir = g_build_filename(g_get_user_cache_dir(), "car-launcher", NULL);
        g_mkdir_with_parents(dir, 0700);
        snprintf(L.cp_log_path, sizeof L.cp_log_path, "%s/carplay.log", dir);
        char *old = g_strconcat(L.cp_log_path, ".old", NULL);
        rename(L.cp_log_path, old);
        g_free(old);
        g_free(dir);
        if (!(L.cp_log = fopen(L.cp_log_path, "a"))) return;
    }
    GDateTime *now = g_date_time_new_now_local();
    char *t = g_date_time_format(now, "%T.%f");
    g_date_time_unref(now);
    fprintf(L.cp_log, "%.12s ", t);
    g_free(t);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(L.cp_log, fmt, ap);
    va_end(ap);
    fputc('\n', L.cp_log);
    fflush(L.cp_log);
    fdatasync(fileno(L.cp_log)); /* a black screen ends in the power button: keep the lines before it */
}

static gboolean refresh_display(gpointer d) {
    (void)d;
    sys_display cur;
    /* the mode from before CarPlay: X may still report none while it takes the screen back */
    if (!(L.disp_before.output[0] && L.disp_before.mode[0]) && !sys_display_get(&cur)) return G_SOURCE_REMOVE;
    const sys_display *use = L.disp_before.output[0] && L.disp_before.mode[0] ? &L.disp_before : &cur;
    cp_log("refresh %s %s %s", use->output, use->mode, use->rate);
    sys_display_refresh(use, L.cp_log ? L.cp_log_path : NULL);
    return G_SOURCE_REMOVE;
}

static void cp_read(GObject *src, GAsyncResult *res, gpointer d) {
    GDataInputStream *in = d;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, NULL, NULL);
    if (!line || in != L.cp_out) { g_free(line); g_object_unref(in); return; }
    if (!strstr(line, "stats ")) cp_log("%s", line);
    const char *text;
    switch (cp_classify(line, &text)) {
    case CP_LIVE: L.cps = CPS_LIVE; L.cp_text[0] = 0; break;
    case CP_HOME:
        L.cps = CPS_HIDDEN;
        gtk_window_present(GTK_WINDOW(L.win));
        break;
    case CP_BACK:
        /* the console gave the screen back: X sets its mode again, and on i915 that can leave the pipe black */
        /* the script waits for X itself */
        if (L.refresh_after_carplay) g_idle_add(refresh_display, NULL);
        gtk_window_present(GTK_WINDOW(L.win));
        break;
    case CP_ENDED: L.cps = CPS_WAITING; snprintf(L.cp_text, sizeof L.cp_text, "%s", text); break;
    case CP_BUSY:
        if (L.cps != CPS_LIVE) L.cps = CPS_WAITING;
        snprintf(L.cp_text, sizeof L.cp_text, "%s", text);
        break;
    case CP_PROBLEM: snprintf(L.cp_text, sizeof L.cp_text, "%s", text); break;
    case CP_NONE:
        if (L.cps == CPS_STARTING && g_str_has_prefix(line, "helper:")) {
            L.cps = CPS_WAITING;
            snprintf(L.cp_text, sizeof L.cp_text, "Чакам iPhone…");
        }
        break;
    }
    g_free(line);
    g_object_unref(in);
    cp_update();
    cp_next_line();
}

static void cp_exited(GObject *src, GAsyncResult *res, gpointer d) {
    (void)d;
    GSubprocess *p = G_SUBPROCESS(src);
    g_subprocess_wait_finish(p, res, NULL);
    if (p == L.cp) {
        int code = g_subprocess_get_if_exited(p) ? g_subprocess_get_exit_status(p) : -1;
        cp_log("helper exited: %s %d", g_subprocess_get_if_exited(p) ? "code" : "signal",
               g_subprocess_get_if_exited(p) ? code : g_subprocess_get_term_sig(p));
        if (code == 126 || code == 127) snprintf(L.cp_text, sizeof L.cp_text, "Няма разрешение за CarPlay (pkexec).");
        else if (code != 0 && L.cps != CPS_OFF && !L.cp_text[0]) snprintf(L.cp_text, sizeof L.cp_text, "CarPlay спря.");
        else if (code == 0) L.cp_text[0] = 0;
        g_clear_object(&L.cp_in);
        g_clear_object(&L.cp_out);
        g_clear_object(&L.cp);
        L.cps = CPS_OFF;
        cp_update();
    }
    g_object_unref(p);
}

static void cp_start(const char *mode) {
    if (L.cp) return;
    bz_stop(); /* DiPlay's own Bluetooth agent pairs the iPhone */
    app_stop(&L.chrome);
    char *path = config_path("diplay", "settings.json");
    cp_settings_load(&L.set, path);
    g_free(path);
    int w, h;
    fb_size(&w, &h);
    const char *pk = g_getenv("CAR_LAUNCHER_PKEXEC"), *helper = g_getenv("CAR_LAUNCHER_HELPER");
    char *argv[48], buf[2048];
    cp_helper_argv(&L.set, mode, w, h, pk ? pk : "pkexec", helper ? helper : HELPER, argv, 48, buf, sizeof buf);
    if (!sys_display_get(&L.disp_before) || !L.disp_before.mode[0]) L.disp_before = L.disp;
    cp_log("start %s; screen %s %s %s", mode, L.disp_before.output, L.disp_before.mode, L.disp_before.rate);
    GError *e = NULL;
    L.cp = g_subprocess_newv((const char *const *)argv, G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDERR_MERGE, &e);
    if (!L.cp) {
        snprintf(L.cp_text, sizeof L.cp_text, "CarPlay не тръгна: %s", e->message);
        g_clear_error(&e);
        cp_update();
        return;
    }
    L.cp_in = g_object_ref(g_subprocess_get_stdin_pipe(L.cp));
    L.cp_out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(L.cp));
    L.cps = CPS_STARTING;
    snprintf(L.cp_text, sizeof L.cp_text, "Стартиране…");
    g_subprocess_wait_async(L.cp, NULL, cp_exited, g_object_ref(L.cp));
    cp_next_line();
    cp_update();
}

static void cp_write(const char *s) {
    if (L.cp_in) g_output_stream_write_all(L.cp_in, s, strlen(s), NULL, NULL, NULL);
}

/* The helper stops when its stdin closes; "release" first gives the Wi-Fi card to the home network. */
static void cp_stop(gboolean release) {
    if (!L.cp) return;
    if (release) cp_write("release\n");
    if (L.cp_in) g_output_stream_close(L.cp_in, NULL, NULL);
    g_clear_object(&L.cp_in);
    snprintf(L.cp_text, sizeof L.cp_text, "Спиране…");
    L.cps = CPS_STARTING;
    cp_update();
}

static gboolean apple_on_usb(void) {
    GDir *d = g_dir_open("/sys/bus/usb/devices", 0, NULL);
    gboolean found = FALSE;
    for (const char *n; d && !found && (n = g_dir_read_name(d));) {
        char *p = g_build_filename("/sys/bus/usb/devices", n, "idVendor", NULL), *t = NULL;
        if (g_file_get_contents(p, &t, NULL, NULL)) found = g_str_has_prefix(t, "05ac");
        g_free(t);
        g_free(p);
    }
    if (d) g_dir_close(d);
    return found;
}

static void cp_start_wireless(void) { cp_start("wireless"); }
static void bt_on_then_carplay(void) {
    sys_bt_power(TRUE);
    g_timeout_add_once(1500, (GSourceOnceFunc)cp_start_wireless, NULL);
}

static void cp_connect(const char *mode) {
    if (!strcmp(mode, "wireless") && !sys_bt_powered()) {
        static const sheet_button b[] = {{"По-късно", NULL, NULL}, {"Включи", "primary", bt_on_then_carplay}};
        sheet_open("Bluetooth е изключен", "Безжичният CarPlay намира iPhone по Bluetooth.", b, 2);
        return;
    }
    cp_start(mode);
}

static void on_carplay(void) {
    switch (L.cps) {
    case CPS_OFF: {
        char *path = config_path("diplay", "settings.json");
        cp_settings_load(&L.set, path);
        g_free(path);
        const char *mode = cp_default_mode(&L.set);
        if (!strcmp(mode, "usb") && !apple_on_usb()) mode = "wireless";
        cp_connect(mode);
        break;
    }
    case CPS_HIDDEN:
    case CPS_LIVE: cp_write("open\n"); break;
    default: toast(L.cp_text[0] ? L.cp_text : "CarPlay се свързва…");
    }
}

static void on_carplay_stop(void) { cp_stop(FALSE); }

static void autoconnect(void) {
    char *path = config_path("diplay", "settings.json");
    gboolean known = cp_settings_load(&L.set, path) == 0;
    g_free(path);
    if (!known || !L.set.connect_on_open || L.cp) return;
    const char *mode = cp_default_mode(&L.set);
    if (!strcmp(mode, "usb") ? apple_on_usb() : sys_bt_powered()) cp_start(mode);
}

/* -------------------------------------------------------------------------------------------- status */
typedef struct {
    int volume;
    gboolean muted, bt_on, hotspot;
    char ssid[64];
    sys_display disp;
} status;

static void status_work(GTask *t, gpointer src, gpointer d, GCancellable *c) {
    (void)src, (void)d, (void)c;
    status *s = g_new0(status, 1);
    s->volume = sys_volume(&s->muted);
    s->bt_on = sys_bt_powered();
    sys_wifi(s->ssid, sizeof s->ssid, &s->hotspot);
    sys_display_get(&s->disp);
    g_task_return_pointer(t, s, g_free);
}

static void set_text(GtkWidget *l, const char *t) {
    if (l && strcmp(gtk_label_get_text(GTK_LABEL(l)), t)) gtk_label_set_text(GTK_LABEL(l), t);
}

static void status_done(GObject *src, GAsyncResult *res, gpointer d) {
    (void)src, (void)d;
    status *s = g_task_propagate_pointer(G_TASK(res), NULL);
    if (!s) return;
    L.volume = s->volume, L.muted = s->muted, L.bt_on = s->bt_on, L.hotspot = s->hotspot;
    snprintf(L.ssid, sizeof L.ssid, "%s", s->ssid);
    if (s->disp.output[0]) L.disp = s->disp;
    g_free(s);
    char v[64];
    if (L.volume < 0) snprintf(v, sizeof v, "—");
    else snprintf(v, sizeof v, L.muted ? "Без звук" : "%d%%", L.volume);
    set_text(L.vol_text, v);
    set_text(L.sub_sound, v);
    if (L.vol_img) gtk_image_set_from_icon_name(GTK_IMAGE(L.vol_img), L.muted ? "cl-volume-mute" : "cl-volume");
    set_text(L.wifi_text, L.hotspot ? "CarPlay" : L.ssid[0] ? L.ssid : "Няма Wi-Fi");
    if (L.wifi_img) gtk_image_set_from_icon_name(GTK_IMAGE(L.wifi_img), L.hotspot ? "cl-hotspot" : "cl-wifi");
    set_text(L.bt_text, L.bt_on ? "Вкл." : "Изкл.");
    set_text(L.sub_bt, L.bt_on ? "Включен" : "Изключен");
    if (L.disp.mode[0]) {
        char m[32];
        snprintf(m, sizeof m, "%d × %d", L.disp.w, L.disp.h);
        set_text(L.sub_display, m);
    }
}

static void refresh_status(void) {
    GTask *t = g_task_new(NULL, NULL, status_done, NULL);
    g_task_run_in_thread(t, status_work);
    g_object_unref(t);
}

static const char *const days[] = {"", "пн", "вт", "ср", "чт", "пт", "сб", "нд"};
static const char *const months[] = {"", "яну", "фев", "мар", "апр", "май", "юни", "юли", "авг", "сеп", "окт", "ное", "дек"};

static gboolean tick(gpointer d) {
    (void)d;
    GDateTime *now = g_date_time_new_now_local();
    int minute = g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now);
    if (minute != L.last_minute) {
        L.last_minute = minute;
        char t[16], dt[48];
        snprintf(t, sizeof t, "%d:%02d", minute / 60, minute % 60);
        snprintf(dt, sizeof dt, "%s, %d %s", days[g_date_time_get_day_of_week(now)], g_date_time_get_day_of_month(now),
                 months[g_date_time_get_month(now)]);
        set_text(L.clock, t);
        set_text(L.date, dt);
        if (L.theme == THEME_AUTO && theme_light() != L.light) style_apply();
    }
    g_date_time_unref(now);
    static int n;
    if (++n % 5 == 0) refresh_status();
    return G_SOURCE_CONTINUE;
}

/* ---------------------------------------------------------------------------------------------- home */
static const char *const delays[] = {"d1", "d2", "d3", "d4", "d5", "d6", "d7"};

static GtkWidget *tile(const char *ic, const char *color, const char *title, GtkWidget **sub, const char *subtext,
                       GCallback cb, gpointer data, int delay) {
    GtkWidget *box = vbox(0), *s = label(subtext, "tilesub"), *t = label(title, "tiletitle");
    gtk_widget_add_css_class(box, "tilebox");
    GtkWidget *sq = squircle(ic, color, NULL);
    gtk_widget_set_vexpand(sq, TRUE);
    gtk_label_set_xalign(GTK_LABEL(t), 0.5);
    gtk_label_set_xalign(GTK_LABEL(s), 0.5);
    gtk_box_append(GTK_BOX(box), sq);
    gtk_box_append(GTK_BOX(box), t);
    gtk_box_append(GTK_BOX(box), s);
    if (sub) *sub = s;
    GtkWidget *b = flat_button("tile", box, cb, data);
    gtk_widget_add_css_class(b, "rise");
    gtk_widget_add_css_class(b, delays[delay]);
    return b;
}

static void cp_update(void) {
    if (!L.cp_status) return;
    static const char *const actions[] = {"Свържи", "Стартиране…", "Чакам iPhone…", "Отвори CarPlay", "Отвори CarPlay"};
    const char *st = L.cp_text[0] ? L.cp_text
                     : L.cps == CPS_OFF ? (L.set.phone_name[0] ? L.set.phone_name : "Безжично или с USB кабел")
                     : L.cps == CPS_LIVE ? "CarPlay е на екрана"
                     : L.cps == CPS_HIDDEN ? "Свързан · докоснете, за да се върнете"
                                           : "Свързване…";
    set_text(L.cp_status, st);
    set_text(L.cp_action, actions[L.cps]);
    gtk_widget_remove_css_class(L.cp_action, "live");
    gtk_widget_remove_css_class(L.cp_action, "busy");
    gtk_widget_remove_css_class(L.cp_status, "breathing");
    if (L.cps == CPS_LIVE || L.cps == CPS_HIDDEN) gtk_widget_add_css_class(L.cp_action, "live");
    if (L.cps == CPS_STARTING || L.cps == CPS_WAITING) {
        gtk_widget_add_css_class(L.cp_action, "busy");
        gtk_widget_add_css_class(L.cp_status, "breathing");
    }
    gtk_widget_set_visible(L.cp_stop, L.cp != NULL && L.cp_in != NULL);
}

static void go_settings(gpointer cat) {
    show_category(GPOINTER_TO_INT(cat));
    gtk_stack_set_visible_child_name(GTK_STACK(L.stack), "settings");
}

static void go_home(void) {
    sheet_close();
    bz_stop(); /* Bluetooth scanning and pairing only while its page is open */
    L.wifi_scanned = FALSE;
    gtk_stack_set_visible_child_name(GTK_STACK(L.stack), "home");
}

static GtkWidget *home_page(void) {
    GtkWidget *grid = gtk_grid_new();
    gtk_widget_add_css_class(grid, "home");
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(grid), px(14));
    gtk_grid_set_row_spacing(GTK_GRID(grid), px(14));
    gtk_widget_set_vexpand(grid, TRUE);

    /* CarPlay: the big card, the first thing a driver needs */
    GtkWidget *cp = vbox(0), *card = vbox(0);
    gtk_widget_add_css_class(card, "cpbox");
    gtk_widget_set_vexpand(card, TRUE);
    GtkWidget *sq = squircle("cl-carplay", "green", "big");
    gtk_widget_set_halign(sq, GTK_ALIGN_START);
    gtk_widget_set_valign(sq, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(card), sq);
    GtkWidget *space = vbox(0);
    gtk_widget_set_vexpand(space, TRUE);
    gtk_box_append(GTK_BOX(card), space);
    gtk_box_append(GTK_BOX(card), label("CarPlay", "cptitle"));
    L.cp_status = label("", "cpstatus");
    gtk_box_append(GTK_BOX(card), L.cp_status);
    L.cp_action = gtk_label_new("");
    gtk_widget_add_css_class(L.cp_action, "cpaction");
    gtk_widget_set_halign(L.cp_action, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(card), L.cp_action);
    GtkWidget *cpb = flat_button("carplay", card, G_CALLBACK(on_carplay), NULL);
    gtk_widget_set_vexpand(cpb, TRUE);
    gtk_widget_add_css_class(cpb, "rise");
    gtk_widget_add_css_class(cpb, "d1");
    gtk_box_append(GTK_BOX(cp), cpb);
    L.cp_stop = gtk_button_new_with_label("Изключи CarPlay");
    gtk_widget_add_css_class(L.cp_stop, "action");
    gtk_widget_add_css_class(L.cp_stop, "stop");
    g_signal_connect_swapped(L.cp_stop, "clicked", G_CALLBACK(on_carplay_stop), NULL);
    gtk_box_append(GTK_BOX(cp), L.cp_stop);
    gtk_grid_attach(GTK_GRID(grid), cp, 0, 0, 2, 2);

    gtk_grid_attach(GTK_GRID(grid), tile("cl-globe", "teal", "Chrome", &L.sub_chrome, "Интернет", G_CALLBACK(open_browser), NULL, 1), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), tile("cl-terminal", "dark", "Терминал", NULL, "Команден ред", G_CALLBACK(open_terminal), NULL, 2), 3, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), tile("cl-volume", "red", "Звук", &L.sub_sound, "—", G_CALLBACK(go_settings), GINT_TO_POINTER(CAT_SOUND), 3), 4, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), tile("cl-display", "orange", "Екран", &L.sub_display, "—", G_CALLBACK(go_settings), GINT_TO_POINTER(CAT_DISPLAY), 4), 2, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), tile("cl-bluetooth", "blue", "Bluetooth", &L.sub_bt, "—", G_CALLBACK(go_settings), GINT_TO_POINTER(CAT_BT), 5), 3, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), tile("cl-settings", "gray", "Настройки", NULL, "Wi-Fi, система", G_CALLBACK(go_settings), GINT_TO_POINTER(CAT_WIFI), 6), 4, 1, 1, 1);
    cp_update();
    return grid;
}

/* -------------------------------------------------------------------------------------- settings rows */
static GtkWidget *section(GtkWidget *content, const char *title) {
    if (title) gtk_box_append(GTK_BOX(content), label(title, "sectiontitle"));
    GtkWidget *card = vbox(0);
    gtk_widget_add_css_class(card, "card");
    gtk_box_append(GTK_BOX(content), card);
    return card;
}

static void footnote(GtkWidget *content, const char *text) {
    GtkWidget *l = label(text, "footnote");
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_NONE);
    gtk_box_append(GTK_BOX(content), l);
}

static void card_add(GtkWidget *card, GtkWidget *row) {
    if (gtk_widget_get_first_child(card)) {
        GtkWidget *s = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(s, "sep");
        gtk_box_append(GTK_BOX(card), s);
    }
    gtk_box_append(GTK_BOX(card), row);
}

static GtkWidget *row_box(const char *title, const char *title_cls, GtkWidget *right) {
    GtkWidget *r = hbox(10), *t = label(title, "rowtitle");
    gtk_widget_add_css_class(r, "rowbox");
    if (title_cls) gtk_widget_add_css_class(t, title_cls);
    gtk_widget_set_hexpand(t, TRUE);
    gtk_box_append(GTK_BOX(r), t);
    if (right) gtk_box_append(GTK_BOX(r), right);
    return r;
}

static GtkWidget *value_label(const char *v, const char *cls) {
    GtkWidget *l = label(v ? v : "", "rowvalue");
    if (cls) gtk_widget_add_css_class(l, cls);
    return l;
}

static void info_row(GtkWidget *card, const char *title, const char *value, const char *cls) {
    card_add(card, row_box(title, NULL, value_label(value, cls)));
}

static GtkWidget *button_row(GtkWidget *card, const char *title, const char *title_cls, GtkWidget *right,
                             GCallback cb, gpointer data) {
    GtkWidget *b = flat_button("row", row_box(title, title_cls, right), cb, data);
    card_add(card, b);
    return b;
}

static GtkWidget *check_mark(gboolean on) {
    GtkWidget *i = icon("cl-check", 22);
    gtk_widget_add_css_class(i, "rowicon-plain");
    gtk_widget_set_opacity(i, on ? 1 : 0);
    return i;
}

static GtkWidget *switch_new(gboolean on, GCallback cb) {
    GtkWidget *s = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(s), on);
    gtk_widget_set_valign(s, GTK_ALIGN_CENTER);
    g_signal_connect(s, "notify::active", cb, NULL);
    return s;
}

static void slider_step(GtkButton *b, GtkRange *s) {
    gtk_range_set_value(s, gtk_range_get_value(s) + GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "step")));
}

/* A slider between big − and + buttons. */
static GtkWidget *slider_row(GtkWidget *card, int value, int lo, int hi, GCallback changed, GtkWidget **value_out) {
    GtkWidget *r = hbox(6), *minus = flat_button("round", icon("cl-minus", 22), NULL, NULL);
    GtkWidget *plus = flat_button("round", icon("cl-plus", 22), NULL, NULL);
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, 1);
    gtk_widget_add_css_class(r, "rowbox");
    gtk_scale_set_draw_value(GTK_SCALE(s), FALSE);
    gtk_range_set_value(GTK_RANGE(s), value);
    gtk_widget_set_hexpand(s, TRUE);
    gtk_widget_set_size_request(r, -1, px(76));
    GtkWidget *v = value_label("", NULL);
    gtk_label_set_width_chars(GTK_LABEL(v), 5);
    gtk_label_set_xalign(GTK_LABEL(v), 1);
    *value_out = v;
    g_signal_connect(s, "value-changed", changed, v);
    g_object_set_data(G_OBJECT(minus), "step", GINT_TO_POINTER(-5));
    g_object_set_data(G_OBJECT(plus), "step", GINT_TO_POINTER(5));
    for (GtkWidget *b = minus; b; b = b == minus ? plus : NULL) {
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        g_signal_connect(b, "clicked", G_CALLBACK(slider_step), s);
    }
    gtk_box_append(GTK_BOX(r), minus);
    gtk_box_append(GTK_BOX(r), s);
    gtk_box_append(GTK_BOX(r), plus);
    gtk_box_append(GTK_BOX(r), v);
    card_add(card, r);
    g_signal_emit_by_name(s, "value-changed");
    return s;
}

static GtkWidget *segments(const char *const *names, int n, int selected, GCallback cb) {
    GtkWidget *box = hbox(0);
    gtk_widget_add_css_class(box, "segments");
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    for (int i = 0; i < n; i++) {
        GtkWidget *b = flat_button("seg", gtk_label_new(names[i]), NULL, NULL);
        if (i == selected) gtk_widget_add_css_class(b, "selected");
        g_signal_connect_swapped(b, "clicked", cb, GINT_TO_POINTER(i));
        gtk_box_append(GTK_BOX(box), b);
    }
    return box;
}

static gboolean building; /* a page is being made: its controls report their first value, nothing to apply */

static gboolean reshow(gpointer cat) {
    if (L.category == GPOINTER_TO_INT(cat) && !strcmp(gtk_stack_get_visible_child_name(GTK_STACK(L.stack)), "settings"))
        show_category(L.category);
    return G_SOURCE_REMOVE;
}
static void reshow_later(int ms) { g_timeout_add(ms, reshow, GINT_TO_POINTER(L.category)); }

/* ---------------------------------------------------------------------------------------------- sound */
static int pending_volume, pending_brightness;

static gboolean volume_apply(gpointer d) {
    (void)d;
    sys_volume_set(pending_volume);
    L.volume_timer = 0;
    return G_SOURCE_REMOVE;
}

static void volume_changed(GtkRange *r, GtkWidget *v) {
    int val = (int)lrint(gtk_range_get_value(r));
    char t[16];
    snprintf(t, sizeof t, "%d%%", val);
    gtk_label_set_text(GTK_LABEL(v), t);
    if (building) return;
    L.volume = val;
    set_text(L.sub_sound, t);
    set_text(L.vol_text, t);
    pending_volume = val;
    if (!L.volume_timer) L.volume_timer = g_timeout_add(60, volume_apply, NULL);
}

static void mute_changed(GtkSwitch *s) {
    if (building) return;
    L.muted = gtk_switch_get_active(s);
    sys_mute_set(L.muted);
    refresh_status();
}

static void sink_clicked(gpointer id) {
    sys_sink_set(GPOINTER_TO_INT(id));
    reshow_later(300);
}

static void page_sound(GtkWidget *c) {
    GtkWidget *card = section(c, NULL), *v;
    if (L.volume < 0) {
        info_row(card, "Сила на звука", "няма PipeWire", NULL);
    } else {
        slider_row(card, L.volume, 0, 100, G_CALLBACK(volume_changed), &v);
        card_add(card, row_box("Без звук", NULL, switch_new(L.muted, G_CALLBACK(mute_changed))));
    }
    sys_sink sinks[12];
    int n = sys_sinks(sinks, 12);
    if (n) {
        GtkWidget *out = section(c, "ИЗХОД");
        for (int i = 0; i < n; i++)
            button_row(out, sinks[i].name, NULL, check_mark(sinks[i].current), G_CALLBACK(sink_clicked),
                       GINT_TO_POINTER(sinks[i].id));
    }
}

/* ---------------------------------------------------------------------------------------------- screen */
static gboolean brightness_apply(gpointer d) {
    (void)d;
    sys_brightness_set(&L.disp, pending_brightness);
    prefs_save();
    L.brightness_timer = 0;
    return G_SOURCE_REMOVE;
}

static void brightness_changed(GtkRange *r, GtkWidget *v) {
    int val = (int)lrint(gtk_range_get_value(r));
    char t[16];
    snprintf(t, sizeof t, "%d%%", val);
    gtk_label_set_text(GTK_LABEL(v), t);
    if (building) return;
    L.brightness = pending_brightness = val;
    if (!L.brightness_timer) L.brightness_timer = g_timeout_add(80, brightness_apply, NULL);
}

static void theme_clicked(gpointer i) {
    L.theme = GPOINTER_TO_INT(i);
    prefs_save();
    style_apply();
    reshow_later(10);
}

static void refresh_toggled(GtkSwitch *s) {
    if (building) return;
    L.refresh_after_carplay = gtk_switch_get_active(s);
    prefs_save();
}

static void refresh_now(void) {
    refresh_display(NULL);
    toast("Екранът се опреснява…");
}

/* Resolution: changed only when the driver picks one, and back by itself unless kept within 15 s. */
static char res_old[24], res_new[24];

static void res_revert(void) {
    if (res_old[0]) sys_display_set_mode(&L.disp, res_old);
    res_old[0] = 0;
}

static void res_keep(void) { res_old[0] = 0; }

static void res_sheet(void);

static gboolean res_tick(gpointer d) {
    (void)d;
    if (--L.sheet_left <= 0) {
        L.sheet_timer = 0;
        sheet_close();
        res_revert();
        return G_SOURCE_REMOVE;
    }
    res_sheet();
    return G_SOURCE_REMOVE;
}

static void res_sheet(void) {
    static const sheet_button b[] = {{"Върни", NULL, res_revert}, {"Запази", "primary", res_keep}};
    char text[160];
    snprintf(text, sizeof text, "Ако екранът не изглежда добре, след %d s се връща на %s.", L.sheet_left, res_old);
    sheet_open("Запазване на резолюцията?", text, b, 2);
    snprintf(L.sheet_mode, sizeof L.sheet_mode, "resolution");
    L.sheet_timer = g_timeout_add(1000, res_tick, NULL);
}

static void res_clicked(gpointer mode) {
    if (!strcmp(mode, L.disp.mode)) return;
    snprintf(res_old, sizeof res_old, "%s", L.disp.mode);
    snprintf(res_new, sizeof res_new, "%s", (const char *)mode);
    sys_display_set_mode(&L.disp, res_new);
    L.sheet_left = 15;
    res_sheet();
}

static void page_display(GtkWidget *c) {
    GtkWidget *card = section(c, NULL), *v;
    slider_row(card, L.brightness, 10, 100, G_CALLBACK(brightness_changed), &v);
    static const char *const themes[] = {"Тъмна", "Светла", "Авто"};
    card_add(card, row_box("Тема", NULL, segments(themes, 3, L.theme, G_CALLBACK(theme_clicked))));
    if (!sys_has_backlight())
        footnote(c, "Този екран няма подсветка, която компютърът управлява: яркостта се намалява в картината.");

    sys_display_get(&L.disp);
    if (L.disp.n_modes) {
        char title[64];
        snprintf(title, sizeof title, "РЕЗОЛЮЦИЯ · %s", L.disp.output);
        GtkWidget *res = section(c, title);
        static char modes[24][24];
        for (int i = 0; i < L.disp.n_modes; i++) {
            snprintf(modes[i], sizeof modes[i], "%s", L.disp.modes[i]);
            char shown[32];
            int w = 0, h = 0;
            sscanf(modes[i], "%dx%d", &w, &h);
            snprintf(shown, sizeof shown, "%d × %d", w, h);
            button_row(res, shown, NULL, check_mark(!strcmp(modes[i], L.disp.mode)), G_CALLBACK(res_clicked), modes[i]);
        }
    }
    GtkWidget *fix = section(c, "СЛЕД CARPLAY");
    card_add(fix, row_box("Опресняване на екрана", NULL, switch_new(L.refresh_after_carplay, G_CALLBACK(refresh_toggled))));
    button_row(fix, "Опресни сега", "link", NULL, G_CALLBACK(refresh_now), NULL);
    footnote(c, "Когато CarPlay върне екрана, той се пуска отново на същата резолюция: така не остава черен.");
}

/* ------------------------------------------------------------------------------------------- Bluetooth */
static GtkWidget *bt_mine, *bt_near; /* the lists on the open page; NULL once it is gone */
static char bt_key[2048], bt_sel[80];

/* *slot follows w and turns NULL when w is destroyed */
static void weak_set(GtkWidget **slot, GtkWidget *w) {
    if (*slot) g_object_remove_weak_pointer(G_OBJECT(*slot), (gpointer *)slot);
    *slot = w;
    if (w) g_object_add_weak_pointer(G_OBJECT(w), (gpointer *)slot);
}

static void box_clear(GtkWidget *box) {
    for (GtkWidget *c; (c = gtk_widget_get_first_child(box));) gtk_box_remove(GTK_BOX(box), c);
}

static void bt_toggled(GtkSwitch *s) {
    if (building) return;
    if (!gtk_switch_get_active(s)) bz_stop();
    sys_bt_power(gtk_switch_get_active(s));
    L.bt_on = gtk_switch_get_active(s);
    reshow_later(1500);
}

static void bt_yes(void) { bz_answer(TRUE); }
static void bt_no(void) { bz_answer(FALSE); }

static void bt_confirm(const char *name, guint32 passkey) {
    static const sheet_button b[] = {{"Отказ", NULL, bt_no}, {"Сдвои", "primary", bt_yes}};
    char title[96], text[200];
    snprintf(title, sizeof title, "Сдвояване с %s", name);
    if (passkey) snprintf(text, sizeof text, "Проверете дали на %s се вижда кодът %06u.", name, passkey);
    else snprintf(text, sizeof text, "%s иска да се свърже с колата.", name);
    sheet_open(title, text, b, 2);
    snprintf(L.sheet_mode, sizeof L.sheet_mode, "bt");
}

static void bt_cancel(void) {
    if (!strcmp(L.sheet_mode, "bt")) sheet_close();
}

static void bt_fill(void);

static void bt_done(const char *name, const char *error) {
    char t[160];
    if (error) snprintf(t, sizeof t, "Сдвояването с %s не стана", name);
    else snprintf(t, sizeof t, "%s е сдвоено", name);
    bt_cancel();
    toast(t);
    bt_fill();
}

static void bt_connect_sel(void) { bz_connect(bt_sel, TRUE); toast("Свързване…"); }
static void bt_disconnect_sel(void) { bz_connect(bt_sel, FALSE); toast("Прекъсване…"); }
static void bt_forget_sel(void) { bz_forget(bt_sel); }

static void bt_mine_clicked(GtkWidget *b) {
    snprintf(bt_sel, sizeof bt_sel, "%s", (const char *)g_object_get_data(G_OBJECT(b), "path"));
    gboolean connected = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "connected"));
    static const sheet_button on[] = {{"Забрави", "danger", bt_forget_sel}, {"Отказ", NULL, NULL},
                                      {"Свържи", "primary", bt_connect_sel}};
    static const sheet_button off[] = {{"Забрави", "danger", bt_forget_sel}, {"Отказ", NULL, NULL},
                                       {"Прекъсни", "primary", bt_disconnect_sel}};
    sheet_open(g_object_get_data(G_OBJECT(b), "name"),
               connected ? "Свързано е. „Забрави“ го изтрива: после трябва да се сдвои отново."
                         : "Не е свързано. „Забрави“ го изтрива: после трябва да се сдвои отново.",
               connected ? off : on, 3);
}

static void bt_near_clicked(GtkWidget *b) {
    char t[120];
    snprintf(t, sizeof t, "Сдвояване с %s…", (const char *)g_object_get_data(G_OBJECT(b), "name"));
    toast(t);
    bz_pair(g_object_get_data(G_OBJECT(b), "path"));
}

static void bt_row(GtkWidget *card, const bz_device *d, gboolean mine) {
    GtkWidget *right = mine ? value_label(d->connected ? "Свързано" : "Не е свързано", d->connected ? "ok" : NULL)
                            : NULL;
    GtkWidget *b = button_row(card, d->name, NULL, right, NULL, NULL);
    g_object_set_data_full(G_OBJECT(b), "path", g_strdup(d->path), g_free);
    g_object_set_data_full(G_OBJECT(b), "name", g_strdup(d->name), g_free);
    g_object_set_data(G_OBJECT(b), "connected", GINT_TO_POINTER(d->connected));
    g_signal_connect(b, "clicked", G_CALLBACK(mine ? bt_mine_clicked : bt_near_clicked), NULL);
}

/* the two lists again, only when what they show changed (a scan reports signal strength all the time) */
static void bt_fill(void) {
    if (!bt_mine || !bt_near) return;
    bz_device mine[16], near[24];
    int n = bz_devices(mine, 16, TRUE), m = bz_devices(near, 24, FALSE);
    GString *key = g_string_new(NULL);
    for (int i = 0; i < n; i++) g_string_append_printf(key, "%s|%s|%d;", mine[i].path, mine[i].name, mine[i].connected);
    g_string_append_c(key, '#');
    for (int i = 0; i < m; i++) g_string_append_printf(key, "%s|%s;", near[i].path, near[i].name);
    gboolean same = !strcmp(key->str, bt_key);
    snprintf(bt_key, sizeof bt_key, "%s", key->str);
    g_string_free(key, TRUE);
    if (same) return;
    box_clear(bt_mine);
    for (int i = 0; i < n; i++) bt_row(bt_mine, &mine[i], TRUE);
    if (!n) info_row(bt_mine, "Няма сдвоени устройства", NULL, NULL);
    box_clear(bt_near);
    for (int i = 0; i < m; i++) bt_row(bt_near, &near[i], FALSE);
    if (!m) {
        GtkWidget *r = row_box("Търсене…", NULL, NULL);
        gtk_widget_add_css_class(r, "breathing");
        card_add(bt_near, r);
    }
}

static void page_bt(GtkWidget *c) {
    gboolean on = sys_bt_powered();
    GtkWidget *card = section(c, NULL);
    card_add(card, row_box("Bluetooth", NULL, switch_new(on, G_CALLBACK(bt_toggled))));
    weak_set(&bt_mine, NULL);
    weak_set(&bt_near, NULL);
    static const bz_ui ui = {bt_fill, bt_confirm, bt_cancel, bt_done};
    if (!on || !bz_start(&ui)) {
        footnote(c, on ? "Услугата Bluetooth не отговаря." : "Безжичният CarPlay намира iPhone по Bluetooth.");
        return;
    }
    weak_set(&bt_mine, section(c, "МОИТЕ УСТРОЙСТВА"));
    weak_set(&bt_near, section(c, "ДРУГИ УСТРОЙСТВА"));
    bt_key[0] = 0;
    bt_fill();
    footnote(c, "Докоснете устройство, за да го сдвоите. Докато сте тук, колата се вижда и от телефона.");
}

/* ------------------------------------------------------------------------------------------------ Wi-Fi */
static char wifi_sel[64];
static GtkWidget *wifi_entry;

static void wifi_home(void) {
    if (L.cp) cp_stop(TRUE);
    else sys_wifi_release();
    toast("Wi-Fi се връща към домашната мрежа…");
    reshow_later(6000);
}

static void wifi_home_ask(void) {
    if (!L.cp) { wifi_home(); return; }
    static const sheet_button b[] = {{"Отказ", NULL, NULL}, {"Спри CarPlay", "danger", wifi_home}};
    sheet_open("CarPlay ползва Wi-Fi", "Картата е една: домашната мрежа се връща, когато CarPlay спре.", b, 2);
}

static void wifi_password(gboolean wrong);

typedef struct { char ssid[64]; gboolean known, with_password; } wifi_job;

static gboolean reshow_wifi(gpointer d) { (void)d; return reshow(GINT_TO_POINTER(CAT_WIFI)); }

static void wifi_joined(GObject *src, GAsyncResult *res, gpointer d) {
    wifi_job *j = d;
    char *err = NULL, t[160];
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, NULL, &err, NULL) &&
                  g_subprocess_get_successful(G_SUBPROCESS(src));
    gboolean secrets = !ok && err && (strstr(err, "ecrets") || strstr(err, "assword"));
    if (ok) snprintf(t, sizeof t, "Свързан с %s", j->ssid), toast(t);
    else if (secrets) {
        snprintf(wifi_sel, sizeof wifi_sel, "%s", j->ssid);
        if (j->with_password) sys_wifi_forget(j->ssid); /* no half-made profile with a wrong password */
        wifi_password(j->with_password || j->known);
    } else snprintf(t, sizeof t, "Няма връзка с %s", j->ssid), toast(t);
    g_free(err);
    g_free(j);
    g_timeout_add(600, reshow_wifi, NULL);
}

static void wifi_join(const char *ssid, const char *password, gboolean known) {
    if (password && known) sys_wifi_forget(ssid); /* a new password replaces the saved one */
    char **argv = sys_wifi_connect_argv(ssid, password), t[120];
    GSubprocess *p = g_subprocess_newv((const char *const *)argv,
                                       G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE, NULL);
    g_strfreev(argv);
    if (!p) { toast("nmcli липсва"); return; }
    wifi_job *j = g_new0(wifi_job, 1);
    snprintf(j->ssid, sizeof j->ssid, "%s", ssid);
    j->known = known, j->with_password = password != NULL;
    g_subprocess_communicate_utf8_async(p, NULL, NULL, wifi_joined, j);
    g_object_unref(p);
    snprintf(t, sizeof t, "Свързване с %s…", ssid);
    toast(t);
}

static void wifi_password_ok(void) {
    const char *pw = wifi_entry ? gtk_editable_get_text(GTK_EDITABLE(wifi_entry)) : "";
    if (strlen(pw) < 8) { toast("Паролата е поне 8 знака"); wifi_password(FALSE); return; }
    char *copy = g_strdup(pw);
    wifi_join(wifi_sel, copy, TRUE);
    g_free(copy);
}

static void wifi_entry_activate(void) {
    sheet_close();
    wifi_password_ok();
}

static void wifi_password(gboolean wrong) {
    static const sheet_button b[] = {{"Отказ", NULL, NULL}, {"Свържи", "primary", wifi_password_ok}};
    GtkWidget *text = sheet_open(wifi_sel, wrong ? "Грешна парола. Опитайте отново." : "Парола за мрежата", b, 2);
    GtkWidget *e = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(e), TRUE);
    gtk_widget_add_css_class(e, "sheetentry");
    gtk_box_insert_child_after(GTK_BOX(gtk_widget_get_parent(text)), e, text);
    g_signal_connect_swapped(e, "activate", G_CALLBACK(wifi_entry_activate), NULL);
    weak_set(&wifi_entry, e);
    gtk_widget_grab_focus(e);
}

static void wifi_clicked(GtkWidget *b) {
    const char *ssid = g_object_get_data(G_OBJECT(b), "ssid");
    gboolean secure = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "secure"));
    gboolean known = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "known"));
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "in_use"))) return;
    snprintf(wifi_sel, sizeof wifi_sel, "%s", ssid);
    if (!secure || known) wifi_join(ssid, NULL, known);
    else wifi_password(FALSE);
}

static void page_wifi(GtkWidget *c) {
    char ssid[64];
    gboolean hotspot;
    sys_wifi(ssid, sizeof ssid, &hotspot);
    if (hotspot) {
        GtkWidget *card = section(c, NULL);
        info_row(card, "Мрежа", "точка за достъп на CarPlay", NULL);
        button_row(card, "Домашен Wi-Fi", "link", NULL, G_CALLBACK(wifi_home_ask), NULL);
        footnote(c, "Безжичният CarPlay превръща Wi-Fi картата в точка за достъп за iPhone. Мрежите се виждат, "
                    "когато CarPlay спре.");
        return;
    }
    if (!L.wifi_scanned) {
        L.wifi_scanned = TRUE;
        sys_wifi_rescan();
        reshow_later(5000);
    }
    sys_wifi_net nets[24];
    int n = sys_wifi_list(nets, 24);
    GtkWidget *card = section(c, "МРЕЖИ");
    for (int i = 0; i < n; i++) {
        GtkWidget *right = hbox(10);
        if (nets[i].in_use) gtk_box_append(GTK_BOX(right), value_label("Свързан", "ok"));
        if (nets[i].secure) {
            GtkWidget *lock = icon("cl-lock", 18);
            gtk_widget_add_css_class(lock, "rowicon-plain");
            gtk_widget_set_opacity(lock, 0.6);
            gtk_box_append(GTK_BOX(right), lock);
        }
        GtkWidget *bars = icon("cl-wifi", 22);
        gtk_widget_add_css_class(bars, "rowicon-plain");
        gtk_widget_set_opacity(bars, nets[i].signal >= 67 ? 1 : nets[i].signal >= 34 ? 0.7 : 0.4);
        gtk_box_append(GTK_BOX(right), bars);
        GtkWidget *b = button_row(card, nets[i].ssid, NULL, right, NULL, NULL);
        g_signal_connect(b, "clicked", G_CALLBACK(wifi_clicked), NULL);
        g_object_set_data_full(G_OBJECT(b), "ssid", g_strdup(nets[i].ssid), g_free);
        g_object_set_data(G_OBJECT(b), "secure", GINT_TO_POINTER(nets[i].secure));
        g_object_set_data(G_OBJECT(b), "known", GINT_TO_POINTER(nets[i].known));
        g_object_set_data(G_OBJECT(b), "in_use", GINT_TO_POINTER(nets[i].in_use));
    }
    if (!n) {
        GtkWidget *r = row_box("Търсене…", NULL, NULL);
        gtk_widget_add_css_class(r, "breathing");
        card_add(card, r);
    }
    footnote(c, "Безжичният CarPlay ползва същата Wi-Fi карта: докато е пуснат, колата не е в тази мрежа.");
}

/* ----------------------------------------------------------------------------------------------- CarPlay */
static void cp_usb(void) {
    if (!L.cp) cp_start("usb");
}

static void page_carplay(GtkWidget *c) {
    char *path = config_path("diplay", "settings.json");
    gboolean known = cp_settings_load(&L.set, path) == 0;
    g_free(path);
    static const char *const states[] = {"Изключен", "Стартиране", "Чака iPhone", "На екрана", "Свързан"};
    GtkWidget *card = section(c, NULL);
    info_row(card, "Състояние", states[L.cps], L.cps >= CPS_LIVE ? "ok" : NULL);
    if (L.cp_text[0]) {
        GtkWidget *l = label(L.cp_text, "footnote");
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_NONE);
        card_add(card, l);
    }
    info_row(card, "iPhone", L.set.phone_name[0] ? L.set.phone_name : "не е избран", NULL);
    info_row(card, "Връзка", !strcmp(cp_default_mode(&L.set), "usb") ? "USB" : "Безжично", NULL);
    GtkWidget *act = section(c, NULL);
    if (L.cp) {
        if (L.cps >= CPS_LIVE) button_row(act, "Отвори CarPlay", "link", NULL, G_CALLBACK(on_carplay), NULL);
        button_row(act, "Изключи CarPlay", "danger", NULL, G_CALLBACK(on_carplay_stop), NULL);
    } else {
        button_row(act, "Свържи", "link", NULL, G_CALLBACK(on_carplay), NULL);
        button_row(act, "Свържи с USB кабел", "link", NULL, G_CALLBACK(cp_usb), NULL);
    }
    GtkWidget *more = section(c, NULL);
    button_row(more, "Още настройки на CarPlay", NULL, icon("cl-chevron", 18), G_CALLBACK(open_carplay_settings), NULL);
    footnote(c, known ? "iPhone, начин на свързване, зареждане и картина се избират в настройките на DiPlay."
                      : "DiPlay още не е настроен: изберете iPhone в „Още настройки на CarPlay“.");
}

/* ------------------------------------------------------------------------------------------------ system */
static void do_suspend(void) { sys_power("suspend"); }
static void do_reboot(void) { sys_power("reboot"); }
static void do_poweroff(void) { sys_power("poweroff"); }
static void do_logout(void) { cp_stop(TRUE); sys_logout(); }

static void ask(const char *title, const char *text, const char *yes, void (*cb)(void)) {
    sheet_button b[] = {{"Отказ", NULL, NULL}, {yes, "danger", cb}};
    sheet_open(title, text, b, 2);
}
static void ask_suspend(void) { ask("Сън?", "Компютърът заспива; събужда се с бутона.", "Сън", do_suspend); }
static void ask_reboot(void) { ask("Рестарт?", "CarPlay и отворените приложения се затварят.", "Рестарт", do_reboot); }
static void ask_poweroff(void) { ask("Изключване?", "CarPlay и отворените приложения се затварят.", "Изключи", do_poweroff); }
static void ask_logout(void) {
    ask("Изход от сесията?", "Връща екрана за вход, откъдето може да изберете работния плот LXQt.", "Изход", do_logout);
}

static void page_system(GtkWidget *c) {
    int used, total, t = sys_temperature();
    sys_memory(&used, &total);
    char mem[48], temp[16];
    snprintf(mem, sizeof mem, "%d от %d MB", used, total);
    snprintf(temp, sizeof temp, t < 0 ? "—" : "%d °C", t);
    GtkWidget *card = section(c, NULL);
    info_row(card, "Памет", mem, NULL);
    info_row(card, "Температура", temp, t >= 85 ? "danger" : NULL);
    info_row(card, "Версия", VERSION, NULL);
    GtkWidget *p = section(c, NULL);
    button_row(p, "Сън", "link", NULL, G_CALLBACK(ask_suspend), NULL);
    button_row(p, "Рестарт", "link", NULL, G_CALLBACK(ask_reboot), NULL);
    button_row(p, "Изключване", "danger", NULL, G_CALLBACK(ask_poweroff), NULL);
    GtkWidget *o = section(c, NULL);
    button_row(o, "Изход към работния плот", NULL, icon("cl-chevron", 18), G_CALLBACK(ask_logout), NULL);
}

/* ---------------------------------------------------------------------------------------------- settings */
static const struct { const char *name, *icon, *color; void (*page)(GtkWidget *); } cats[N_CAT] = {
    {"Звук", "cl-volume", "red", page_sound},           {"Екран", "cl-display", "orange", page_display},
    {"Bluetooth", "cl-bluetooth", "blue", page_bt},      {"Wi-Fi", "cl-wifi", "blue", page_wifi},
    {"CarPlay", "cl-carplay", "green", page_carplay},    {"Система", "cl-system", "gray", page_system},
};

static gboolean drop_page(gpointer w) {
    GtkWidget *page = w;
    if (gtk_widget_get_parent(page) == L.cat_stack && gtk_stack_get_visible_child(GTK_STACK(L.cat_stack)) != page)
        gtk_stack_remove(GTK_STACK(L.cat_stack), page);
    g_object_unref(page);
    return G_SOURCE_REMOVE;
}

static void show_category(int cat) {
    if (cat != CAT_BT) bz_stop();
    if (cat != CAT_WIFI) L.wifi_scanned = FALSE;
    L.category = cat;
    for (int i = 0; i < N_CAT; i++) {
        if (i == cat) gtk_widget_add_css_class(L.rail[i], "selected");
        else gtk_widget_remove_css_class(L.rail[i], "selected");
    }
    set_text(L.title, cats[cat].name);
    GtkWidget *content = vbox(0), *scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(content, "content");
    building = TRUE;
    cats[cat].page(content);
    building = FALSE;
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), content);
    GtkWidget *old = gtk_stack_get_visible_child(GTK_STACK(L.cat_stack));
    char name[16];
    snprintf(name, sizeof name, "p%d", ++L.page_serial);
    gtk_stack_add_named(GTK_STACK(L.cat_stack), scroll, name);
    gtk_stack_set_visible_child(GTK_STACK(L.cat_stack), scroll);
    if (old) g_timeout_add(400, drop_page, g_object_ref(old));
}

static void rail_clicked(gpointer cat) {
    if (GPOINTER_TO_INT(cat) != L.category) show_category(GPOINTER_TO_INT(cat));
}

static GtkWidget *settings_page(void) {
    GtkWidget *page = vbox(0), *header = hbox(0), *body = hbox(0), *rail = vbox(0);
    gtk_widget_add_css_class(header, "header");
    GtkWidget *back = hbox(4);
    gtk_box_append(GTK_BOX(back), icon("cl-back", 22));
    gtk_box_append(GTK_BOX(back), gtk_label_new("Начало"));
    gtk_box_append(GTK_BOX(header), flat_button("backbtn", back, G_CALLBACK(go_home), NULL));
    L.title = label("", "pagetitle");
    gtk_box_append(GTK_BOX(header), L.title);
    gtk_box_append(GTK_BOX(page), header);
    gtk_widget_add_css_class(rail, "railbox");
    for (int i = 0; i < N_CAT; i++) {
        GtkWidget *row = hbox(0);
        gtk_box_append(GTK_BOX(row), squircle(cats[i].icon, cats[i].color, "small"));
        gtk_box_append(GTK_BOX(row), label(cats[i].name, "raillabel"));
        L.rail[i] = flat_button("rail", row, G_CALLBACK(rail_clicked), GINT_TO_POINTER(i));
        gtk_box_append(GTK_BOX(rail), L.rail[i]);
    }
    L.cat_stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(L.cat_stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(L.cat_stack), 180);
    gtk_widget_set_hexpand(L.cat_stack, TRUE);
    gtk_widget_set_vexpand(L.cat_stack, TRUE);
    gtk_box_append(GTK_BOX(body), rail);
    gtk_box_append(GTK_BOX(body), L.cat_stack);
    gtk_widget_set_vexpand(body, TRUE);
    gtk_box_append(GTK_BOX(page), body);
    return page;
}

/* --------------------------------------------------------------------------------------------- window */
static GtkWidget *chip(const char *ic, GtkWidget **img, GtkWidget **text) {
    GtkWidget *b = hbox(0), *i = icon(ic, 18), *t = label("", NULL);
    gtk_box_append(GTK_BOX(b), i);
    gtk_box_append(GTK_BOX(b), t);
    gtk_widget_add_css_class(b, "chip");
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    if (img) *img = i;
    *text = t;
    return b;
}

/* ------------------------------------------------------------------------------------- mouse and touch */
/* A finger hides the pointer and the hover look (a touchscreen has nothing to hover); the mouse brings both
   back. The window gets every event first and lets it through. */
static gboolean touching;

static void input_mode(gboolean touch) {
    if (touch == touching) return;
    touching = touch;
    for (GtkWidget *w = L.win; w; w = w == L.win ? L.pill : NULL) {
        if (touch) gtk_widget_add_css_class(w, "touch");
        else gtk_widget_remove_css_class(w, "touch");
        gtk_widget_set_cursor_from_name(w, touch ? "none" : NULL);
    }
}

static gboolean on_any_event(GtkEventControllerLegacy *c, GdkEvent *e) {
    (void)c;
    GdkEventType t = gdk_event_get_event_type(e);
    GdkDevice *d = gdk_event_get_device(e);
    if (!d) return FALSE;
    GdkInputSource src = gdk_device_get_source(d);
    if (t == GDK_TOUCH_BEGIN || src == GDK_SOURCE_TOUCHSCREEN) input_mode(TRUE);
    else if ((t == GDK_MOTION_NOTIFY || t == GDK_BUTTON_PRESS || t == GDK_SCROLL) &&
             (src == GDK_SOURCE_MOUSE || src == GDK_SOURCE_TOUCHPAD || src == GDK_SOURCE_TRACKPOINT))
        input_mode(FALSE);
    return FALSE;
}

static void watch_input(GtkWidget *w) {
    GtkEventController *c = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(c, GTK_PHASE_CAPTURE);
    g_signal_connect(c, "event", G_CALLBACK(on_any_event), NULL);
    gtk_widget_add_controller(w, c);
}

/* Settings: a finger from the left edge back to the home screen, as on an iPhone. */
static double edge_x;

static void edge_begin(GtkGestureDrag *g, double x, double y) {
    (void)y;
    edge_x = x;
    if (x > px(28)) gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_DENIED);
}

static void edge_end(GtkGestureDrag *g, double dx, double dy) {
    (void)g;
    if (edge_x <= px(28) && dx > px(110) && fabs(dy) < dx) go_home();
}

static void edge_swipe(GtkWidget *page) {
    GtkGesture *g = gtk_gesture_drag_new();
    gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(g), TRUE);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE);
    g_signal_connect(g, "drag-begin", G_CALLBACK(edge_begin), NULL);
    g_signal_connect(g, "drag-end", G_CALLBACK(edge_end), NULL);
    gtk_widget_add_controller(page, GTK_EVENT_CONTROLLER(g));
}

static void build(void) {
    sheet_close();
    if (L.toast_timer) g_source_remove(L.toast_timer), L.toast_timer = 0;
    GtkWidget *root = vbox(0), *bar = hbox(0);
    gtk_widget_add_css_class(bar, "statusbar");
    L.clock = label("", "clock");
    L.date = label("", "date");
    gtk_widget_set_valign(L.date, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(bar), L.clock);
    gtk_box_append(GTK_BOX(bar), L.date);
    GtkWidget *fill = hbox(0);
    gtk_widget_set_hexpand(fill, TRUE);
    gtk_box_append(GTK_BOX(bar), fill);
    gtk_box_append(GTK_BOX(bar), chip("cl-wifi", &L.wifi_img, &L.wifi_text));
    gtk_box_append(GTK_BOX(bar), chip("cl-bluetooth", NULL, &L.bt_text));
    gtk_box_append(GTK_BOX(bar), chip("cl-volume", &L.vol_img, &L.vol_text));
    gtk_box_append(GTK_BOX(root), bar);

    L.stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(L.stack), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_transition_duration(GTK_STACK(L.stack), 320);
    gtk_widget_set_vexpand(L.stack, TRUE);
    gtk_stack_add_named(GTK_STACK(L.stack), home_page(), "home");
    GtkWidget *settings = settings_page();
    edge_swipe(settings);
    gtk_stack_add_named(GTK_STACK(L.stack), settings, "settings");
    gtk_box_append(GTK_BOX(root), L.stack);

    L.overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(L.overlay), root);
    L.toast = gtk_label_new("");
    gtk_widget_add_css_class(L.toast, "toast");
    gtk_widget_add_css_class(L.toast, "hidden");
    gtk_widget_set_halign(L.toast, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(L.toast, GTK_ALIGN_END);
    gtk_widget_set_can_target(L.toast, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(L.overlay), L.toast);
    gtk_window_set_child(GTK_WINDOW(L.win), L.overlay);

    L.last_minute = -1;
    tick(NULL);
    status *s = g_new0(status, 1); /* the last status at once, a fresh one shortly */
    *s = (status){L.volume, L.muted, L.bt_on, L.hotspot, "", L.disp};
    snprintf(s->ssid, sizeof s->ssid, "%s", L.ssid);
    GTask *t = g_task_new(NULL, NULL, status_done, NULL);
    g_task_return_pointer(t, s, g_free);
    g_object_unref(t);
    refresh_status();
}

static void scale_from(int w, int h) {
    L.w = w, L.h = h;
    L.u = MIN(w / 800.0, h / 480.0);
}

static void geometry_changed(GdkMonitor *m) {
    GdkRectangle g;
    gdk_monitor_get_geometry(m, &g);
    if (g.width == L.w && g.height == L.h) return;
    gboolean res = !strcmp(L.sheet_mode, "resolution");
    scale_from(g.width, g.height);
    style_apply();
    build();
    if (res && res_old[0]) res_sheet(); /* the countdown goes on at the new size */
}

static void pill_mapped(void) { g_timeout_add_once(30, (GSourceOnceFunc)x11_place_pill, NULL); }

static void pill_update(void) {
    if (!L.pill) return;
    /* whenever another window is in front, whoever started it (blueman, a dialog, a forked app) */
    gboolean show = !gtk_window_is_active(GTK_WINDOW(L.win));
    if (show != gtk_widget_get_visible(L.pill)) gtk_widget_set_visible(L.pill, show);
}

static void present(void) {
    gtk_window_present(GTK_WINDOW(L.win));
    x11_raise_self(); /* focus stealing prevention could keep it behind an app */
    if (strcmp(gtk_stack_get_visible_child_name(GTK_STACK(L.stack)), "home") && !L.sheet) go_home();
}

static void make_pill(void) {
    L.pill = gtk_window_new();
    gtk_application_add_window(L.app, GTK_WINDOW(L.pill));
    gtk_window_set_title(GTK_WINDOW(L.pill), "car-launcher-home");
    gtk_window_set_decorated(GTK_WINDOW(L.pill), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(L.pill), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(L.pill), px(76), px(76));
    gtk_widget_add_css_class(L.pill, "cl-pill");
    GtkWidget *b = flat_button("pill", icon("cl-home", 30), G_CALLBACK(present), NULL);
    gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    gtk_window_set_child(GTK_WINDOW(L.pill), b);
    g_signal_connect_swapped(L.pill, "map", G_CALLBACK(pill_mapped), NULL);
}

/* ----------------------------------------------------------------------------------------------- shot */
static char shot_path[512], shot_page[32];

static gboolean shot_take(gpointer d) {
    (void)d;
    int w = gtk_widget_get_width(L.win), h = gtk_widget_get_height(L.win);
    GdkPaintable *p = gtk_widget_paintable_new(L.win);
    GtkSnapshot *s = gtk_snapshot_new();
    gdk_paintable_snapshot(p, s, w, h);
    GskRenderNode *node = gtk_snapshot_free_to_node(s);
    int ok = 0;
    if (node) {
        GdkTexture *t = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(L.win)), node,
                                                    &GRAPHENE_RECT_INIT(0, 0, w, h));
        ok = gdk_texture_save_to_png(t, shot_path);
        g_object_unref(t);
        gsk_render_node_unref(node);
    }
    g_object_unref(p);
    fprintf(stderr, "shot: %s %dx%d %s\n", shot_path, w, h, ok ? "saved" : "FAILED");
    g_application_quit(G_APPLICATION(L.app));
    return G_SOURCE_REMOVE;
}

static gboolean shot_page_open(gpointer d) {
    (void)d;
    static const char *const names[N_CAT] = {"sound", "display", "bluetooth", "wifi", "carplay", "system"};
    for (int i = 0; i < N_CAT; i++)
        if (!strcmp(shot_page, names[i])) go_settings(GINT_TO_POINTER(i));
    if (!strcmp(shot_page, "sheet")) ask_poweroff();
    if (!strcmp(shot_page, "pair")) go_settings(GINT_TO_POINTER(CAT_BT)), bt_confirm("iPhone на Денис", 123456);
    if (!strcmp(shot_page, "password"))
        go_settings(GINT_TO_POINTER(CAT_WIFI)), snprintf(wifi_sel, sizeof wifi_sel, "Todor Todorov"), wifi_password(TRUE);
    if (!strcmp(shot_page, "toast")) toast("CarPlay е спрян: Wi-Fi се връща към домашната мрежа");
    g_timeout_add(1300, shot_take, NULL);
    return G_SOURCE_REMOVE;
}

/* -------------------------------------------------------------------------------------------- startup */
static void find_data(void) {
    const char *env = g_getenv("CAR_LAUNCHER_DATA");
    char exe[512] = "";
    long n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    exe[n > 0 ? n : 0] = 0;
    char *dir = g_path_get_dirname(exe), *local = g_build_filename(dir, "data", NULL);
    snprintf(L.data, sizeof L.data, "%s",
             env ? env : g_file_test(local, G_FILE_TEST_IS_DIR) ? local : "/usr/share/car-launcher");
    g_free(local);
    g_free(dir);
}

static gboolean after_start(gpointer d) {
    (void)d;
    if (L.brightness != 100) {
        sys_display_get(&L.disp);
        sys_brightness_set(&L.disp, L.brightness);
    }
    autoconnect();
    return G_SOURCE_REMOVE;
}

static void start_ui(const char *window, const char *shot) {
    find_data();
    prefs_load();
    char *css_file = g_build_filename(L.data, "style.css", NULL), *icons = g_build_filename(L.data, "icons", NULL);
    if (!g_file_get_contents(css_file, &L.css_template, NULL, NULL)) {
        fprintf(stderr, "car-launcher: no %s\n", css_file);
        L.css_template = g_strdup("");
    }
    GdkDisplay *display = gdk_display_get_default();
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(display), icons);
    g_free(css_file);
    g_free(icons);
    /* the pointer the session chose (car-launcher-session sizes it for the screen) */
    const char *ct = g_getenv("XCURSOR_THEME"), *cs = g_getenv("XCURSOR_SIZE");
    GtkSettings *gs = gtk_settings_get_for_display(display);
    if (ct) g_object_set(gs, "gtk-cursor-theme-name", ct, NULL);
    if (cs && atoi(cs) > 0) g_object_set(gs, "gtk-cursor-theme-size", atoi(cs), NULL);
    L.css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(L.css), GTK_STYLE_PROVIDER_PRIORITY_USER);
    L.volume = -1;
    char *path = config_path("diplay", "settings.json");
    cp_settings_load(&L.set, path);
    g_free(path);

    L.win = gtk_application_window_new(L.app);
    gtk_window_set_title(GTK_WINDOW(L.win), "Car Launcher");
    gtk_window_set_decorated(GTK_WINDOW(L.win), FALSE);
    gtk_widget_add_css_class(L.win, "cl");
    int w = 0, h = 0;
    const char *size = shot ? shot : window;
    if (size && sscanf(size, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
        gtk_window_set_default_size(GTK_WINDOW(L.win), w, h);
        gtk_window_set_resizable(GTK_WINDOW(L.win), FALSE);
    } else {
        GdkMonitor *m = g_list_model_get_item(gdk_display_get_monitors(display), 0);
        GdkRectangle g = {0, 0, 800, 480};
        if (m) {
            gdk_monitor_get_geometry(m, &g);
            g_signal_connect(m, "notify::geometry", G_CALLBACK(geometry_changed), NULL);
            g_object_unref(m);
        }
        w = g.width, h = g.height;
        gtk_window_fullscreen(GTK_WINDOW(L.win));
    }
    scale_from(w, h);
    if (!shot) make_pill();
    style_apply();
    build();
    g_signal_connect_swapped(L.win, "notify::is-active", G_CALLBACK(pill_update), NULL);
    watch_input(L.win);
    if (L.pill) watch_input(L.pill);
    gtk_window_present(GTK_WINDOW(L.win));
    g_timeout_add_seconds(1, tick, NULL);
    if (shot) {
        char **part = g_strsplit(shot, ":", 3); /* WxH:file.png[:page] */
        snprintf(shot_path, sizeof shot_path, "%s", part[0] && part[1] ? part[1] : "shot.png");
        snprintf(shot_page, sizeof shot_page, "%s", part[0] && part[1] && part[2] ? part[2] : "home");
        g_strfreev(part);
        g_timeout_add(400, shot_page_open, NULL);
    } else if (!window) {
        g_timeout_add(1500, after_start, NULL); /* not when only trying it: no CarPlay, the brightness alone */
    }
}

static int on_command_line(GApplication *app, GApplicationCommandLine *cl) {
    (void)app;
    GVariantDict *o = g_application_command_line_get_options_dict(cl);
    const char *shot = NULL, *window = NULL;
    g_variant_dict_lookup(o, "shot", "&s", &shot);
    g_variant_dict_lookup(o, "window", "&s", &window);
    if (!L.win) {
        L.shot = shot != NULL;
        start_ui(window, shot);
    } else present();
    return 0;
}

static gboolean on_sigterm(gpointer d) {
    (void)d;
    g_application_quit(G_APPLICATION(L.app));
    return G_SOURCE_REMOVE;
}

static void on_shutdown(void) {
    bz_stop();
    cp_stop(FALSE);
    app_stop(&L.chrome);
}

int main(int argc, char **argv) {
    gboolean alone = FALSE; /* a picture, or a try in a window: next to the session's launcher, not into it */
    for (int i = 1; i < argc; i++) alone |= !strcmp(argv[i], "--shot") || !strcmp(argv[i], "--window");
    L.app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE | (alone ? G_APPLICATION_NON_UNIQUE : 0));
    static const GOptionEntry opts[] = {
        {"home", 0, 0, G_OPTION_ARG_NONE, NULL, "Bring the launcher to the front", NULL},
        {"shot", 0, 0, G_OPTION_ARG_STRING, NULL, "Save a picture and exit", "WxH:file.png[:page]"},
        {"window", 0, 0, G_OPTION_ARG_STRING, NULL, "Run in a window of this size", "WxH"},
        {NULL, 0, 0, 0, NULL, NULL, NULL},
    };
    g_application_add_main_option_entries(G_APPLICATION(L.app), opts);
    g_signal_connect(L.app, "command-line", G_CALLBACK(on_command_line), NULL);
    g_signal_connect_swapped(L.app, "shutdown", G_CALLBACK(on_shutdown), NULL);
    /* the session ending: stop CarPlay and Bluetooth scanning as on a normal quit */
    g_unix_signal_add(SIGTERM, on_sigterm, NULL);
    int r = g_application_run(G_APPLICATION(L.app), argc, argv);
    g_object_unref(L.app);
    return r;
}
