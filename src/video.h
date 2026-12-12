/* H.264 screen stream to the Linux framebuffer, paced like DiPlay's "Smooth video". */
#ifndef VIDEO_H
#define VIDEO_H

#include <stddef.h>
#include <stdint.h>

#include "util.h" /* mono_ns */

typedef struct video video;

/* fps sets the initial display delay (3 frame intervals + 40 ms). request_keyframe is called
 * when a backlog forces dropping the reference chain; may be NULL. */
video *video_open(const char *fbdev, int fps, void (*request_keyframe)(void *), void *ctx);
/* One access unit in Annex-B form with the iPhone's frame time and CLOCK_MONOTONIC arrival.
 * Copies the data; safe to call from the network thread. */
void video_frame(video *v, const uint8_t *annexb, size_t len, int64_t sender_ns, int64_t arrival_ns);
void video_close(video *v);
/* Gives the display back to the console/desktop that was active before CarPlay (e.g. the iPhone was
 * unplugged while the AirPlay session has not noticed yet); the next frame takes it again. */
void video_release_screen(void);
/* The car button in CarPlay (requestUI): back to the desktop until video_show (from "Open CarPlay"). */
void video_hide(void);
void video_show(void);


#endif
