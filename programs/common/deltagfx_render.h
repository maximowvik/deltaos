#ifndef DELTA_DELTAGFX_RENDER_H
#define DELTA_DELTAGFX_RENDER_H

#include <stdint.h>
#include "deltagfx.h"

/* Software renderer и back-buffer/swap-chain helper (GFX-010).
 *
 * Модуль не использует syscall-ов и собирается как на host, так и в
 * пользовательских программах/композиторе:
 *   - dgx_renderer_t применяет clipping (renderer clip ∩ surface clip),
 *     вызывает backend и автоматически накапливает damage;
 *   - dgx_swapchain_t хранит retained damage каждого из двух back-буферов:
 *     при flip в scanout копируются только изменённые области, а второй
 *     буфер получает историю фактических изменений кадра, чтобы при
 *     следующем flip не оставалось следов старых кадров. */

#define DGX_RENDER_MAX_BUFFERS 2u

typedef struct dgx_renderer {
    dgx_backend_t backend;
    dgx_surface_t *target;
    dgx_rect_t clip;
    int clip_enabled;
    dgx_damage_t damage;
    int damage_full;
    uint64_t ops;
    uint64_t clipped_ops;
    uint64_t damaged_rects;
    uint64_t presented_pixels;
    uint64_t presented_bytes;
    uint32_t present_rects;
} dgx_renderer_t;

typedef struct dgx_swapchain {
    dgx_surface_t *buffers[DGX_RENDER_MAX_BUFFERS];
    uint32_t buffer_count;
    uint32_t front;
    uint32_t back;
    dgx_damage_t retained[DGX_RENDER_MAX_BUFFERS];
    int retained_full[DGX_RENDER_MAX_BUFFERS];
    int valid[DGX_RENDER_MAX_BUFFERS];
    int frame_active;
    int frame_redraw_full;
    uint32_t frame_back;
    uint32_t flip_count;
    uint64_t pixels_copied;
    uint64_t bytes_copied;
    uint32_t present_rects;
} dgx_swapchain_t;

/* --- Renderer ----------------------------------------------------------- */

/* Инициализация на backend (NULL — программный backend). */
void dgx_renderer_init(dgx_renderer_t *r, const dgx_backend_t *backend);
void dgx_renderer_set_target(dgx_renderer_t *r, dgx_surface_t *target);
/* Дополнительный clip renderer-а в координатах target; пересекается с
 * активным clip поверхности. */
void dgx_renderer_set_clip(dgx_renderer_t *r, int32_t x, int32_t y,
                           uint32_t w, uint32_t h);
void dgx_renderer_reset_clip(dgx_renderer_t *r);
void dgx_renderer_clear_damage(dgx_renderer_t *r);
/* Пометить весь target повреждённым (следующий present скопирует весь кадр). */
void dgx_renderer_invalidate(dgx_renderer_t *r);
int dgx_renderer_note_damage(dgx_renderer_t *r, dgx_rect_t rect);

int dgx_renderer_fill(dgx_renderer_t *r, dgx_rect_t rect, uint32_t color);
int dgx_renderer_blit(dgx_renderer_t *r, const dgx_surface_t *src,
                      dgx_rect_t dr, dgx_rect_t sr);
int dgx_renderer_blend(dgx_renderer_t *r, const dgx_surface_t *src,
                       dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha);
int dgx_renderer_blend_add(dgx_renderer_t *r, const dgx_surface_t *src,
                           dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha);

/* Копирование толькоdamage-областей target → scanout через backend.
 * При damage_full или пустом damage без явного invalidate копирование не
 * выполняется; для полного кадра используйте dgx_renderer_invalidate().
 * После успешного present damage очищается. */
int dgx_renderer_present(dgx_renderer_t *r, dgx_surface_t *scanout);

/* --- Double buffer / swap chain ---------------------------------------- */

/* buf1 == NULL — один буфер (single buffering). Размеры буферов должны
 * совпадать; форматы могут отличаться (конвертация в backend present). */
int dgx_swapchain_init(dgx_swapchain_t *sc, dgx_surface_t *buf0,
                       dgx_surface_t *buf1);
/* Начать кадр в текущем back-буфере. redraw получает области, которые
 * приложение обязано перерисовать (retained damage этого буфера). Если
 * буфер ещё не валиден или требуется полная перерисовка, redraw->full=1.
 * Renderer привязывается к back-буферу, его damage очищается. */
int dgx_swapchain_begin_frame(dgx_swapchain_t *sc, dgx_renderer_t *r,
                              dgx_damage_t *redraw);
/* Завершить кадр: скопировать в scanout только фактически изменённые
 * области, переключить front/back и перенести new_damage (изменения
 * текущего кадра относительно предыдущего) в историю второго буфера.
 * new_full=1 или new_damage->full означает изменение всего кадра. */
int dgx_swapchain_flip(dgx_swapchain_t *sc, dgx_renderer_t *r,
                       dgx_surface_t *scanout,
                       const dgx_damage_t *new_damage, int new_full);

#endif /* DELTA_DELTAGFX_RENDER_H */
