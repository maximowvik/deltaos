/* Kernel block layer: device registry over the IDE, AHCI, floppy and
 * software-RAID drivers. The filesystem layer sees one flat
 * array of logical drives; this file owns slot assignment and the DOS
 * drive letters (see block.h). */
#include "fatfs/string.h" /* memcpy without libc headers */
#include "drivers/storage/ata.h"
#include "drivers/storage/ahci.h"
#include "drivers/storage/floppy.h"
#include "raid.h"
#include "block.h"

struct block_device {
    int present;
    int kind;              /* enum block_kind */
    int ahci_atapi;        /* BLOCK_KIND_ATAPI served by AHCI, not IDE */
    unsigned sub;          /* driver-local index */
    uint32_t sectors;
    char model[48];
    char name[8];          /* "sda", "fd0", "md0" */
    char letter;           /* 'A'..'Z' or 0 */
};

static struct block_device devices[BLOCK_DRIVE_COUNT];
static int block_initialized;
static unsigned boot_kind = BLOCK_BOOT_UNKNOWN;
static unsigned boot_number;

static void copy_text(char *dst, unsigned capacity, const char *src)
{
    unsigned i = 0;
    if (!dst || !capacity) return;
    if (!src) src = "";
    while (src[i] && i + 1 < capacity) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

static int ide_read(unsigned sub, uint32_t lba, void *buffer)
{
    return ata_read_sector(sub, lba, buffer);
}
static int ide_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return ata_write_sector(sub, lba, buffer);
}
static int ahci_read(unsigned sub, uint32_t lba, void *buffer)
{
    return ahci_read_sector(sub, lba, buffer);
}
static int ahci_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return ahci_write_sector(sub, lba, buffer);
}
static int floppy_read(unsigned sub, uint32_t lba, void *buffer)
{
    return floppy_read_sector(sub, lba, buffer);
}
static int floppy_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return floppy_write_sector(sub, lba, buffer);
}
static int raid_read(unsigned sub, uint32_t lba, void *buffer)
{
    return raid_read_sector(sub, lba, buffer);
}
static int raid_write(unsigned sub, uint32_t lba, const void *buffer)
{
    return raid_write_sector(sub, lba, buffer);
}

/* ATAPI units are presented in 512-byte units like every other device:
 * one 2048-byte packet read serves four consecutive 512-byte sectors.
 * Single-threaded kernel, so one shared scratch block is enough. */
static uint8_t atapi_sector_buf[2048];

static int atapi_read512(unsigned sub, uint32_t lba, void *buffer)
{
    uint32_t native = lba >> 2;
    unsigned offset = (lba & 3u) * 512u;
    if (!ata_atapi_read_blocks(sub, native, 1, atapi_sector_buf))
        return 0;
    memcpy(buffer, atapi_sector_buf + offset, 512);
    return 1;
}

static int ahci_atapi_read512(unsigned sub, uint32_t lba, void *buffer)
{
    uint32_t native = lba >> 2;
    unsigned offset = (lba & 3u) * 512u;
    if (!ahci_atapi_read_blocks(sub, native, 1, atapi_sector_buf))
        return 0;
    memcpy(buffer, atapi_sector_buf + offset, 512);
    return 1;
}

static int dispatch_read(const struct block_device *dev, uint32_t lba,
                         void *buffer)
{
    switch (dev->kind) {
    case BLOCK_KIND_IDE:    return ide_read(dev->sub, lba, buffer);
    case BLOCK_KIND_SATA:   return ahci_read(dev->sub, lba, buffer);
    case BLOCK_KIND_FLOPPY: return floppy_read(dev->sub, lba, buffer);
    case BLOCK_KIND_RAID:   return raid_read(dev->sub, lba, buffer);
    case BLOCK_KIND_ATAPI:
        return dev->ahci_atapi ? ahci_atapi_read512(dev->sub, lba, buffer)
                               : atapi_read512(dev->sub, lba, buffer);
    default:                return 0;
    }
}

static int dispatch_write(const struct block_device *dev, uint32_t lba,
                          const void *buffer)
{
    switch (dev->kind) {
    case BLOCK_KIND_IDE:    return ide_write(dev->sub, lba, buffer);
    case BLOCK_KIND_SATA:   return ahci_write(dev->sub, lba, buffer);
    case BLOCK_KIND_FLOPPY: return floppy_write(dev->sub, lba, buffer);
    case BLOCK_KIND_RAID:   return raid_write(dev->sub, lba, buffer);
    default:                return 0;
    }
}

static void set_name_sdx(char *dst, unsigned letter_index)
{
    /* sd + letter: index 0 -> sda, 1 -> sdb, ... (wraps after 'z'). */
    dst[0] = 's';
    dst[1] = 'd';
    dst[2] = (char)('a' + (letter_index % 26));
    if (letter_index >= 26) dst[2] = (char)('a' + letter_index / 26 - 1);
    dst[3] = '\0';
    if (letter_index >= 26) { /* sdaa-style two-letter suffixes */
        dst[2] = (char)('a' + (letter_index / 26) - 1);
        dst[3] = (char)('a' + (letter_index % 26));
        dst[4] = '\0';
    }
}

static void assign_letters(void)
{
    unsigned drive;
    char next_hdd = 'C';
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        dev->letter = 0;
        if (!dev->present) continue;
        if (dev->kind == BLOCK_KIND_FLOPPY) {
            dev->letter = (char)('A' + dev->sub);
        } else if (dev->kind != BLOCK_KIND_ATAPI && next_hdd <= 'Z') {
            /* CD/DVD units stay letterless: addressed by physical
             * drive number (N:/...), disks keep their DOS letters. */
            dev->letter = next_hdd++;
        }
    }
}

int block_register_virtual(int kind, unsigned sub_index, uint32_t sectors,
                           const char *model, const char *name)
{
    unsigned drive;
    if (kind != BLOCK_KIND_RAID) return -1;
    for (drive = BLOCK_RAID_BASE; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (dev->present) continue;
        dev->present = 1;
        dev->kind = kind;
        dev->sub = sub_index;
        dev->sectors = sectors;
        copy_text(dev->model, sizeof(dev->model), model);
        copy_text(dev->name, sizeof(dev->name), name);
        return (int)drive;
    }
    return -1;
}

void block_init(unsigned kind_in, unsigned number_in)
{
    static const unsigned char ide_sd_index[BLOCK_IDE_COUNT] = {
        0, 2, 1, 3 /* sda, sdc, sdb, sdd: historical order */
    };
    unsigned drive, port;

    if (block_initialized) return;
    block_initialized = 1;
    boot_kind = kind_in;
    boot_number = number_in;

    for (drive = 0; drive < BLOCK_IDE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        dev->kind = BLOCK_KIND_IDE;
        dev->sub = drive;
        if (ata_present(drive)) {
            dev->present = 1;
            dev->sectors = ata_sector_count(drive);
            ata_model(drive, dev->model, sizeof(dev->model));
            set_name_sdx(dev->name, ide_sd_index[drive]);
        } else if (ata_is_atapi(drive)) {
            uint32_t blocks = ata_atapi_block_count(drive);
            if (blocks) {
                dev->present = 1;
                dev->kind = BLOCK_KIND_ATAPI;
                /* 512-byte units, like every other device. */
                dev->sectors = blocks * 4u;
                ata_model(drive, dev->model, sizeof(dev->model));
                dev->name[0] = 's'; dev->name[1] = 'r';
                dev->name[2] = (char)('0' + drive); dev->name[3] = '\0';
            }
        }
    }

    ahci_init();
    for (port = 0; port < ahci_count() &&
                  port < BLOCK_AHCI_COUNT; ++port) {
        struct block_device *dev = &devices[BLOCK_AHCI_BASE + port];
        dev->kind = BLOCK_KIND_SATA;
        dev->sub = port;
        if (ahci_present(port)) {
            dev->present = 1;
            dev->sectors = ahci_sector_count(port);
            ahci_model(port, dev->model, sizeof(dev->model));
            set_name_sdx(dev->name, 4 + port); /* after IDE sda..sdd */
        } else if (ahci_is_atapi(port)) {
            uint32_t blocks = ahci_atapi_block_count(port);
            if (blocks) {
                unsigned drive_no = BLOCK_AHCI_BASE + port;
                dev->present = 1;
                dev->kind = BLOCK_KIND_ATAPI;
                dev->ahci_atapi = 1;
                dev->sectors = blocks * 4u; /* present in 512-byte units */
                ahci_model(port, dev->model, sizeof(dev->model));
                dev->name[0] = 's';
                dev->name[1] = 'r';
                if (drive_no < 10) {
                    dev->name[2] = (char)('0' + drive_no);
                    dev->name[3] = '\0';
                } else {
                    dev->name[2] = (char)('0' + drive_no / 10);
                    dev->name[3] = (char)('0' + drive_no % 10);
                    dev->name[4] = '\0';
                }
            }
        }
    }

    for (drive = 0; drive < BLOCK_FLOPPY_COUNT; ++drive) {
        struct block_device *dev = &devices[BLOCK_FLOPPY_BASE + drive];
        dev->kind = BLOCK_KIND_FLOPPY;
        dev->sub = drive;
        if (floppy_present(drive)) {
            dev->present = 1;
            dev->sectors = floppy_sector_count(drive);
            floppy_model(drive, dev->model, sizeof(dev->model));
            dev->name[0] = 'f'; dev->name[1] = 'd';
            dev->name[2] = (char)('0' + drive); dev->name[3] = '\0';
        }
    }

    raid_init(); /* registers virtual arrays into the RAID slots */

    assign_letters();
}

static void ensure_init(void)
{
    if (!block_initialized)
        block_init(BLOCK_BOOT_UNKNOWN, 0);
}

uint32_t block_sector_count(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present) return 0;
    return devices[drive].sectors;
}

int block_present(unsigned drive)
{
    ensure_init();
    return drive < BLOCK_DRIVE_COUNT && devices[drive].present;
}

void block_model(unsigned drive, char *buffer, unsigned capacity)
{
    ensure_init();
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (drive < BLOCK_DRIVE_COUNT && devices[drive].present)
        copy_text(buffer, capacity, devices[drive].model);
}

int block_read(unsigned drive, uint32_t lba, void *buffer)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (lba >= devices[drive].sectors) return 0;
    return dispatch_read(&devices[drive], lba, buffer);
}

int block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (lba >= devices[drive].sectors) return 0;
    return dispatch_write(&devices[drive], lba, buffer);
}

int block_phys_read(unsigned drive, uint32_t lba, void *buffer)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (devices[drive].kind == BLOCK_KIND_RAID) return 0;
    if (lba >= devices[drive].sectors) return 0;
    return dispatch_read(&devices[drive], lba, buffer);
}

int block_phys_write(unsigned drive, uint32_t lba, const void *buffer)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !buffer)
        return 0;
    if (devices[drive].kind == BLOCK_KIND_RAID) return 0;
    if (lba >= devices[drive].sectors) return 0;
    return dispatch_write(&devices[drive], lba, buffer);
}

int block_kind(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT) return BLOCK_KIND_NONE;
    return devices[drive].present ? devices[drive].kind : BLOCK_KIND_NONE;
}

void block_name(unsigned drive, char *buffer, unsigned capacity)
{
    ensure_init();
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (drive < BLOCK_DRIVE_COUNT && devices[drive].present)
        copy_text(buffer, capacity, devices[drive].name);
    else if (drive < BLOCK_DRIVE_COUNT) {
        /* Name even absent devices by slot (idempotent helper). */
        struct block_device *dev = &devices[drive];
        if (dev->kind == BLOCK_KIND_SATA) {
            set_name_sdx(buffer, 4 + dev->sub);
        } else if (dev->kind == BLOCK_KIND_FLOPPY) {
            buffer[0] = 'f'; buffer[1] = 'd';
            buffer[2] = (char)('0' + dev->sub); buffer[3] = '\0';
        } else if (dev->kind == BLOCK_KIND_RAID) {
            copy_text(buffer, capacity, "md?");
        } else if (dev->kind == BLOCK_KIND_ATAPI) {
            buffer[0] = 's'; buffer[1] = 'r';
            if (drive < 10) {
                buffer[2] = (char)('0' + drive);
                buffer[3] = '\0';
            } else {
                buffer[2] = (char)('0' + drive / 10);
                buffer[3] = (char)('0' + drive % 10);
                buffer[4] = '\0';
            }
        }
    }
}

char block_letter(unsigned drive)
{
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present) return 0;
    return devices[drive].letter;
}

int block_drive_for_letter(char letter)
{
    unsigned drive;
    ensure_init();
    if (letter >= 'a' && letter <= 'z') letter = (char)(letter - 'a' + 'A');
    if (letter < 'A' || letter > 'Z') return -1;
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        if (devices[drive].present && devices[drive].letter == letter)
            return (int)drive;
    }
    return -1;
}

unsigned block_boot_slot(void)
{
    unsigned drive;
    ensure_init();
    if (boot_kind == BLOCK_BOOT_FLOPPY) {
        unsigned idx = boot_number & 1u;
        struct block_device *dev = &devices[BLOCK_FLOPPY_BASE + idx];
        if (dev->present) return BLOCK_FLOPPY_BASE + idx;
        for (drive = 0; drive < BLOCK_FLOPPY_COUNT; ++drive) {
            if (devices[BLOCK_FLOPPY_BASE + drive].present)
                return BLOCK_FLOPPY_BASE + drive;
        }
        return BLOCK_FLOPPY_BASE;
    }
    if (boot_kind == BLOCK_BOOT_CD) {
        /* Booted from CD/DVD: prefer the ATAPI medium even when an HDD
         * (e.g. an empty VDI/VMDK) is attached as drive 0. */
        for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
            struct block_device *dev = &devices[drive];
            if (dev->present && dev->kind == BLOCK_KIND_ATAPI)
                return drive;
        }
    }
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (dev->present && dev->kind != BLOCK_KIND_FLOPPY &&
            dev->kind != BLOCK_KIND_ATAPI)
            return drive;
    }
    /* Booted from a CD with no hard disk attached (or an unknown boot
     * medium): the CD is the boot (and therefore default) volume. */
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        struct block_device *dev = &devices[drive];
        if (dev->present && dev->kind == BLOCK_KIND_ATAPI)
            return drive;
    }
    return 0;
}

int block_read2048(unsigned drive, uint32_t lba, void *buffer)
{
    uint8_t *bytes = buffer;
    unsigned i;
    ensure_init();
    if (drive >= BLOCK_DRIVE_COUNT || !devices[drive].present || !bytes)
        return 0;
    if (devices[drive].kind == BLOCK_KIND_ATAPI) {
        if (lba >= devices[drive].sectors / 4u) return 0;
        if (devices[drive].ahci_atapi)
            return ahci_atapi_read_blocks(devices[drive].sub, lba, 1, bytes);
        return ata_atapi_read_blocks(devices[drive].sub, lba, 1, bytes);
    }
    for (i = 0; i < 4; ++i) {
        uint32_t sector = lba * 4u + i;
        if (sector >= devices[drive].sectors ||
            !dispatch_read(&devices[drive], sector, bytes + (size_t)i * 512u))
            return 0;
    }
    return 1;
}
