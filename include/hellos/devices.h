#ifndef HELLOS_DEVICES_H
#define HELLOS_DEVICES_H

#include <stdint.h>

#define HELLOS_TICK_HZ 100u

void devices_init(void);
uint32_t timer_ticks(void);
char keyboard_getchar(void);
void devices_reboot(void) __attribute__((noreturn));

#endif
