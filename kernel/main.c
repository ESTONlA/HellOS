#include <hellos/console.h>
#include <hellos/devices.h>
#include <hellos/memory.h>
#include <hellos/ramfs.h>
#include <hellos/shell.h>
#include <hellos/framebuffer.h>
#include <hellos/desktop.h>
#include <hellos/ata.h>
#include <hellos/wallpaper.h>

void kernel_main(void) {
    console_init();
    console_write("BOOT  32-bit protected mode\n");

    devices_init();
    console_write("INIT  Interrupts, PIT, keyboard\n");
    if (mouse_available())
        console_write("INPUT PS/2 mouse\n");

    memory_init();
    console_write("RAM   ");
    console_write_dec(memory_total_kib());
    console_write(" KiB managed\n");

    ata_init();
    ramfs_init();
    console_write("FS    ");
    console_write(ramfs_storage_status());
    console_putc('\n');

    bool graphics = fb_init();
    if (graphics) {
        console_write("VBE   ");
        console_write_dec((uint32_t)fb_width());
        console_putc('x');
        console_write_dec((uint32_t)fb_height());
        console_write(" linear framebuffer\n");
    } else {
        console_write("VBE   Graphics unavailable; console mode\n");
    }

    if (graphics) {
        bool loaded_wallpaper = wallpaper_init();
        console_write(loaded_wallpaper ? "UI    Wallpaper loaded\n" : "UI    Default background\n");
    }
    __asm__ volatile ("sti" ::: "memory");
    shell_init();
    bool desktop = graphics && desktop_init();

    for (;;) {
        char key;
        unsigned limit = 128;
        while (limit-- && (key = serial_getchar()) != 0)
            shell_feed(key);

        limit = 128;
        while (limit-- && (key = keyboard_getchar()) != 0) {
            if (desktop)
                desktop_key(key);
            else
                shell_feed(key);
        }

        HellosMouseEvent event;
        limit = 128;
        while (limit-- && mouse_get_event(&event)) {
            if (desktop)
                desktop_mouse(event.dx, event.dy, event.buttons);
        }

        if (desktop)
            desktop_render_if_dirty();
        else if (graphics && console_take_dirty()) {
            fb_reset_clip();
            fb_clear(0x101014);
            console_render(8, 8, fb_width() - 16, fb_height() - 16);
            fb_present();
        }

        __asm__ volatile ("hlt" ::: "memory");
    }
}


