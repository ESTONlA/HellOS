#include <hellos/console.h>
#include <hellos/io.h>
#include <stdbool.h>
#include <stddef.h>

enum { WIDTH = 80, HEIGHT = 25, UART = 0x3f8, CRTC = 0x3d4 };
static volatile uint16_t *const cells = (volatile uint16_t *)0xb8000;
static uint8_t row, col, attr = 0x0e;
static bool serial_ready, last_cr;

static void uart_init(void) {
    serial_ready = false;
    last_cr = false;
    if (inb(UART + 5) == 0xff)
        return;

    outb(UART + 1, 0x00);
    outb(UART + 3, 0x80);
    outb(UART + 0, 0x01);
    outb(UART + 1, 0x00);
    outb(UART + 3, 0x03);
    outb(UART + 2, 0x07);
    outb(UART + 4, 0x03);
    serial_ready = true;
}

static void uart_byte(uint8_t ch) {
    if (!serial_ready)
        return;
    for (unsigned attempt = 0; attempt < 32768; ++attempt) {
        if (inb(UART + 5) & 0x20) {
            outb(UART, ch);
            return;
        }
    }
    serial_ready = false;
}

static void serial_char(uint8_t ch) {
    if (ch == '\n' && !last_cr)
        uart_byte('\r');
    uart_byte(ch);
    last_cr = ch == '\r';
}

static void show_cursor(void) {
    uint16_t location = (uint16_t)(row * WIDTH + col);
    outb(CRTC, 0x0f);
    outb(CRTC + 1, (uint8_t)location);
    outb(CRTC, 0x0e);
    outb(CRTC + 1, (uint8_t)(location >> 8));
}

static uint16_t cell(uint8_t ch) {
    return (uint16_t)(((uint16_t)attr << 8) | ch);
}

static void clear_row(unsigned y) {
    for (unsigned x = 0; x < WIDTH; ++x)
        cells[y * WIDTH + x] = cell(' ');
}

static void next_row(void) {
    col = 0;
    if (++row < HEIGHT)
        return;
    for (unsigned i = 0; i < (HEIGHT - 1) * WIDTH; ++i)
        cells[i] = cells[i + WIDTH];
    row = HEIGHT - 1;
    clear_row(row);
}

static void print_cell(uint8_t ch) {
    cells[row * WIDTH + col] = cell(ch);
    if (++col == WIDTH)
        next_row();
}

static void palette(uint8_t index, uint8_t r, uint8_t g, uint8_t b) {
    outb(0x3c8, index);
    outb(0x3c9, r);
    outb(0x3c9, g);
    outb(0x3c9, b);
}

void console_init(void) {
    attr = 0x0e;
    uart_init();
    palette(0, 4, 4, 5);
    palette(14, 58, 44, 23);
    palette(62, 58, 44, 23);
    outb(CRTC, 0x0a);
    outb(CRTC + 1, 0x0e);
    outb(CRTC, 0x0b);
    outb(CRTC + 1, 0x0f);
    console_clear();
}

void console_clear(void) {
    for (unsigned y = 0; y < HEIGHT; ++y)
        clear_row(y);
    row = col = 0;
    show_cursor();
}

void console_set_color(uint8_t fg, uint8_t bg) {
    attr = (uint8_t)((fg & 15u) | ((bg & 7u) << 4));
}

uint8_t console_get_color(void) {
    return attr;
}

void console_set_cursor(uint8_t y, uint8_t x) {
    row = y < HEIGHT ? y : HEIGHT - 1;
    col = x < WIDTH ? x : WIDTH - 1;
    show_cursor();
}

void console_putc(char ch) {
    switch (ch) {
    case '\n':
        next_row();
        serial_char('\n');
        break;
    case '\r':
        col = 0;
        serial_char('\r');
        break;
    case '\t': {
        unsigned spaces = 4u - (col & 3u);
        while (spaces--) {
            print_cell(' ');
            serial_char(' ');
        }
        break;
    }
    case '\b':
        if (col == 0 && row == 0)
            return;
        if (col == 0) {
            --row;
            col = WIDTH;
        }
        cells[row * WIDTH + --col] = cell(' ');
        serial_char('\b');
        serial_char(' ');
        serial_char('\b');
        break;
    default:
        if ((uint8_t)ch < 32)
            return;
        print_cell((uint8_t)ch);
        serial_char((uint8_t)ch);
    }
    show_cursor();
}

void console_write(const char *text) {
    if (!text)
        return;
    while (*text)
        console_putc(*text++);
}

void console_write_hex(uint32_t value) {
    static const char digits[] = "0123456789ABCDEF";
    console_write("0x");
    for (int shift = 28; shift >= 0; shift -= 4)
        console_putc(digits[(value >> shift) & 15u]);
}

void console_write_dec(uint32_t value) {
    char digits[10];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value != 0);
    while (count != 0)
        console_putc(digits[--count]);
}
