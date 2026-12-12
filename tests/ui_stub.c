/* No-op UI for the unit tests, which link usb.c without LVGL. */
#include "ui.h"

void ui_status_ready(void) {}
void ui_status_connecting(const char *who) { (void)who; }
void ui_status_problem(const char *text) { (void)text; }
void ui_status_running(const char *how) { (void)how; }
void ui_touch(int down, double x, double y) { (void)down, (void)x, (void)y; }
