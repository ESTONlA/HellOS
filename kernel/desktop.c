#include "hellos/desktop.h"
#include "hellos/framebuffer.h"
#include "hellos/apps.h"
#include "hellos/console.h"
#include "hellos/devices.h"

#define TOP 28
#define TASKBAR 32
#define TITLE 26
#define FOOT 10
#define EDGE 3

#define C_BG 0x23282Au
#define C_GRID 0x272D2Fu
#define C_PANEL 0x333A3Cu
#define C_LIGHT 0x697474u
#define C_EDGE 0x424B4Du
#define C_DARK 0x121617u
#define C_CONTENT 0x171C1Du
#define C_TEXT 0xD6DBD6u
#define C_MUTED 0x96A5A3u
#define C_AMBER 0xD4A55Cu
#define C_ACTIVE 0x705B3Du
#define C_HOVER 0x505B5Cu

typedef struct {
    int x, y, w, h;
} Rect;

typedef struct {
    Rect normal;
    bool open;
    bool minimized;
    bool maximized;
} Window;

enum { CONTROL_MIN, CONTROL_MAX, CONTROL_CLOSE };
enum { DRAG_NONE, DRAG_MOVE, DRAG_RESIZE };
enum { RESIZE_L = 1, RESIZE_R = 2, RESIZE_B = 4 };
enum { POWER_NONE, POWER_RESTART, POWER_HALT };

static Window windows[APP_COUNT];
static int order[APP_COUNT];
static int screen_w, screen_h;
static int mouse_x, mouse_y;
static uint8_t mouse_buttons;
static int focused;
static bool menu_open, dirty, initialized, rendered;
static int power_action;
static int grab_app, grab_mode, grab_edges, grab_x, grab_y;
static Rect grab_rect;
static int last_title_app, last_title_x, last_title_y;
static uint32_t last_title_tick, last_draw, last_second;

static int lesser(int a, int b) {
    return a < b ? a : b;
}

static int greater(int a, int b) {
    return a > b ? a : b;
}

static int clamp(int n, int lo, int hi) {
    return lesser(greater(n, lo), hi);
}

static bool inside(Rect r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static bool hover(Rect r) {
    return inside(r, mouse_x, mouse_y);
}

static Rect work_area(void) {
    return (Rect){0, TOP, screen_w, screen_h - TOP - TASKBAR};
}

static int min_width(int app) {
    return lesser(screen_w, app == APP_TERMINAL ? 646 : 312);
}

static int min_height(int app) {
    (void)app;
    return lesser(work_area().h, 276);
}

static Rect fit(Rect r, int app) {
    Rect area = work_area();
    r.w = clamp(r.w, min_width(app), area.w);
    r.h = clamp(r.h, min_height(app), area.h);
    r.x = clamp(r.x, area.x, area.x + area.w - r.w);
    r.y = clamp(r.y, area.y, area.y + area.h - r.h);
    return r;
}

static Rect window_rect(int app) {
    return windows[app].maximized ? work_area() : windows[app].normal;
}

static Rect body_rect(Rect r) {
    return (Rect){r.x + EDGE, r.y + TITLE, r.w - EDGE * 2, r.h - TITLE - FOOT};
}

static Rect title_button(Rect r, int which) {
    return (Rect){r.x + r.w - 27 - 24 * (CONTROL_CLOSE - which), r.y + 3, 22, 20};
}

static bool visible_window(int app) {
    return app >= 0 && app < APP_COUNT && windows[app].open && !windows[app].minimized;
}

static void end_grab(void) {
    grab_app = -1;
    grab_mode = DRAG_NONE;
    grab_edges = 0;
}

static int top_window(void) {
    for (int i = APP_COUNT - 1; i >= 0; --i) {
        if (visible_window(order[i])) {
            return order[i];
        }
    }
    return -1;
}

static void focus_window(int app) {
    if (app < 0 || app >= APP_COUNT) {
        return;
    }
    windows[app].open = true;
    windows[app].minimized = false;
    int i = 0;
    while (i < APP_COUNT - 1 && order[i] != app) {
        ++i;
    }
    for (; i < APP_COUNT - 1; ++i) {
        order[i] = order[i + 1];
    }
    order[APP_COUNT - 1] = app;
    focused = app;
    dirty = true;
}

static void minimize_window(int app) {
    windows[app].minimized = true;
    if (focused == app) {
        focused = top_window();
    }
    end_grab();
    dirty = true;
}

static void close_window(int app) {
    windows[app].open = false;
    windows[app].minimized = false;
    windows[app].maximized = false;
    if (focused == app) {
        focused = top_window();
    }
    end_grab();
    dirty = true;
}

static void maximize_window(int app) {
    windows[app].maximized = !windows[app].maximized;
    end_grab();
    dirty = true;
}

static Rect shortcut_rect(int app) {
    return (Rect){12, 42 + app * 72, 108, 64};
}

static Rect start_rect(void) {
    return (Rect){4, screen_h - TASKBAR + 4, 108, 24};
}

static Rect task_rect(int app) {
    int width = lesser(144, (screen_w - 120 - 122 - 12) / APP_COUNT);
    int slot = 0;
    for (int i = 0; i < app; ++i) {
        if (windows[i].open) {
            ++slot;
        }
    }
    return (Rect){120 + slot * (width + 4), screen_h - TASKBAR + 4, width, 24};
}

static Rect menu_rect(void) {
    return (Rect){4, screen_h - TASKBAR - 216, 226, 216};
}

static Rect menu_item(int index) {
    Rect r = menu_rect();
    int y = r.y + 28 + index * 29;
    if (index >= APP_COUNT) {
        y += 6;
    }
    return (Rect){r.x + 5, y, r.w - 10, 28};
}

static Rect power_rect(void) {
    return (Rect){(screen_w - 374) / 2, (screen_h - 152) / 2, 374, 152};
}

static Rect power_button(bool accept) {
    Rect r = power_rect();
    return (Rect){r.x + (accept ? 192 : 36), r.y + 110, 146, 28};
}

static int text_width(const char *text) {
    int n = 0;
    while (*text++) {
        n += 8;
    }
    return n;
}

static void text_center(Rect r, const char *s, uint32_t color) {
    fb_text(r.x + (r.w - text_width(s)) / 2, r.y + (r.h - 16) / 2, s, color);
}

static void bevel(Rect r, uint32_t face, bool raised) {
    fb_rect(r.x, r.y, r.w, r.h, face);
    uint32_t top = raised ? C_LIGHT : C_DARK;
    uint32_t bottom = raised ? C_DARK : C_LIGHT;
    fb_line(r.x, r.y, r.x + r.w - 1, r.y, top);
    fb_line(r.x, r.y, r.x, r.y + r.h - 1, top);
    fb_line(r.x + 1, r.y + r.h - 1, r.x + r.w - 1, r.y + r.h - 1, bottom);
    fb_line(r.x + r.w - 1, r.y + 1, r.x + r.w - 1, r.y + r.h - 1, bottom);
}

static void icon_block(int x, int y, int scale, int u, int v, int w, int h, uint32_t color) {
    fb_rect(x + u * scale, y + v * scale, w * scale, h * scale, color);
}

static void app_icon(int app, int x, int y, int scale) {
    switch (app) {
        case APP_TERMINAL:
            icon_block(x, y, scale, 0, 1, 16, 12, C_DARK);
            icon_block(x, y, scale, 1, 1, 14, 11, C_MUTED);
            icon_block(x, y, scale, 2, 2, 12, 9, C_CONTENT);
            icon_block(x, y, scale, 4, 4, 1, 1, C_AMBER);
            icon_block(x, y, scale, 5, 5, 1, 1, C_AMBER);
            icon_block(x, y, scale, 4, 6, 1, 1, C_AMBER);
            icon_block(x, y, scale, 7, 7, 4, 1, C_AMBER);
            icon_block(x, y, scale, 6, 12, 4, 2, C_MUTED);
            icon_block(x, y, scale, 3, 14, 10, 1, C_LIGHT);
            break;
        case APP_FILES:
            icon_block(x, y, scale, 1, 2, 7, 4, 0x9E7C4Eu);
            icon_block(x, y, scale, 0, 5, 16, 11, C_DARK);
            icon_block(x, y, scale, 1, 5, 14, 9, C_AMBER);
            icon_block(x, y, scale, 2, 8, 12, 6, 0xAE8953u);
            icon_block(x, y, scale, 2, 6, 12, 1, 0xE0BE80u);
            break;
        case APP_SYSTEM:
            icon_block(x, y, scale, 2, 2, 12, 12, C_DARK);
            icon_block(x, y, scale, 3, 3, 10, 10, C_MUTED);
            icon_block(x, y, scale, 5, 5, 6, 6, C_PANEL);
            for (int i = 0; i < 4; ++i) {
                icon_block(x, y, scale, 3 + i * 3, 0, 1, 3, C_MUTED);
                icon_block(x, y, scale, 3 + i * 3, 13, 1, 3, C_MUTED);
                icon_block(x, y, scale, 0, 3 + i * 3, 3, 1, C_MUTED);
                icon_block(x, y, scale, 13, 3 + i * 3, 3, 1, C_MUTED);
            }
            icon_block(x, y, scale, 6, 6, 2, 2, C_AMBER);
            break;
        case APP_NOTES:
            icon_block(x, y, scale, 2, 1, 13, 15, C_DARK);
            icon_block(x, y, scale, 1, 0, 13, 15, 0xC9C6AEu);
            icon_block(x, y, scale, 11, 0, 3, 3, C_MUTED);
            icon_block(x, y, scale, 4, 3, 1, 11, 0xB68C66u);
            for (int i = 0; i < 4; ++i) {
                icon_block(x, y, scale, 6, 4 + i * 3, 6, 1, C_LIGHT);
            }
            break;
        default:
            break;
    }
}

static void logo(int x, int y, int scale, uint32_t color) {
    icon_block(x, y, scale, 1, 1, 3, 14, color);
    icon_block(x, y, scale, 12, 1, 3, 14, color);
    icon_block(x, y, scale, 4, 6, 8, 3, color);
    icon_block(x, y, scale, 0, 0, 6, 1, color);
    icon_block(x, y, scale, 10, 15, 6, 1, color);
}

static void decimal(char *dst, int value) {
    char tmp[10];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n) {
        *dst++ = tmp[--n];
    }
    *dst = 0;
}

static void two_digits(char *dst, uint32_t value) {
    dst[0] = (char)('0' + (value / 10u) % 10u);
    dst[1] = (char)('0' + value % 10u);
}

static void draw_workspace(void) {
    fb_reset_clip();
    fb_clear(C_BG);
    for (int x = 136; x < screen_w; x += 32) {
        fb_line(x, TOP, x, screen_h - TASKBAR - 1, C_GRID);
    }
    for (int y = TOP + 31; y < screen_h - TASKBAR; y += 32) {
        fb_line(128, y, screen_w - 1, y, C_GRID);
    }
    fb_rect(0, 0, screen_w, TOP, C_CONTENT);
    fb_line(0, TOP - 1, screen_w - 1, TOP - 1, C_EDGE);
    logo(10, 6, 1, C_AMBER);
    fb_text(34, 6, "HellOS  /  Workstation", C_TEXT);
    char width[10], height[10];
    decimal(width, screen_w);
    decimal(height, screen_h);
    int x = screen_w - 20 - text_width(height) - text_width(width) - 24;
    fb_text(x, 6, width, C_MUTED);
    x += text_width(width);
    fb_text(x, 6, " x ", C_MUTED);
    fb_text(x + 24, 6, height, C_MUTED);

    fb_rect(8, TOP + 10, 116, work_area().h - 20, 0x202527u);
    fb_line(124, TOP + 10, 124, screen_h - TASKBAR - 11, C_EDGE);
    for (int app = 0; app < APP_COUNT; ++app) {
        Rect r = shortcut_rect(app);
        if (!menu_open && !power_action && hover(r)) {
            fb_rect(r.x, r.y, r.w, r.h, C_PANEL);
            fb_outline(r.x, r.y, r.w, r.h, C_EDGE);
        }
        app_icon(app, r.x + (r.w - 32) / 2, r.y + 4, 2);
        text_center((Rect){r.x, r.y + 40, r.w, 20}, apps_title((DesktopApp)app), C_TEXT);
    }

    int wx = screen_w - 168;
    int wy = screen_h - TASKBAR - 88;
    logo(wx + 96, wy - 4, 3, C_EDGE);
    fb_text(wx, wy + 49, "HellOS   0.2", C_MUTED);
    fb_text(wx, wy + 65, "Workstation 01", C_LIGHT);
}

static void draw_control(Rect r, int control, bool maximized) {
    uint32_t face = (!menu_open && !power_action && hover(r)) ? C_HOVER : C_PANEL;
    bevel(r, face, true);
    int x = r.x + r.w / 2;
    int y = r.y + r.h / 2;
    uint32_t color = control == CONTROL_CLOSE && hover(r) ? C_AMBER : C_TEXT;
    if (control == CONTROL_MIN) {
        fb_line(x - 5, y + 4, x + 5, y + 4, color);
        fb_line(x - 5, y + 5, x + 5, y + 5, color);
    } else if (control == CONTROL_MAX) {
        if (maximized) {
            fb_outline(x - 3, y - 6, 9, 8, color);
            fb_rect(x - 6, y - 3, 9, 8, face);
            fb_outline(x - 6, y - 3, 9, 8, color);
        } else {
            fb_outline(x - 5, y - 5, 11, 10, color);
            fb_line(x - 5, y - 4, x + 5, y - 4, color);
        }
    } else {
        fb_line(x - 5, y - 5, x + 5, y + 5, color);
        fb_line(x + 5, y - 5, x - 5, y + 5, color);
    }
}

static void draw_window(int app) {
    Rect r = window_rect(app), body = body_rect(r), area = work_area();
    bool active = focused == app && !power_action && !menu_open;
    fb_clip(area.x, area.y, area.w, area.h);
    if (!windows[app].maximized) {
        fb_rect(r.x + 4, r.y + 4, r.w, r.h, 0x181C1Eu);
    }
    bevel(r, C_PANEL, true);
    fb_rect(r.x + 2, r.y + 2, r.w - 4, TITLE - 3, active ? C_ACTIVE : C_EDGE);
    if (active) {
        fb_rect(r.x + 2, r.y + 2, 2, TITLE - 3, C_AMBER);
    }
    app_icon(app, r.x + 8, r.y + 5, 1);
    fb_text(r.x + 30, r.y + 5, apps_title((DesktopApp)app), C_TEXT);
    draw_control(title_button(r, CONTROL_MIN), CONTROL_MIN, false);
    draw_control(title_button(r, CONTROL_MAX), CONTROL_MAX, windows[app].maximized);
    draw_control(title_button(r, CONTROL_CLOSE), CONTROL_CLOSE, false);
    fb_rect(body.x, body.y, body.w, body.h, C_CONTENT);
    fb_clip(body.x, body.y, body.w, body.h);
    apps_draw((DesktopApp)app, body.x, body.y, body.w, body.h, focused == app);
    fb_clip(area.x, area.y, area.w, area.h);
    fb_line(r.x + 2, body.y - 1, r.x + r.w - 3, body.y - 1, C_DARK);
    fb_line(r.x + 2, r.y + r.h - FOOT, r.x + r.w - 3, r.y + r.h - FOOT, C_EDGE);
    if (!windows[app].maximized) {
        for (int k = 3; k <= 9; k += 3) {
            fb_line(r.x + r.w - k - 1, r.y + r.h - 2,
                    r.x + r.w - 2, r.y + r.h - k - 1, C_MUTED);
        }
    }
    fb_reset_clip();
}

static void draw_taskbar(uint32_t seconds) {
    Rect bar = {0, screen_h - TASKBAR, screen_w, TASKBAR};
    bevel(bar, C_PANEL, true);
    Rect start = start_rect();
    bevel(start, menu_open ? C_ACTIVE : hover(start) ? C_HOVER : C_PANEL, !menu_open);
    logo(start.x + 7, start.y + 4, 1, C_AMBER);
    fb_text(start.x + 32, start.y + 4, "Menu", C_TEXT);
    fb_line(116, bar.y + 4, 116, bar.y + bar.h - 5, C_DARK);

    for (int app = 0; app < APP_COUNT; ++app) {
        if (!windows[app].open) {
            continue;
        }
        Rect r = task_rect(app);
        bool active = focused == app && visible_window(app);
        uint32_t face = active ? C_ACTIVE : hover(r) ? C_HOVER : C_PANEL;
        bevel(r, face, !active);
        fb_clip(r.x + 2, r.y + 1, r.w - 4, r.h - 2);
        app_icon(app, r.x + 5, r.y + 4, 1);
        fb_text(r.x + 26, r.y + 4, apps_title((DesktopApp)app),
                windows[app].minimized ? C_MUTED : C_TEXT);
        fb_reset_clip();
    }

    char uptime[] = "UP 00:00:00";
    two_digits(uptime + 3, seconds / 3600u);
    two_digits(uptime + 6, seconds / 60u % 60u);
    two_digits(uptime + 9, seconds % 60u);
    Rect clock = {screen_w - 116, bar.y + 4, 110, 24};
    bevel(clock, C_CONTENT, false);
    text_center(clock, uptime, C_MUTED);
}

static void draw_menu(void) {
    Rect r = menu_rect();
    fb_rect(r.x + 3, r.y + 3, r.w, r.h, C_DARK);
    bevel(r, C_PANEL, true);
    fb_rect(r.x + 3, r.y + 3, r.w - 6, 22, C_ACTIVE);
    fb_text(r.x + 12, r.y + 6, "HellOS", C_TEXT);
    for (int i = 0; i < APP_COUNT + 2; ++i) {
        Rect item = menu_item(i);
        if (hover(item)) {
            fb_rect(item.x, item.y, item.w, item.h, C_HOVER);
        }
        if (i < APP_COUNT) {
            app_icon(i, item.x + 5, item.y + 6, 1);
            fb_text(item.x + 32, item.y + 6, apps_title((DesktopApp)i), C_TEXT);
        } else {
            fb_text(item.x + 32, item.y + 6, i == APP_COUNT ? "Restart..." : "Halt machine...", C_TEXT);
            fb_outline(item.x + 8, item.y + 7, 10, 10, C_MUTED);
            if (i == APP_COUNT) {
                fb_line(item.x + 13, item.y + 4, item.x + 13, item.y + 10, C_AMBER);
            }
        }
        if (i == APP_COUNT - 1) {
            fb_line(r.x + 6, item.y + item.h + 3, r.x + r.w - 7, item.y + item.h + 3, C_DARK);
        }
    }
}

static void draw_power(void) {
    Rect r = power_rect();
    fb_rect(r.x + 5, r.y + 5, r.w, r.h, C_DARK);
    bevel(r, C_PANEL, true);
    fb_rect(r.x + 3, r.y + 3, r.w - 6, 24, C_ACTIVE);
    fb_text(r.x + 12, r.y + 7, power_action == POWER_RESTART ? "Restart HellOS" : "Halt HellOS", C_TEXT);
    fb_text(r.x + 16, r.y + 41, "Unsaved RAM drive contents will be lost.", C_TEXT);
    fb_text(r.x + 16, r.y + 63, "Continue?", C_MUTED);
    Rect no = power_button(false), yes = power_button(true);
    bevel(no, hover(no) ? C_HOVER : C_PANEL, true);
    bevel(yes, hover(yes) ? C_HOVER : C_ACTIVE, true);
    text_center(no, "Cancel", C_TEXT);
    text_center(yes, power_action == POWER_RESTART ? "Restart" : "Halt", C_TEXT);
}

static void draw_cursor(void) {
    static const char *const mask[] = {
        "#          ",
        "##         ",
        "#*#        ",
        "#**#       ",
        "#***#      ",
        "#****#     ",
        "#*****#    ",
        "#******#   ",
        "#*******#  ",
        "#********# ",
        "#*********#",
        "#*****#####",
        "#**#**#    ",
        "#*# #**#   ",
        "##  #**#   ",
        "#    ##    "
    };
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 11; ++x) {
            char pixel = mask[y][x];
            if (pixel != ' ') {
                fb_pixel(mouse_x + x, mouse_y + y, pixel == '#' ? C_DARK : 0xEEECE1u);
            }
        }
    }
}

static void render_scene(uint32_t seconds) {
    draw_workspace();
    for (int i = 0; i < APP_COUNT; ++i) {
        if (visible_window(order[i])) {
            draw_window(order[i]);
        }
    }
    draw_taskbar(seconds);
    if (menu_open) {
        draw_menu();
    }
    if (power_action) {
        draw_power();
    }
    draw_cursor();
    fb_present();
}

static void confirm_power(void) {
    if (power_action == POWER_RESTART) {
        devices_reboot();
    }
    fb_reset_clip();
    fb_clear(C_BG);
    fb_text(screen_w / 2 - 60, screen_h / 2 - 20, "HellOS halted.", C_AMBER);
    fb_text(screen_w / 2 - 148, screen_h / 2 + 5, "You may power off the virtual machine.", C_TEXT);
    fb_present();
    console_write("\nHellOS halted.\n");
    __asm__ volatile ("cli" ::: "memory");
    for (;;) {
        __asm__ volatile ("hlt" ::: "memory");
    }
}

static int resize_edges(Rect r) {
    if (mouse_y < r.y + TITLE) {
        return 0;
    }
    int edges = 0;
    if (mouse_x < r.x + 5) {
        edges |= RESIZE_L;
    } else if (mouse_x >= r.x + r.w - 5) {
        edges |= RESIZE_R;
    }
    if (mouse_y >= r.y + r.h - FOOT) {
        edges |= RESIZE_B;
        if (mouse_x >= r.x + r.w - 15) {
            edges |= RESIZE_R;
        }
    }
    return edges;
}

static void begin_grab(int app, int mode, int edges) {
    grab_app = app;
    grab_mode = mode;
    grab_edges = edges;
    grab_x = mouse_x;
    grab_y = mouse_y;
    grab_rect = windows[app].normal;
}

static void update_grab(void) {
    if (!visible_window(grab_app) || grab_mode == DRAG_NONE) {
        end_grab();
        return;
    }
    Rect r = grab_rect;
    int dx = mouse_x - grab_x;
    int dy = mouse_y - grab_y;
    if (grab_mode == DRAG_MOVE) {
        r.x += dx;
        r.y += dy;
    } else {
        if (grab_edges & RESIZE_L) {
            int right = r.x + r.w;
            r.x = clamp(r.x + dx, 0, right - min_width(grab_app));
            r.w = right - r.x;
        }
        if (grab_edges & RESIZE_R) {
            r.w = clamp(r.w + dx, min_width(grab_app), screen_w - r.x);
        }
        if (grab_edges & RESIZE_B) {
            r.h = clamp(r.h + dy, min_height(grab_app), screen_h - TASKBAR - r.y);
        }
    }
    windows[grab_app].normal = fit(r, grab_app);
    dirty = true;
}

static void on_left_press(void) {
    dirty = true;
    if (power_action) {
        if (hover(power_button(false))) {
            power_action = POWER_NONE;
        } else if (hover(power_button(true))) {
            confirm_power();
        }
        return;
    }
    if (hover(start_rect())) {
        menu_open = !menu_open;
        end_grab();
        return;
    }
    if (menu_open) {
        for (int i = 0; i < APP_COUNT + 2; ++i) {
            if (hover(menu_item(i))) {
                menu_open = false;
                if (i < APP_COUNT) {
                    focus_window(i);
                } else {
                    power_action = i == APP_COUNT ? POWER_RESTART : POWER_HALT;
                }
                return;
            }
        }
        if (!hover(menu_rect())) {
            menu_open = false;
        }
        return;
    }

    for (int app = 0; app < APP_COUNT; ++app) {
        if (windows[app].open && hover(task_rect(app))) {
            if (visible_window(app) && focused == app) {
                minimize_window(app);
            } else {
                focus_window(app);
            }
            return;
        }
    }

    for (int i = APP_COUNT - 1; i >= 0; --i) {
        int app = order[i];
        if (!visible_window(app) || !hover(window_rect(app))) {
            continue;
        }
        Rect r = window_rect(app);
        focus_window(app);
        if (hover(title_button(r, CONTROL_CLOSE))) {
            close_window(app);
            return;
        }
        if (hover(title_button(r, CONTROL_MAX))) {
            maximize_window(app);
            return;
        }
        if (hover(title_button(r, CONTROL_MIN))) {
            minimize_window(app);
            return;
        }
        if (mouse_y < r.y + TITLE) {
            uint32_t now = timer_ticks();
            bool near = mouse_x >= last_title_x - 4 && mouse_x <= last_title_x + 4 &&
                        mouse_y >= last_title_y - 4 && mouse_y <= last_title_y + 4;
            if (last_title_app == app && near && now - last_title_tick <= HELLOS_TICK_HZ / 2) {
                last_title_app = -1;
                maximize_window(app);
                return;
            }
            last_title_app = app;
            last_title_tick = now;
            last_title_x = mouse_x;
            last_title_y = mouse_y;
            if (!windows[app].maximized) {
                begin_grab(app, DRAG_MOVE, 0);
            }
            return;
        }
        int edges = windows[app].maximized ? 0 : resize_edges(r);
        if (edges) {
            begin_grab(app, DRAG_RESIZE, edges);
            return;
        }
        Rect body = body_rect(r);
        if (hover(body)) {
            apps_click((DesktopApp)app, body.x, body.y, body.w, body.h, mouse_x, mouse_y, mouse_buttons);
        }
        return;
    }
    for (int app = 0; app < APP_COUNT; ++app) {
        if (hover(shortcut_rect(app))) {
            focus_window(app);
            return;
        }
    }
    focused = -1;
}

bool desktop_init(void) {
    screen_w = fb_width();
    screen_h = fb_height();
    if (!fb_available() || screen_w < 640 || screen_h < 480) {
        return false;
    }

    Rect defaults[APP_COUNT] = {
        {132, 62, lesser(760, screen_w - 148), lesser(490, screen_h - 124)},
        {180, 95, 520, 358},
        {248, 128, 420, 320},
        {202, 88, 600, 380}
    };
    for (int i = 0; i < APP_COUNT; ++i) {
        windows[i] = (Window){fit(defaults[i], i), false, false, false};
        order[i] = i;
    }
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;
    mouse_buttons = 0;
    focused = -1;
    last_title_app = -1;
    end_grab();
    power_action = POWER_NONE;
    menu_open = false;
    initialized = true;
    rendered = false;
    dirty = true;
    apps_init();
    focus_window(APP_TERMINAL);
    return true;
}

void desktop_key(char key) {
    if (!initialized) {
        return;
    }
    if (power_action) {
        if (key == 27) {
            power_action = POWER_NONE;
            dirty = true;
        } else if (key == '\n' || key == '\r') {
            confirm_power();
        }
        return;
    }
    if (menu_open) {
        if (key == 27) {
            menu_open = false;
            dirty = true;
        }
        return;
    }
    if (visible_window(focused)) {
        apps_key((DesktopApp)focused, key);
        dirty = true;
    }
}

void desktop_mouse(int dx, int dy, uint8_t buttons) {
    if (!initialized) {
        return;
    }
    int x = clamp(mouse_x + clamp(dx, -screen_w, screen_w), 0, screen_w - 1);
    int y = clamp(mouse_y + clamp(dy, -screen_h, screen_h), 0, screen_h - 1);
    bool moved = x != mouse_x || y != mouse_y;
    bool was_left = (mouse_buttons & HELLOS_MOUSE_LEFT) != 0;
    bool left = (buttons & HELLOS_MOUSE_LEFT) != 0;
    mouse_x = x;
    mouse_y = y;
    mouse_buttons = buttons;
    if (moved) {
        dirty = true;
        if (was_left && grab_mode != DRAG_NONE) {
            update_grab();
        }
    }
    if (left && !was_left) {
        on_left_press();
    } else if (!left && was_left) {
        end_grab();
    }
}

bool desktop_render_if_dirty(void) {
    if (!initialized) {
        return false;
    }
    if (console_take_dirty() && visible_window(APP_TERMINAL)) {
        dirty = true;
    }
    if (apps_take_dirty()) {
        dirty = true;
    }
    uint32_t now = timer_ticks();
    uint32_t seconds = now / HELLOS_TICK_HZ;
    if (!rendered || seconds != last_second) {
        dirty = true;
    }
    if (!dirty || (rendered && now - last_draw < 4u)) {
        return false;
    }

    render_scene(seconds);
    last_draw = now;
    last_second = seconds;
    rendered = true;
    dirty = false;
    return true;
}
