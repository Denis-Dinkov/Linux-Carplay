#include "settings.h"
#include "util.h"

void settings_defaults(settings *s) {
    memset(s, 0, sizeof *s);
    s->wireless = 1;
    s->wifi_mode = WIFI_EXISTING;
    s->autostart = 1;
    s->fps = 60;
}

void settings_load(settings *s, const char *state_dir) {
    settings_defaults(s);
    char path[512], line[256];
    snprintf(path, sizeof path, "%s/settings", state_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "wireless")) s->wireless = atoi(v) != 0;
        else if (!strcmp(line, "wifi_mode")) s->wifi_mode = !strcmp(v, "hotspot") ? WIFI_HOTSPOT : WIFI_EXISTING;
        else if (!strcmp(line, "autostart")) s->autostart = atoi(v) != 0;
        else if (!strcmp(line, "right_hand_drive")) s->right_hand_drive = atoi(v) != 0;
        else if (!strcmp(line, "fps")) s->fps = atoi(v) == 30 ? 30 : 60;
        else if (!strcmp(line, "iphone") && strlen(v) == 17) snprintf(s->iphone, sizeof s->iphone, "%s", v);
    }
    fclose(f);
}

int settings_save(const settings *s, const char *state_dir) {
    char path[512], tmp[520];
    snprintf(path, sizeof path, "%s/settings", state_dir);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    fprintf(f, "wireless=%d\nwifi_mode=%s\nautostart=%d\nright_hand_drive=%d\nfps=%d\niphone=%s\n", s->wireless,
            s->wifi_mode == WIFI_HOTSPOT ? "hotspot" : "existing", s->autostart, s->right_hand_drive, s->fps,
            s->iphone);
    if (fclose(f)) return -1;
    return rename(tmp, path); /* never a half-written file after a power cut */
}
