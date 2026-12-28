#ifndef HELLOS_WALLPAPER_H
#define HELLOS_WALLPAPER_H

#include <stdbool.h>

/* Returns true when the validated on-disk image is available. The draw
   function also paints the built-in fallback if no image could be loaded. */
bool wallpaper_init(void);
bool wallpaper_available(void);
void wallpaper_draw(void);

#endif
