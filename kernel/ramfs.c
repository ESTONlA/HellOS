#include "hellos/ramfs.h"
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

void ramfs_init(void) {
    reset(&root);
    store(&root, "readme.txt",
          "This is the HellOS RAM drive. Files you write here live only until reset.\n"
          "Type help for shell commands.");
    store(&root, "about.txt",
          "HellOS is a freestanding 32-bit operating system for x86 virtual machines.");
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

bool ramfs_write(const char *name, const char *content) {
    return store(&root, name, content);
}

bool ramfs_remove(const char *name) {
    return erase(&root, name);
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
        case RAMFS_FULL: return "RAM drive is full";
        case RAMFS_NOT_FOUND: return "file not found";
        case RAMFS_BAD_INDEX: return "file index out of range";
    }
    return "unknown RAM drive error";
}

bool ramfs_selftest(void) {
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
