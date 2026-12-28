#ifndef HELLOS_APPS_H
#define HELLOS_APPS_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    APP_TERMINAL, APP_FILES, APP_SYSTEM, APP_NOTES, APP_COUNT
} DesktopApp;

const char *apps_title(DesktopApp app);
void apps_init(void);
void apps_draw(DesktopApp app, int x, int y, int w, int h, bool focused);
void apps_click(DesktopApp app, int x, int y, int w, int h, int mx, int my, uint8_t buttons);
void apps_key(DesktopApp app, char key);
bool apps_take_dirty(void);

#endif