#include "ata.h"
#include <stddef.h> /* size_t (packet buffer offsets below) */

/* Logical drives keep the historical numbering for the first two entries
 * (0 = primary master, the boot disk; 1 = secondary master, the data disk
 * used by the tests) and add the two slaves after them:
 *   0: primary master    (index=0 in QEMU)
 *   1: secondary master  (index=2 in QEMU)
 *   2: primary slave     (index=1 in QEMU)
 *   3: secondary slave   (index=3 in QEMU)
 * ATA units are PIO, 512-byte sectors, LBA28. ATAPI (CD/DVD-ROM) units
 * abort IDENTIFY DEVICE; probe() then falls back to IDENTIFY PACKET
 * DEVICE and serves them through the packet API at the bottom. */
struct ata_channel {
    uint16_t base, control;
};

struct ata_device {
    unsigned channel;
    unsigned slave;
    uint32_t capacity;     /* sectors, valid only when probed && present */
    int probed;
    int present;
    int atapi;             /* ATAPI unit (IDENTIFY PACKET succeeded) */
    uint32_t atapi_blocks; /* cached disc size in 2048-byte blocks, 0 = unknown */
    char model[41];        /* IDENTIFY words 27-46, byte-swapped, trimmed */
};

static const struct ata_channel channels[] = {
    {0x1f0, 0x3f6}, /* primary */
    {0x170, 0x376}, /* secondary */
};

static struct ata_device devices[4] = {
    {0, 0, 0, 0, 0, 0, 0, ""},
    {1, 0, 0, 0, 0, 0, 0, ""},
    {0, 1, 0, 0, 0, 0, 0, ""},
    {1, 1, 0, 0, 0, 0, 0, ""},
};

static uint8_t in8(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void out8(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}



static uint16_t data_in(uint16_t port)
{
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void data_out(uint16_t port, uint16_t value)
{
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

static void data_in_words(uint16_t port, void *buffer, unsigned words)
{
    uint16_t *p = (uint16_t *)buffer;
    __asm__ volatile("cld; rep insw"
                     : "+D"(p), "+c"(words)
                     : "d"(port)
                     : "memory");
}

static void data_out_words(uint16_t port, const void *buffer, unsigned words)
{
    const uint16_t *p = (const uint16_t *)buffer;
    __asm__ volatile("cld; rep outsw"
                     : "+S"(p), "+c"(words)
                     : "d"(port)
                     : "memory");
}

static const struct ata_channel *channel_of(const struct ata_device *dev)
{
    return &channels[dev->channel];
}

static void delay(const struct ata_device *dev)
{
    const struct ata_channel *ch = channel_of(dev);
    for (int i = 0; i < 4; ++i) (void)in8(ch->control);
}

static int wait_status(const struct ata_device *dev, uint8_t mask, uint8_t expected, int check_error)
{
    const struct ata_channel *ch = channel_of(dev);
    for (unsigned i = 0; i < 1000000; ++i) {
        uint8_t status = in8(ch->base + 7);
        if (status == 0xff || status == 0) return 0;
        if (status & 0x80) continue;
        if (check_error && (status & 0x21)) return 0;
        if ((status & mask) == expected) return 1;
    }
    return 0;
}

static void select_drive(const struct ata_device *dev, uint8_t lba_high)
{
    const struct ata_channel *ch = channel_of(dev);
    /* 0xe0: LBA mode; bit 4 (0x10) selects the slave. */
    out8(ch->base + 6, (uint8_t)(0xe0 | (dev->slave ? 0x10 : 0) | (lba_high & 0x0f)));
    delay(dev);
}

/* Model string: IDENTIFY words 27-46, each word stored byte-swapped,
 * trimmed on both ends. Shared by the ATA and ATAPI identify paths. */
static void fill_model(struct ata_device *dev, const uint16_t *words)
{
    unsigned len = 0;
    for (unsigned i = 27; i <= 46; ++i) {
        dev->model[len++] = (char)(words[i] >> 8);
        dev->model[len++] = (char)(words[i] & 0xff);
    }
    dev->model[len] = '\0';
    while (len && (dev->model[len - 1] == ' ' || dev->model[len - 1] == '\0'))
        dev->model[--len] = '\0';
    /* Skip leading blanks left by the byte swap on odd padding. */
    if (dev->model[0] == ' ') {
        unsigned i = 0, j = 0;
        while (dev->model[i] == ' ') ++i;
        while (dev->model[i]) dev->model[j++] = dev->model[i++];
        dev->model[j] = '\0';
    }
}

/* IDENTIFY DEVICE failed: an ATAPI unit aborts it and leaves the
 * 0x14/0xeb signature in the LBA mid/high registers. Retry with
 * IDENTIFY PACKET DEVICE (0xa1); word 0 bits 0-4 = device type
 * (5 = CD-ROM/DVD). Media presence is queried lazily via packets. */
static void probe_atapi(struct ata_device *dev)
{
    const struct ata_channel *ch = channel_of(dev);
    uint16_t words[256];

    /* IDENTIFY DEVICE aborted: try IDENTIFY PACKET DEVICE directly.
     * Do not rely on the 0x14/0xeb signature registers: some firmware
     * and virtual ATA implementations leave different values after an
     * aborted IDENTIFY, while 0xA1 still identifies the ATAPI unit. */
    select_drive(dev, 0);
    if (!wait_status(dev, 8, 0, 0)) return;
    for (unsigned i = 2; i <= 5; ++i) out8(ch->base + i, 0);
    out8(ch->base + 7, 0xa1);
    delay(dev);
    if (!wait_status(dev, 8, 8, 1)) return;
    data_in_words(ch->base, words, 256);
    /* Packet device: word 0 bit 15 (ATAPI flag; QEMU reports 0x85c0)
     * or spec type bits 0-4 == 5 (CD-ROM/DVD as on real hardware). */
    if (!(words[0] & 0x8000) && (words[0] & 0x1f) != 5) return;
    dev->atapi = 1;
    fill_model(dev, words);
}

/* Probe once and cache both positive and negative results: IDE disks do
 * not hot-swap in this kernel, and probing an absent slave on every sector
 * would add a long timeout to each disk operation on that channel. */
static void probe(unsigned drive)
{
    struct ata_device *dev;
    const struct ata_channel *ch;
    uint16_t words[256];

    if (drive >= 4) return;
    dev = &devices[drive];
    if (dev->probed) return;
    dev->probed = 1;
    dev->present = 0;
    dev->capacity = 0;
    dev->model[0] = '\0';

    ch = channel_of(dev);
    out8(ch->control, 2); /* polling: disable IRQ on this channel */
    select_drive(dev, 0);
    if (!wait_status(dev, 8, 0, 0)) return;
    for (unsigned i = 2; i <= 5; ++i) out8(ch->base + i, 0);
    out8(ch->base + 7, 0xec);
    delay(dev);
    if (!wait_status(dev, 8, 8, 1)) { probe_atapi(dev); return; }
    data_in_words(ch->base, words, 256);
    if (!(words[49] & (1u << 9)) ||
        ((words[106] & 0xd000) == 0x5000)) return;
    dev->capacity = words[60] | (uint32_t)words[61] << 16;
    if (dev->capacity > 0x10000000u) dev->capacity = 0x10000000u;
    if (!dev->capacity) return;
    dev->present = 1;
    fill_model(dev, words);
}

uint32_t ata_sector_count(unsigned drive)
{
    if (drive >= 4) return 0;
    probe(drive);
    return devices[drive].present ? devices[drive].capacity : 0;
}

int ata_present(unsigned drive)
{
    if (drive >= 4) return 0;
    probe(drive);
    return devices[drive].present;
}

void ata_model(unsigned drive, char *buffer, unsigned capacity)
{
    const char *model = "";
    unsigned i = 0;
    if (!buffer || !capacity) return;
    if (drive < 4) {
        probe(drive);
        if (devices[drive].present || devices[drive].atapi)
            model = devices[drive].model;
    }
    while (model[i] && i + 1 < capacity) {
        buffer[i] = model[i];
        ++i;
    }
    buffer[i] = '\0';
}

static const struct ata_device *start(unsigned drive, uint32_t lba, uint8_t command)
{
    const struct ata_device *dev;
    const struct ata_channel *ch;
    if (drive >= 4 || !ata_present(drive)) return 0;
    dev = &devices[drive];
    if (lba >= dev->capacity) return 0;
    ch = channel_of(dev);
    select_drive(dev, (uint8_t)(lba >> 24));
    if (!wait_status(dev, 0x48, 0x40, 0)) return 0;
    out8(ch->base + 2, 1);
    out8(ch->base + 3, lba);
    out8(ch->base + 4, lba >> 8);
    out8(ch->base + 5, lba >> 16);
    out8(ch->base + 7, command);
    delay(dev);
    return wait_status(dev, 8, 8, 1) ? dev : 0;
}

int ata_read_sector(unsigned drive, uint32_t lba, void *buffer)
{
    uint8_t *bytes = buffer;
    const struct ata_device *dev = bytes ? start(drive, lba, 0x20) : 0;
    const struct ata_channel *ch;
    if (!dev) return 0;
    ch = channel_of(dev);
    data_in_words(ch->base, bytes, 256);
    delay(dev);
    return wait_status(dev, 8, 0, 1);
}

int ata_write_sector(unsigned drive, uint32_t lba, const void *buffer)
{
    const uint8_t *bytes = buffer;
    const struct ata_device *dev = bytes ? start(drive, lba, 0x30) : 0;
    const struct ata_channel *ch;
    if (!dev) return 0;
    ch = channel_of(dev);
    data_out_words(ch->base, bytes, 256);
    delay(dev);
    if (!wait_status(dev, 8, 0, 1)) return 0;
    out8(ch->base + 7, 0xe7);
    delay(dev);
    return wait_status(dev, 8, 0, 1);
}

/* ------------------------------------------------------------------ */
/* ATAPI packet devices (CD/DVD-ROM): SCSI commands over ATA PACKET.  */
/* Polling PIO, one data phase per command, 2048-byte logical blocks. */
/* ------------------------------------------------------------------ */

#define ATAPI_BLOCK_SIZE 2048u

int ata_is_atapi(unsigned drive)
{
    if (drive >= 4) return 0;
    probe(drive);
    return devices[drive].atapi;
}

/* Issue one packet command with an optional single data-in phase of
 * data_len bytes (must fit the LBA mid/high byte-count registers).
 * Returns 1 when the unit finishes without ERR. */
static int atapi_packet_once(const struct ata_device *dev,
                             const uint8_t cdb[12],
                             uint8_t *data, unsigned data_len)
{
    const struct ata_channel *ch = channel_of(dev);
    select_drive(dev, 0);
    if (!wait_status(dev, 0x48, 0x40, 0)) return 0; /* !BSY && DRDY */
    out8(ch->base + 1, 0);                            /* features */
    out8(ch->base + 2, 0);                            /* sector count */
    out8(ch->base + 3, 0);                            /* LBA lo */
    out8(ch->base + 4, (uint8_t)(data_len & 0xff));   /* byte count lo */
    out8(ch->base + 5, (uint8_t)(data_len >> 8));     /* byte count hi */
    out8(ch->base + 7, 0xa0);                         /* PACKET */
    delay(dev);
    if (!wait_status(dev, 0x08, 0x08, 1)) return 0;   /* DRQ: CDB phase */
    data_out_words(ch->base, cdb, 6);
    delay(dev);
    if (data_len) {
        if (!wait_status(dev, 0x08, 0x08, 1)) return 0; /* DRQ: data */
        data_in_words(ch->base, data, data_len / 2u);
    }
    return wait_status(dev, 0x80, 0, 1); /* !BSY, no ERR/DF */
}

static int atapi_test_unit_ready(const struct ata_device *dev)
{
    static const uint8_t cdb[12] = {0}; /* TEST UNIT READY */
    return atapi_packet_once(dev, cdb, 0, 0);
}

/* Spin the unit up (START STOP UNIT, start=1) and poll TEST UNIT READY
 * a bounded number of times; media-less or absent units fail fast. */
static int atapi_ensure_ready(const struct ata_device *dev)
{
    static const uint8_t start_cdb[12] = {0x1b, 0, 0, 0, 1, 0};
    if (atapi_test_unit_ready(dev)) return 1;
    (void)atapi_packet_once(dev, start_cdb, 0, 0);
    for (unsigned i = 0; i < 20; ++i) {
        for (unsigned j = 0; j < 4; ++j) delay(dev);
        if (atapi_test_unit_ready(dev)) return 1;
    }
    return 0;
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

uint32_t ata_atapi_block_count(unsigned drive)
{
    struct ata_device *dev;
    uint8_t cdb[12] = {0x25}; /* READ CAPACITY */
    uint8_t data[8];

    if (drive >= 4) return 0;
    probe(drive);
    dev = &devices[drive];
    if (!dev->atapi) return 0;
    if (dev->atapi_blocks) return dev->atapi_blocks;
    if (!atapi_ensure_ready(dev)) return 0;
    if (!atapi_packet_once(dev, cdb, data, sizeof(data))) return 0;
    if (rd_be32(data + 4) != ATAPI_BLOCK_SIZE) return 0;
    dev->atapi_blocks = rd_be32(data) + 1u; /* last LBA + 1 */
    return dev->atapi_blocks;
}

uint32_t ata_atapi_refresh(unsigned drive)
{
    struct ata_device *dev;

    if (drive >= 4) return 0;
    probe(drive);
    dev = &devices[drive];
    if (!dev->atapi) return 0;
    dev->atapi_blocks = 0; /* заставить перечитать READ CAPACITY */
    return ata_atapi_block_count(drive);
}

int ata_atapi_eject(unsigned drive)
{
    static const uint8_t eject_cdb[12] = {
        0x1b, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0 /* START STOP UNIT: LoEj=1 */
    };
    struct ata_device *dev;

    if (drive >= 4) return 0;
    probe(drive);
    dev = &devices[drive];
    if (!dev->atapi) return 0;
    dev->atapi_blocks = 0;
    return atapi_packet_once(dev, eject_cdb, 0, 0);
}

int ata_atapi_read_blocks(unsigned drive, uint32_t lba, unsigned count,
                          void *buffer)
{
    struct ata_device *dev;
    uint8_t *bytes = buffer;

    if (drive >= 4 || !bytes || !count) return 0;
    probe(drive);
    dev = &devices[drive];
    if (!dev->atapi) return 0;
    if (dev->atapi_blocks) {
        if (lba >= dev->atapi_blocks ||
            count > dev->atapi_blocks - lba)
            return 0;
    }
    if (!atapi_ensure_ready(dev)) return 0;
    for (unsigned b = 0; b < count; ++b) {
        uint32_t blk = lba + b;
        uint8_t cdb[12] = {
            0x28, 0,                                            /* READ(10) */
            (uint8_t)(blk >> 24), (uint8_t)(blk >> 16),
            (uint8_t)(blk >> 8), (uint8_t)blk,
            0, 0, 1,                                            /* length 1 */
            0, 0, 0
        };
        if (!atapi_packet_once(dev, cdb, bytes + (size_t)b * ATAPI_BLOCK_SIZE,
                               ATAPI_BLOCK_SIZE))
            return 0;
    }
    return 1;
}
