/* programs/meteorit-audio/main.c — единый аудиосервер DeltaOS (PipeWire-style).
 * Единолично владеет аудиовыходом/входом: декодирует любые поддерживаемые
 * форматы, смешивает несколько потоков в канонический S16 stereo 48 кГц и
 * передаёт результат активному аудиодрайверу через общее shm-кольцо. */
#include "libdelta.h"
#include "meteorit_audio.h"
#include "meteorit_audio_driver.h"
#include <pthread.h>

#define MA_QUEUE_CAP 16u
#define MA_MAX_STREAMS 8u
#define MA_PERIOD_FRAMES AUDIO_STREAM_PERIOD_FRAMES
#define MA_RATE 48000u

static char g_queue[MA_QUEUE_CAP][METEORIT_AUDIO_EVENT_MAX];
static volatile unsigned g_q_head;
static volatile unsigned g_q_tail;

typedef struct ma_stream {
    int active;
    meteorit_audio_sound_t sound;
    uint32_t pos;
    uint32_t total;
} ma_stream_t;

static ma_stream_t g_streams[MA_MAX_STREAMS];
static int16_t g_mix[MA_PERIOD_FRAMES * 2u];
static int16_t g_tmp[MA_PERIOD_FRAMES * 2u];

static int g_drv_pid = -1;
static int g_drv_shm_id = -1;
static uint8_t *g_drv_mem;
static struct audio_stream_ring *g_drv_ring;

static char *ma_put(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *ma_uint(char *p, uint32_t v)
{
    char tmp[16];
    unsigned n = 0u;
    if (!v) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static void ma_zero(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static void ma_log_driver(const char *name, int pid)
{
    char line[160];
    char *p = line;
    p = ma_put(p, "METEORIT-AUDIO: driver=");
    p = ma_put(p, name);
    p = ma_put(p, " pid=");
    p = ma_uint(p, (uint32_t)(pid > 0 ? pid : 0));
    p = ma_put(p, " opened\n");
    *p = '\0';
    delta_serial_print(line);
}

static int ma_try_open_driver(void)
{
    static const char *const names[] = {
        "qemu-ac97.drv", "qemu-ac97",
        "intel-hda.drv", "intel-hda",
        "es1371.drv", "es1371",
        "sb16.drv", "sb16",
        "usb-audio.drv", "usb-audio"
    };
    unsigned i;

    if (g_drv_pid > 0 && g_drv_ring)
        return 1;
    for (i = 0u; i < (unsigned)(sizeof(names) / sizeof(names[0])); i++) {
        int pid = delta_find_process(names[i]);
        int shm;
        uint8_t *mem;
        struct audio_stream_ring *ring;
        struct audio_stream_msg msg;
        if (pid <= 0)
            continue;
        shm = delta_shm_create(0u, AUDIO_STREAM_SHM_BYTES);
        if (shm <= 0)
            continue;
        mem = (uint8_t *)delta_shm_attach(shm);
        if (!mem) {
            (void)delta_shm_destroy(shm);
            continue;
        }
        ma_zero(mem, AUDIO_STREAM_SHM_BYTES);
        ring = (struct audio_stream_ring *)(void *)mem;
        ring->write_frames = 0u;
        ring->read_frames = 0u;
        ring->capacity_frames =
            (AUDIO_STREAM_SHM_BYTES - AUDIO_STREAM_RING_HEADER) / 4u;
        ring->sample_rate = MA_RATE;
        ring->channels = 2u;
        ring->bits = 16u;
        ring->running = 0u;
        ma_zero(&msg, (unsigned)sizeof(msg));
        msg.cmd = AUDIO_STREAM_CMD_OPEN;
        msg.shm_id = (uint32_t)shm;
        msg.rate = MA_RATE;
        msg.channels = 2u;
        msg.bits = 16u;
        msg.format = AUDIO_STREAM_FMT_S16LE;
        msg.ring_frames = ring->capacity_frames;
        msg.period_frames = MA_PERIOD_FRAMES;
        msg.caps = AUDIO_STREAM_CAP_PLAYBACK | AUDIO_STREAM_CAP_CAPTURE;
        if (delta_ipc_send(pid, AUDIO_STREAM_IPC_REQ, &msg,
                           (unsigned)sizeof(msg)) == 0) {
            msg.cmd = AUDIO_STREAM_CMD_START;
            (void)delta_ipc_send(pid, AUDIO_STREAM_IPC_REQ, &msg,
                                 (unsigned)sizeof(msg));
            g_drv_pid = pid;
            g_drv_shm_id = shm;
            g_drv_mem = mem;
            g_drv_ring = ring;
            ma_log_driver(names[i], pid);
            return 1;
        }
        (void)delta_shm_detach(mem);
        (void)delta_shm_destroy(shm);
    }
    return 0;
}

static void ma_stream_add(const char *event)
{
    int slot = -1;
    unsigned i;
    meteorit_audio_sound_t snd;
    uint32_t total;
    char line[256];
    char *p;

    if (!event || !event[0])
        return;
    if (!meteorit_audio_decode_theme(event, &snd)) {
        p = line;
        p = ma_put(p, "METEORIT-AUDIO: event decode failed event=");
        p = ma_put(p, event);
        p = ma_put(p, "\n");
        *p = '\0';
        delta_serial_print(line);
        return;
    }
    for (i = 0u; i < MA_MAX_STREAMS; i++) {
        if (!g_streams[i].active) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        delta_serial_print("METEORIT-AUDIO: stream limit reached\n");
        meteorit_audio_free(&snd);
        return;
    }
    total = (uint32_t)(((uint64_t)snd.frames * MA_RATE + snd.rate - 1u) /
                       snd.rate);
    g_streams[slot].active = 1;
    g_streams[slot].sound = snd;
    g_streams[slot].pos = 0u;
    g_streams[slot].total = total;
    p = line;
    p = ma_put(p, "METEORIT-AUDIO: event=");
    p = ma_put(p, event);
    p = ma_put(p, " format=");
    p = ma_put(p, meteorit_audio_format_name(snd.format));
    p = ma_put(p, " frames=");
    p = ma_uint(p, total);
    p = ma_put(p, " rate=48000 s16stereo\n");
    *p = '\0';
    delta_serial_print(line);
}

static void ma_enqueue(const char *event)
{
    unsigned idx, i;
    if (!event || !event[0])
        return;
    if (g_q_tail - g_q_head >= MA_QUEUE_CAP) {
        delta_serial_print("METEORIT-AUDIO: queue full, event dropped\n");
        return;
    }
    idx = g_q_tail % MA_QUEUE_CAP;
    for (i = 0u; i + 1u < METEORIT_AUDIO_EVENT_MAX && event[i]; i++)
        g_queue[idx][i] = event[i];
    g_queue[idx][i] = '\0';
    g_q_tail++;
}

static void ma_mix_and_write(void)
{
    unsigned i;
    uint32_t j;
    int any = 0;

    ma_zero(g_mix, (unsigned)sizeof(g_mix));
    for (i = 0u; i < MA_MAX_STREAMS; i++) {
        uint32_t left, chunk, got;
        if (!g_streams[i].active)
            continue;
        left = g_streams[i].total - g_streams[i].pos;
        chunk = left > MA_PERIOD_FRAMES ? MA_PERIOD_FRAMES : left;
        got = meteorit_audio_render_s16_range(&g_streams[i].sound, MA_RATE,
                                              g_streams[i].pos, g_tmp, chunk);
        for (j = 0u; j < got * 2u; j++) {
            int32_t sum = (int32_t)g_mix[j] + (int32_t)g_tmp[j];
            if (sum > 32767)
                sum = 32767;
            if (sum < -32768)
                sum = -32768;
            g_mix[j] = (int16_t)sum;
        }
        g_streams[i].pos += got;
        if (g_streams[i].pos >= g_streams[i].total || got == 0u) {
            meteorit_audio_free(&g_streams[i].sound);
            g_streams[i].active = 0;
        }
        any = 1;
    }
    if (!any && !g_drv_ring)
        return;
    if (g_drv_ring) {
        uint32_t cap = g_drv_ring->capacity_frames;
        uint32_t wr = g_drv_ring->write_frames;
        uint32_t rd = g_drv_ring->read_frames;
        int wait = 0;
        if (cap == 0u)
            return;
        while (cap - (wr - rd) < MA_PERIOD_FRAMES && wait < 200) {
            delta_sleep(1);
            wait++;
            rd = g_drv_ring->read_frames;
        }
        if (cap - (wr - rd) >= MA_PERIOD_FRAMES) {
            uint8_t *base = g_drv_mem + AUDIO_STREAM_RING_HEADER;
            uint32_t pos = wr % cap;
            uint32_t rem = MA_PERIOD_FRAMES;
            uint32_t out = 0u;
            while (rem > 0u) {
                uint32_t n = cap - pos;
                if (n > rem)
                    n = rem;
                for (j = 0u; j < n * 4u; j++)
                    base[pos * 4u + j] = ((uint8_t *)g_mix)[out * 4u + j];
                pos += n;
                if (pos >= cap)
                    pos = 0u;
                out += n;
                rem -= n;
            }
            g_drv_ring->write_frames = wr + MA_PERIOD_FRAMES;
        } else {
            g_drv_ring->underruns++;
        }
    }
}

static void *ma_worker(void *arg)
{
    uint32_t next_ms = delta_uptime_ms();
    uint32_t last_drv_try = next_ms;
    (void)arg;
    delta_serial_print("METEORIT-AUDIO: playback thread ready\n");
    for (;;) {
        unsigned i, any = 0;
        while (g_q_head != g_q_tail) {
            char event[METEORIT_AUDIO_EVENT_MAX];
            unsigned idx = g_q_head % MA_QUEUE_CAP;
            for (i = 0u; i + 1u < (unsigned)sizeof(event); i++) {
                event[i] = g_queue[idx][i];
                if (!event[i])
                    break;
            }
            event[i] = '\0';
            g_q_head++;
            ma_stream_add(event);
        }
        for (i = 0u; i < MA_MAX_STREAMS; i++)
            if (g_streams[i].active)
                any = 1;
        if (!g_drv_ring &&
            (int32_t)(delta_uptime_ms() - last_drv_try) >= 1000) {
            last_drv_try = delta_uptime_ms();
            (void)ma_try_open_driver();
        }
        if (any) {
            uint32_t now;
            ma_mix_and_write();
            next_ms += 20u;
            now = delta_uptime_ms();
            if ((int32_t)(next_ms - now) > 0)
                delta_sleep(next_ms - now);
            else if ((int32_t)(now - next_ms) > 200)
                next_ms = now;
        } else {
            delta_sleep(10);
            next_ms = delta_uptime_ms();
        }
    }
    return 0;
}

int delta_main(unsigned drive)
{
    char theme[64];
    char line[160];
    char *p;
    pthread_t worker;
    pthread_attr_t attr;
    int thread_rc;
    (void)drive;

    (void)delta_set_process_name("meteorit-audio.elf");
    theme[0] = '\0';
    (void)meteorit_audio_theme_name(theme, (uint32_t)sizeof(theme));
    p = line;
    p = ma_put(p, "METEORIT-AUDIO: subsystem ready theme=");
    p = ma_put(p, theme[0] ? theme : METEORIT_AUDIO_THEME_DEFAULT);
    p = ma_put(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    if (!ma_try_open_driver())
        delta_serial_print("METEORIT-AUDIO: no output driver yet\n");
    pthread_attr_init(&attr);
    (void)pthread_attr_setguardsize(&attr, 0);
    thread_rc = pthread_create(&worker, &attr, ma_worker, 0);
    pthread_attr_destroy(&attr);
    if (thread_rc == 0)
        (void)pthread_detach(worker);
    else
        delta_serial_print("METEORIT-AUDIO: thread create failed\n");

    for (;;) {
        char event[METEORIT_AUDIO_EVENT_MAX];
        int from = 0;
        int n = delta_ipc_recv_from(METEORIT_AUDIO_IPC_REQ, event,
                                    (unsigned)sizeof(event) - 1u, &from);
        if (n > 0) {
            if (n >= (int)sizeof(event))
                n = (int)sizeof(event) - 1;
            event[n] = '\0';
            ma_enqueue(event);
            if (from > 0) {
                char ok = '1';
                (void)delta_ipc_send(from, METEORIT_AUDIO_IPC_RESP, &ok, 1u);
            }
        } else {
            (void)delta_ipc_wait(METEORIT_AUDIO_IPC_REQ, 500u);
        }
    }
}
