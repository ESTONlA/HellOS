#include <hellos/devices.h>
#include <hellos/console.h>
#include <hellos/io.h>
#include <stdbool.h>
#include <stddef.h>

enum {
    PIC_MASTER = 0x20, PIC_SLAVE = 0xa0,
    PIC_FIRST_VECTOR = 0x20, PIC_EOI = 0x20,
    KBD_DATA = 0x60, KBD_STATUS = 0x64,
    COM1 = 0x3f8, KEY_QUEUE_SIZE = 128
};

struct idt_gate {
    uint16_t offset_low, selector;
    uint8_t reserved, attributes;
    uint16_t offset_high;
} __attribute__((packed));

struct idt_register {
    uint16_t limit;
    uint32_t address;
} __attribute__((packed));

_Static_assert(sizeof(struct idt_gate) == 8, "wrong IDT entry size");
_Static_assert(sizeof(struct idt_register) == 6, "wrong IDTR size");

extern const uint32_t isr_vectors[256] __asm__("hellos_isr_vectors");
static struct idt_gate idt[256] __attribute__((aligned(16)));
static volatile uint32_t ticks;
static volatile uint8_t queue_head, queue_tail;
static volatile char keys[KEY_QUEUE_SIZE];
static bool left_shift, right_shift, left_ctrl, right_ctrl;
static bool caps, caps_down, extended, serial_after_cr;
static uint8_t skip_pause;

static const char letter_or_key[0x59] = {
    [0x01] = 27,
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8',
    [0x0a] = '9', [0x0b] = '0', [0x0c] = '-', [0x0d] = '=',
    [0x0e] = '\b', [0x0f] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1a] = '[', [0x1b] = ']',
    [0x1c] = '\n',
    [0x1e] = 'a', [0x1f] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = 96,
    [0x2b] = '\\', [0x2c] = 'z', [0x2d] = 'x', [0x2e] = 'c',
    [0x2f] = 'v', [0x30] = 'b', [0x31] = 'n', [0x32] = 'm',
    [0x33] = ',', [0x34] = '.', [0x35] = '/', [0x37] = '*',
    [0x39] = ' ', [0x4a] = '-', [0x4e] = '+'
};

static const char shifted_key[0x59] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*',
    [0x0a] = '(', [0x0b] = ')', [0x0c] = '_', [0x0d] = '+',
    [0x1a] = '{', [0x1b] = '}', [0x27] = ':', [0x28] = '"',
    [0x29] = '~', [0x2b] = '|', [0x33] = '<', [0x34] = '>',
    [0x35] = '?'
};

static void enqueue(char c) {
    uint8_t next = (uint8_t)((queue_head + 1u) & (KEY_QUEUE_SIZE - 1u));
    if (c != 0 && next != queue_tail) {
        keys[queue_head] = c;
        queue_head = next;
    }
}

static void scan_code(uint8_t raw) {
    if (skip_pause != 0) { --skip_pause; return; }
    if (raw == 0xe1) { skip_pause = 5; extended = false; return; }
    if (raw == 0xe0) { extended = true; return; }

    bool released = (raw & 0x80u) != 0;
    uint8_t code = raw & 0x7fu;
    if (extended) {
        extended = false;
        if (code == 0x1d) right_ctrl = !released;
        if (!released && code == 0x1c) enqueue('\n');
        if (!released && code == 0x35) enqueue('/');
        return;
    }
    switch (code) {
        case 0x2a: left_shift = !released; return;
        case 0x36: right_shift = !released; return;
        case 0x1d: left_ctrl = !released; return;
        case 0x3a:
            if (!released && !caps_down) caps = !caps;
            caps_down = !released;
            return;
        default: break;
    }
    if (released || code >= sizeof(letter_or_key)) return;
    char c = letter_or_key[code];
    bool shift = left_shift || right_shift;
    if (c >= 'a' && c <= 'z') {
        if (left_ctrl || right_ctrl) c = (char)(c - 'a' + 1);
        else if (shift != caps) c = (char)(c - 'a' + 'A');
    } else if (shift && shifted_key[code] != 0) {
        c = shifted_key[code];
    }
    enqueue(c);
}

static bool wait_kbd(uint8_t mask, uint8_t expected) {
    for (unsigned i = 0; i < 8192; ++i) {
        if ((inb(KBD_STATUS) & mask) == expected) return true;
    }
    return false;
}

static void keyboard_init(void) {
    if (inb(KBD_STATUS) == 0xff || !wait_kbd(2, 0)) return;
    outb(KBD_STATUS, 0xad);
    if (!wait_kbd(2, 0)) return;
    for (unsigned i = 0; i < 128 && (inb(KBD_STATUS) & 1); ++i) {
        (void)inb(KBD_DATA);
    }

    outb(KBD_STATUS, 0x20);
    if (wait_kbd(1, 1)) {
        uint8_t command = inb(KBD_DATA);
        if (wait_kbd(2, 0)) {
            outb(KBD_STATUS, 0x60);
            if (wait_kbd(2, 0))
                outb(KBD_DATA, (uint8_t)((command | 0x41u) & ~0x10u));
        }
    }
    if (wait_kbd(2, 0)) outb(KBD_STATUS, 0xae);
    if (wait_kbd(2, 0)) outb(KBD_DATA, 0xf4);
}

static void pic_write(uint16_t port, uint8_t data) {
    outb(port, data);
    outb(0x80, 0);
}

static void pic_init(void) {
    pic_write(PIC_MASTER + 1, 0xff);
    pic_write(PIC_SLAVE + 1, 0xff);
    pic_write(PIC_MASTER, 0x11);
    pic_write(PIC_SLAVE, 0x11);
    pic_write(PIC_MASTER + 1, PIC_FIRST_VECTOR);
    pic_write(PIC_SLAVE + 1, PIC_FIRST_VECTOR + 8);
    pic_write(PIC_MASTER + 1, 0x04);
    pic_write(PIC_SLAVE + 1, 0x02);
    pic_write(PIC_MASTER + 1, 0x01);
    pic_write(PIC_SLAVE + 1, 0x01);
    pic_write(PIC_MASTER + 1, 0xfc);
    pic_write(PIC_SLAVE + 1, 0xff);
}

void devices_init(void) {
    __asm__ volatile ("cli" ::: "memory");
    for (unsigned i = 0; i < 256; ++i) {
        uint32_t address = isr_vectors[i];
        idt[i].offset_low = (uint16_t)address;
        idt[i].selector = 0x08;
        idt[i].reserved = 0;
        idt[i].attributes = 0x8e;
        idt[i].offset_high = (uint16_t)(address >> 16);
    }
    const struct idt_register descriptor = {
        (uint16_t)(sizeof(idt) - 1), (uint32_t)(uintptr_t)idt
    };
    __asm__ volatile ("lidt %0" :: "m"(descriptor) : "memory");
    pic_init();
    const uint16_t divisor = (uint16_t)((1193182u + HELLOS_TICK_HZ / 2u) / HELLOS_TICK_HZ);
    outb(0x43, 0x34);
    outb(0x40, (uint8_t)divisor);
    outb(0x40, (uint8_t)(divisor >> 8));
    keyboard_init();
}

uint32_t timer_ticks(void) {
    return ticks;
}

char keyboard_getchar(void) {
    uint8_t tail = queue_tail;
    if (tail != queue_head) {
        char c = keys[tail];
        queue_tail = (uint8_t)((tail + 1u) & (KEY_QUEUE_SIZE - 1u));
        return c;
    }
    uint8_t status = inb(COM1 + 5);
    if (status == 0xff || !(status & 1u)) return 0;
    char c = (char)inb(COM1);
    if (c == '\n' && serial_after_cr) {
        serial_after_cr = false;
        return 0;
    }
    serial_after_cr = (c == '\r');
    if (c == '\r') return '\n';
    if (c == 127) return '\b';
    return c;
}

void hellos_interrupt(uint32_t vector, uint32_t error, uint32_t eip) __asm__("hellos_interrupt");
void hellos_interrupt(uint32_t vector, uint32_t error, uint32_t eip) {
    if (vector < PIC_FIRST_VECTOR || vector >= PIC_FIRST_VECTOR + 16) {
        console_write("\nCPU fault "); console_write_dec(vector);
        console_write("  error="); console_write_hex(error);
        console_write("  ip="); console_write_hex(eip);
        if (vector == 14) {
            uint32_t cr2;
            __asm__ volatile ("movl %%cr2,%0" : "=r"(cr2));
            console_write("  address="); console_write_hex(cr2);
        }
        console_write("\nSystem halted.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }
    unsigned irq = vector - PIC_FIRST_VECTOR;
    if (irq == 7 || irq == 15) {
        uint16_t pic = irq == 7 ? PIC_MASTER : PIC_SLAVE;
        outb(pic, 0x0b);
        if (!(inb(pic) & 0x80)) {
            if (irq == 15) outb(PIC_MASTER, PIC_EOI);
            return;
        }
    }
    if (irq == 0) ++ticks;
    if (irq == 1) {
        for (unsigned i = 0; i < 16; ++i) {
            uint8_t status = inb(KBD_STATUS);
            if (!(status & 1)) break;
            uint8_t raw = inb(KBD_DATA);
            if (!(status & 0xe0)) scan_code(raw);
        }
    }
    if (irq >= 8) outb(PIC_SLAVE, PIC_EOI);
    outb(PIC_MASTER, PIC_EOI);
}

void devices_reboot(void) {
    __asm__ volatile ("cli" ::: "memory");
    if (wait_kbd(2, 0)) outb(KBD_STATUS, 0xfe);
    for (unsigned i = 0; i < 65536; ++i) __asm__ volatile ("pause");
    const struct idt_register empty = { 0, 0 };
    __asm__ volatile ("lidt %0; int $3" :: "m"(empty) : "memory");
    for (;;) __asm__ volatile ("hlt");
}
