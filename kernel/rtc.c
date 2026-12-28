#include <hellos/rtc.h>
#include <hellos/io.h>

typedef struct {
    uint8_t second, minute, hour, day, month, year, century, status;
} RtcSnapshot;

static uint8_t cmos(uint8_t reg) {
    outb(0x70, (uint8_t)(reg | 0x80));
    return inb(0x71);
}

static bool wait_ready(void) {
    for (unsigned i = 0; i < 100000; ++i)
        if (!(cmos(0x0a) & 0x80)) return true;
    return false;
}

static bool read_snapshot(RtcSnapshot *s) {
    if (!wait_ready()) return false;
    s->second = cmos(0);
    s->minute = cmos(2);
    s->hour = cmos(4);
    s->day = cmos(7);
    s->month = cmos(8);
    s->year = cmos(9);
    s->century = cmos(0x32);
    s->status = cmos(0x0b);
    return !(cmos(0x0a) & 0x80);
}

static bool same(const RtcSnapshot *a, const RtcSnapshot *b) {
    return a->second == b->second && a->minute == b->minute &&
           a->hour == b->hour && a->day == b->day &&
           a->month == b->month && a->year == b->year &&
           a->century == b->century && a->status == b->status;
}

static unsigned decode(uint8_t v, bool binary) {
    if (binary) return v;
    if ((v & 15u) > 9 || (v >> 4) > 9) return 255;
    return (v >> 4) * 10u + (v & 15u);
}

bool rtc_get_time(HellosDateTime *time) {
    if (!time) return false;
    RtcSnapshot a, b;
    bool valid = false;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        if (read_snapshot(&a) && read_snapshot(&b) && same(&a, &b)) {
            valid = true;
            break;
        }
    }
    outb(0x70, 0);
    if (!valid) return false;

    bool binary = (a.status & 4u) != 0;
    unsigned second = decode(a.second, binary), minute = decode(a.minute, binary);
    unsigned hour = decode(a.hour & 0x7fu, binary);
    unsigned day = decode(a.day, binary), month = decode(a.month, binary);
    unsigned year = decode(a.year, binary), century = decode(a.century, binary);
    if (!(a.status & 2u)) {
        if (hour < 1 || hour > 12) return false;
        hour = hour % 12u + ((a.hour & 0x80) ? 12u : 0u);
    }
    if (century < 19 || century > 99) century = 20;
    if (second > 59 || minute > 59 || hour > 23 ||
        month < 1 || month > 12 || day < 1 || day > 31 || year > 99)
        return false;
    *time = (HellosDateTime){(uint16_t)(century*100u + year),
                            (uint8_t)month, (uint8_t)day, (uint8_t)hour,
                            (uint8_t)minute, (uint8_t)second};
    return true;
}

