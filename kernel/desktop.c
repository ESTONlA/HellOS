#include "hellos/ata.h"
#include "hellos/memory.h"
#include "hellos/ramfs.h"
#include "hellos/shell.h"
#include "hellos/wallpaper.h"
#include "hellos/rtc.h"
#include "hellos/desktop.h"
#include "hellos/framebuffer.h"
#include "hellos/apps.h"
#include "hellos/console.h"
#include "hellos/devices.h"

#define TOP 20
#define TASKBAR 48
#define TITLE 34
#define FOOT 5
#define EDGE 3

#define C_BG 0x23282Au
#define C_GRID 0x272D2Fu
#define C_PANEL 0x192939u
#define C_LIGHT 0x697474u
#define C_EDGE 0x424B4Du
#define C_DARK 0x121617u
#define C_CONTENT 0x171C1Du
#define C_TEXT 0xE8F4FFu
#define C_MUTED 0x96A5A3u
#define C_AMBER 0xFF935Fu
#define C_ACTIVE 0x20506Bu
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
static bool cursor_dirty, welcome=true;
static int terminal_menu=-1;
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
    return lesser(screen_w, app == APP_TERMINAL ? 390 : 312);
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
    return (Rect){r.x + r.w - 15 - 13 * (CONTROL_CLOSE - which), r.y, 13, 18};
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

static Rect start_rect(void) {
    return (Rect){0, 0, 24, TOP};
}

enum { ITEMS = 11, SIDE = 5 };
static const char *const labels[] = {
    "Terminal","Files","System","Notes","Memory","Storage",
    "Uptime","Directory","Help","About","Selftest"
};
static const char *const commands[] = {
    "mem","storage","uptime","ls","help","about","selftest"
};
static const char *const sidebar[] = {"All apps","Programs","Tools","Restart","Halt"};
static int category;

static int dock_step(void) { return clamp(screen_w/31,34,46); }

static Rect task_rect(int index) {
    int step=dock_step();
    return (Rect){(screen_w-ITEMS*step)/2+index*step,screen_h-42,step,36};
}

static Rect menu_rect(void) {
    return (Rect){12,TOP,greater(440,screen_w*39/100),screen_h*44/100};
}

static Rect menu_item(int index) {
    Rect r=menu_rect();
    if (index >= ITEMS)
        return (Rect){r.x+r.w-79,r.y+32+(index-ITEMS)*30,76,28};
    if ((category==1 && index>=APP_COUNT) || (category==2 && index<APP_COUNT))
        return (Rect){0,0,0,0};
    int pos=index-(category==2?APP_COUNT:0);
    int w=(r.w-88)/6;
    return (Rect){r.x+5+pos%6*w,r.y+24+pos/6*68,w,66};
}

static void launch(int i) {
    menu_open=false;
    if (i<APP_COUNT) focus_window(i);
    else {
        focus_window(APP_TERMINAL);
        shell_shortcut(commands[i-APP_COUNT]);
    }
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

static void glass(Rect r, int radius) {
    fb_round_rect(r.x,r.y+3,r.w,r.h,radius,0x000611,100);
    fb_round_rect(r.x,r.y,r.w,r.h,radius,0x81BDE4,68);
    fb_round_rect(r.x+1,r.y+1,r.w-2,r.h-2,radius-1,0x263646,183);
}

static void two_digits(char *dst, uint32_t value) {
    dst[0] = (char)('0' + (value / 10u) % 10u);
    dst[1] = (char)('0' + value % 10u);
}

// Desktop atlas layout is shared with tools/prepare_desktop.py.
static uint8_t *atlas;

static char clock_text[]="00:00:00", short_time[]="00:00", day[]="00", year[]="0000";
static const char *month="", *weekday="Uptime";
static const uint32_t gold=0xFFBD48, blue=0x82B2EC;

static void load_atlas(void) {
    uint8_t *data=memory_alloc_pages(71);
    if (!data) return;
    for (unsigned i=0;i<561;i+=80) {
        if (!ata_read_sectors(0,2304+i,i==560?1:80,data+i*512)) {
            memory_free_pages(data,71);
            return;
        }
    }
    if (data[0]=='H' && data[1]=='U' && data[2]=='I' && data[3]=='1')
        atlas=data+4;
    else memory_free_pages(data,71);
}

static int label(int x,int y,const char *str,int face,uint32_t color) {
    if (!atlas) {
        fb_text(x,y,str,color);
        return x+text_width(str);
    }
    static const int widths[]={12,40,48}, heights[]={16,46,88};
    int w=widths[face], h=heights[face];
    const uint8_t *base=atlas+ITEMS*4096+(face?96*193:0)+(face==2?96*1841:0);
    while (*str) {
        int n=(unsigned char)*str++-(face==2?48:32);
        if (n<0 || n>=(face==2?11:96)) continue;
        const uint8_t *g=base+n*(w*h+1);
        for (int j=0;j<h;j++)
            for (int i=0;i<w;i++) {
                uint8_t a=g[1+j*w+i];
                if (a) fb_blend_rect(x+i,y+j,1,1,color,a);
            }
        x+=*g;
    }
    return x;
}

static void number(char *out,unsigned n) {
    char tmp[11];
    int i=0;
    do { tmp[i++]='0'+n%10; n/=10; } while(n);
    while (i) *out++=tmp[--i];
    *out=0;
}

static void update_clock(uint32_t seconds) {
    static const char *const months[]={"January","February","March","April","May","June",
        "July","August","September","October","November","December"};
    static const char *const days[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    static const int offsets[]={0,3,2,5,0,3,5,1,4,6,2,4};
    HellosDateTime t;
    if (rtc_get_time(&t)) {
        int y=t.year-(t.month<3);
        weekday=days[(y+y/4-y/100+y/400+offsets[t.month-1]+t.day)%7];
        month=months[t.month-1];
        two_digits(day,t.day);
        number(year,t.year);
        two_digits(clock_text,t.hour);
        two_digits(clock_text+3,t.minute);
        two_digits(clock_text+6,t.second);
    } else {
        weekday="Uptime"; month=""; day[0]=year[0]=0;
        two_digits(clock_text,seconds/3600);
        two_digits(clock_text+3,seconds/60%60);
        two_digits(clock_text+6,seconds%60);
    }
    for (int i=0;i<5;i++) short_time[i]=clock_text[i];
}

static int stat_line(int x,int y,const char *name,unsigned value,const char *unit) {
    char digits[12];
    number(digits,value);
    x=label(x,y,name,0,gold);
    x=label(x+5,y,digits,0,C_TEXT);
    return label(x+2,y,unit,0,C_TEXT);
}

static void draw_workspace(uint32_t seconds) {
    fb_reset_clip();
    wallpaper_draw();
    if (!rendered || seconds!=last_second) update_clock(seconds);
    int x=screen_w/2-222, y=TOP;
    fb_round_rect(x-2,y+2,448,116,4,0x000000,100);
    fb_blend_rect(x,y,444,114,0xB6C5DE,39);
    label(x+8,y+7,short_time,2,0xFAF8F5);
    int end=label(x+205,y+7,day,1,gold);
    end=label(end+7,y+18,month,0,C_TEXT);
    label(end+4,y+18,year,0,C_TEXT);
    label(x+215,y+44,weekday,1,C_TEXT);
    unsigned total=memory_total_kib(), used=total-memory_free_kib();
    stat_line(x+12,y+87,"RAM",used/1024,"MiB");
    stat_line(x+112,y+87,"FILES",ramfs_count(),"");
    stat_line(x+210,y+87,"UP",seconds/60,"min");
    stat_line(x+320,y+87,"FREE",memory_free_kib()/1024,"MiB");

    x=18; y=screen_h*39/100;
    stat_line(x,y,"RAM",total?used*100/total:0,"%");
    stat_line(x+145,y,"FILES",ramfs_count(),"");
    fb_blend_rect(x,y+24,244,1,C_TEXT,88);
    stat_line(x,y+34,"Used",used,"KiB");
    stat_line(x,y+50,"Free",memory_free_kib(),"KiB");
    label(x+145,y+34,"Storage",0,C_TEXT);
    label(x+145,y+50,ramfs_persistent()?"Data disk":"RAM drive",0,C_TEXT);
    fb_round_rect(x,y+86,92,32,3,0x239F57,232);
    label(x+12,y+94,ramfs_persistent()?"Disk online":"RAM online",0,0xFFFFFF);
}

static void badge(int i,int x,int y,int radius) {
    if (!atlas) {
        app_icon(i<APP_COUNT?i:APP_TERMINAL,x-8,y-8,1);
        return;
    }
    int size=2*radius;
    const uint8_t *icon=atlas+i*4096;
    for (int j=0;j<size;j++)
        for (int k=0;k<size;k++) {
            const uint8_t *p=icon+4*((j*32/size)*32+k*32/size);
            if (p[3]) fb_blend_rect(x-radius+k,y-radius+j,1,1,
                                     (p[0]<<16)|(p[1]<<8)|p[2],p[3]);
        }
}

static void terminal_intro(Rect b) {
    int x=b.x+7, y=b.y+7, right=x+b.w*43/100;
    static const char *const art[]={
        "       .----------.       ",
        "     .--------------.     ",
        "   .------------------.   ",
        "  /-----+------ +-----/   ",
        " /----/  /----/  /---/    ",
        "/----/  /----/  /---/     ",
        "----/  /----/  /----      ",
        "---/          /-----      ",
        "--/          /------      ",
        "-/  /----/  /------/      ",
        "/  /----/  /------/       ",
        "  /----/  /------/        ",
        " /----+--+------/         ",
        "  '------------'          ",
        "    '--------'            "
    };
    for (int i=0;i<15;i++) fb_small(x,y+i*11,art[i],blue);
    label(right,y,"hellos@desktop",0,blue);
    fb_blend_rect(right,y+18,100,1,blue,180);
    label(right,y+21,"OS: HellOS 0.3   i386",0,blue);
    label(right,y+35,"Kernel: HellOS 0.3",0,blue);
    label(right,y+49,"Shell: HellOS CLI",0,blue);
    int end=stat_line(right,y+63,"Display",screen_w,"x");
    stat_line(end,y+63,"",screen_h,"");
    label(right,y+77,"Desktop: HellOS",0,blue);
    label(right,y+91,"Font: Lato / BIOS",0,blue);
    label(right,y+105,"Icons: Icons8",0,blue);
    stat_line(right,y+119,"Memory",memory_total_kib()/1024,"MiB");
    stat_line(right,y+133,"Uptime",timer_ticks()/HELLOS_TICK_HZ,"s");
    label(right,y+147,ramfs_persistent()?"Storage: Data disk":"Storage: RAM drive",0,blue);
    static const uint32_t palette[]={0x303238,0xED4046,0x70D632,0xFFD23A,
        0x5387BF,0x9E597E,0x43A7AE,0xDDE0DF};
    for (int i=0;i<8;i++) {
        fb_rect(right+i*17,y+166,17,11,palette[i]);
        fb_rect(right+i*17,y+177,17,11,palette[i]);
        fb_blend_rect(right+i*17,y+177,17,11,0xFFFFFF,68);
    }

}

static const char *const actions[]={"File","Edit","View","Search","Terminal","Help"};
static const char *const options[]={"Open files","Open notes","System info","List files","Show uptime","Shell help"};
static const int action_ids[]={1,3,2,7,6,8};
static Rect tool_rect(Rect r,int i) {
    static const int offsets[]={4,32,62,99,145,200,243};
    return (Rect){r.x+offsets[i],r.y+17,offsets[i+1]-offsets[i],17};
}

static Rect option_rect(Rect r,int i) {
    return (Rect){tool_rect(r,i).x,r.y+TITLE,108,26};
}

static void draw_window(int app) {
    Rect r=window_rect(app), b=body_rect(r);
    bool terminal=app==APP_TERMINAL;
    fb_round_rect(r.x-4,r.y+3,r.w+8,r.h+4,7,0x000000,104);
    fb_round_rect(r.x,r.y,r.w,r.h,5,0x121215,terminal?204:255);
    fb_round_rect(r.x,r.y,r.w,TITLE,5,0x333643,255);
    fb_rect(r.x,r.y+17,r.w,17,0x242833);
    if (terminal) {
        for (int i=0;i<6;i++) {
            Rect t=tool_rect(r,i);
            label(t.x+4,t.y,actions[i],0,hover(t)?gold:0xCDD3DE);
        }
    } else label(r.x+10,r.y+8,apps_title(app),0,C_TEXT);
    static const uint32_t lights[]={0xFFCA39,0x46CF78,0xF24D64};
    for (int i=0;i<3;i++) {
        Rect t=title_button(r,i);
        fb_round_rect(t.x+2,t.y+4,9,9,4,hover(t)?C_TEXT:lights[i],255);
    }
    fb_clip(b.x,b.y,b.w,b.h);
    if (terminal) {
        int room=console_compact(b.x+3,b.y+2,b.w-10,b.h-4);
        if (room<196) welcome=false;
        if (welcome) terminal_intro(b);
    }
    else apps_draw(app,b.x,b.y,b.w,b.h,focused==app);
    fb_reset_clip();
    if (terminal) {
        if (terminal_menu>=0 && focused==app) {
            Rect opt=option_rect(r,terminal_menu);
            fb_rect(opt.x,opt.y,opt.w,opt.h,0x343C4D);
            label(opt.x+8,opt.y+5,options[terminal_menu],0,C_TEXT);
        }
        fb_rect(r.x+r.w-6,b.y,5,b.h,0x2C303A);
        fb_rect(r.x+r.w-5,b.y+12,3,b.h-16,0x757D91);
    }
}

static void draw_taskbar(void) {
    fb_rect(0,0,screen_w,TOP,0x20212C);
    for (int i=0;i<4;i++) fb_rect(5+i%2*8,3+i/2*8,6,6,C_TEXT);
    for (int i=0;i<APP_COUNT;i++) if (windows[i].open) {
        int x=32+i*100;
        badge(i,x+10,10,9);
        if (focused==i) fb_rect(x,0,98,1,blue);
    }
    int x=screen_w-390;
    for (int i=0;i<4;i++) {
        fb_rect(x+i*26,3,24,14,i==0?0x505568:0x303340);
        if (i==focused) fb_outline(x+i*26,3,24,14,blue);
    }
    for (int i=0;i<4;i++) badge(i+4,x+120+18*i,10,8);
    x=label(screen_w-194,2,weekday,0,C_TEXT);
    x=label(x+4,2,month,0,C_TEXT);
    x=label(x+3,2,day,0,C_TEXT);
    label(x+5,2,short_time,0,C_TEXT);

    for (int i=0;i<ITEMS;i++) {
        Rect r=task_rect(i);
        int center=r.x+r.w/2;
        bool hot=hover(r) && !power_action;
        badge(i,center,r.y+(hot?11:19),hot?18:16);
        if (i<APP_COUNT && windows[i].open)
            fb_round_rect(center-2,screen_h-4,4,4,2,C_TEXT,255);
        if (hot) {
            Rect tip={center-48,r.y-35,96,24};
            glass(tip,6);
            text_center(tip,labels[i],C_TEXT);
        }
    }
}

static void draw_menu(void) {
    Rect r=menu_rect();
    glass(r,8);
    fb_small(r.x+13,r.y+10,"Applications",C_MUTED);
    fb_blend_rect(r.x+r.w-82,r.y+25,1,r.h-36,C_TEXT,40);
    for (int i=0;i<4;i++)
        fb_round_rect(r.x+r.w-72+i*17,r.y+6,12,12,6,
                      i==3?0xF37968:i==0?0x8DCF77:0xA3BBDD,255);
    for (int i=0;i<ITEMS+SIDE;i++) {
        Rect item=menu_item(i);
        if (!item.w) continue;
        if (hover(item) || i==ITEMS+category)
            fb_round_rect(item.x,item.y,item.w,item.h,6,C_ACTIVE,195);
        if (i<ITEMS) {
            int x=item.x+item.w/2;
            badge(i,x,item.y+22,18);
            fb_small(x-text_width(labels[i])*3/8,item.y+50,labels[i],C_TEXT);
        } else {
            fb_small(item.x+8,item.y+10,sidebar[i-ITEMS],C_TEXT);
        }
    }
    for (int i=0;i<3;i++)
        fb_round_rect(r.x+r.w/2-13+i*11,r.y+r.h-13,6,6,3,
                      category==i?C_TEXT:C_LIGHT,255);
}

static int hover_target(void) {
    if (power_action)
        return hover(power_button(true))?1:hover(power_button(false))?2:0;
    if (hover(start_rect())) return 3;
    if (visible_window(APP_TERMINAL))
        for (int i=0;i<6;i++)
            if (hover(tool_rect(window_rect(APP_TERMINAL),i))) return 80+i;
    if (menu_open && hover(menu_rect())) {
        for (int i=0;i<ITEMS+SIDE;i++)
            if (hover(menu_item(i))) return 10+i;
        return 0;
    }
    for (int i=0;i<ITEMS;i++)
        if (hover(task_rect(i))) return 30+i;
    for (int i=0;i<APP_COUNT;i++)
        if (visible_window(i))
            for (int j=0;j<3;j++)
                if (hover(title_button(window_rect(i),j))) return 50+i*3+j;
    return 0;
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

static void render_scene(uint32_t seconds) {
    draw_workspace(seconds);
    for (int i = 0; i < APP_COUNT; ++i) {
        if (visible_window(order[i])) {
            draw_window(order[i]);
        }
    }
    draw_taskbar();
    if (menu_open) {
        draw_menu();
    }
    if (power_action) {
        draw_power();
    }
    fb_cursor(mouse_x, mouse_y, true);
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
    int previous_menu=terminal_menu;
    terminal_menu=-1;
    dirty = true;
    if (power_action) {
        if (hover(power_button(false))) {
            power_action = POWER_NONE;
        } else if (hover(power_button(true))) {
            confirm_power();
        }
        return;
    }
    if (mouse_y<TOP && mouse_x>=32 && mouse_x<32+100*APP_COUNT) {
        int i=(mouse_x-32)/100;
        if (windows[i].open) {
            menu_open=false;
            if (focused==i) minimize_window(i);
            else focus_window(i);
            return;
        }
    }
    if (hover(start_rect())) {
        menu_open = !menu_open;
        end_grab();
        return;
    }
    if (menu_open) {
        for (int i=0;i<ITEMS+SIDE;i++) {
            if (!hover(menu_item(i))) continue;
            if (i<ITEMS) launch(i);
            else if (i<ITEMS+3) category=i-ITEMS;
            else {
                menu_open=false;
                power_action=i==ITEMS+3?POWER_RESTART:POWER_HALT;
            }
            return;
        }

        if (hover(menu_rect())) return;
        menu_open = false;
        if (mouse_y < screen_h - TASKBAR) return;
    }

    for (int app = 0; app < ITEMS; ++app) {
        if (hover(task_rect(app))) {
            if (app >= APP_COUNT) { launch(app); return; }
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
        if (app==APP_TERMINAL) {
            if (previous_menu>=0 && hover(option_rect(r,previous_menu))) {
                launch(action_ids[previous_menu]);
                return;
            }
            for (int k=0;k<6;k++) if (hover(tool_rect(r,k))) {
                terminal_menu=previous_menu==k?-1:k;
                return;
            }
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


    focused = -1;
}

bool desktop_init(void) {
    screen_w = fb_width();
    screen_h = fb_height();
    if (!fb_available() || screen_w < 640 || screen_h < 480) {
        return false;
    }

    Rect defaults[APP_COUNT] = {
        {screen_w*56/100, screen_h*31/100, screen_w*38/100, screen_h*46/100},
        {180, 95, 520, 358},
        {248, 128, 420, 320},
        {202, 88, 600, 380}
    };
    for (int i = 0; i < APP_COUNT; ++i) {
        windows[i] = (Window){fit(defaults[i], i), false, false, false};
        order[i] = i;
    }
    mouse_x = screen_w / 2;
    mouse_y = screen_h * 2 / 3;
    mouse_buttons = 0;
    focused = -1;
    last_title_app = -1;
    end_grab();
    power_action = POWER_NONE;
    menu_open = false;
    load_atlas();
    initialized = true;
    rendered = false;
    dirty = true;
    console_desktop_prompt();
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
    if (!menu_open && focused < 0 && key >= 32 && key <= 126) {
        menu_open = false;
        focus_window(APP_TERMINAL);
    }
    if (menu_open) {
        if (key == 27) {
            menu_open = false;
            dirty = true;
        }
        return;
    }
    if (visible_window(focused)) {
        if (terminal_menu>=0 && key==27) {
            terminal_menu=-1;
            dirty=true;
            return;
        }
        terminal_menu=-1;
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
    int previous = hover_target();
    mouse_x = x;
    mouse_y = y;
    mouse_buttons = buttons;
    if (moved) {
        cursor_dirty = true;
        if (previous != hover_target() || grab_mode != DRAG_NONE) dirty = true;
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
    if (!dirty || (rendered && now - last_draw < 2u)) {
        if (rendered && cursor_dirty) {
            fb_cursor(mouse_x, mouse_y, false);
            cursor_dirty = false;
            return true;
        }
        return false;
    }

    cursor_dirty = false;
    render_scene(seconds);
    last_draw = now;
    last_second = seconds;
    rendered = true;
    dirty = false;
    return true;
}
