#include <hellos/memory.h>
#include <stddef.h>

#define E820_MAX 32u
#define FIRST_MANAGED 0x100000u
#define PAGE_COUNT (HELLOS_MEMORY_LIMIT / HELLOS_PAGE_SIZE)
#define FIRST_PAGE (FIRST_MANAGED / HELLOS_PAGE_SIZE)

struct __attribute__((packed)) e820_entry {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t attributes;
};
_Static_assert(sizeof(struct e820_entry) == 24, "boot memory map ABI");

enum page_state { UNUSABLE, FREE, HEAD, TAIL };
static uint8_t states[PAGE_COUNT / 4u];
static uint32_t total_pages, free_pages, first_free;
static bool initialized;

static unsigned state_at(uint32_t page)
{
    return (states[page >> 2] >> ((page & 3u) * 2u)) & 3u;
}

static void set_state(uint32_t page, unsigned state)
{
    unsigned shift = (page & 3u) * 2u;
    states[page >> 2] = (uint8_t)((states[page >> 2] & ~(3u << shift)) | (state << shift));
}

static void advance_hint(void)
{
    while (first_free < PAGE_COUNT && state_at(first_free) != FREE)
        ++first_free;
}

static void initialize_map(const volatile struct e820_entry *map, uint32_t count)
{
    for (size_t i = 0; i < sizeof(states); ++i)
        states[i] = 0;
    total_pages = 0;
    free_pages = 0;
    first_free = PAGE_COUNT;
    if (count > E820_MAX)
        return;

    /* Unknown, reserved and nonvolatile ranges override usable ranges regardless of ordering. */
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t attr = map[i].attributes;
            bool usable = map[i].type == 1u && !(attr & 2u);
            uint64_t base = map[i].base;
            uint64_t len = map[i].length;
            if (!(attr & 1u) || usable != (pass == 0) || !len || base >= HELLOS_MEMORY_LIMIT)
                continue;
            uint32_t lo = (uint32_t)base;
            uint32_t hi = len >= HELLOS_MEMORY_LIMIT - lo ? HELLOS_MEMORY_LIMIT : lo + (uint32_t)len;
            if (hi <= FIRST_MANAGED)
                continue;
            if (lo < FIRST_MANAGED)
                lo = FIRST_MANAGED;
            uint32_t begin = (lo + (usable ? HELLOS_PAGE_SIZE - 1u : 0u)) / HELLOS_PAGE_SIZE;
            uint32_t end = (hi + (usable ? 0u : HELLOS_PAGE_SIZE - 1u)) / HELLOS_PAGE_SIZE;
            for (uint32_t p = begin; p < end; ++p)
                set_state(p, usable ? FREE : UNUSABLE);
        }
    }
    for (uint32_t p = FIRST_PAGE; p < PAGE_COUNT; ++p)
        if (state_at(p) == FREE)
            ++total_pages;
    free_pages = total_pages;
    first_free = FIRST_PAGE;
    advance_hint();
}

void memory_init(void)
{
    if (initialized)
        return;
    initialized = true;
    const volatile uint32_t *count = (const volatile uint32_t *)(uintptr_t)0x5000u;
    const volatile struct e820_entry *map = (const volatile struct e820_entry *)(uintptr_t)0x5004u;
    initialize_map(map, *count);
}

uint32_t memory_total_kib(void) { return total_pages * (HELLOS_PAGE_SIZE / 1024u); }
uint32_t memory_free_kib(void) { return free_pages * (HELLOS_PAGE_SIZE / 1024u); }

void *memory_alloc_pages(uint32_t pages)
{
    if (!pages || pages > free_pages)
        return NULL;
    uint32_t run = 0;
    for (uint32_t p = first_free; p < PAGE_COUNT; ++p) {
        if (state_at(p) != FREE) {
            run = 0;
            continue;
        }
        if (++run != pages)
            continue;
        uint32_t start = p + 1u - pages;
        set_state(start, HEAD);
        for (uint32_t tail = start + 1u; tail <= p; ++tail)
            set_state(tail, TAIL);
        free_pages -= pages;
        if (start == first_free)
            advance_hint();
        return (void *)(uintptr_t)(start * HELLOS_PAGE_SIZE);
    }
    return NULL;
}

bool memory_free_pages(void *ptr, uint32_t pages)
{
    uintptr_t addr = (uintptr_t)ptr;
    if (!pages || addr < FIRST_MANAGED || addr >= HELLOS_MEMORY_LIMIT || addr % HELLOS_PAGE_SIZE)
        return false;
    uint32_t start = (uint32_t)addr / HELLOS_PAGE_SIZE;
    if (pages > PAGE_COUNT - start || state_at(start) != HEAD)
        return false;
    uint32_t end = start + pages;
    for (uint32_t p = start + 1u; p < end; ++p)
        if (state_at(p) != TAIL)
            return false;
    if (end < PAGE_COUNT && state_at(end) == TAIL)
        return false;
    for (uint32_t p = start; p < end; ++p)
        set_state(p, FREE);
    free_pages += pages;
    if (start < first_free)
        first_free = start;
    return true;
}

bool memory_selftest(void)
{
    uint32_t before = free_pages;
    uint32_t *pair = memory_alloc_pages(2);
    if (!pair)
        return false;
    uint32_t *guard = memory_alloc_pages(1);
    if (!guard) {
        memory_free_pages(pair, 2);
        return false;
    }

    volatile uint32_t *a = pair, *b = guard;
    const uint32_t words = HELLOS_PAGE_SIZE / sizeof(uint32_t);
    for (uint32_t i = 0; i < 2u * words; ++i)
        a[i] = 0x49733120u ^ i;
    for (uint32_t i = 0; i < words; ++i)
        b[i] = 0xD005C0DEu ^ i;
    bool ok = (before - free_pages == 3u);
    for (uint32_t i = 0; i < 2u * words; ++i)
        if (a[i] != (0x49733120u ^ i)) ok = false;

    if (memory_free_pages(pair + words, 1) || memory_free_pages(pair, 1) ||
        memory_free_pages(pair, 3) || memory_free_pages(pair + 1, 2))
        ok = false;
    if (!memory_free_pages(pair, 2) || memory_free_pages(pair, 2))
        ok = false;
    uint32_t *again = memory_alloc_pages(2);
    if (!again || again != pair)
        ok = false;
    if (again) {
        volatile uint32_t *fresh = again;
        for (uint32_t i = 0; i < 2u * words; ++i)
            fresh[i] = 0xF5A5F5A5u;
        if (!memory_free_pages(again, 2)) ok = false;
    }
    for (uint32_t i = 0; i < words; ++i)
        if (b[i] != (0xD005C0DEu ^ i)) ok = false;
    if (!memory_free_pages(guard, 1)) ok = false;
    return ok && before == free_pages;
}
