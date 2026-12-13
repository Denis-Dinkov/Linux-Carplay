#include "carplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static const char *join(char **argv) {
    static char out[1024];
    out[0] = 0;
    for (int i = 0; argv[i]; i++) strcat(strcat(out, i ? " " : ""), argv[i]);
    return out;
}

int main(void) {
    char path[] = "/tmp/test_carplay_XXXXXX";
    int fd = mkstemp(path);
    FILE *f = fdopen(fd, "w");
    fputs("{\n  \"wireless\": \"hotspot\",\n  \"phone\": \"FC:31:5D:92:48:65\",\n"
          "  \"phone_name\": \"Denis\\u2019s iPhone\",\n  \"connect_on_open\": false,\n"
          "  \"default_mode\": \"last\",\n  \"last_mode\": \"usb\",\n  \"keep_hotspot\": false,\n"
          "  \"resolution\": \"800x480\",\n  \"rhd\": true,\n  \"name\": \"DiPlay\"\n}\n", f);
    fclose(f);

    cp_settings s;
    CHECK(cp_settings_load(&s, path) == 0);
    remove(path);
    CHECK(!strcmp(s.phone_name, "Denis\xE2\x80\x99s iPhone"));
    CHECK(!s.connect_on_open && !s.keep_hotspot && s.rhd);
    CHECK(!strcmp(s.fps, "60") && !strcmp(s.charge, "2400")); /* defaults for keys not in the file */
    CHECK(!strcmp(cp_default_mode(&s), "usb"));

    char *argv[40], buf[1024];
    cp_helper_argv(&s, "wireless", 2560, 1440, "pkexec", "/usr/lib/diplay/diplay-helper", argv, 40, buf, sizeof buf);
    CHECK(!strcmp(join(argv), "pkexec /usr/lib/diplay/diplay-helper --mode hotspot --name DiPlay --size 800x480 "
                              "--fps 60 --pcm default --rhd 1 --charge 2400 --keep 0 --phone FC:31:5D:92:48:65"));
    cp_helper_argv(&s, "usb", 2560, 1440, NULL, "h", argv, 40, buf, sizeof buf);
    CHECK(!strcmp(join(argv), "h --mode usb --name DiPlay --size 800x480 --fps 60 --pcm default --rhd 1 "
                              "--charge 2400 --keep 0"));

    char size[24];
    cp_stream_size("auto", 2560, 1440, size, sizeof size);
    CHECK(!strcmp(size, "1280x720"));
    cp_stream_size("auto", 800, 480, size, sizeof size);
    CHECK(!strcmp(size, "800x480"));
    cp_stream_size("50", 1024, 600, size, sizeof size);
    CHECK(!strcmp(size, "640x376"));

    cp_settings d;
    CHECK(cp_settings_load(&d, "/nonexistent") < 0);
    CHECK(d.connect_on_open && d.keep_hotspot && !strcmp(cp_default_mode(&d), "wireless"));

    const char *t;
    CHECK(cp_classify("screen: CarPlay hidden; the desktop is back", &t) == CP_HOME);
    CHECK(cp_classify("screen: back to console 1", &t) == CP_BACK);
    CHECK(cp_classify("airplay: first video frame", &t) == CP_LIVE);
    CHECK(cp_classify("helper: hotspot: no Wi-Fi Direct here", &t) == CP_PROBLEM && strstr(t, "Wi-Fi Direct"));
    CHECK(cp_classify("airplay: stats 60 fps", &t) == CP_NONE);
    CHECK(cp_classify("airplay: screen stream ended", &t) == CP_ENDED && t);

    if (!fails) puts("test_carplay: ok");
    return fails != 0;
}
