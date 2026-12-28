#ifndef HELLOS_WALLPAPER_H
#define HELLOS_WALLPAPER_H

#include <stdbool.h>

typedef enum { WALLPAPER_AUTUMN, WALLPAPER_GALAXY, WALLPAPER_GRADIENT } WallpaperTheme;

/* Returns true when the validated on-disk image is available. The draw
   function also paints the built-in fallback if no image could be loaded. */
bool wallpaper_init(void);
bool wallpaper_available(void);
WallpaperTheme wallpaper_current(void);
bool wallpaper_select(WallpaperTheme theme);
bool wallpaper_save_selection(void);
void wallpaper_draw(void);

#endif
