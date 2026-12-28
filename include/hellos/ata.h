#ifndef HELLOS_ATA_H
#define HELLOS_ATA_H

#include <stdbool.h>
#include <stdint.h>

#define HELLOS_ATA_SECTOR_SIZE 512u
#define HELLOS_ATA_DATA_DRIVE 1u
#define HELLOS_ATA_DATA_SECTORS 32768u
#define HELLOS_ATA_DATA_FIRST_LBA 1u
#define HELLOS_ATA_DATA_LAST_LBA 128u

bool ata_init(void);
bool ata_present(uint8_t drive);
uint32_t ata_sector_count(uint8_t drive);
bool ata_read_sectors(uint8_t drive, uint32_t lba, uint8_t count, void *buffer);

/* Only the dedicated, marked primary slave can be written. */
bool ata_data_allowed(void);
bool ata_write_data_sectors(uint32_t lba, uint8_t count, const void *buffer);
bool ata_flush_data(void);

#endif
