/* nmcli's Wi-Fi list: escaped names, one entry per network, the one in use first. */
#include "system.h"

#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "test_wifi: %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(void) {
    const char *out = " :Home\\:5G:72:WPA2\n"
                      "*:Todor Todorov:58:WPA1 WPA2\n"
                      " :Cafe:91:--\n"
                      " ::40:WPA2\n"            /* a hidden network: no name */
                      " :Home\\:5G:80:WPA2\n"   /* the same network from a second access point */
                      " :back\\\\slash:20:WPA3";
    sys_wifi_net n[8];
    int c = sys_wifi_parse(out, n, 8);
    CHECK(c == 4);
    CHECK(!strcmp(n[0].ssid, "Todor Todorov") && n[0].in_use && n[0].secure);
    CHECK(!strcmp(n[1].ssid, "Cafe") && !n[1].secure && n[1].signal == 91);
    CHECK(!strcmp(n[2].ssid, "Home:5G") && n[2].signal == 80 && n[2].secure);
    CHECK(!strcmp(n[3].ssid, "back\\slash"));
    CHECK(sys_wifi_parse("", n, 8) == 0);
    CHECK(sys_wifi_parse(out, n, 2) == 2);
    char **argv = sys_wifi_connect_argv("Cafe", NULL);
    CHECK(g_strv_length(argv) == 7 && !strcmp(argv[6], "Cafe"));
    g_strfreev(argv);
    argv = sys_wifi_connect_argv("Home", "secret12");
    CHECK(g_strv_length(argv) == 9 && !strcmp(argv[7], "password") && !strcmp(argv[8], "secret12"));
    g_strfreev(argv);
    puts("test_wifi: ok");
    return 0;
}
