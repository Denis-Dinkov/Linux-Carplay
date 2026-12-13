#include "screen.h"
#include "audio.h"
#include "util.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/vt.h>
#endif

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static screen_owner owner = SCREEN_NONE;
static void (*ui_redraw)(void);
static int ui_wanted;
static int vt_ctl = -1, vt_tty = -1, vt_prev = -1;

static void vt_release(void) {
    if (vt_tty >= 0) {
        if (write(vt_tty, "\033[?25h", 6) < 0) { /* cursor back; nothing else to undo */ }
        close(vt_tty);
        vt_tty = -1;
    }
#ifdef __linux__
    if (vt_ctl >= 0 && vt_prev > 0) {
        ioctl(vt_ctl, VT_ACTIVATE, vt_prev);
        ioctl(vt_ctl, VT_WAITACTIVE, vt_prev);
        LOG("screen: back to console %d", vt_prev); /* a launcher on that desktop re-applies its display mode */
    }
#endif
    vt_prev = -1;
    audio_console(0); /* the desktop's sound server has the card again */
}

static void vt_signal(int sig) {
    (void)sig;
    vt_release();
    _exit(0);
}

static void vt_take(void) {
#ifdef __linux__
    struct vt_stat st;
    int n = 0;
    char path[32];
    if (vt_ctl < 0) {
        if ((vt_ctl = open("/dev/tty0", O_RDWR)) < 0) return; /* no consoles (or not root): draw where we are */
        atexit(vt_release);
        signal(SIGINT, vt_signal);
        signal(SIGTERM, vt_signal);
        signal(SIGHUP, vt_signal);
    }
    if (vt_tty >= 0 || ioctl(vt_ctl, VT_GETSTATE, &st)) return;
    /* not VT_OPENQRY's first free one: on Ubuntu that is tty1, where GDM's login screen lives */
    for (int i = 8; i < 16 && !n; i++)
        if (!(st.v_state & (1 << i)) && i != st.v_active) n = i;
    if (!n && (ioctl(vt_ctl, VT_OPENQRY, &n) || n <= 0)) return;
    snprintf(path, sizeof path, "/dev/tty%d", n);
    if ((vt_tty = open(path, O_RDWR)) < 0) return;
    vt_prev = st.v_active;
    ioctl(vt_ctl, VT_ACTIVATE, n);
    ioctl(vt_ctl, VT_WAITACTIVE, n);
    audio_console(1); /* logind takes the card from the desktop session: play straight on ALSA */
    /* Stay in KD_TEXT: only a text console makes the kernel scan out /dev/fb0 again after a desktop let go
       (KD_GRAPHICS left a real laptop black). Clear it and hide the cursor instead. */
    if (write(vt_tty, "\033[2J\033[H\033[?25l", 13) < 0) { /* nothing to undo */ }
    LOG("screen: on console %d; console %d comes back when diplay steps aside", n, vt_prev);
#endif
}

void screen_set(screen_owner o) {
    void (*redraw)(void) = NULL;
    pthread_mutex_lock(&mu);
    if (o != owner) {
        if (o == SCREEN_NONE) vt_release();
        else vt_take();
        if (o == SCREEN_UI) redraw = ui_redraw;
        owner = o;
    }
    pthread_mutex_unlock(&mu);
    if (redraw) redraw();
}

screen_owner screen_get(void) {
    pthread_mutex_lock(&mu);
    screen_owner o = owner;
    pthread_mutex_unlock(&mu);
    return o;
}

void screen_on_ui(void (*redraw)(void)) {
    pthread_mutex_lock(&mu);
    ui_redraw = redraw;
    pthread_mutex_unlock(&mu);
}

void screen_ui_wanted(int wanted) {
    pthread_mutex_lock(&mu);
    ui_wanted = wanted;
    screen_owner o = owner;
    pthread_mutex_unlock(&mu);
    if (o != SCREEN_VIDEO) screen_set(wanted ? SCREEN_UI : SCREEN_NONE);
}

void screen_video_frame(void) {
    if (screen_get() != SCREEN_VIDEO) screen_set(SCREEN_VIDEO);
}

void screen_video_ended(void) {
    pthread_mutex_lock(&mu);
    int back = owner == SCREEN_VIDEO, ui = ui_wanted && ui_redraw;
    pthread_mutex_unlock(&mu);
    if (back) screen_set(ui ? SCREEN_UI : SCREEN_NONE);
}
