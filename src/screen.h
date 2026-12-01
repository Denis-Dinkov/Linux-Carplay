/* Who draws on /dev/fb0: the DiPlay-style UI, the CarPlay video, or nobody (the head unit's own launcher or a
 * desktop is in front). Also switches to a free text console while we draw, because a desktop (X/Wayland)
 * covers the framebuffer, and back when we stop. */
#ifndef SCREEN_H
#define SCREEN_H

typedef enum { SCREEN_NONE, SCREEN_UI, SCREEN_VIDEO } screen_owner;

void screen_set(screen_owner o); /* NONE gives the display back; UI/VIDEO take it (console switch on first) */
screen_owner screen_get(void);

/* The UI registers this to repaint when it gets the display back from the video. */
void screen_on_ui(void (*redraw)(void));
/* Whether the UI should be in front when no video plays (the "Car home" button turns it off). */
void screen_ui_wanted(int wanted);
/* Video calls these: a frame is about to be drawn / the stream or the phone is gone. */
void screen_video_frame(void);
void screen_video_ended(void);

#endif
