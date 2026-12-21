#include "driver_entry.h"
#include "libdelta.h"
#include "drivers/audio/startup_sound.h"

#define AC97_VENDOR       0x8086u
#define AC97_DEVICE       0x2415u
#define AC97_BDL_BYTES    4096u
#define AC97_PCM_BYTES    192000u
#define AC97_PCM_SAMPLES  96000u

static uint8_t g_startup_buf[AUDIO_STARTUP_MAX_WAV];
static audio_startup_wav_t g_startup;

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
    po = nabm + 0x10u;

    /* QEMU AC'97 уже открывает PCM Out на 48 кГц после reset;
     * размьючиваем мастер и PCM-выход (0x0000 = максимальная громкость). */
    mixer_write(nam, 0x02, 0x0000);
    mixer_write(nam, 0x18, 0x0000);

    dma = delta_drv_dma_alloc(AC97_BDL_BYTES + AC97_PCM_BYTES, &dma_phys);
    if (!dma || !dma_phys) {
        delta_serial_print("QEMU-AC97 ERROR: DMA allocation failed\n");
        return 1;
    }

    put_le32(dma, dma_phys + AC97_BDL_BYTES);
    put_le16(dma + 4, AC97_PCM_SAMPLES);
    put_le16(dma + 6, 0x8000u);

    {
        int16_t *pcm = (int16_t *)(void *)(dma + AC97_BDL_BYTES);
        unsigned frames = AC97_PCM_SAMPLES / 2u;
        int have_sound = audio_startup_load(&g_startup, g_startup_buf,
                                            sizeof(g_startup_buf));
        audio_startup_log("qemu-ac97", have_sound);

        (void)delta_drv_io_write(po + 0x00u, 4, dma_phys);
        (void)delta_drv_io_write(po + 0x05u, 1, 0);
        (void)delta_drv_io_write(po + 0x06u, 2, 0x001Cu);
        played = 0;
        if (have_sound) {
            unsigned total = audio_startup_total_frames(&g_startup, 48000u);
            unsigned start = 0;
            while (start < total) {
                unsigned chunk = total - start;
                unsigned j;
                if (chunk > frames)
                    chunk = frames;
                audio_startup_render(&g_startup, start, chunk, 48000u, pcm);
                for (j = chunk; j < frames; j++) {
                    pcm[j * 2u] = 0;
                    pcm[j * 2u + 1u] = 0;
                }
                (void)delta_drv_io_write(po + 0x0Bu, 1, 0x01u);
                played |= (unsigned)delta_drv_io_read(po + 0x0Bu, 1) & 1u;
                delta_sleep((chunk * 1000u) / 48000u + 10u);
                delta_drv_io_write(po + 0x0Bu, 1, 0x00u);
                start += chunk;
            }
        } else {
            unsigned half_period = 54u;
            for (i = 0; i < frames; i++) {
                int16_t sample = (((i / half_period) & 1u) != 0) ? 10000 : -10000;
                pcm[i * 2u] = sample;
                pcm[i * 2u + 1u] = sample;
            }
            (void)delta_drv_io_write(po + 0x0Bu, 1, 0x01u);
            played = (unsigned)delta_drv_io_read(po + 0x0Bu, 1) & 1u;
            delta_sleep(450);
            delta_drv_io_write(po + 0x0Bu, 1, 0x00u);
        }
    }

    p = line;
    p = append_str(p, "QEMU-AC97 ready io=0x");
    p = append_hex16(p, nabm);
    p = append_str(p, played ? " play=ok\n" : " play=fail\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("qemu-ac97", "1.0.0", "alsa", qemu_ac97_init, 0);
