#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <hellos/shell.h>
#include <hellos/console.h>
#include <hellos/devices.h>
#include <hellos/memory.h>
#include <hellos/ramfs.h>

#define LINE_CAP (RAMFS_TEXT_MAX + RAMFS_NAME_MAX + 8u)

static char line[LINE_CAP];
static size_t used;
static bool discard_line;
static bool saw_return;

static void prompt(void) {
    uint8_t old = console_get_color();
    console_set_color(11, 0);
    console_write("hellos> ");
    console_set_color(old & 15u, old >> 4);
}

static bool space(char c) {
    return c == ' ' || c == '\t';
}

static char *skip_spaces(char *p) {
    while (space(*p)) ++p;
    return p;
}

static char *word(char **rest) {
    char *start = skip_spaces(*rest);
    char *p = start;
    while (*p && !space(*p)) ++p;
    if (*p) *p++ = '\0';
    *rest = skip_spaces(p);
    return start;
}

static bool equals(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static bool no_args(const char *args) {
    if (*args == '\0') return true;
    console_write("This command takes no arguments.\n");
    return false;
}

static char *filename(char *args, const char *usage) {
    char *name = word(&args);
    if (*name && !*args) return name;
    console_write(usage);
    return NULL;
}

static void show_storage(void) {
    console_write("Storage: ");
    console_write(ramfs_storage_status());
    console_putc('\n');
}

static void show_help(void) {
    console_write(
        "  help              show this list\n"
        "  about | version   system and release information\n"
        "  uptime            elapsed time since boot\n"
        "  mem | memtest     page allocator statistics or a live check\n"
        "  storage           show the current file storage status\n"
        "  ls                list files\n"
        "  cat NAME          print a file\n"
        "  write NAME TEXT   create or replace a file (omit TEXT for empty)\n"
        "  rm NAME           remove a file\n"
        "  fscheck           run the filesystem check\n"
        "  selftest          run both system checks\n"
        "  echo TEXT         print text\n"
        "  clear             clear the terminal\n"
        "  reboot | halt     restart or stop the guest CPU\n");
    show_storage();
}

static void show_memory(void) {
    console_write("Managed: ");
    console_write_dec(memory_total_kib());
    console_write(" KiB   Free: ");
    console_write_dec(memory_free_kib());
    console_write(" KiB\n");
}

static void list_files(void) {
    uint32_t count = ramfs_count();
    for (uint32_t i = 0; i < count; ++i) {
        const char *name = ramfs_name_at(i);
        if (!name) continue;
        console_write("  ");
        console_write(name);
        console_write("  ");
        console_write_dec(ramfs_size(name));
        console_write(" B\n");
    }
    console_write_dec(count);
    console_write(count == 1 ? " file" : " files");
    console_write(ramfs_persistent() ? " (disk)\n" : equals(ramfs_storage_status(), "Volatile RAM only") ? " (RAM)\n" : " (read-only)\n");
    show_storage();
}

static void file_error(void) {
    console_write("RAMFS: ");
    console_write(ramfs_error_string());
    console_putc('\n');
}

static void print_file(char *args) {
    char *name = filename(args, "Usage: cat NAME\n");
    if (!name) return;
    const char *data = ramfs_get(name);
    if (!data) {
        file_error();
        return;
    }
    console_write(data);
    uint32_t n = ramfs_size(name);
    if (!n || data[n - 1] != '\n') console_putc('\n');
}

static void write_file(char *args) {
    char *name = word(&args);
    if (!*name) {
        console_write("Usage: write NAME TEXT\n");
        return;
    }
    if (!ramfs_write(name, args)) {
        file_error();
        return;
    }
    console_write("Wrote ");
    console_write_dec(ramfs_size(name));
    console_write(" B to ");
    console_write(name);
    console_putc('\n');
    show_storage();
}

static void check(const char *name, bool pass) {
    console_write(name);
    console_write(pass ? ": PASS\n" : ": FAIL\n");
}

static void run(char *input) {
    char *cmd = word(&input);
    if (!*cmd) return;
    for (char *p = cmd; *p; ++p) {
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    }

    if (equals(cmd, "echo")) {
        console_write(input);
        console_putc('\n');
    } else if (equals(cmd, "write")) {
        write_file(input);
    } else if (equals(cmd, "cat")) {
        print_file(input);
    } else if (equals(cmd, "rm")) {
        char *name = filename(input, "Usage: rm NAME\n");
        if (name && ramfs_remove(name)) {
            console_write("Removed.\n");
            show_storage();
        }
        else if (name) file_error();
    } else if (equals(cmd, "help")) {
        if (no_args(input)) show_help();
    } else if (equals(cmd, "clear")) {
        if (no_args(input)) console_clear();
    } else if (equals(cmd, "version") || equals(cmd, "about")) {
        if (no_args(input)) {
            console_write("HellOS 0.3 | i386 protected mode | BIOS boot\n");
            show_storage();
        }
    } else if (equals(cmd, "uptime")) {
        if (no_args(input)) {
            uint32_t ticks = timer_ticks();
            console_write("Uptime: ");
            console_write_dec(ticks / 100u);
            console_putc('.');
            console_putc((char)('0' + (ticks / 10u) % 10u));
            console_putc((char)('0' + ticks % 10u));
            console_write(" s\n");
        }
    } else if (equals(cmd, "mem")) {
        if (no_args(input)) show_memory();
    } else if (equals(cmd, "storage")) {
        if (no_args(input)) show_storage();
    } else if (equals(cmd, "ls")) {
        if (no_args(input)) list_files();
    } else if (equals(cmd, "memtest") || equals(cmd, "fscheck") || equals(cmd, "selftest")) {
        if (!no_args(input)) return;
        if (!equals(cmd, "fscheck")) check("memory", memory_selftest());
        if (!equals(cmd, "memtest")) check("ramfs", ramfs_selftest());
    } else if (equals(cmd, "reboot")) {
        if (no_args(input)) {
            console_write("Restarting HellOS...\n");
            devices_reboot();
        }
    } else if (equals(cmd, "halt")) {
        if (no_args(input)) {
            console_write("HellOS halted. Reset the VM to boot again.\n");
            for (;;) __asm__ volatile ("cli; hlt" ::: "memory");
        }
    } else {
        console_write("Unknown command: ");
        console_write(cmd);
        console_write(". Type help.\n");
    }
}

void shell_init(void) {
    used = 0;
    discard_line = false;
    saw_return = false;
    uint8_t old = console_get_color();
    console_set_color(11, 0);
    console_write("\nHellOS 0.3\n");
    console_set_color(old & 15u, old >> 4);
    console_write("Type help for commands.\n");
    show_storage();
    console_putc('\n');
    prompt();
}

void shell_feed(char key) {
    if (key == '\n' && saw_return) {
        saw_return = false;
        return;
    }
    saw_return = key == '\r';
    if (key == '\r' || key == '\n') {
        console_putc('\n');
        if (!discard_line) {
            line[used] = '\0';
            run(line);
        }
        used = 0;
        discard_line = false;
        prompt();
        return;
    }
    if (key == 3) {
        console_write("^C\n");
        used = 0;
        discard_line = false;
        prompt();
        return;
    }
    if (discard_line) return;

    if (key == '\b' || key == 127) {
        if (used) {
            --used;
            console_putc('\b');
        }
    } else if (key == 21) {
        while (used) {
            --used;
            console_putc('\b');
        }
    } else {
        if (key == '\t') key = ' ';
        if ((unsigned char)key < 32u || (unsigned char)key > 126u) return;
        if (used == sizeof(line) - 1u) {
            discard_line = true;
            console_write("\nLine too long; discarded. Press Enter.\n");
            return;
        }
        line[used++] = key;
        console_putc(key);
    }
}
// Run a desktop shortcut without appending to a partially typed command.
void shell_shortcut(const char *command) {
    char input[16];
    unsigned n = 0;
    while (command[n] && n < sizeof(input)-1) {
        input[n] = command[n];
        ++n;
    }
    input[n] = 0;
    console_putc('\n');
    console_write(input);
    console_putc('\n');
    run(input);
    prompt();
    for (unsigned i = 0; i < used; ++i) console_putc(line[i]);
}
