#include <hellos/console.h>
#include <hellos/framebuffer.h>
#include <hellos/io.h>
#include <stddef.h>

enum { WIDTH = 80, HEIGHT = 25, UART = 0x3f8, CRTC = 0x3d4 };
enum { GLYPH_WIDTH = 8, GLYPH_HEIGHT = 16 };

static volatile uint16_t *const vga_cells = (volatile uint16_t *)0xb8000;
static uint16_t cells[WIDTH * HEIGHT];
static uint8_t row, col, attr = 0x0e;
static bool vga_active, serial_ready, last_cr, dirty;

static const uint32_t colors[16] = {
    0x101014, 0x2020aa, 0x00aa00, 0x00aaaa,
    0xaa0000, 0xaa00aa, 0xaa5500, 0xaaaaaa,
    0x555555, 0x5555ff, 0x55ff55, 0x55ffff,
    0xff5555, 0xff55ff, 0xeab25d, 0xffffff
};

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
    dirty = true;
    if (!vga_active)
        return;
    uint16_t location = (uint16_t)(row * WIDTH + col);
    outb(CRTC, 0x0f);
    outb(CRTC + 1, (uint8_t)location);
    outb(CRTC, 0x0e);
    outb(CRTC + 1, (uint8_t)(location >> 8));
}

static uint16_t cell(uint8_t ch) {
    return (uint16_t)(((uint16_t)attr << 8) | ch);
}

static void store_cell(unsigned index, uint16_t value) {
    cells[index] = value;
    if (vga_active)
        vga_cells[index] = value;
    dirty = true;
}

static void clear_row(unsigned y) {
    for (unsigned x = 0; x < WIDTH; ++x)
        store_cell(y * WIDTH + x, cell(' '));
}

static void next_row(void) {
    col = 0;
    if (++row < HEIGHT)
        return;
    for (unsigned i = 0; i < (HEIGHT - 1) * WIDTH; ++i)
        store_cell(i, cells[i + WIDTH]);
    row = HEIGHT - 1;
    clear_row(row);
}

static void print_cell(uint8_t ch) {
    store_cell(row * WIDTH + col, cell(ch));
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
    vga_active = !fb_boot_available();
    if (vga_active) {
        palette(0, 4, 4, 5);
        palette(14, 58, 44, 23);
        palette(62, 58, 44, 23);
        outb(CRTC, 0x0a);
        outb(CRTC + 1, 0x0e);
        outb(CRTC, 0x0b);
        outb(CRTC + 1, 0x0f);
    }
    console_clear();
}

void console_clear(void) {
    for (unsigned y = 0; y < HEIGHT; ++y)
        clear_row(y);
    row = col = 0;
    show_cursor();
}

void console_set_color(uint8_t fg, uint8_t bg) {
    uint8_t value = (uint8_t)((fg & 15u) | ((bg & 7u) << 4));
    if (attr != value) {
        attr = value;
        dirty = true;
    }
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
        store_cell(row * WIDTH + --col, cell(' '));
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

bool console_take_dirty(void) {
    bool changed = dirty;
    dirty = false;
    return changed;
}

void console_render(int x, int y, int w, int h) {
    if (!fb_available() || w <= 0 || h <= 0)
        return;

    int columns = w / GLYPH_WIDTH;
    int rows = h / GLYPH_HEIGHT;
    if (columns > WIDTH) columns = WIDTH;
    if (rows > HEIGHT) rows = HEIGHT;

    fb_clip(x, y, w, h);
    fb_rect(x, y, w, h, colors[0]);
    if (columns == 0 || rows == 0) {
        fb_reset_clip();
        return;
    }

    int first_row = row >= rows ? row - rows + 1 : 0;
    int first_col = col >= columns ? col - columns + 1 : 0;
    for (int dy = 0; dy < rows; ++dy) {
        const uint16_t *line = cells + (first_row + dy) * WIDTH + first_col;
        int py = y + dy * GLYPH_HEIGHT;
        int dx = 0;

        while (dx < columns) {
            unsigned bg = (line[dx] >> 12) & 7u;
            int end = dx + 1;
            while (end < columns && ((line[end] >> 12) & 7u) == bg)
                ++end;
            if (bg != 0)
                fb_rect(x + dx * GLYPH_WIDTH, py,
                        (end - dx) * GLYPH_WIDTH, GLYPH_HEIGHT, colors[bg]);
            dx = end;
        }

        for (dx = 0; dx < columns; ++dx) {
            uint8_t ch = (uint8_t)line[dx];
            if (ch != ' ' && ch != 0)
                fb_char(x + dx * GLYPH_WIDTH, py, (char)ch,
                        colors[(line[dx] >> 8) & 15u]);
        }
    }

    uint32_t caret_color = colors[attr & 15u];
    fb_rect(x + (col - first_col) * GLYPH_WIDTH,
            y + (row - first_row) * GLYPH_HEIGHT + GLYPH_HEIGHT - 2,
            GLYPH_WIDTH - 1, 2, caret_color);
    fb_reset_clip();
}

// Compact graphical terminal. Wrap each occupied console row to the
// current window width, keeping the caret and most recent output visible.
int console_compact(int x,int y,int width,int height) {
    int cols=width/6;
    if (cols<1) return 0;
    int bottom=y+height, py=bottom-12;
    for (int r=row;r>=0 && py>=y;r--) {
        int length=WIDTH;
        while (length>0 && (uint8_t)cells[r*WIDTH+length-1]==' ') --length;
        if (r==row && length<=col) length=col+1;
        int lines=length?(length+cols-1)/cols:1;
        for (int k=lines-1;k>=0 && py>=y;--k,py-=12) {
            for (int j=0;j<cols && k*cols+j<length;j++) {
                int index=k*cols+j;
                uint16_t cell_value=cells[r*WIDTH+index];
                char text[2]={(char)cell_value,0};
                unsigned fg=(cell_value>>8)&15;
                if (text[0]!=' ')
                    fb_small(x+j*6,py+2,text,fg==14?0x92B8EA:colors[fg]);
                if (r==row && index==col)
                    fb_rect(x+j*6,py,5,11,0x82B2EC);
            }
        }
    }
    return py+12-y;
}

void console_desktop_prompt(void) {
    // Preserve the live shell prompt while removing the boot log from the GUI.
    for (unsigned i=0;i<WIDTH;i++) cells[i]=cells[row*WIDTH+i];
    for (unsigned i=1;i<HEIGHT;i++) clear_row(i);
    row=0;
}
