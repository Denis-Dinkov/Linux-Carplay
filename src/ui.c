/* DiPlay-style UI on LVGL. Layout, wording, sizes and colours follow DiPlayActivity (home(), the wide
 * two-row layout for screens >= 850 dp, button(), card(), standardHeader()) and DiPlayPalette.DARK.
 * Sizes are DiPlay's dp/sp at the head unit's 1024x600; on a bigger framebuffer everything is scaled. */
#include "ui.h"
#include "airplay.h"
#include "screen.h"
#include "util.h"
#ifdef HAVE_BT
#include "bt.h"
#endif

#include "lvgl.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

/* DiPlayPalette.DARK */
#define C_BG 0x0c111b
#define C_SURFACE 0x151e2c
#define C_BUTTON 0x1f2b3d
#define C_OUTLINE 0x2a384b
#define C_RAIL_SEL 0x18365c
#define C_RAIL_SEL_OUTLINE 0x2a5282
#define C_TEXT 0xf1f5fc
#define C_MUTED 0xa8b6ca
#define C_ACCENT 0xa6c8ff
#define C_ON_ACCENT 0x0c111b
#define C_WARNING 0xffc480
#define C_SUCCESS 0x7fcd9a
#define C_ACCENT_TRACK 0x32588c
#define C_TRACK_OFF 0x2a384b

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
    if (screen_get() == SCREEN_UI) {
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
    static struct { int sp, medium; lv_font_t *f; } cache[24];
    static int n;
    for (int i = 0; i < n; i++)
        if (cache[i].sp == sp && cache[i].medium == medium) return cache[i].f;
    uint8_t *d = medium ? ttf_medium : ttf_regular;
    size_t len = medium ? ttf_medium_n : ttf_regular_n;
    lv_font_t *f = d ? lv_tiny_ttf_create_data(d, len, DP(sp)) : NULL;
    if (!f) return LV_FONT_DEFAULT;
    if (n < 24) cache[n].sp = sp, cache[n].medium = medium, cache[n++].f = f;
    return f;
}

/* ---- widgets in DiPlay's style ---- */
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

static void spacer(lv_obj_t *parent, int dp) {
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, DP(dp), DP(dp));
}

/* DiPlay button(): 18sp medium, 56dp tall unless told, radius min(24, h*20/56), BUTTON/BORDER or ACCENT. */
static lv_obj_t *button(lv_obj_t *parent, const char *text, int primary, int height_dp, lv_event_cb_t cb, void *user) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_PCT(100), DP(height_dp));
    int radius = height_dp * 20 / 56 < 24 ? height_dp * 20 / 56 : 24;
    lv_obj_set_style_radius(b, DP(radius), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_ACCENT : C_BUTTON), 0);
    lv_obj_set_style_border_width(b, DP(1), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(primary ? C_ACCENT : C_OUTLINE), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? 0x8fb4ec : C_OUTLINE), LV_STATE_PRESSED); /* ripple */
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font(18, 1), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(primary ? C_ON_ACCENT : C_TEXT), 0);
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

static lv_obj_t *card(lv_obj_t *parent) {
    lv_obj_t *c = box(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_SURFACE), 0);
    lv_obj_set_style_border_width(c, DP(1), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(C_OUTLINE), 0);
    lv_obj_set_style_radius(c, DP(20), 0);
    lv_obj_set_style_pad_all(c, DP(24), 0);
    return c;
}

static lv_obj_t *logo_image(lv_obj_t *parent, int dp) {
    lv_obj_t *img = lv_image_create(parent);
    if (logo_png) lv_image_set_src(img, &logo);
    lv_obj_set_size(img, DP(dp), DP(dp));
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
    return img;
}

/* A screen: BG, scrollable column with DiPlay's 32/24 dp padding. */
static lv_obj_t *page(void) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_left(scr, DP(32), 0);
    lv_obj_set_style_pad_right(scr, DP(32), 0);
    lv_obj_set_style_pad_top(scr, DP(24), 0);
    lv_obj_set_style_pad_bottom(scr, DP(32), 0);
    lv_obj_set_style_pad_row(scr, 0, 0);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    return scr;
}

/* ---- screens ---- */
static void show_home(void);
static void show_settings(int category);
static void show_picker(void);
static lv_obj_t *home_status, *home_problem, *home_title, *connect_btn, *disconnect_btn, *connecting_layer;

static void on_car_home(lv_event_t *e) { (void)e; screen_ui_wanted(0); } /* back to the head unit's launcher */
static void on_back(lv_event_t *e) { (void)e; show_home(); }

/* standardHeader(): logo 36, "DiPlay" 26sp medium, and Car home / Back on the right. */
static void header(lv_obj_t *scr, const char *title, int home) {
    lv_obj_t *row = box(scr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_height(row, DP(52));
    logo_image(row, 36);
    lv_obj_t *t = label(row, title, 26, C_TEXT, 1);
    lv_obj_set_style_pad_left(t, DP(12), 0);
    lv_obj_set_width(t, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_t *b = button(row, home ? "Car home" : "Back", 0, 52, home ? on_car_home : on_back, NULL);
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(b, DP(16), 0);
    spacer(scr, 24);
}

static void on_connect(lv_event_t *e) {
    (void)e;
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
static void on_usb(lv_event_t *e) {
    (void)e;
    ui_status_problem(cfg.wired_available ? "Plug your iPhone into a USB data port and unlock it."
                                          : "USB CarPlay needs diplay built with IMD=1.");
}
static void on_settings(lv_event_t *e) { (void)e; show_settings(0); }

static const char *wireless_hint(void) {
    if (!cfg.set->wireless) return "Wireless CarPlay is off. Turn it on in Settings, or connect with USB.";
    if (cfg.set->wifi_mode == WIFI_EXISTING)
        return "Existing Wi-Fi \xc2\xb7 Keep both devices on the same Wi-Fi and Bluetooth on. No car hotspot is needed.";
    return "Built-in car hotspot \xc2\xb7 Keep the car\xe2\x80\x99s hotspot, Bluetooth and your iPhone\xe2\x80\x99s Wi-Fi on.";
}

/* home(): the wide layout (>= 850 dp): hero | logo, then the Wireless CarPlay card | USB and Settings. */
static void show_home(void) {
    lv_obj_t *scr = page();
    header(scr, "DiPlay", 1);
    lv_obj_t *top = box(scr, LV_FLEX_FLOW_ROW), *bottom;
    lv_obj_set_style_pad_column(top, DP(40), 0);
    lv_obj_t *left = box(top, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(left, 0); /* columns share the row 1.6 : 1 like DiPlay's weights */
    lv_obj_set_flex_grow(left, 16);
    lv_obj_t *l = label(left, "YOUR PHONE. YOUR DRIVE.", 12, C_ACCENT, 1);
    lv_obj_set_style_text_letter_space(l, DP(2), 0); /* letterSpacing .16 em at 12 sp */
    l = label(left, "A familiar drive.", 42, C_TEXT, 1);
    lv_obj_set_style_pad_top(l, DP(12), 0);
    lv_obj_set_style_pad_bottom(l, DP(10), 0);
    label(left, "Your maps, music and conversations.\nCarPlay, right here on your car display.", 19, C_MUTED, 0);
    lv_obj_t *brand = box(top, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(brand, 0);
    lv_obj_set_flex_grow(brand, 10);
    lv_obj_set_flex_align(brand, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    logo_image(brand, 96);
    spacer(scr, 26);

    bottom = box(scr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bottom, DP(40), 0);
    lv_obj_t *c = card(bottom);
    lv_obj_set_flex_grow(c, 16);
    lv_obj_set_width(c, 0);
    home_title = label(c, "WIRELESS CARPLAY", 12, C_ACCENT, 1);
    lv_obj_set_style_text_letter_space(home_title, DP(1), 0);
    home_status = label(c, "Ready when you are", 24, C_TEXT, 1);
    lv_obj_set_style_pad_top(home_status, DP(10), 0);
    lv_obj_set_style_pad_bottom(home_status, DP(16), 0);
    connect_btn = button(c, "Connect phone", 1, 68, on_connect, NULL);
    l = label(c, wireless_hint(), 15, C_MUTED, 0);
    lv_obj_set_style_pad_top(l, DP(14), 0);
    home_problem = label(c, "", 15, C_WARNING, 0);
    lv_obj_set_style_pad_top(home_problem, DP(14), 0);
    spacer(c, 16);
    button(c, "Choose iPhone", 0, 56, on_choose, NULL);
    spacer(c, 16);
    disconnect_btn = button(c, "Disconnect", 0, 56, on_disconnect, NULL);
    lv_obj_add_flag(disconnect_btn, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *right = box(bottom, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_grow(right, 10);
    lv_obj_set_width(right, 0);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    button(right, "Connect with USB", 0, 68, on_usb, NULL);
    l = label(right, "Plug your iPhone into a USB data port.\nAllow CarPlay when your iPhone asks.", 14, C_MUTED, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_all(l, DP(8), 0);
    lv_obj_set_style_pad_bottom(l, DP(24), 0);
    button(right, "Settings", 0, 68, on_settings, NULL);
    l = label(right, "Make DiPlay feel right for your car.", 14, C_MUTED, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, DP(10), 0);
    lv_obj_set_style_pad_bottom(l, DP(24), 0);
    char v[80];
    snprintf(v, sizeof v, "PUBLIC PREVIEW \xc2\xb7 %s", cfg.version);
    l = label(right, v, 12, C_MUTED, 0);
    lv_obj_set_style_text_letter_space(l, DP(1), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);

    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, 1);
    connecting_layer = NULL;
    pthread_mutex_lock(&mu);
    st_dirty = 1;
    pthread_mutex_unlock(&mu);
}

/* The waiting screen while the iPhone connects (DiPlay's WaitingScreen colours). */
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
    logo_image(o, 96);
    spacer(o, 24);
    char t[200];
    snprintf(t, sizeof t, who && *who ? "Connecting to %s" : "Connecting to iPhone", who);
    lv_obj_t *l = label(o, t, 24, C_TEXT, 1);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    l = label(o, "Allow CarPlay on your iPhone if it asks.", 16, C_MUTED, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, DP(8), 0);
    spacer(o, 32);
    lv_obj_t *b = button(o, "Cancel", 0, 56, on_disconnect, NULL);
    lv_obj_set_width(b, DP(240));
}

static void connecting_hide(void) {
    if (connecting_layer) lv_obj_delete(connecting_layer);
    connecting_layer = NULL;
}

/* ---- Which iPhone? (StartupPhonePicker) ---- */
static lv_obj_t *picker_layer, *picker_countdown;
static lv_timer_t *picker_timer;
static int picker_left;
#ifdef HAVE_BT
static bt_device paired[16];
static int npaired;
#endif

static void picker_close(void) {
    if (picker_timer) lv_timer_delete(picker_timer);
    picker_timer = NULL;
    if (picker_layer) lv_obj_delete(picker_layer);
    picker_layer = NULL;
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
}

static void on_pick(lv_event_t *e) { pick((int)(intptr_t)lv_event_get_user_data(e)); }
static void on_pick_cancel(lv_event_t *e) { (void)e; picker_close(); }
static void on_pair_another(lv_event_t *e) {
    (void)e;
    picker_close();
    ui_status_problem("Pair the iPhone in this unit's Bluetooth settings, then choose it here.");
}

static void picker_tick(lv_timer_t *t) {
    (void)t;
#ifdef HAVE_BT
    if (--picker_left <= 0) { pick(0); return; }
    char s[120];
    snprintf(s, sizeof s, "Connecting to %s in %d s", npaired ? paired[0].name : "iPhone", picker_left);
    lv_label_set_text(picker_countdown, s);
#endif
}

static void text_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, DP(44));
    lv_obj_t *l = label(b, text, 16, C_ACCENT, 1);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
}

static void show_picker(void) {
    picker_close();
    picker_layer = lv_obj_create(lv_layer_top());
    lv_obj_t *dim = picker_layer;
    lv_obj_remove_style_all(dim);
    lv_obj_set_size(dim, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(dim, LV_OPA_60, 0);
    lv_obj_set_style_bg_color(dim, lv_color_black(), 0);
    lv_obj_add_flag(dim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *d = box(dim, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(d, DP(540));
    lv_obj_center(d);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(C_BG), 0);
    lv_obj_set_style_radius(d, DP(28), 0);
    lv_obj_set_style_pad_all(d, DP(20), 0);
    lv_obj_set_style_pad_row(d, DP(12), 0);
    label(d, "Which iPhone?", 24, C_TEXT, 0);
#ifdef HAVE_BT
    npaired = bt_paired(paired, 16);
    for (int i = 0; i < npaired; i++) {
        lv_obj_t *b = button(d, paired[i].name, i == 0, 72, on_pick, (void *)(intptr_t)i);
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), font(22, 1), 0);
    }
    if (!npaired) label(d, "No paired phones yet. Pair your iPhone in Bluetooth settings first.", 16, C_MUTED, 0);
    picker_left = 10;
    picker_countdown = label(d, "", 16, C_MUTED, 0);
    lv_obj_set_style_text_align(picker_countdown, LV_TEXT_ALIGN_CENTER, 0);
    if (npaired) { picker_timer = lv_timer_create(picker_tick, 1000, NULL); picker_tick(NULL); }
#else
    label(d, "Built without Bluetooth (make BT=1).", 16, C_MUTED, 0);
#endif
    lv_obj_t *row = box(d, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text_button(row, "PAIR ANOTHER", on_pair_another);
    text_button(row, "CANCEL", on_pick_cancel);
}

/* ---- Settings: the expanded layout, a rail of categories and the category's rows ---- */
static settings edit;
static const char *categories[] = {"Connection", "Display", "Diagnostics", "About"};

static void on_category(lv_event_t *e) { show_settings((int)(intptr_t)lv_event_get_user_data(e)); }

static void section(lv_obj_t *parent, const char *title) {
    lv_obj_t *l = label(parent, title, 16, C_ACCENT, 1);
    lv_obj_set_style_pad_top(l, DP(8), 0);
}

static void on_switch(lv_event_t *e) {
    int *field = lv_event_get_user_data(e);
    *field = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
}

static void toggle_row(lv_obj_t *parent, const char *text, int *field) {
    lv_obj_t *row = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_height(row, DP(56));
    lv_obj_t *l = label(row, text, 20, C_MUTED, 0);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, DP(52), DP(28));
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_TRACK_OFF), 0);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACCENT_TRACK), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_MUTED), LV_PART_KNOB);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACCENT), LV_PART_KNOB | LV_STATE_CHECKED);
    if (*field) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, on_switch, LV_EVENT_VALUE_CHANGED, field);
}

typedef struct { int *field, value; } radio_ref;
static radio_ref radios[8];
static int nradios;

static void on_radio(lv_event_t *e) {
    radio_ref *r = lv_event_get_user_data(e);
    *r->field = r->value;
    lv_obj_t *group = lv_obj_get_parent(lv_event_get_target(e));
    for (uint32_t i = 0; i < lv_obj_get_child_count(group); i++) {
        lv_obj_t *c = lv_obj_get_child(group, (int32_t)i);
        if (lv_obj_check_type(c, &lv_checkbox_class))
            lv_obj_set_state(c, LV_STATE_CHECKED, c == lv_event_get_target(e));
    }
}

static void radio(lv_obj_t *group, const char *text, int *field, int value) {
    lv_obj_t *cb = lv_checkbox_create(group);
    lv_checkbox_set_text(cb, text);
    lv_obj_set_style_text_font(cb, font(20, 0), 0);
    lv_obj_set_style_text_color(cb, lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_radius(cb, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(cb, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_border_color(cb, lv_color_hex(C_MUTED), LV_PART_INDICATOR);
    lv_obj_set_style_border_color(cb, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(cb, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(cb, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_pad_ver(cb, DP(6), 0);
    if (*field == value) lv_obj_add_state(cb, LV_STATE_CHECKED);
    if (nradios < 8) {
        radios[nradios] = (radio_ref){field, value};
        lv_obj_add_event_cb(cb, on_radio, LV_EVENT_CLICKED, &radios[nradios++]);
    }
}

static int fps60;
static void on_save(lv_event_t *e) {
    (void)e;
    edit.fps = fps60 ? 60 : 30;
    *cfg.set = edit;
    if (settings_save(cfg.set, cfg.state_dir)) { ui_status_problem("Could not save the settings."); return; }
    LOG("ui: settings saved; restarting");
    execv("/proc/self/exe", cfg.argv); /* Save and reconnect: start over with the new settings */
    LOG("ui: restart failed; the new settings apply on the next start");
}

static void show_settings(int category) {
    static int editing;
    if (!editing) edit = *cfg.set, fps60 = edit.fps == 60, editing = 1;
    nradios = 0;
    lv_obj_t *scr = page();
    lv_obj_set_style_pad_bottom(scr, DP(16), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    header(scr, "Settings", 0);
    lv_obj_t *split = box(scr, LV_FLEX_FLOW_ROW);
    lv_obj_set_height(split, 0);
    lv_obj_set_flex_grow(split, 1);
    lv_obj_set_style_pad_column(split, DP(24), 0);
    lv_obj_t *rail = box(split, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(rail, DP(200));
    lv_obj_set_style_pad_row(rail, DP(8), 0);
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = button(rail, categories[i], 0, 52, on_category, (void *)(intptr_t)i);
        if (i == category) {
            lv_obj_set_style_bg_color(b, lv_color_hex(C_RAIL_SEL), 0);
            lv_obj_set_style_border_color(b, lv_color_hex(C_RAIL_SEL_OUTLINE), 0);
        }
    }
    lv_obj_t *content = box(split, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(content, 0);
    lv_obj_set_flex_grow(content, 1);
    lv_obj_set_height(content, LV_PCT(100));
    lv_obj_add_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_row(content, DP(6), 0);
    if (category == 0) {
        section(content, "Connection");
        toggle_row(content, "Wireless CarPlay", &edit.wireless);
        label(content, "Wi-Fi session", 20, C_MUTED, 0);
        lv_obj_t *g = box(content, LV_FLEX_FLOW_COLUMN);
        radio(g, "Existing Wi-Fi / Same LAN", &edit.wifi_mode, WIFI_EXISTING);
        radio(g, "Built-in car hotspot", &edit.wifi_mode, WIFI_HOTSPOT);
        section(content, "Automatic connection");
        toggle_row(content, "Connect when DiPlay starts", &edit.autostart);
        if (cfg.set->iphone[0]) {
            char s[80];
            snprintf(s, sizeof s, "Chosen iPhone: %s", cfg.set->iphone);
            label(content, s, 15, C_MUTED, 0);
        }
    } else if (category == 1) {
        section(content, "Display");
        toggle_row(content, "Right-hand drive", &edit.right_hand_drive);
        toggle_row(content, "60 fps (off: 30 fps)", &fps60);
    } else if (category == 2) {
        section(content, "Diagnostics");
        char s[240];
        snprintf(s, sizeof s, "Wireless: %s\nUSB: %s\nState folder: %s", cfg.wireless_ready ? "ready" : "not ready",
                 cfg.wired_available ? "available" : "not built (IMD=1)", cfg.state_dir);
        label(content, s, 16, C_MUTED, 0);
    } else {
        section(content, "About");
        char s[200];
        snprintf(s, sizeof s, "DiPlay for Linux %s\nPort of DiPlay (GPL-3.0).", cfg.version);
        label(content, s, 16, C_MUTED, 0);
    }
    spacer(scr, 12);
    button(scr, "Save and reconnect", 1, 52, on_save, NULL);
    lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_NONE, 0, 0, 1);
    home_status = home_problem = home_title = connect_btn = disconnect_btn = NULL;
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
    lv_label_set_text(home_status, kind == ST_RUNNING ? "CarPlay is on" : kind == ST_CONNECTING ? "Connecting\xe2\x80\xa6"
                                                                                                 : "Ready when you are");
    /* the last problem, else why wireless cannot start (DiPlay's homeLastProblem / hotspot warning) */
    const char *idle = cfg.wireless_ready || !cfg.set->wireless ? "" : "Join a Wi-Fi network with a password on this unit first.";
    if (home_problem) lv_label_set_text(home_problem, kind == ST_PROBLEM ? text : kind == ST_READY ? idle : "");
    if (kind == ST_RUNNING) lv_obj_remove_flag(disconnect_btn, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(disconnect_btn, LV_OBJ_FLAG_HIDDEN);
    if (connect_btn) lv_label_set_text(lv_obj_get_child(connect_btn, 0), kind == ST_RUNNING ? "Open CarPlay" : "Connect phone");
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
    fb = open(cfg.fbdev, O_RDWR);
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &var) || ioctl(fb, FBIOGET_FSCREENINFO, &fix)) {
        LOG("ui: no framebuffer at %s; running without the UI", cfg.fbdev);
        return -1;
    }
    bytespp = (int)var.bits_per_pixel / 8;
    if (bytespp != 4 && bytespp != 2) { LOG("ui: %u bpp framebuffer not supported", var.bits_per_pixel); return -1; }
    fbmem = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (fbmem == MAP_FAILED) { LOG("ui: cannot map %s", cfg.fbdev); return -1; }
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
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, read_cb);

    started = 1;
    show_home();
    if (cfg.open_page && !strcmp(cfg.open_page, "settings")) show_settings(0);
    else if (cfg.open_page && !strcmp(cfg.open_page, "picker")) show_picker();
    else if (cfg.open_page && !strcmp(cfg.open_page, "connecting")) ui_status_connecting("Denis\xe2\x80\x99s iPhone");
    lv_timer_create(apply_status, 100, NULL);
    screen_on_ui(on_redraw);
    screen_ui_wanted(1);
    LOG("ui: %ux%u, scale %.2f", var.xres, var.yres, scale);
    pthread_t th;
    pthread_create(&th, NULL, ui_main, NULL);
    pthread_detach(th);
    return 0;
}
