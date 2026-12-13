/* The DiPlay-style head-unit UI (LVGL on /dev/fb0): home screen, iPhone picker, settings, connecting screen.
 * Port of DiPlayActivity's layout and DiPlayPalette's dark theme. Runs in its own thread; every function
 * below is safe to call from any thread, and a no-op when the UI was not started. */
#ifndef UI_H
#define UI_H

#include "settings.h"

typedef struct {
    const char *fbdev, *assets, *state_dir, *version;
    settings *set;       /* shown and edited in Settings; saved by Save and reconnect */
    int wireless_ready;  /* the Wi-Fi network was found (else the home card shows why not) */
    int wired_available; /* built with libimobiledevice */
    char *const *argv;   /* Save and reconnect restarts diplay with these */
    const char *open_page; /* test/screenshot hook: "settings", "picker", "connecting", "volume" */
    int wifi_channel;    /* the car hotspot's channel: above 14 is 5 GHz (status bar) */
} ui_config;

/* fbdev "shot:WxH:file.ppm" renders off screen, writes the picture after a second and exits (screenshots). */
int ui_start(const ui_config *c);

/* Home card status, as in DiPlay ("Ready when you are", "Connecting…", the last problem). */
void ui_status_ready(void);
void ui_status_connecting(const char *who);
void ui_status_problem(const char *text);
void ui_status_running(const char *how); /* CarPlay is on (the video owns the screen meanwhile) */

/* A mouse instead of a touchscreen: show a cursor on the UI screens. */
void ui_cursor(int on);

/* Touch from touch.c while the UI owns the screen; x, y in 0..1. */
void ui_touch(int down, double x, double y);

#endif
