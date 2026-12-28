#include <hellos/apps.h>
#include <hellos/framebuffer.h>
#include <hellos/console.h>
#include <hellos/devices.h>
#include <hellos/memory.h>
#include <hellos/ramfs.h>
#include <hellos/shell.h>
#include <hellos/wallpaper.h>
#include <stddef.h>
#include <cpuid.h>

#define PANEL 0x172129u
#define CHROME 0x24323Du
#define EDGE 0x3D5363u
#define TEXT 0xE5ECF1u
#define ACCENT 0x75B8E8u
#define MUTED 0xA6B7C2u
#define SELECTED 0x314D60u
#define RED 0xF1A59Au

typedef struct { int x, y, w, h; } Rect;
typedef struct { int row, col; } Cell;
typedef struct { Rect list, preview, previous, next, remove, preview_up, preview_down, output; int rows, cols, lines; } FileLayout;
typedef struct { Rect save, reload, create, up, down, editor; int rows, cols; } NoteLayout;

enum NoteAction { NOTE_NONE, NOTE_SAVE, NOTE_RELOAD, NOTE_NEW };

static bool dirty;
static uint32_t last_second;
static uint32_t files_offset;
static int preview_scroll;
static char selected[RAMFS_NAME_MAX + 1u];
static bool pending_delete, files_error;
static const char *files_status;

static char notes[RAMFS_TEXT_MAX + 1u];
static char notes_original[RAMFS_TEXT_MAX + 1u];
static uint32_t notes_length, notes_caret;
static bool notes_dirty, notes_had_file, notes_cr;
static int note_scroll, note_cols, note_rows;
static enum NoteAction note_pending;
static const char *notes_status;
static bool notes_error;
static char cpu_vendor[13];
static bool settings_wallpaper;
static const char *wallpaper_status;
static bool wallpaper_error;

static int min_i(int a, int b) { return a < b ? a : b; }
static int max_i(int a, int b) { return a > b ? a : b; }

static bool inside(Rect r, int x, int y) {
    return r.w > 0 && r.h > 0 && x >= r.x && y >= r.y && x - r.x < r.w && y - r.y < r.h;
}

static void fill(Rect r, uint32_t color) {
    if (r.w > 0 && r.h > 0) fb_rect(r.x, r.y, r.w, r.h, color);
}

static void border(Rect r, uint32_t color) {
    if (r.w > 0 && r.h > 0) fb_outline(r.x, r.y, r.w, r.h, color);
}

static void fit_text(int x, int y, int width, const char *s, uint32_t color) {
    int cols = max_i(0, width / 8);
    while (cols-- && *s && *s != '\n') {
        fb_char(x, y, *s, color);
        x += 8;
        ++s;
    }
}

static void button(Rect r, const char *label, bool active, bool warning) {
    fill(r, CHROME);
    border(r, active ? ACCENT : EDGE);
    uint32_t len = 0;
    for (const char *p = label; *p; ++p) ++len;
    int x = r.x + max_i(3, (r.w - (int)len * 8) / 2);
    fit_text(x, r.y + max_i(0, (r.h - 16) / 2), r.w - (x - r.x) - 2, label,
             warning ? RED : active ? ACCENT : TEXT);
}

static char *append(char *dest, const char *source) {
    while (*source) *dest++ = *source++;
    *dest = 0;
    return dest;
}

static char *number(char *dest, uint32_t value) {
    char reversed[10];
    uint32_t n = 0;
    do { reversed[n++] = (char)('0' + value % 10u); value /= 10u; } while (value);
    while (n) *dest++ = reversed[--n];
    *dest = 0;
    return dest;
}

static bool same(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static const char *storage_label(void) {
    if (ramfs_persistent()) return "Disk";
    if (same(ramfs_storage_status(), "Volatile RAM only")) return "RAM only";
    return "Read-only";
}

static void read_cpu_vendor(void) {
    unsigned int a, b, ec, d;
    if (!__get_cpuid(0, &a, &b, &ec, &d)) {
        append(cpu_vendor, "Unavailable");
        return;
    }
    uint32_t words[3] = {b, d, ec};
    for (int i = 0; i < 12; ++i) cpu_vendor[i] = (char)(words[i / 4] >> ((i % 4) * 8));
    cpu_vendor[12] = 0;
}

static uint32_t copy_bounded(char *dest, const char *source, uint32_t limit) {
    uint32_t n = 0;
    if (source) while (n < limit && source[n]) { dest[n] = source[n]; ++n; }
    dest[n] = 0;
    return n;
}

static void step_cell(Cell *p, char c, int cols) {
    if (c == '\n' || ++p->col >= cols) {
        ++p->row;
        p->col = 0;
    }
}

static Cell cell_at(const char *s, uint32_t index, int cols) {
    Cell p = {0, 0};
    for (uint32_t i = 0; i < index && s[i]; ++i) step_cell(&p, s[i], cols);
    return p;
}

static int count_rows(const char *s, int cols) {
    Cell p = {0, 0};
    for (; *s; ++s) step_cell(&p, *s, cols);
    return p.row + 1;
}

static void draw_wrapped(Rect area, const char *s, int scroll, int cols, int rows, uint32_t color) {
    Cell p = {0, 0};
    for (; *s && p.row < scroll + rows; ++s) {
        if (p.row >= scroll && *s != '\n') {
            char c = (unsigned char)*s >= 32u && (unsigned char)*s <= 126u ? *s : '.';
            fb_char(area.x + p.col * 8, area.y + (p.row - scroll) * 16, c, color);
        }
        step_cell(&p, *s, cols);
    }
}

static FileLayout file_layout(int x, int y, int w, int h) {
    FileLayout f;
    int split = max_i(116, min_i(256, w * 2 / 5));
    int content_h = max_i(0, h - 58);
    f.list = (Rect){ x + 8, y + 32, split - 12, content_h };
    f.preview = (Rect){ x + split + 2, y + 32, w - split - 10, content_h };
    f.previous = (Rect){ x + 8, y + 5, 28, 22 };
    f.next = (Rect){ x + 40, y + 5, 28, 22 };
    f.remove = (Rect){ x + w - 80, y + 5, 72, 22 };
    f.preview_up = (Rect){ f.preview.x + 5, f.preview.y + 22, 30, 20 };
    f.preview_down = (Rect){ f.preview.x + 39, f.preview.y + 22, 30, 20 };
    f.output = (Rect){ f.preview.x + 6, f.preview.y + 48,
                       max_i(0, f.preview.w - 12), max_i(0, f.preview.h - 54) };
    f.rows = max_i(0, (f.list.h - 24) / 20);
    f.cols = max_i(1, f.output.w / 8);
    f.lines = max_i(0, f.output.h / 16);
    return f;
}

static void clamp_files(int rows) {
    uint32_t count = ramfs_count();
    uint32_t last = rows > 0 && count > (uint32_t)rows ? count - (uint32_t)rows : 0;
    if (files_offset > last) files_offset = last;
    if (selected[0] && ramfs_get(selected) == NULL) {
        selected[0] = 0;
        pending_delete = false;
        preview_scroll = 0;
    }
}

static void draw_files(int x, int y, int w, int h) {
    if (w < 292 || h < 190) {
        fit_text(x + 6, y + 6, w - 12, "Window too small", MUTED);
        return;
    }
    FileLayout f = file_layout(x, y, w, h);
    clamp_files(f.rows);
    uint32_t count = ramfs_count();
    button(f.previous, "<", false, false);
    button(f.next, ">", false, false);
    button(f.remove, pending_delete ? "Confirm" : "Delete", pending_delete, selected[0] != 0);

    char buf[64], *p = number(buf, count);
    p = append(p, "/");
    p = number(p, RAMFS_MAX_FILES);
    p = append(p, " files | ");
    append(p, storage_label());
    fit_text(x + 76, y + 8, w - 160, buf, MUTED);
    border(f.list, EDGE);
    border(f.preview, EDGE);
    fit_text(f.list.x + 6, f.list.y + 3, f.list.w - 12, "Filename", MUTED);

    for (int i = 0; i < f.rows && files_offset + (uint32_t)i < count; ++i) {
        const char *name = ramfs_name_at(files_offset + (uint32_t)i);
        if (!name) continue;
        Rect row = { f.list.x + 2, f.list.y + 21 + i * 20, f.list.w - 4, 20 };
        bool active = same(name, selected);
        if (active) {
            fill(row, SELECTED);
            fb_rect(row.x, row.y, 3, row.h, ACCENT);
        }
        fit_text(row.x + 5, row.y + 2, row.w - 10, name, active ? ACCENT : TEXT);
    }

    const char *contents = selected[0] ? ramfs_get(selected) : NULL;
    if (contents) {
        fit_text(f.preview.x + 6, f.preview.y + 3, f.preview.w - 12, selected, ACCENT);
        button(f.preview_up, "^", false, false);
        button(f.preview_down, "v", false, false);
        p = number(buf, ramfs_size(selected));
        append(p, " B");
        fit_text(f.preview.x + 79, f.preview.y + 24, f.preview.w - 86, buf, MUTED);
        int max_scroll = max_i(0, count_rows(contents, f.cols) - f.lines);
        preview_scroll = min_i(max_scroll, max_i(0, preview_scroll));
        draw_wrapped(f.output, contents, preview_scroll, f.cols, f.lines, TEXT);
    } else {
        fit_text(f.preview.x + 6, f.preview.y + 3, f.preview.w - 12, "Preview", MUTED);
        fit_text(f.preview.x + 6, f.preview.y + 26, f.preview.w - 12, "Select a file.", MUTED);
    }

    const char *status = pending_delete ? "Click Confirm to remove the selected file." : files_status;
    fit_text(x + 8, y + h - 21, w - 16, status ? status : ramfs_storage_status(), pending_delete || files_error ? RED : MUTED);
}

static void file_select(uint32_t index) {
    const char *name = ramfs_name_at(index);
    if (name) {
        copy_bounded(selected, name, RAMFS_NAME_MAX);
        preview_scroll = 0;
    }
    pending_delete = false;
    files_error = false;
    files_status = NULL;
}

static void click_files(int x, int y, int w, int h, int mx, int my) {
    if (w < 292 || h < 190) return;
    FileLayout f = file_layout(x, y, w, h);
    clamp_files(f.rows);
    if (inside(f.remove, mx, my)) {
        if (!selected[0]) return;
        if (pending_delete) {
            if (ramfs_remove(selected)) {
                selected[0] = 0;
                preview_scroll = 0;
                files_status = ramfs_persistent() ? "File removed from disk." : "File removed from RAM (volatile).";
                files_error = false;
            } else {
                files_status = ramfs_error_string();
                files_error = true;
            }
            pending_delete = false;
        } else pending_delete = true;
        return;
    }
    pending_delete = false;
    files_error = false;
    files_status = NULL;
    uint32_t page = (uint32_t)max_i(1, f.rows - 1);
    if (inside(f.previous, mx, my)) {
        files_offset = files_offset > page ? files_offset - page : 0;
    } else if (inside(f.next, mx, my)) {
        files_offset += page;
        clamp_files(f.rows);
    } else if (inside(f.list, mx, my) && my >= f.list.y + 21) {
        uint32_t row = (uint32_t)(my - f.list.y - 21) / 20u;
        if (row < (uint32_t)f.rows) file_select(files_offset + row);
    } else if (inside(f.preview_up, mx, my)) {
        preview_scroll = max_i(0, preview_scroll - max_i(1, f.lines - 1));
    } else if (inside(f.preview_down, mx, my)) {
        preview_scroll += max_i(1, f.lines - 1);
    }
}

static NoteLayout note_layout(int x, int y, int w, int h) {
    NoteLayout n;
    n.save = (Rect){ x + 8, y + 5, 56, 22 };
    n.reload = (Rect){ x + 69, y + 5, 72, 22 };
    n.create = (Rect){ x + 146, y + 5, 48, 22 };
    n.up = (Rect){ x + w - 72, y + 5, 30, 22 };
    n.down = (Rect){ x + w - 38, y + 5, 30, 22 };
    n.editor = (Rect){ x + 12, y + 40, max_i(0, w - 24), max_i(0, h - 72) };
    n.rows = max_i(1, n.editor.h / 16);
    n.cols = max_i(1, n.editor.w / 8);
    return n;
}

static void reload_notes(void) {
    const char *s = ramfs_get("notes.txt");
    notes_had_file = s != NULL;
    notes_length = copy_bounded(notes, s, RAMFS_TEXT_MAX);
    copy_bounded(notes_original, notes, RAMFS_TEXT_MAX);
    notes_caret = notes_length;
    notes_dirty = false;
    note_scroll = 0;
    note_pending = NOTE_NONE;
}

static void keep_caret_visible(void) {
    Cell p = cell_at(notes, notes_caret, note_cols);
    if (p.row < note_scroll) note_scroll = p.row;
    if (p.row >= note_scroll + note_rows) note_scroll = p.row - note_rows + 1;
}

static void notes_action(enum NoteAction action) {
    notes_error = false;
    if (action == NOTE_SAVE) {
        const char *current = ramfs_get("notes.txt");
        bool changed = (current != NULL) != notes_had_file || (current && !same(current, notes_original));
        if (changed && note_pending != NOTE_SAVE) {
            note_pending = NOTE_SAVE;
            notes_status = "File changed elsewhere. Save again to replace it.";
            return;
        }
        if (!ramfs_write("notes.txt", notes)) {
            notes_status = ramfs_error_string();
            notes_error = true;
            note_pending = NOTE_NONE;
            return;
        }
        notes_had_file = true;
        copy_bounded(notes_original, notes, RAMFS_TEXT_MAX);
        notes_dirty = false;
        notes_status = ramfs_persistent() ? "Saved notes.txt to disk." : "Saved notes.txt to RAM (volatile).";
    } else {
        if (notes_dirty && note_pending != action) {
            note_pending = action;
            notes_status = action == NOTE_NEW ? "Click New again to discard unsaved edits." : "Click Reload again to discard unsaved edits.";
            return;
        }
        if (action == NOTE_RELOAD) {
            reload_notes();
            notes_status = notes_had_file ? "Reloaded notes.txt." : "No notes.txt yet.";
            keep_caret_visible();
        } else {
            notes[0] = 0;
            notes_length = notes_caret = 0;
            notes_dirty = notes_original[0] != 0;
            note_scroll = 0;
            notes_status = "Blank page. Save to replace notes.txt.";
        }
    }
    note_pending = NOTE_NONE;
}

static void draw_notes(int x, int y, int w, int h, bool focused) {
    if (w < 280 || h < 150) {
        fit_text(x + 6, y + 6, w - 12, "Window too small", MUTED);
        return;
    }
    NoteLayout n = note_layout(x, y, w, h);
    if (note_cols != n.cols || note_rows != n.rows) {
        note_cols = n.cols;
        note_rows = n.rows;
        keep_caret_visible();
    }
    note_scroll = min_i(max_i(0, count_rows(notes, n.cols) - n.rows), max_i(0, note_scroll));
    button(n.save, "Save", notes_dirty || note_pending == NOTE_SAVE, note_pending == NOTE_SAVE);
    button(n.reload, "Reload", note_pending == NOTE_RELOAD, note_pending == NOTE_RELOAD);
    button(n.create, "New", note_pending == NOTE_NEW, note_pending == NOTE_NEW);
    button(n.up, "^", false, false);
    button(n.down, "v", false, false);
    border((Rect){ x + 8, y + 33, w - 16, h - 65 }, EDGE);
    draw_wrapped(n.editor, notes, note_scroll, n.cols, n.rows, TEXT);
    if (focused) {
        Cell p = cell_at(notes, notes_caret, n.cols);
        if (p.row >= note_scroll && p.row < note_scroll + n.rows) {
            fb_rect(n.editor.x + p.col * 8, n.editor.y + (p.row - note_scroll) * 16, 2, 15, ACCENT);
        }
    }
    char info[64], *p = append(info, notes_dirty ? "* notes.txt  " : "notes.txt  ");
    p = number(p, notes_length);
    p = append(p, "/");
    p = number(p, RAMFS_TEXT_MAX);
    p = append(p, " B | ");
    append(p, storage_label());
    fit_text(x + 8, y + h - 32, w - 16, info, notes_dirty ? ACCENT : MUTED);
    fit_text(x + 8, y + h - 16, w - 16, notes_status ? notes_status : ramfs_storage_status(), note_pending != NOTE_NONE || notes_error ? RED : MUTED);
}

static void place_caret(Rect editor, int mx, int my, int cols) {
    int target_row = (my - editor.y) / 16 + note_scroll;
    int target_col = min_i(cols - 1, (mx - editor.x) / 8);
    Cell p = {0, 0};
    uint32_t best = 0;
    for (uint32_t i = 0; i <= notes_length; ++i) {
        if (p.row > target_row || (p.row == target_row && p.col > target_col)) break;
        best = i;
        if (i < notes_length) step_cell(&p, notes[i], cols);
    }
    notes_caret = best;
}

static void click_notes(int x, int y, int w, int h, int mx, int my) {
    if (w < 280 || h < 150) return;
    NoteLayout n = note_layout(x, y, w, h);
    note_cols = n.cols;
    note_rows = n.rows;
    if (inside(n.save, mx, my)) notes_action(NOTE_SAVE);
    else if (inside(n.reload, mx, my)) notes_action(NOTE_RELOAD);
    else if (inside(n.create, mx, my)) notes_action(NOTE_NEW);
    else {
        note_pending = NOTE_NONE;
        if (inside(n.up, mx, my)) note_scroll = max_i(0, note_scroll - max_i(1, n.rows - 1));
        else if (inside(n.down, mx, my))
            note_scroll = min_i(max_i(0, count_rows(notes, n.cols) - n.rows), note_scroll + max_i(1, n.rows - 1));
        else if (inside(n.editor, mx, my)) place_caret(n.editor, mx, my, n.cols);
        notes_status = NULL;
        notes_error = false;
    }
}

static void note_key(char key) {
    if (key == '\n' && notes_cr) {
        notes_cr = false;
        return;
    }
    notes_cr = key == '\r';
    if (key == 19) {
        notes_action(NOTE_SAVE);
        return;
    }
    if (key == 27) {
        note_pending = NOTE_NONE;
        notes_status = NULL;
        notes_error = false;
        return;
    }
    if (key == '\r') key = '\n';
    if (key == '\t') key = ' ';
    if (key == '\b' || key == 127) {
        if (!notes_caret) return;
        for (uint32_t i = notes_caret; i <= notes_length; ++i) notes[i - 1] = notes[i];
        --notes_caret;
        --notes_length;
    } else {
        if (key != '\n' && ((unsigned char)key < 32u || (unsigned char)key > 126u)) return;
        if (notes_length == RAMFS_TEXT_MAX) {
            notes_status = "File limit reached.";
            notes_error = true;
            return;
        }
        for (uint32_t i = notes_length + 1u; i > notes_caret; --i) notes[i] = notes[i - 1u];
        notes[notes_caret++] = key;
        ++notes_length;
    }
    notes_dirty = !same(notes, notes_original);
    notes_status = NULL;
    notes_error = false;
    note_pending = NOTE_NONE;
    keep_caret_visible();
}

static void progress(Rect bar, uint32_t used, uint32_t total) {
    fill(bar, PANEL);
    border(bar, EDGE);
    if (total && used <= total && bar.w > 2 && bar.h > 2) {
        int n = (int)(used * (uint32_t)(bar.w - 2) / total);
        if (n > 0) fb_rect(bar.x + 1, bar.y + 1, n, bar.h - 2, ACCENT);
    }
}

static void card(Rect box, const char *title) {
    fill(box, CHROME);
    border(box, EDGE);
    fb_rect(box.x + 1, box.y + 1, box.w - 2, 2, ACCENT);
    fit_text(box.x + 9, box.y + 8, box.w - 18, title, ACCENT);
}

static uint32_t content_bytes(void) {
    uint32_t count = ramfs_count(), bytes = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const char *name = ramfs_name_at(i);
        if (name) bytes += ramfs_size(name);
    }
    return bytes;
}

static void value_line(int x, int y, int w, const char *label, uint32_t n, const char *unit) {
    char buf[64], *p = append(buf, label);
    p = number(p, n);
    append(p, unit);
    fit_text(x, y, w, buf, TEXT);
}

static void monitor_columns(int x, int y, int w, int h, uint32_t total, uint32_t free) {
    uint32_t used = total >= free ? total - free : 0;
    uint32_t files = ramfs_count(), bytes = content_bytes();
    Rect mem = {x + 12, y + 86, (w - 34) / 2, 152};
    Rect fs = {mem.x + mem.w + 10, mem.y, w - 24 - mem.w - 10, mem.h};
    card(mem, "Physical memory");
    int left = mem.x + 9, width = mem.w - 18;
    value_line(left, mem.y + 31, width, "Managed  ", total, " KiB");
    value_line(left, mem.y + 50, width, "Used     ", used, " KiB");
    value_line(left, mem.y + 69, width, "Free     ", free, " KiB");
    progress((Rect){left, mem.y + 93, width, 15}, used, total);
    value_line(left, mem.y + 117, width, "Allocated  ", total ? used * 100u / total : 0, "%");

    card(fs, "Files and storage");
    left = fs.x + 9; width = fs.w - 18;
    char buf[64], *p = append(buf, "Files     ");
    p = number(p, files);
    p = append(p, " / ");
    number(p, RAMFS_MAX_FILES);
    fit_text(left, fs.y + 31, width, buf, TEXT);
    progress((Rect){left, fs.y + 53, width, 15}, files, RAMFS_MAX_FILES);
    value_line(left, fs.y + 77, width, "Content   ", bytes, " B");
    draw_wrapped((Rect){left, fs.y + 102, width, 42}, ramfs_storage_status(), 0, max_i(1, width / 8), 2,
                 ramfs_persistent() ? ACCENT : MUTED);

    if (h >= 276) {
        fit_text(x + 12, y + 251, w - 24, "Memory pool excludes reserved BIOS regions.", MUTED);
    }
    if (h >= 298) {
        fit_text(x + 12, y + 273, w - 24, "File bar shows occupied file slots, not disk capacity.", MUTED);
    }
}

static void draw_system(int x, int y, int w, int h) {
    if (w < 240 || h < 190) {
        fit_text(x + 6, y + 6, w - 12, "Window too small", MUTED);
        return;
    }
    int left = x + 12, span = w - 24;
    fit_text(left, y + 9, span, "HellOS 0.3", ACCENT);
    char buf[64], *p;
    uint32_t total = memory_total_kib(), free = memory_free_kib();
    if (w >= 500 && h >= 250) {
        fit_text(x + w - 148, y + 9, 136, "System Monitor", MUTED);
        int half = span / 2, right = left + half;
        p = append(buf, "CPU      ");
        append(p, cpu_vendor);
        fit_text(left, y + 34, half - 6, buf, TEXT);
        fit_text(left, y + 54, half - 6, "Mode     x86-32 / BIOS", MUTED);

        p = append(buf, "Display  ");
        p = number(p, (uint32_t)fb_width());
        p = append(p, " x ");
        number(p, (uint32_t)fb_height());
        fit_text(right, y + 34, half, buf, TEXT);
        value_line(right, y + 54, half, "Uptime   ", timer_ticks() / HELLOS_TICK_HZ, " s");
        fb_rect(left, y + 76, span, 1, EDGE);
        monitor_columns(x, y, w, h, total, free);
    } else {
        fit_text(left, y + 28, span, "x86-32 / BIOS", MUTED);
        p = append(buf, "Display   ");
        p = number(p, (uint32_t)fb_width());
        p = append(p, " x ");
        number(p, (uint32_t)fb_height());
        fit_text(left, y + 49, span, buf, TEXT);
        value_line(left, y + 67, span, "Uptime    ", timer_ticks() / HELLOS_TICK_HZ, " s");
        value_line(left, y + 85, span, "Managed   ", total, " KiB");
        value_line(left, y + 103, span, "Free      ", free, " KiB");
        progress((Rect){left, y + 123, span, 12}, total >= free ? total - free : 0, total);
        p = append(buf, "Files     ");
        p = number(p, ramfs_count());
        p = append(p, " / ");
        number(p, RAMFS_MAX_FILES);
        fit_text(left, y + 139, span, buf, TEXT);
        draw_wrapped((Rect){left, y + 159, span, h - 159}, ramfs_storage_status(), 0, max_i(1, span / 8),
                     (h - 159) / 16, ramfs_persistent() ? ACCENT : MUTED);
    }
}

static Rect settings_tab(int x, int y, bool wallpaper) {
    return (Rect){ x + (wallpaper ? 114 : 8), y + 6, wallpaper ? 104 : 102, 24 };
}

static Rect wallpaper_option(int x, int y, int w, unsigned index) {
    return (Rect){ x + 12, y + 60 + (int)index * 36, w - 24, 30 };
}

static void draw_settings(int x, int y, int w, int h) {
    if (w < 240 || h < 190) {
        fit_text(x + 6, y + 6, w - 12, "Window too small", MUTED);
        return;
    }
    button(settings_tab(x, y, false), "System", !settings_wallpaper, false);
    button(settings_tab(x, y, true), "Wallpaper", settings_wallpaper, false);
    fb_rect(x + 8, y + 35, w - 16, 1, EDGE);
    if (!settings_wallpaper) {
        draw_system(x, y + 40, w, h - 40);
        return;
    }
    static const char *const names[] = { "Autumn", "Galaxy", "Default gradient" };
    fit_text(x + 12, y + 42, w - 24, "Desktop background", ACCENT);
    for (unsigned i = 0; i < 3; ++i)
        button(wallpaper_option(x, y, w, i), names[i], (WallpaperTheme)i == wallpaper_current(), false);
    if (h >= 190)
        fit_text(x + 12, y + 171, w - 24,
                 wallpaper_status ? wallpaper_status : "Choose a wallpaper to apply it.",
                 wallpaper_error ? RED : MUTED);
}

static void click_settings(int x, int y, int w, int h, int mx, int my) {
    if (w < 240 || h < 190) return;
    if (inside(settings_tab(x, y, false), mx, my)) settings_wallpaper = false;
    else if (inside(settings_tab(x, y, true), mx, my)) settings_wallpaper = true;
    else if (settings_wallpaper) {
        for (unsigned i = 0; i < 3; ++i) {
            if (!inside(wallpaper_option(x, y, w, i), mx, my)) continue;
            if (!wallpaper_select((WallpaperTheme)i)) {
                wallpaper_status = "Wallpaper could not be loaded.";
                wallpaper_error = true;
            } else {
                bool saved = wallpaper_save_selection();
                wallpaper_status = saved ? "Wallpaper applied and saved." : "Applied for this session.";
                wallpaper_error = false;
            }
            break;
        }
    }
}

const char *apps_title(DesktopApp app) {
    switch (app) {
        case APP_TERMINAL: return "Terminal";
        case APP_FILES: return "Files";
        case APP_SYSTEM: return "Settings";
        case APP_NOTES: return "Notes";
        default: return "";
    }
}

void apps_init(void) {
    files_offset = 0;
    selected[0] = 0;
    preview_scroll = 0;
    pending_delete = false;
    files_error = false;
    files_status = NULL;
    notes_error = false;
    settings_wallpaper = false;
    wallpaper_status = NULL;
    wallpaper_error = false;
    read_cpu_vendor();
    note_cols = 40;
    note_rows = 10;
    notes_cr = false;
    reload_notes();
    keep_caret_visible();
    notes_status = NULL;
    last_second = timer_ticks() / HELLOS_TICK_HZ;
    dirty = true;
}

void apps_draw(DesktopApp app, int x, int y, int w, int h, bool focused) {
    if (w <= 0 || h <= 0) return;
    fill((Rect){x, y, w, h}, PANEL);
    switch (app) {
        case APP_TERMINAL: console_render(x, y, w, h); break;
        case APP_FILES: draw_files(x, y, w, h); break;
        case APP_SYSTEM: draw_settings(x, y, w, h); break;
        case APP_NOTES: draw_notes(x, y, w, h, focused); break;
        default: break;
    }
}

void apps_click(DesktopApp app, int x, int y, int w, int h, int mx, int my, uint8_t buttons) {
    if (!(buttons & 1u) || !inside((Rect){x, y, w, h}, mx, my)) return;
    if (app == APP_FILES) click_files(x, y, w, h, mx, my);
    else if (app == APP_NOTES) click_notes(x, y, w, h, mx, my);
    else if (app == APP_SYSTEM) click_settings(x, y, w, h, mx, my);
    dirty = true;
}

void apps_key(DesktopApp app, char key) {
    if (app == APP_TERMINAL) shell_feed(key);
    else if (app == APP_NOTES) note_key(key);
    else if (app == APP_FILES && key == 27) pending_delete = false;
    dirty = true;
}

bool apps_take_dirty(void) {
    uint32_t now = timer_ticks() / HELLOS_TICK_HZ;
    bool terminal_dirty = console_take_dirty();
    bool result = dirty || terminal_dirty || now != last_second;
    last_second = now;
    dirty = false;
    return result;
}