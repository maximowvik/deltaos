#include "driver_entry.h"
#include "libdelta.h"
#include "drivers/audio/audio_stream.h"

#define AC97_VENDOR       0x8086u
#define AC97_DEVICE       0x2415u
#define AC97_BDL_BYTES    4096u
#define AC97_BDL_ENTRIES  32u
#define AC97_PERIODS      4u
#define AC97_PERIOD_BYTES (AUDIO_STREAM_PERIOD_FRAMES * 4u)
#define AC97_PCM_BYTES    (AC97_PERIOD_BYTES * AC97_PERIODS)
#define AC97_DIR_BYTES    (AC97_BDL_BYTES + AC97_PCM_BYTES)

static uint8_t *g_ac97_dma;
static uint32_t g_ac97_dma_phys;
static uint32_t g_play_bdl_phys;
static uint32_t g_play_pcm_phys;
static uint32_t g_cap_bdl_phys;
static uint32_t g_cap_pcm_phys;
static unsigned g_ac97_po;
static unsigned g_ac97_pi;
static audio_stream_sink_t g_ac97_sink;
static int g_play_active;
static int g_cap_active;
static unsigned g_play_fill;
static uint32_t g_cap_last_civ;
static uint32_t g_next_tick_ms;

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

/* CIV — 8-битный регистр (offset 0x04); чтение слова даёт мусор. */
static uint32_t ac97_civ(unsigned base)
{
    return delta_drv_io_read(base + 0x04u, 1) & 0xFFu;
}

static void ac97_zero_bytes(uint8_t *p, uint32_t n)
{
    uint32_t i;
    for (i = 0u; i < n; i++)
        p[i] = 0u;
}

static int qemu_ac97_init(unsigned arg)
{
    int pci;
    uint32_t bar0, bar1, command;
    unsigned nam, nabm;
    unsigned char *dma;
    uint32_t dma_phys = 0;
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
    g_ac97_po = nabm + 0x10u; /* PCM Out */
    g_ac97_pi = nabm + 0x00u; /* PCM In (record) */

    /* QEMU AC'97 уже открывает PCM Out на 48 кГц после reset;
     * размьючиваем мастер и PCM-выход (0x0000 = максимальная громкость). */
    mixer_write(nam, 0x02, 0x0000);
    mixer_write(nam, 0x18, 0x0000);
    /* Вход записи: mic unmuted, record gain 0 dB, запись с микрофона. */
    mixer_write(nam, 0x0E, 0x0000);
    mixer_write(nam, 0x1A, 0x0000);
    mixer_write(nam, 0x1C, 0x0000);

    dma = delta_drv_dma_alloc(AC97_DIR_BYTES * 2u, &dma_phys);
    if (!dma || !dma_phys) {
        delta_serial_print("QEMU-AC97 ERROR: DMA allocation failed\n");
        return 1;
    }
    ac97_zero_bytes(dma, AC97_DIR_BYTES * 2u);

    /* Воспроизведение: BDL (4 периода) в начале блока, PCM после него. */
    g_ac97_dma = dma;
    g_ac97_dma_phys = dma_phys;
    g_play_bdl_phys = dma_phys;
    g_play_pcm_phys = dma_phys + AC97_BDL_BYTES;
    /* Захват: отдельный блок BDL+PCM. */
    g_cap_bdl_phys = dma_phys + AC97_DIR_BYTES;
    g_cap_pcm_phys = dma_phys + AC97_DIR_BYTES + AC97_BDL_BYTES;

    audio_stream_sink_zero(&g_ac97_sink);
    g_play_active = 0;
    g_cap_active = 0;

    p = line;
    p = append_str(p, "QEMU-AC97 ready io=0x");
    p = append_hex16(p, nabm);
    p = append_str(p, " stream=shm cyclic\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

/* Описать циклический BDL: 32 записи по 4 PCM-буферам. QEMU AC97
 * останавливает DMA при CIV == LVI, поэтому LVI динамически удерживается
 * впереди CIV (обновляется каждый период), а индекс CIV идёт по модулю 32. */
static void ac97_build_bdl(uint8_t *bdl, uint32_t pcm_phys, uint32_t frames)
{
    unsigned i;
    for (i = 0u; i < AC97_BDL_ENTRIES; i++) {
        uint8_t *e = bdl + i * 8u;
        put_le32(e, pcm_phys + (i % AC97_PERIODS) * AC97_PERIOD_BYTES);
        put_le16(e + 4, (uint16_t)(frames * 2u));
        put_le16(e + 6, 0x0000u);
    }
}

static void ac97_lvi_keep_ahead(unsigned base, uint32_t civ)
{
    uint32_t lvi = (civ + 5u) % AC97_BDL_ENTRIES;
    (void)delta_drv_io_write(base + 0x05u, 1, lvi);
}

static void ac97_play_dma_start(void)
{
    (void)delta_drv_io_write(g_ac97_po + 0x0Bu, 1, 0x00u);
    (void)delta_drv_io_write(g_ac97_po + 0x00u, 4, g_play_bdl_phys);
    (void)delta_drv_io_write(g_ac97_po + 0x05u, 1, AC97_BDL_ENTRIES - 1u);
    (void)delta_drv_io_write(g_ac97_po + 0x06u, 2, 0x001Cu);
    (void)delta_drv_io_write(g_ac97_po + 0x0Bu, 1, 0x01u);
}

static void ac97_play_dma_stop(void)
{
    (void)delta_drv_io_write(g_ac97_po + 0x0Bu, 1, 0x00u);
}

static void ac97_cap_dma_start(void)
{
    (void)delta_drv_io_write(g_ac97_pi + 0x0Bu, 1, 0x00u);
    (void)delta_drv_io_write(g_ac97_pi + 0x00u, 4, g_cap_bdl_phys);
    (void)delta_drv_io_write(g_ac97_pi + 0x05u, 1, AC97_BDL_ENTRIES - 1u);
    (void)delta_drv_io_write(g_ac97_pi + 0x06u, 2, 0x001Cu);
    (void)delta_drv_io_write(g_ac97_pi + 0x0Bu, 1, 0x01u);
}

static void ac97_cap_dma_stop(void)
{
    (void)delta_drv_io_write(g_ac97_pi + 0x0Bu, 1, 0x00u);
}

static uint32_t ac97_period_frames(uint32_t configured)
{
    uint32_t want = configured ? configured : AUDIO_STREAM_PERIOD_FRAMES;
    if (want > AUDIO_STREAM_PERIOD_FRAMES)
        want = AUDIO_STREAM_PERIOD_FRAMES;
    if (want == 0u)
        want = AUDIO_STREAM_PERIOD_FRAMES;
    return want;
}

/* Прочитать один период из shm-кольца в DMA-буфер слота. */
static uint32_t ac97_read_ring(uint8_t *dst, uint32_t want)
{
    uint32_t cap, write, read, avail, got, i, pos, rem, out;
    uint8_t *base;
    if (!g_ac97_sink.ring || !g_ac97_sink.mem) {
        ac97_zero_bytes(dst, want * 4u);
        return 0u;
    }
    cap = g_ac97_sink.ring->capacity_frames;
    if (cap == 0u) {
        ac97_zero_bytes(dst, want * 4u);
        return 0u;
    }
    write = g_ac97_sink.ring->write_frames;
    read = g_ac97_sink.ring->read_frames;
    avail = write - read;
    if (avail > cap)
        avail = 0u;
    got = avail >= want ? want : avail;
    base = g_ac97_sink.mem + AUDIO_STREAM_RING_HEADER;
    pos = read % cap;
    rem = got;
    out = 0u;
    while (rem > 0u) {
        uint32_t chunk = cap - pos;
        if (chunk > rem)
            chunk = rem;
        for (i = 0u; i < chunk * 4u; i++)
            dst[out * 4u + i] = base[pos * 4u + i];
        out += chunk;
        pos += chunk;
        if (pos >= cap)
            pos = 0u;
        rem -= chunk;
    }
    for (i = got * 4u; i < want * 4u; i++)
        dst[i] = 0u;
    if (got < want)
        g_ac97_sink.ring->underruns++;
    g_ac97_sink.ring->read_frames = read + got;
    return got;
}

static void ac97_play_start(const uint32_t want)
{
    uint8_t *bdl = g_ac97_dma;
    uint8_t *pcm = g_ac97_dma + AC97_BDL_BYTES;
    unsigned i;

    ac97_build_bdl(bdl, g_play_pcm_phys, want);
    ac97_zero_bytes(pcm, AC97_PCM_BYTES);
    /* Предзаполнить первые два слота, чтобы старт шёл без провала. */
    {
        int tries;
        for (tries = 0; tries < 15; tries++) {
            uint32_t cap = g_ac97_sink.ring ?
                           g_ac97_sink.ring->capacity_frames : 0u;
            uint32_t avail = 0u;
            if (cap) {
                avail = g_ac97_sink.ring->write_frames -
                        g_ac97_sink.ring->read_frames;
                if (avail > cap)
                    avail = 0u;
            }
            if (avail >= want * 2u)
                break;
            delta_sleep(2);
        }
    }
    (void)ac97_read_ring(pcm, want);
    (void)ac97_read_ring(pcm + AC97_PERIOD_BYTES, want);
    for (i = 2u; i < AC97_PERIODS; i++)
        ac97_zero_bytes(pcm + i * AC97_PERIOD_BYTES, want * 4u);
    g_play_fill = 2u;
    ac97_play_dma_start();
    g_play_active = 1;
    g_next_tick_ms = delta_uptime_ms() + 20u;
}

static void ac97_cap_start(const uint32_t cwant)
{
    uint8_t *bdl = g_ac97_dma + AC97_DIR_BYTES;
    uint8_t *pcm = g_ac97_dma + AC97_DIR_BYTES + AC97_BDL_BYTES;

    ac97_build_bdl(bdl, g_cap_pcm_phys, cwant);
    ac97_zero_bytes(pcm, AC97_PCM_BYTES);
    ac97_cap_dma_start();
    g_cap_active = 1;
    g_cap_last_civ = ac97_civ(g_ac97_pi);
    if (!g_play_active)
        g_next_tick_ms = delta_uptime_ms() + 20u;
}

int delta_driver_service(void)
{
    struct audio_stream_msg msg;
    uint32_t want, cwant, now, civ;
    int play_on, cap_on;

    while (delta_ipc_recv(AUDIO_STREAM_IPC_REQ, &msg,
                          (unsigned)sizeof(msg)) > 0)
        audio_stream_handle_msg(&g_ac97_sink, &msg);

    play_on = g_ac97_sink.opened && g_ac97_sink.running &&
              g_ac97_sink.ring != 0 && g_ac97_sink.mem != 0 &&
              g_ac97_dma != 0;
    cap_on = g_ac97_sink.cap_opened && g_ac97_sink.cap_running &&
             g_ac97_sink.cap_ring != 0 && g_ac97_dma != 0;

    want = ac97_period_frames(g_ac97_sink.period_frames);
    cwant = ac97_period_frames(g_ac97_sink.cap_period_frames);

    if (!play_on && g_play_active) {
        ac97_play_dma_stop();
        g_play_active = 0;
    }
    if (!cap_on && g_cap_active) {
        ac97_cap_dma_stop();
        g_cap_active = 0;
    }
    if (play_on && !g_play_active)
        ac97_play_start(want);
    if (cap_on && !g_cap_active)
        ac97_cap_start(cwant);
    if (!g_play_active && !g_cap_active)
        return 0;

    /* Один тик на период: драйвер сам задаёт темп, без start/stop каждый такт. */
    now = delta_uptime_ms();
    if ((int32_t)(g_next_tick_ms - now) > 0)
        delta_sleep(g_next_tick_ms - now);
    now = delta_uptime_ms();
    g_next_tick_ms = now + 20u;

    if (g_play_active) {
        uint8_t *pcm = g_ac97_dma + AC97_BDL_BYTES;
        uint32_t slot;
        if (g_play_fill >= AC97_PERIODS) {
            g_play_fill = 0u;
        }
        civ = ac97_civ(g_ac97_po) % AC97_BDL_ENTRIES;
        slot = civ % AC97_PERIODS;
        if (g_play_fill == slot) {
            /* Не перезаписываем играющий сейчас слот. */
            g_ac97_sink.ring->underruns++;
            g_play_fill = (slot + 1u) % AC97_PERIODS;
        }
        (void)ac97_read_ring(pcm + g_play_fill * AC97_PERIOD_BYTES, want);
        g_play_fill = (g_play_fill + 1u) % AC97_PERIODS;
        ac97_lvi_keep_ahead(g_ac97_po, civ);
    }
    if (g_cap_active) {
        uint8_t *pcm = g_ac97_dma + AC97_DIR_BYTES + AC97_BDL_BYTES;
        civ = ac97_civ(g_ac97_pi) % AC97_BDL_ENTRIES;
        if (civ != g_cap_last_civ) {
            uint32_t slot = (civ + AC97_PERIODS - 1u) % AC97_PERIODS;
            g_cap_last_civ = civ;
            audio_stream_write_capture(&g_ac97_sink,
                                       (const int16_t *)(const void *)
                                           (pcm + slot * AC97_PERIOD_BYTES),
                                       cwant);
        }
        ac97_lvi_keep_ahead(g_ac97_pi, civ);
    }
    return 1;
}

unsigned delta_driver_service_interval_ms(void)
{
    return audio_stream_interval_ms(&g_ac97_sink);
}

DELTA_DRIVER_REGISTER("qemu-ac97", "1.0.0", "alsa", qemu_ac97_init, 0);
