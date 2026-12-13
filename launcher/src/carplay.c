#include "carplay.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set(char *dst, int n, const char *v) { snprintf(dst, n, "%s", v); }

/* The value after "key": in a flat JSON object (DiPlay writes only strings and booleans). */
static const char *json_at(const char *doc, const char *key) {
    char pat[40];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(doc, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p++ != ':') return NULL;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static void json_str(const char *doc, const char *key, char *out, int n) {
    const char *p = json_at(doc, key);
    if (!p || *p != '"') return;
    int o = 0;
    for (p++; *p && *p != '"' && o < n - 1; p++) {
        if (*p != '\\') { out[o++] = *p; continue; }
        p++;
        if (*p == 'u') {
            unsigned c = 0;
            if (sscanf(p + 1, "%4x", &c) != 1) break;
            p += 4;
            if (o + 3 >= n) break;
            if (c < 0x80) out[o++] = (char)c;
            else if (c < 0x800) out[o++] = (char)(0xC0 | c >> 6), out[o++] = (char)(0x80 | (c & 0x3F));
            else out[o++] = (char)(0xE0 | c >> 12), out[o++] = (char)(0x80 | (c >> 6 & 0x3F)),
                 out[o++] = (char)(0x80 | (c & 0x3F));
        } else if (*p) out[o++] = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
        else break;
    }
    out[o] = 0;
}

static void json_bool(const char *doc, const char *key, int *out) {
    const char *p = json_at(doc, key);
    if (p && !strncmp(p, "true", 4)) *out = 1;
    else if (p && !strncmp(p, "false", 5)) *out = 0;
}

int cp_settings_load(cp_settings *s, const char *path) {
    memset(s, 0, sizeof *s);
    set(s->wireless, sizeof s->wireless, "hotspot");
    set(s->p2p_channel, sizeof s->p2p_channel, "auto");
    set(s->default_mode, sizeof s->default_mode, "last");
    set(s->last_mode, sizeof s->last_mode, "wireless");
    set(s->resolution, sizeof s->resolution, "auto");
    set(s->fps, sizeof s->fps, "60");
    set(s->pcm, sizeof s->pcm, "default");
    set(s->charge, sizeof s->charge, "2400");
    set(s->name, sizeof s->name, "DiPlay");
    s->connect_on_open = 1, s->keep_hotspot = 1;
    FILE *f = path ? fopen(path, "r") : NULL;
    if (!f) return -1;
    static char doc[16384];
    size_t n = fread(doc, 1, sizeof doc - 1, f);
    fclose(f);
    doc[n] = 0;
#define S(k) json_str(doc, #k, s->k, sizeof s->k)
    S(wireless); S(p2p_channel); S(phone); S(phone_name); S(default_mode); S(last_mode);
    S(resolution); S(fps); S(pcm); S(charge); S(name);
#undef S
    json_bool(doc, "connect_on_open", &s->connect_on_open);
    json_bool(doc, "keep_hotspot", &s->keep_hotspot);
    json_bool(doc, "rhd", &s->rhd);
    return 0;
}

const char *cp_default_mode(const cp_settings *s) {
    const char *m = strcmp(s->default_mode, "last") ? s->default_mode : s->last_mode;
    return strcmp(m, "usb") ? "wireless" : "usb";
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void cp_stream_size(const char *choice, int w, int h, char *out, int n) {
    if (w <= 0 || h <= 0) w = 1024, h = 600;
    int out_w;
    if (!strcmp(choice, "auto")) out_w = w < 1280 ? w : 1280;
    else if (*choice && strspn(choice, "0123456789") == strlen(choice)) out_w = w * atoi(choice) / 100;
    else { snprintf(out, n, "%s", choice); return; }
    out_w = clamp(out_w, 640, 1920) / 2 * 2;
    int out_h = clamp((int)lrint((double)out_w * h / w / 2) * 2, 360, 1080); /* lrint: Python's round */
    snprintf(out, n, "%dx%d", out_w, out_h);
}

static int is_mac(const char *m) {
    if (strlen(m) != 17) return 0;
    for (int i = 0; i < 17; i++)
        if (i % 3 == 2 ? m[i] != ':' : !strchr("0123456789ABCDEF", m[i])) return 0;
    return 1;
}

int cp_helper_argv(const cp_settings *s, const char *mode, int screen_w, int screen_h, const char *pkexec,
                   const char *helper, char **argv, int max, char *buf, int buf_n) {
    int argc = 0, used = 0;
#define ADD(v) do { int l_ = (int)strlen(v) + 1; if (argc < max - 1 && used + l_ <= buf_n) { \
        memcpy(buf + used, v, l_); argv[argc++] = buf + used; used += l_; } } while (0)
    int usb = !strcmp(mode, "usb");
    const char *hm = usb ? "usb"
                     : (!strcmp(s->wireless, "p2p") || !strcmp(s->wireless, "wifi")) ? s->wireless : "hotspot";
    char size[24];
    cp_stream_size(s->resolution, screen_w, screen_h, size, sizeof size);
    if (pkexec && *pkexec) ADD(pkexec);
    ADD(helper);
    ADD("--mode"); ADD(hm);
    ADD("--name"); ADD(*s->name ? s->name : "DiPlay");
    ADD("--size"); ADD(size);
    ADD("--fps"); ADD(s->fps);
    ADD("--pcm"); ADD(s->pcm);
    ADD("--rhd"); ADD(s->rhd ? "1" : "0");
    ADD("--charge"); ADD(s->charge);
    ADD("--keep"); ADD(s->keep_hotspot ? "1" : "0");
    if (!strcmp(hm, "p2p")) { ADD("--channel"); ADD(s->p2p_channel); }
    if (!usb && is_mac(s->phone)) { ADD("--phone"); ADD(s->phone); }
#undef ADD
    argv[argc] = NULL;
    return argc;
}

static const struct { const char *needle, *text; cp_event ev; } rules[] = {
    /* first match wins: the specific hotspot problems before the general one */
    {"helper: hotspot: Wi-Fi Direct", "Wi-Fi Direct не тръгна. Изберете вградената точка за достъп в настройките на CarPlay.", CP_PROBLEM},
    {"helper: hotspot: no Wi-Fi Direct", "Wi-Fi Direct не тръгна. Изберете вградената точка за достъп в настройките на CarPlay.", CP_PROBLEM},
    {"helper: hotspot:", "Точката за достъп не тръгна. Изберете „Съществуваща Wi-Fi“ в настройките на CarPlay.", CP_PROBLEM},
    {"helper: bad option", "CarPlay спря. Вижте диагностиката в настройките на CarPlay.", CP_PROBLEM},
    {"helper: must run as root", "Няма разрешение за CarPlay.", CP_PROBLEM},
    {"usb: no iPhone on USB", "Няма iPhone на USB. Ползвайте кабел за данни.", CP_PROBLEM},
    {"usb: unlock the iPhone and tap Trust", "Отключете iPhone и натиснете „Доверяване“.", CP_BUSY},
    {"usb: CarPlay mode request rejected", "Отключете iPhone и натиснете „Доверяване“.", CP_BUSY},
    {"usb: lockdown handshake failed", "iPhone не се довери. Извадете и включете кабела отново.", CP_PROBLEM},
    {"bt: no paired iPhone", "Няма сдвоен iPhone наблизо. Дръжте Bluetooth включен.", CP_BUSY},
    {"has no iAP2 service", "Няма сдвоен iPhone наблизо. Дръжте Bluetooth включен.", CP_BUSY},
    {"wifi: no password", "Wi-Fi мрежата няма парола: безжичният CarPlay иска WPA2.", CP_PROBLEM},
    {"wifi: no connected Wi-Fi", "Компютърът не е в Wi-Fi мрежа.", CP_PROBLEM},
    {"bt: RFCOMM connected", "Свързване с iPhone…", CP_BUSY},
    {"airplay: first video frame", NULL, CP_LIVE},
    {"screen: CarPlay on console", NULL, CP_LIVE},
    {"screen: CarPlay shown again", NULL, CP_LIVE},
    {"screen: CarPlay hidden", NULL, CP_HOME},
    {"screen: back to console", NULL, CP_BACK},
    {"airplay: screen stream ended", "iPhone прекъсна. Чакам го да се върне.", CP_ENDED},
    {"usb: iAP2 ended", "iPhone прекъсна. Чакам го да се върне.", CP_ENDED},
};

cp_event cp_classify(const char *line, const char **text) {
    *text = NULL;
    if (strstr(line, "stats ")) return CP_NONE; /* once a second while live */
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
        if (strstr(line, rules[i].needle)) {
            *text = rules[i].text;
            return rules[i].ev;
        }
    return CP_NONE;
}
