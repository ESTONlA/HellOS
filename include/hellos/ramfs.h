#ifndef HELLOS_RAMFS_H
#define HELLOS_RAMFS_H

#include <stdbool.h>
#include <stdint.h>

#define RAMFS_MAX_FILES 24u
#define RAMFS_NAME_MAX 31u
#define RAMFS_TEXT_MAX 1023u

typedef enum {
    RAMFS_OK,
    RAMFS_BAD_NAME,
    RAMFS_BAD_CONTENT,
    RAMFS_TOO_LARGE,
    RAMFS_FULL,
    RAMFS_NOT_FOUND,
    RAMFS_BAD_INDEX,
    RAMFS_IO_ERROR,
    RAMFS_READ_ONLY
} ramfs_status;

void ramfs_init(void);
/* True only while a verified disk is mounted and commits are allowed. */
bool ramfs_persistent(void);
const char *ramfs_storage_status(void);
uint32_t ramfs_count(void);
const char *ramfs_name_at(uint32_t index);
const char *ramfs_get(const char *name);
uint32_t ramfs_size(const char *name);
bool ramfs_write(const char *name, const char *content);
bool ramfs_remove(const char *name);
ramfs_status ramfs_last_error(void);
const char *ramfs_error_string(void);
bool ramfs_selftest(void);

#endif
