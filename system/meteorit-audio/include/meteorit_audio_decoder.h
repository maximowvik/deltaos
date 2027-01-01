#ifndef METEORIT_AUDIO_DECODER_H
#define METEORIT_AUDIO_DECODER_H

#include <stdint.h>

/* meteorit-audio-decoder — отдельный сервис декодирования видео/аудио
 * (форматы BeepMP/BMPX через GStreamer-совместимый набор: MPEG-PS ->
 * MPEG-1 video + MP2 audio). Запускается meteorit-audio.elf; клиенты
 * (meteorit-player и др.) общаются через mailbox IPC, кадры и PCM
 * передаются через разделяемую память (SYS_SHM_*). */

#define MAD_IPC_REQ              0x4D414452u /* 'MADR' */
#define MAD_IPC_RESP             0x4D414453u /* 'MADS' */
#define MAD_REQ_MAGIC            0x4D414451u
#define MAD_RESP_MAGIC           0x4D414452u
#define MAD_PROTO_VERSION        1u
#define MAD_PATH_MAX             200u

#define MAD_OP_OPEN              1u
#define MAD_OP_FRAME             2u
#define MAD_OP_AUDIO             3u
#define MAD_OP_SEEK              4u
#define MAD_OP_CLOSE             5u

#define MAD_STATUS_OK            0
#define MAD_STATUS_EOS           1
#define MAD_STATUS_ERR           (-1)

#define MAD_FLAG_VIDEO           0x1u
#define MAD_FLAG_AUDIO           0x2u

typedef struct mad_request {
    uint32_t magic;
    uint16_t version;
    uint16_t op;
    uint32_t seq;       /* идентификатор запроса; эхируется в ответе */
    int32_t handle;     /* сессия, полученная в MAD_OP_OPEN */
    uint32_t arg;       /* время перемотки в мс для MAD_OP_SEEK */
    uint32_t reserved;
    char path[MAD_PATH_MAX];
} mad_request_t;

typedef struct mad_response {
    uint32_t magic;
    int32_t status;
    uint32_t seq;
    int32_t handle;
    int32_t width;
    int32_t height;
    uint32_t fps_milli;     /* кадров/с * 1000 */
    uint32_t duration_ms;
    int32_t has_video;
    int32_t has_audio;
    int32_t audio_rate;
    int32_t audio_channels;
    uint32_t audio_frames;
    uint32_t frame_index;
    uint32_t frame_time_ms;
    uint32_t bytes;
    int32_t shm_id;
    uint32_t flags;
    uint32_t reserved[2];
} mad_response_t;

/* Информация об открытом медиафайле. */
typedef struct mad_media_info {
    int32_t width;
    int32_t height;
    uint32_t fps_milli;
    uint32_t duration_ms;
    int32_t has_video;
    int32_t has_audio;
    int32_t audio_rate;
    int32_t audio_channels;
    uint32_t audio_frames;
} mad_media_info_t;

/* Декодированный видеокадр (0xAARRGGBB). pixels выделяется через
 * delta_alloc, освобождается delta_free. */
typedef struct mad_frame {
    int32_t width;
    int32_t height;
    uint32_t *pixels;
    uint32_t time_ms;
    uint32_t index;
} mad_frame_t;

/* --- Клиентский API (meteorit_audio_decoder_client.c) ------------------- */

int mad_service_pid(void);
int mad_open(const char *path, mad_media_info_t *info);
/* Декодировать следующий кадр. Возвращает 1 если кадр получен, 0 при
 * конце потока (*eos = 1) или ошибке (*eos = 0). */
int mad_next_frame(int handle, mad_frame_t *out, int *eos);
/* Получить весь PCM-звук файла (S16LE, audio_channels каналов).
 * Буфер *pcm_out выделяется через delta_alloc, освобождается delta_free. */
int mad_fetch_audio(int handle, int16_t **pcm_out, uint32_t *frames_out,
                    uint32_t *rate_out, uint32_t *channels_out);
int mad_seek(int handle, uint32_t time_ms);
void mad_close(int handle);

int mad_is_video_path(const char *path);

#endif /* METEORIT_AUDIO_DECODER_H */
