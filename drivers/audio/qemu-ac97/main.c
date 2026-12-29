#include "driver_entry.h"
#include "libdelta.h"
#include "drivers/audio/audio_stream.h"

#define AC97_VENDOR       0x8086u
#define AC97_DEVICE       0x2415u
#define AC97_BDL_BYTES    4096u
#define AC97_PCM_BYTES    (AUDIO_STREAM_PERIOD_FRAMES * 4u)
#define AC97_BLOCK_BYTES  (AC97_BDL_BYTES + AC97_PCM_BYTES)

static uint8_t *g_ac97_dma;
static uint32_t g_ac97_dma_phys;
static unsigned g_ac97_po;
static unsigned g_ac97_pi;
static uint32_t g_ac97_cap_bdl_phys;
static uint32_t g_ac97_cap_pcm_phys;
static audio_stream_sink_t g_ac97_sink;

static void mixer_write(unsigned base, unsigned reg, unsigned value)
{
    (void)delta_drv_io_write(base + reg, 2, value & 0xFFFFu);
}

static void put_le16(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)(value & 0xFFu);
    p[1] = (unsigned char)((value >> 8) & 0xFFu);
}

static void put_le32(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)(value & 0xFFu);
    p[1] = (unsigned char)((value >> 8) & 0xFFu);
    p[2] = (unsigned char)((value >> 16) & 0xFFu);
    p[3] = (unsigned char)((value >> 24) & 0xFFu);
}

static char *append_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *append_hex16(char *p, unsigned value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;

    for (shift = 12; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static int qemu_ac97_init(unsigned arg)
{
    int pci;
    uint32_t bar0, bar1, command;
    unsigned nam, nabm, po;
    unsigned char *dma;
    uint32_t dma_phys = 0;
    unsigned i, played;
    char line[160];
    char *p;

    (void)arg;
    pci = delta_drv_pci_find(AC97_VENDOR, AC97_DEVICE);
    if (pci < 0) {
        delta_serial_print("QEMU-AC97: device not present\n");
        return 0;
    }

    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    bar1 = delta_drv_pci_read((unsigned)pci, 0x14);
    command = delta_drv_pci_read((unsigned)pci, 0x04);
    /* I/O space + bus master: без BM QEMU читает DMA-буфер как нули. */
    (void)delta_drv_pci_write((unsigned)pci, 0x04, command | 0x0007u);
    if ((bar0 & 1u) == 0 || (bar1 & 1u) == 0) {
        delta_serial_print("QEMU-AC97 ERROR: invalid PCI BARs\n");
        return 1;
    }
    nam = bar0 & 0xFFFCu;
    nabm = bar1 & 0xFFFCu;
    po = nabm + 0x10u; /* PCM Out */
    g_ac97_pi = nabm + 0x00u; /* PCM In (record) */

    /* QEMU AC'97 уже открывает PCM Out на 48 кГц после reset;
     * размьючиваем мастер и PCM-выход (0x0000 = максимальная громкость). */
    mixer_write(nam, 0x02, 0x0000);
    mixer_write(nam, 0x18, 0x0000);
    /* Вход записи: mic unmuted, record gain 0 dB, запись с микрофона. */
    mixer_write(nam, 0x0E, 0x0000);
    mixer_write(nam, 0x1A, 0x0000);
    mixer_write(nam, 0x1C, 0x0000);

    dma = delta_drv_dma_alloc(AC97_BLOCK_BYTES * 2u, &dma_phys);
    if (!dma || !dma_phys) {
        delta_serial_print("QEMU-AC97 ERROR: DMA allocation failed\n");
        return 1;
    }

    /* Воспроизведение: BDL в начале блока, PCM после него. */
    put_le32(dma, dma_phys + AC97_BDL_BYTES);
    put_le16(dma + 4, (uint16_t)(AUDIO_STREAM_PERIOD_FRAMES * 2u));
    put_le16(dma + 6, 0x8000u);
    /* Захват: второй блок BDL+PCM. */
    g_ac97_cap_bdl_phys = dma_phys + AC97_BLOCK_BYTES;
    g_ac97_cap_pcm_phys = dma_phys + AC97_BLOCK_BYTES + AC97_BDL_BYTES;
    put_le32(dma + AC97_BLOCK_BYTES, g_ac97_cap_pcm_phys);
    put_le16(dma + AC97_BLOCK_BYTES + 4,
             (uint16_t)(AUDIO_STREAM_PERIOD_FRAMES * 2u));
    put_le16(dma + AC97_BLOCK_BYTES + 6, 0x8000u);
    g_ac97_dma = dma;
    g_ac97_dma_phys = dma_phys;
    g_ac97_po = po;
    audio_stream_sink_zero(&g_ac97_sink);
    (void)i;
    (void)played;

    p = line;
    p = append_str(p, "QEMU-AC97 ready io=0x");
    p = append_hex16(p, nabm);
    p = append_str(p, " stream=shm\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

static int ac97_play_period(void *ctx, const int16_t *frames, uint32_t count)
{
    uint8_t *pcm;
    uint32_t i;
    (void)ctx;
    if (!g_ac97_dma || !frames || count == 0u ||
        count > AUDIO_STREAM_PERIOD_FRAMES)
        return -1;
    pcm = g_ac97_dma + AC97_BDL_BYTES;
    for (i = 0u; i < count * 2u; i++) {
        pcm[i * 2u] = (uint8_t)((uint16_t)frames[i] & 0xFFu);
        pcm[i * 2u + 1u] = (uint8_t)((uint16_t)frames[i] >> 8);
    }
    put_le32(g_ac97_dma, g_ac97_dma_phys + AC97_BDL_BYTES);
    put_le16(g_ac97_dma + 4, (uint16_t)(count * 2u));
    put_le16(g_ac97_dma + 6, 0x8000u);
    (void)delta_drv_io_write(g_ac97_po + 0x00u, 4, g_ac97_dma_phys);
    (void)delta_drv_io_write(g_ac97_po + 0x05u, 1, 0);
    (void)delta_drv_io_write(g_ac97_po + 0x06u, 2, 0x001Cu);
    (void)delta_drv_io_write(g_ac97_po + 0x0Bu, 1, 0x01u);
    delta_sleep((count * 1000u) / AUDIO_STREAM_RATE);
    (void)delta_drv_io_write(g_ac97_po + 0x0Bu, 1, 0x00u);
    return 0;
}

static int ac97_capture_period(void *ctx, int16_t *frames, uint32_t count)
{
    uint8_t *bdl, *pcm;
    uint32_t i;
    (void)ctx;
    if (!g_ac97_dma || !frames || count == 0u ||
        count > AUDIO_STREAM_PERIOD_FRAMES)
        return -1;
    bdl = g_ac97_dma + AC97_BLOCK_BYTES;
    pcm = g_ac97_dma + AC97_BLOCK_BYTES + AC97_BDL_BYTES;
    put_le32(bdl, g_ac97_cap_pcm_phys);
    put_le16(bdl + 4, (uint16_t)(count * 2u));
    put_le16(bdl + 6, 0x8000u);
    (void)delta_drv_io_write(g_ac97_pi + 0x00u, 4, g_ac97_cap_bdl_phys);
    (void)delta_drv_io_write(g_ac97_pi + 0x05u, 1, 0);
    (void)delta_drv_io_write(g_ac97_pi + 0x0Bu, 1, 0x01u);
    delta_sleep((count * 1000u) / AUDIO_STREAM_RATE);
    (void)delta_drv_io_write(g_ac97_pi + 0x0Bu, 1, 0x00u);
    for (i = 0u; i < count * 2u; i++) {
        uint16_t v = (uint16_t)pcm[i * 2u] |
                     ((uint16_t)pcm[i * 2u + 1u] << 8);
        frames[i] = (int16_t)v;
    }
    return 0;
}

int delta_driver_service(void)
{
    return audio_stream_service_duplex(&g_ac97_sink, ac97_play_period,
                                       ac97_capture_period, 0);
}

unsigned delta_driver_service_interval_ms(void)
{
    return audio_stream_interval_ms(&g_ac97_sink);
}

DELTA_DRIVER_REGISTER("qemu-ac97", "1.0.0", "alsa", qemu_ac97_init, 0);
