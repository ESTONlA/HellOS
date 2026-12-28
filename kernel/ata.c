#include <hellos/ata.h>
#include <hellos/io.h>
#include <stddef.h>

enum {
    ATA_DATA = 0x1f0, ATA_FEATURES = 0x1f1,
    ATA_COUNT = 0x1f2, ATA_LBA0 = 0x1f3, ATA_LBA1 = 0x1f4,
    ATA_LBA2 = 0x1f5, ATA_DRIVE = 0x1f6, ATA_STATUS = 0x1f7,
    ATA_COMMAND = 0x1f7, ATA_CONTROL = 0x3f6, ATA_ALT_STATUS = 0x3f6,

    ATA_ERR = 0x01, ATA_DRQ = 0x08, ATA_DF = 0x20, ATA_BSY = 0x80,
    ATA_NIEN = 0x02,
    ATA_READ = 0x20, ATA_WRITE = 0x30, ATA_IDENTIFY = 0xec,
    ATA_FLUSH = 0xe7,
    ATA_POLL_LIMIT = 500000u,
    ATA_LBA28_SECTORS = 0x10000000u
};

typedef struct {
    uint32_t sectors;
    bool present;
    bool exact_data_size;
} AtaDisk;

static AtaDisk disks[2];

static void settle(void) {
    for (unsigned i = 0; i < 4; ++i)
        (void)inb(ATA_ALT_STATUS);
}

/* An absent selected device may float while the other device is present. */
static bool wait_selectable(void) {
    for (unsigned i = 0; i < ATA_POLL_LIMIT; ++i) {
        uint8_t status = inb(ATA_ALT_STATUS);
        if (status == 0 || status == 0xff || !(status & (ATA_BSY | ATA_DRQ)))
            return true;
    }
    return false;
}

static bool wait_selected(void) {
    for (unsigned i = 0; i < ATA_POLL_LIMIT; ++i) {
        uint8_t status = inb(ATA_ALT_STATUS);
        if (status == 0 || status == 0xff) return false;
        if (!(status & (ATA_BSY | ATA_DRQ))) return true;
    }
    return false;
}

static bool select_drive(uint8_t value) {
    if (!wait_selectable()) return false;
    outb(ATA_DRIVE, value);
    outb(ATA_CONTROL, ATA_NIEN);
    settle();
    return wait_selected();
}

static bool wait_data(void) {
    for (unsigned i = 0; i < ATA_POLL_LIMIT; ++i) {
        uint8_t status = inb(ATA_ALT_STATUS);
        if (status == 0 || status == 0xff) return false;
        if (status & ATA_BSY) continue;
        if (status & (ATA_ERR | ATA_DF)) return false;
        if (status & ATA_DRQ) return true;
    }
    return false;
}

static bool wait_complete(void) {
    for (unsigned i = 0; i < ATA_POLL_LIMIT; ++i) {
        uint8_t status = inb(ATA_ALT_STATUS);
        if (status == 0 || status == 0xff) return false;
        if (status & ATA_BSY) continue;
        if (status & (ATA_ERR | ATA_DF)) return false;
        if (!(status & ATA_DRQ)) {
            status = inb(ATA_STATUS);
            return status != 0 && status != 0xff &&
                   !(status & (ATA_BSY | ATA_DRQ | ATA_ERR | ATA_DF));
        }
    }
    return false;
}

static bool probe(uint8_t drive) {
    uint16_t identity[256];
    if (!select_drive((uint8_t)(0xa0u | (drive << 4)))) return false;
    outb(ATA_COUNT, 0);
    outb(ATA_LBA0, 0);
    outb(ATA_LBA1, 0);
    outb(ATA_LBA2, 0);
    outb(ATA_COMMAND, ATA_IDENTIFY);
    settle();
    if (!wait_data() || inb(ATA_LBA1) != 0 || inb(ATA_LBA2) != 0)
        return false;
    for (unsigned i = 0; i < 256; ++i)
        identity[i] = inw(ATA_DATA);
    settle();
    if (!wait_complete()) return false;

    /* Only ATA disks with LBA addressing and 512-byte logical sectors. */
    if ((identity[0] & 0x8000u) || !(identity[49] & 0x0200u)) return false;
    uint16_t logical = identity[106];
    if ((logical & 0xc000u) == 0x4000u && (logical & 0x1000u))
        return false;
    uint32_t count = (uint32_t)identity[60] | ((uint32_t)identity[61] << 16);
    if (!count) return false;

    bool exact = count == HELLOS_ATA_DATA_SECTORS;
    if ((identity[83] & 0xc400u) == 0x4400u) {
        /* Do not accept a small LBA28 count hiding a larger LBA48 device. */
        exact = exact && identity[100] == HELLOS_ATA_DATA_SECTORS &&
                identity[101] == 0 && identity[102] == 0 && identity[103] == 0;
    }
    disks[drive].sectors = count < ATA_LBA28_SECTORS ? count : ATA_LBA28_SECTORS;
    disks[drive].present = true;
    disks[drive].exact_data_size = exact;
    return true;
}

bool ata_init(void) {
    for (unsigned i = 0; i < 2; ++i)
        disks[i] = (AtaDisk){0, false, false};
    outb(ATA_CONTROL, ATA_NIEN);
    (void)probe(0);
    (void)probe(1);
    return disks[0].present || disks[1].present;
}

bool ata_present(uint8_t drive) {
    return drive < 2 && disks[drive].present;
}

uint32_t ata_sector_count(uint8_t drive) {
    return ata_present(drive) ? disks[drive].sectors : 0;
}

static bool sector_range(uint8_t drive, uint32_t lba, uint8_t count) {
    uint32_t sectors = ata_sector_count(drive);
    return count != 0 && lba < sectors && (uint32_t)count <= sectors - lba;
}

static bool begin_transfer(uint8_t drive, uint32_t lba, uint8_t count, uint8_t command) {
    if (!select_drive((uint8_t)(0xe0u | (drive << 4) | ((lba >> 24) & 0x0fu))))
        return false;
    outb(ATA_FEATURES, 0);
    outb(ATA_COUNT, count);
    outb(ATA_LBA0, (uint8_t)lba);
    outb(ATA_LBA1, (uint8_t)(lba >> 8));
    outb(ATA_LBA2, (uint8_t)(lba >> 16));
    outb(ATA_COMMAND, command);
    settle();
    return true;
}

bool ata_read_sectors(uint8_t drive, uint32_t lba, uint8_t count, void *buffer) {
    if (!buffer || !sector_range(drive, lba, count)) return false;
    if (!begin_transfer(drive, lba, count, ATA_READ)) return false;
    uint8_t *bytes = buffer;
    for (unsigned sector = 0; sector < count; ++sector) {
        if (!wait_data()) return false;
        for (unsigned i = 0; i < HELLOS_ATA_SECTOR_SIZE / 2u; ++i) {
            uint16_t word = inw(ATA_DATA);
            *bytes++ = (uint8_t)word;
            *bytes++ = (uint8_t)(word >> 8);
        }
        settle();
    }
    return wait_complete();
}

static uint32_t little_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

bool ata_data_allowed(void) {
    const uint8_t drive = HELLOS_ATA_DATA_DRIVE;
    if (!ata_present(drive) || !disks[drive].exact_data_size ||
        ata_sector_count(drive) != HELLOS_ATA_DATA_SECTORS)
        return false;

    /* Re-read the immutable marker, never authorize writes from cached metadata. */
    uint8_t marker[HELLOS_ATA_SECTOR_SIZE];
    if (!ata_read_sectors(drive, 0, 1, marker)) return false;
    const char magic[] = "HELLOD03";
    for (unsigned i = 0; i < 8; ++i)
        if (marker[i] != (uint8_t)magic[i]) return false;
    return little_u32(marker + 8) == 1u &&
           little_u32(marker + 12) == HELLOS_ATA_DATA_SECTORS;
}

bool ata_write_data_sectors(uint32_t lba, uint8_t count, const void *buffer) {
    const uint8_t drive = HELLOS_ATA_DATA_DRIVE;
    if (!buffer || !count || lba < HELLOS_ATA_DATA_FIRST_LBA ||
        lba > HELLOS_ATA_DATA_LAST_LBA ||
        (uint32_t)count > HELLOS_ATA_DATA_LAST_LBA - lba + 1u ||
        !sector_range(drive, lba, count) || !ata_data_allowed())
        return false;

    if (!begin_transfer(drive, lba, count, ATA_WRITE)) return false;
    const uint8_t *bytes = buffer;
    for (unsigned sector = 0; sector < count; ++sector) {
        if (!wait_data()) return false;
        for (unsigned i = 0; i < HELLOS_ATA_SECTOR_SIZE / 2u; ++i) {
            uint16_t word = (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
            outw(ATA_DATA, word);
            bytes += 2;
        }
        settle();
    }
    return wait_complete();
}

bool ata_flush_data(void) {
    if (!ata_data_allowed() || !select_drive(0xf0u)) return false;
    outb(ATA_COMMAND, ATA_FLUSH);
    settle();
    return wait_complete();
}
