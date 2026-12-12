/* Settings shown in the UI, kept in <state_dir>/settings as key=value lines. */
#ifndef SETTINGS_H
#define SETTINGS_H

typedef struct {
    int wireless;         /* wireless CarPlay on */
    int wifi_mode;        /* WIFI_EXISTING or WIFI_HOTSPOT */
    int autostart;        /* connect on start without pressing Connect phone */
    int right_hand_drive; /* CarPlay dock on the right */
    int fps;              /* 30 or 60 */
    char iphone[18];      /* the chosen iPhone's Bluetooth address, "" for the last one used */
} settings;

enum { WIFI_EXISTING = 0, WIFI_HOTSPOT = 1 };

void settings_defaults(settings *s);
void settings_load(settings *s, const char *state_dir); /* missing file or keys keep the defaults */
int settings_save(const settings *s, const char *state_dir);

#endif
