#ifndef HELLOS_DEVICES_H
#define HELLOS_DEVICES_H

#include <stdbool.h>
#include <stdint.h>

#define HELLOS_TICK_HZ 100u
#define HELLOS_MOUSE_LEFT 0x01u
#define HELLOS_MOUSE_RIGHT 0x02u
#define HELLOS_MOUSE_MIDDLE 0x04u

typedef struct {
    int16_t dx, dy;
    uint8_t buttons;
} HellosMouseEvent;

void devices_init(void);
uint32_t timer_ticks(void);
char keyboard_getchar(void);
char serial_getchar(void);
bool mouse_available(void);
bool mouse_get_event(HellosMouseEvent *event);
void devices_reboot(void) __attribute__((noreturn));

#endif
