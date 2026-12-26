#ifndef METEORIT_VIRGL_H
#define METEORIT_VIRGL_H

#include <stdint.h>

/* system/meteorit/include/meteorit/virgl.h — клиентский virgl-бэкенд для
 * DGL/meteoritGL: кодирование subset'а virgl command stream (clear, viewport,
 * framebuffer, draw) и RPC к драйверу virtio-gpu (3D-ресурс, transfer,
 * submit, scanout). При недоступности HW программный путь DGL остаётся
 * основным. */

#ifdef __cplusplus
extern "C" {
#endif

/* 472 байта данных одного IPC-запроса = 118 dwords. */
#define MTRY_VIRGL_MAX_STREAM 118u

typedef struct mt_virgl_backend {
    uint32_t present;      /* RPC к virtio-gpu работает */
    uint32_t hw;           /* virgl-контекст драйвера готов */
    uint32_t res_id;       /* 3D-ресурс под буфер контекста */
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t stream[MTRY_VIRGL_MAX_STREAM];
    uint32_t stream_len;   /* dwords */
    uint32_t submitted;
    uint32_t dropped;
} mt_virgl_backend_t;

/* 1 при успехе (создан 3D-ресурс и контекст virgl готов), иначе 0. */
int mt_virgl_init(mt_virgl_backend_t *vb, uint32_t width, uint32_t height,
                  uint32_t format);
void mt_virgl_destroy(mt_virgl_backend_t *vb);

int mt_virgl_flush_stream(mt_virgl_backend_t *vb);

/* mask — GL bitmask (GL_COLOR_BUFFER_BIT/DEPTH/STENCIL). */
int mt_virgl_clear(mt_virgl_backend_t *vb, uint32_t mask, float r, float g,
                   float b, float a, float depth);
int mt_virgl_set_fb(mt_virgl_backend_t *vb);
int mt_virgl_viewport(mt_virgl_backend_t *vb, int32_t x, int32_t y,
                      uint32_t w, uint32_t h);
/* mode — GL primitive enum (совпадает с pipe primitive 0..9). */
int mt_virgl_draw_vbo(mt_virgl_backend_t *vb, uint32_t mode,
                      uint32_t start, uint32_t count);

/* Загрузить пиксели в 3D-ресурс, transfer_to_host + flush + scanout. */
int mt_virgl_present(mt_virgl_backend_t *vb, const void *pixels,
                     uint32_t width, uint32_t height, uint32_t format);

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_VIRGL_H */
