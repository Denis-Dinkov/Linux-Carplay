/* The machine behind the settings: sound (PipeWire's wpctl), the screen (xrandr, logind backlight),
 * Bluetooth power (bluetoothctl; the rest is bluez.c), Wi-Fi (nmcli), memory and temperature, power. Reads are quick commands run
 * synchronously; the slow ones (connecting, power) are started and left running. */
#ifndef SYSTEM_H
#define SYSTEM_H

#include <glib.h>

/* 0..150 (100 is full), -1 without PipeWire. */
int sys_volume(gboolean *muted);
void sys_volume_set(int pct);
void sys_mute_set(gboolean muted);

typedef struct { int id; char name[96]; gboolean current; } sys_sink;
int sys_sinks(sys_sink *out, int max);
void sys_sink_set(int id);

typedef struct {
    char output[32], mode[24], rate[16];
    char modes[24][24];
    int n_modes, w, h;
} sys_display;
gboolean sys_display_get(sys_display *d);
void sys_display_set_mode(const sys_display *d, const char *mode);
/* The same mode again, off and on: wakes a pipe that came back black from the console. In the background: it
 * waits for X to have the screen again (its log says so), retries, falls back to --auto, and appends what it
 * did to log (NULL: nowhere). */
void sys_display_refresh(const sys_display *d, const char *log);
/* 10..100; a backlight through logind where the panel has one, else xrandr's software dimming. */
void sys_brightness_set(const sys_display *d, int pct);
gboolean sys_has_backlight(void);

gboolean sys_bt_powered(void);
void sys_bt_power(gboolean on);

/* The Wi-Fi network the station is on ("" when none); *hotspot when DiPlay's access point is up. */
void sys_wifi(char *ssid, int n, gboolean *hotspot);
void sys_wifi_release(void); /* the home Wi-Fi back (DiPlay's helper --mode release) */

/* The networks in range, the one in use first, then by signal; one entry per name. */
typedef struct { char ssid[64]; int signal; gboolean secure, in_use, known; } sys_wifi_net;
int sys_wifi_list(sys_wifi_net *out, int max);
int sys_wifi_parse(const char *nmcli_out, sys_wifi_net *out, int max); /* nmcli -t IN-USE,SSID,SIGNAL,SECURITY */
void sys_wifi_rescan(void);
void sys_wifi_forget(const char *ssid); /* its saved profile, if any (waits for nmcli) */
/* nmcli's argv to join ssid (password NULL: a saved or open network); free with g_strfreev. */
char **sys_wifi_connect_argv(const char *ssid, const char *password);

void sys_memory(int *used_mb, int *total_mb);
int sys_temperature(void); /* hottest thermal zone, °C; -1 unknown */

void sys_power(const char *what); /* "poweroff", "reboot", "suspend" */
void sys_logout(void);

/* First of the names found on PATH (NULL terminated list), or NULL. */
const char *sys_which(const char *const *names);

#endif
