#ifndef METEORIT_VIRGL_H
#define METEORIT_VIRGL_H

#include <stdint.h>

/* system/meteorit/include/meteorit/virgl.h — клиентский virgl-бэкенд для
 * DGL/meteoritGL: кодирование virgl command stream (surface, framebuffer,
 * clear, viewport, draw) и RPC к драйверу virtio-gpu (3D-ресурс, transfer,
 * submit, scanout). L2.5: рендер-цель и командный буфер живут в shm клиента,
 * которую драйвер привязывает как backing ресурса virtio-gpu (zero-copy).
 * При недоступности HW программный путь DGL остаётся основным. */

#ifdef __cplusplus
extern "C" {
#endif

/* 472 байта данных одного IPC-запроса = 118 dwords (legacy-путь). */
#define MTRY_VIRGL_MAX_STREAM 118u
/* Командный шм-буфер: 32КиБ = 8192 dwords virgl-потока. */
#define MTRY_VIRGL_CMD_BYTES  (32u * 1024u)

typedef struct mt_virgl_backend {
    uint32_t present;      /* RPC к virtio-gpu работает */
    uint32_t hw;           /* virgl-контекст драйвера готов */
    uint32_t res_id;       /* RPC/fb id 3D-ресурса */
    uint32_t width;
    uint32_t height;
    uint32_t format;
    /* Legacy-буфер (когда shm недоступен) и общий счётчик dwords. */
    uint32_t stream[MTRY_VIRGL_MAX_STREAM];
    uint32_t stream_len;   /* dwords в текущем буфере (cmd или stream) */
    uint32_t submitted;
    uint32_t dropped;
    /* L2.5: zero-copy цель и командный буфер. */
    uint32_t virtio_res_id;/* host resource id для virgl surface */
    uint32_t shm_id;       /* shm рендер-цели (0 — legacy DMA) */
    uint8_t *shm_virt;
    uint32_t shm_size;
    uint32_t cmd_shm_id;   /* shm командного буфера (0 — legacy) */
    uint8_t *cmd_virt;
    uint32_t *cmd;
    uint32_t cmd_cap;      /* dwords */
    uint32_t fence_seq;
    uint32_t last_fence;
    uint32_t readbacks;
    /* Native SVGA3 (vboxvideo/VMSVGA) fallback: рендер-цель клиента
     * передаётся водителю через shm и обновляется FIFO SVGA3 UPDATE. */
    uint32_t svga3;
    uint32_t svga3_shm_id;
    uint8_t *svga3_shm_virt;
    uint32_t svga3_shm_size;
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

/* Загрузить пиксели в рендер-цель (to_host) + flush (scanout — отдельно). */
int mt_virgl_upload(mt_virgl_backend_t *vb);
/* Забрать отрендеренные на GPU пиксели в shm клиента (from_host). */
int mt_virgl_readback(mt_virgl_backend_t *vb);
/* Дождаться завершения submit по fence-id (0 — текущий last_fence). */
int mt_virgl_wait_fence(mt_virgl_backend_t *vb, uint32_t fence_id);

/* Загрузить пиксели в 3D-ресурс, transfer_to_host + flush + scanout. */
int mt_virgl_present(mt_virgl_backend_t *vb, const void *pixels,
                     uint32_t width, uint32_t height, uint32_t format);
/* SVGA3: обновить только damage-прямоугольник (x,y,w,h) в кадре
 * width x height; пиксели — полный кадр с шагом width*4 байт. */
int mt_virgl_present_damage(mt_virgl_backend_t *vb, const void *pixels,
                            uint32_t width, uint32_t height, int32_t x,
                            int32_t y, uint32_t w, uint32_t h,
                            uint32_t format);

/* Вернуть host resource id (0 в host-заглушке/legacy без ответа). */
uint32_t mt_virgl_virtio_res(const mt_virgl_backend_t *vb);

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_VIRGL_H */
