#include "driver_entry.h"
#include "libdelta.h"
#include "drivers/audio/startup_sound.h"

#define ES_VENDOR 0x1274u
#define ES_DEV_1370 0x5000u
#define ES_DEV_1371 0x1371u
#define ES_DEV_1373 0x5880u
#define ES_DMA_BYTES 65536u
#define ES_RATE 44100u
#define ES_FRAMES (ES_DMA_BYTES / 4u)

#define ES_REG_CONTROL 0x00u
#define ES_REG_MEM_PAGE 0x0Cu
#define ES_REG_1370_CODEC 0x10u
#define ES_REG_1371_SMPRATE 0x10u
#define ES_REG_1371_CODEC 0x14u
#define ES_REG_SERIAL 0x20u
#define ES_REG_DAC1_COUNT 0x24u
#define ES_REG_DAC1_FRAME 0x30u
#define ES_REG_DAC1_SIZE 0x34u

#define ES_CTRL_DAC1_EN 0x00000040u
#define ES_1370_WTSRSEL_44100 0x00003000u
#define ES_1370_SERR_DIS 0x00000001u
#define ES_1371_SRC_DISABLE 0x00400000u
#define ES_1371_DIS_P1 0x00200000u
#define ES_1371_DIS_P2 0x00100000u
#define ES_1371_DIS_R1 0x00080000u
#define ES_1371_SRC_BUSY 0x00800000u
#define ES_1371_SRC_MASK 0x00780000u
#define ES_1371_SRC_WE 0x01000000u
#define ES_1371_CODEC_WIP 0x40000000u
#define ES_SMPREG_DAC1 0x70u
#define ES_SMPREG_INT_REGS 0x01u
#define ES_SMPREG_VFREQ_FRAC 0x03u

static unsigned es_io;
static uint8_t g_startup_buf[AUDIO_STARTUP_MAX_WAV];
static audio_startup_wav_t g_startup;

static void es_write(unsigned reg, uint32_t value)
{
    (void)delta_drv_io_write(es_io + reg, 4, value);
}

static uint32_t es_read(unsigned reg)
{
    return (uint32_t)delta_drv_io_read(es_io + reg, 4);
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

static uint32_t es1371_wait_src_ready(void)
{
    unsigned i;
    uint32_t r = 0;

    for (i = 0; i < 0xA000u; i++) {
        r = es_read(ES_REG_1371_SMPRATE);
        if ((r & ES_1371_SRC_BUSY) == 0)
            return r;
    }
    return 0;
}

static uint32_t es1371_src_read(unsigned reg)
{
    uint32_t orig, r, temp;
    unsigned i;

    orig = es1371_wait_src_ready();
    r = orig & ES_1371_SRC_MASK;
    r |= ((uint32_t)(reg & 0x7Fu) << 25) | 0x00010000u;
    es_write(ES_REG_1371_SMPRATE, r);
    temp = es1371_wait_src_ready();
    if ((temp & 0x00870000u) != 0x00010000u) {
        for (i = 0; i < 0xA000u; i++) {
            temp = es_read(ES_REG_1371_SMPRATE);
            if ((temp & 0x00870000u) == 0x00010000u)
                break;
        }
    }
    r = orig & ES_1371_SRC_MASK;
    r |= (uint32_t)(reg & 0x7Fu) << 25;
    es_write(ES_REG_1371_SMPRATE, r);
    return temp;
}

static void es1371_src_write(unsigned reg, unsigned data)
{
    uint32_t r;

    r = es1371_wait_src_ready() & ES_1371_SRC_MASK;
    r |= ((uint32_t)(reg & 0x7Fu) << 25) |
         (uint32_t)(data & 0xFFFFu);
    es_write(ES_REG_1371_SMPRATE, r | ES_1371_SRC_WE);
}

static void es1371_set_dac1_rate(unsigned rate)
{
    uint32_t freq = (uint32_t)(((uint64_t)rate << 15) + 1500u) / 3000u;
    uint32_t r;

    r = (es1371_wait_src_ready() &
         (ES_1371_SRC_DISABLE | ES_1371_DIS_P2 | ES_1371_DIS_R1)) |
        ES_1371_DIS_P1;
    es_write(ES_REG_1371_SMPRATE, r);
    es1371_src_write(ES_SMPREG_DAC1 + ES_SMPREG_INT_REGS,
                     (es1371_src_read(ES_SMPREG_DAC1 +
                                      ES_SMPREG_INT_REGS) & 0x00FFu) |
                     ((freq >> 5) & 0xFC00u));
    es1371_src_write(ES_SMPREG_DAC1 + ES_SMPREG_VFREQ_FRAC,
                     freq & 0x7FFFu);
    r = es1371_wait_src_ready() &
        (ES_1371_SRC_DISABLE | ES_1371_DIS_P2 | ES_1371_DIS_R1);
    es_write(ES_REG_1371_SMPRATE, r);
}

static void es1371_codec_write(unsigned reg, unsigned value)
{
    unsigned i;
    uint32_t x;

    for (i = 0; i < 0xA000u; i++) {
        if ((es_read(ES_REG_1371_CODEC) & ES_1371_CODEC_WIP) == 0) {
            x = es1371_wait_src_ready();
            es_write(ES_REG_1371_SMPRATE,
                     (x & ES_1371_SRC_MASK) | 0x00010000u);
            for (i = 0; i < 0xA000u; i++) {
                if ((es_read(ES_REG_1371_SMPRATE) & 0x00870000u) == 0)
                    break;
            }
            for (i = 0; i < 0xA000u; i++) {
                if ((es_read(ES_REG_1371_SMPRATE) & 0x00870000u) ==
                    0x00010000u)
                    break;
            }
            es_write(ES_REG_1371_CODEC,
                     ((uint32_t)(reg & 0x7Fu) << 16) |
                     (value & 0xFFFFu));
            (void)es1371_wait_src_ready();
            es_write(ES_REG_1371_SMPRATE, x);
            return;
        }
    }
}

static int es137x_init(unsigned arg)
{
    int pci = -1;
    unsigned is_1370 = 0;
    uint32_t bar0, command, ctrl;
    unsigned char *dma;
    uint32_t dma_phys = 0;
    unsigned i, frames = ES_FRAMES;
    int16_t *pcm;
    uint32_t posreg = 0;
    char line[224];
    char *p;

    (void)arg;
    pci = delta_drv_pci_find(ES_VENDOR, ES_DEV_1370);
    if (pci >= 0) {
        is_1370 = 1;
    } else {
        pci = delta_drv_pci_find(ES_VENDOR, ES_DEV_1371);
        if (pci < 0)
            pci = delta_drv_pci_find(ES_VENDOR, ES_DEV_1373);
    }
    if (pci < 0) {
        delta_serial_print("ES1371: device not present\n");
        return 0;
    }
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    command = delta_drv_pci_read((unsigned)pci, 0x04);
    (void)delta_drv_pci_write((unsigned)pci, 0x04,
                              (command & 0xFFFFu) | 0x0007u);
    if ((bar0 & 1u) == 0) {
        delta_serial_print("ES1371 ERROR: BAR0 is not I/O\n");
        return 0;
    }
    es_io = bar0 & ~0x3u;

    dma = delta_drv_dma_alloc(ES_DMA_BYTES, &dma_phys);
    if (!dma || !dma_phys) {
        delta_serial_print("ES1371 ERROR: DMA allocation failed\n");
        return 0;
    }
    pcm = (int16_t *)(void *)dma;
    if (is_1370) {
        ctrl = ES_1370_WTSRSEL_44100 | ES_1370_SERR_DIS;
        es_write(ES_REG_CONTROL, ctrl);
    } else {
        ctrl = 0;
        es_write(ES_REG_CONTROL, ctrl);
        es1371_codec_write(0x02u, 0x0000u);
        es1371_codec_write(0x18u, 0x0000u);
        es1371_codec_write(0x26u, 0x0000u);
    }
    if (!is_1370)
        es1371_set_dac1_rate(ES_RATE);
    es_write(ES_REG_SERIAL, 0x00000103u);

    {
        int have_sound = audio_startup_load(&g_startup, g_startup_buf,
                                            sizeof(g_startup_buf));
        audio_startup_log("es1371", have_sound);
        posreg = 0;
        if (have_sound) {
            unsigned total = audio_startup_total_frames(&g_startup, ES_RATE);
            unsigned start = 0;
            while (start < total) {
                unsigned chunk = total - start;
                unsigned j;
                if (chunk > frames)
                    chunk = frames;
                audio_startup_render(&g_startup, start, chunk, ES_RATE, pcm);
                for (j = chunk; j < frames; j++) {
                    pcm[j * 2u] = 0;
                    pcm[j * 2u + 1u] = 0;
                }
                es_write(ES_REG_MEM_PAGE, 0x0Cu);
                es_write(ES_REG_DAC1_FRAME, dma_phys);
                es_write(ES_REG_DAC1_SIZE, (ES_DMA_BYTES >> 2) - 1u);
                es_write(ES_REG_DAC1_COUNT, frames - 1u);
                es_write(ES_REG_CONTROL, ctrl | ES_CTRL_DAC1_EN);
                delta_sleep((chunk * 1000u) / ES_RATE + 10u);
                es_write(ES_REG_MEM_PAGE, 0x0Cu);
                posreg = es_read(ES_REG_DAC1_SIZE);
                es_write(ES_REG_CONTROL, ctrl & ~ES_CTRL_DAC1_EN);
                start += chunk;
            }
        } else {
            for (i = 0; i < ES_FRAMES; i++) {
                int16_t sample = (((i / 50u) & 1u) != 0) ? 10000 : -10000;
                pcm[i * 2u] = sample;
                pcm[i * 2u + 1u] = sample;
            }
            es_write(ES_REG_MEM_PAGE, 0x0Cu);
            es_write(ES_REG_DAC1_FRAME, dma_phys);
            es_write(ES_REG_DAC1_SIZE, (ES_DMA_BYTES >> 2) - 1u);
            es_write(ES_REG_DAC1_COUNT, frames - 1u);
            es_write(ES_REG_CONTROL, ctrl | ES_CTRL_DAC1_EN);
            delta_sleep(20);
            es_write(ES_REG_MEM_PAGE, 0x0Cu);
            posreg = es_read(ES_REG_DAC1_SIZE);
        }
    }

    p = line;
    p = append_str(p, "ES1371 ready chip=");
    p = append_str(p, is_1370 ? "es1370" : "es1371");
    p = append_str(p, " io=0x");
    p = append_hex32(p, es_io);
    p = append_str(p, " rate=");
    p = append_uint(p, ES_RATE);
    p = append_str(p, " ctl=0x");
    p = append_hex32(p, es_read(ES_REG_CONTROL));
    p = append_str(p, " pos=0x");
    p = append_hex32(p, posreg);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("es1371", "1.0.0", "alsa", es137x_init, 0);
