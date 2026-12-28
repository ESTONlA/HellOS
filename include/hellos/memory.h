#ifndef HELLOS_MEMORY_H
#define HELLOS_MEMORY_H

#include <stdbool.h>
#include <stdint.h>

#define HELLOS_PAGE_SIZE 4096u
#define HELLOS_MEMORY_LIMIT (256u * 1024u * 1024u)

void memory_init(void);
/* Managed, page-aligned RAM only; excludes reservations and RAM beyond the cap. */
uint32_t memory_total_kib(void);
uint32_t memory_free_kib(void);
/* Foreground kernel API: free exactly the extent returned by alloc_pages. */
void *memory_alloc_pages(uint32_t pages);
bool memory_free_pages(void *ptr, uint32_t pages);
bool memory_selftest(void);

#endif
