/* Head-unit touchscreen (Linux evdev) -> CarPlay touch reports. Handles multitouch protocol B
 * (ABS_MT_SLOT / ABS_MT_TRACKING_ID) and single-touch panels or tablets (ABS_X/ABS_Y + BTN_TOUCH/BTN_LEFT). */
#include "touch.h"
#include "airplay.h"
#include "screen.h"
#include "ui.h"
#include "util.h"

#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <unistd.h>

typedef struct { int down, x, y, dirty; } finger;

static void *touch_main(void *arg) {
    char *path = arg;
    int fd = open(path, O_RDONLY);
    if (fd < 0) { LOG("touch: %s: cannot open", path); free(path); return NULL; }
    struct input_absinfo ax, ay;
    int mt = ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ax.maximum > 0;
    if (mt) ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
    else if (ioctl(fd, EVIOCGABS(ABS_X), &ax) || ioctl(fd, EVIOCGABS(ABS_Y), &ay)) {
        LOG("touch: %s has no absolute axes", path);
        close(fd);
        free(path);
        return NULL;
    }
    LOG("touch: %s (%s, %d..%d x %d..%d)", path, mt ? "multitouch" : "single", ax.minimum, ax.maximum, ay.minimum,
        ay.maximum);
    finger f[2] = {{0}};
    int slot = 0;
    struct input_event e;
    while (read(fd, &e, sizeof e) == sizeof e) {
        finger *cur = &f[slot];
        if (e.type == EV_ABS) {
            if (e.code == ABS_MT_SLOT) slot = e.value >= 0 && e.value < 2 ? e.value : 0;
            else if (e.code == ABS_MT_TRACKING_ID) cur->down = e.value >= 0, cur->dirty = 1;
            else if (e.code == (mt ? ABS_MT_POSITION_X : ABS_X)) cur->x = e.value, cur->dirty = 1;
            else if (e.code == (mt ? ABS_MT_POSITION_Y : ABS_Y)) cur->y = e.value, cur->dirty = 1;
        } else if (e.type == EV_KEY && !mt && (e.code == BTN_TOUCH || e.code == BTN_LEFT)) {
            f[0].down = e.value != 0, f[0].dirty = 1;
        } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
            for (int i = 0; i < 2; i++) {
                if (!f[i].dirty) continue;
                f[i].dirty = 0;
                double x = (double)(f[i].x - ax.minimum) / (ax.maximum - ax.minimum);
                double y = (double)(f[i].y - ay.minimum) / (ay.maximum - ay.minimum);
                if (screen_get() == SCREEN_VIDEO) airplay_touch(i, f[i].down, x, y);
                else if (i == 0) ui_touch(f[0].down, x, y); /* the UI takes one finger */
            }
        }
    }
    LOG("touch: %s closed", path);
    close(fd);
    free(path);
    return NULL;
}

/* Without -t: the first multitouch device, preferring a real touchscreen (INPUT_PROP_DIRECT) over a
   touchpad. A touchpad then maps absolutely onto the screen, which is enough to drive CarPlay on a laptop. */
static int touch_find(char *out, size_t n) {
    int found = 0;
    for (int i = 0; i < 32 && found < 2; i++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        struct input_absinfo a;
        unsigned char props[INPUT_PROP_CNT / 8 + 1] = {0};
        if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &a) == 0 && a.maximum > 0) {
            ioctl(fd, EVIOCGPROP(sizeof props), props);
            int direct = props[INPUT_PROP_DIRECT / 8] >> (INPUT_PROP_DIRECT % 8) & 1;
            if (!found || direct) snprintf(out, n, "%s", path), found = 1 + direct;
        }
        close(fd);
    }
    return found ? 0 : -1;
}

int touch_start(const char *device) {
    pthread_t th;
    char found[32];
    if (!device) {
        if (touch_find(found, sizeof found)) { LOG("touch: no touchscreen or touchpad found (pass -t)"); return -1; }
        device = found;
    }
    char *path = strdup(device);
    if (!path || pthread_create(&th, NULL, touch_main, path)) { free(path); return -1; }
    pthread_detach(th);
    return 0;
}
