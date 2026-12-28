#include <hellos/framebuffer.h>
#include <hellos/memory.h>
#include <stddef.h>

#define BOOT_FB_MAGIC 0x31424648u
#define BOOT_FB_ADDRESS 0x6000u
#define BOOT_FONT_ADDRESS 0x3000u
#define MAX_DIMENSION 4096u
#define MAX_FB_BYTES (64u * 1024u * 1024u)

struct boot_framebuffer {
    uint32_t magic, physical, pitch, width, height, bpp;
    uint32_t red_position, green_position, blue_position;
    uint32_t red_size, green_size, blue_size, font_valid;
};
_Static_assert(sizeof(struct boot_framebuffer) == 52, "framebuffer handoff ABI");

static struct boot_framebuffer mode;
static uint32_t *surface;
static const uint8_t *bios_font;
static int clip_left, clip_top, clip_right, clip_bottom;
static uint32_t red_lut[256], green_lut[256], blue_lut[256];
static bool native_rgb;

static bool mask_valid(uint32_t position, uint32_t count, uint32_t depth)
{
    return count && count <= 8 && position < depth && count <= depth - position;
}

static uint32_t channel_mask(uint32_t position, uint32_t count)
{
    return ((1u << count) - 1u) << position;
}

static bool mode_valid(const volatile struct boot_framebuffer *m)
{
    if (m->magic != BOOT_FB_MAGIC || m->physical < 0x100000u ||
        !m->width || m->width > MAX_DIMENSION ||
        !m->height || m->height > MAX_DIMENSION ||
        (m->bpp != 24u && m->bpp != 32u) ||
        m->pitch < m->width * (m->bpp / 8u) || m->pitch > 65536u ||
        m->pitch * m->height > MAX_FB_BYTES ||
        (uint64_t)m->physical + m->pitch * m->height > 0x100000000ull)
        return false;

    if (!mask_valid(m->red_position, m->red_size, m->bpp) ||
        !mask_valid(m->green_position, m->green_size, m->bpp) ||
        !mask_valid(m->blue_position, m->blue_size, m->bpp))
        return false;

    uint32_t r = channel_mask(m->red_position, m->red_size);
    uint32_t g = channel_mask(m->green_position, m->green_size);
    uint32_t b = channel_mask(m->blue_position, m->blue_size);
    return !(r & g) && !(r & b) && !(g & b);
}

bool fb_boot_available(void)
{
    return mode_valid((const volatile struct boot_framebuffer *)(uintptr_t)BOOT_FB_ADDRESS);
}

static uint32_t scale_channel(uint32_t value, uint32_t position, uint32_t count)
{
    return ((value * ((1u << count) - 1u) + 127u) / 255u) << position;
}

bool fb_available(void) { return surface != NULL; }
int fb_width(void) { return surface ? (int)mode.width : 0; }
int fb_height(void) { return surface ? (int)mode.height : 0; }

void fb_reset_clip(void)
{
    clip_left = clip_top = 0;
    clip_right = fb_width();
    clip_bottom = fb_height();
}

static bool initialize_framebuffer(const volatile struct boot_framebuffer *m, const uint8_t *font)
{
    if (surface)
        return true;
    if (!mode_valid(m))
        return false;

    mode = *m;
    uint32_t bytes = mode.width * mode.height * sizeof(uint32_t);
    uint32_t pages = (bytes + HELLOS_PAGE_SIZE - 1u) / HELLOS_PAGE_SIZE;
    uint32_t *buffer = memory_alloc_pages(pages);
    if (!buffer)
        return false;

    uint64_t start = (uintptr_t)buffer, stop = start + (uint64_t)pages * HELLOS_PAGE_SIZE;
    uint64_t vram_stop = (uint64_t)mode.physical + mode.pitch * mode.height;
    if (start < vram_stop && stop > mode.physical) {
        memory_free_pages(buffer, pages);
        return false;
    }

    for (uint32_t val = 0; val < 256; ++val) {
        red_lut[val] = scale_channel(val, mode.red_position, mode.red_size);
        green_lut[val] = scale_channel(val, mode.green_position, mode.green_size);
        blue_lut[val] = scale_channel(val, mode.blue_position, mode.blue_size);
    }
    native_rgb = mode.red_position == 16 && mode.green_position == 8 && mode.blue_position == 0 &&
                 mode.red_size == 8 && mode.green_size == 8 && mode.blue_size == 8;
    bios_font = mode.font_valid == 1 ? font : NULL;
    surface = buffer;
    fb_reset_clip();
    fb_clear(0);
    return true;
}

bool fb_init(void)
{
    return initialize_framebuffer((const volatile struct boot_framebuffer *)(uintptr_t)BOOT_FB_ADDRESS,
                                  (const uint8_t *)(uintptr_t)BOOT_FONT_ADDRESS);
}

static int bound(int64_t n, int lo, int hi)
{
    return n < lo ? lo : n > hi ? hi : (int)n;
}

void fb_clip(int x, int y, int w, int h)
{
    clip_left = bound(x, 0, fb_width());
    clip_top = bound(y, 0, fb_height());
    clip_right = bound((int64_t)x + (w > 0 ? w : 0), clip_left, fb_width());
    clip_bottom = bound((int64_t)y + (h > 0 ? h : 0), clip_top, fb_height());
}

static void fill(uint32_t *start, size_t count, uint32_t value)
{
    __asm__ volatile ("cld; rep stosl" : "+D"(start), "+c"(count) : "a"(value) : "memory", "cc");
}

void fb_clear(uint32_t rgb)
{
    if (surface)
        fill(surface, mode.width * mode.height, rgb & 0x00ffffffu);
}

void fb_pixel(int x, int y, uint32_t rgb)
{
    if (surface && x >= clip_left && x < clip_right && y >= clip_top && y < clip_bottom)
        surface[(uint32_t)y * mode.width + (uint32_t)x] = rgb & 0x00ffffffu;
}

static void rect(int64_t x, int64_t y, int64_t w, int64_t h, uint32_t rgb)
{
    if (!surface || w <= 0 || h <= 0)
        return;

    int left = bound(x, clip_left, clip_right), right = bound(x + w, left, clip_right);
    int top = bound(y, clip_top, clip_bottom), bottom = bound(y + h, top, clip_bottom);
    if (right <= left || bottom <= top)
        return;

    rgb &= 0x00ffffffu;
    for (int row = top; row < bottom; ++row)
        fill(surface + (uint32_t)row * mode.width + (uint32_t)left, (size_t)(right - left), rgb);
}

void fb_rect(int x, int y, int w, int h, uint32_t rgb)
{
    rect(x, y, w, h, rgb);
}

struct blend_color {
    uint32_t rb, g, inverse, rgb;
};

static struct blend_color prepare_blend(uint32_t rgb, uint8_t alpha)
{
    uint32_t weight = (uint32_t)alpha + (alpha >> 7);
    struct blend_color color = {
        ((rgb & 0x00ff00ffu) * weight),
        ((rgb & 0x0000ff00u) * weight),
        256u - weight,
        rgb & 0x00ffffffu
    };
    return color;
}

static void blend_span(uint32_t *dest, size_t count, struct blend_color color)
{
    if (color.inverse == 0) {
        fill(dest, count, color.rgb);
        return;
    }
    while (count--) {
        uint32_t pixel = *dest;
        uint32_t rb = (((pixel & 0x00ff00ffu) * color.inverse + color.rb) >> 8) & 0x00ff00ffu;
        uint32_t g = (((pixel & 0x0000ff00u) * color.inverse + color.g) >> 8) & 0x0000ff00u;
        *dest++ = rb | g;
    }
}

void fb_blend_rect(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha)
{
    if (!surface || !alpha || w <= 0 || h <= 0)
        return;
    if (alpha == 255u) {
        rect(x, y, w, h, rgb);
        return;
    }
    int left = bound(x, clip_left, clip_right);
    int right = bound((int64_t)x + w, left, clip_right);
    int top = bound(y, clip_top, clip_bottom);
    int bottom = bound((int64_t)y + h, top, clip_bottom);
    if (left >= right || top >= bottom)
        return;

    struct blend_color color = prepare_blend(rgb, alpha);
    for (int row = top; row < bottom; ++row)
        blend_span(surface + (uint32_t)row * mode.width + (uint32_t)left,
                   (size_t)(right - left), color);
}

static int corner_inset(int radius, int64_t edge)
{
    if (edge >= radius)
        return 0;
    uint32_t diameter = (uint32_t)radius * 2u;
    uint32_t dy = diameter - (uint32_t)edge * 2u - 1u;
    uint64_t limit = (uint64_t)diameter * diameter - (uint64_t)dy * dy;
    int lo = 0, hi = radius;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        uint32_t dx = diameter - (uint32_t)mid * 2u - 1u;
        if ((uint64_t)dx * dx <= limit)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo;
}

void fb_round_rect(int x, int y, int w, int h, int radius, uint32_t rgb, uint8_t alpha)
{
    if (!surface || !alpha || w <= 0 || h <= 0)
        return;
    int max_radius = (w < h ? w : h) / 2;
    if (radius > max_radius)
        radius = max_radius;
    if (radius <= 0) {
        fb_blend_rect(x, y, w, h, rgb, alpha);
        return;
    }

    int top = bound(y, clip_top, clip_bottom);
    int bottom = bound((int64_t)y + h, top, clip_bottom);
    struct blend_color color = prepare_blend(rgb, alpha);
    for (int row = top; row < bottom; ++row) {
        int64_t offset = (int64_t)row - y;
        int64_t opposite = (int64_t)h - offset - 1;
        int64_t nearest = offset < opposite ? offset : opposite;
        int inset = corner_inset(radius, nearest);
        int left = bound((int64_t)x + inset, clip_left, clip_right);
        int right = bound((int64_t)x + w - inset, left, clip_right);
        if (right > left)
            blend_span(surface + (uint32_t)row * mode.width + (uint32_t)left,
                       (size_t)(right - left), color);
    }
}

void fb_outline(int x, int y, int w, int h, uint32_t rgb)
{
    if (w <= 0 || h <= 0)
        return;
    rect(x, y, w, 1, rgb);
    if (h > 1)
        rect(x, (int64_t)y + h - 1, w, 1, rgb);
    if (h > 2) {
        rect(x, (int64_t)y + 1, 1, h - 2, rgb);
        if (w > 1)
            rect((int64_t)x + w - 1, (int64_t)y + 1, 1, h - 2, rgb);
    }
}

/* Quotient fits in 32 bits for the interpolation below, even for extreme endpoints.
   Avoid pulling in a compiler 64-bit divide routine on i386. */
static uint32_t divide_phase(uint64_t numerator, uint32_t divisor, uint32_t *remainder)
{
    uint32_t high = (uint32_t)(numerator >> 32);
    uint32_t low = (uint32_t)numerator;
    if (!high) {
        *remainder = low % divisor;
        return low / divisor;
    }
    uint32_t q = 0;
    for (unsigned i = 32; i > 0; --i) {
        unsigned shift = i - 1;
        uint32_t carry = high >> 31;
        high = (high << 1) | ((low >> shift) & 1u);
        if (carry || high >= divisor) {
            high -= divisor;
            q |= 1u << shift;
        }
    }
    *remainder = high;
    return q;
}

static uint32_t magnitude(int64_t n)
{
    return (uint32_t)(n < 0 ? -n : n);
}

static void line_axis(int p0, int q0, int p1, int q1, bool horizontal, uint32_t rgb)
{
    if (p1 < p0) {
        int tmp = p1; p1 = p0; p0 = tmp;
        tmp = q1; q1 = q0; q0 = tmp;
    }
    uint32_t major = (uint32_t)((int64_t)p1 - p0);
    uint32_t minor = magnitude((int64_t)q1 - q0);
    int direction = q1 < q0 ? -1 : 1;
    int lower = horizontal ? clip_left : clip_top;
    int upper = (horizontal ? clip_right : clip_bottom) - 1;
    int start = p0 > lower ? p0 : lower;
    int stop = p1 < upper ? p1 : upper;
    if (start > stop)
        return;
    if (!major) {
        fb_pixel(horizontal ? p0 : q0, horizontal ? q0 : p0, rgb);
        return;
    }

    uint32_t phase, skipped = (uint32_t)((int64_t)start - p0);
    uint64_t n = (uint64_t)skipped * minor + (major >> 1);
    uint32_t offset = divide_phase(n, major, &phase);
    int64_t q = (int64_t)q0 + (int64_t)direction * offset;
    int cross_lower = horizontal ? clip_top : clip_left;
    int cross_upper = horizontal ? clip_bottom : clip_right;
    rgb &= 0x00ffffffu;
    for (int p = start; p <= stop; ++p) {
        if (q >= cross_lower && q < cross_upper) {
            uint32_t x = (uint32_t)(horizontal ? p : q);
            uint32_t y = (uint32_t)(horizontal ? q : p);
            surface[y * mode.width + x] = rgb;
        }
        if (minor >= major - phase) {
            phase -= major - minor;
            q += direction;
        } else {
            phase += minor;
        }
    }
}

void fb_line(int x0, int y0, int x1, int y1, uint32_t rgb)
{
    if (!surface || clip_left >= clip_right || clip_top >= clip_bottom)
        return;
    if (magnitude((int64_t)x1 - x0) >= magnitude((int64_t)y1 - y0))
        line_axis(x0, y0, x1, y1, true, rgb);
    else
        line_axis(y0, x0, y1, x1, false, rgb);
}

/* Compact 5x7 fallback. BIOS 8x16 ASCII/CP437 font has priority. */
static const uint8_t small_font[95][7] = {
    ['!' - ' '] = {4,4,4,4,4,0,4},
    ['"' - ' '] = {10,10,10,0,0,0,0},
    ['#' - ' '] = {10,10,31,10,31,10,10},
    ['$' - ' '] = {4,15,20,14,5,30,4},
    ['%' - ' '] = {24,25,2,4,8,19,3},
    ['&' - ' '] = {12,18,20,8,21,18,13},
    [39 - ' '] = {4,4,8,0,0,0,0},
    ['(' - ' '] = {2,4,8,8,8,4,2},
    [')' - ' '] = {8,4,2,2,2,4,8},
    ['*' - ' '] = {0,4,21,14,21,4,0},
    ['+' - ' '] = {0,4,4,31,4,4,0},
    [',' - ' '] = {0,0,0,0,0,4,8},
    ['-' - ' '] = {0,0,0,31,0,0,0},
    ['.' - ' '] = {0,0,0,0,0,0,4},
    ['/' - ' '] = {1,1,2,4,8,16,16},
    ['0' - ' '] = {14,17,19,21,25,17,14},
    ['1' - ' '] = {4,12,4,4,4,4,14},
    ['2' - ' '] = {14,17,1,2,4,8,31},
    ['3' - ' '] = {30,1,1,14,1,1,30},
    ['4' - ' '] = {2,6,10,18,31,2,2},
    ['5' - ' '] = {31,16,16,30,1,1,30},
    ['6' - ' '] = {6,8,16,30,17,17,14},
    ['7' - ' '] = {31,1,2,4,8,8,8},
    ['8' - ' '] = {14,17,17,14,17,17,14},
    ['9' - ' '] = {14,17,17,15,1,2,12},
    [':' - ' '] = {0,4,4,0,4,4,0},
    [';' - ' '] = {0,4,4,0,4,4,8},
    ['<' - ' '] = {2,4,8,16,8,4,2},
    ['=' - ' '] = {0,0,31,0,31,0,0},
    ['>' - ' '] = {8,4,2,1,2,4,8},
    ['?' - ' '] = {14,17,1,2,4,0,4},
    ['@' - ' '] = {14,17,23,21,23,16,14},
    ['A' - ' '] = {14,17,17,31,17,17,17},
    ['B' - ' '] = {30,17,17,30,17,17,30},
    ['C' - ' '] = {14,17,16,16,16,17,14},
    ['D' - ' '] = {30,17,17,17,17,17,30},
    ['E' - ' '] = {31,16,16,30,16,16,31},
    ['F' - ' '] = {31,16,16,30,16,16,16},
    ['G' - ' '] = {14,17,16,23,17,17,15},
    ['H' - ' '] = {17,17,17,31,17,17,17},
    ['I' - ' '] = {14,4,4,4,4,4,14},
    ['J' - ' '] = {7,2,2,2,2,18,12},
    ['K' - ' '] = {17,18,20,24,20,18,17},
    ['L' - ' '] = {16,16,16,16,16,16,31},
    ['M' - ' '] = {17,27,21,21,17,17,17},
    ['N' - ' '] = {17,25,21,19,17,17,17},
    ['O' - ' '] = {14,17,17,17,17,17,14},
    ['P' - ' '] = {30,17,17,30,16,16,16},
    ['Q' - ' '] = {14,17,17,17,21,18,13},
    ['R' - ' '] = {30,17,17,30,20,18,17},
    ['S' - ' '] = {15,16,16,14,1,1,30},
    ['T' - ' '] = {31,4,4,4,4,4,4},
    ['U' - ' '] = {17,17,17,17,17,17,14},
    ['V' - ' '] = {17,17,17,17,17,10,4},
    ['W' - ' '] = {17,17,17,21,21,27,17},
    ['X' - ' '] = {17,17,10,4,10,17,17},
    ['Y' - ' '] = {17,17,10,4,4,4,4},
    ['Z' - ' '] = {31,1,2,4,8,16,31},
    ['[' - ' '] = {14,8,8,8,8,8,14},
    [92 - ' '] = {16,16,8,4,2,1,1},
    [']' - ' '] = {14,2,2,2,2,2,14},
    ['^' - ' '] = {4,10,17,0,0,0,0},
    ['_' - ' '] = {0,0,0,0,0,0,31},
    [96 - ' '] = {8,4,0,0,0,0,0},
    ['a' - ' '] = {0,0,14,1,15,17,15},
    ['b' - ' '] = {16,16,22,25,17,17,30},
    ['c' - ' '] = {0,0,14,17,16,17,14},
    ['d' - ' '] = {1,1,13,19,17,17,15},
    ['e' - ' '] = {0,0,14,17,31,16,14},
    ['f' - ' '] = {6,9,8,28,8,8,8},
    ['g' - ' '] = {0,0,15,17,15,1,14},
    ['h' - ' '] = {16,16,22,25,17,17,17},
    ['i' - ' '] = {4,0,12,4,4,4,14},
    ['j' - ' '] = {2,0,6,2,2,18,12},
    ['k' - ' '] = {16,16,18,20,24,20,18},
    ['l' - ' '] = {12,4,4,4,4,4,14},
    ['m' - ' '] = {0,0,26,21,21,21,21},
    ['n' - ' '] = {0,0,22,25,17,17,17},
    ['o' - ' '] = {0,0,14,17,17,17,14},
    ['p' - ' '] = {0,0,30,17,30,16,16},
    ['q' - ' '] = {0,0,15,17,15,1,1},
    ['r' - ' '] = {0,0,22,25,16,16,16},
    ['s' - ' '] = {0,0,15,16,14,1,30},
    ['t' - ' '] = {8,8,30,8,8,9,6},
    ['u' - ' '] = {0,0,17,17,17,19,13},
    ['v' - ' '] = {0,0,17,17,17,10,4},
    ['w' - ' '] = {0,0,17,17,21,21,10},
    ['x' - ' '] = {0,0,17,10,4,10,17},
    ['y' - ' '] = {0,0,17,17,15,1,14},
    ['z' - ' '] = {0,0,31,2,4,8,31},
    ['{' - ' '] = {2,4,4,8,4,4,2},
    ['|' - ' '] = {4,4,4,4,4,4,4},
    ['}' - ' '] = {8,4,4,2,4,4,8},
    ['~' - ' '] = {0,0,9,22,0,0,0}
};

static uint8_t glyph_row(uint8_t c, unsigned row)
{
    if (bios_font)
        return bios_font[c * FB_GLYPH_HEIGHT + row];
    if (c < ' ' || c > '~')
        c = '?';
    if (row == 0 || row == 15)
        return 0;
    return (uint8_t)(small_font[c - ' '][(row - 1) / 2] << 2);
}

static void draw_char(int64_t x, int64_t y, uint8_t c, uint32_t rgb)
{
    if (!surface || x + FB_GLYPH_WIDTH <= clip_left || x >= clip_right ||
        y + FB_GLYPH_HEIGHT <= clip_top || y >= clip_bottom)
        return;
    int left = bound(x, clip_left, clip_right), right = bound(x + FB_GLYPH_WIDTH, left, clip_right);
    int top = bound(y, clip_top, clip_bottom), bottom = bound(y + FB_GLYPH_HEIGHT, top, clip_bottom);
    rgb &= 0x00ffffffu;
    for (int row = top; row < bottom; ++row) {
        uint8_t bits = glyph_row(c, (unsigned)(row - y));
        uint32_t *dest = surface + (uint32_t)row * mode.width;
        for (int column = left; column < right; ++column)
            if (bits & (0x80u >> (unsigned)(column - x)))
                dest[column] = rgb;
    }
}

void fb_char(int x, int y, char c, uint32_t rgb)
{
    draw_char(x, y, (uint8_t)c, rgb);
}

void fb_text(int x, int y, const char *text, uint32_t rgb)
{
    if (!surface || !text)
        return;
    int64_t px = x, py = y;
    while (*text) {
        uint8_t c = (uint8_t)*text++;
        if (c == '\n') {
            px = x;
            py += FB_GLYPH_HEIGHT;
        } else if (c == '\r') {
            px = x;
        } else if (c == '\t') {
            px += (4 - ((uint64_t)(px - x) / FB_GLYPH_WIDTH) % 4) * FB_GLYPH_WIDTH;
        } else {
            draw_char(px, py, c, rgb);
            px += FB_GLYPH_WIDTH;
        }
    }
}

static void copy_words(volatile uint32_t *dest, const uint32_t *source, size_t words)
{
    // TCG loops over REP one word at a time. Batch ordinary loads/stores
    // for the non-overlapping wallpaper and scanout copies.
    while (words >= 8) {
        dest[0] = source[0]; dest[1] = source[1];
        dest[2] = source[2]; dest[3] = source[3];
        dest[4] = source[4]; dest[5] = source[5];
        dest[6] = source[6]; dest[7] = source[7];
        source += 8;
        dest += 8;
        words -= 8;
    }
    __asm__ volatile ("cld; rep movsl" : "+D"(dest), "+S"(source), "+c"(words) :: "memory", "cc");
}

void fb_blit_rgb32(const uint32_t *source, int width, int height)
{
    if (!surface || !source || width <= 0 || height <= 0 ||
        width > (int)MAX_DIMENSION || height > (int)MAX_DIMENSION)
        return;
    int right = clip_right < width ? clip_right : width;
    int bottom = clip_bottom < height ? clip_bottom : height;
    if (clip_left >= right || clip_top >= bottom)
        return;
    if (width == (int)mode.width && height == (int)mode.height &&
        clip_left == 0 && clip_top == 0 &&
        right == width && bottom == height) {
        copy_words(surface, source, mode.width * mode.height);
        return;
    }
    for (int y = clip_top; y < bottom; ++y)
        copy_words(surface + (uint32_t)y * mode.width + (uint32_t)clip_left,
                   source + (uint32_t)y * (uint32_t)width + (uint32_t)clip_left,
                   (size_t)(right - clip_left));
}

static void present_region(unsigned left, unsigned top, unsigned width, unsigned height)
{
    if (!surface)
        return;
    volatile uint8_t *vram = (volatile uint8_t *)(uintptr_t)mode.physical;
    if (width == mode.width && height == mode.height && native_rgb && mode.bpp == 32 && mode.pitch == mode.width * 4u) {
        copy_words((volatile uint32_t *)vram, surface, mode.width * mode.height);
        return;
    }
    uint32_t bytes = mode.bpp / 8u;
    for (uint32_t y = top; y < top + height; ++y) {
        volatile uint8_t *dst = vram + y * mode.pitch + left * bytes;
        const uint32_t *src = surface + y * mode.width + left;
        if (native_rgb && bytes == 4u) {
            copy_words((volatile uint32_t *)dst, src, width);
            continue;
        }
        for (uint32_t x = 0; x < width; ++x) {
            uint32_t rgb = *src++;
            uint32_t pixel = native_rgb ? rgb :
                red_lut[(rgb >> 16) & 255u] | green_lut[(rgb >> 8) & 255u] | blue_lut[rgb & 255u];
            dst[0] = (uint8_t)pixel;
            dst[1] = (uint8_t)(pixel >> 8);
            dst[2] = (uint8_t)(pixel >> 16);
            if (bytes == 4u)
                dst[3] = (uint8_t)(pixel >> 24);
            dst += bytes;
        }
    }
}

void fb_present(void)
{
    present_region(0, 0, mode.width, mode.height);
}

// Keep the backing surface cursor-free so motion only touches two small regions.
void fb_cursor(int x, int y, bool full)
{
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
    static unsigned old_x, old_y, old_w, old_h;
    uint32_t saved[16][11];
    if (!surface || x < 0 || y < 0 || x >= fb_width() || y >= fb_height())
        return;
    if (!full)
        present_region(old_x, old_y, old_w, old_h);
    old_x = x;
    old_y = y;
    old_w = bound(fb_width() - x, 0, 11);
    old_h = bound(fb_height() - y, 0, 16);
    uint32_t *base = surface + y * mode.width + x;
    for (unsigned j = 0; j < old_h; ++j) {
        uint32_t *row = base + j * mode.width;
        for (unsigned i = 0; i < old_w; ++i) {
            saved[j][i] = row[i];
            if (mask[j][i] != ' ')
                row[i] = mask[j][i] == '#' ? 0x091320 : 0xF5FAFF;
        }
    }
    if (full)
        fb_present();
    else
        present_region(x, y, old_w, old_h);
    for (unsigned j = 0; j < old_h; ++j)
        copy_words(base + j * mode.width, saved[j], old_w);
}

void fb_small(int x, int y, const char *s, uint32_t color)
{
    while (*s) {
        unsigned c = (unsigned char)*s++;
        if (c < 32 || c > 126) c = '?';
        for (int j = 0; j < 7; ++j)
            for (int i = 0; i < 5; ++i)
                if (small_font[c-32][j] & (16u >> i))
                    fb_pixel(x+i, y+j, color);
        x += 6;
    }
}
