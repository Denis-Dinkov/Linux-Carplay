/* The head-unit UI on LVGL: a car home screen (clock, the CarPlay tile, sound, brightness, iPhone, settings),
 * the connecting screen, the iPhone picker and settings, in Bulgarian. Sizes are dp/sp at 1024x600; on another
 * framebuffer everything is scaled. */
#include "ui.h"
#include "airplay.h"
#include "screen.h"
#include "util.h"
#ifdef HAVE_BT
#include "bt.h"
#endif

#include "lvgl.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <pthread.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* Night palette for a car: near-black so the screen does not light the cabin, one blue accent. */
#define C_BG 0x05080d
#define C_SURFACE 0x111823
#define C_BUTTON 0x1c2533
#define C_OUTLINE 0x283345
#define C_RAIL_SEL 0x15294a
#define C_TEXT 0xf4f7fb
#define C_MUTED 0x9aa7ba
#define C_ACCENT 0x4c9bff
#define C_ACCENT_PRESSED 0x2f7de0
#define C_ON_ACCENT 0x04101f
#define C_WARNING 0xffc06b
#define C_TRACK_OFF 0x2a3546
#define C_HERO_TOP 0x1f5fd6
#define C_HERO_BOTTOM 0x0f2f73
#define C_HERO_TEXT 0xd5e4ff

static ui_config cfg;
static int started;
static float scale = 1;
#define DP(x) ((int32_t)((x) * scale + 0.5f))

/* ---- state shared with the other threads ---- */
enum { ST_READY, ST_CONNECTING, ST_PROBLEM, ST_RUNNING };
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int st_kind = ST_READY, st_dirty = 1, redraw_pending, touch_down;
static char st_text[160];
static double touch_x, touch_y;

static void set_status(int kind, const char *text) {
    if (!started) return;
    pthread_mutex_lock(&mu);
    st_kind = kind;
    snprintf(st_text, sizeof st_text, "%s", text ? text : "");
    st_dirty = 1;
    pthread_mutex_unlock(&mu);
}
void ui_status_ready(void) { set_status(ST_READY, ""); }
void ui_status_connecting(const char *who) { set_status(ST_CONNECTING, who); }
void ui_status_problem(const char *text) { set_status(ST_PROBLEM, text); }
void ui_status_running(const char *how) { set_status(ST_RUNNING, how); }

void ui_touch(int down, double x, double y) {
    pthread_mutex_lock(&mu);
    touch_down = down, touch_x = x, touch_y = y;
    pthread_mutex_unlock(&mu);
}

static void on_redraw(void) {
    pthread_mutex_lock(&mu);
    redraw_pending = 1;
    pthread_mutex_unlock(&mu);
}

/* ---- framebuffer display ---- */
static int fb = -1;
static uint8_t *fbmem;
static struct fb_var_screeninfo var;
static struct fb_fix_screeninfo fix;
static int bytespp;

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    if (!fbmem) {
    } else if (fb < 0) { /* screenshot mode */
        int32_t w = lv_area_get_width(a);
        for (int32_t y = a->y1; y <= a->y2; y++)
            memcpy(fbmem + (size_t)y * fix.line_length + (size_t)a->x1 * bytespp, px + (size_t)(y - a->y1) * w * bytespp,
                   (size_t)w * bytespp);
    } else if (screen_get() == SCREEN_UI) {
        int32_t w = lv_area_get_width(a);
        for (int32_t y = a->y1; y <= a->y2; y++)
            memcpy(fbmem + (size_t)y * fix.line_length + (size_t)a->x1 * bytespp, px + (size_t)(y - a->y1) * w * bytespp,
                   (size_t)w * bytespp);
        if (lv_display_flush_is_last(d)) {
            var.yoffset = 0; /* tells DRM fbdev the frame changed (Intel PSR panels stay frozen otherwise) */
            ioctl(fb, FBIOPAN_DISPLAY, &var);
        }
    }
    lv_display_flush_ready(d);
}

static void read_cb(lv_indev_t *i, lv_indev_data_t *data) {
    (void)i;
    pthread_mutex_lock(&mu);
    data->point.x = (int32_t)(touch_x * (var.xres - 1));
    data->point.y = (int32_t)(touch_y * (var.yres - 1));
    data->state = touch_down && screen_get() == SCREEN_UI ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    pthread_mutex_unlock(&mu);
}

static uint32_t tick_cb(void) { return (uint32_t)(mono_ns() / 1000000); }

/* ---- fonts and the logo ---- */
static uint8_t *ttf_regular, *ttf_medium, *logo_png;
static size_t ttf_regular_n, ttf_medium_n, logo_png_n;
static lv_image_dsc_t logo;

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", cfg.assets, name);
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("ui: missing %s", path); return NULL; }
    bytes b = {0};
    uint8_t buf[65536];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0) bytes_put(&b, buf, r);
    fclose(f);
    *n = b.n;
    return b.b;
}

/* Fonts are made once per (weight, size) and kept: tiny_ttf rasterises glyphs on demand. */
static const lv_font_t *font(int sp, int medium) {
    static struct { int sp, medium; lv_font_t *f; } cache[48];
    static int n;
    for (int i = 0; i < n; i++)
        if (cache[i].sp == sp && cache[i].medium == medium) return cache[i].f;
    uint8_t *d = medium ? ttf_medium : ttf_regular;
    size_t len = medium ? ttf_medium_n : ttf_regular_n;
    lv_font_t *f = d ? lv_tiny_ttf_create_data(d, len, DP(sp)) : NULL;
    if (!f) return LV_FONT_DEFAULT;
    if (n < 48) cache[n].sp = sp, cache[n].medium = medium, cache[n++].f = f;
    return f;
}

/* ---- widgets ----
 * Rules for use while driving: everything you touch is at least 76 dp (about 9 mm on a 6.5" screen) with
 * 16 dp between targets; every place is one tap from home and has a big Back; no typing and no scrolling on
 * home; text is short, at least 18 sp, white on near-black (contrast above 12:1); one accent colour means
 * "the thing to press"; overlays close by themselves after 8 s so the screen goes back to its glanceable state. */
static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, int sp, uint32_t color, int medium) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font(sp, medium), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(l, DP(3), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    return l;
}

/* LVGL's symbol glyphs only come in the built-in Montserrat sizes. */
static lv_obj_t *icon(lv_obj_t *parent, const char *symbol, int dp, uint32_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, DP(dp) >= 36 ? &lv_font_montserrat_48 : &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static void spacer(lv_obj_t *parent, int dp) {
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, DP(dp), DP(dp));
}

static void pressed_look(lv_obj_t *o, uint32_t pressed) {
    lv_obj_set_style_bg_color(o, lv_color_hex(pressed), LV_STATE_PRESSED);
    lv_obj_set_style_transform_scale(o, 246, LV_STATE_PRESSED); /* a small "push" so a tap is felt without looking */
    lv_obj_set_style_transform_pivot_x(o, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(o, LV_PCT(50), 0);
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, int primary, int height_dp, lv_event_cb_t cb, void *user) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_PCT(100), DP(height_dp));
    lv_obj_set_style_radius(b, DP(height_dp / 3), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_ACCENT : C_BUTTON), 0);
    pressed_look(b, primary ? C_ACCENT_PRESSED : C_OUTLINE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font(22, 1), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(primary ? C_ON_ACCENT : C_TEXT), 0);
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

static lv_obj_t *logo_image(lv_obj_t *parent, int dp) {
    lv_obj_t *img = lv_image_create(parent);
    if (logo_png) lv_image_set_src(img, &logo);
    lv_obj_set_size(img, DP(dp), DP(dp));
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
    return img;
}

static lv_obj_t *page(void) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(scr, DP(24), 0);
    lv_obj_set_style_pad_top(scr, DP(16), 0);
    lv_obj_set_style_pad_row(scr, DP(16), 0);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    return scr;
}

/* ---- volume and brightness (amixer, /sys/class/backlight) ---- */
static int volume_get(void) {
    FILE *p = popen("amixer -M get Master 2>/dev/null", "r");
    if (!p) return -1;
    char line[256];
    int v = -1;
    while (fgets(line, sizeof line, p)) {
        char *b = strchr(line, '[');
        if (b && v < 0 && strchr(b, '%')) v = atoi(b + 1);
    }
    pclose(p);
    return v;
}
static void volume_set(int v) {
    char c[96];
    snprintf(c, sizeof c, "amixer -q -M sset Master %d%% unmute 2>/dev/null", v);
    if (system(c)) LOG("ui: could not set the volume");
}

static char backlight[256];
static int backlight_max;
static int brightness_get(void) {
    if (!backlight[0]) {
        DIR *d = opendir("/sys/class/backlight");
        struct dirent *e;
        while (d && (e = readdir(d)))
            if (e->d_name[0] != '.') { snprintf(backlight, sizeof backlight, "/sys/class/backlight/%s", e->d_name); break; }
        if (d) closedir(d);
        if (!backlight[0]) return -1;
        char p[300];
        snprintf(p, sizeof p, "%s/max_brightness", backlight);
        FILE *f = fopen(p, "r");
        if (!f || fscanf(f, "%d", &backlight_max) != 1) backlight_max = 0;
        if (f) fclose(f);
    }
    if (backlight_max <= 0) return -1;
    char p[300];
    snprintf(p, sizeof p, "%s/brightness", backlight);
    FILE *f = fopen(p, "r");
    int b = -1;
    if (f && fscanf(f, "%d", &b) != 1) b = -1;
    if (f) fclose(f);
    return b < 0 ? -1 : (b * 100 + backlight_max / 2) / backlight_max;
}
static void brightness_set(int v) {
    char p[300];
    snprintf(p, sizeof p, "%s/brightness", backlight);
    FILE *f = fopen(p, "w");
    if (!f) { LOG("ui: cannot write %s", p); return; }
    fprintf(f, "%d", (v < 5 ? 5 : v) * backlight_max / 100); /* never fully dark */
    fclose(f);
}

/* ---- screens ---- */
static void show_home(void);
static void show_settings(int category);
static void show_picker(void);
static lv_obj_t *home_status, *home_problem, *home_action, *home_clock, *home_date, *volume_value, *connecting_layer;

static void on_back(lv_event_t *e) { (void)e; show_home(); }

static void on_connect(lv_event_t *e) {
    (void)e;
    pthread_mutex_lock(&mu);
    int running = st_kind == ST_RUNNING;
    pthread_mutex_unlock(&mu);
    if (running) { screen_ui_wanted(0); return; } /* CarPlay is on: show it */
#ifdef HAVE_BT
    bt_connect_now(NULL);
#endif
    ui_status_connecting("");
}
static void on_disconnect(lv_event_t *e) {
    (void)e;
#ifdef HAVE_BT
    bt_set_enabled(0);
#endif
    airplay_disconnect();
    ui_status_ready();
}
static void on_choose(lv_event_t *e) { (void)e; show_picker(); }
static void on_settings(lv_event_t *e) { (void)e; show_settings(0); }

static const char *phone_name(void) {
#ifdef HAVE_BT
    static bt_device d[16];
    int n = bt_paired(d, 16);
    for (int i = 0; i < n; i++)
        if (!strcasecmp(d[i].mac, cfg.set->iphone)) return d[i].name;
    if (n == 1) return d[0].name;
#endif
    return "iPhone";
}

/* The clock and date in the status bar ("14:32", "нд, 13 дек"). */
static void clock_tick(lv_timer_t *t) {
    (void)t;
    if (!home_clock) return;
    static const char *days[] = {"нд", "пн", "вт", "ср", "чт", "пт", "сб"};
    static const char *months[] = {"яну", "фев", "мар", "апр", "май", "юни", "юли", "авг", "сеп", "окт", "ное", "дек"};
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char s[48];
    snprintf(s, sizeof s, "%02d:%02d", tm.tm_hour, tm.tm_min);
    if (strcmp(lv_label_get_text(home_clock), s)) lv_label_set_text(home_clock, s);
    snprintf(s, sizeof s, "%s, %d %s", days[tm.tm_wday], tm.tm_mday, months[tm.tm_mon]);
    if (strcmp(lv_label_get_text(home_date), s)) lv_label_set_text(home_date, s);
}

static void chip(lv_obj_t *row, const char *symbol, const char *text, uint32_t color) {
    lv_obj_t *c = box(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(c, DP(8), 0);
    lv_obj_set_style_pad_hor(c, DP(14), 0);
    lv_obj_set_style_pad_ver(c, DP(8), 0);
    lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_SURFACE), 0);
    icon(c, symbol, 24, color);
    if (text) {
        lv_obj_t *l = label(c, text, 18, C_TEXT, 1);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
    }
}

/* clock | date ............ Wi-Fi band · Bluetooth */
static void status_bar(lv_obj_t *scr) {
    lv_obj_t *row = box(scr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, DP(12), 0);
    lv_obj_set_height(row, DP(56));
    home_clock = label(row, "", 40, C_TEXT, 1);
    lv_obj_set_width(home_clock, LV_SIZE_CONTENT);
    home_date = label(row, "", 20, C_MUTED, 0);
    lv_obj_set_width(home_date, 0);
    lv_obj_set_flex_grow(home_date, 1);
    lv_obj_set_style_pad_left(home_date, DP(6), 0);
    if (cfg.set->wireless) {
        const char *band = cfg.set->wifi_mode == WIFI_HOTSPOT ? cfg.wifi_channel > 14 ? "5 GHz" : "2.4 GHz" : "Wi-Fi";
        chip(row, LV_SYMBOL_WIFI, band, cfg.wireless_ready ? C_ACCENT : C_WARNING);
    }
#ifdef HAVE_BT
    chip(row, LV_SYMBOL_BLUETOOTH, NULL, C_ACCENT);
#endif
    clock_tick(NULL);
}

static lv_obj_t *tile(lv_obj_t *parent, const char *symbol, const char *title, const char *value, lv_event_cb_t cb) {
    lv_obj_t *t = lv_button_create(parent);
    lv_obj_remove_style_all(t);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_set_width(t, 0);
    lv_obj_set_height(t, LV_PCT(100));
    lv_obj_set_style_radius(t, DP(28), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(C_SURFACE), 0);
    lv_obj_set_style_border_width(t, DP(1), 0);
    lv_obj_set_style_border_color(t, lv_color_hex(C_OUTLINE), 0);
    pressed_look(t, C_BUTTON);
    lv_obj_set_style_pad_all(t, DP(18), 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    icon(t, symbol, 48, C_ACCENT);
    lv_obj_t *col = box(t, LV_FLEX_FLOW_COLUMN);
    label(col, title, 22, C_TEXT, 1);
    lv_obj_t *v = label(col, value, 18, C_MUTED, 0);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    if (cb) lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);
    return v;
}

static void show_level(int brightness);
static void on_volume(lv_event_t *e) { (void)e; show_level(0); }
static void on_brightness(lv_event_t *e) { (void)e; show_level(1); }

/* Home: the status bar, then the big CarPlay tile and four tiles (two taps at most to anything). */
static void show_home(void) {
    lv_obj_t *scr = page();
    status_bar(scr);
    lv_obj_t *main = box(scr, LV_FLEX_FLOW_ROW);
    lv_obj_set_height(main, 0);
    lv_obj_set_flex_grow(main, 1);
    lv_obj_set_style_pad_column(main, DP(16), 0);

    lv_obj_t *cp = lv_button_create(main);
    lv_obj_remove_style_all(cp);
    lv_obj_set_width(cp, 0);
    lv_obj_set_flex_grow(cp, 11);
    lv_obj_set_height(cp, LV_PCT(100));
    lv_obj_set_style_radius(cp, DP(32), 0);
    lv_obj_set_style_bg_opa(cp, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(cp, lv_color_hex(C_HERO_TOP), 0);
    lv_obj_set_style_bg_grad_color(cp, lv_color_hex(C_HERO_BOTTOM), 0);
    lv_obj_set_style_bg_grad_dir(cp, LV_GRAD_DIR_VER, 0);
    pressed_look(cp, C_HERO_BOTTOM);
    lv_obj_set_style_pad_all(cp, DP(28), 0);
    lv_obj_set_flex_flow(cp, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cp, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(cp, on_connect, LV_EVENT_CLICKED, NULL);
    logo_image(cp, 120);
    spacer(cp, 12);
    lv_obj_t *l = label(cp, "CarPlay", 44, C_TEXT, 1);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    home_status = label(cp, "", 22, C_HERO_TEXT, 0);
    lv_obj_set_style_text_align(home_status, LV_TEXT_ALIGN_CENTER, 0);
    spacer(cp, 16);
    home_action = label(cp, "", 22, C_ON_ACCENT, 1); /* the pill that says what a tap does */
    lv_obj_set_width(home_action, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(home_action, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(home_action, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_radius(home_action, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(home_action, DP(28), 0);
    lv_obj_set_style_pad_ver(home_action, DP(12), 0);
    home_problem = label(cp, "", 17, C_WARNING, 0);
    lv_obj_set_style_text_align(home_problem, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(home_problem, DP(10), 0);

    lv_obj_t *grid = box(main, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(grid, 0);
    lv_obj_set_flex_grow(grid, 9);
    lv_obj_set_height(grid, LV_PCT(100));
    lv_obj_set_style_pad_row(grid, DP(16), 0);
    lv_obj_t *r1 = box(grid, LV_FLEX_FLOW_ROW), *r2 = box(grid, LV_FLEX_FLOW_ROW);
    for (lv_obj_t *r = r1; r; r = r == r1 ? r2 : NULL) {
        lv_obj_set_height(r, 0);
        lv_obj_set_flex_grow(r, 1);
        lv_obj_set_style_pad_column(r, DP(16), 0);
    }
    char s[32];
    int v = volume_get();
    snprintf(s, sizeof s, v < 0 ? "—" : "%d%%", v);
    volume_value = tile(r1, LV_SYMBOL_VOLUME_MAX, "Звук", s, on_volume);
    int b = brightness_get();
    if (b >= 0) {
        snprintf(s, sizeof s, "%d%%", b);
        tile(r1, LV_SYMBOL_IMAGE, "Яркост", s, on_brightness);
    } else
        tile(r1, LV_SYMBOL_POWER, "Изключи", "CarPlay", on_disconnect);
    tile(r2, LV_SYMBOL_BLUETOOTH, "iPhone", phone_name(), on_choose);
    tile(r2, LV_SYMBOL_SETTINGS, "Настройки", "Връзка, екран", on_settings);

    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_FADE_IN, 150, 0, 1);
    connecting_layer = NULL;
    pthread_mutex_lock(&mu);
    st_dirty = 1;
    pthread_mutex_unlock(&mu);
}

/* ---- overlays: a dimmed screen with one centred panel; they close by themselves after 8 s ---- */
static lv_obj_t *overlay;
static lv_timer_t *overlay_timer;
static void overlay_close(void) {
    if (overlay_timer) lv_timer_delete(overlay_timer);
    overlay_timer = NULL;
    if (overlay) lv_obj_delete(overlay);
    overlay = NULL;
}
static void overlay_timeout(lv_timer_t *t) { (void)t; overlay_timer = NULL; overlay_close(); show_home(); }
static void overlay_touched(void) { if (overlay_timer) lv_timer_reset(overlay_timer); }
static void on_overlay_done(lv_event_t *e) { (void)e; overlay_close(); show_home(); }

static lv_obj_t *overlay_open(int width_dp, int autoclose) {
    overlay_close();
    overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(overlay, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *d = box(overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(d, DP(width_dp));
    lv_obj_center(d);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(C_SURFACE), 0);
    lv_obj_set_style_radius(d, DP(32), 0);
    lv_obj_set_style_pad_all(d, DP(28), 0);
    lv_obj_set_style_pad_row(d, DP(16), 0);
    if (autoclose) overlay_timer = lv_timer_create(overlay_timeout, 8000, NULL);
    return d;
}

/* Volume or brightness: huge − and + either side of the value, a bar under it, and Done. */
static int level_brightness, level_value;
static lv_obj_t *level_label, *level_bar;
static void level_apply(int delta) {
    overlay_touched();
    level_value += delta;
    if (level_value < 0) level_value = 0;
    if (level_value > 100) level_value = 100;
    if (level_brightness) brightness_set(level_value);
    else volume_set(level_value);
    char s[16];
    snprintf(s, sizeof s, "%d%%", level_value);
    lv_label_set_text(level_label, s);
    lv_bar_set_value(level_bar, level_value, LV_ANIM_ON);
}
static void on_level(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    if (c == LV_EVENT_CLICKED || c == LV_EVENT_LONG_PRESSED_REPEAT) level_apply(step);
}

static lv_obj_t *round_button(lv_obj_t *parent, const char *symbol, lv_event_cb_t cb, void *user) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, DP(120), DP(120));
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_BUTTON), 0);
    pressed_look(b, C_OUTLINE);
    lv_obj_t *i = icon(b, symbol, 48, C_TEXT);
    lv_obj_center(i);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_add_event_cb(b, cb, LV_EVENT_LONG_PRESSED_REPEAT, user); /* hold to keep changing */
    return b;
}

static void show_level(int brightness) {
    level_brightness = brightness;
    level_value = brightness ? brightness_get() : volume_get();
    if (level_value < 0) level_value = 50;
    lv_obj_t *d = overlay_open(640, 1);
    lv_obj_t *head = box(d, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, DP(12), 0);
    icon(head, brightness ? LV_SYMBOL_IMAGE : LV_SYMBOL_VOLUME_MAX, 24, C_ACCENT);
    lv_obj_t *t = label(head, brightness ? "Яркост" : "Звук", 26, C_TEXT, 1);
    lv_obj_set_width(t, LV_SIZE_CONTENT);
    lv_obj_t *row = box(d, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    round_button(row, LV_SYMBOL_MINUS, on_level, (void *)(intptr_t)-5);
    level_label = label(row, "", 64, C_TEXT, 1);
    lv_obj_set_width(level_label, LV_SIZE_CONTENT);
    round_button(row, LV_SYMBOL_PLUS, on_level, (void *)(intptr_t)5);
    level_bar = lv_bar_create(d);
    lv_obj_set_size(level_bar, LV_PCT(100), DP(14));
    lv_obj_set_style_bg_color(level_bar, lv_color_hex(C_TRACK_OFF), 0);
    lv_obj_set_style_bg_color(level_bar, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_bar_set_range(level_bar, 0, 100);
    level_apply(0);
    button(d, "Готово", 1, 76, on_overlay_done, NULL);
}

/* The waiting screen while the iPhone connects. */
static void connecting_show(const char *who) {
    if (connecting_layer) return;
    connecting_layer = lv_obj_create(lv_layer_top());
    lv_obj_t *o = connecting_layer;
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(C_BG), 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *sp = lv_spinner_create(o);
    lv_obj_set_size(sp, DP(140), DP(140));
    lv_obj_set_style_arc_width(sp, DP(10), 0);
    lv_obj_set_style_arc_width(sp, DP(10), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, lv_color_hex(C_SURFACE), 0);
    lv_obj_set_style_arc_color(sp, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_t *lg = logo_image(sp, 80);
    lv_obj_center(lg);
    spacer(o, 28);
    char t[200];
    snprintf(t, sizeof t, "Свързване с %s", who && *who ? who : phone_name());
    lv_obj_t *l = label(o, t, 30, C_TEXT, 1);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    l = label(o, "Ако iPhone попита, разреши CarPlay.", 20, C_MUTED, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, DP(8), 0);
    spacer(o, 32);
    lv_obj_t *b = button(o, "Отказ", 0, 76, on_disconnect, NULL);
    lv_obj_set_width(b, DP(280));
}

static void connecting_hide(void) {
    if (connecting_layer) lv_obj_delete(connecting_layer);
    connecting_layer = NULL;
}

/* ---- Which iPhone? ---- */
static lv_obj_t *picker_countdown;
static lv_timer_t *picker_timer;
static int picker_left;
#ifdef HAVE_BT
static bt_device paired[16];
static int npaired;
#endif

static void picker_close(void) {
    if (picker_timer) lv_timer_delete(picker_timer);
    picker_timer = NULL;
    overlay_close();
}

static void pick(int i) {
#ifdef HAVE_BT
    if (i >= 0 && i < npaired) {
        snprintf(cfg.set->iphone, sizeof cfg.set->iphone, "%s", paired[i].mac);
        settings_save(cfg.set, cfg.state_dir);
        bt_connect_now(paired[i].mac);
        ui_status_connecting(paired[i].name);
    }
#else
    (void)i;
#endif
    picker_close();
    show_home();
}

static void on_pick(lv_event_t *e) { pick((int)(intptr_t)lv_event_get_user_data(e)); }
static void on_pick_cancel(lv_event_t *e) { (void)e; picker_close(); }

static void picker_tick(lv_timer_t *t) {
    (void)t;
#ifdef HAVE_BT
    if (--picker_left <= 0) { pick(0); return; }
    char s[120];
    snprintf(s, sizeof s, "Свързване с %s след %d s", npaired ? paired[0].name : "iPhone", picker_left);
    lv_label_set_text(picker_countdown, s);
#endif
}

static void show_picker(void) {
    lv_obj_t *d = overlay_open(600, 0);
    label(d, "Кой iPhone?", 28, C_TEXT, 1);
#ifdef HAVE_BT
    npaired = bt_paired(paired, 16);
    for (int i = 0; i < npaired && i < 4; i++) button(d, paired[i].name, i == 0, 84, on_pick, (void *)(intptr_t)i);
    if (!npaired) label(d, "Няма сдвоени телефони. Сдвои iPhone през Bluetooth.", 20, C_MUTED, 0);
    picker_left = 10;
    picker_countdown = label(d, "", 18, C_MUTED, 0);
    lv_obj_set_style_text_align(picker_countdown, LV_TEXT_ALIGN_CENTER, 0);
    if (npaired) { picker_timer = lv_timer_create(picker_tick, 1000, NULL); picker_tick(NULL); }
#else
    label(d, "Без Bluetooth (make BT=1).", 20, C_MUTED, 0);
#endif
    button(d, "Отказ", 0, 76, on_pick_cancel, NULL);
}

/* ---- Settings: big category buttons on the left, big switches on the right ---- */
static settings edit;
static const char *categories[] = {"Връзка", "Екран", "Информация"};

static void on_category(lv_event_t *e) { show_settings((int)(intptr_t)lv_event_get_user_data(e)); }

static void on_switch(lv_event_t *e) {
    int *field = lv_event_get_user_data(e);
    *field = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
}

/* A whole row is the target: the label and a big switch, 84 dp tall. */
static void toggle_row(lv_obj_t *parent, const char *text, int *field) {
    lv_obj_t *row = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_height(row, DP(84));
    lv_obj_set_style_pad_hor(row, DP(20), 0);
    lv_obj_set_style_radius(row, DP(24), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(C_SURFACE), 0);
    lv_obj_t *l = label(row, text, 22, C_TEXT, 0);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, DP(84), DP(46));
    lv_obj_set_ext_click_area(sw, DP(20));
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_TRACK_OFF), 0);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_TEXT), LV_PART_KNOB);
    if (*field) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, on_switch, LV_EVENT_VALUE_CHANGED, field);
}

/* Two choices as one big segmented control instead of small radio buttons. */
static lv_obj_t *seg_btn[2];
static int *seg_field, seg_values[2];
static void seg_paint(void) {
    for (int i = 0; i < 2; i++) {
        int on = *seg_field == seg_values[i];
        lv_obj_set_style_bg_color(seg_btn[i], lv_color_hex(on ? C_ACCENT : C_BUTTON), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(seg_btn[i], 0), lv_color_hex(on ? C_ON_ACCENT : C_TEXT), 0);
    }
}
static void on_seg(lv_event_t *e) { *seg_field = seg_values[(int)(intptr_t)lv_event_get_user_data(e)]; seg_paint(); }
static void segmented(lv_obj_t *parent, int *field, const char *a, int va, const char *b, int vb) {
    lv_obj_t *row = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, DP(12), 0);
    seg_field = field, seg_values[0] = va, seg_values[1] = vb;
    for (int i = 0; i < 2; i++) {
        seg_btn[i] = button(row, i ? b : a, 0, 84, on_seg, (void *)(intptr_t)i);
        lv_obj_set_width(seg_btn[i], 0);
        lv_obj_set_flex_grow(seg_btn[i], 1);
    }
    seg_paint();
}

static int fps60;
static void on_save(lv_event_t *e) {
    (void)e;
    edit.fps = fps60 ? 60 : 30;
    *cfg.set = edit;
    if (settings_save(cfg.set, cfg.state_dir)) { ui_status_problem("Настройките не се записаха."); return; }
    LOG("ui: settings saved; restarting");
    execv("/proc/self/exe", cfg.argv); /* Save and reconnect: start over with the new settings */
    LOG("ui: restart failed; the new settings apply on the next start");
}

static void show_settings(int category) {
    static int editing;
    if (!editing) edit = *cfg.set, fps60 = edit.fps == 60, editing = 1;
    overlay_close();
    lv_obj_t *scr = page();
    lv_obj_t *split = box(scr, LV_FLEX_FLOW_ROW);
    lv_obj_set_height(split, 0);
    lv_obj_set_flex_grow(split, 1);
    lv_obj_set_style_pad_column(split, DP(20), 0);
    lv_obj_t *rail = box(split, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(rail, DP(240));
    lv_obj_set_height(rail, LV_PCT(100));
    lv_obj_set_style_pad_row(rail, DP(12), 0);
    lv_obj_t *back = button(rail, LV_SYMBOL_LEFT "  Начало", 0, 84, on_back, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(back, 0), &lv_font_montserrat_24, 0);
    lv_label_set_text(lv_obj_get_child(back, 0), LV_SYMBOL_LEFT);
    lv_obj_t *bl = label(back, "Начало", 22, C_TEXT, 1);
    lv_obj_set_width(bl, LV_SIZE_CONTENT);
    lv_obj_align(lv_obj_get_child(back, 0), LV_ALIGN_LEFT_MID, DP(24), 0);
    lv_obj_align(bl, LV_ALIGN_LEFT_MID, DP(64), 0);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = button(rail, categories[i], 0, 76, on_category, (void *)(intptr_t)i);
        if (i == category) {
            lv_obj_set_style_bg_color(b, lv_color_hex(C_RAIL_SEL), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(C_ACCENT), 0);
        }
    }
    lv_obj_t *fill = box(rail, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_grow(fill, 1);
    button(rail, "Запази", 1, 84, on_save, NULL);

    lv_obj_t *content = box(split, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(content, 0);
    lv_obj_set_flex_grow(content, 1);
    lv_obj_set_height(content, LV_PCT(100));
    lv_obj_add_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_row(content, DP(12), 0);
    label(content, categories[category], 30, C_TEXT, 1);
    if (category == 0) {
        toggle_row(content, "Безжичен CarPlay", &edit.wireless);
        segmented(content, &edit.wifi_mode, "Точка за достъп", WIFI_HOTSPOT, "Същата Wi-Fi", WIFI_EXISTING);
        toggle_row(content, "Свързвай се сам при старт", &edit.autostart);
    } else if (category == 1) {
        toggle_row(content, "60 кадъра (иначе 30)", &fps60);
        toggle_row(content, "Десен волан", &edit.right_hand_drive);
    } else {
        char s[300];
        snprintf(s, sizeof s, "DiPlay за Linux %s\nБезжично: %s\nUSB: %s\niPhone: %s", cfg.version,
                 cfg.wireless_ready ? "готово" : "няма Wi-Fi мрежа", cfg.wired_available ? "има" : "няма (IMD=1)",
                 cfg.set->iphone[0] ? cfg.set->iphone : "не е избран");
        label(content, s, 20, C_MUTED, 0);
    }
    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_FADE_IN, 150, 0, 1);
    home_status = home_problem = home_action = home_clock = home_date = volume_value = NULL;
}

/* ---- status from the other threads ---- */
static void apply_status(lv_timer_t *t) {
    (void)t;
    pthread_mutex_lock(&mu);
    int dirty = st_dirty, kind = st_kind, redraw = redraw_pending;
    char text[160];
    snprintf(text, sizeof text, "%s", st_text);
    st_dirty = redraw_pending = 0;
    pthread_mutex_unlock(&mu);
    if (redraw) lv_obj_invalidate(lv_screen_active());
    if (!dirty) return;
    if (kind == ST_CONNECTING) connecting_show(text);
    else connecting_hide();
    if (!home_status) return;
    char s[160];
    snprintf(s, sizeof s, kind == ST_RUNNING ? "Работи \xc2\xb7 %s" : "%s", phone_name());
    lv_label_set_text(home_status, s);
    lv_label_set_text(home_action, kind == ST_RUNNING ? "Отвори" : kind == ST_CONNECTING ? "Свързване\xe2\x80\xa6" : "Свържи");
    const char *idle = cfg.wireless_ready || !cfg.set->wireless ? "" : "Няма Wi-Fi мрежа за CarPlay.";
    lv_label_set_text(home_problem, kind == ST_PROBLEM ? text : kind == ST_READY ? idle : "");
}

/* Screenshot mode: write the off-screen picture as PPM and exit. */
static const char *shot_path;
static void shot_tick(lv_timer_t *t) {
    (void)t;
    FILE *f = fopen(shot_path, "wb");
    if (f) {
        fprintf(f, "P6\n%u %u\n255\n", var.xres, var.yres);
        for (uint32_t i = 0; i < var.xres * var.yres; i++) {
            uint8_t *p = fbmem + (size_t)i * 4;
            uint8_t rgb[3] = {p[2], p[1], p[0]};
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
    LOG("ui: screenshot written to %s", shot_path);
    exit(0);
}

static lv_indev_t *pointer;
static int cursor_wanted, cursor_set;
void ui_cursor(int on) { cursor_wanted = on; }

/* a white dot with a dark ring, drawn by LVGL on the system layer */
static void cursor_tick(lv_timer_t *t) {
    (void)t;
    if (!cursor_wanted || cursor_set) return;
    lv_obj_t *c = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, DP(22), DP(22));
    lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_width(c, DP(3), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(C_BG), 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_translate_x(c, -DP(11), 0);
    lv_obj_set_style_translate_y(c, -DP(11), 0);
    lv_indev_set_cursor(pointer, c);
    cursor_set = 1;
}

static void *ui_main(void *arg) {
    (void)arg;
    for (;;) {
        lv_timer_handler();
        usleep(10000);
    }
    return NULL;
}

int ui_start(const ui_config *c) {
    cfg = *c;
    unsigned sw, shh;
    static char shot_buf[512];
    if (!strncmp(cfg.fbdev, "shot:", 5) && sscanf(cfg.fbdev + 5, "%ux%u:%511s", &sw, &shh, shot_buf) == 3) {
        shot_path = shot_buf;
        var.xres = sw, var.yres = shh, var.bits_per_pixel = 32;
        fix.line_length = sw * 4;
        fbmem = calloc((size_t)sw * shh, 4);
    } else {
        fb = open(cfg.fbdev, O_RDWR);
        if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &var) || ioctl(fb, FBIOGET_FSCREENINFO, &fix)) {
            LOG("ui: no framebuffer at %s; running without the UI", cfg.fbdev);
            return -1;
        }
        fbmem = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
        if (fbmem == MAP_FAILED) { LOG("ui: cannot map %s", cfg.fbdev); return -1; }
    }
    bytespp = (int)var.bits_per_pixel / 8;
    if (bytespp != 4 && bytespp != 2) { LOG("ui: %u bpp framebuffer not supported", var.bits_per_pixel); return -1; }
    float sx = var.xres / 1024.f, sy = var.yres / 600.f;
    scale = sx < sy ? sx : sy;

    ttf_regular = slurp("fonts/Roboto-Regular.ttf", &ttf_regular_n);
    ttf_medium = slurp("fonts/Roboto-Medium.ttf", &ttf_medium_n);
    logo_png = slurp("ic_carplay.png", &logo_png_n);
    if (logo_png) {
        logo.header.magic = LV_IMAGE_HEADER_MAGIC;
        logo.header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
        logo.data = logo_png;
        logo.data_size = (uint32_t)logo_png_n;
    }

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create((int32_t)var.xres, (int32_t)var.yres);
    lv_display_set_color_format(d, bytespp == 4 ? LV_COLOR_FORMAT_XRGB8888 : LV_COLOR_FORMAT_RGB565);
    size_t buf_n = (size_t)var.xres * (var.yres / 10 + 1) * bytespp;
    lv_display_set_buffers(d, malloc(buf_n), NULL, (uint32_t)buf_n, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush_cb);
    lv_indev_t *in = pointer = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, read_cb);
    lv_timer_create(cursor_tick, 200, NULL);

    started = 1;
    show_home();
    if (cfg.open_page && !strcmp(cfg.open_page, "settings")) show_settings(0);
    else if (cfg.open_page && !strcmp(cfg.open_page, "display")) show_settings(1);
    else if (cfg.open_page && !strcmp(cfg.open_page, "picker")) show_picker();
    else if (cfg.open_page && !strcmp(cfg.open_page, "volume")) show_level(0);
    else if (cfg.open_page && !strcmp(cfg.open_page, "connecting")) ui_status_connecting("iPhone на Денис");
    else if (cfg.open_page && !strcmp(cfg.open_page, "running")) ui_status_running("");
    lv_timer_create(apply_status, 100, NULL);
    lv_timer_create(clock_tick, 1000, NULL);
    if (shot_path) lv_timer_create(shot_tick, 1200, NULL);
    screen_on_ui(on_redraw);
    screen_ui_wanted(1);
    LOG("ui: %ux%u, scale %.2f", var.xres, var.yres, scale);
    pthread_t th;
    pthread_create(&th, NULL, ui_main, NULL);
    pthread_detach(th);
    return 0;
}
