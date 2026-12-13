/* CarPlay through DiPlay's root helper (/usr/lib/diplay/diplay-helper, from the diplay package): the
 * settings DiPlay's window saved, the helper's command line built from them, and what its log lines mean.
 * Plain C, no GTK: tests/test_carplay.c checks it. */
#ifndef CARPLAY_H
#define CARPLAY_H

typedef struct {
    char wireless[16], p2p_channel[16], phone[18], phone_name[64], default_mode[16], last_mode[16];
    char resolution[16], fps[8], pcm[64], charge[8], name[33];
    int connect_on_open, keep_hotspot, rhd;
} cp_settings;

/* DiPlay's defaults, then whatever path holds (~/.config/diplay/settings.json). 0 when the file was read. */
int cp_settings_load(cp_settings *s, const char *path);

/* "usb" or "wireless" for a CarPlay start without a choice ("last" resolved). */
const char *cp_default_mode(const cp_settings *s);

/* CarPlay picture size for the screen w x h, as diplay-app's stream_size(). */
void cp_stream_size(const char *choice, int w, int h, char *out, int n);

/* argv for the helper (pkexec first when pkexec is set), NULL terminated; strings live in buf. Returns argc. */
int cp_helper_argv(const cp_settings *s, const char *mode, int screen_w, int screen_h, const char *pkexec,
                   const char *helper, char **argv, int max, char *buf, int buf_n);

typedef enum {
    CP_NONE,
    CP_BUSY,     /* working on it: text says what is happening */
    CP_LIVE,     /* CarPlay is on the screen */
    CP_HOME,     /* the car button in CarPlay: the launcher comes to the front, CarPlay stays connected */
    CP_BACK,     /* the console gave the screen back to the desktop: re-apply the display mode */
    CP_ENDED,    /* the iPhone went away; the helper waits for it */
    CP_PROBLEM,  /* text says what to do */
} cp_event;

/* What a helper log line means; *text is a Bulgarian status line or NULL. */
cp_event cp_classify(const char *line, const char **text);

#endif
