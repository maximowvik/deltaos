#include "driver_entry.h"
#include "libdelta.h"
#include "drivers/audio/startup_sound.h"

#define SB_BASE 0x220u
#define SB_DMA_BYTES 32768u
#define SB_RATE 22050u
#define SB_DMA_MASK 0x0Au
#define SB_DMA_MODE 0x0Bu
#define SB_DMA_CLEAR_FF 0x0Cu
#define SB_DMA_CH1_ADDR 0x02u
#define SB_DMA_CH1_COUNT 0x03u
#define SB_DMA_PAGE_CH1 0x83u

static unsigned sb_base;
static uint8_t g_startup_buf[AUDIO_STARTUP_MAX_WAV];
static audio_startup_wav_t g_startup;

static int sb_dsp_reset(void)
{
    unsigned i;

    (void)delta_drv_io_write(sb_base + 0x06u, 1, 1);
    delta_sleep(1);
    (void)delta_drv_io_write(sb_base + 0x06u, 1, 0);
    for (i = 0; i < 20000u; i++) {
        int st = delta_drv_io_read(sb_base + 0x0Eu, 1);
        if (st >= 0 && (st & 0x80) != 0) {
            int data = delta_drv_io_read(sb_base + 0x0Au, 1);
            return data == 0xAA ? 0 : -1;
        }
    }
    return -1;
}

static void sb_dsp_cmd(unsigned cmd)
{
    unsigned i;

    for (i = 0; i < 20000u; i++) {
        int st = delta_drv_io_read(sb_base + 0x0Cu, 1);
        if (st < 0 || (st & 0x80) == 0)
            break;
    }
    (void)delta_drv_io_write(sb_base + 0x0Cu, 1, cmd);
}

static int sb_dsp_read_data(void)
{
    unsigned i;

    for (i = 0; i < 20000u; i++) {
        int st = delta_drv_io_read(sb_base + 0x0Eu, 1);
        if (st >= 0 && (st & 0x80) != 0)
            return delta_drv_io_read(sb_base + 0x0Au, 1);
    }
    return -1;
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

static int sb16_init(unsigned arg)
{
    unsigned char *dma;
    uint32_t dma_phys = 0;
    unsigned i, ver_lo, ver_hi;
    char line[192];
    char *p;

    (void)arg;
    sb_base = SB_BASE;
    if (sb_dsp_reset() != 0) {
        delta_serial_print("SB16: device not present\n");
        return 0;
    }
    sb_dsp_cmd(0xE1u);
    ver_hi = (unsigned)(uint8_t)sb_dsp_read_data();
    ver_lo = (unsigned)(uint8_t)sb_dsp_read_data();

    dma = delta_drv_dma_alloc(SB_DMA_BYTES, &dma_phys);
    if (!dma || !dma_phys ||
        (uint64_t)dma_phys + SB_DMA_BYTES > 0x1000000ULL) {
        delta_serial_print("SB16 ERROR: DMA allocation failed\n");
        return 0;
    }
    {
        int have_sound = audio_startup_load(&g_startup, g_startup_buf,
                                            sizeof(g_startup_buf));
        audio_startup_log("sb16", have_sound);
        if (have_sound) {
            unsigned total = audio_startup_total_frames(&g_startup, SB_RATE);
            unsigned start = 0;
            while (start < total) {
                unsigned chunk = total - start;
                unsigned j;
                if (chunk > SB_DMA_BYTES)
                    chunk = SB_DMA_BYTES;
                audio_startup_render_u8(&g_startup, start, chunk, SB_RATE,
                                        dma);
                for (j = chunk; j < SB_DMA_BYTES; j++)
                    dma[j] = 0x80u;
                (void)delta_drv_io_write(SB_DMA_MASK, 1, 0x05u);
                (void)delta_drv_io_write(SB_DMA_CLEAR_FF, 1, 0);
                (void)delta_drv_io_write(SB_DMA_MODE, 1, 0x55u);
                (void)delta_drv_io_write(SB_DMA_CH1_ADDR, 1,
                                         (uint8_t)(dma_phys & 0xFFu));
                (void)delta_drv_io_write(SB_DMA_CH1_ADDR, 1,
                                         (uint8_t)((dma_phys >> 8) & 0xFFu));
                (void)delta_drv_io_write(SB_DMA_PAGE_CH1, 1,
                                         (uint8_t)((dma_phys >> 16) & 0xFFu));
                (void)delta_drv_io_write(SB_DMA_CLEAR_FF, 1, 0);
                (void)delta_drv_io_write(SB_DMA_CH1_COUNT, 1,
                                         (uint8_t)((SB_DMA_BYTES - 1u) & 0xFFu));
                (void)delta_drv_io_write(SB_DMA_CH1_COUNT, 1,
                                         (uint8_t)(((SB_DMA_BYTES - 1u) >> 8) & 0xFFu));
                (void)delta_drv_io_write(SB_DMA_CLEAR_FF, 1, 0);
                (void)delta_drv_io_write(SB_DMA_MASK, 1, 0x01u);
                sb_dsp_cmd(0xD1u);
                sb_dsp_cmd(0x41u);
                sb_dsp_cmd((SB_RATE >> 8) & 0xFFu);
                sb_dsp_cmd(SB_RATE & 0xFFu);
                sb_dsp_cmd(0x48u);
                sb_dsp_cmd((SB_DMA_BYTES - 1u) & 0xFFu);
                sb_dsp_cmd(((SB_DMA_BYTES - 1u) >> 8) & 0xFFu);
                sb_dsp_cmd(0x1Cu);
                delta_sleep((chunk * 1000u) / SB_RATE + 20u);
                sb_dsp_cmd(0xD3u);
                (void)delta_drv_io_write(SB_DMA_MASK, 1, 0x05u);
                start += chunk;
            }
        } else {
            for (i = 0; i < SB_DMA_BYTES; i++)
                dma[i] = (unsigned char)((((i / 25u) & 1u) != 0) ? 192 : 64);
            (void)delta_drv_io_write(SB_DMA_MASK, 1, 0x05u);
            (void)delta_drv_io_write(SB_DMA_CLEAR_FF, 1, 0);
            (void)delta_drv_io_write(SB_DMA_MODE, 1, 0x55u);
            (void)delta_drv_io_write(SB_DMA_CH1_ADDR, 1,
                                     (uint8_t)(dma_phys & 0xFFu));
            (void)delta_drv_io_write(SB_DMA_CH1_ADDR, 1,
                                     (uint8_t)((dma_phys >> 8) & 0xFFu));
            (void)delta_drv_io_write(SB_DMA_PAGE_CH1, 1,
                                     (uint8_t)((dma_phys >> 16) & 0xFFu));
            (void)delta_drv_io_write(SB_DMA_CLEAR_FF, 1, 0);
            (void)delta_drv_io_write(SB_DMA_CH1_COUNT, 1,
                                     (uint8_t)((SB_DMA_BYTES - 1u) & 0xFFu));
            (void)delta_drv_io_write(SB_DMA_CH1_COUNT, 1,
                                     (uint8_t)(((SB_DMA_BYTES - 1u) >> 8) & 0xFFu));
            (void)delta_drv_io_write(SB_DMA_CLEAR_FF, 1, 0);
            (void)delta_drv_io_write(SB_DMA_MASK, 1, 0x01u);
            sb_dsp_cmd(0xD1u);
            sb_dsp_cmd(0x41u);
            sb_dsp_cmd((SB_RATE >> 8) & 0xFFu);
            sb_dsp_cmd(SB_RATE & 0xFFu);
            sb_dsp_cmd(0x48u);
            sb_dsp_cmd((SB_DMA_BYTES - 1u) & 0xFFu);
            sb_dsp_cmd(((SB_DMA_BYTES - 1u) >> 8) & 0xFFu);
            sb_dsp_cmd(0x1Cu);
            delta_sleep(20);
        }
    }

    p = line;
    p = append_str(p, "SB16 ready io=0x");
    p = append_hex32(p, sb_base);
    p = append_str(p, " ver=0x");
    p = append_hex32(p, (ver_hi << 8) | ver_lo);
    p = append_str(p, " rate=");
    p = append_uint(p, SB_RATE);
    p = append_str(p, " dma=0x");
    p = append_hex32(p, dma_phys);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("sb16", "1.0.0", "alsa", sb16_init, 0);
