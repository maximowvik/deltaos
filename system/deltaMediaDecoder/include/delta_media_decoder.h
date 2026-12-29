#ifndef DELTA_MEDIA_DECODER_H
#define DELTA_MEDIA_DECODER_H

#include <stdint.h>
#include "resources.h"

/* deltaMediaDecoder — внутренняя подсистема DeltaOS для растровых
 * декодеров, вынесенных в отдельные пользовательские ELF-процессы:
 * decoders-png.elf, decoders-ico.elf, decoders-svg.elf, decoders-jpg.elf.
 *
 * Клиент (res_load_image и другие потребители) отправляет запрос с путём
 * к файлу через DeltaOS IPC, получает в ответ метаданные и shm_id
 * сегмента с готовым ARGB-растром (0xAARRGGBB). Пиксели не копируются
 * через 512-байтный почтовый ящик, а передаются через SYS_SHM_*. */

#define DMD_IPC_REQ              0x444D4451u /* 'DMDQ' */
#define DMD_IPC_RESP             0x444D4452u /* 'DMDR' */
#define DMD_PROTO_VERSION        1u
#define DMD_REQ_MAGIC            0x444D4452u
#define DMD_RESP_MAGIC           0x444D4453u
#define DMD_PATH_MAX             240u

#define DMD_KIND_PNG             1u
#define DMD_KIND_ICO             2u
#define DMD_KIND_SVG             3u
#define DMD_KIND_JPG             4u

#define DMD_OP_FILE              1u
#define DMD_STATUS_OK            0
#define DMD_STATUS_ERR           (-1)

typedef struct dmd_request {
    uint32_t magic;
    uint16_t version;
    uint16_t kind;
    uint32_t op;
    uint32_t reserved; /* request id; эхируется в response.reserved[0] */
    char path[DMD_PATH_MAX];
} dmd_request_t;

typedef struct dmd_response {
    uint32_t magic;
    int32_t status;
    int32_t width;
    int32_t height;
    int32_t hot_x;
    int32_t hot_y;
    int32_t is_animated;
    int32_t frame_count;
    int32_t frame_delay_ms;
    uint32_t bytes;
    int32_t shm_id;
    uint32_t flags;
    uint32_t reserved[4];
} dmd_response_t;

/* Имя процесса-декодера по виду изображения (или NULL). */
const char *dmd_decoder_name(unsigned kind);

/* Определение вида декодера по расширению пути (0 — не поддерживается). */
unsigned dmd_kind_from_path(const char *path);

/* Синхронный запрос к модулю-декодеру. Возвращает 1 при успехе и
 * заполняет out (пиксели выделяются через delta_alloc, освобождаются
 * через res_free_image). Возвращает 0, если сервис не запущен или
 * файл не декодирован — вызывающий может применить локальный fallback. */
int dmd_decode_file(unsigned kind, const char *path, res_image_t *out);

/* Основной цикл ELF-модуля-декодера. Не возвращается. */
int dmd_server_run(unsigned kind);

#endif /* DELTA_MEDIA_DECODER_H */
