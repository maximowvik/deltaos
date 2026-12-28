#ifndef DELTA_DGL_H
#define DELTA_DGL_H

/* DeltaOS platform layer for the software OpenGL implementation.
 * Создаёт контекст GL, привязанный к offscreen-памяти или непосредственно
 * к линейному framebuffer (DRM FB map / консольный FB), и предоставляет
 * быстрые 2D-операции над тем же буфером. */

#include "GL/gl.h"
#include "drivers/gpu/delta_fmt.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DGLContext DGLContext;

typedef struct dgl_surface {
    void *pixels;          /* указатель на 32bpp буфер */
    int width;
    int height;
    unsigned pitch;        /* байт на строку */
    unsigned format;       /* DELTA_FMT_XRGB8888_LE (0) или DELTA_FMT_XBGR8888_LE (1) */
} dgl_surface_t;

typedef struct dgl_stats {
    unsigned frames;
    unsigned draw_calls;
    unsigned vertices;
    unsigned triangles;
    unsigned pixels;
    unsigned textures;
    unsigned frame_ms;
    unsigned last_frame_us;
    unsigned long long raster_cycles;
    /* 9.5.2: учёт памяти контекста/текстур/depth. */
    unsigned texture_bytes;
    unsigned depth_bytes;
    unsigned context_bytes;
} dgl_stats_t;

DGLContext *dglCreateContext(int width, int height, int depth_bits,
                             int double_buffer);
DGLContext *dglCreateContextSurface(const dgl_surface_t *surface,
                                    int own_pixels, int depth_bits,
                                    int double_buffer);
void dglDestroyContext(DGLContext *ctx);
/* Legacy OpenGL-обёртка: один текущий контекст; для многопоточного/
 * многодисплейного API используйте meteorit_backend_context_t. */
void dglMakeCurrent(DGLContext *ctx);
DGLContext *dglGetCurrentContext(void);
int dglAttachSurface(DGLContext *ctx, const dgl_surface_t *surface,
                     int own_pixels);
void dglSwapBuffers(DGLContext *ctx);
/* Загрузить текущий буфер DGL в 3D-ресурс virtio-gpu и переключить scanout.
 * Возвращает 0 при успехе, -1 если virgl/драйвер недоступен (ПО-fallback). */
int dglVirglPresent(DGLContext *ctx);
/* SVGA3/virgl: обновить только damage-прямоугольник текущего кадра. */
int dglVirglPresentDamage(DGLContext *ctx, int x, int y, unsigned w,
                          unsigned h);
/* 5.5: готов ли virgl HW-бэкенд у контекста (0 — используется только ПО). */
int dglVirglAvailable(DGLContext *ctx);
void dglSetSwapHook(DGLContext *ctx, void (*hook)(void *), void *user);
void *dglGetBackBuffer(DGLContext *ctx);
void *dglGetFrontBuffer(DGLContext *ctx);
int dglGetSurface(DGLContext *ctx, dgl_surface_t *out);
void dglGetStats(DGLContext *ctx, dgl_stats_t *out);
void dglResetStats(DGLContext *ctx);
unsigned long long dglRdtsc(void);
unsigned dglCyclesPerMs(void);

/* Текстовый слой для TUI/shell: шрифты DFNT (8bpp alpha, 12x24), атлас
 * глифов в OpenGL-текстуре и пакетная отрисовка строк через GL. */
typedef struct DGLFont DGLFont;
typedef struct dgl_cell {
    uint32_t ch;
    uint32_t fg;   /* 0xRRGGBB или индекс палитры, если fg_idx != 0 */
    uint32_t bg;
    uint8_t fg_idx; /* 1: fg/bg — индексы палитры VGA/256 */
    uint8_t bg_idx;
} dgl_cell_t;

DGLFont *dglFontLoadFile(DGLFont *font, const char *path);
DGLFont *dglFontLoadBuiltin(DGLFont *font); /* NULL -> allocate new font */
/* Redox/orbfont-совместимый путь: TrueType/OpenType шрифт из файла,
 * растеризация глифа в 8-битную alpha-маску и кэширование. */
DGLFont *dglFontLoadTrueType(DGLFont *font, const char *path, int pixel_size);
int dglFontIsTrueType(const DGLFont *font);
int dglTextWidth(DGLFont *font, const char *utf8, int *out_height);
void dglDrawStringGL(DGLFont *font, int x, int y, const char *utf8,
                     uint32_t rgb);
void dglFontFree(DGLFont *font);
int dglFontHas(DGLFont *font, uint32_t cp);
int dglFontCellW(const DGLFont *font);
int dglFontCellH(const DGLFont *font);
void dglFontPalette(uint32_t index, uint32_t rgb);
uint32_t dglFontPaletteGet(uint32_t index);
void dglBindFont(DGLFont *font);
void dglSetFont(DGLFont *font);
DGLFont *dglGetFont(void);
void dglDrawTextGL(DGLFont *font, int x, int y, const char *text,
                   uint32_t fg, uint32_t bg);
void dglDrawCellsGL(DGLFont *font, int x, int y, int cols, int rows,
                    const dgl_cell_t *cells);
unsigned dglDrawTextCount(void);

/* Быстрые 2D-операции (цвета 0xAARRGGBB, как в glColor4ub). */
void dgl2dClear(DGLContext *ctx, uint32_t argb);
void dgl2dFillRect(DGLContext *ctx, int x, int y, int w, int h, uint32_t argb);
void dgl2dGradientRect(DGLContext *ctx, int x, int y, int w, int h,
                       uint32_t top, uint32_t bottom, int vertical);
void dgl2dBlit(DGLContext *ctx, int dx, int dy, const void *src,
               int sw, int sh, int src_pitch, unsigned src_format);
void dgl2dBlitAlpha(DGLContext *ctx, int dx, int dy, const void *src,
                    int sw, int sh, int src_pitch, unsigned src_format);
void dgl2dLine(DGLContext *ctx, int x0, int y0, int x1, int y1,
               uint32_t argb);

#ifdef __cplusplus
}
#endif

#endif /* DELTA_DGL_H */
