#ifndef DRIVERS_AUDIO_STARTUP_SOUND_H
#define DRIVERS_AUDIO_STARTUP_SOUND_H

/* Общий загрузчик системного звука запуска для audio-драйверов.
 * Файл лежит в /system/resources/audio/default/system_startup.wav (PCM,
 * обычно 11025 Гц mono 8-bit). Если файла нет, драйвер играет короткий beep. */

#include "libdelta.h"

#define AUDIO_STARTUP_PATH      "/system/resources/audio/default/system_startup.wav"
#define AUDIO_STARTUP_MAX_WAV   (64u * 1024u)

typedef struct audio_startup_wav {
    const uint8_t *data;
    uint32_t len;
    uint32_t rate;
    uint32_t channels;
    uint32_t bits;
    uint32_t data_off;
    uint32_t data_len;
} audio_startup_wav_t;

static inline uint32_t audio_get_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static inline uint32_t audio_get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int audio_tag_eq(const uint8_t *p, const char *tag)
{
    return p[0] == (uint8_t)tag[0] && p[1] == (uint8_t)tag[1] &&
           p[2] == (uint8_t)tag[2] && p[3] == (uint8_t)tag[3];
}

static inline int audio_startup_load(audio_startup_wav_t *out, uint8_t *buf,
                              unsigned cap)
{
    unsigned len = 0;
    uint32_t pos = 12;
    int have_fmt = 0, have_data = 0;

    if (!out || !buf || cap < 44)
        return 0;
    if (!fs_file_read(AUDIO_STARTUP_PATH, buf, cap, &len) || len < 44 ||
        !audio_tag_eq(buf, "RIFF") || !audio_tag_eq(buf + 8, "WAVE"))
        return 0;
    out->data = buf;
    out->len = len;
    while (pos + 8u <= len) {
        const uint8_t *ch = buf + pos;
        uint32_t size = audio_get_le32(ch + 4);
        uint32_t body = pos + 8u;
        if (size > len - body)
            break;
        if (audio_tag_eq(ch, "fmt ") && size >= 16u) {
            uint32_t fmt = audio_get_le16(buf + body);
            out->channels = audio_get_le16(buf + body + 2u);
            out->rate = audio_get_le32(buf + body + 4u);
            out->bits = audio_get_le16(buf + body + 14u);
            if (fmt != 1u || (out->channels != 1u && out->channels != 2u) ||
                (out->bits != 8u && out->bits != 16u) ||
                out->rate < 4000u || out->rate > 96000u)
                return 0;
            have_fmt = 1;
        } else if (audio_tag_eq(ch, "data")) {
            out->data_off = body;
            out->data_len = size;
            have_data = 1;
        }
        pos = body + size + (size & 1u);
    }
    if (!have_fmt || !have_data || out->data_len == 0)
        return 0;
    return 1;
}

static inline uint32_t audio_startup_src_frames(const audio_startup_wav_t *w)
{
    uint32_t frame_bytes;

    if (!w || (w->bits != 8u && w->bits != 16u) || !w->channels)
        return 0;
    frame_bytes = w->channels * (w->bits / 8u);
    return frame_bytes ? w->data_len / frame_bytes : 0;
}

static inline uint32_t audio_startup_total_frames(const audio_startup_wav_t *w,
                                           uint32_t out_rate)
{
    uint64_t src, total;

    if (!w || !w->rate || !out_rate)
        return 0;
    src = audio_startup_src_frames(w);
    total = (src * (uint64_t)out_rate + w->rate - 1u) / w->rate;
    return (uint32_t)total;
}

static inline int16_t audio_startup_src_sample(const audio_startup_wav_t *w,
                                        uint64_t frame, unsigned channel)
{
    uint32_t ch = w->channels;
    uint32_t bytes = w->bits / 8u;
    uint64_t idx = (frame * ch + (ch == 1u ? 0u : channel)) * bytes;
    const uint8_t *p;

    if (ch == 1u && channel > 0u)
        idx = frame * bytes;
    if (idx + bytes > w->data_len)
        return 0;
    p = w->data + w->data_off + idx;
    if (w->bits == 8u)
        return (int16_t)(((int32_t)p[0] - 128) * 256);
    return (int16_t)((int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)));
}

static inline uint32_t audio_startup_render(const audio_startup_wav_t *w,
                                     uint32_t out_start, uint32_t frames,
                                     uint32_t out_rate, int16_t *out)
{
    uint32_t src_frames = audio_startup_src_frames(w);
    uint32_t i;

    if (!w || !out || !out_rate)
        return 0;
    for (i = 0; i < frames; i++) {
        uint64_t of = (uint64_t)out_start + i;
        uint64_t sf = of * w->rate / out_rate;
        int16_t l = 0, r = 0;
        if (src_frames && sf < src_frames) {
            l = audio_startup_src_sample(w, sf, 0);
            r = (w->channels == 2u) ?
                audio_startup_src_sample(w, sf, 1) : l;
        }
        out[i * 2u] = l;
        out[i * 2u + 1u] = r;
    }
    return frames;
}

static inline uint32_t audio_startup_render_u8(const audio_startup_wav_t *w,
                                        uint32_t out_start, uint32_t frames,
                                        uint32_t out_rate, uint8_t *out)
{
    uint32_t src_frames = audio_startup_src_frames(w);
    uint32_t i;

    if (!w || !out || !out_rate)
        return 0;
    for (i = 0; i < frames; i++) {
        uint64_t of = (uint64_t)out_start + i;
        uint64_t sf = of * w->rate / out_rate;
        int16_t s = 0;
        if (src_frames && sf < src_frames)
            s = audio_startup_src_sample(w, sf, 0);
        out[i] = (uint8_t)(((int32_t)s + 32768) >> 8);
    }
    return frames;
}

static inline char *audio_startup_append(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static inline void audio_startup_log(const char *driver, int loaded)
{
    char line[128];
    char *p = line;

    p = audio_startup_append(p, "AUDIO: startup=");
    p = audio_startup_append(p, loaded ? "file" : "beep");
    p = audio_startup_append(p, " driver=");
    p = audio_startup_append(p, driver ? driver : "?");
    p = audio_startup_append(p, "\n");
    *p = '\0';
    delta_serial_print(line);
}

#endif /* DRIVERS_AUDIO_STARTUP_SOUND_H */
