#ifndef TOUCH_H
#define TOUCH_H

/* Reads /dev/input/eventN in a background thread and sends contacts to the current CarPlay session.
 * NULL picks the first touchscreen, else a touchpad (mapped absolutely onto the screen). */
int touch_start(const char *device);

#endif
