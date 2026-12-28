#ifndef HELLOS_RTC_H
#define HELLOS_RTC_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t year;
    uint8_t month, day, hour, minute, second;
} HellosDateTime;

bool rtc_get_time(HellosDateTime *time);
#endif

