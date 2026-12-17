#include "driver_entry.h"
#include "libdelta.h"

#define VBOX_PCI_VENDOR 0x80EEu
#define VBOXGUEST_DEVICE 0xCAFEu
#define VMMDEV_MEMORY_VERSION 1u
#define VMMDEV_REQUEST_HEADER_VERSION 0x00010001u
#define VMMDEV_REQUESTOR_USR_DRV 1u
#define VMMDEVREQ_GET_HOST_VERSION 4u
#define VMMDEV_HOST_VERSION_SIZE 40u
#define VMMDEV_MEMORY_MAP_SIZE 0x1000u

static void put32(unsigned char *p, unsigned off, uint32_t value)
{
    p[off + 0] = (unsigned char)(value & 0xFFu);
    p[off + 1] = (unsigned char)((value >> 8) & 0xFFu);
    p[off + 2] = (unsigned char)((value >> 16) & 0xFFu);
    p[off + 3] = (unsigned char)((value >> 24) & 0xFFu);
}

static uint32_t get32(const unsigned char *p, unsigned off)
{
    return (uint32_t)p[off + 0] |
           ((uint32_t)p[off + 1] << 8) |
           ((uint32_t)p[off + 2] << 16) |
           ((uint32_t)p[off + 3] << 24);
}

static unsigned get16(const unsigned char *p, unsigned off)
{
    return (unsigned)p[off + 0] | ((unsigned)p[off + 1] << 8);
}

static char *append_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *append_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;

    if (value == 0) {
        *p++ = '0';
        return p;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *append_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;

    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static int vboxguest_init(unsigned arg)
{
    int pci;
    uint32_t bar0, bar1, command;
    uint64_t mmio_phys;
    void *mmio;
    unsigned char *dma;
    uint32_t dma_phys = 0;
    uint32_t size, version, rc;
    unsigned major, minor;
    uint32_t build, revision, features;
    unsigned io_base;
    char line[224];
    char *p;

    (void)arg;
    pci = delta_drv_pci_find(VBOX_PCI_VENDOR, VBOXGUEST_DEVICE);
    if (pci < 0) {
        delta_serial_print("VBOXGUEST: device not present\n");
        return 0;
    }

    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    bar1 = delta_drv_pci_read((unsigned)pci, 0x14);
    command = delta_drv_pci_read((unsigned)pci, 0x04);
    (void)delta_drv_pci_write((unsigned)pci, 0x04, command | 0x0007u);
    if ((bar0 & 1u) == 0 || (bar1 & 1u) != 0) {
        delta_serial_print("VBOXGUEST ERROR: invalid PCI BARs\n");
        return 1;
    }
    io_base = bar0 & ~0x3u;
    mmio_phys = (uint64_t)(bar1 & ~0xFu);
    if ((bar1 & 0x6u) == 0x4u)
        mmio_phys |= (uint64_t)delta_drv_pci_read((unsigned)pci, 0x18) << 32;
    if (io_base == 0 || mmio_phys == 0 || (mmio_phys & 0xFFFu) != 0) {
        delta_serial_print("VBOXGUEST ERROR: invalid BAR resources\n");
        return 1;
    }

    mmio = delta_drv_mmio_map(mmio_phys, VMMDEV_MEMORY_MAP_SIZE);
    if (!mmio) {
        delta_serial_print("VBOXGUEST ERROR: MMIO map failed\n");
        return 1;
    }
    size = get32((const unsigned char *)mmio, 0);
    version = get32((const unsigned char *)mmio, 4);
    if (version != VMMDEV_MEMORY_VERSION || size <= 31u) {
        delta_serial_print("VBOXGUEST ERROR: bogus VMMDev memory\n");
        return 1;
    }

    dma = delta_drv_dma_alloc(4096u, &dma_phys);
    if (!dma || !dma_phys) {
        delta_serial_print("VBOXGUEST ERROR: DMA allocation failed\n");
        return 1;
    }
    put32(dma, 0, VMMDEV_HOST_VERSION_SIZE);
    put32(dma, 4, VMMDEV_REQUEST_HEADER_VERSION);
    put32(dma, 8, VMMDEVREQ_GET_HOST_VERSION);
    put32(dma, 12, 0xFFFFFFFFu);
    put32(dma, 16, 0xFFFFFFFFu);
    put32(dma, 20, VMMDEV_REQUESTOR_USR_DRV);
    (void)delta_drv_io_write(io_base, 4, dma_phys);

    rc = get32(dma, 12);
    if ((int32_t)rc != 0) {
        p = line;
        p = append_str(p, "VBOXGUEST ERROR: host version rc=0x");
        p = append_hex32(p, rc);
        p = append_str(p, "\n");
        *p = '\0';
        delta_serial_print(line);
        return 1;
    }
    major = get16(dma, 24);
    minor = get16(dma, 26);
    build = get32(dma, 28);
    revision = get32(dma, 32);
    features = get32(dma, 36);

    p = line;
    p = append_str(p, "VBOXGUEST ready io=0x");
    p = append_hex32(p, (uint32_t)io_base);
    p = append_str(p, " mmio=0x");
    p = append_hex32(p, (uint32_t)mmio_phys);
    p = append_str(p, " size=");
    p = append_uint(p, size);
    p = append_str(p, " host=");
    p = append_uint(p, major);
    p = append_str(p, ".");
    p = append_uint(p, minor);
    p = append_str(p, ".");
    p = append_uint(p, build);
    p = append_str(p, " r");
    p = append_uint(p, revision);
    p = append_str(p, " features=0x");
    p = append_hex32(p, features);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("vboxguest", "1.0.0", "generic", vboxguest_init, 0);
