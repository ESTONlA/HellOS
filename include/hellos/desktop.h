#ifndef HELLOS_DESKTOP_H
#define HELLOS_DESKTOP_H

#include <stdbool.h>
#include <stdint.h>

bool desktop_init(void);
void desktop_key(char key);
void desktop_mouse(int dx, int dy, uint8_t buttons);
bool desktop_render_if_dirty(void);

#endif
