#ifndef METEORIT_AUDIO_H
#define METEORIT_AUDIO_H

#include <stdint.h>

/* IPC фоновой подсистемы meteorit-audio. */
#define METEORIT_AUDIO_IPC_REQ   0x4155444Fu /* 'AUDO' */
#define METEORIT_AUDIO_IPC_RESP  0x41554450u /* 'AUDP' */
#define METEORIT_AUDIO_THEME_DEFAULT "default"
#define METEORIT_AUDIO_EVENT_MAX 48u

/* meteorit-audio: декодеры аудио для DeltaOS.
 * Поддерживаются WAV (PCM), AIFF/AIFF-C, AU/SND, MP3, FLAC и OGG Vorbis.
 * Для PCM-контейнеров результат ссылается на исходный буфер; MP3/FLAC/OGG
 * декодируются в S16 PCM. Рендер в S16 stereo LE выполняет ресемплинг и
 * приведение каналов. */

typedef enum meteorit_audio_format {
    METEORIT_AUDIO_FORMAT_UNKNOWN = 0,
    METEORIT_AUDIO_FORMAT_WAV,
    METEORIT_AUDIO_FORMAT_AIFF,
    METEORIT_AUDIO_FORMAT_AU,
    METEORIT_AUDIO_FORMAT_MP3,
    METEORIT_AUDIO_FORMAT_FLAC,
    METEORIT_AUDIO_FORMAT_OGG,
    METEORIT_AUDIO_FORMAT_PCM_S16
} meteorit_audio_format_t;

typedef struct meteorit_audio_sound {
    meteorit_audio_format_t format;
    uint32_t rate;
    uint32_t channels;
    uint32_t bits;
    uint32_t frames;
    const uint8_t *data;      /* указатель на сэмплы внутри file_data */
    uint32_t data_bytes;
    uint8_t *file_data;       /* владелец буфера файла */
    uint32_t file_size;
} meteorit_audio_sound_t;

const char *meteorit_audio_format_name(meteorit_audio_format_t format);

/* Определить формат по магическим байтам. */
meteorit_audio_format_t meteorit_audio_probe(const void *buf, uint32_t size);

/* Декодировать из памяти; при успехе out->file_data получает копию буфера
 * (освобождать через meteorit_audio_free). */
int meteorit_audio_decode_mem(const void *buf, uint32_t size,
                              meteorit_audio_sound_t *out);

/* Прочитать и декодировать файл по пути. */
int meteorit_audio_decode_file(const char *path, meteorit_audio_sound_t *out);

void meteorit_audio_free(meteorit_audio_sound_t *sound);

/* Длительность в миллисекундах. */
uint32_t meteorit_audio_duration_ms(const meteorit_audio_sound_t *sound);

/* Срендерить до max_frames стереокадров S16LE в out. Возвращает число
 * записанных кадров (0 при ошибке/конце). */
uint32_t meteorit_audio_render_s16(const meteorit_audio_sound_t *sound,
                                   uint32_t out_rate, int16_t *out,
                                   uint32_t max_frames);
uint32_t meteorit_audio_render_s16_range(const meteorit_audio_sound_t *sound,
                                         uint32_t out_rate, uint32_t start_frame,
                                         int16_t *out, uint32_t max_frames);

/* Тема аудио из /etc/theme.conf (theme_audio/audio_theme) и манифест
 * /system/resources/audio/<theme>/theme_audio.conf (событие=файл). */
int meteorit_audio_theme_name(char *out, uint32_t cap);
int meteorit_audio_theme_event_path(const char *event, char *out, uint32_t cap);
int meteorit_audio_decode_theme(const char *event,
                                meteorit_audio_sound_t *out);

#endif /* METEORIT_AUDIO_H */
