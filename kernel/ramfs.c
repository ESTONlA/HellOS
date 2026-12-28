#include "hellos/ramfs.h"
#include "hellos/ata.h"
#include <stddef.h>

typedef struct {
    char name[RAMFS_NAME_MAX + 1u];
    char text[RAMFS_TEXT_MAX + 1u];
    uint16_t size;
} file_entry;

typedef struct {
    file_entry *files;
    uint32_t capacity;
    ramfs_status status;
} volume;

static file_entry storage[RAMFS_MAX_FILES];
static volume root = {storage, RAMFS_MAX_FILES, RAMFS_OK};
_Static_assert(sizeof(storage) <= 32u * 1024u, "RAMFS exceeds the kernel memory budget");


#define SECTOR_BYTES 512u
#define BANK_SECTORS 64u
#define PAYLOAD_SECTORS (BANK_SECTORS - 1u)
#define PAYLOAD_BYTES (PAYLOAD_SECTORS * SECTOR_BYTES)
#define FORMAT_MAGIC 0x31534648u
#define FORMAT_VERSION 1u
#define RECORD_BYTES (RAMFS_NAME_MAX + 1u + 2u + RAMFS_TEXT_MAX + 1u)
#define RECORD_DATA_OFFSET (RAMFS_NAME_MAX + 1u + 2u)
#define RECORD_USED_BYTES (RAMFS_MAX_FILES * RECORD_BYTES)

_Static_assert(RECORD_USED_BYTES <= PAYLOAD_BYTES, "RAMFS disk bank is too small");

typedef enum {
    STORAGE_VOLATILE, STORAGE_WRITABLE, STORAGE_CORRUPT, STORAGE_IO, STORAGE_AMBIGUOUS
} storage_mode;

typedef enum { BANK_BLANK, BANK_INVALID, BANK_IO, BANK_VALID } bank_state;
typedef struct {
    bank_state state;
    uint32_t generation;
    uint32_t crc;
} bank_info;

static file_entry pending_files[RAMFS_MAX_FILES];
static uint8_t payload[PAYLOAD_BYTES];
static uint8_t header[SECTOR_BYTES];
static storage_mode mounted_mode;
static int active_bank = -1;
static uint32_t active_generation;

static uint32_t bounded_length(const char *s, uint32_t limit) {
    uint32_t n = 0;
    while (n <= limit && s[n] != '\0') {
        ++n;
    }
    return n;
}

static bool same_text(const char *a, const char *b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static void copy_text(char *dst, const char *src, uint32_t length) {
    for (uint32_t i = 0; i < length; ++i) {
        dst[i] = src[i];
    }
    dst[length] = '\0';
}

static bool valid_name(const char *s) {
    if (!s || !*s) {
        return false;
    }
    uint32_t n = bounded_length(s, RAMFS_NAME_MAX);
    if (n > RAMFS_NAME_MAX || (n == 1 && s[0] == '.') ||
        (n == 2 && s[0] == '.' && s[1] == '.')) {
        return false;
    }
    for (uint32_t i = 0; i < n; ++i) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

static file_entry *lookup(volume *v, const char *name) {
    if (!valid_name(name)) {
        v->status = RAMFS_BAD_NAME;
        return NULL;
    }
    for (uint32_t i = 0; i < v->capacity; ++i) {
        file_entry *f = &v->files[i];
        if (f->name[0] && same_text(f->name, name)) {
            v->status = RAMFS_OK;
            return f;
        }
    }
    v->status = RAMFS_NOT_FOUND;
    return NULL;
}

static void reset(volume *v) {
    for (uint32_t i = 0; i < v->capacity; ++i) {
        v->files[i].name[0] = '\0';
        v->files[i].text[0] = '\0';
        v->files[i].size = 0;
    }
    v->status = RAMFS_OK;
}

static bool store(volume *v, const char *name, const char *content) {
    file_entry *f = lookup(v, name);
    if (v->status == RAMFS_BAD_NAME) {
        return false;
    }
    if (!content) {
        v->status = RAMFS_BAD_CONTENT;
        return false;
    }
    uint32_t n = bounded_length(content, RAMFS_TEXT_MAX);
    if (n > RAMFS_TEXT_MAX) {
        v->status = RAMFS_TOO_LARGE;
        return false;
    }
    if (!f) {
        for (uint32_t i = 0; i < v->capacity; ++i) {
            if (!v->files[i].name[0]) {
                f = &v->files[i];
                break;
            }
        }
        if (!f) {
            v->status = RAMFS_FULL;
            return false;
        }
        copy_text(f->name, name, bounded_length(name, RAMFS_NAME_MAX));
    }
    copy_text(f->text, content, n);
    f->size = (uint16_t)n;
    v->status = RAMFS_OK;
    return true;
}

static bool erase(volume *v, const char *name) {
    file_entry *f = lookup(v, name);
    if (!f) {
        return false;
    }
    f->name[0] = '\0';
    f->text[0] = '\0';
    f->size = 0;
    return true;
}

static file_entry *entry_at(volume *v, uint32_t index) {
    for (uint32_t i = 0; i < v->capacity; ++i) {
        if (v->files[i].name[0]) {
            if (index == 0) {
                v->status = RAMFS_OK;
                return &v->files[i];
            }
            --index;
        }
    }
    v->status = RAMFS_BAD_INDEX;
    return NULL;
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_u32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(value >> (i * 8));
    }
}

static void clear_bytes(uint8_t *p, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        p[i] = 0;
    }
}

static bool all_zero(const uint8_t *p, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (p[i]) return false;
    }
    return true;
}

static uint32_t crc32(const uint8_t *p, size_t count) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < count; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void copy_files(file_entry *to, const file_entry *from) {
    for (uint32_t i = 0; i < RAMFS_MAX_FILES; ++i) to[i] = from[i];
}

/* Size and byte offsets are independent of compiler structure packing. */
static void encode_files(const file_entry *files) {
    clear_bytes(payload, sizeof(payload));
    for (uint32_t i = 0; i < RAMFS_MAX_FILES; ++i) {
        const file_entry *f = &files[i];
        if (!f->name[0]) continue;
        uint8_t *rec = payload + i * RECORD_BYTES;
        uint32_t len = bounded_length(f->name, RAMFS_NAME_MAX);
        for (uint32_t j = 0; j < len; ++j) rec[j] = (uint8_t)f->name[j];
        rec[RAMFS_NAME_MAX + 1u] = (uint8_t)f->size;
        rec[RAMFS_NAME_MAX + 2u] = (uint8_t)(f->size >> 8);
        for (uint32_t j = 0; j < f->size; ++j) {
            rec[RECORD_DATA_OFFSET + j] = (uint8_t)f->text[j];
        }
    }
}

static bool decode_files(file_entry *files) {
    if (!all_zero(payload + RECORD_USED_BYTES, PAYLOAD_BYTES - RECORD_USED_BYTES)) {
        return false;
    }
    for (uint32_t i = 0; i < RAMFS_MAX_FILES; ++i) {
        const uint8_t *rec = payload + i * RECORD_BYTES;
        file_entry *f = &files[i];
        f->name[0] = f->text[0] = '\0';
        f->size = 0;
        if (!rec[0]) {
            if (!all_zero(rec, RECORD_BYTES)) return false;
            continue;
        }
        const char *name = (const char *)rec;
        const char *text = (const char *)(rec + RECORD_DATA_OFFSET);
        uint32_t len = bounded_length(name, RAMFS_NAME_MAX);
        uint32_t size = (uint32_t)rec[RAMFS_NAME_MAX + 1u] |
                        (uint32_t)rec[RAMFS_NAME_MAX + 2u] << 8;
        if (!valid_name(name) || len > RAMFS_NAME_MAX || size > RAMFS_TEXT_MAX ||
            bounded_length(text, RAMFS_TEXT_MAX) != size ||
            !all_zero(rec + len, RAMFS_NAME_MAX + 1u - len) ||
            !all_zero(rec + RECORD_DATA_OFFSET + size, RAMFS_TEXT_MAX + 1u - size)) {
            return false;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (files[j].name[0] && same_text(files[j].name, name)) return false;
        }
        copy_text(f->name, name, len);
        copy_text(f->text, text, size);
        f->size = (uint16_t)size;
    }
    return true;
}

static uint32_t bank_lba(unsigned bank) {
    return 1u + bank * BANK_SECTORS;
}

static bank_info read_bank(unsigned bank, file_entry *files) {
    bank_info info = { BANK_IO, 0, 0 };
    uint32_t lba = bank_lba(bank);
    if (!ata_read_sectors(1, lba, 1, header)) return info;
    if (all_zero(header, sizeof(header))) {
        info.state = BANK_BLANK;
        return info;
    }
    info.state = BANK_INVALID;
    if (get_u32(header) != FORMAT_MAGIC ||
        get_u32(header + 4) != FORMAT_VERSION ||
        get_u32(header + 12) != PAYLOAD_BYTES ||
        get_u32(header + 24) != bank ||
        !all_zero(header + 28, SECTOR_BYTES - 28u)) return info;

    uint32_t stored_crc = get_u32(header + 20);
    put_u32(header + 20, 0);
    if (crc32(header, sizeof(header)) != stored_crc) return info;

    info.generation = get_u32(header + 8);
    info.crc = get_u32(header + 16);
    if (!ata_read_sectors(1, lba + 1u, PAYLOAD_SECTORS, payload)) {
        info.state = BANK_IO;
        return info;
    }
    if (crc32(payload, sizeof(payload)) != info.crc || !decode_files(files)) return info;
    info.state = BANK_VALID;
    return info;
}

static void encode_header(unsigned bank, uint32_t generation) {
    clear_bytes(header, sizeof(header));
    put_u32(header, FORMAT_MAGIC);
    put_u32(header + 4, FORMAT_VERSION);
    put_u32(header + 8, generation);
    put_u32(header + 12, PAYLOAD_BYTES);
    put_u32(header + 16, crc32(payload, sizeof(payload)));
    put_u32(header + 24, bank);
    put_u32(header + 20, crc32(header, sizeof(header)));
}

/* The previous bank is not touched. The new header is the commit record. */
static bool commit_files(const file_entry *files) {
    unsigned bank = active_bank == 0 ? 1u : 0u;
    uint32_t next_generation = active_generation + 1u;
    uint32_t lba = bank_lba(bank);
    encode_files(files);
    encode_header(bank, next_generation);
    if (!ata_data_allowed() ||
        !ata_write_data_sectors(lba + 1u, PAYLOAD_SECTORS, payload) ||
        !ata_flush_data() ||
        !ata_write_data_sectors(lba, 1, header) ||
        !ata_flush_data()) {
        mounted_mode = STORAGE_IO;
        root.status = RAMFS_IO_ERROR;
        return false;
    }
    active_bank = (int)bank;
    active_generation = next_generation;
    return true;
}

static void seed(const char *readme) {
    reset(&root);
    store(&root, "readme.txt", readme);
    store(&root, "about.txt",
          "HellOS is a freestanding 32-bit operating system for x86 virtual machines.");
}

void ramfs_init(void) {
    reset(&root);
    active_bank = -1;
    active_generation = 0;
    mounted_mode = STORAGE_VOLATILE;
    if (!ata_data_allowed()) {
        seed("This is the HellOS RAM drive. Files written here live only until reset.\n"
             "Attach the dedicated HellOS data disk to save files permanently. Type help for commands.");
        return;
    }

    bank_info a = read_bank(0, storage);
    bank_info b = read_bank(1, pending_files);
    if (a.state == BANK_VALID || b.state == BANK_VALID) {
        bool choose_b = a.state != BANK_VALID;
        mounted_mode = a.state == BANK_IO || b.state == BANK_IO ? STORAGE_IO : STORAGE_WRITABLE;
        if (a.state == BANK_VALID && b.state == BANK_VALID) {
            uint32_t diff = b.generation - a.generation;
            if (diff == 0x80000000u || (!diff && a.crc != b.crc)) {
                mounted_mode = STORAGE_AMBIGUOUS;
            } else {
                choose_b = diff != 0 && diff < 0x80000000u;
            }
        }
        if (choose_b) {
            copy_files(storage, pending_files);
            active_bank = 1;
            active_generation = b.generation;
        } else {
            active_bank = 0;
            active_generation = a.generation;
        }
        root.status = RAMFS_OK;
        return;
    }

    if (a.state == BANK_BLANK && b.state == BANK_BLANK) {
        seed("Welcome to the HellOS data drive. Files survive reboot while this disk is writable.\n"
             "Type help for shell commands.");
        mounted_mode = STORAGE_WRITABLE;
        commit_files(storage);
        return;
    }

    mounted_mode = a.state == BANK_IO || b.state == BANK_IO ? STORAGE_IO : STORAGE_CORRUPT;
    seed("The dedicated data disk could not be mounted safely.\n"
         "These are read-only recovery notes. No disk contents have been erased.");
}

bool ramfs_persistent(void) {
    return mounted_mode == STORAGE_WRITABLE;
}

const char *ramfs_storage_status(void) {
    switch (mounted_mode) {
        case STORAGE_WRITABLE: return "Persistent data disk";
        case STORAGE_CORRUPT: return "Read-only: data disk corrupt";
        case STORAGE_IO: return "Read-only: disk I/O failed";
        case STORAGE_AMBIGUOUS: return "Read-only: ambiguous data banks";
        default: return "Volatile RAM only";
    }
}

uint32_t ramfs_count(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < root.capacity; ++i) {
        if (root.files[i].name[0]) {
            ++count;
        }
    }
    root.status = RAMFS_OK;
    return count;
}

const char *ramfs_name_at(uint32_t index) {
    file_entry *f = entry_at(&root, index);
    return f ? f->name : NULL;
}

const char *ramfs_get(const char *name) {
    file_entry *f = lookup(&root, name);
    return f ? f->text : NULL;
}

uint32_t ramfs_size(const char *name) {
    file_entry *f = lookup(&root, name);
    return f ? f->size : 0;
}

static bool apply_change(const volume *staged) {
    if (mounted_mode == STORAGE_WRITABLE) {
        if (!commit_files(staged->files)) return false;
    } else if (mounted_mode != STORAGE_VOLATILE) {
        root.status = RAMFS_READ_ONLY;
        return false;
    }
    copy_files(storage, staged->files);
    root.status = RAMFS_OK;
    return true;
}

bool ramfs_write(const char *name, const char *content) {
    copy_files(pending_files, storage);
    volume staged = { pending_files, RAMFS_MAX_FILES, RAMFS_OK };
    if (!store(&staged, name, content)) {
        root.status = staged.status;
        return false;
    }
    return apply_change(&staged);
}

bool ramfs_remove(const char *name) {
    copy_files(pending_files, storage);
    volume staged = { pending_files, RAMFS_MAX_FILES, RAMFS_OK };
    if (!erase(&staged, name)) {
        root.status = staged.status;
        return false;
    }
    return apply_change(&staged);
}

ramfs_status ramfs_last_error(void) {
    return root.status;
}

const char *ramfs_error_string(void) {
    switch (root.status) {
        case RAMFS_OK: return "ok";
        case RAMFS_BAD_NAME: return "use a flat filename of 1-31 letters, digits, dots, underscores or hyphens";
        case RAMFS_BAD_CONTENT: return "missing file contents";
        case RAMFS_TOO_LARGE: return "file exceeds 1023 bytes";
        case RAMFS_FULL: return "file drive is full";
        case RAMFS_NOT_FOUND: return "file not found";
        case RAMFS_BAD_INDEX: return "file index out of range";
        case RAMFS_IO_ERROR: return "disk commit failed; changes not saved";
        case RAMFS_READ_ONLY: return "data disk is read-only";
    }
    return "unknown filesystem error";
}

bool ramfs_selftest(void) {
    if (crc32((const uint8_t *)"123456789", 9) != 0xcbf43926u) return false;
    file_entry sample[2];
    volume scratch = {sample, 2, RAMFS_OK};
    reset(&scratch);
    if (!store(&scratch, "note", "first draft") || !store(&scratch, "B", "")) {
        return false;
    }
    if (store(&scratch, "extra", "too many") || scratch.status != RAMFS_FULL) {
        return false;
    }
    if (!store(&scratch, "note", "second draft")) {
        return false;
    }
    file_entry *note = lookup(&scratch, "note");
    if (!note || note->size != 12 || !same_text(note->text, "second draft")) {
        return false;
    }
    if (erase(&scratch, "../note") || scratch.status != RAMFS_BAD_NAME ||
        !erase(&scratch, "note") || lookup(&scratch, "note")) {
        return false;
    }
    file_entry *first = entry_at(&scratch, 0);
    return first && same_text(first->name, "B") && !entry_at(&scratch, 1) &&
           store(&scratch, "new", "space reused");
}
