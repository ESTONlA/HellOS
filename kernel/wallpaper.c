#include <hellos/wallpaper.h>
#include <hellos/framebuffer.h>
#include <hellos/ata.h>
#include <hellos/memory.h>
#include <hellos/ramfs.h>
#include <stddef.h>
#include <stdint.h>

enum { GALAXY_LBA = 136, AUTUMN_LBA = 3072, MAX_WIDTH = 1024, MAX_HEIGHT = 768 };
static const char config_name[] = ".wallpaper";

static uint32_t *backdrop;
static int screen_width, screen_height;
static bool image_loaded;
static WallpaperTheme current = WALLPAPER_GRADIENT;

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t image_crc32(const void *source, uint32_t bytes)
{
    static const uint32_t table[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    const uint8_t *p = source;
    uint32_t crc = 0xffffffffu;
    while (bytes--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ table[crc & 15u];
        crc = (crc >> 4) ^ table[crc & 15u];
    }
    return crc ^ 0xffffffffu;
}

static uint32_t rgb565(uint16_t pixel)
{
    uint32_t r = pixel >> 11;
    uint32_t g = (pixel >> 5) & 63u;
    uint32_t b = pixel & 31u;
    return (((r << 3) | (r >> 2)) << 16) |
           (((g << 2) | (g >> 4)) << 8) |
           ((b << 3) | (b >> 2));
}

static uint32_t mix_rgb(uint32_t a, uint32_t b, uint32_t weight)
{
    uint32_t inverse = 256u - weight;
    uint32_t rb = ((((a & 0x00ff00ffu) * inverse) +
                    ((b & 0x00ff00ffu) * weight)) >> 8) & 0x00ff00ffu;
    uint32_t g = ((((a & 0x0000ff00u) * inverse) +
                   ((b & 0x0000ff00u) * weight)) >> 8) & 0x0000ff00u;
    return rb | g;
}

static unsigned sample_axis(int coordinate, unsigned limit, unsigned *fraction)
{
    if (coordinate <= 0) {
        *fraction = 0;
        return 0;
    }
    if ((uint32_t)coordinate >= (limit - 1u) * 65536u) {
        *fraction = 0;
        return limit - 1u;
    }
    *fraction = ((uint32_t)coordinate >> 8) & 255u;
    return (unsigned)coordinate >> 16;
}

static void scale_cover(const uint16_t *source, unsigned sw, unsigned sh,
                        uint32_t *dest, unsigned dw, unsigned dh)
{
    uint32_t step = sw * dh > sh * dw ? (sh << 16) / dh : (sw << 16) / dw;
    int start_x = (int)(((sw << 16) - step * dw) / 2u + step / 2u) - 32768;
    int start_y = (int)(((sh << 16) - step * dh) / 2u + step / 2u) - 32768;
    int sy = start_y;

    for (unsigned y = 0; y < dh; ++y, sy += (int)step) {
        unsigned fy;
        unsigned y0 = sample_axis(sy, sh, &fy);
        unsigned y1 = y0 + (y0 + 1u < sh ? 1u : 0u);
        const uint16_t *top = source + y0 * sw;
        const uint16_t *bottom = source + y1 * sw;
        int sx = start_x;

        for (unsigned x = 0; x < dw; ++x, sx += (int)step) {
            unsigned fx;
            unsigned x0 = sample_axis(sx, sw, &fx);
            unsigned x1 = x0 + (x0 + 1u < sw ? 1u : 0u);
            uint32_t a = rgb565(top[x0]);
            if (fx)
                a = mix_rgb(a, rgb565(top[x1]), fx);
            if (fy) {
                uint32_t b = rgb565(bottom[x0]);
                if (fx)
                    b = mix_rgb(b, rgb565(bottom[x1]), fx);
                a = mix_rgb(a, b, fy);
            }
            *dest++ = a;
        }
    }
}

static uint32_t gradient_row(unsigned y, unsigned h)
{
    unsigned blend = h > 1u ? y * 256u / (h - 1u) : 0u;
    return mix_rgb(0x223653u, 0x09111fu, blend);
}

static void fallback_backdrop(void)
{
    if (!backdrop)
        return;
    uint32_t *p = backdrop;
    for (int y = 0; y < screen_height; ++y) {
        uint32_t rgb = gradient_row((unsigned)y, (unsigned)screen_height);
        for (int x = 0; x < screen_width; ++x)
            *p++ = rgb;
    }
}

static bool load_image(uint32_t header_lba)
{
    uint32_t pixels_lba = header_lba + 1u;
    if (!ata_present(0))
        return false;
    uint32_t disk_size = ata_sector_count(0);
    if (disk_size <= pixels_lba)
        return false;
    uint8_t header[HELLOS_ATA_SECTOR_SIZE] __attribute__((aligned(2)));
    if (!ata_read_sectors(0, header_lba, 1, header))
        return false;

    const char magic[] = "HELLOWP1";
    for (unsigned i = 0; i < sizeof(magic) - 1u; ++i)
        if (header[i] != (uint8_t)magic[i])
            return false;

    uint32_t sw = read_le32(header + 8);
    uint32_t sh = read_le32(header + 12);
    uint32_t bytes = read_le32(header + 16);
    uint32_t crc = read_le32(header + 20);
    if (!sw || sw > MAX_WIDTH || !sh || sh > MAX_HEIGHT || bytes != sw * sh * 2u)
        return false;

    uint32_t sectors = (bytes + HELLOS_ATA_SECTOR_SIZE - 1u) / HELLOS_ATA_SECTOR_SIZE;
    if (sectors > disk_size - pixels_lba)
        return false;
    uint32_t pages = (sectors * HELLOS_ATA_SECTOR_SIZE + HELLOS_PAGE_SIZE - 1u) / HELLOS_PAGE_SIZE;
    uint16_t *pixels = memory_alloc_pages(pages);
    if (!pixels)
        return false;

    bool ok = true;
    for (uint32_t done = 0; done < sectors;) {
        uint32_t remaining = sectors - done;
        uint8_t count = (uint8_t)(remaining > 64u ? 64u : remaining);
        uint8_t *dest = (uint8_t *)pixels + done * HELLOS_ATA_SECTOR_SIZE;
        if (!ata_read_sectors(0, pixels_lba + done, count, dest)) {
            ok = false;
            break;
        }
        done += count;
    }

    if (ok && image_crc32(pixels, bytes) != crc)
        ok = false;
    if (ok)
        scale_cover(pixels, sw, sh, backdrop, (unsigned)screen_width, (unsigned)screen_height);
    memory_free_pages(pixels, pages);
    return ok;
}

bool wallpaper_init(void)
{
    if (backdrop)
        return image_loaded;
    if (!fb_available())
        return false;
    screen_width = fb_width();
    screen_height = fb_height();
    if (screen_width <= 0 || screen_height <= 0 || screen_width > 4096 || screen_height > 4096)
        return false;

    uint32_t bytes = (uint32_t)screen_width * (uint32_t)screen_height * 4u;
    uint32_t pages = (bytes + HELLOS_PAGE_SIZE - 1u) / HELLOS_PAGE_SIZE;
    backdrop = memory_alloc_pages(pages);
    if (!backdrop)
        return false;

    WallpaperTheme desired = WALLPAPER_AUTUMN;
    const char *saved = ramfs_get(config_name);
    if (saved && saved[0] && !saved[1]) {
        if (saved[0] == '1') desired = WALLPAPER_GALAXY;
        else if (saved[0] == '2') desired = WALLPAPER_GRADIENT;
    }
    if (!wallpaper_select(desired) &&
        !wallpaper_select(WALLPAPER_AUTUMN) &&
        !wallpaper_select(WALLPAPER_GALAXY))
        wallpaper_select(WALLPAPER_GRADIENT);
    return image_loaded;
}

WallpaperTheme wallpaper_current(void)
{
    return current;
}

bool wallpaper_select(WallpaperTheme theme)
{
    if (!backdrop)
        return false;
    if (theme == WALLPAPER_GRADIENT) {
        fallback_backdrop();
        image_loaded = false;
    } else {
        if (theme != WALLPAPER_AUTUMN && theme != WALLPAPER_GALAXY)
            return false;
        if (theme == current && image_loaded)
            return true;
        if (!load_image(theme == WALLPAPER_AUTUMN ? AUTUMN_LBA : GALAXY_LBA))
            return false;
        image_loaded = true;
    }
    current = theme;
    return true;
}

bool wallpaper_save_selection(void)
{
    if (!ramfs_persistent())
        return false;
    char value[] = { (char)('0' + current), '\0' };
    const char *saved = ramfs_get(config_name);
    if (saved && saved[0] == value[0] && !saved[1])
        return true;
    return ramfs_write(config_name, value);
}

bool wallpaper_available(void)
{
    return image_loaded;
}

void wallpaper_draw(void)
{
    if (!fb_available())
        return;
    if (backdrop) {
        fb_blit_rgb32(backdrop, screen_width, screen_height);
        return;
    }
    int w = fb_width(), h = fb_height();
    for (int y = 0; y < h; ++y)
        fb_rect(0, y, w, 1, gradient_row((unsigned)y, (unsigned)h));
}
