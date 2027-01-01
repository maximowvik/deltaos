/* meteorit_audio.c — ядро подсистемы meteorit-audio.
 * Декодеры: WAV (PCM u8/s16/s24/s32, mono/stereo), AIFF/AIFC (PCM s8/s16/
 * s24/s32 BE), AU/SND (линейный 8/16/24/32 BE). Формат определяется по
 * магии контейнера, поэтому один API обслуживает разные форматы. */
#include "meteorit_audio.h"

#include <stdlib.h>
#include "libdelta.h"
#include "minimp3.h"

#define DR_FLAC_NO_STDIO
#include "dr_flac.h"
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

static void ma_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static uint32_t ma_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t ma_be16(const uint8_t *p)
{
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}

static uint32_t ma_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t ma_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int ma_tag(const uint8_t *p, const char *tag)
{
    return p[0] == (uint8_t)tag[0] && p[1] == (uint8_t)tag[1] &&
           p[2] == (uint8_t)tag[2] && p[3] == (uint8_t)tag[3];
}

static int ma_valid_pcm(uint32_t channels, uint32_t rate, uint32_t bits)
{
    if (channels < 1u || channels > 2u)
        return 0;
    if (bits != 8u && bits != 16u && bits != 24u && bits != 32u)
        return 0;
    if (rate < 4000u || rate > 192000u)
        return 0;
    return 1;
}

static int ma_is_pcm_s16(meteorit_audio_format_t format)
{
    return format == METEORIT_AUDIO_FORMAT_MP3 ||
           format == METEORIT_AUDIO_FORMAT_FLAC ||
           format == METEORIT_AUDIO_FORMAT_OGG ||
           format == METEORIT_AUDIO_FORMAT_PCM_S16;
}

const char *meteorit_audio_format_name(meteorit_audio_format_t format)
{
    switch (format) {
    case METEORIT_AUDIO_FORMAT_WAV: return "wav";
    case METEORIT_AUDIO_FORMAT_AIFF: return "aiff";
    case METEORIT_AUDIO_FORMAT_AU: return "au";
    case METEORIT_AUDIO_FORMAT_MP3: return "mp3";
    case METEORIT_AUDIO_FORMAT_FLAC: return "flac";
    case METEORIT_AUDIO_FORMAT_OGG: return "ogg";
    case METEORIT_AUDIO_FORMAT_PCM_S16: return "pcm";
    default: return "unknown";
    }
}

meteorit_audio_format_t meteorit_audio_probe(const void *buf, uint32_t size)
{
    const uint8_t *p = (const uint8_t *)buf;
    if (!p)
        return METEORIT_AUDIO_FORMAT_UNKNOWN;
    if (size >= 12u && ma_tag(p, "RIFF") && ma_tag(p + 8u, "WAVE"))
        return METEORIT_AUDIO_FORMAT_WAV;
    if (size >= 12u && ma_tag(p, "FORM") &&
        (ma_tag(p + 8u, "AIFF") || ma_tag(p + 8u, "AIFC")))
        return METEORIT_AUDIO_FORMAT_AIFF;
    if (size >= 24u && ma_tag(p, ".snd"))
        return METEORIT_AUDIO_FORMAT_AU;
    if (size >= 4u && ma_tag(p, "fLaC"))
        return METEORIT_AUDIO_FORMAT_FLAC;
    if (size >= 4u && ma_tag(p, "OggS"))
        return METEORIT_AUDIO_FORMAT_OGG;
    if (size >= 3u && p[0] == 'I' && p[1] == 'D' && p[2] == '3')
        return METEORIT_AUDIO_FORMAT_MP3;
    if (size >= 4u && p[0] == 0xFFu && (p[1] & 0xE0u) == 0xE0u) {
        uint32_t ver = (p[1] >> 3) & 3u;
        uint32_t layer = (p[1] >> 1) & 3u;
        uint32_t br = (p[2] >> 4) & 0xFu;
        uint32_t sr = (p[2] >> 2) & 3u;
        if (ver != 1u && layer != 0u && br != 0u && br != 15u && sr != 3u)
            return METEORIT_AUDIO_FORMAT_MP3;
    }
    return METEORIT_AUDIO_FORMAT_UNKNOWN;
}

static int ma_parse_wav(const uint8_t *buf, uint32_t size,
                        meteorit_audio_sound_t *out)
{
    uint32_t pos = 12u;
    int have_fmt = 0, have_data = 0;
    uint32_t format = 0, channels = 0, rate = 0, bits = 0;
    uint32_t data_off = 0, data_len = 0;

    if (size < 12u || !ma_tag(buf, "RIFF") || !ma_tag(buf + 8u, "WAVE"))
        return 0;
    while (pos + 8u <= size) {
        const uint8_t *ch = buf + pos;
        uint32_t len = ma_le32(ch + 4u);
        uint32_t body = pos + 8u;
        if (len > size - body)
            len = size - body;
        if (ma_tag(ch, "fmt ") && len >= 16u) {
            format = ma_le16(buf + body);
            channels = ma_le16(buf + body + 2u);
            rate = ma_le32(buf + body + 4u);
            bits = ma_le16(buf + body + 14u);
            if (format == 0xFFFEu && len >= 26u)
                format = ma_le16(buf + body + 24u);
            have_fmt = 1;
        } else if (ma_tag(ch, "data")) {
            data_off = body;
            data_len = len;
            have_data = 1;
        }
        pos = body + len + (len & 1u);
        if (have_fmt && have_data)
            break;
    }
    if (!have_fmt || !have_data || format != 1u ||
        !ma_valid_pcm(channels, rate, bits))
        return 0;
    out->format = METEORIT_AUDIO_FORMAT_WAV;
    out->rate = rate;
    out->channels = channels;
    out->bits = bits;
    out->data = buf + data_off;
    out->data_bytes = data_len;
    out->frames = data_len / (channels * (bits / 8u));
    return out->frames != 0u;
}

static uint32_t ma_read_extended80(const uint8_t *p)
{
    int exp = ((int)(p[0] & 0x7Fu) << 8) | p[1];
    uint32_t mant = ma_be32(p + 2u);
    int shift;
    if (exp == 0 || mant == 0u)
        return 0;
    shift = exp - 16383 - 31;
    if (shift >= 0) {
        if (shift > 8)
            return 0;
        return mant << shift;
    }
    if (-shift >= 32)
        return 0;
    return mant >> (-shift);
}

static int ma_parse_aiff(const uint8_t *buf, uint32_t size,
                         meteorit_audio_sound_t *out)
{
    uint32_t pos = 12u;
    int have_comm = 0, have_ssnd = 0;
    uint32_t channels = 0, bits = 0, rate = 0;
    uint32_t data_off = 0, data_len = 0;

    if (size < 12u || !ma_tag(buf, "FORM") ||
        (!ma_tag(buf + 8u, "AIFF") && !ma_tag(buf + 8u, "AIFC")))
        return 0;
    while (pos + 8u <= size) {
        const uint8_t *ch = buf + pos;
        uint32_t len = ma_be32(ch + 4u);
        uint32_t body = pos + 8u;
        if (len > size - body)
            len = size - body;
        if (ma_tag(ch, "COMM") && len >= 18u) {
            channels = ma_be16(buf + body);
            bits = ma_be16(buf + body + 6u);
            rate = ma_read_extended80(buf + body + 8u);
            have_comm = 1;
        } else if (ma_tag(ch, "SSND") && len >= 8u) {
            uint32_t off = ma_be32(buf + body);
            if (off <= len - 8u) {
                data_off = body + 8u + off;
                data_len = len - 8u - off;
            }
            have_ssnd = 1;
        }
        pos = body + len + (len & 1u);
        if (have_comm && have_ssnd)
            break;
    }
    if (!have_comm || !have_ssnd || !ma_valid_pcm(channels, rate, bits))
        return 0;
    out->format = METEORIT_AUDIO_FORMAT_AIFF;
    out->rate = rate;
    out->channels = channels;
    out->bits = bits;
    out->data = buf + data_off;
    out->data_bytes = data_len;
    out->frames = data_len / (channels * (bits / 8u));
    return out->frames != 0u;
}

static int ma_parse_au(const uint8_t *buf, uint32_t size,
                       meteorit_audio_sound_t *out)
{
    uint32_t off, data_len, enc, rate, channels, bits;
    if (size < 24u || !ma_tag(buf, ".snd"))
        return 0;
    off = ma_be32(buf + 4u);
    data_len = ma_be32(buf + 8u);
    enc = ma_be32(buf + 12u);
    rate = ma_be32(buf + 16u);
    channels = ma_be32(buf + 20u);
    if (off < 24u || off > size)
        return 0;
    if (data_len == 0xFFFFFFFFu || data_len > size - off)
        data_len = size - off;
    if (enc == 2u) bits = 8u;
    else if (enc == 3u) bits = 16u;
    else if (enc == 4u) bits = 24u;
    else if (enc == 5u) bits = 32u;
    else return 0;
    if (!ma_valid_pcm(channels, rate, bits))
        return 0;
    out->format = METEORIT_AUDIO_FORMAT_AU;
    out->rate = rate;
    out->channels = channels;
    out->bits = bits;
    out->data = buf + off;
    out->data_bytes = data_len;
    out->frames = data_len / (channels * (bits / 8u));
    return out->frames != 0u;
}

static uint32_t ma_mp3_data_start(const uint8_t *buf, uint32_t size)
{
    uint32_t pos = 0u;
    if (size >= 10u && buf[0] == 'I' && buf[1] == 'D' && buf[2] == '3') {
        uint32_t tag = ((uint32_t)(buf[6] & 0x7Fu) << 21) |
                       ((uint32_t)(buf[7] & 0x7Fu) << 14) |
                       ((uint32_t)(buf[8] & 0x7Fu) << 7) |
                       (uint32_t)(buf[9] & 0x7Fu);
        pos = 10u + tag;
        if (pos > size)
            pos = 0u;
    }
    return pos;
}

static int ma_parse_mp3(const uint8_t *buf, uint32_t size,
                        meteorit_audio_sound_t *out)
{
    mp3dec_t dec;
    mp3dec_frame_info_t info;
    int16_t *tmp;
    int16_t *pcm = 0;
    uint32_t start = ma_mp3_data_start(buf, size);
    uint32_t off, total = 0u, rate = 0u, channels = 0u;
    uint32_t written = 0u;

    if (size - start < 4u)
        return 0;
    tmp = (int16_t *)delta_alloc(MINIMP3_MAX_SAMPLES_PER_FRAME *
                                 (uint32_t)sizeof(int16_t));
    if (!tmp)
        return 0;
    mp3dec_init(&dec);
    off = start;
    while (off + 4u <= size) {
        int samples = mp3dec_decode_frame(&dec, buf + off,
                                          (int)(size - off), tmp, &info);
        if (info.frame_bytes <= 0)
            break;
        off += (uint32_t)info.frame_bytes;
        if (samples <= 0)
            continue;
        if (info.hz <= 0 || info.channels < 1 || info.channels > 2)
            break;
        if (!rate) {
            rate = (uint32_t)info.hz;
            channels = (uint32_t)info.channels;
        } else if ((uint32_t)info.hz != rate ||
                   (uint32_t)info.channels != channels) {
            continue;
        }
        total += (uint32_t)samples;
        if (total > 8000000u)
            break;
    }
    if (!total || !rate || !channels) {
        delta_free(tmp);
        return 0;
    }
    pcm = (int16_t *)delta_alloc(total * channels * (uint32_t)sizeof(int16_t));
    if (!pcm) {
        delta_free(tmp);
        return 0;
    }
    mp3dec_init(&dec);
    off = start;
    while (off + 4u <= size && written < total) {
        int samples = mp3dec_decode_frame(&dec, buf + off,
                                          (int)(size - off), tmp, &info);
        uint32_t i, count;
        if (info.frame_bytes <= 0)
            break;
        off += (uint32_t)info.frame_bytes;
        if (samples <= 0 || (uint32_t)info.hz != rate ||
            (uint32_t)info.channels != channels)
            continue;
        count = (uint32_t)samples * channels;
        if (written + (uint32_t)samples > total)
            count = (total - written) * channels;
        for (i = 0u; i < count; i++)
            pcm[written * channels + i] = tmp[i];
        written += count / channels;
    }
    delta_free(tmp);
    if (!written) {
        delta_free(pcm);
        return 0;
    }
    out->format = METEORIT_AUDIO_FORMAT_MP3;
    out->rate = rate;
    out->channels = channels;
    out->bits = 16u;
    out->frames = written;
    out->data = (const uint8_t *)pcm;
    out->data_bytes = written * channels * (uint32_t)sizeof(int16_t);
    out->file_data = (uint8_t *)pcm;
    out->file_size = out->data_bytes;
    return 1;
}

static int ma_parse_flac(const uint8_t *buf, uint32_t size,
                         meteorit_audio_sound_t *out)
{
    drflac *fl;
    unsigned int channels = 0, rate = 0;
    drflac_uint64 total, want, got;
    const drflac_uint64 max_frames = 8000000u;
    drflac_int16 *pcm;
    uint32_t bytes;

    if (size < 4u || !ma_tag(buf, "fLaC"))
        return 0;
    fl = drflac_open_memory(buf, (size_t)size, 0);
    if (!fl)
        return 0;
    channels = (unsigned int)fl->channels;
    rate = (unsigned int)fl->sampleRate;
    total = fl->totalPCMFrameCount;
    if (channels < 1u || channels > 2u ||
        rate < 4000u || rate > 192000u) {
        drflac_close(fl);
        return 0;
    }
    want = total ? total : max_frames;
    if (want > max_frames)
        want = max_frames;
    if (want == 0u) {
        drflac_close(fl);
        return 0;
    }
    if (want > (drflac_uint64)0xFFFFFFFFu /
                   (channels * (unsigned int)sizeof(drflac_int16))) {
        drflac_close(fl);
        return 0;
    }
    pcm = (drflac_int16 *)delta_alloc(
        (uint32_t)(want * channels * (unsigned int)sizeof(drflac_int16)));
    if (!pcm) {
        drflac_close(fl);
        return 0;
    }
    got = drflac_read_pcm_frames_s16(fl, want, pcm);
    drflac_close(fl);
    if (!got) {
        delta_free(pcm);
        return 0;
    }
    bytes = (uint32_t)(got * channels * (unsigned int)sizeof(drflac_int16));
    out->format = METEORIT_AUDIO_FORMAT_FLAC;
    out->rate = rate;
    out->channels = channels;
    out->bits = 16u;
    out->frames = (uint32_t)got;
    out->data = (const uint8_t *)pcm;
    out->data_bytes = bytes;
    out->file_data = (uint8_t *)pcm;
    out->file_size = bytes;
    return 1;
}

static int ma_parse_ogg(const uint8_t *buf, uint32_t size,
                        meteorit_audio_sound_t *out)
{
    int channels = 0, rate = 0, total;
    short *pcm = 0;
    uint8_t *dst;
    uint32_t frames, bytes, i;

    if (size < 4u || !ma_tag(buf, "OggS"))
        return 0;
    total = stb_vorbis_decode_memory(buf, (int)size, &channels, &rate, &pcm);
    if (total <= 0 || !pcm || channels < 1 || channels > 2 ||
        rate < 4000 || rate > 192000) {
        if (pcm)
            free(pcm);
        return 0;
    }
    frames = (uint32_t)total;
    if (frames > 8000000u)
        frames = 8000000u;
    bytes = frames * (uint32_t)channels * 2u;
    dst = (uint8_t *)delta_alloc(bytes);
    if (!dst) {
        free(pcm);
        return 0;
    }
    for (i = 0u; i < bytes; i++)
        dst[i] = ((const uint8_t *)pcm)[i];
    free(pcm);
    out->format = METEORIT_AUDIO_FORMAT_OGG;
    out->rate = (uint32_t)rate;
    out->channels = (uint32_t)channels;
    out->bits = 16u;
    out->frames = frames;
    out->data = dst;
    out->data_bytes = bytes;
    out->file_data = dst;
    out->file_size = bytes;
    return 1;
}

int meteorit_audio_decode_mem(const void *buf, uint32_t size,
                              meteorit_audio_sound_t *out)
{
    uint8_t *copy;
    meteorit_audio_format_t fmt;
    int ok = 0;

    if (!buf || !out || size < 12u)
        return 0;
    ma_zero(out, (uint32_t)sizeof(*out));
    copy = (uint8_t *)delta_alloc(size);
    if (!copy)
        return 0;
    {
        const uint8_t *src = (const uint8_t *)buf;
        uint32_t i;
        for (i = 0u; i < size; i++)
            copy[i] = src[i];
    }
    out->file_data = copy;
    out->file_size = size;
    fmt = meteorit_audio_probe(copy, size);
    if (fmt == METEORIT_AUDIO_FORMAT_WAV)
        ok = ma_parse_wav(copy, size, out);
    else if (fmt == METEORIT_AUDIO_FORMAT_AIFF)
        ok = ma_parse_aiff(copy, size, out);
    else if (fmt == METEORIT_AUDIO_FORMAT_AU)
        ok = ma_parse_au(copy, size, out);
    else if (fmt == METEORIT_AUDIO_FORMAT_MP3) {
        ok = ma_parse_mp3(copy, size, out);
        if (ok)
            delta_free(copy);
    } else if (fmt == METEORIT_AUDIO_FORMAT_FLAC) {
        ok = ma_parse_flac(copy, size, out);
        if (ok)
            delta_free(copy);
    } else if (fmt == METEORIT_AUDIO_FORMAT_OGG) {
        ok = ma_parse_ogg(copy, size, out);
        if (ok)
            delta_free(copy);
    }
    if (!ok) {
        delta_free(copy);
        ma_zero(out, (uint32_t)sizeof(*out));
        return 0;
    }
    return 1;
}

int meteorit_audio_decode_file(const char *path, meteorit_audio_sound_t *out)
{
    uint32_t size = 0;
    int is_dir = 0;
    uint8_t *buf;
    uint32_t got = 0;
    int ok;

    if (!path || !out || !fs_stat(path, &size, &is_dir) || is_dir ||
        size < 12u || size > (64u * 1024u * 1024u))
        return 0;
    buf = (uint8_t *)delta_alloc(size);
    if (!buf)
        return 0;
    if (!fs_file_read(path, buf, size, &got) || got != size) {
        delta_free(buf);
        return 0;
    }
    ok = meteorit_audio_decode_mem(buf, size, out);
    delta_free(buf);
    return ok;
}

void meteorit_audio_free(meteorit_audio_sound_t *sound)
{
    if (!sound)
        return;
    if (sound->file_data)
        delta_free(sound->file_data);
    ma_zero(sound, (uint32_t)sizeof(*sound));
}

uint32_t meteorit_audio_duration_ms(const meteorit_audio_sound_t *sound)
{
    if (!sound || !sound->rate)
        return 0u;
    return (uint32_t)(((uint64_t)sound->frames * 1000u) / sound->rate);
}

static int16_t ma_sample_s16(const meteorit_audio_sound_t *s, uint32_t frame,
                             uint32_t ch)
{
    uint32_t bytes = s->bits / 8u;
    uint32_t c = s->channels == 1u ? 0u : ch;
    uint64_t off = ((uint64_t)frame * s->channels + c) * bytes;
    const uint8_t *p;
    if (off + bytes > s->data_bytes)
        return 0;
    if (ma_is_pcm_s16(s->format)) {
        const int16_t *pcm = (const int16_t *)(const void *)s->data;
        return pcm[frame * s->channels + c];
    }
    p = s->data + off;
    if (s->format == METEORIT_AUDIO_FORMAT_WAV) {
        if (s->bits == 8u)
            return (int16_t)(((int32_t)p[0] - 128) << 8);
        if (s->bits == 16u)
            return (int16_t)ma_le16(p);
        if (s->bits == 24u) {
            int32_t v = (int32_t)p[0] | ((int32_t)p[1] << 8) |
                        ((int32_t)(int8_t)p[2] << 16);
            return (int16_t)(v >> 8);
        }
        return (int16_t)(ma_le32(p) >> 16);
    }
    /* AIFF и AU: сэмплы big-endian, 8-битный режим знаковый. */
    if (s->bits == 8u)
        return (int16_t)((int32_t)(int8_t)p[0] << 8);
    if (s->bits == 16u)
        return (int16_t)ma_be16(p);
    if (s->bits == 24u) {
        int32_t v = ((int32_t)(int8_t)p[0] << 16) |
                    ((int32_t)p[1] << 8) | (int32_t)p[2];
        return (int16_t)(v >> 8);
    }
    return (int16_t)(ma_be32(p) >> 16);
}

uint32_t meteorit_audio_render_s16_range(const meteorit_audio_sound_t *s,
                                         uint32_t out_rate, uint32_t start_frame,
                                         int16_t *out, uint32_t max_frames)
{
    uint32_t total, frames, i;
    uint64_t src_frames;

    if (!s || !out || !out_rate || !s->rate || !s->frames)
        return 0u;
    src_frames = s->frames;
    total = (uint32_t)((src_frames * (uint64_t)out_rate + s->rate - 1u) /
                       s->rate);
    if (start_frame >= total)
        return 0u;
    frames = total - start_frame;
    if (frames > max_frames)
        frames = max_frames;

    /* Быстрые пути без деления на каждый кадр: на 48 кГц это сотни тысяч
     * 64-битных делений в секунду, которые под эмуляцией отнимают CPU
     * у всей системы. */
    if (s->rate == out_rate) {
        if (ma_is_pcm_s16(s->format)) {
            const int16_t *pcm = (const int16_t *)(const void *)s->data;
            if (s->channels >= 2u) {
                for (i = 0u; i < frames; i++) {
                    uint32_t pos = start_frame + i;
                    if (pos >= s->frames)
                        pos = s->frames - 1u;
                    out[i * 2u] = pcm[pos * 2u];
                    out[i * 2u + 1u] = pcm[pos * 2u + 1u];
                }
            } else {
                for (i = 0u; i < frames; i++) {
                    uint32_t pos = start_frame + i;
                    int16_t v;
                    if (pos >= s->frames)
                        pos = s->frames - 1u;
                    v = pcm[pos];
                    out[i * 2u] = v;
                    out[i * 2u + 1u] = v;
                }
            }
            return frames;
        }
        for (i = 0u; i < frames; i++) {
            uint32_t pos = start_frame + i;
            if (pos >= s->frames)
                pos = s->frames - 1u;
            out[i * 2u] = ma_sample_s16(s, pos, 0u);
            out[i * 2u + 1u] = ma_sample_s16(s, pos, 1u);
        }
        return frames;
    }

    /* Линейный ресемплинг с накоплением фазы: четыре деления на весь
     * период, а не на каждый кадр. */
    {
        uint64_t num = (uint64_t)start_frame * (uint64_t)s->rate;
        uint32_t pos = (uint32_t)(num / out_rate);
        uint32_t frac = (uint32_t)(((num % out_rate) * 65536ULL) / out_rate);
        uint32_t step_int = s->rate / out_rate;
        uint32_t step_frac =
            (uint32_t)((((uint64_t)s->rate % out_rate) * 65536ULL) /
                       out_rate);
        const int16_t *mp3 = ma_is_pcm_s16(s->format)
                                 ? (const int16_t *)(const void *)s->data
                                 : 0;
        for (i = 0u; i < frames; i++) {
            uint32_t next;
            int16_t l0, r0, l1, r1;
            int32_t l, r;
            if (pos >= s->frames)
                pos = s->frames - 1u;
            next = pos + 1u < s->frames ? pos + 1u : pos;
            if (mp3) {
                if (s->channels >= 2u) {
                    l0 = mp3[pos * 2u];
                    r0 = mp3[pos * 2u + 1u];
                    l1 = mp3[next * 2u];
                    r1 = mp3[next * 2u + 1u];
                } else {
                    l0 = r0 = mp3[pos];
                    l1 = r1 = mp3[next];
                }
            } else {
                l0 = ma_sample_s16(s, pos, 0u);
                r0 = ma_sample_s16(s, pos, 1u);
                l1 = ma_sample_s16(s, next, 0u);
                r1 = ma_sample_s16(s, next, 1u);
            }
            l = (int32_t)l0 + ((((int32_t)l1 - (int32_t)l0) *
                                (int32_t)frac) >> 16);
            r = (int32_t)r0 + ((((int32_t)r1 - (int32_t)r0) *
                                (int32_t)frac) >> 16);
            out[i * 2u] = (int16_t)l;
            out[i * 2u + 1u] = (int16_t)r;
            frac += step_frac;
            pos += step_int;
            if (frac >= 65536u) {
                frac -= 65536u;
                pos++;
            }
        }
        return frames;
    }
}

uint32_t meteorit_audio_render_s16(const meteorit_audio_sound_t *s,
                                   uint32_t out_rate, int16_t *out,
                                   uint32_t max_frames)
{
    return meteorit_audio_render_s16_range(s, out_rate, 0u, out, max_frames);
}

/* --- Темы аудио --------------------------------------------------------- */

static void ma_copy_n(char *dst, uint32_t cap, const char *src, uint32_t n)
{
    uint32_t i = 0u;
    if (!dst || !cap)
        return;
    while (i + 1u < cap && i < n && src && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int ma_streq(const char *a, const char *b)
{
    uint32_t i = 0u;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int ma_valid_theme(const char *s)
{
    uint32_t i = 0u;
    if (!s || !s[0] || ma_streq(s, ".") || ma_streq(s, ".."))
        return 0;
    for (i = 0u; s[i]; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    return i < 64u;
}

static int ma_cfg_get(const char *path, const char *key, char *out,
                      uint32_t cap)
{
    char buf[4096];
    unsigned len = 0u;
    uint32_t i = 0u;
    if (!path || !key || !out || cap < 2u)
        return 0;
    out[0] = '\0';
    if (!fs_file_read(path, buf, (unsigned)sizeof(buf) - 1u, &len) ||
        !len)
        return 0;
    buf[len] = '\0';
    while (i < len) {
        uint32_t start = i, end, eq, k, v, e;
        while (i < len && buf[i] != '\n')
            i++;
        end = i;
        if (i < len && buf[i] == '\n')
            i++;
        while (start < end && (buf[start] == ' ' || buf[start] == '\t' ||
                               buf[start] == '\r'))
            start++;
        if (start >= end || buf[start] == '#')
            continue;
        eq = start;
        while (eq < end && buf[eq] != '=')
            eq++;
        if (eq >= end)
            continue;
        k = eq;
        while (k > start && (buf[k - 1u] == ' ' || buf[k - 1u] == '\t'))
            k--;
        v = eq + 1u;
        while (v < end && (buf[v] == ' ' || buf[v] == '\t'))
            v++;
        e = end;
        while (e > v && (buf[e - 1u] == ' ' || buf[e - 1u] == '\t' ||
                         buf[e - 1u] == '\r'))
            e--;
        if (e > v + 1u && ((buf[v] == '"' && buf[e - 1u] == '"') ||
                           (buf[v] == '\'' && buf[e - 1u] == '\''))) {
            v++;
            e--;
        }
        if (k - start == 0u)
            continue;
        {
            uint32_t n = 0u;
            int match = 1;
            while (key[n]) n++;
            if (n != k - start)
                match = 0;
            for (uint32_t j = 0u; match && j < n; j++)
                if (buf[start + j] != key[j])
                    match = 0;
            if (match) {
                ma_copy_n(out, cap, buf + v, e - v);
                return 1;
            }
        }
    }
    return 0;
}

int meteorit_audio_theme_name(char *out, uint32_t cap)
{
    char theme[64];
    if (!out || cap < 2u)
        return 0;
    theme[0] = '\0';
    if (!ma_cfg_get("/etc/theme.conf", "theme_audio", theme,
                    (uint32_t)sizeof(theme)) &&
        !ma_cfg_get("/etc/theme.conf", "audio_theme", theme,
                    (uint32_t)sizeof(theme)))
        theme[0] = '\0';
    if (!ma_valid_theme(theme))
        ma_copy_n(theme, (uint32_t)sizeof(theme),
                  METEORIT_AUDIO_THEME_DEFAULT,
                  (uint32_t)sizeof(METEORIT_AUDIO_THEME_DEFAULT) - 1u);
    ma_copy_n(out, cap, theme, (uint32_t)sizeof(theme) - 1u);
    return 1;
}

static int ma_exists(const char *path)
{
    unsigned size = 0u;
    int is_dir = 0;
    return fs_stat(path, &size, &is_dir) && !is_dir;
}

static int ma_theme_file_path(const char *theme, const char *file, char *out,
                              uint32_t cap)
{
    const char *prefix = "/system/resources/audio/";
    uint32_t n = 0u, i;
    if (!theme || !file || !file[0] || !out || cap < 8u)
        return 0;
    if (file[0] == '/') {
        for (i = 0u; file[i] && i + 1u < cap; i++)
            out[i] = file[i];
        out[i] = '\0';
        return i + 1u < cap;
    }
    for (i = 0u; prefix[i] && n + 1u < cap; i++)
        out[n++] = prefix[i];
    for (i = 0u; theme[i] && n + 1u < cap; i++)
        out[n++] = theme[i];
    if (n + 1u < cap)
        out[n++] = '/';
    for (i = 0u; file[i] && n + 1u < cap; i++)
        out[n++] = file[i];
    out[n] = '\0';
    return n + 1u < cap && file[i] == '\0';
}

static int ma_theme_event_from(const char *theme, const char *event,
                               char *out, uint32_t cap)
{
    char manifest[160], file[128], path[224];
    const char *keys[2];
    unsigned kc = 1u, i;
    uint32_t n = 0u;

    if (!theme || !event || !out || cap < 8u)
        return 0;
    for (i = 0u; "/system/resources/audio/" [i] && n + 1u < sizeof(manifest); i++)
        manifest[n++] = "/system/resources/audio/" [i];
    for (i = 0u; theme[i] && n + 1u < sizeof(manifest); i++)
        manifest[n++] = theme[i];
    for (i = 0u; "/theme_audio.conf"[i] && n + 1u < sizeof(manifest); i++)
        manifest[n++] = "/theme_audio.conf"[i];
    manifest[n] = '\0';

    keys[0] = event;
    if (ma_streq(event, "startup") || ma_streq(event, "shell_startup"))
        keys[kc++] = ma_streq(event, "startup") ? "shell_startup" : "startup";
    for (i = 0u; i < kc; i++) {
        file[0] = '\0';
        if (!ma_cfg_get(manifest, keys[i], file, (uint32_t)sizeof(file)) ||
            !file[0])
            continue;
        if (ma_theme_file_path(theme, file, path, (uint32_t)sizeof(path)) &&
            ma_exists(path) && ma_theme_file_path(theme, file, out, cap))
            return 1;
    }
    /* Если манифест не найден/не содержит событие — пробуем файл с тем же
     * именем события или стандартный system_startup.wav в каталоге темы. */
    {
        char direct[128];
        uint32_t dn = 0u;
        for (i = 0u; event[i] && dn + 5u < sizeof(direct); i++)
            direct[dn++] = event[i];
        if (!(dn >= 4u && direct[dn - 4u] == '.')) {
            direct[dn++] = '.'; direct[dn++] = 'w'; direct[dn++] = 'a';
            direct[dn++] = 'v';
        }
        direct[dn] = '\0';
        if (ma_theme_file_path(theme, direct, path, (uint32_t)sizeof(path)) &&
            ma_exists(path) && ma_theme_file_path(theme, direct, out, cap))
            return 1;
    }
    if (ma_streq(event, "startup") || ma_streq(event, "shell_startup")) {
        if (ma_theme_file_path(theme, "system_startup.wav", path,
                               (uint32_t)sizeof(path)) &&
            ma_exists(path) &&
            ma_theme_file_path(theme, "system_startup.wav", out, cap))
            return 1;
    }
    return 0;
}

int meteorit_audio_theme_event_path(const char *event, char *out, uint32_t cap)
{
    char theme[64];
    if (!event || !event[0] || !out || cap < 8u)
        return 0;
    if (!meteorit_audio_theme_name(theme, (uint32_t)sizeof(theme)))
        theme[0] = '\0';
    if (theme[0] && ma_theme_event_from(theme, event, out, cap))
        return 1;
    if (!ma_streq(theme, METEORIT_AUDIO_THEME_DEFAULT) &&
        ma_theme_event_from(METEORIT_AUDIO_THEME_DEFAULT, event, out, cap))
        return 1;
    /* Совместимость со старым плоским каталогом /system/resources/audio. */
    if (ma_streq(event, "startup") || ma_streq(event, "shell_startup")) {
        ma_copy_n(out, cap, "/system/resources/audio/system_startup.wav",
                  37u);
        if (ma_exists(out))
            return 1;
    }
    return 0;
}

int meteorit_audio_decode_theme(const char *event,
                                meteorit_audio_sound_t *out)
{
    char path[224];
    if (!meteorit_audio_theme_event_path(event, path,
                                         (uint32_t)sizeof(path)))
        return 0;
    return meteorit_audio_decode_file(path, out);
}
