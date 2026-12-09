#include "ata.h"

/* Logical drives keep the historical numbering for the first two entries
 * (0 = primary master, the boot disk; 1 = secondary master, the data disk
 * used by the tests) and add the two slaves after them:
 *   0: primary master    (index=0 in QEMU)
 *   1: secondary master  (index=2 in QEMU)
 *   2: primary slave     (index=1 in QEMU)
 *   3: secondary slave   (index=3 in QEMU)
 * All devices are PIO, 512-byte sectors, LBA28. ATAPI (CD-ROM) devices
 * abort IDENTIFY DEVICE and therefore report as absent here. */
struct ata_channel {
    uint16_t base, control;
};

struct ata_device {
    unsigned channel;
    unsigned slave;
    uint32_t capacity;     /* sectors, valid only when probed && present */
    int probed;
    int present;
    char model[41];        /* IDENTIFY words 27-46, byte-swapped, trimmed */
};

static const struct ata_channel channels[] = {
    {0x1f0, 0x3f6}, /* primary */
    {0x170, 0x376}, /* secondary */
};

static struct ata_device devices[4] = {
    {0, 0, 0, 0, 0, ""},
    {1, 0, 0, 0, 0, ""},
    {0, 1, 0, 0, 0, ""},
    {1, 1, 0, 0, 0, ""},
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

/* Probe once and cache both positive and negative results: IDE disks do
 * not hot-swap in this kernel, and probing an absent slave on every sector
 * would add a long timeout to each disk operation on that channel. */
static void probe(unsigned drive)
{
    struct ata_device *dev;
    const struct ata_channel *ch;
    uint16_t words[256];
    unsigned len;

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
    if (!wait_status(dev, 8, 8, 1)) return;
    for (unsigned i = 0; i < 256; ++i) words[i] = data_in(ch->base);
    if (!(words[49] & (1u << 9)) ||
        ((words[106] & 0xd000) == 0x5000)) return;
    dev->capacity = words[60] | (uint32_t)words[61] << 16;
    if (dev->capacity > 0x10000000u) dev->capacity = 0x10000000u;
    if (!dev->capacity) return;
    dev->present = 1;
    /* Model string: words 27-46, each word stored byte-swapped. */
    len = 0;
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
        if (devices[drive].present) model = devices[drive].model;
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
    for (unsigned i = 0; i < 512; i += 2) {
        uint16_t word = data_in(ch->base);
        bytes[i] = word;
        bytes[i + 1] = word >> 8;
    }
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
    for (unsigned i = 0; i < 512; i += 2)
        data_out(ch->base, bytes[i] | (uint16_t)bytes[i + 1] << 8);
    delay(dev);
    if (!wait_status(dev, 8, 0, 1)) return 0;
    out8(ch->base + 7, 0xe7);
    delay(dev);
    return wait_status(dev, 8, 0, 1);
}
