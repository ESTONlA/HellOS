#include <hellos/console.h>
#include <hellos/devices.h>
#include <hellos/memory.h>
#include <hellos/ramfs.h>
#include <hellos/shell.h>

void kernel_main(void) {
    console_init();
    console_write("BOOT  32-bit protected mode\n");

    devices_init();
    console_write("INIT  Interrupts, PIT, keyboard\n");

    memory_init();
    console_write("RAM   ");
    console_write_dec(memory_total_kib());
    console_write(" KiB managed\n");

    ramfs_init();
    console_write("FS    Volatile RAM filesystem\n");

    __asm__ volatile ("sti" ::: "memory");
    shell_init();

    for (;;) {
        char key = keyboard_getchar();
        if (key)
            shell_feed(key);
        else
            __asm__ volatile ("hlt" ::: "memory");
    }
}

