#ifndef HELLOS_FRAMEBUFFER_H
#define HELLOS_FRAMEBUFFER_H

#include <stdbool.h>
#include <stdint.h>

#define FB_GLYPH_WIDTH 8
#define FB_GLYPH_HEIGHT 16

bool fb_boot_available(void);
bool fb_init(void);
bool fb_available(void);
int fb_width(void);
int fb_height(void);

/* Colors are 0xRRGGBB. The clip is half-open and intersects the screen. */
void fb_clear(uint32_t rgb);
void fb_pixel(int x, int y, uint32_t rgb);
void fb_rect(int x, int y, int w, int h, uint32_t rgb);
void fb_outline(int x, int y, int w, int h, uint32_t rgb);
void fb_blend_rect(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha);
void fb_round_rect(int x, int y, int w, int h, int radius, uint32_t rgb, uint8_t alpha);
void fb_blit_rgb32(const uint32_t *source, int width, int height);
void fb_line(int x0, int y0, int x1, int y1, uint32_t rgb);
void fb_char(int x, int y, char c, uint32_t rgb);
void fb_small(int x, int y, const char *s, uint32_t color);
void fb_text(int x, int y, const char *text, uint32_t rgb);
void fb_clip(int x, int y, int w, int h);
void fb_reset_clip(void);
void fb_present(void);
void fb_cursor(int x, int y, bool full);

#endif
