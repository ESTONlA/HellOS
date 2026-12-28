#ifndef HELLOS_CONSOLE_H
#define HELLOS_CONSOLE_H

#include <stdbool.h>
#include <stdint.h>

void console_init(void);
void console_clear(void);
void console_putc(char ch);
void console_write(const char *text);
void console_write_hex(uint32_t value);
void console_write_dec(uint32_t value);
void console_set_color(uint8_t fg, uint8_t bg);
uint8_t console_get_color(void);
void console_set_cursor(uint8_t row, uint8_t col);
void console_render(int x, int y, int w, int h);
int console_compact(int x,int y,int width,int height);
void console_desktop_prompt(void);
bool console_take_dirty(void);

#endif
