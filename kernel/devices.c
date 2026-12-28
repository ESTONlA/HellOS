#include <hellos/devices.h>
#include <hellos/console.h>
#include <hellos/io.h>
#include <stdbool.h>
#include <stddef.h>

enum {
    PIC_MASTER = 0x20, PIC_SLAVE = 0xa0,
    PIC_FIRST_VECTOR = 0x20, PIC_EOI = 0x20,
    KBD_DATA = 0x60, KBD_STATUS = 0x64,
    COM1 = 0x3f8, KEY_QUEUE_SIZE = 128, MOUSE_QUEUE_SIZE = 64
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
static volatile HellosMouseEvent mouse_events[MOUSE_QUEUE_SIZE];
static volatile uint8_t mouse_head, mouse_tail;
static uint8_t mouse_packet[3], mouse_packet_count;
static bool mouse_ready;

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


static int16_t add_delta(int16_t a, int16_t b) {
    int32_t sum = (int32_t)a + (int32_t)b;
    if (sum > 32767) return 32767;
    if (sum < -32768) return (-32767 - 1);
    return (int16_t)sum;
}

static void enqueue_mouse(int16_t dx, int16_t dy, uint8_t buttons) {
    uint8_t head = mouse_head;
    uint8_t next = (uint8_t)((head + 1u) & (MOUSE_QUEUE_SIZE - 1u));
    if (next == mouse_tail) {
        /* Coalesce backlog at the producer end; retain the final button state. */
        uint8_t last = (uint8_t)((head - 1u) & (MOUSE_QUEUE_SIZE - 1u));
        mouse_events[last].dx = add_delta(mouse_events[last].dx, dx);
        mouse_events[last].dy = add_delta(mouse_events[last].dy, dy);
        mouse_events[last].buttons = buttons;
        return;
    }
    mouse_events[head].dx = dx;
    mouse_events[head].dy = dy;
    mouse_events[head].buttons = buttons;
    mouse_head = next;
}

static void mouse_byte(uint8_t raw) {
    if (mouse_packet_count == 0 && !(raw & 0x08u)) return;
    mouse_packet[mouse_packet_count++] = raw;
    if (mouse_packet_count != 3) return;
    mouse_packet_count = 0;
    uint8_t flags = mouse_packet[0];
    if (flags & 0xc0u) return;

    int16_t dx = (int16_t)mouse_packet[1] - ((flags & 0x10u) ? 256 : 0);
    int16_t up = (int16_t)mouse_packet[2] - ((flags & 0x20u) ? 256 : 0);
    enqueue_mouse(dx, (int16_t)-up, flags & 0x07u);
}

bool mouse_available(void) {
    return mouse_ready;
}

bool mouse_get_event(HellosMouseEvent *event) {
    if (!event) return false;
    uint8_t tail = mouse_tail;
    if (tail == mouse_head) return false;
    event->dx = mouse_events[tail].dx;
    event->dy = mouse_events[tail].dy;
    event->buttons = mouse_events[tail].buttons;
    mouse_tail = (uint8_t)((tail + 1u) & (MOUSE_QUEUE_SIZE - 1u));
    return true;
}


static bool wait_kbd(uint8_t mask, uint8_t expected) {
    for (unsigned i = 0; i < 8192; ++i) {
        if ((inb(KBD_STATUS) & mask) == expected) return true;
    }
    return false;
}

static bool controller_command(uint8_t command) {
    if (!wait_kbd(2, 0)) return false;
    outb(KBD_STATUS, command);
    return true;
}

static bool controller_data(uint8_t data) {
    if (!wait_kbd(2, 0)) return false;
    outb(KBD_DATA, data);
    return true;
}

static void drain_ps2(void) {
    for (unsigned i = 0; i < 128; ++i) {
        uint8_t status = inb(KBD_STATUS);
        if (status == 0xff || !(status & 1u)) return;
        (void)inb(KBD_DATA);
    }
}

static bool read_reply(bool aux, uint8_t *reply) {
    for (unsigned i = 0; i < 32768; ++i) {
        uint8_t status = inb(KBD_STATUS);
        if (status == 0xff) return false;
        if (!(status & 1u)) continue;
        uint8_t raw = inb(KBD_DATA);
        if (status & 0xc0u) continue;
        bool from_aux = (status & 0x20u) != 0;
        if (from_aux == aux) {
            *reply = raw;
            return true;
        }
        /* The other PS/2 port may still contain actionable input. */
        if (!from_aux) scan_code(raw);
    }
    return false;
}

static bool read_config(uint8_t *config) {
    return controller_command(0x20) && read_reply(false, config);
}

static bool write_config(uint8_t config) {
    return controller_command(0x60) && controller_data(config);
}

static bool device_command(bool aux, uint8_t command) {
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        if (aux && !controller_command(0xd4)) return false;
        if (!controller_data(command)) return false;
        for (unsigned i = 0; i < 8; ++i) {
            uint8_t reply;
            if (!read_reply(aux, &reply)) return false;
            if (reply == 0xfa) return true;
            if (reply == 0xfe) break;
            if (reply == 0xfc || reply == 0xfd) return false;
            if (!aux) scan_code(reply);
        }
    }
    return false;
}

static void ps2_init(void) {
    mouse_ready = false;
    mouse_packet_count = 0;
    mouse_head = mouse_tail = 0;
    if (inb(KBD_STATUS) == 0xff || !controller_command(0xad)) return;
    (void)controller_command(0xa7);
    drain_ps2();

    uint8_t original;
    if (!read_config(&original)) {
        (void)controller_command(0xae);
        (void)device_command(false, 0xf4);
        return;
    }
    /* Leave both ports' IRQs disabled while negotiating device commands. */
    uint8_t quiet = (uint8_t)((original | 0x40u) & ~3u);
    bool aux = false;
    if (write_config(quiet) && controller_command(0xa8)) {
        uint8_t active;
        if (read_config(&active) && !(active & 0x20u)) {
            aux = device_command(true, 0xf5) &&
                  device_command(true, 0xf6);
        }
    }
    if (!aux) (void)controller_command(0xa7);

    (void)controller_command(0xae);
    (void)device_command(false, 0xf4);

    /* Re-enable keyboard only, until the 3-byte AUX stream ACKs F4. */
    uint8_t config = (uint8_t)((quiet | 1u) & ~0x10u);
    if (aux) config &= (uint8_t)~0x20u;
    else config |= 0x20u;
    (void)write_config(config);
    if (aux && device_command(true, 0xf4)) {
        mouse_ready = write_config((uint8_t)(config | 2u));
    }
    if (!mouse_ready) {
        if (aux) (void)device_command(true, 0xf5);
        (void)controller_command(0xa7);
        (void)write_config((uint8_t)((config | 0x20u) & ~2u));
    }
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
    pic_write(PIC_MASTER + 1, 0xff);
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
    ps2_init();
    pic_write(PIC_MASTER + 1, mouse_ready ? 0xf8 : 0xfc);
    pic_write(PIC_SLAVE + 1, mouse_ready ? 0xef : 0xff);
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
    return 0;
}

char serial_getchar(void) {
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
    if (irq == 1 || irq == 12) {
        for (unsigned i = 0; i < 32; ++i) {
            uint8_t status = inb(KBD_STATUS);
            if (status == 0xff || !(status & 1u)) break;
            uint8_t raw = inb(KBD_DATA);
            if (status & 0xc0u) {
                if (status & 0x20u) mouse_packet_count = 0;
                else { extended = false; skip_pause = 0; }
                continue;
            }
            if (status & 0x20u) {
                if (mouse_ready) mouse_byte(raw);
            } else {
                scan_code(raw);
            }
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
