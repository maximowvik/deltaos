#include "meteorit/blitter.h"
#include "meteorit/llvmpipe.h"
/* system/meteorit/src/dgl.c — программная реализация OpenGL 1.1-совместимого
 * конвейера DeltaOS: матрицы, освещение, текстуры, z-буфер, blending,
 * клиппинг, immediate mode, vertex arrays, display lists, 2D-ускоритель.
 * Вся арифметика растеризатора целочисленная (Q16.16), что даёт
 * предсказуемую скорость на QEMU TCG без аппаратного GPU. */

#include "GL/gl.h"
#include "GL/dgl.h"
#include "meteorit/virgl.h"
#include "libdelta.h"
#include "drivers/video/fbfont.h"
#include "drivers/gpu/delta_fmt.h"
#include "resources.h"

#include <stdint.h>
#include <stddef.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

/* 9.6.3: горячий программный растеризатор DGL; общая сборка идёт с -Os,
 * а растру и 2D-операциям важна скорость в QEMU TCG. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t  i32;
typedef int64_t  i64;
typedef unsigned long long u64;
typedef __int128 i128;

#define DGL_MAX_TEXTURES 64
#define DGL_MAX_TEXTURE_BYTES (16u * 1024u * 1024u)
#define DGL_MAX_LIGHTS   8
#define DGL_MAT_STACK    32
#define DGL_MAX_VERTS    4096
#define DGL_MAX_POLY     64

enum {
    CAP_DEPTH = 0, CAP_CULL, CAP_LIGHTING, CAP_TEXTURE, CAP_BLEND,
    CAP_SCISSOR, CAP_ALPHA, CAP_COLOR_MATERIAL, CAP_NORMALIZE, CAP_FOG,
    CAP_COUNT
};

typedef struct dgl_tex {
    int used;
    int width, height;
    u32 *pixels; /* 0xAARRGGBB */
    GLint mag, min, wrap_s, wrap_t;
    unsigned serial;
} dgl_tex_t;

typedef struct dgl_light {
    int enabled;
    float ambient[4], diffuse[4], specular[4];
    float position[4]; /* eye space at glLightfv(POSITION) */
} dgl_light_t;

typedef struct dgl_mat {
    float m[4][4];
} dgl_mat_t;

/* Запись display list (только immediate mode). */
typedef struct dgl_dl_cmd {
    unsigned type; /* 1=begin 2=end 3=vertex */
    GLenum mode;
    float v[4], c[4], n[3], t[2];
    GLboolean edge;
} dgl_dl_cmd_t;

typedef struct dgl_dlist {
    int used, compiling, mode;
    dgl_dl_cmd_t *cmds;
    unsigned count, cap;
} dgl_dlist_t;

typedef struct clip_v_s clip_v_t;

typedef struct dgl_vertex { float x, y, z, w; float r, g, b, a; float u, v; } dgl_v_t;

struct DGLContext {
    dgl_surface_t front, back;
    int own_front, has_back;
    dgl_surface_t *draw;
    u32 *depth;
    int depth_bits;
    int drawable;

    dgl_mat_t mv, proj, tex, mvp, mv_stack[DGL_MAT_STACK],
              proj_stack[DGL_MAT_STACK], tex_stack[DGL_MAT_STACK];
    int sp[3], matrix_mode, mat_dirty, mvp_valid;
    int texture_matrix_enabled;

    float clear_color[4], clear_depth;
    int color_mask[4], depth_mask;
    GLenum depth_func, cull_mode, front_face, shade_model;
    int viewport[4], scissor[4];
    unsigned char caps[CAP_COUNT];
    GLenum blend_src, blend_dst;
    GLenum alpha_func;
    float alpha_ref;
    u32 alpha_ref_u8;
    GLfloat line_width, point_size;
    GLint pack_align, unpack_align;

    float cur_color[4], cur_normal[3], cur_texcoord[2];
    float cur_texcoord_tex[2];
    int cur_texcoord_tex_set;
    GLboolean edge_flag;

    /* immediate mode */
    int in_begin;
    GLenum begin_mode;
    int poly_count;
    int strip_count;
    clip_v_t *im_verts;
    dgl_v_t *im_vdata;
    GLenum *im_modes;
    unsigned im_count, im_cap;

    /* vertex arrays */
    int array_enabled[4]; /* vertex, normal, color, texcoord */
    const void *array_ptr[4];
    int array_size[4];
    GLenum array_type[4];
    int array_stride[4];
    int array_valid;

    /* raster target */
    int raster_x, raster_y;
    float raster_pos[4];

    /* textures */
    dgl_tex_t textures[DGL_MAX_TEXTURES];
    GLuint bound_texture;
    GLenum tex_env_mode;
    unsigned tex_serial;
    int max_tex_size;

    /* lighting */
    dgl_light_t lights[DGL_MAX_LIGHTS];
    float light_model_ambient[4];
    int light_model_two_side;
    float mat_ambient[4], mat_diffuse[4], mat_specular[4], mat_emission[4];
    float mat_shininess;
    GLenum color_material_mode;
    GLenum color_material_face;
    GLenum fog_mode;
    float fog_color[4], fog_density, fog_start, fog_end;

    GLenum error;
    dgl_stats_t stats;
    u64 frame_start_cycles;
    mt_virgl_backend_t *virgl;

    void (*swap_hook)(void *);
    void *swap_user;

    dgl_dlist_t lists[64];
    GLuint list_base;
    GLuint compiling_list;
    GLenum list_mode;
};

/* 10.1.1: текущий контекст legacy-обёрток OpenGL 1.1 (dglMakeCurrent).
 * В однопоточном случае используется быстрый кэш без syscall в hot-path;
 * при появлении второго активного потока/контекста включается таблица
 * слотов по потокам. Новый контекстный API (meteorit_backend_context_t)
 * передаёт контекст явно. */
#define DGL_CTX_SLOTS 64
static DGLContext *g_dgl_state_slots[DGL_CTX_SLOTS];
static DGLContext *g_dgl_state_single;
static int g_dgl_state_single_tid = -1;
static volatile int g_dgl_state_multi;
static unsigned g_dgl_state_count;

static int dgl_current_thread_id(void)
{
#ifdef DGL_HOST_TEST
    return 0;
#else
    int tid = delta_thread_self();
    return tid < 0 ? 0 : (tid % DGL_CTX_SLOTS);
#endif
}

static DGLContext *dgl_current_ctx(void)
{
    if (!g_dgl_state_multi)
        return g_dgl_state_single;
    return g_dgl_state_slots[dgl_current_thread_id()];
}

static void dgl_forget_context(DGLContext *c)
{
    unsigned i;
    for (i = 0u; i < DGL_CTX_SLOTS; i++) {
        if (g_dgl_state_slots[i] == c) {
            g_dgl_state_slots[i] = NULL;
            if (g_dgl_state_count > 0u)
                g_dgl_state_count--;
        }
    }
    if (!g_dgl_state_multi && g_dgl_state_single == c) {
        g_dgl_state_single = NULL;
        g_dgl_state_single_tid = -1;
    }
}

/* ---------------------------------------------------------------------- */
/* Вспомогательная математика                                             */
/* ---------------------------------------------------------------------- */

static float dgl_absf(float x) { return x < 0.0f ? -x : x; }
static float dgl_clampf(float x, float a, float b)
{
    if (x < a) return a;
    if (x > b) return b;
    return x;
}
static float dgl_sqrtf(float x)
{
    if (x <= 0.0f) return 0.0f;
#if defined(__SSE2__)
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x)));
#else
    float g = x > 1.0f ? x * 0.5f : 1.0f;
    for (int i = 0; i < 6; i++) g = 0.5f * (g + x / g);
    return g;
#endif
}
static float dgl_sinf(float x)
{
    const float two_pi = 6.2831853071795864769f;
    const float pi = 3.14159265358979323846f;
    int n = (int)(x / two_pi);
    x -= (float)n * two_pi;
    if (x > pi) x -= two_pi;
    if (x < -pi) x += two_pi;
    float x2 = x * x;
    return x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f -
           x2 * (1.0f / 5040.0f - x2 * (1.0f / 362880.0f)))));
}
static float dgl_cosf(float x) { return dgl_sinf(x + 1.5707963267948966f); }
static float dgl_tanf(float x) { return dgl_sinf(x) / dgl_cosf(x); }

static void mat_identity(dgl_mat_t *m)
{
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            m->m[r][c] = (r == c) ? 1.0f : 0.0f;
}
static void mat_copy(dgl_mat_t *d, const dgl_mat_t *s) { *d = *s; }
static void mat_mul(dgl_mat_t *out, const dgl_mat_t *a, const dgl_mat_t *b)
{
    dgl_mat_t t;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a->m[r][k] * b->m[k][c];
            t.m[r][c] = s;
        }
    }
    *out = t;
}
static void mat_translate(dgl_mat_t *m, float x, float y, float z)
{
    dgl_mat_t t;
    mat_identity(&t);
    t.m[0][3] = x; t.m[1][3] = y; t.m[2][3] = z;
    mat_mul(m, m, &t);
}
static void mat_scale(dgl_mat_t *m, float x, float y, float z)
{
    dgl_mat_t t;
    mat_identity(&t);
    t.m[0][0] = x; t.m[1][1] = y; t.m[2][2] = z;
    mat_mul(m, m, &t);
}
static void mat_rotate(dgl_mat_t *m, float ang, float x, float y, float z)
{
    float len = dgl_sqrtf(x * x + y * y + z * z);
    if (len <= 0.000001f) return;
    x /= len; y /= len; z /= len;
    float c = dgl_cosf(ang), s = dgl_sinf(ang), nc = 1.0f - c;
    dgl_mat_t t;
    mat_identity(&t);
    t.m[0][0] = x * x * nc + c;
    t.m[0][1] = x * y * nc - z * s;
    t.m[0][2] = x * z * nc + y * s;
    t.m[1][0] = y * x * nc + z * s;
    t.m[1][1] = y * y * nc + c;
    t.m[1][2] = y * z * nc - x * s;
    t.m[2][0] = z * x * nc - y * s;
    t.m[2][1] = z * y * nc + x * s;
    t.m[2][2] = z * z * nc + c;
    mat_mul(m, m, &t);
}
static void mat_mul_vec4(const dgl_mat_t *m, const float in[4], float out[4])
{
    float t[4];
#if defined(__SSE2__)
    __m128 vin = _mm_loadu_ps(in);
    for (int r = 0; r < 4; r++) {
        __m128 vrow = _mm_loadu_ps(m->m[r]);
        __m128 vp = _mm_mul_ps(vrow, vin);
        vp = _mm_add_ps(vp, _mm_movehl_ps(vp, vp));
        vp = _mm_add_ss(vp, _mm_shuffle_ps(vp, vp, 1));
        t[r] = _mm_cvtss_f32(vp);
    }
#else
    for (int r = 0; r < 4; r++)
        t[r] = m->m[r][0] * in[0] + m->m[r][1] * in[1] +
               m->m[r][2] * in[2] + m->m[r][3] * in[3];
#endif
    for (int i = 0; i < 4; i++) out[i] = t[i];
}

static void dgl_update_mvp(DGLContext *c)
{
    if (!c->mvp_valid) {
        mat_mul(&c->mvp, &c->proj, &c->mv);
        c->mvp_valid = 1;
    }
}

static int dgl_pow2(int v) { return v > 0 && (v & (v - 1)) == 0; }
static u32 dgl_round_u32(float v)
{
    if (v <= 0.0f) return 0;
    if (v >= 255.0f) return 255;
    return (u32)(v + 0.5f);
}
static float dgl_clamp01(float v) { return dgl_clampf(v, 0.0f, 1.0f); }

static void dgl_set_error(DGLContext *c, GLenum e)
{
    if (c && c->error == GL_NO_ERROR) c->error = e;
}

static void dgl_init_state(DGLContext *c);

/* ---------------------------------------------------------------------- */
/* Память контекста и поверхности                                         */
/* ---------------------------------------------------------------------- */

static void dgl_sync_draw(DGLContext *c)
{
    c->draw = (c->has_back && c->back.pixels) ? &c->back : &c->front;
}

static void dgl_depth_free(DGLContext *c)
{
    if (c && c->depth) {
        delta_free(c->depth);
        c->depth = NULL;
    }
}

static int dgl_depth_ensure(DGLContext *c)
{
    dgl_surface_t *s;
    if (!c || c->depth || c->depth_bits <= 0)
        return 0;
    s = c->draw ? c->draw : &c->front;
    if (s->width <= 0 || s->height <= 0)
        return -1;
    c->depth = (u32 *)delta_alloc((unsigned)((unsigned long long)s->width *
                                             (unsigned long long)s->height *
                                             sizeof(u32)));
    if (!c->depth)
        return -1;
    memset(c->depth, 0xFF,
           (size_t)s->width * (size_t)s->height * sizeof(u32));
    return 0;
}

static void dgl_stats_pixel(DGLContext *c, unsigned n)
{
    if (c) c->stats.pixels += n;
}

static void dgl_virgl_start(DGLContext *c, int depth_bits)
{
    if (!c || depth_bits <= 0 || c->virgl)
        return;
    c->virgl = (mt_virgl_backend_t *)delta_alloc(
        (unsigned)sizeof(mt_virgl_backend_t));
    if (!c->virgl)
        return;
    if (!mt_virgl_init(c->virgl, (uint32_t)c->front.width,
                       (uint32_t)c->front.height, c->front.format)) {
        delta_free(c->virgl);
        c->virgl = NULL;
    }
}

static void dgl_virgl_stop(DGLContext *c)
{
    if (!c || !c->virgl)
        return;
    mt_virgl_destroy(c->virgl);
    delta_free(c->virgl);
    c->virgl = NULL;
}

DGLContext *dglCreateContext(int width, int height, int depth_bits,
                             int double_buffer)
{
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096)
        return NULL;
    DGLContext *c = (DGLContext *)delta_alloc((unsigned)sizeof(*c));
    if (!c) return NULL;
    memset(c, 0, sizeof(*c));
    c->own_front = 1;
    c->front.width = width;
    c->front.height = height;
    c->front.pitch = (unsigned)width * 4u;
    c->front.format = 0;
    c->front.pixels = delta_alloc((unsigned)(width * height * 4));
    if (!c->front.pixels) { delta_free(c); return NULL; }
    memset(c->front.pixels, 0, (size_t)width * height * 4u);
    if (double_buffer) {
        c->has_back = 1;
        c->back = c->front;
        c->back.pixels = delta_alloc((unsigned)(width * height * 4));
        if (!c->back.pixels) {
            delta_free(c->front.pixels);
            delta_free(c);
            return NULL;
        }
        memset(c->back.pixels, 0, (size_t)width * height * 4u);
    }
    c->depth_bits = depth_bits > 0 ? depth_bits : 0;
    if (c->depth_bits > 0) {
        c->depth = (u32 *)delta_alloc((unsigned)(width * height * sizeof(u32)));
        if (!c->depth) {
            if (c->back.pixels) delta_free(c->back.pixels);
            delta_free(c->front.pixels);
            delta_free(c);
            return NULL;
        }
        memset(c->depth, 0xFF, (size_t)width * height * sizeof(u32));
    } else {
        c->depth = NULL;
    }
    c->drawable = 1;
    dgl_sync_draw(c);
    dgl_init_state(c);
    dgl_virgl_start(c, depth_bits);
    return c;
}

DGLContext *dglCreateContextSurface(const dgl_surface_t *surface,
                                    int own_pixels, int depth_bits,
                                    int double_buffer)
{
    if (!surface || !surface->pixels || surface->width <= 0 ||
        surface->height <= 0 || surface->pitch < (unsigned)surface->width * 4u)
        return NULL;
    DGLContext *c = (DGLContext *)delta_alloc((unsigned)sizeof(*c));
    if (!c) return NULL;
    memset(c, 0, sizeof(*c));
    c->front = *surface;
    c->own_front = own_pixels;
    if (double_buffer) {
        c->has_back = 1;
        c->back = *surface;
        c->back.pixels = delta_alloc((unsigned)(surface->pitch *
                                                surface->height));
        if (!c->back.pixels) { delta_free(c); return NULL; }
        memset(c->back.pixels, 0, (size_t)surface->pitch * surface->height);
    }
    c->depth_bits = depth_bits > 0 ? depth_bits : 0;
    if (c->depth_bits > 0) {
        c->depth = (u32 *)delta_alloc((unsigned)(surface->width * surface->height *
                                                sizeof(u32)));
        if (!c->depth) {
            if (c->back.pixels) delta_free(c->back.pixels);
            delta_free(c);
            return NULL;
        }
        memset(c->depth, 0xFF, (size_t)surface->width * surface->height * sizeof(u32));
    } else {
        c->depth = NULL;
    }
    c->drawable = 1;
    dgl_sync_draw(c);
    dgl_init_state(c);
    dgl_virgl_start(c, depth_bits);
    return c;
}

void dglDestroyContext(DGLContext *c)
{
    if (!c) return;
    dgl_forget_context(c);
    for (int i = 0; i < DGL_MAX_TEXTURES; i++)
        if (c->textures[i].pixels) delta_free(c->textures[i].pixels);
    for (int i = 0; i < 64; i++)
        if (c->lists[i].cmds) delta_free(c->lists[i].cmds);
    if (c->im_verts) delta_free(c->im_verts);
    if (c->im_vdata) delta_free(c->im_vdata);
    if (c->im_modes) delta_free(c->im_modes);
    dgl_depth_free(c);
    if (c->has_back && c->back.pixels) delta_free(c->back.pixels);
    if (c->own_front && c->front.pixels) delta_free(c->front.pixels);
    dgl_virgl_stop(c);
    delta_free(c);
}

void dglMakeCurrent(DGLContext *c)
{
    int tid = dgl_current_thread_id();
    DGLContext *old = g_dgl_state_slots[tid];
    if (old != c) {
        g_dgl_state_slots[tid] = c;
        if (old && !c) {
            if (g_dgl_state_count > 0u)
                g_dgl_state_count--;
        } else if (!old && c) {
            g_dgl_state_count++;
        }
    }
    if (!g_dgl_state_multi) {
        if (c && g_dgl_state_single_tid != -1 &&
            g_dgl_state_single_tid != tid) {
            /* Второй поток получил контекст: переходим на таблицу слотов. */
            g_dgl_state_multi = 1;
        } else if (c) {
            g_dgl_state_single = c;
            g_dgl_state_single_tid = tid;
        } else if (g_dgl_state_single_tid == tid) {
            g_dgl_state_single = NULL;
            g_dgl_state_single_tid = -1;
        }
    }
}

DGLContext *dglGetCurrentContext(void) { return dgl_current_ctx(); }

int dglAttachSurface(DGLContext *c, const dgl_surface_t *surface,
                     int own_pixels)
{
    int old_w, old_h, resized;
    if (!c || !surface || !surface->pixels || surface->width <= 0 ||
        surface->height <= 0 || surface->pitch < (unsigned)surface->width * 4u)
        return -1;
    old_w = c->front.width;
    old_h = c->front.height;
    resized = (surface->width != old_w || surface->height != old_h);
    if (c->own_front && c->front.pixels) delta_free(c->front.pixels);
    c->front = *surface;
    c->own_front = own_pixels;
    if (surface->width != c->back.width || surface->height != c->back.height)
        c->has_back = 0;
    dgl_sync_draw(c);
    if (resized && c->virgl) {
        dgl_virgl_stop(c);
        dgl_virgl_start(c, c->depth_bits);
    }
    return 0;
}

void dglSwapBuffers(DGLContext *c)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->drawable) return;
    if (c->has_back && c->back.pixels && c->front.pixels) {
        u32 *dst = (u32 *)c->front.pixels;
        const u32 *src = (const u32 *)c->back.pixels;
        int w = c->front.width, h = c->front.height;
        unsigned sp = c->back.pitch / 4u, dp = c->front.pitch / 4u;
        for (int y = 0; y < h; y++) {
            u32 *drow = dst + (u64)y * dp;
            const u32 *srow = src + (u64)y * sp;
            meteorit_accel_copy_row(drow, 0u, srow, 0u, (unsigned)w);
        }
    }
    c->stats.frames++;
    c->stats.frame_ms = delta_uptime_ms();
    if (c->virgl)
        (void)mt_virgl_flush_stream(c->virgl);
    if (c->swap_hook) c->swap_hook(c->swap_user);
}

int dglVirglPresent(DGLContext *c)
{
    dgl_surface_t *s;

    if (!c) c = dgl_current_ctx();
    if (!c || !c->virgl)
        return -1;
    dgl_sync_draw(c);
    s = c->draw ? c->draw : &c->front;
    if (!s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    return mt_virgl_present(c->virgl, s->pixels, (uint32_t)s->width,
                            (uint32_t)s->height, s->format);
}

int dglVirglPresentDamage(DGLContext *c, int x, int y, unsigned w, unsigned h)
{
    dgl_surface_t *s;

    if (!c) c = dgl_current_ctx();
    if (!c || !c->virgl)
        return -1;
    dgl_sync_draw(c);
    s = c->draw ? c->draw : &c->front;
    if (!s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    return mt_virgl_present_damage(c->virgl, s->pixels, (uint32_t)s->width,
                                   (uint32_t)s->height, x, y, w, h,
                                   s->format);
}

int dglVirglAvailable(DGLContext *c)
{
    if (!c)
        c = dgl_current_ctx();
    return c && c->virgl && c->virgl->hw ? 1 : 0;
}

void dglSetSwapHook(DGLContext *c, void (*hook)(void *), void *user)
{
    if (!c) return;
    c->swap_hook = hook;
    c->swap_user = user;
}
void *dglGetBackBuffer(DGLContext *c)
{
    if (!c) c = dgl_current_ctx();
    if (!c) return NULL;
    dgl_sync_draw(c);
    return c->draw ? c->draw->pixels : NULL;
}
void *dglGetFrontBuffer(DGLContext *c)
{
    if (!c) c = dgl_current_ctx();
    return c ? c->front.pixels : NULL;
}
int dglGetSurface(DGLContext *c, dgl_surface_t *out)
{
    if (!c || !out) return -1;
    dgl_sync_draw(c);
    *out = c->draw ? *c->draw : c->front;
    return 0;
}
void dglGetStats(DGLContext *c, dgl_stats_t *out)
{
    if (!c || !out) return;
    *out = c->stats;
    out->textures = 0;
    out->texture_bytes = 0;
    out->depth_bytes = 0;
    out->context_bytes = (unsigned)sizeof(*c);
    for (int i = 0; i < DGL_MAX_TEXTURES; i++) {
        if (c->textures[i].used) {
            out->textures++;
            out->texture_bytes += (unsigned)c->textures[i].width *
                                  (unsigned)c->textures[i].height * 4u;
        }
    }
    if (c->depth)
        out->depth_bytes = (unsigned)(c->draw ? c->draw->width : c->front.width) *
                           (unsigned)(c->draw ? c->draw->height : c->front.height) * 4u;
    out->context_bytes += out->texture_bytes + out->depth_bytes;
}
void dglResetStats(DGLContext *c) { if (c) memset(&c->stats, 0, sizeof(c->stats)); }
unsigned long long dglRdtsc(void)
{
    unsigned lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}
unsigned dglCyclesPerMs(void)
{
    static unsigned cached;
    if (cached) return cached;
    u64 t0 = dglRdtsc();
    u32 ms0 = delta_uptime_ms();
    while (delta_uptime_ms() - ms0 < 5u)
        delta_sleep(1);
    u64 t1 = dglRdtsc();
    u32 d = delta_uptime_ms() - ms0;
    if (!d) d = 1;
    cached = (unsigned)((t1 - t0) / d);
    if (!cached) cached = 1;
    return cached;
}

/* ---------------------------------------------------------------------- */
/* Быстрые 2D-операции (координаты top-left, как в framebuffer DRM)       */
/* ---------------------------------------------------------------------- */

static inline u32 dgl_pack_fmt(u32 r, u32 g, u32 b, unsigned fmt)
{
    if (fmt == DELTA_FMT_XBGR8888_LE) return r | (g << 8) | (b << 16);
    return (r << 16) | (g << 8) | b;
}
static inline u32 dgl_div255(u32 v)
{
    u32 t = v + 128u;
    return (t + (t >> 8)) >> 8;
}
static inline u32 dgl_argb_raw(u32 argb, unsigned fmt)
{
    return dgl_pack_fmt((argb >> 16) & 255u, (argb >> 8) & 255u,
                        argb & 255u, fmt);
}
static inline void dgl_store2(u32 *p, u32 v)
{
    u64 pair = (u64)v | ((u64)v << 32);
    memcpy(p, &pair, sizeof(pair));
}

/* Быстрая заливка строки: выравнивание до 16 байт, затем SSE2 по 16 байт
 * (две пары пикселей), запас — 64-битные и одиночные записи. Учитывает
 * произвольный pitch (включая выравнивание DeltaMemObject). */
static inline void dgl_fill_row(u32 *row, int x, int x1, u32 raw)
{
    int xx = x;
    while (xx < x1 && ((uintptr_t)(row + xx) & 15u) != 0u)
        row[xx++] = raw;
#if defined(__SSE2__)
    {
        __m128i v = _mm_set1_epi32((int)raw);
        for (; xx + 3 < x1; xx += 4)
            _mm_storeu_si128((__m128i *)(void *)(row + xx), v);
    }
#endif
    for (; xx + 1 < x1; xx += 2)
        dgl_store2(row + xx, raw);
    if (xx < x1)
        row[xx] = raw;
}

void dgl2dClear(DGLContext *c, uint32_t argb)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->draw || !c->draw->pixels) return;
    dgl_surface_t *s = c->draw;
    u32 raw = dgl_argb_raw(argb, s->format);
    u32 *p = (u32 *)s->pixels;
    u32 stride = s->pitch / 4u;
    if (llvmpipe_fill_rect(p, s->width, s->height, stride,
                           0, 0, (uint32_t)s->width, (uint32_t)s->height,
                           raw) != 0) {
        for (int y = 0; y < s->height; y++)
            dgl_fill_row(p + (u64)y * stride, 0, s->width, raw);
    }
    dgl_stats_pixel(c, (unsigned)s->width * (unsigned)s->height);
    if (c->virgl) {
        float r = (float)((argb >> 16) & 255u) / 255.0f;
        float g = (float)((argb >> 8) & 255u) / 255.0f;
        float b = (float)(argb & 255u) / 255.0f;
        float a = (float)((argb >> 24) & 255u) / 255.0f;
        (void)mt_virgl_clear(c->virgl, GL_COLOR_BUFFER_BIT, r, g, b, a, 1.0f);
    }
}

void dgl2dFillRect(DGLContext *c, int x, int y, int w, int h, uint32_t argb)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->draw || !c->draw->pixels || w <= 0 || h <= 0) return;
    dgl_surface_t *s = c->draw;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->width) w = s->width - x;
    if (y + h > s->height) h = s->height - y;
    if (w <= 0 || h <= 0) return;
    u32 raw = dgl_argb_raw(argb, s->format);
    u32 stride = s->pitch / 4u;
    u32 *p = (u32 *)s->pixels;
    int x1 = x + w;
    for (int yy = 0; yy < h; yy++)
        dgl_fill_row(p + (u64)(y + yy) * stride, x, x1, raw);
    dgl_stats_pixel(c, (unsigned)w * (unsigned)h);
}

static inline u32 dgl_grad_color_q16(u32 a, u32 b, u32 tq, unsigned fmt)
{
    u32 ar = (a >> 16) & 255u, ag = (a >> 8) & 255u, ab = a & 255u;
    u32 br = (b >> 16) & 255u, bg = (b >> 8) & 255u, bb = b & 255u;
    u32 it = 65536u - tq;
    u32 r = (ar * it + br * tq + 32768u) >> 16;
    u32 g = (ag * it + bg * tq + 32768u) >> 16;
    u32 bl = (ab * it + bb * tq + 32768u) >> 16;
    return dgl_pack_fmt(r, g, bl, fmt);
}

void dgl2dGradientRect(DGLContext *c, int x, int y, int w, int h,
                       uint32_t top, uint32_t bottom, int vertical)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->draw || !c->draw->pixels || w <= 0 || h <= 0) return;
    dgl_surface_t *s = c->draw;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->width) w = s->width - x;
    if (y + h > s->height) h = s->height - y;
    if (w <= 0 || h <= 0) return;
    u32 stride = s->pitch / 4u;
    u32 *p = (u32 *)s->pixels;
    if (vertical) {
        int steps = h - 1 > 0 ? h - 1 : 1;
        u32 dt = 65536u / (u32)steps;
        u32 tq = 0u;
        for (int yy = 0; yy < h; yy++, tq += dt) {
            u32 raw = (yy == steps) ? dgl_argb_raw(bottom, s->format) :
                       dgl_grad_color_q16(top, bottom, tq, s->format);
            u32 *row = p + (u64)(y + yy) * stride;
            dgl_fill_row(row, x, x + w, raw);
        }
    } else {
        int steps = w - 1 > 0 ? w - 1 : 1;
        u32 dt = 65536u / (u32)steps;
        for (int yy = 0; yy < h; yy++) {
            u32 *row = p + (u64)(y + yy) * stride;
            u32 tq = 0u;
            for (int xx = 0; xx < w; xx++, tq += dt) {
                row[x + xx] = (xx == steps) ? dgl_argb_raw(bottom, s->format) :
                              dgl_grad_color_q16(top, bottom, tq, s->format);
            }
        }
    }
    dgl_stats_pixel(c, (unsigned)w * (unsigned)h);
}

void dgl2dBlit(DGLContext *c, int dx, int dy, const void *src,
               int sw, int sh, int src_pitch, unsigned src_format)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->draw || !c->draw->pixels || !src || sw <= 0 || sh <= 0) return;
    dgl_surface_t *s = c->draw;
    int x0 = dx, y0 = dy, x1 = dx + sw, y1 = dy + sh;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->width) x1 = s->width;
    if (y1 > s->height) y1 = s->height;
    if (x1 <= x0 || y1 <= y0) return;
    u32 *dst = (u32 *)s->pixels;
    u32 dstride = s->pitch / 4u;
    const u8 *sbase = (const u8 *)src;
    int dst_same = (src_format == s->format);
    for (int yy = y0; yy < y1; yy++) {
        int sy = yy - dy;
        const u32 *srow = (const u32 *)(sbase + (u64)sy * (unsigned)src_pitch);
        u32 *drow = dst + (u64)yy * dstride;
        int sx0 = x0 - dx, sx1 = x1 - dx;
        if (dst_same) {
            if (sx1 > sx0)
                meteorit_accel_copy_row(drow, (unsigned)x0, srow,
                                        (unsigned)sx0,
                                        (unsigned)(sx1 - sx0));
        } else {
            for (int xx = x0, sx = sx0; xx < x1; xx++, sx++) {
                u32 v = srow[sx];
                drow[xx] = ((v & 255u) << 16) | (v & 0xFF00u) |
                           ((v >> 16) & 255u);
            }
        }
    }
    dgl_stats_pixel(c, (unsigned)((x1 - x0) * (y1 - y0)));
}

void dgl2dBlitAlpha(DGLContext *c, int dx, int dy, const void *src,
                    int sw, int sh, int src_pitch, unsigned src_format)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->draw || !c->draw->pixels || !src || sw <= 0 || sh <= 0) return;
    dgl_surface_t *s = c->draw;
    int x0 = dx, y0 = dy, x1 = dx + sw, y1 = dy + sh;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->width) x1 = s->width;
    if (y1 > s->height) y1 = s->height;
    if (x1 <= x0 || y1 <= y0) return;
    u32 *dst = (u32 *)s->pixels;
    u32 dstride = s->pitch / 4u;
    const u8 *sbase = (const u8 *)src;
    for (int yy = y0; yy < y1; yy++) {
        int sy = yy - dy;
        const u32 *srow = (const u32 *)(sbase + (u64)sy * (unsigned)src_pitch);
        u32 *drow = dst + (u64)yy * dstride;
        for (int xx = x0, sx = x0 - dx; xx < x1; xx++, sx++) {
            u32 sv = srow[sx];
            u32 a = (sv >> 24) & 255u;
            if (a == 0u) continue;
            u32 dr = (drow[xx] >> 16) & 255u;
            u32 dg = (drow[xx] >> 8) & 255u;
            u32 db = drow[xx] & 255u;
            u32 sr = (sv >> 16) & 255u, sg = (sv >> 8) & 255u,
                sb = sv & 255u;
            if (a == 255u) {
                drow[xx] = dgl_pack_fmt(sr, sg, sb, s->format);
                continue;
            }
            u32 ia = 255u - a;
            u32 r = dgl_div255(sr * a + dr * ia);
            u32 g = dgl_div255(sg * a + dg * ia);
            u32 b = dgl_div255(sb * a + db * ia);
            drow[xx] = dgl_pack_fmt(r, g, b, s->format);
        }
    }
    dgl_stats_pixel(c, (unsigned)((x1 - x0) * (y1 - y0)));
}

void dgl2dLine(DGLContext *c, int x0, int y0, int x1, int y1, uint32_t argb)
{
    if (!c) c = dgl_current_ctx();
    if (!c || !c->draw || !c->draw->pixels) return;
    dgl_surface_t *s = c->draw;
    int w = s->width, h = s->height;
    u32 raw = dgl_argb_raw(argb, s->format);
    u32 *p = (u32 *)s->pixels;
    u32 stride = s->pitch / 4u;
    int dx = x1 - x0, dy = y1 - y0;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < w && y0 < h)
            p[(u64)y0 * stride + x0] = raw;
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
/* ---------------------------------------------------------------------- */
/* Инициализация состояния и базовые GL-функции                           */
/* ---------------------------------------------------------------------- */

static void dgl_init_state(DGLContext *c)
{
    mat_identity(&c->mv);
    mat_identity(&c->proj);
    mat_identity(&c->tex);
    c->mvp_valid = 0;
    c->sp[0] = c->sp[1] = c->sp[2] = 1;
    c->matrix_mode = GL_MODELVIEW;
    c->texture_matrix_enabled = 1;
    c->clear_color[0] = c->clear_color[1] = c->clear_color[2] = 0.0f;
    c->clear_color[3] = 0.0f;
    c->clear_depth = 1.0f;
    for (int i = 0; i < 4; i++) c->color_mask[i] = 1;
    c->depth_mask = 1;
    c->depth_func = GL_LESS;
    c->cull_mode = GL_BACK;
    c->front_face = GL_CCW;
    c->shade_model = GL_SMOOTH;
    c->viewport[0] = 0; c->viewport[1] = 0;
    c->viewport[2] = c->front.width; c->viewport[3] = c->front.height;
    c->scissor[0] = 0; c->scissor[1] = 0;
    c->scissor[2] = c->front.width; c->scissor[3] = c->front.height;
    c->blend_src = GL_SRC_ALPHA;
    c->blend_dst = GL_ONE_MINUS_SRC_ALPHA;
    c->alpha_func = GL_ALWAYS;
    c->alpha_ref_u8 = 0;
    c->line_width = 1.0f;
    c->point_size = 1.0f;
    c->pack_align = c->unpack_align = 4;
    c->cur_color[0] = c->cur_color[1] = c->cur_color[2] = 1.0f;
    c->cur_color[3] = 1.0f;
    c->cur_normal[2] = 1.0f;
    c->cur_texcoord[0] = c->cur_texcoord[1] = 0.0f;
    c->bound_texture = 0;
    c->tex_env_mode = GL_MODULATE;
    c->max_tex_size = 1024;
    c->light_model_ambient[0] = c->light_model_ambient[1] =
        c->light_model_ambient[2] = 0.2f;
    c->light_model_ambient[3] = 1.0f;
    for (int i = 0; i < DGL_MAX_LIGHTS; i++) {
        c->lights[i].ambient[0] = c->lights[i].ambient[1] =
            c->lights[i].ambient[2] = 0.0f;
        c->lights[i].ambient[3] = 1.0f;
        if (i == 0) {
            c->lights[i].diffuse[0] = c->lights[i].diffuse[1] =
                c->lights[i].diffuse[2] = 1.0f;
            c->lights[i].specular[0] = c->lights[i].specular[1] =
                c->lights[i].specular[2] = 1.0f;
            c->lights[i].position[0] = c->lights[i].position[1] = 0.0f;
            c->lights[i].position[2] = 1.0f;
            c->lights[i].position[3] = 0.0f;
        } else {
            c->lights[i].diffuse[3] = 1.0f;
            c->lights[i].specular[3] = 1.0f;
            c->lights[i].position[2] = 1.0f;
            c->lights[i].position[3] = 0.0f;
        }
        c->lights[i].diffuse[3] = 1.0f;
        c->lights[i].specular[3] = 1.0f;
    }
    c->mat_ambient[0] = c->mat_ambient[1] = c->mat_ambient[2] = 0.2f;
    c->mat_ambient[3] = 1.0f;
    c->mat_diffuse[0] = c->mat_diffuse[1] = c->mat_diffuse[2] = 0.8f;
    c->mat_diffuse[3] = 1.0f;
    c->mat_specular[3] = 1.0f;
    c->mat_emission[3] = 1.0f;
    c->mat_shininess = 0.0f;
    c->color_material_face = GL_FRONT_AND_BACK;
    c->color_material_mode = GL_AMBIENT_AND_DIFFUSE;
    c->fog_color[0] = c->fog_color[1] = c->fog_color[2] = 0.0f;
    c->fog_color[3] = 1.0f;
    c->fog_mode = GL_LINEAR;
    c->fog_density = 1.0f;
    c->fog_start = 0.0f;
    c->fog_end = 1.0f;
    c->raster_pos[0] = c->raster_pos[1] = c->raster_pos[2] = 0.0f;
    c->raster_pos[3] = 1.0f;
    c->raster_x = c->raster_y = 0;
    c->error = GL_NO_ERROR;
    c->list_base = 0;
    c->compiling_list = 0;
}

static int dgl_mode_index(int mode)
{
    if (mode == GL_PROJECTION) return 1;
    if (mode == GL_TEXTURE) return 2;
    return 0;
}
static dgl_mat_t *dgl_cur_matrix(DGLContext *c)
{
    if (c->matrix_mode == GL_PROJECTION) return &c->proj;
    if (c->matrix_mode == GL_TEXTURE) return &c->tex;
    return &c->mv;
}

void glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->clear_color[0] = dgl_clamp01(r);
    c->clear_color[1] = dgl_clamp01(g);
    c->clear_color[2] = dgl_clamp01(b);
    c->clear_color[3] = dgl_clamp01(a);
}
void glClearDepth(GLclampd d)
{
    if (dgl_current_ctx()) dgl_current_ctx()->clear_depth = (float)dgl_clampf((float)d, 0.0f, 1.0f);
}
void glClearStencil(GLint s) { (void)s; }

static u32 dgl_depth_value(DGLContext *c, float d)
{
    if (d < 0.0f) d = 0.0f;
    if (d > 1.0f) d = 1.0f;
    u32 q = (u32)(d * 65535.0f + 0.5f);
    return q * 255u + (q >> 8);
}

void glClear(GLbitfield mask)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !c->drawable || !c->draw || !c->draw->pixels) return;
    dgl_surface_t *s = c->draw;
    int sx = 0, sy = 0, sw = s->width, sh = s->height;
    if (c->caps[CAP_SCISSOR]) {
        sx = c->scissor[0]; sy = c->scissor[1];
        sw = c->scissor[2]; sh = c->scissor[3];
    }
    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw > s->width) sw = s->width - sx;
    if (sy + sh > s->height) sh = s->height - sy;
    if (sw <= 0 || sh <= 0) return;
    if (mask & GL_COLOR_BUFFER_BIT) {
        if (c->color_mask[0] && c->color_mask[1] && c->color_mask[2]) {
            u32 raw = dgl_pack_fmt(dgl_round_u32(c->clear_color[0] * 255.0f),
                                   dgl_round_u32(c->clear_color[1] * 255.0f),
                                   dgl_round_u32(c->clear_color[2] * 255.0f),
                                   s->format);
            u32 stride = s->pitch / 4u;
            u32 *p = (u32 *)s->pixels;
            int top = s->height - (sy + sh);
            if (llvmpipe_fill_rect(p, s->width, s->height, stride,
                                   sx, top, (uint32_t)sw, (uint32_t)sh,
                                   raw) != 0) {
                for (int yy = 0; yy < sh; yy++) {
                    u32 *row = p + (u64)(top + yy) * stride;
                    dgl_fill_row(row, sx, sx + sw, raw);
                }
            }
            dgl_stats_pixel(c, (unsigned)sw * (unsigned)sh);
        } else {
            u32 stride = s->pitch / 4u;
            u32 *p = (u32 *)s->pixels;
            u32 r = dgl_round_u32(c->clear_color[0] * 255.0f);
            u32 g = dgl_round_u32(c->clear_color[1] * 255.0f);
            u32 b = dgl_round_u32(c->clear_color[2] * 255.0f);
            for (int yy = sy; yy < sy + sh; yy++) {
                u32 *row = p + (u64)(s->height - 1 - yy) * stride;
                for (int xx = sx; xx < sx + sw; xx++) {
                    u32 old = row[xx];
                    u32 nr = c->color_mask[0] ? r : ((old >> 16) & 255u);
                    u32 ng = c->color_mask[1] ? g : ((old >> 8) & 255u);
                    u32 nb = c->color_mask[2] ? b : (old & 255u);
                    row[xx] = dgl_pack_fmt(nr, ng, nb, s->format);
                }
            }
        }
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) && c->depth && c->depth_mask) {
        u32 dv = dgl_depth_value(c, c->clear_depth);
        int top = s->height - (sy + sh);
        for (int yy = 0; yy < sh; yy++) {
            u32 *drow = c->depth + (u64)(top + yy) * s->width;
            dgl_fill_row(drow, sx, sx + sw, dv);
        }
    }
    if (c->virgl)
        (void)mt_virgl_clear(c->virgl, (uint32_t)mask,
                             c->clear_color[0], c->clear_color[1],
                             c->clear_color[2], c->clear_color[3],
                             c->clear_depth);
}

void glFlush(void)
{
    DGLContext *c = dgl_current_ctx();
    if (c && c->virgl) (void)mt_virgl_flush_stream(c->virgl);
}
void glFinish(void)
{
    DGLContext *c = dgl_current_ctx();
    if (c && c->virgl) (void)mt_virgl_flush_stream(c->virgl);
}
void glHint(GLenum target, GLenum mode) { (void)target; (void)mode; }

static int dgl_cap_index(GLenum cap)
{
    switch (cap) {
    case GL_DEPTH_TEST: return CAP_DEPTH;
    case GL_CULL_FACE: return CAP_CULL;
    case GL_LIGHTING: return CAP_LIGHTING;
    case GL_TEXTURE_2D: return CAP_TEXTURE;
    case GL_BLEND: return CAP_BLEND;
    case GL_SCISSOR_TEST: return CAP_SCISSOR;
    case GL_ALPHA_TEST: return CAP_ALPHA;
    case GL_COLOR_MATERIAL: return CAP_COLOR_MATERIAL;
    case GL_NORMALIZE: return CAP_NORMALIZE;
    case GL_FOG: return CAP_FOG;
    default: return -1;
    }
}
void glEnable(GLenum cap)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + DGL_MAX_LIGHTS) {
        c->lights[cap - GL_LIGHT0].enabled = 1;
        return;
    }
    int i = dgl_cap_index(cap);
    if (i < 0) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    c->caps[i] = 1;
    if (i == CAP_DEPTH)
        (void)dgl_depth_ensure(c);
}
void glDisable(GLenum cap)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + DGL_MAX_LIGHTS) {
        c->lights[cap - GL_LIGHT0].enabled = 0;
        return;
    }
    int i = dgl_cap_index(cap);
    if (i < 0) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    c->caps[i] = 0;
    if (i == CAP_DEPTH)
        dgl_depth_free(c);
}
GLboolean glIsEnabled(GLenum cap)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return GL_FALSE;
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + DGL_MAX_LIGHTS)
        return c->lights[cap - GL_LIGHT0].enabled ? GL_TRUE : GL_FALSE;
    int i = dgl_cap_index(cap);
    if (i < 0) { dgl_set_error(c, GL_INVALID_ENUM); return GL_FALSE; }
    return c->caps[i] ? GL_TRUE : GL_FALSE;
}
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (w < 0 || h < 0) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    c->viewport[0] = x; c->viewport[1] = y;
    c->viewport[2] = w; c->viewport[3] = h;
    if (c->virgl)
        (void)mt_virgl_viewport(c->virgl, x, y, (uint32_t)w, (uint32_t)h);
}
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (w < 0 || h < 0) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    c->scissor[0] = x; c->scissor[1] = y;
    c->scissor[2] = w; c->scissor[3] = h;
}
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->color_mask[0] = r ? 1 : 0; c->color_mask[1] = g ? 1 : 0;
    c->color_mask[2] = b ? 1 : 0; c->color_mask[3] = a ? 1 : 0;
}
void glDepthMask(GLboolean flag) { if (dgl_current_ctx()) dgl_current_ctx()->depth_mask = flag ? 1 : 0; }
void glDepthFunc(GLenum func) { if (dgl_current_ctx()) dgl_current_ctx()->depth_func = func; }
void glDepthRange(GLclampd n, GLclampd f) { (void)n; (void)f; }
void glCullFace(GLenum mode) { if (dgl_current_ctx()) dgl_current_ctx()->cull_mode = mode; }
void glFrontFace(GLenum mode) { if (dgl_current_ctx()) dgl_current_ctx()->front_face = mode; }
void glShadeModel(GLenum mode)
{
    if (dgl_current_ctx() && (mode == GL_FLAT || mode == GL_SMOOTH))
        dgl_current_ctx()->shade_model = mode;
}
void glPolygonMode(GLenum face, GLenum mode) { (void)face; (void)mode; }
void glLineWidth(GLfloat w) { if (dgl_current_ctx()) dgl_current_ctx()->line_width = w; }
void glPointSize(GLfloat s) { if (dgl_current_ctx()) dgl_current_ctx()->point_size = s; }
void glBlendFunc(GLenum s, GLenum d)
{
    if (dgl_current_ctx()) { dgl_current_ctx()->blend_src = s; dgl_current_ctx()->blend_dst = d; }
}
void glAlphaFunc(GLenum func, GLclampf ref)
{
    if (dgl_current_ctx()) {
        dgl_current_ctx()->alpha_func = func;
        dgl_current_ctx()->alpha_ref = ref;
        dgl_current_ctx()->alpha_ref_u8 =
            (u32)(dgl_clamp01(ref) * 255.0f + 0.5f);
    }
}
void glPixelStorei(GLenum pname, GLint param)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (pname == GL_PACK_ALIGNMENT) c->pack_align = param;
    else if (pname == GL_UNPACK_ALIGNMENT) c->unpack_align = param;
}

/* ---------------------------------------------------------------------- */
/* Матрицы                                                                */
/* ---------------------------------------------------------------------- */

void glMatrixMode(GLenum mode)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (mode == GL_MODELVIEW || mode == GL_PROJECTION || mode == GL_TEXTURE)
        c->matrix_mode = (int)mode;
    else
        dgl_set_error(c, GL_INVALID_ENUM);
}
static dgl_mat_t *dgl_mat_for_mode(DGLContext *c, int mode)
{
    if (mode == GL_PROJECTION) return &c->proj;
    if (mode == GL_TEXTURE) return &c->tex;
    return &c->mv;
}
void glLoadIdentity(void)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    mat_identity(dgl_cur_matrix(c));
    c->mvp_valid = 0;
}
void glLoadMatrixf(const GLfloat *m)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !m) return;
    dgl_mat_t *mm = dgl_cur_matrix(c);
    for (int r = 0; r < 4; r++)
        for (int col = 0; col < 4; col++)
            mm->m[r][col] = m[col * 4 + r];
    c->mvp_valid = 0;
}
void glLoadMatrixd(const GLdouble *m)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !m) return;
    dgl_mat_t *mm = dgl_cur_matrix(c);
    for (int r = 0; r < 4; r++)
        for (int col = 0; col < 4; col++)
            mm->m[r][col] = (float)m[col * 4 + r];
    c->mvp_valid = 0;
}
void glMultMatrixf(const GLfloat *m)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !m) return;
    dgl_mat_t t;
    for (int r = 0; r < 4; r++)
        for (int col = 0; col < 4; col++)
            t.m[r][col] = m[col * 4 + r];
    dgl_mat_t *mm = dgl_cur_matrix(c);
    mat_mul(mm, mm, &t);
    c->mvp_valid = 0;
}
void glMultMatrixd(const GLdouble *m)
{
    GLfloat f[16];
    if (!m) return;
    for (int i = 0; i < 16; i++) f[i] = (float)m[i];
    glMultMatrixf(f);
}
void glPushMatrix(void)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    int mi = dgl_mode_index(c->matrix_mode);
    if (c->sp[mi] >= DGL_MAT_STACK) { dgl_set_error(c, GL_STACK_OVERFLOW); return; }
    dgl_mat_t *cur = dgl_cur_matrix(c);
    if (mi == 0) c->mv_stack[c->sp[mi]++] = *cur;
    else if (mi == 1) c->proj_stack[c->sp[mi]++] = *cur;
    else c->tex_stack[c->sp[mi]++] = *cur;
}
void glPopMatrix(void)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    int mi = dgl_mode_index(c->matrix_mode);
    if (c->sp[mi] <= 1) { dgl_set_error(c, GL_STACK_UNDERFLOW); return; }
    dgl_mat_t *cur = dgl_cur_matrix(c);
    if (mi == 0) *cur = c->mv_stack[--c->sp[mi]];
    else if (mi == 1) *cur = c->proj_stack[--c->sp[mi]];
    else *cur = c->tex_stack[--c->sp[mi]];
    c->mvp_valid = 0;
}
void glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
    DGLContext *c = dgl_current_ctx();
    if (c) { mat_translate(dgl_cur_matrix(c), x, y, z); c->mvp_valid = 0; }
}
void glTranslated(GLdouble x, GLdouble y, GLdouble z)
{
    glTranslatef((float)x, (float)y, (float)z);
}
void glScalef(GLfloat x, GLfloat y, GLfloat z)
{
    DGLContext *c = dgl_current_ctx();
    if (c) { mat_scale(dgl_cur_matrix(c), x, y, z); c->mvp_valid = 0; }
}
void glScaled(GLdouble x, GLdouble y, GLdouble z)
{
    glScalef((float)x, (float)y, (float)z);
}
void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    DGLContext *c = dgl_current_ctx();
    if (c) {
        mat_rotate(dgl_cur_matrix(c), angle * 0.0174532925199433f, x, y, z);
        c->mvp_valid = 0;
    }
}
void glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z)
{
    glRotatef((float)angle, (float)x, (float)y, (float)z);
}
void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
               GLdouble nearVal, GLdouble farVal)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (nearVal <= 0 || farVal <= 0 || left == right || bottom == top ||
        nearVal == farVal) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    dgl_mat_t m;
    for (int i = 0; i < 4 * 4; i++) ((float *)m.m)[i] = 0.0f;
    float l = (float)left, r = (float)right, b = (float)bottom, t = (float)top;
    float n = (float)nearVal, f = (float)farVal;
    m.m[0][0] = 2.0f * n / (r - l);
    m.m[1][1] = 2.0f * n / (t - b);
    m.m[0][2] = (r + l) / (r - l);
    m.m[1][2] = (t + b) / (t - b);
    m.m[2][2] = -(f + n) / (f - n);
    m.m[2][3] = -2.0f * f * n / (f - n);
    m.m[3][2] = -1.0f;
    if (c->matrix_mode == GL_PROJECTION) mat_mul(&c->proj, &c->proj, &m);
    else mat_mul(dgl_cur_matrix(c), dgl_cur_matrix(c), &m);
    c->mvp_valid = 0;
}
void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
             GLdouble nearVal, GLdouble farVal)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (left == right || bottom == top || nearVal == farVal) {
        dgl_set_error(c, GL_INVALID_VALUE);
        return;
    }
    dgl_mat_t m;
    for (int i = 0; i < 4 * 4; i++) ((float *)m.m)[i] = 0.0f;
    float l = (float)left, r = (float)right, b = (float)bottom, t = (float)top;
    float n = (float)nearVal, f = (float)farVal;
    m.m[0][0] = 2.0f / (r - l);
    m.m[1][1] = 2.0f / (t - b);
    m.m[2][2] = -2.0f / (f - n);
    m.m[0][3] = -(r + l) / (r - l);
    m.m[1][3] = -(t + b) / (t - b);
    m.m[2][3] = -(f + n) / (f - n);
    m.m[3][3] = 1.0f;
    mat_mul(dgl_cur_matrix(c), dgl_cur_matrix(c), &m);
    c->mvp_valid = 0;
}
/* ---------------------------------------------------------------------- */
/* Вершинный конвейер: освещение, матрицы, клиппинг                       */
/* ---------------------------------------------------------------------- */

struct clip_v_s {
    float x, y, z, w;
    float r, g, b, a;
    float u, v;
};

typedef struct scr_v {
    i64 x, y;      /* Q16, начало координат — левый нижний угол GL */
    i64 xw, yw;    /* Q16, исходные оконные координаты для линий */
    i64 zq, rq, gq, bq, aq, uq, vq, qq;
} scr_v_t;

static float dot3f(float ax, float ay, float az, float bx, float by, float bz)
{
    return ax * bx + ay * by + az * bz;
}
static void norm3f(float *x, float *y, float *z)
{
    float l = dgl_sqrtf(*x * *x + *y * *y + *z * *z);
    if (l > 0.000001f) { *x /= l; *y /= l; *z /= l; }
}
static float powf_approx(float b, float e)
{
    if (e <= 0.0f) return 1.0f;
    int ie = (int)e;
    float f = e - (float)ie;
    if (ie > 64) ie = 64;
    float r = 1.0f, base = b;
    while (ie > 0) {
        if (ie & 1) r *= base;
        base *= base;
        ie >>= 1;
    }
    if (f > 0.5f) r *= b;
    return r;
}

static void dgl_material_color(DGLContext *c, float amb[3], float dif[3])
{
    for (int i = 0; i < 3; i++) { amb[i] = c->mat_ambient[i]; dif[i] = c->mat_diffuse[i]; }
    if (c->caps[CAP_COLOR_MATERIAL]) {
        GLenum m = c->color_material_mode;
        if (m == GL_AMBIENT) amb[0] = amb[1] = amb[2] = 0.0f;
        else if (m == GL_DIFFUSE) dif[0] = dif[1] = dif[2] = 0.0f;
        for (int i = 0; i < 3; i++) {
            if (m == GL_AMBIENT || m == GL_AMBIENT_AND_DIFFUSE)
                amb[i] = c->cur_color[i];
            if (m == GL_DIFFUSE || m == GL_AMBIENT_AND_DIFFUSE)
                dif[i] = c->cur_color[i];
        }
    }
}

static void dgl_light_vertex(DGLContext *c, const float eye[4],
                             const float normal_obj[3], float out[4])
{
    float nx = c->mv.m[0][0] * normal_obj[0] + c->mv.m[0][1] * normal_obj[1] +
               c->mv.m[0][2] * normal_obj[2];
    float ny = c->mv.m[1][0] * normal_obj[0] + c->mv.m[1][1] * normal_obj[1] +
               c->mv.m[1][2] * normal_obj[2];
    float nz = c->mv.m[2][0] * normal_obj[0] + c->mv.m[2][1] * normal_obj[1] +
               c->mv.m[2][2] * normal_obj[2];
    norm3f(&nx, &ny, &nz);

    float amb[3], dif[3];
    dgl_material_color(c, amb, dif);
    float res[3];
    for (int i = 0; i < 3; i++)
        res[i] = c->mat_emission[i] + amb[i] * c->light_model_ambient[i];
    float alpha = c->mat_diffuse[3];

    float vx = 0.0f, vy = 0.0f, vz = 1.0f;
    if (c->light_model_two_side) { }
    if (!c->caps[CAP_NORMALIZE]) {
        float eyelen = dgl_sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);
        if (eyelen > 0.001f) { vx = -eye[0] / eyelen; vy = -eye[1] / eyelen; vz = -eye[2] / eyelen; }
    }

    for (int li = 0; li < DGL_MAX_LIGHTS; li++) {
        dgl_light_t *L = &c->lights[li];
        if (!L->enabled) continue;
        float lx = L->position[0], ly = L->position[1], lz = L->position[2];
        float atten = 1.0f;
        if (L->position[3] != 0.0f) {
            lx -= eye[0]; ly -= eye[1]; lz -= eye[2];
            float dist = dgl_sqrtf(lx * lx + ly * ly + lz * lz);
            if (dist > 0.0001f) {
                float fd = dist / (L->position[3] != 0.0f ? L->position[3] : 1.0f);
                atten = 1.0f / (1.0f + 0.09f * fd + 0.032f * fd * fd);
            }
        }
        norm3f(&lx, &ly, &lz);
        float ndl = dot3f(nx, ny, nz, lx, ly, lz);
        if (ndl < 0.0f) ndl = 0.0f;
        for (int i = 0; i < 3; i++) {
            res[i] += (L->ambient[i] * amb[i] +
                       L->diffuse[i] * dif[i] * ndl) * atten;
        }
        if (ndl > 0.0f && c->mat_shininess >= 0.0f) {
            float hx = lx + vx, hy = ly + vy, hz = lz + vz;
            norm3f(&hx, &hy, &hz);
            float ndh = dot3f(nx, ny, nz, hx, hy, hz);
            if (ndh > 0.0f) {
                float sp = powf_approx(ndh, c->mat_shininess);
                for (int i = 0; i < 3; i++)
                    res[i] += L->specular[i] * c->mat_specular[i] * sp * ndl * atten;
            }
        }
    }
    for (int i = 0; i < 3; i++) out[i] = dgl_clamp01(res[i]);
    out[3] = dgl_clamp01(alpha);
}

static void dgl_transform_vertex(DGLContext *c, float x, float y, float z,
                                 float w, clip_v_t *out)
{
    float obj[4] = { x, y, z, w };
    float eye[4], clip[4];
    if (c->caps[CAP_LIGHTING])
        mat_mul_vec4(&c->mv, obj, eye);
    dgl_update_mvp(c);
    mat_mul_vec4(&c->mvp, obj, clip);
    out->x = clip[0]; out->y = clip[1]; out->z = clip[2]; out->w = clip[3];
    if (c->caps[CAP_LIGHTING]) {
        float col[4];
        dgl_light_vertex(c, eye, c->cur_normal, col);
        out->r = col[0]; out->g = col[1]; out->b = col[2]; out->a = col[3];
    } else {
        out->r = c->cur_color[0]; out->g = c->cur_color[1];
        out->b = c->cur_color[2]; out->a = c->cur_color[3];
    }
    float u = c->cur_texcoord[0], v = c->cur_texcoord[1];
    if (c->texture_matrix_enabled) {
        float tv[4] = { u, v, 0.0f, 1.0f }, to[4];
        mat_mul_vec4(&c->tex, tv, to);
        if (to[3] != 0.0f) { u = to[0] / to[3]; v = to[1] / to[3]; }
        else { u = to[0]; v = to[1]; }
    }
    out->u = u; out->v = v;
}

static float clip_plane_dist(const clip_v_t *v, int plane)
{
    switch (plane) {
    case 0: return v->w + v->x;
    case 1: return v->w - v->x;
    case 2: return v->w + v->y;
    case 3: return v->w - v->y;
    case 4: return v->w + v->z;
    default: return v->w - v->z;
    }
}
static void clip_interp(const clip_v_t *a, const clip_v_t *b, float t,
                        clip_v_t *out)
{
    out->x = a->x + (b->x - a->x) * t;
    out->y = a->y + (b->y - a->y) * t;
    out->z = a->z + (b->z - a->z) * t;
    out->w = a->w + (b->w - a->w) * t;
    out->r = a->r + (b->r - a->r) * t;
    out->g = a->g + (b->g - a->g) * t;
    out->b = a->b + (b->b - a->b) * t;
    out->a = a->a + (b->a - a->a) * t;
    out->u = a->u + (b->u - a->u) * t;
    out->v = a->v + (b->v - a->v) * t;
}

static int dgl_to_screen(DGLContext *c, const clip_v_t *v, scr_v_t *s)
{
    if (v->w <= 0.00001f) return 0;
    float invw = 1.0f / v->w;
    float nx = v->x * invw, ny = v->y * invw, nz = v->z * invw;
    if (nz < -1.0f) nz = -1.0f;
    if (nz > 1.0f) nz = 1.0f;
    float vx = (float)c->viewport[0] + (nx * 0.5f + 0.5f) * (float)c->viewport[2];
    float vy = (float)c->viewport[1] + (ny * 0.5f + 0.5f) * (float)c->viewport[3];
    s->xw = (i64)(vx * 65536.0f + (vx < 0 ? -0.5f : 0.5f));
    s->yw = (i64)(vy * 65536.0f + (vy < 0 ? -0.5f : 0.5f));
    s->x = s->xw;
    s->y = s->yw;
    float depth = nz * 0.5f + 0.5f;
    s->zq = (i64)(depth * 16777215.0f * 65536.0f + 0.5f);
    s->rq = (i64)(dgl_clamp01(v->r) * 255.0f * 65536.0f + 0.5f);
    s->gq = (i64)(dgl_clamp01(v->g) * 255.0f * 65536.0f + 0.5f);
    s->bq = (i64)(dgl_clamp01(v->b) * 255.0f * 65536.0f + 0.5f);
    s->aq = (i64)(dgl_clamp01(v->a) * 255.0f * 65536.0f + 0.5f);
    s->uq = (i64)(v->u * invw * 65536.0f);
    s->vq = (i64)(v->v * invw * 65536.0f);
    s->qq = (i64)(invw * 65536.0f);
    return 1;
}

/* ---------------------------------------------------------------------- */
/* Текстуры и растеризация                                                */
/* ---------------------------------------------------------------------- */

static int dgl_depth_ok(GLenum func, u32 src, u32 dst)
{
    switch (func) {
    case GL_NEVER: return 0;
    case GL_LESS: return src < dst;
    case GL_EQUAL: return src == dst;
    case GL_LEQUAL: return src <= dst;
    case GL_GREATER: return src > dst;
    case GL_NOTEQUAL: return src != dst;
    case GL_GEQUAL: return src >= dst;
    default: return 1;
    }
}

static u32 dgl_blend_channel(u32 src, u32 dst, u32 fs, u32 fd)
{
    u32 v = dgl_div255(src * fs + dst * fd);
    return v > 255u ? 255u : v;
}
static void dgl_blend_factors(GLuint mode, int is_src, u32 sr, u32 sg,
                              u32 sb, u32 sa, u32 dr, u32 dg, u32 db,
                              u32 da, u32 *fr, u32 *fg, u32 *fb)
{
    u32 a = 255u;
    switch (mode) {
    case GL_ZERO: *fr = *fg = *fb = 0; return;
    case GL_ONE: *fr = *fg = *fb = 255; return;
    case GL_SRC_COLOR: *fr = sr; *fg = sg; *fb = sb; return;
    case GL_ONE_MINUS_SRC_COLOR: *fr = 255 - sr; *fg = 255 - sg; *fb = 255 - sb; return;
    case GL_DST_COLOR: *fr = dr; *fg = dg; *fb = db; return;
    case GL_ONE_MINUS_DST_COLOR: *fr = 255 - dr; *fg = 255 - dg; *fb = 255 - db; return;
    case GL_SRC_ALPHA: a = sa; break;
    case GL_ONE_MINUS_SRC_ALPHA: a = 255 - sa; break;
    case GL_DST_ALPHA: a = da; break;
    case GL_ONE_MINUS_DST_ALPHA: a = 255 - da; break;
    default: a = is_src ? sa : 255 - sa; break;
    }
    *fr = *fg = *fb = a;
}

static int dgl_alpha_ok(GLenum func, u32 a, u32 ref)
{
    switch (func) {
    case GL_NEVER: return 0;
    case GL_LESS: return a < ref;
    case GL_EQUAL: return a == ref;
    case GL_LEQUAL: return a <= ref;
    case GL_GREATER: return a > ref;
    case GL_NOTEQUAL: return a != ref;
    case GL_GEQUAL: return a >= ref;
    default: return 1;
    }
}

static inline int dgl_clip_bounds(DGLContext *c, int *x0, int *y0,
                                  int *x1, int *y1)
{
    int bx0 = c->viewport[0], by0 = c->viewport[1];
    int bx1 = c->viewport[0] + c->viewport[2];
    int by1 = c->viewport[1] + c->viewport[3];
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > c->draw->width) bx1 = c->draw->width;
    if (by1 > c->draw->height) by1 = c->draw->height;
    if (c->caps[CAP_SCISSOR]) {
        int sx0 = c->scissor[0], sy0 = c->scissor[1];
        int sx1 = sx0 + c->scissor[2], sy1 = sy0 + c->scissor[3];
        if (sx0 > bx0) bx0 = sx0;
        if (sy0 > by0) by0 = sy0;
        if (sx1 < bx1) bx1 = sx1;
        if (sy1 < by1) by1 = sy1;
    }
    *x0 = bx0; *y0 = by0; *x1 = bx1; *y1 = by1;
    return bx1 > bx0 && by1 > by0;
}

static inline int dgl_depth_early_ok(DGLContext *c, int x, int y, i64 zq)
{
    if (!c->caps[CAP_DEPTH] || !c->depth)
        return 1;
    dgl_surface_t *s = c->draw;
    int row = s->height - 1 - y;
    u32 zd = zq <= 0 ? 0 : (zq >> 16) > 0xFFFFFF ? 0xFFFFFFu : (u32)(zq >> 16);
    u32 oldz = c->depth[(u64)row * s->width + x];
    return dgl_depth_ok(c->depth_func, zd, oldz);
}

static inline void dgl_put_pixel(DGLContext *c, int x, int y, u32 r, u32 g,
                                 u32 b, u32 a, i64 zq)
{
    dgl_surface_t *s = c->draw;
    if (x < 0 || y < 0 || x >= s->width || y >= s->height) return;
    int row = s->height - 1 - y;
    u32 *dp = (u32 *)s->pixels;
    u64 idx = (u64)row * (s->pitch / 4u) + (u32)x;
    u32 zd = zq <= 0 ? 0 : (zq >> 16) > 0xFFFFFF ? 0xFFFFFFu : (u32)(zq >> 16);
    if (c->caps[CAP_DEPTH] && c->depth) {
        u32 oldz = c->depth[(u64)row * s->width + x];
        if (!dgl_depth_ok(c->depth_func, zd, oldz)) return;
        if (c->depth_mask) c->depth[(u64)row * s->width + x] = zd;
    }
    u32 ref = c->alpha_ref_u8;
    if (c->caps[CAP_ALPHA] && !dgl_alpha_ok(c->alpha_func, a, ref)) return;
    if (c->caps[CAP_FOG] && c->fog_mode != 0) {
        float t = 1.0f;
        if (c->fog_mode == GL_LINEAR) {
            float d = (float)(zd) / 16777215.0f;
            if (c->fog_end > c->fog_start)
                t = (c->fog_end - d) / (c->fog_end - c->fog_start);
        } else {
            t = 0.5f;
        }
        t = dgl_clamp01(t);
        float fr = c->fog_color[0] * 255.0f;
        float fg = c->fog_color[1] * 255.0f;
        float fb = c->fog_color[2] * 255.0f;
        r = (u32)(r * t + fr * (1.0f - t));
        g = (u32)(g * t + fg * (1.0f - t));
        b = (u32)(b * t + fb * (1.0f - t));
    }
    u32 out_r = r, out_g = g, out_b = b;
    if (c->caps[CAP_BLEND] && a < 255u) {
        u32 old = dp[idx];
        u32 dr, dg, db;
        if (s->format == DELTA_FMT_XBGR8888_LE) {
            dr = old & 255; dg = (old >> 8) & 255; db = (old >> 16) & 255;
        } else {
            dr = (old >> 16) & 255; dg = (old >> 8) & 255; db = old & 255;
        }
        u32 fsr, fsg, fsb, fdr, fdg, fdb;
        dgl_blend_factors(c->blend_src, 1, r, g, b, a, dr, dg, db, 255,
                          &fsr, &fsg, &fsb);
        dgl_blend_factors(c->blend_dst, 0, r, g, b, a, dr, dg, db, 255,
                          &fdr, &fdg, &fdb);
        out_r = dgl_blend_channel(r, dr, fsr, fdr);
        out_g = dgl_blend_channel(g, dg, fsg, fdg);
        out_b = dgl_blend_channel(b, db, fsb, fdb);
    }
    if (!c->color_mask[0] || !c->color_mask[1] || !c->color_mask[2]) {
        u32 old = dp[idx];
        u32 dr, dg, db;
        if (s->format == DELTA_FMT_XBGR8888_LE) {
            dr = old & 255; dg = (old >> 8) & 255; db = (old >> 16) & 255;
        } else {
            dr = (old >> 16) & 255; dg = (old >> 8) & 255; db = old & 255;
        }
        if (!c->color_mask[0]) out_r = dr;
        if (!c->color_mask[1]) out_g = dg;
        if (!c->color_mask[2]) out_b = db;
    }
    dp[idx] = dgl_pack_fmt(out_r, out_g, out_b, s->format);
}

static inline void tex_wrap_coord(GLint mode, int size, i64 coord_q16,
                                  int *idx0, int *idx1, int *frac)
{
    i64 c = coord_q16;
    if (mode == GL_REPEAT) {
        c &= 0xFFFF;
    } else {
        if (c < 0) c = 0;
        if (c > 65535) c = 65535;
    }
    i64 fx = (c * (i64)size); /* Q16 texel position */
    int i0 = (int)(fx >> 16);
    int f = (int)(fx & 0xFFFF);
    if (i0 < 0) i0 = 0;
    if (i0 >= size) i0 = size - 1;
    int i1;
    if (mode == GL_REPEAT) i1 = (i0 + 1) % size;
    else i1 = (i0 + 1 < size) ? i0 + 1 : i0;
    *idx0 = i0; *idx1 = i1; *frac = f;
}

static void dgl_sample_tex_cached(const dgl_tex_t *t, int linear,
                                  i64 uq, i64 vq,
                                  u32 *tr, u32 *tg, u32 *tb, u32 *ta)
{
    int x0, x1, y0, y1, fx, fy;
    tex_wrap_coord(t->wrap_s, t->width, uq, &x0, &x1, &fx);
    tex_wrap_coord(t->wrap_t, t->height, vq, &y0, &y1, &fy);
    if (linear) {
        u32 p00 = t->pixels[y0 * t->width + x0];
        u32 p10 = t->pixels[y0 * t->width + x1];
        u32 p01 = t->pixels[y1 * t->width + x0];
        u32 p11 = t->pixels[y1 * t->width + x1];
        int w00 = ((65536 - fx) >> 8) * ((65536 - fy) >> 8);
        int w10 = (fx >> 8) * ((65536 - fy) >> 8);
        int w01 = ((65536 - fx) >> 8) * (fy >> 8);
        int w11 = (fx >> 8) * (fy >> 8);
        u32 r = ((p00 >> 16 & 255) * (u32)w00 + (p10 >> 16 & 255) * (u32)w10 +
                 (p01 >> 16 & 255) * (u32)w01 + (p11 >> 16 & 255) * (u32)w11) >> 16;
        u32 g = ((p00 >> 8 & 255) * (u32)w00 + (p10 >> 8 & 255) * (u32)w10 +
                 (p01 >> 8 & 255) * (u32)w01 + (p11 >> 8 & 255) * (u32)w11) >> 16;
        u32 b = ((p00 & 255) * (u32)w00 + (p10 & 255) * (u32)w10 +
                 (p01 & 255) * (u32)w01 + (p11 & 255) * (u32)w11) >> 16;
        u32 a = (((p00 >> 24) & 255) * (u32)w00 + ((p10 >> 24) & 255) * (u32)w10 +
                 ((p01 >> 24) & 255) * (u32)w01 + ((p11 >> 24) & 255) * (u32)w11) >> 16;
        *tr = r > 255 ? 255 : r; *tg = g > 255 ? 255 : g;
        *tb = b > 255 ? 255 : b; *ta = a > 255 ? 255 : a;
        return;
    }
    u32 p = t->pixels[y0 * t->width + x0];
    *tr = (p >> 16) & 255; *tg = (p >> 8) & 255; *tb = p & 255;
    *ta = (p >> 24) & 255;
}

static void dgl_sample_texture(DGLContext *c, i64 uq, i64 vq,
                               u32 *tr, u32 *tg, u32 *tb, u32 *ta)
{
    if (c->bound_texture == 0 || c->bound_texture >= DGL_MAX_TEXTURES) {
        *tr = *tg = *tb = 255; *ta = 255; return;
    }
    const dgl_tex_t *t = &c->textures[c->bound_texture];
    if (!t->used || !t->pixels || t->width <= 0 || t->height <= 0) {
        *tr = *tg = *tb = 255; *ta = 255; return;
    }
    dgl_sample_tex_cached(t, t->mag == GL_LINEAR || t->min == GL_LINEAR,
                          uq, vq, tr, tg, tb, ta);
}

static i64 dgl_clamp_i64(i64 v, i64 lo, i64 hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void dgl_raster_point(DGLContext *c, const scr_v_t *s)
{
    int bx0, by0, bx1, by1;
    if (!dgl_clip_bounds(c, &bx0, &by0, &bx1, &by1)) return;
    int x = (int)((s->x + 32768) >> 16);
    int y = (int)((s->y + 32768) >> 16);
    if (x < bx0 || x >= bx1 || y < by0 || y >= by1) return;
    u32 r = (u32)dgl_clamp_i64(s->rq >> 16, 0, 255);
    u32 g = (u32)dgl_clamp_i64(s->gq >> 16, 0, 255);
    u32 b = (u32)dgl_clamp_i64(s->bq >> 16, 0, 255);
    u32 a = (u32)dgl_clamp_i64(s->aq >> 16, 0, 255);
    dgl_put_pixel(c, x, y, r, g, b, a, s->zq);
    c->stats.vertices++;
}

static void dgl_raster_line(DGLContext *c, scr_v_t a, scr_v_t b)
{
    int bx0, by0, bx1, by1;
    if (!dgl_clip_bounds(c, &bx0, &by0, &bx1, &by1)) return;
    i64 dx = b.x - a.x, dy = b.y - a.y;
    i64 adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int steps = (int)((adx > ady ? adx : ady) >> 16);
    if (steps <= 0) {
        dgl_raster_point(c, &a);
        return;
    }
    i64 sx = dx / steps, sy = dy / steps;
    i64 rz = (b.zq - a.zq) / steps, rr = (b.rq - a.rq) / steps;
    i64 rg = (b.gq - a.gq) / steps, rb = (b.bq - a.bq) / steps;
    i64 ra = (b.aq - a.aq) / steps;
    i64 x = a.x, y = a.y, z = a.zq, r = a.rq, g = a.gq;
    i64 bl = a.bq, al = a.aq;
    for (int i = 0; i <= steps; i++) {
        int px = (int)((x + 32768) >> 16);
        int py = (int)((y + 32768) >> 16);
        if (px >= bx0 && px < bx1 && py >= by0 && py < by1) {
            dgl_put_pixel(c, px, py,
                          (u32)dgl_clamp_i64(r >> 16, 0, 255),
                          (u32)dgl_clamp_i64(g >> 16, 0, 255),
                          (u32)dgl_clamp_i64(bl >> 16, 0, 255),
                          (u32)dgl_clamp_i64(al >> 16, 0, 255), z);
        }
        x += sx; y += sy; z += rz; r += rr; g += rg; bl += rb; al += ra;
    }
    c->stats.vertices += 2;
}
static i64 dgl_bary_edge(const scr_v_t *a, const scr_v_t *b, i64 px, i64 py)
{
    return (b->x - a->x) * (py - a->y) - (b->y - a->y) * (px - a->x);
}

typedef struct raster_attr {
    i64 v0[8], v1[8], v2[8];
    i64 dx[8], dy[8];
} raster_attr_t;

static i64 dgl_attr_start(const raster_attr_t *r, int i, i64 l1, i64 l2)
{
    i128 val = (i128)r->v0[i] * 65536 +
               ((i128)(r->v1[i] - r->v0[i]) * l1) +
               ((i128)(r->v2[i] - r->v0[i]) * l2);
    return (i64)(val >> 16);
}

static inline u32 dgl_clamp_q16_u8(i64 v)
{
    i64 x = v >> 16;
    if (x < 0) return 0u;
    if (x > 255) return 255u;
    return (u32)x;
}

static inline i64 dgl_floor_div_pos(i64 a, i64 b)
{
    if (a >= 0) return a / b;
    return -((-a + b - 1) / b);
}

static inline i64 dgl_ceil_div_pos(i64 a, i64 b)
{
    if (a >= 0) return (a + b - 1) / b;
    return -((-a) / b);
}

/* Ужесточает диапазон t по неравенству s + t*g >= 0. */
static inline void dgl_edge_span(i64 s, i64 g, i64 *lo, i64 *hi)
{
    if (g == 0) {
        if (s < 0) {
            *lo = 1;
            *hi = 0;
        }
        return;
    }
    if (g > 0) {
        i64 t = dgl_ceil_div_pos(-s, g);
        if (t > *lo) *lo = t;
    } else {
        i64 t = dgl_floor_div_pos(s, -g);
        if (t < *hi) *hi = t;
    }
}

static void dgl_raster_triangle(DGLContext *c, scr_v_t a, scr_v_t b, scr_v_t d)
{
    int bx0, by0, bx1, by1;
    if (!dgl_clip_bounds(c, &bx0, &by0, &bx1, &by1)) return;
    i64 area0 = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
    if (area0 == 0) return;
    int front_ccw = area0 > 0;
    if (c->caps[CAP_CULL]) {
        int is_front = (c->front_face == GL_CCW) ? front_ccw : !front_ccw;
        if (c->cull_mode == GL_FRONT_AND_BACK) return;
        if (c->cull_mode == GL_FRONT && is_front) return;
        if (c->cull_mode == GL_BACK && !is_front) return;
    }
    if (area0 < 0) { scr_v_t t = b; b = d; d = t; area0 = -area0; }

    int pminx = (int)(a.x < b.x ? (a.x < d.x ? a.x : d.x) : (b.x < d.x ? b.x : d.x)) >> 16;
    int pmaxx = (int)(a.x > b.x ? (a.x > d.x ? a.x : d.x) : (b.x > d.x ? b.x : d.x)) >> 16;
    int pminy = (int)(a.y < b.y ? (a.y < d.y ? a.y : d.y) : (b.y < d.y ? b.y : d.y)) >> 16;
    int pmaxy = (int)(a.y > b.y ? (a.y > d.y ? a.y : d.y) : (b.y > d.y ? b.y : d.y)) >> 16;
    if (pminx < bx0) pminx = bx0;
    if (pminy < by0) pminy = by0;
    if (pmaxx >= bx1) pmaxx = bx1 - 1;
    if (pmaxy >= by1) pmaxy = by1 - 1;
    if (pminx > pmaxx || pminy > pmaxy) return;

    i64 gbx = (i64)(((i128)(d.y - a.y) << 32) / area0);
    i64 gby = (i64)(((i128)(a.x - d.x) << 32) / area0);
    i64 gcx = (i64)(((i128)(a.y - b.y) << 32) / area0);
    i64 gcy = (i64)(((i128)(b.x - a.x) << 32) / area0);

    raster_attr_t ra;
    i64 aa[8] = {a.zq, a.rq, a.gq, a.bq, a.aq, a.uq, a.vq, a.qq};
    i64 ba[8] = {b.zq, b.rq, b.gq, b.bq, b.aq, b.uq, b.vq, b.qq};
    i64 ca[8] = {d.zq, d.rq, d.gq, d.bq, d.aq, d.uq, d.vq, d.qq};
    for (int i = 0; i < 8; i++) {
        ra.v0[i] = aa[i]; ra.v1[i] = ba[i]; ra.v2[i] = ca[i];
        ra.dx[i] = (i64)((((i128)(ba[i] - aa[i]) * gbx) +
                         ((i128)(ca[i] - aa[i]) * gcx)) >> 16);
        ra.dy[i] = (i64)((((i128)(ba[i] - aa[i]) * gby) +
                         ((i128)(ca[i] - aa[i]) * gcy)) >> 16);
    }

    i64 px = (i64)pminx * 65536 + 32768;
    i64 py = (i64)pminy * 65536 + 32768;
    i64 la = (i64)(((i128)dgl_bary_edge(&b, &d, px, py) * 65536) / area0);
    i64 lb = (i64)(((i128)dgl_bary_edge(&d, &a, px, py) * 65536) / area0);
    i64 lc = 65536 - la - lb;
    i64 gax = -gbx - gcx, gay = -gby - gcy;

    i64 row[8];
    for (int i = 0; i < 8; i++) row[i] = dgl_attr_start(&ra, i, lb, lc);
    dgl_tex_t *tex = NULL;
    int tex_linear = 0;
    int use_tex = c->caps[CAP_TEXTURE] && c->bound_texture > 0 &&
                  c->bound_texture < DGL_MAX_TEXTURES &&
                  c->textures[c->bound_texture].used;
    if (use_tex) {
        tex = &c->textures[c->bound_texture];
        if (!tex->pixels || tex->width <= 0 || tex->height <= 0)
            use_tex = 0;
        else
            tex_linear = (tex->mag == GL_LINEAR || tex->min == GL_LINEAR);
    }
    int tl_a = (d.y < b.y) || (d.y == b.y && d.x < b.x);
    int tl_b = (a.y < d.y) || (a.y == d.y && a.x < d.x);
    int tl_c = (b.y < a.y) || (b.y == a.y && b.x < a.x);
    int flat = (c->shade_model == GL_FLAT);
    i64 const_r = a.rq, const_g = a.gq, const_b = a.bq, const_a = a.aq;
    /* 9.6.3: быстрый путь для типичного состояния (без blend/fog/alpha
     * test, color mask включён, depth LESS или выключен). Прямые указатели
     * строк и быстрый nearest+REPEAT сэмплинг ускоряют программный рендер
     * в QEMU TCG. */
    dgl_surface_t *dst = c->draw;
    int fast_color = !c->caps[CAP_BLEND] && !c->caps[CAP_FOG] &&
                     !c->caps[CAP_ALPHA] &&
                     c->color_mask[0] && c->color_mask[1] &&
                     c->color_mask[2];
    int fast_depth = (!c->caps[CAP_DEPTH] || !c->depth) ||
                     (c->depth_mask && c->depth_func == GL_LESS);
    int fast = fast_color && fast_depth;
    unsigned dst_fmt = dst->format;
    u32 dstride = dst->pitch / 4u;
    u32 *dpix = (u32 *)dst->pixels;
    int tex_near_repeat = use_tex && !tex_linear && tex &&
                          tex->wrap_s == GL_REPEAT &&
                          tex->wrap_t == GL_REPEAT;

    const u32 *tex_pix = tex ? tex->pixels : 0;
    u32 tex_w = tex ? (u32)tex->width : 0u;
    u32 tex_h = tex ? (u32)tex->height : 0u;
    int tex_replace = (c->tex_env_mode == GL_REPLACE);
    i64 dz = ra.dx[0], dr = ra.dx[1], dgc = ra.dx[2], db = ra.dx[3];
    i64 du = ra.dx[5], dv = ra.dx[6], dq = ra.dx[7];
    int fast_z = (c->caps[CAP_DEPTH] && c->depth) ? 1 : 0;

    for (int yy = pminy; yy <= pmaxy; yy++) {
        i64 al = la, bl = lb, cl = lc;
        i64 attr[8];
        if (fast) {
            int row_i = dst->height - 1 - yy;
            u32 *drow = dpix + (u64)row_i * dstride;
            u32 *zrow = fast_z ? c->depth + (u64)row_i * dst->width : 0;
            i64 tlo = 0, thi = pmaxx - pminx;
            /* 9.6.3: span по строке — не обходим пустые пиксели bbox. */
            dgl_edge_span(al, gax, &tlo, &thi);
            dgl_edge_span(bl, gbx, &tlo, &thi);
            dgl_edge_span(cl, gcx, &tlo, &thi);
            if (tlo <= thi) {
                int x_lo, x_hi;
                i64 dxx;
                i64 z, cr, cgc, cb, cu, cv, cq;
                tlo -= 1;
                thi += 1;
                if (tlo < 0) tlo = 0;
                if (thi > pmaxx - pminx) thi = pmaxx - pminx;
                x_lo = pminx + (int)tlo;
                x_hi = pminx + (int)thi;
                dxx = (i64)tlo;
                al += dxx * gax;
                bl += dxx * gbx;
                cl += dxx * gcx;
                z = row[0] + dxx * dz;
                cr = row[1] + dxx * dr;
                cgc = row[2] + dxx * dgc;
                cb = row[3] + dxx * db;
                cu = row[5] + dxx * du;
                cv = row[6] + dxx * dv;
                cq = row[7] + dxx * dq;
                for (int xx = x_lo; xx <= x_hi; xx++) {
                    int in_a = al > 0 || (al == 0 && tl_a);
                    int in_b = bl > 0 || (bl == 0 && tl_b);
                    int in_c = cl > 0 || (cl == 0 && tl_c);
                    if (in_a && in_b && in_c) {
                        int depth_ok = 1;
                        u32 zd = 0;
                        if (zrow) {
                            zd = z <= 0 ? 0u :
                                 ((z >> 16) > 0xFFFFFF ?
                                  0xFFFFFFu : (u32)(z >> 16));
                            if (!(zd < zrow[xx]))
                                depth_ok = 0;
                        }
                        if (depth_ok) {
                            u32 rr, gg, bb;
                            if (zrow)
                                zrow[xx] = zd;
                            if (flat) {
                                rr = dgl_clamp_q16_u8(const_r);
                                gg = dgl_clamp_q16_u8(const_g);
                                bb = dgl_clamp_q16_u8(const_b);
                            } else {
                                rr = dgl_clamp_q16_u8(cr);
                                gg = dgl_clamp_q16_u8(cgc);
                                bb = dgl_clamp_q16_u8(cb);
                            }
                            if (use_tex && cq > 0) {
                                i64 uq, vq;
                                if (cq <= 0x7FFFFFFFLL &&
                                    cu >= -32767 && cu <= 32767 &&
                                    cv >= -32767 && cv <= 32767) {
                                    int32_t q32 = (int32_t)cq;
                                    uq = (int32_t)((int32_t)cu * 65536) / q32;
                                    vq = (int32_t)((int32_t)cv * 65536) / q32;
                                } else {
                                    uq = (cu * 65536) / cq;
                                    vq = (cv * 65536) / cq;
                                }
                                if (tex_near_repeat) {
                                    u32 fx = (u32)uq & 0xFFFFu;
                                    u32 fy = (u32)vq & 0xFFFFu;
                                    int tx = (int)(((u64)fx * tex_w) >> 16);
                                    int ty = (int)(((u64)fy * tex_h) >> 16);
                                    u32 p = tex_pix[(u32)ty * tex_w +
                                                    (u32)tx];
                                    u32 tr = (p >> 16) & 255u;
                                    u32 tg = (p >> 8) & 255u;
                                    u32 tb = p & 255u;
                                    if (tex_replace) {
                                        rr = tr; gg = tg; bb = tb;
                                    } else {
                                        rr = dgl_div255(rr * tr);
                                        gg = dgl_div255(gg * tg);
                                        bb = dgl_div255(bb * tb);
                                    }
                                } else {
                                    u32 tr, tg, tb, ta;
                                    dgl_sample_tex_cached(tex, tex_linear,
                                                          uq, vq,
                                                          &tr, &tg, &tb, &ta);
                                    if (tex_replace) {
                                        rr = tr; gg = tg; bb = tb;
                                    } else {
                                        rr = dgl_div255(rr * tr);
                                        gg = dgl_div255(gg * tg);
                                        bb = dgl_div255(bb * tb);
                                    }
                                }
                            }
                            drow[xx] = dgl_pack_fmt(rr, gg, bb, dst_fmt);
                        }
                    }
                    al += gax; bl += gbx; cl += gcx;
                    if (!flat) {
                        cr += dr; cgc += dgc; cb += db;
                    }
                    z += dz;
                    if (use_tex) {
                        cu += du; cv += dv; cq += dq;
                    }
                }
            }
        } else {
            for (int i = 0; i < 8; i++) attr[i] = row[i];
            for (int xx = pminx; xx <= pmaxx; xx++) {
                int in_a = al > 0 || (al == 0 && tl_a);
                int in_b = bl > 0 || (bl == 0 && tl_b);
                int in_c = cl > 0 || (cl == 0 && tl_c);
                if (in_a && in_b && in_c) {
                    u32 rr, gg, bb, aa;
                    if (use_tex &&
                        !dgl_depth_early_ok(c, xx, yy, attr[0])) {
                        al += gax; bl += gbx; cl += gcx;
                        if (!flat) {
                            attr[1] += ra.dx[1]; attr[2] += ra.dx[2];
                            attr[3] += ra.dx[3]; attr[4] += ra.dx[4];
                        }
                        attr[0] += ra.dx[0];
                        attr[5] += ra.dx[5]; attr[6] += ra.dx[6];
                        attr[7] += ra.dx[7];
                        continue;
                    }
                    if (flat) {
                        rr = (u32)dgl_clamp_i64(const_r >> 16, 0, 255);
                        gg = (u32)dgl_clamp_i64(const_g >> 16, 0, 255);
                        bb = (u32)dgl_clamp_i64(const_b >> 16, 0, 255);
                        aa = (u32)dgl_clamp_i64(const_a >> 16, 0, 255);
                    } else {
                        rr = (u32)dgl_clamp_i64(attr[1] >> 16, 0, 255);
                        gg = (u32)dgl_clamp_i64(attr[2] >> 16, 0, 255);
                        bb = (u32)dgl_clamp_i64(attr[3] >> 16, 0, 255);
                        aa = (u32)dgl_clamp_i64(attr[4] >> 16, 0, 255);
                    }
                    if (use_tex) {
                        i64 q = attr[7];
                        if (q > 0) {
                            i64 uq = (attr[5] * 65536) / q;
                            i64 vq = (attr[6] * 65536) / q;
                            u32 tr, tg, tb, ta;
                            dgl_sample_tex_cached(tex, tex_linear, uq, vq,
                                                  &tr, &tg, &tb, &ta);
                            if (c->tex_env_mode == GL_REPLACE) {
                                rr = tr; gg = tg; bb = tb; aa = ta;
                            } else {
                                rr = dgl_div255(rr * tr);
                                gg = dgl_div255(gg * tg);
                                bb = dgl_div255(bb * tb);
                                aa = dgl_div255(aa * ta);
                            }
                        }
                    }
                    dgl_put_pixel(c, xx, yy, rr, gg, bb, aa, attr[0]);
                }
                al += gax; bl += gbx; cl += gcx;
                if (!flat) {
                    attr[1] += ra.dx[1]; attr[2] += ra.dx[2];
                    attr[3] += ra.dx[3]; attr[4] += ra.dx[4];
                }
                attr[0] += ra.dx[0];
                if (use_tex) {
                    attr[5] += ra.dx[5]; attr[6] += ra.dx[6];
                    attr[7] += ra.dx[7];
                }
            }
        }
        la += gay; lb += gby; lc += gcy;
        for (int i = 0; i < 8; i++) row[i] += ra.dy[i];
    }
    c->stats.triangles++;
    c->stats.vertices += 3;
}

static void dgl_emit_clip_triangle(DGLContext *c, clip_v_t v0, clip_v_t v1,
                                   clip_v_t v2)
{
    clip_v_t poly[16], out[16];
    int n = 3;
    poly[0] = v0; poly[1] = v1; poly[2] = v2;
    for (int plane = 0; plane < 6 && n > 0; plane++) {
        int on = 0;
        for (int i = 0; i < n; i++) {
            clip_v_t *cur = &poly[i], *nxt = &poly[(i + 1) % n];
            float dc = clip_plane_dist(cur, plane);
            float dn = clip_plane_dist(nxt, plane);
            int inc = dc >= 0.0f, inn = dn >= 0.0f;
            if (inc) out[on++] = *cur;
            if (inc != inn) {
                float t = dc / (dc - dn);
                clip_interp(cur, nxt, t, &out[on++]);
            }
        }
        for (int i = 0; i < on; i++) poly[i] = out[i];
        n = on;
    }
    if (n < 3) return;
    scr_v_t s0;
    if (!dgl_to_screen(c, &poly[0], &s0)) return;
    for (int i = 1; i + 1 < n; i++) {
        scr_v_t s1, s2;
        if (!dgl_to_screen(c, &poly[i], &s1)) continue;
        if (!dgl_to_screen(c, &poly[i + 1], &s2)) continue;
        dgl_raster_triangle(c, s0, s1, s2);
    }
}

static void dgl_emit_clip_line(DGLContext *c, clip_v_t a, clip_v_t b)
{
    float t0 = 0.0f, t1 = 1.0f;
    for (int plane = 0; plane < 6; plane++) {
        float da = clip_plane_dist(&a, plane);
        float db = clip_plane_dist(&b, plane);
        if (da < 0.0f && db < 0.0f) return;
        if (da < 0.0f) {
            float t = da / (da - db);
            if (t > t0) t0 = t;
        } else if (db < 0.0f) {
            float t = da / (da - db);
            if (t < t1) t1 = t;
        }
    }
    if (t0 >= t1) return;
    clip_v_t ca, cb;
    clip_interp(&a, &b, t0, &ca);
    clip_interp(&a, &b, t1, &cb);
    scr_v_t sa, sb;
    if (!dgl_to_screen(c, &ca, &sa) || !dgl_to_screen(c, &cb, &sb)) return;
    dgl_raster_line(c, sa, sb);
}

static void dgl_emit_clip_point(DGLContext *c, clip_v_t v)
{
    for (int plane = 0; plane < 6; plane++)
        if (clip_plane_dist(&v, plane) < 0.0f) return;
    scr_v_t s;
    if (dgl_to_screen(c, &v, &s)) dgl_raster_point(c, &s);
}

/* ---------------------------------------------------------------------- */
/* Immediate mode, примитивы, display lists                               */
/* ---------------------------------------------------------------------- */

static void dgl_dl_push(DGLContext *c, unsigned type, GLenum mode,
                        const dgl_v_t *v)
{
    if (!c->compiling_list) return;
    unsigned idx = c->compiling_list - 1u;
    if (idx >= 64u) return;
    dgl_dlist_t *dl = &c->lists[idx];
    if (dl->count >= dl->cap) {
        unsigned ncap = dl->cap ? dl->cap * 2u : 64u;
        if (ncap > 65536u) return;
        dgl_dl_cmd_t *n = (dgl_dl_cmd_t *)delta_alloc(ncap * sizeof(*n));
        if (!n) return;
        if (dl->cmds) {
            memcpy(n, dl->cmds, dl->count * sizeof(*n));
            delta_free(dl->cmds);
        }
        dl->cmds = n;
        dl->cap = ncap;
    }
    dgl_dl_cmd_t *cmd = &dl->cmds[dl->count++];
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = type;
    cmd->mode = mode;
    if (v) {
        cmd->v[0] = v->x; cmd->v[1] = v->y; cmd->v[2] = v->z; cmd->v[3] = v->w;
        cmd->c[0] = v->r; cmd->c[1] = v->g; cmd->c[2] = v->b; cmd->c[3] = v->a;
        cmd->t[0] = v->u; cmd->t[1] = v->v;
    }
    cmd->edge = c->edge_flag;
}

static clip_v_t *dgl_im_reserve(DGLContext *c)
{
    if (!c->im_verts) {
        c->im_cap = 64;
        c->im_verts = (clip_v_t *)delta_alloc(c->im_cap * sizeof(clip_v_t));
        c->im_vdata = (dgl_v_t *)delta_alloc(c->im_cap * sizeof(dgl_v_t));
        c->im_modes = (GLenum *)delta_alloc(c->im_cap * sizeof(GLenum));
        if (!c->im_verts || !c->im_vdata || !c->im_modes) {
            c->im_cap = 0;
            return NULL;
        }
    }
    if (c->im_count >= c->im_cap) {
        unsigned ncap = c->im_cap * 2u;
        if (ncap > 65536u) ncap = 65536u;
        if (ncap <= c->im_count) return &c->im_verts[c->im_count - 1];
        clip_v_t *nv = (clip_v_t *)delta_alloc(ncap * sizeof(clip_v_t));
        dgl_v_t *nd = (dgl_v_t *)delta_alloc(ncap * sizeof(dgl_v_t));
        GLenum *nm = (GLenum *)delta_alloc(ncap * sizeof(GLenum));
        if (!nv || !nd || !nm) {
            if (nv) delta_free(nv);
            if (nd) delta_free(nd);
            if (nm) delta_free(nm);
            return &c->im_verts[c->im_count - 1];
        }
        memcpy(nv, c->im_verts, c->im_count * sizeof(clip_v_t));
        memcpy(nd, c->im_vdata, c->im_count * sizeof(dgl_v_t));
        memcpy(nm, c->im_modes, c->im_count * sizeof(GLenum));
        delta_free(c->im_verts); delta_free(c->im_vdata); delta_free(c->im_modes);
        c->im_verts = nv; c->im_vdata = nd; c->im_modes = nm; c->im_cap = ncap;
    }
    return &c->im_verts[c->im_count];
}

static void dgl_submit_vertex(DGLContext *c, float x, float y, float z,
                              float w)
{
    clip_v_t cv;
    dgl_transform_vertex(c, x, y, z, w, &cv);
    if (c->compiling_list &&
        (c->list_mode == GL_COMPILE || c->list_mode == GL_COMPILE_AND_EXECUTE)) {
        dgl_v_t v;
        v.x = x; v.y = y; v.z = z; v.w = w;
        v.r = cv.r; v.g = cv.g; v.b = cv.b; v.a = cv.a;
        v.u = c->cur_texcoord[0]; v.v = c->cur_texcoord[1];
        dgl_dl_push(c, 3, 0, &v);
        if (c->list_mode == GL_COMPILE)
            return;
    }
    if (!c->in_begin) return;
    clip_v_t *slot = dgl_im_reserve(c);
    if (!slot) return;
    *slot = cv;
    c->im_vdata[c->im_count].x = x; c->im_vdata[c->im_count].y = y;
    c->im_vdata[c->im_count].z = z; c->im_vdata[c->im_count].w = w;
    c->im_vdata[c->im_count].r = cv.r; c->im_vdata[c->im_count].g = cv.g;
    c->im_vdata[c->im_count].b = cv.b; c->im_vdata[c->im_count].a = cv.a;
    c->im_vdata[c->im_count].u = c->cur_texcoord[0];
    c->im_vdata[c->im_count].v = c->cur_texcoord[1];
    c->im_modes[c->im_count] = c->begin_mode;
    c->im_count++;
}

static void dgl_flush_immediate(DGLContext *c)
{
    unsigned n = c->im_count;
    GLenum m = c->begin_mode;
    if (n == 0) return;
    if (m == GL_POINTS) {
        for (unsigned i = 0; i < n; i++) dgl_emit_clip_point(c, c->im_verts[i]);
        c->stats.draw_calls++;
    } else if (m == GL_LINES) {
        for (unsigned i = 0; i + 1 < n; i += 2)
            dgl_emit_clip_line(c, c->im_verts[i], c->im_verts[i + 1]);
        c->stats.draw_calls++;
    } else if (m == GL_LINE_STRIP || m == GL_LINE_LOOP) {
        for (unsigned i = 0; i + 1 < n; i++)
            dgl_emit_clip_line(c, c->im_verts[i], c->im_verts[i + 1]);
        if (m == GL_LINE_LOOP && n > 2)
            dgl_emit_clip_line(c, c->im_verts[n - 1], c->im_verts[0]);
        c->stats.draw_calls++;
    } else if (m == GL_TRIANGLES) {
        for (unsigned i = 0; i + 2 < n; i += 3)
            dgl_emit_clip_triangle(c, c->im_verts[i], c->im_verts[i + 1],
                                   c->im_verts[i + 2]);
        c->stats.draw_calls++;
    } else if (m == GL_TRIANGLE_STRIP) {
        for (unsigned i = 0; i + 2 < n; i++) {
            if ((i & 1u) == 0)
                dgl_emit_clip_triangle(c, c->im_verts[i], c->im_verts[i + 1],
                                       c->im_verts[i + 2]);
            else
                dgl_emit_clip_triangle(c, c->im_verts[i + 1], c->im_verts[i],
                                       c->im_verts[i + 2]);
        }
        c->stats.draw_calls++;
    } else if (m == GL_TRIANGLE_FAN || m == GL_POLYGON) {
        for (unsigned i = 1; i + 1 < n; i++)
            dgl_emit_clip_triangle(c, c->im_verts[0], c->im_verts[i],
                                   c->im_verts[i + 1]);
        c->stats.draw_calls++;
    } else if (m == GL_QUADS) {
        for (unsigned i = 0; i + 3 < n; i += 4) {
            dgl_emit_clip_triangle(c, c->im_verts[i], c->im_verts[i + 1],
                                   c->im_verts[i + 2]);
            dgl_emit_clip_triangle(c, c->im_verts[i], c->im_verts[i + 2],
                                   c->im_verts[i + 3]);
        }
        c->stats.draw_calls++;
    } else if (m == GL_QUAD_STRIP) {
        for (unsigned i = 0; i + 3 < n; i += 2) {
            dgl_emit_clip_triangle(c, c->im_verts[i], c->im_verts[i + 1],
                                   c->im_verts[i + 2]);
            dgl_emit_clip_triangle(c, c->im_verts[i + 1], c->im_verts[i + 3],
                                   c->im_verts[i + 2]);
        }
        c->stats.draw_calls++;
    }
    if (c->virgl && n)
        (void)mt_virgl_draw_vbo(c->virgl, (uint32_t)m, 0u, n);
    c->im_count = 0;
}

void glBegin(GLenum mode)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (c->compiling_list &&
        (c->list_mode == GL_COMPILE || c->list_mode == GL_COMPILE_AND_EXECUTE)) {
        dgl_v_t v;
        memset(&v, 0, sizeof(v));
        dgl_dl_push(c, 1, mode, &v);
        if (c->list_mode == GL_COMPILE)
            return;
    }
    if (c->in_begin) { dgl_set_error(c, GL_INVALID_OPERATION); return; }
    if ((unsigned)mode > (unsigned)GL_POLYGON) {
        dgl_set_error(c, GL_INVALID_ENUM);
        return;
    }
    c->in_begin = 1;
    c->begin_mode = mode;
    c->im_count = 0;
}
void glEnd(void)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (c->compiling_list &&
        (c->list_mode == GL_COMPILE || c->list_mode == GL_COMPILE_AND_EXECUTE)) {
        dgl_v_t v;
        memset(&v, 0, sizeof(v));
        dgl_dl_push(c, 2, 0, &v);
        if (c->list_mode == GL_COMPILE)
            return;
    }
    if (!c->in_begin) { dgl_set_error(c, GL_INVALID_OPERATION); return; }
    dgl_flush_immediate(c);
    c->in_begin = 0;
}
/* ---------------------------------------------------------------------- */
/* Вершины, цвета, нормали, текстурные координаты                         */
/* ---------------------------------------------------------------------- */

void glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    DGLContext *c = dgl_current_ctx();
    if (c) dgl_submit_vertex(c, x, y, z, w);
}
void glVertex4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w)
{
    glVertex4f((float)x, (float)y, (float)z, (float)w);
}
void glVertex3f(GLfloat x, GLfloat y, GLfloat z) { glVertex4f(x, y, z, 1.0f); }
void glVertex3d(GLdouble x, GLdouble y, GLdouble z)
{
    glVertex4f((float)x, (float)y, (float)z, 1.0f);
}
void glVertex2f(GLfloat x, GLfloat y) { glVertex4f(x, y, 0.0f, 1.0f); }
void glVertex2d(GLdouble x, GLdouble y)
{
    glVertex4f((float)x, (float)y, 0.0f, 1.0f);
}
void glVertex4fv(const GLfloat *v)
{
    if (v) glVertex4f(v[0], v[1], v[2], v[3]);
}
void glVertex3fv(const GLfloat *v)
{
    if (v) glVertex4f(v[0], v[1], v[2], 1.0f);
}
void glVertex2fv(const GLfloat *v)
{
    if (v) glVertex4f(v[0], v[1], 0.0f, 1.0f);
}

static void dgl_cur_color_set(float r, float g, float b, float a)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->cur_color[0] = dgl_clamp01(r);
    c->cur_color[1] = dgl_clamp01(g);
    c->cur_color[2] = dgl_clamp01(b);
    c->cur_color[3] = dgl_clamp01(a);
}
void glColor3f(GLfloat r, GLfloat g, GLfloat b) { dgl_cur_color_set(r, g, b, 1.0f); }
void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { dgl_cur_color_set(r, g, b, a); }
void glColor3d(GLdouble r, GLdouble g, GLdouble b)
{
    dgl_cur_color_set((float)r, (float)g, (float)b, 1.0f);
}
void glColor4d(GLdouble r, GLdouble g, GLdouble b, GLdouble a)
{
    dgl_cur_color_set((float)r, (float)g, (float)b, (float)a);
}
void glColor3ub(GLubyte r, GLubyte g, GLubyte b)
{
    dgl_cur_color_set((float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f, 1.0f);
}
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
    dgl_cur_color_set((float)r / 255.0f, (float)g / 255.0f,
                      (float)b / 255.0f, (float)a / 255.0f);
}
void glColor3fv(const GLfloat *v)
{
    if (v) glColor4f(v[0], v[1], v[2], 1.0f);
}
void glColor4fv(const GLfloat *v)
{
    if (v) glColor4f(v[0], v[1], v[2], v[3]);
}
void glColor4ubv(const GLubyte *v)
{
    if (v) glColor4ub(v[0], v[1], v[2], v[3]);
}
void glNormal3f(GLfloat nx, GLfloat ny, GLfloat nz)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->cur_normal[0] = nx; c->cur_normal[1] = ny; c->cur_normal[2] = nz;
}
void glNormal3d(GLdouble nx, GLdouble ny, GLdouble nz)
{
    glNormal3f((float)nx, (float)ny, (float)nz);
}
void glNormal3fv(const GLfloat *v)
{
    if (v) glNormal3f(v[0], v[1], v[2]);
}
void glTexCoord1f(GLfloat s) { glTexCoord2f(s, 0.0f); }
void glTexCoord2f(GLfloat s, GLfloat t)
{
    DGLContext *c = dgl_current_ctx();
    if (c) { c->cur_texcoord[0] = s; c->cur_texcoord[1] = t; }
}
void glTexCoord2d(GLdouble s, GLdouble t)
{
    glTexCoord2f((float)s, (float)t);
}
void glTexCoord2fv(const GLfloat *v)
{
    if (v) glTexCoord2f(v[0], v[1]);
}
void glEdgeFlag(GLboolean flag) { if (dgl_current_ctx()) dgl_current_ctx()->edge_flag = flag; }
void glRectf(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2)
{
    glBegin(GL_QUADS);
    glVertex2f(x1, y1); glVertex2f(x2, y1);
    glVertex2f(x2, y2); glVertex2f(x1, y2);
    glEnd();
}
void glRecti(GLint x1, GLint y1, GLint x2, GLint y2)
{
    glRectf((float)x1, (float)y1, (float)x2, (float)y2);
}

/* ---------------------------------------------------------------------- */
/* Raster position и glDrawPixels                                         */
/* ---------------------------------------------------------------------- */

static void dgl_update_raster_window(DGLContext *c)
{
    float clip[4];
    dgl_update_mvp(c);
    mat_mul_vec4(&c->mvp, c->raster_pos, clip);
    if (clip[3] == 0.0f) return;
    float nx = clip[0] / clip[3], ny = clip[1] / clip[3];
    c->raster_x = (int)((float)c->viewport[0] +
                        (nx * 0.5f + 0.5f) * (float)c->viewport[2]);
    c->raster_y = (int)((float)c->viewport[1] +
                        (ny * 0.5f + 0.5f) * (float)c->viewport[3]);
}
void glRasterPos2i(GLint x, GLint y)
{
    glRasterPos3f((float)x, (float)y, 0.0f);
}
void glRasterPos2f(GLfloat x, GLfloat y) { glRasterPos3f(x, y, 0.0f); }
void glRasterPos3f(GLfloat x, GLfloat y, GLfloat z)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->raster_pos[0] = x; c->raster_pos[1] = y; c->raster_pos[2] = z;
    c->raster_pos[3] = 1.0f;
    dgl_update_raster_window(c);
}
void glWindowPos2i(GLint x, GLint y)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->raster_x = x; c->raster_y = y;
}
void glDrawPixels(GLsizei width, GLsizei height, GLenum format,
                  GLenum type, const GLvoid *pixels)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !c->drawable || !c->draw || !pixels || width <= 0 || height <= 0)
        return;
    if (type != GL_UNSIGNED_BYTE) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    if (format != GL_RGB && format != GL_RGBA && format != GL_ALPHA &&
        format != GL_LUMINANCE) {
        dgl_set_error(c, GL_INVALID_ENUM);
        return;
    }
    int bpp = (format == GL_RGBA) ? 4 : (format == GL_RGB ? 3 : 1);
    u32 stride = (u32)((width * bpp + c->pack_align - 1) / c->pack_align * c->pack_align);
    const u8 *base = (const u8 *)pixels;
    u32 *dst = (u32 *)c->draw->pixels;
    u32 dstride = c->draw->pitch / 4u;
    for (int row = 0; row < height; row++) {
        int y = c->raster_y + row;
        if (y < 0 || y >= c->draw->height) continue;
        const u8 *srow = base + (u64)row * stride;
        for (int col = 0; col < width; col++) {
            int x = c->raster_x + col;
            if (x < 0 || x >= c->draw->width) continue;
            u32 r = 255, g = 255, b = 255, a = 255;
            if (format == GL_RGBA) {
                r = srow[col * 4]; g = srow[col * 4 + 1];
                b = srow[col * 4 + 2]; a = srow[col * 4 + 3];
            } else if (format == GL_RGB) {
                r = srow[col * 3]; g = srow[col * 3 + 1];
                b = srow[col * 3 + 2];
            } else if (format == GL_ALPHA) {
                r = g = b = 255; a = srow[col];
            } else {
                r = g = b = srow[col];
            }
            dgl_put_pixel(c, x, y, r, g, b, a, 0);
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Vertex arrays                                                          */
/* ---------------------------------------------------------------------- */

static int dgl_array_index(GLenum array)
{
    if (array == GL_VERTEX_ARRAY) return 0;
    if (array == GL_NORMAL_ARRAY) return 1;
    if (array == GL_COLOR_ARRAY) return 2;
    if (array == GL_TEXTURE_COORD_ARRAY) return 3;
    return -1;
}
void glEnableClientState(GLenum array)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    int i = dgl_array_index(array);
    if (i < 0) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    c->array_enabled[i] = 1;
    c->array_valid = 1;
}
void glDisableClientState(GLenum array)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    int i = dgl_array_index(array);
    if (i < 0) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    c->array_enabled[i] = 0;
    c->array_valid = 1;
}
void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (size < 2 || size > 4) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    c->array_size[0] = size; c->array_type[0] = type;
    c->array_stride[0] = stride; c->array_ptr[0] = ptr;
    c->array_valid = 1;
}
void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (size < 3 || size > 4) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    c->array_size[2] = size; c->array_type[2] = type;
    c->array_stride[2] = stride; c->array_ptr[2] = ptr;
    c->array_valid = 1;
}
void glNormalPointer(GLenum type, GLsizei stride, const GLvoid *ptr)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    c->array_size[1] = 3; c->array_type[1] = type;
    c->array_stride[1] = stride; c->array_ptr[1] = ptr;
    c->array_valid = 1;
}
void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (size < 1 || size > 4) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    c->array_size[3] = size; c->array_type[3] = type;
    c->array_stride[3] = stride; c->array_ptr[3] = ptr;
    c->array_valid = 1;
}

static float dgl_arr_float(GLenum type, const void *base, int idx, int comps,
                           int component)
{
    const u8 *p = (const u8 *)base;
    switch (type) {
    case GL_FLOAT:
        return ((const GLfloat *)p)[idx * comps + component];
    case GL_BYTE:
        return (float)((const GLbyte *)p)[idx * comps + component] / 127.0f;
    case GL_UNSIGNED_BYTE:
        return (float)((const GLubyte *)p)[idx * comps + component] / 255.0f;
    case GL_SHORT:
        return (float)((const GLshort *)p)[idx * comps + component] / 32767.0f;
    case GL_UNSIGNED_SHORT:
        return (float)((const GLushort *)p)[idx * comps + component] / 65535.0f;
    case GL_INT:
        return (float)((const GLint *)p)[idx * comps + component];
    case GL_UNSIGNED_INT:
        return (float)((const GLuint *)p)[idx * comps + component] / 4294967295.0f;
    default:
        return 0.0f;
    }
}
static int dgl_array_type_size(GLenum type)
{
    switch (type) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: return 4;
    case GL_DOUBLE: return 8;
    default: return 0;
    }
}
static int dgl_fetch_array(const void *ptr, GLenum type, int comps,
                           int stride, int idx, float *out)
{
    if (!ptr) return 0;
    int ts = dgl_array_type_size(type);
    if (!ts) return 0;
    if (stride <= 0) stride = comps * ts;
    const u8 *base = (const u8 *)ptr + (u64)idx * (unsigned)stride;
    for (int i = 0; i < comps; i++) {
        if (type == GL_FLOAT) out[i] = ((const GLfloat *)base)[i];
        else if (type == GL_DOUBLE) out[i] = (float)((const GLdouble *)base)[i];
        else if (type == GL_UNSIGNED_BYTE) out[i] = (float)((const GLubyte *)base)[i] / 255.0f;
        else if (type == GL_BYTE) out[i] = (float)((const GLbyte *)base)[i] / 127.0f;
        else if (type == GL_UNSIGNED_SHORT) out[i] = (float)((const GLushort *)base)[i] / 65535.0f;
        else if (type == GL_SHORT) out[i] = (float)((const GLshort *)base)[i] / 32767.0f;
        else if (type == GL_UNSIGNED_INT) out[i] = (float)((const GLuint *)base)[i] / 4294967295.0f;
        else if (type == GL_INT) out[i] = (float)((const GLint *)base)[i];
        else out[i] = 0.0f;
    }
    return 1;
}

void glArrayElement(GLint i)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (c->array_enabled[2] && c->array_ptr[2]) {
        float col[4] = { 1, 1, 1, 1 };
        int sz = c->array_size[2];
        dgl_fetch_array(c->array_ptr[2], c->array_type[2], sz,
                        c->array_stride[2], i, col);
        glColor4f(col[0], col[1], col[2], sz == 4 ? col[3] : 1.0f);
    }
    if (c->array_enabled[1] && c->array_ptr[1]) {
        float n[3];
        if (dgl_fetch_array(c->array_ptr[1], c->array_type[1], 3,
                            c->array_stride[1], i, n))
            glNormal3f(n[0], n[1], n[2]);
    }
    if (c->array_enabled[3] && c->array_ptr[3]) {
        float t[4] = { 0, 0, 0, 1 };
        int sz = c->array_size[3];
        if (dgl_fetch_array(c->array_ptr[3], c->array_type[3], sz,
                            c->array_stride[3], i, t))
            glTexCoord2f(t[0], sz >= 2 ? t[1] : 0.0f);
    }
    if (c->array_enabled[0] && c->array_ptr[0]) {
        float v[4] = { 0, 0, 0, 1 };
        if (dgl_fetch_array(c->array_ptr[0], c->array_type[0],
                            c->array_size[0], c->array_stride[0], i, v)) {
            if (c->array_size[0] == 2) { v[2] = 0.0f; v[3] = 1.0f; }
            else if (c->array_size[0] == 3) v[3] = 1.0f;
            glVertex4f(v[0], v[1], v[2], v[3]);
        }
    }
}
void glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    if (count <= 0) return;
    glBegin(mode);
    for (int i = 0; i < count; i++) glArrayElement(first + i);
    glEnd();
}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices)
{
    if (!indices || count <= 0) return;
    glBegin(mode);
    for (int i = 0; i < count; i++) {
        int idx;
        if (type == GL_UNSIGNED_BYTE) idx = ((const GLubyte *)indices)[i];
        else if (type == GL_UNSIGNED_SHORT) idx = ((const GLushort *)indices)[i];
        else if (type == GL_UNSIGNED_INT) idx = (int)((const GLuint *)indices)[i];
        else { dgl_set_error(dgl_current_ctx(), GL_INVALID_ENUM); break; }
        glArrayElement(idx);
    }
    glEnd();
}
/* ---------------------------------------------------------------------- */
/* Текстуры                                                               */
/* ---------------------------------------------------------------------- */

static dgl_tex_t *dgl_bound_tex(DGLContext *c)
{
    if (!c || c->bound_texture == 0 || c->bound_texture >= DGL_MAX_TEXTURES)
        return NULL;
    return &c->textures[c->bound_texture];
}
void glGenTextures(GLsizei n, GLuint *textures)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !textures || n < 0) return;
    for (int i = 0; i < n; i++) {
        GLuint id = 0;
        for (GLuint k = 1; k < DGL_MAX_TEXTURES; k++) {
            if (!c->textures[k].used) {
                id = k;
                c->textures[k].used = 1;
                c->textures[k].width = c->textures[k].height = 0;
                c->textures[k].pixels = NULL;
                c->textures[k].mag = GL_NEAREST;
                c->textures[k].min = GL_NEAREST;
                c->textures[k].wrap_s = GL_REPEAT;
                c->textures[k].wrap_t = GL_REPEAT;
                c->textures[k].serial = ++c->tex_serial;
                break;
            }
        }
        if (!id) dgl_set_error(c, GL_OUT_OF_MEMORY);
        textures[i] = id;
    }
}
void glDeleteTextures(GLsizei n, const GLuint *textures)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !textures || n < 0) return;
    for (int i = 0; i < n; i++) {
        GLuint id = textures[i];
        if (id > 0 && id < DGL_MAX_TEXTURES) {
            if (c->textures[id].pixels) delta_free(c->textures[id].pixels);
            memset(&c->textures[id], 0, sizeof(dgl_tex_t));
            if (c->bound_texture == id) c->bound_texture = 0;
        }
    }
}
void glBindTexture(GLenum target, GLuint texture)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (target != GL_TEXTURE_2D) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    if (texture >= DGL_MAX_TEXTURES) { dgl_set_error(c, GL_INVALID_VALUE); return; }
    if (texture != 0 && !c->textures[texture].used)
        { dgl_set_error(c, GL_INVALID_OPERATION); return; }
    c->bound_texture = texture;
}
GLboolean glIsTexture(GLuint texture)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || texture == 0 || texture >= DGL_MAX_TEXTURES) return GL_FALSE;
    return c->textures[texture].used ? GL_TRUE : GL_FALSE;
}
static u32 dgl_tex_pixel_rgba(GLenum format, const u8 *p, int *bpp)
{
    u32 r = 255, g = 255, b = 255, a = 255;
    switch (format) {
    case GL_RGBA:
        r = p[0]; g = p[1]; b = p[2]; a = p[3]; *bpp = 4; break;
    case GL_RGB:
        r = p[0]; g = p[1]; b = p[2]; a = 255; *bpp = 3; break;
    case GL_LUMINANCE:
        r = g = b = p[0]; a = 255; *bpp = 1; break;
    case GL_ALPHA:
        r = g = b = 255; a = p[0]; *bpp = 1; break;
    default:
        *bpp = 4; break;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}
void glTexImage2D(GLenum target, GLint level, GLint internalformat,
                  GLsizei width, GLsizei height, GLint border,
                  GLenum format, GLenum type, const GLvoid *pixels)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (target != GL_TEXTURE_2D) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    dgl_tex_t *t = dgl_bound_tex(c);
    if (!t || level != 0 || border != 0) { dgl_set_error(c, GL_INVALID_OPERATION); return; }
    if (width <= 0 || height <= 0 || width > c->max_tex_size ||
        height > c->max_tex_size) {
        dgl_set_error(c, GL_INVALID_VALUE);
        return;
    }
    if (type != GL_UNSIGNED_BYTE) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    if (format != GL_RGBA && format != GL_RGB && format != GL_LUMINANCE &&
        format != GL_ALPHA) {
        dgl_set_error(c, GL_INVALID_ENUM);
        return;
    }
    {
        unsigned total = 0;
        for (int i = 0; i < DGL_MAX_TEXTURES; i++) {
            if (c->textures[i].used && &c->textures[i] != t)
                total += (unsigned)c->textures[i].width *
                         (unsigned)c->textures[i].height * 4u;
        }
        if (total + (unsigned)width * (unsigned)height * 4u >
            DGL_MAX_TEXTURE_BYTES) {
            dgl_set_error(c, GL_OUT_OF_MEMORY);
            return;
        }
    }
    u32 *np = (u32 *)delta_alloc((unsigned)(width * height * 4));
    if (!np) { dgl_set_error(c, GL_OUT_OF_MEMORY); return; }
    int bpp = (format == GL_RGBA) ? 4 : (format == GL_RGB ? 3 : 1);
    const u8 *base = (const u8 *)pixels;
    int align = c->unpack_align ? c->unpack_align : 4;
    if (base && format == GL_ALPHA && align <= 1) {
        /* Атлас шрифта: 1 байт alpha на пиксель, выравнивание 1. */
        int total = (int)(width * height);
        for (int i = 0; i < total; i++)
            np[i] = 0xFFFFFF00u | base[i];
    } else if (base && format == GL_LUMINANCE && align <= 1) {
        int total = (int)(width * height);
        for (int i = 0; i < total; i++) {
            u32 v = base[i];
            np[i] = 0xFF000000u | (v << 16) | (v << 8) | v;
        }
    } else {
        for (int y = 0; y < height; y++) {
            const u8 *row = base ? base + (u64)y * (((width * bpp + align - 1) / align) * align) : NULL;
            for (int x = 0; x < width; x++) {
                if (row) {
                    int tmp = bpp;
                    np[y * width + x] = dgl_tex_pixel_rgba(format, row + x * bpp, &tmp);
                } else {
                    np[y * width + x] = 0xFFFFFFFFu;
                }
            }
        }
    }
    if (t->pixels) delta_free(t->pixels);
    t->pixels = np; t->width = width; t->height = height;
    (void)internalformat;
}
void glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                     GLsizei width, GLsizei height, GLenum format,
                     GLenum type, const GLvoid *pixels)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    dgl_tex_t *t = dgl_bound_tex(c);
    if (!t || !t->pixels || !pixels || level != 0 || type != GL_UNSIGNED_BYTE ||
        (format != GL_RGBA && format != GL_RGB && format != GL_ALPHA &&
         format != GL_LUMINANCE)) {
        dgl_set_error(c, GL_INVALID_OPERATION);
        return;
    }
    if (xoffset < 0 || yoffset < 0 || width <= 0 || height <= 0 ||
        xoffset + width > t->width || yoffset + height > t->height) {
        dgl_set_error(c, GL_INVALID_VALUE);
        return;
    }
    int bpp = (format == GL_RGBA) ? 4 : (format == GL_RGB ? 3 : 1);
    int align = c->unpack_align ? c->unpack_align : 4;
    for (int y = 0; y < height; y++) {
        const u8 *row = (const u8 *)pixels +
            (u64)y * (((width * bpp + align - 1) / align) * align);
        for (int x = 0; x < width; x++) {
            u32 pv;
            if (format == GL_ALPHA) {
                pv = 0xFFFFFF00u | row[x];
            } else if (format == GL_LUMINANCE) {
                u32 v = row[x];
                pv = 0xFF000000u | (v << 16) | (v << 8) | v;
            } else {
                int tmp = bpp;
                pv = dgl_tex_pixel_rgba(format, row + x * bpp, &tmp);
            }
            t->pixels[(yoffset + y) * t->width + xoffset + x] = pv;
        }
    }
}
void glTexParameteri(GLenum target, GLenum pname, GLint param)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || target != GL_TEXTURE_2D) return;
    dgl_tex_t *t = dgl_bound_tex(c);
    if (!t) return;
    if (pname == GL_TEXTURE_MAG_FILTER) {
        t->mag = (param == GL_LINEAR) ? GL_LINEAR : GL_NEAREST;
    } else if (pname == GL_TEXTURE_MIN_FILTER) {
        t->min = (param == GL_LINEAR || param == GL_LINEAR_MIPMAP_LINEAR)
                 ? GL_LINEAR : GL_NEAREST;
    } else if (pname == GL_TEXTURE_WRAP_S) t->wrap_s = param;
    else if (pname == GL_TEXTURE_WRAP_T) t->wrap_t = param;
}
void glTexParameterf(GLenum target, GLenum pname, GLfloat param)
{
    glTexParameteri(target, pname, (GLint)param);
}
void glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params)
{
    if (params) glTexParameteri(target, pname, (GLint)params[0]);
}
void glTexEnvi(GLenum target, GLenum pname, GLint param)
{
    DGLContext *c = dgl_current_ctx();
    if (c && target == GL_TEXTURE_ENV && pname == GL_TEXTURE_ENV_MODE)
        c->tex_env_mode = (GLenum)param;
}
void glTexEnvf(GLenum target, GLenum pname, GLfloat param)
{
    glTexEnvi(target, pname, (GLint)param);
}
void glCopyTexImage2D(GLenum target, GLint level, GLint internalformat,
                      GLint x, GLint y, GLsizei width, GLsizei height,
                      GLint border)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !c->drawable || !c->draw || !c->draw->pixels || width <= 0 ||
        height <= 0) return;
    GLubyte *rgba = (GLubyte *)delta_alloc((unsigned)(width * height * 4));
    if (!rgba) return;
    u32 *src = (u32 *)c->draw->pixels;
    u32 stride = c->draw->pitch / 4u;
    for (int row = 0; row < height; row++) {
        int gy = y + row;
        int fy = c->draw->height - 1 - gy;
        GLubyte *orow = rgba + (u64)row * width * 4u;
        if (fy < 0 || fy >= c->draw->height) { memset(orow, 0, (u32)width * 4u); continue; }
        const u32 *srow = src + (u64)fy * stride;
        for (int col = 0; col < width; col++) {
            int gx = x + col;
            u32 v = (gx >= 0 && gx < c->draw->width) ? srow[gx] : 0;
            u32 r, g, b;
            if (c->draw->format == DELTA_FMT_XBGR8888_LE) { r = v & 255; g = (v >> 8) & 255; b = (v >> 16) & 255; }
            else { r = (v >> 16) & 255; g = (v >> 8) & 255; b = v & 255; }
            orow[col * 4] = (GLubyte)r;
            orow[col * 4 + 1] = (GLubyte)g;
            orow[col * 4 + 2] = (GLubyte)b;
            orow[col * 4 + 3] = 255;
        }
    }
    glTexImage2D(target, level, internalformat, width, height, border,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    delta_free(rgba);
}

/* ---------------------------------------------------------------------- */
/* Освещение, материалы, туман                                             */
/* ---------------------------------------------------------------------- */

static void dgl_light_param(DGLContext *c, GLenum light, GLenum pname,
                            float v0, float v1, float v2, float v3, int scalar)
{
    if (light < GL_LIGHT0 || light > GL_LIGHT0 + DGL_MAX_LIGHTS - 1) {
        dgl_set_error(c, GL_INVALID_ENUM); return;
    }
    dgl_light_t *L = &c->lights[light - GL_LIGHT0];
    if (pname == GL_POSITION) {
        if (!scalar) {
            float p[4] = { v0, v1, v2, v3 };
            if (v3 != 0.0f) p[3] = v3; else p[3] = 0.0f;
            float out[4];
            mat_mul_vec4(&c->mv, p, out);
            for (int i = 0; i < 4; i++) L->position[i] = out[i];
        } else {
            L->position[0] = L->position[1] = 0.0f;
            L->position[2] = 1.0f; L->position[3] = 0.0f;
        }
    } else if (pname == GL_AMBIENT || pname == GL_DIFFUSE || pname == GL_SPECULAR) {
        float *dst = pname == GL_AMBIENT ? L->ambient :
                     (pname == GL_DIFFUSE ? L->diffuse : L->specular);
        if (scalar) dst[0] = dst[1] = dst[2] = v0;
        else { dst[0] = v0; dst[1] = v1; dst[2] = v2; }
        dst[3] = scalar ? 1.0f : v3;
    }
}
void glLightfv(GLenum light, GLenum pname, const GLfloat *p)
{
    if (!dgl_current_ctx() || !p) return;
    dgl_light_param(dgl_current_ctx(), light, pname, p[0], p[1], p[2], p[3], 0);
}
void glLightiv(GLenum light, GLenum pname, const GLint *p)
{
    if (!dgl_current_ctx() || !p) return;
    dgl_light_param(dgl_current_ctx(), light, pname, (float)p[0], (float)p[1],
                    (float)p[2], (float)p[3], 0);
}
void glLightf(GLenum light, GLenum pname, GLfloat param)
{
    if (dgl_current_ctx()) dgl_light_param(dgl_current_ctx(), light, pname, param, 0, 0, 1, 1);
}
void glLighti(GLenum light, GLenum pname, GLint param)
{
    glLightf(light, pname, (GLfloat)param);
}
void glLightModelfv(GLenum pname, const GLfloat *p)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !p) return;
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        for (int i = 0; i < 4; i++) c->light_model_ambient[i] = dgl_clamp01(p[i]);
    } else if (pname == GL_LIGHT_MODEL_TWO_SIDE) {
        c->light_model_two_side = p[0] != 0.0f;
    }
}
void glMaterialfv(GLenum face, GLenum pname, const GLfloat *p)
{
    DGLContext *c = dgl_current_ctx();
    (void)face;
    if (!c || !p) return;
    float *dst = NULL;
    if (pname == GL_AMBIENT) dst = c->mat_ambient;
    else if (pname == GL_DIFFUSE) dst = c->mat_diffuse;
    else if (pname == GL_SPECULAR) dst = c->mat_specular;
    else if (pname == GL_EMISSION) dst = c->mat_emission;
    else if (pname == GL_AMBIENT_AND_DIFFUSE) {
        for (int i = 0; i < 4; i++) {
            c->mat_ambient[i] = p[i];
            c->mat_diffuse[i] = p[i];
        }
        return;
    } else if (pname == GL_SHININESS) {
        c->mat_shininess = p[0];
        return;
    }
    if (dst) for (int i = 0; i < 4; i++) dst[i] = dgl_clamp01(p[i]);
}
void glMaterialf(GLenum face, GLenum pname, GLfloat param)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (pname == GL_SHININESS) c->mat_shininess = param;
    else {
        GLfloat p[4] = { param, param, param, 1.0f };
        glMaterialfv(face, pname, p);
    }
}
void glColorMaterial(GLenum face, GLenum mode)
{
    if (dgl_current_ctx()) {
        dgl_current_ctx()->color_material_face = face;
        dgl_current_ctx()->color_material_mode = mode;
    }
}
void glFogf(GLenum pname, GLfloat param)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return;
    if (pname == GL_FOG_MODE) c->fog_mode = (GLenum)param;
    else if (pname == GL_FOG_DENSITY) c->fog_density = param;
    else if (pname == GL_FOG_START) c->fog_start = param;
    else if (pname == GL_FOG_END) c->fog_end = param;
}
void glFogi(GLenum pname, GLint param) { glFogf(pname, (GLfloat)param); }
void glFogfv(GLenum pname, const GLfloat *p)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !p) return;
    if (pname == GL_FOG_COLOR) {
        for (int i = 0; i < 3; i++) c->fog_color[i] = dgl_clamp01(p[i]);
        c->fog_color[3] = 1.0f;
    }
}

/* ---------------------------------------------------------------------- */
/* Display lists                                                          */
/* ---------------------------------------------------------------------- */

void glListBase(GLuint base) { if (dgl_current_ctx()) dgl_current_ctx()->list_base = base; }
GLuint glGenLists(GLsizei range)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || range <= 0) return 0;
    int start = -1;
    for (int i = 0; i + range <= 64; i++) {
        int ok = 1;
        for (int j = 0; j < range; j++)
            if (c->lists[i + j].used) { ok = 0; break; }
        if (ok) { start = i; break; }
    }
    if (start < 0) return 0;
    for (int j = 0; j < range; j++) {
        c->lists[start + j].used = 1;
        c->lists[start + j].count = 0;
        c->lists[start + j].cap = 0;
        c->lists[start + j].cmds = NULL;
    }
    return (GLuint)(start + 1);
}
void glDeleteLists(GLuint list, GLsizei range)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || list == 0 || range <= 0) return;
    for (int i = 0; i < range; i++) {
        unsigned idx = list - 1u + (unsigned)i;
        if (idx >= 64) break;
        if (c->lists[idx].cmds) delta_free(c->lists[idx].cmds);
        memset(&c->lists[idx], 0, sizeof(dgl_dlist_t));
    }
}
GLboolean glIsList(GLuint list)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || list == 0 || list > 64) return GL_FALSE;
    return c->lists[list - 1u].used ? GL_TRUE : GL_FALSE;
}
void glNewList(GLuint list, GLenum mode)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || list == 0 || list > 64) return;
    dgl_dlist_t *dl = &c->lists[list - 1u];
    if (dl->cmds) delta_free(dl->cmds);
    memset(dl, 0, sizeof(*dl));
    dl->used = 1;
    dl->compiling = 1;
    dl->mode = (int)mode;
    c->compiling_list = list;
    c->list_mode = mode;
}
void glEndList(void)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !c->compiling_list) return;
    unsigned idx = c->compiling_list - 1u;
    if (idx < 64) c->lists[idx].compiling = 0;
    c->compiling_list = 0;
    c->list_mode = 0;
}
void glCallList(GLuint list)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || list == 0 || list > 64) return;
    dgl_dlist_t *dl = &c->lists[list - 1u];
    if (!dl->used || dl->compiling) return;
    for (unsigned i = 0; i < dl->count; i++) {
        dgl_dl_cmd_t *cmd = &dl->cmds[i];
        if (cmd->type == 1) glBegin(cmd->mode);
        else if (cmd->type == 2) glEnd();
        else if (cmd->type == 3) {
            glColor4f(cmd->c[0], cmd->c[1], cmd->c[2], cmd->c[3]);
            glTexCoord2f(cmd->t[0], cmd->t[1]);
            glVertex4f(cmd->v[0], cmd->v[1], cmd->v[2], cmd->v[3]);
        }
    }
}
void glCallLists(GLsizei n, GLenum type, const GLvoid *lists)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !lists || n <= 0) return;
    for (int i = 0; i < n; i++) {
        GLuint v = 0;
        if (type == GL_UNSIGNED_BYTE) v = ((const GLubyte *)lists)[i];
        else if (type == GL_BYTE) v = (GLuint)((const GLbyte *)lists)[i];
        else if (type == GL_UNSIGNED_SHORT) v = ((const GLushort *)lists)[i];
        else if (type == GL_SHORT) v = (GLuint)((const GLshort *)lists)[i];
        else if (type == GL_UNSIGNED_INT) v = ((const GLuint *)lists)[i];
        else if (type == GL_INT) v = (GLuint)((const GLint *)lists)[i];
        glCallList(c->list_base + v);
    }
}

/* ---------------------------------------------------------------------- */
/* Ошибки, запросы состояния, glReadPixels                                */
/* ---------------------------------------------------------------------- */

GLenum glGetError(void)
{
    DGLContext *c = dgl_current_ctx();
    if (!c) return GL_NO_ERROR;
    GLenum e = c->error;
    c->error = GL_NO_ERROR;
    return e;
}
const GLubyte *glGetString(GLenum name)
{
    switch (name) {
    case GL_VENDOR: return (const GLubyte *)"DeltaOS";
    case GL_RENDERER: return (const GLubyte *)"DeltaOS Software OpenGL (dgl)";
    case GL_VERSION: return (const GLubyte *)"1.1 DeltaOS-1.0";
    case GL_EXTENSIONS:
        return (const GLubyte *)"GL_DeltaOS_software GL_EXT_bgra GL_EXT_copy_texture";
    default: return (const GLubyte *)"";
    }
}
static void dgl_mat_to_float(const dgl_mat_t *m, GLfloat *out)
{
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            out[c * 4 + r] = m->m[r][c];
}
void glGetFloatv(GLenum pname, GLfloat *p)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !p) return;
    switch (pname) {
    case GL_MODELVIEW_MATRIX: dgl_mat_to_float(&c->mv, p); break;
    case GL_PROJECTION_MATRIX: dgl_mat_to_float(&c->proj, p); break;
    case GL_TEXTURE_MATRIX: dgl_mat_to_float(&c->tex, p); break;
    case GL_CURRENT_COLOR:
        for (int i = 0; i < 4; i++) p[i] = c->cur_color[i]; break;
    case GL_CURRENT_NORMAL:
        for (int i = 0; i < 3; i++) p[i] = c->cur_normal[i]; break;
    case GL_CURRENT_TEXTURE_COORDS:
        p[0] = c->cur_texcoord[0]; p[1] = c->cur_texcoord[1];
        p[2] = 0.0f; p[3] = 1.0f; break;
    case GL_VIEWPORT:
        for (int i = 0; i < 4; i++) p[i] = (GLfloat)c->viewport[i]; break;
    case GL_SCISSOR_BOX:
        for (int i = 0; i < 4; i++) p[i] = (GLfloat)c->scissor[i]; break;
    case GL_DEPTH_RANGE: p[0] = 0.0f; p[1] = 1.0f; break;
    case GL_ALPHA_TEST_REF: p[0] = c->alpha_ref; break;
    case GL_LINE_WIDTH: p[0] = c->line_width; break;
    case GL_POINT_SIZE: p[0] = c->point_size; break;
    default: break;
    }
}
void glGetDoublev(GLenum pname, GLdouble *p)
{
    GLfloat f[16];
    int n = 16;
    if (pname == GL_CURRENT_COLOR || pname == GL_VIEWPORT ||
        pname == GL_SCISSOR_BOX) n = 4;
    else if (pname == GL_CURRENT_NORMAL) n = 3;
    else if (pname == GL_DEPTH_RANGE) n = 2;
    for (int i = 0; i < n; i++) f[i] = 0.0f;
    glGetFloatv(pname, f);
    for (int i = 0; i < n; i++) p[i] = (GLdouble)f[i];
}
void glGetIntegerv(GLenum pname, GLint *p)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !p) return;
    switch (pname) {
    case GL_VIEWPORT:
        for (int i = 0; i < 4; i++) p[i] = c->viewport[i]; break;
    case GL_SCISSOR_BOX:
        for (int i = 0; i < 4; i++) p[i] = c->scissor[i]; break;
    case GL_MATRIX_MODE: p[0] = c->matrix_mode; break;
    case GL_MAX_TEXTURE_SIZE: p[0] = c->max_tex_size; break;
    case GL_MAX_LIGHTS: p[0] = DGL_MAX_LIGHTS; break;
    case GL_MAX_MODELVIEW_STACK_DEPTH: p[0] = DGL_MAT_STACK; break;
    case GL_MAX_PROJECTION_STACK_DEPTH: p[0] = DGL_MAT_STACK; break;
    case GL_MAX_TEXTURE_STACK_DEPTH: p[0] = DGL_MAT_STACK; break;
    case GL_MODELVIEW_STACK_DEPTH: p[0] = c->sp[0]; break;
    case GL_PROJECTION_STACK_DEPTH: p[0] = c->sp[1]; break;
    case GL_TEXTURE_STACK_DEPTH: p[0] = c->sp[2]; break;
    case GL_DEPTH_BITS: p[0] = c->depth_bits; break;
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS:
        p[0] = 8; break;
    case GL_ALPHA_BITS: p[0] = 8; break;
    case GL_COLOR_MASK:
        for (int i = 0; i < 4; i++) p[i] = c->color_mask[i]; break;
    case GL_DEPTH_WRITEMASK: p[0] = c->depth_mask; break;
    case GL_DEPTH_CLEAR_VALUE:
        p[0] = (GLint)(c->clear_depth * 2147483647.0f); break;
    case GL_DEPTH_FUNC: p[0] = (GLint)c->depth_func; break;
    case GL_CULL_FACE_MODE: p[0] = (GLint)c->cull_mode; break;
    case GL_FRONT_FACE: p[0] = (GLint)c->front_face; break;
    case GL_SHADE_MODEL: p[0] = (GLint)c->shade_model; break;
    case GL_BLEND_SRC: p[0] = (GLint)c->blend_src; break;
    case GL_BLEND_DST: p[0] = (GLint)c->blend_dst; break;
    case GL_TEXTURE_BINDING_2D: p[0] = (GLint)c->bound_texture; break;
    case GL_TEXTURE_ENV_MODE: p[0] = (GLint)c->tex_env_mode; break;
    case GL_UNPACK_ALIGNMENT: p[0] = c->unpack_align; break;
    case GL_PACK_ALIGNMENT: p[0] = c->pack_align; break;
    case GL_DEPTH_TEST: p[0] = c->caps[CAP_DEPTH]; break;
    case GL_CULL_FACE: p[0] = c->caps[CAP_CULL]; break;
    case GL_LIGHTING: p[0] = c->caps[CAP_LIGHTING]; break;
    case GL_TEXTURE_2D: p[0] = c->caps[CAP_TEXTURE]; break;
    case GL_BLEND: p[0] = c->caps[CAP_BLEND]; break;
    case GL_SCISSOR_TEST: p[0] = c->caps[CAP_SCISSOR]; break;
    default: p[0] = 0; break;
    }
}
void glGetBooleanv(GLenum pname, GLboolean *p)
{
    GLint tmp[16];
    for (int i = 0; i < 16; i++) tmp[i] = 0;
    glGetIntegerv(pname, tmp);
    int n = (pname == GL_VIEWPORT || pname == GL_SCISSOR_BOX ||
             pname == GL_COLOR_MASK) ? 4 : (pname == GL_MODELVIEW_MATRIX ? 16 : 1);
    for (int i = 0; i < n; i++) p[i] = tmp[i] ? GL_TRUE : GL_FALSE;
}
void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height,
                  GLenum format, GLenum type, GLvoid *pixels)
{
    DGLContext *c = dgl_current_ctx();
    if (!c || !c->drawable || !c->draw || !c->draw->pixels || !pixels ||
        width <= 0 || height <= 0) return;
    if (type != GL_UNSIGNED_BYTE) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    int comps = (format == GL_RGBA) ? 4 : (format == GL_RGB ? 3 : 0);
    if (!comps) { dgl_set_error(c, GL_INVALID_ENUM); return; }
    u32 *src = (u32 *)c->draw->pixels;
    u32 stride = c->draw->pitch / 4u;
    u8 *out = (u8 *)pixels;
    u32 align = (u32)(c->pack_align ? c->pack_align : 4);
    u32 row_bytes = (u32)width * (u32)comps;
    u32 row_stride = (row_bytes + align - 1u) / align * align;
    for (int row = 0; row < height; row++) {
        int gy = y + row;
        int fy = c->draw->height - 1 - gy;
        u8 *orow = out + (u64)row * row_stride;
        if (fy < 0 || fy >= c->draw->height) {
            memset(orow, 0, row_bytes);
            continue;
        }
        u32 *srow = src + (u64)fy * stride;
        for (int col = 0; col < width; col++) {
            int gx = x + col;
            u32 raw = (gx >= 0 && gx < c->draw->width) ? srow[gx] : 0;
            u32 r, g, b;
            if (c->draw->format == DELTA_FMT_XBGR8888_LE) {
                r = raw & 255; g = (raw >> 8) & 255; b = (raw >> 16) & 255;
            } else {
                r = (raw >> 16) & 255; g = (raw >> 8) & 255; b = raw & 255;
            }
            if (comps == 4) {
                orow[col * 4] = (u8)r; orow[col * 4 + 1] = (u8)g;
                orow[col * 4 + 2] = (u8)b; orow[col * 4 + 3] = 255;
            } else {
                orow[col * 3] = (u8)r; orow[col * 3 + 1] = (u8)g;
                orow[col * 3 + 2] = (u8)b;
            }
        }
    }
}
void glCopyPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum type)
{
    DGLContext *c = dgl_current_ctx();
    (void)type;
    if (!c || width <= 0 || height <= 0) return;
    u32 *tmp = (u32 *)delta_alloc((unsigned)(width * height * 4));
    if (!tmp) return;
    glReadPixels(x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    int rx = c->raster_x, ry = c->raster_y;
    GLubyte *rgba = (GLubyte *)tmp;
    for (int row = 0; row < height; row++) {
        for (int col = 0; col < width; col++) {
            const u8 *p = rgba + ((u64)row * width + col) * 4;
            dgl_put_pixel(c, rx + col, ry + row, p[0], p[1], p[2], p[3], 0);
        }
    }
    delta_free(tmp);
}
/* ---------------------------------------------------------------------- */
/* Текстовый слой: DFNT/встроенный шрифт, атлас 12x24 в GL-текстуре        */
/* ---------------------------------------------------------------------- */

#define DGL_ATLAS_COLS 32
#define DGL_ATLAS_ROWS 32
#define DGL_ATLAS_SLOTS (DGL_ATLAS_COLS * DGL_ATLAS_ROWS)
#define DGL_FONT_CP_MAX 0x1F700
#define DGL_FONT_CW 12
#define DGL_FONT_CH 24
#define DGL_ATLAS_W (DGL_ATLAS_COLS * DGL_FONT_CW)
#define DGL_ATLAS_H (DGL_ATLAS_ROWS * DGL_FONT_CH)

#define DGL_TTF_CACHE_MAX 128
/* Один общий буфер под маски глифов: 128 слотов по 48x48. Иначе каждый
 * glyф занимал отдельный блок SYS_MEM_ALLOC и быстро исчерпывал лимит
 * блоков пользовательской кучи (из-за чего пропадали буквы и картинки). */
#define DGL_TTF_GLYPH_W 48
#define DGL_TTF_GLYPH_H 48
#define DGL_TTF_GLYPH_BYTES (DGL_TTF_GLYPH_W * DGL_TTF_GLYPH_H)

typedef struct dgl_ttf_glyph {
    uint32_t cp;
    int w, h, adv, bx, by;
    unsigned char *alpha;
    int pooled;
} dgl_ttf_glyph_t;

struct DGLFont {
    int cw, ch;
    int slots;
    int uploaded;
    int bits_ready;
    uint16_t map[DGL_FONT_CP_MAX];
    uint16_t bits[DGL_ATLAS_SLOTS][DGL_FONT_CH];
    GLuint tex;
    unsigned char *alpha;
    /* TrueType/OpenType путь (аналог orbfont в Redox): шрифт грузится из
     * файла, глиф растеризуется по требованию в 8-битную alpha-маску и
     * кэшируется для повторного вывода. */
    res_font_t *ttf;
    int ttf_px;
    int ttf_ascent;
    int ttf_descent;
    int ttf_cache_slot;
    unsigned char *ttf_pool;
    dgl_ttf_glyph_t ttf_cache[DGL_TTF_CACHE_MAX];
};

static unsigned char g_dgl_ttf_tmp[128u * 128u];

static DGLFont *g_dgl_font;
static u32 g_dgl_palette[256];
static int g_dgl_palette_ready;
static unsigned g_dgl_text_drawn;

static void dgl_palette_init(void)
{
    static const u8 base[16][3] = {
        {0x00,0x00,0x00},{0x00,0x00,0xAA},{0x00,0xAA,0x00},{0x00,0xAA,0xAA},
        {0xAA,0x00,0x00},{0xAA,0x00,0xAA},{0xAA,0x55,0x00},{0xAA,0xAA,0xAA},
        {0x55,0x55,0x55},{0x55,0x55,0xFF},{0x55,0xFF,0x55},{0x55,0xFF,0xFF},
        {0xFF,0x55,0x55},{0xFF,0x55,0xFF},{0xFF,0xFF,0x55},{0xFF,0xFF,0xFF}
    };
    static const u8 cube[6] = { 0x00, 0x5F, 0x87, 0xAF, 0xD7, 0xFF };
    unsigned i;
    if (g_dgl_palette_ready) return;
    for (i = 0; i < 16; i++)
        g_dgl_palette[i] = ((u32)base[i][0] << 16) | ((u32)base[i][1] << 8) | base[i][2];
    for (i = 16; i < 232; i++) {
        unsigned v = i - 16;
        unsigned r = cube[(v / 36) % 6], g = cube[(v / 6) % 6], b = cube[v % 6];
        g_dgl_palette[i] = (r << 16) | (g << 8) | b;
    }
    for (i = 232; i < 256; i++) {
        unsigned v = 8 + (i - 232) * 10;
        g_dgl_palette[i] = (v << 16) | (v << 8) | v;
    }
    g_dgl_palette_ready = 1;
}
void dglFontPalette(uint32_t index, uint32_t rgb)
{
    dgl_palette_init();
    g_dgl_palette[index & 255u] = rgb & 0xFFFFFFu;
}
uint32_t dglFontPaletteGet(uint32_t index)
{
    dgl_palette_init();
    return g_dgl_palette[index & 255u];
}

static int dgl_font_add(DGLFont *f, uint32_t cp, const unsigned char *bmp)
{
    int slot, sx, sy, x, y;
    if (!f || !bmp || cp >= DGL_FONT_CP_MAX) return 0;
    if (f->map[cp] != 0xFFFF) return 1;
    if (f->slots >= DGL_ATLAS_SLOTS) return 0;
    slot = f->slots++;
    f->map[cp] = (uint16_t)slot;
    sx = (slot % DGL_ATLAS_COLS) * DGL_FONT_CW;
    sy = (slot / DGL_ATLAS_COLS) * DGL_FONT_CH;
    for (y = 0; y < DGL_FONT_CH; y++)
        for (x = 0; x < DGL_FONT_CW; x++)
            f->alpha[(sy + y) * DGL_ATLAS_W + sx + x] = bmp[y * DGL_FONT_CW + x];
    return 1;
}

static uint32_t dgl_utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t cp;
    if (!p || !*p) return 0;
    if (p[0] < 0x80u) { cp = p[0]; *pp += 1; return cp; }
    if ((p[0] & 0xE0u) == 0xC0u && p[1]) {
        cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        *pp += 2; return cp;
    }
    if ((p[0] & 0xF0u) == 0xE0u && p[1] && p[2]) {
        cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
             ((uint32_t)(p[1] & 0x3Fu) << 6) | (uint32_t)(p[2] & 0x3Fu);
        *pp += 3; return cp;
    }
    if ((p[0] & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) {
        cp = ((uint32_t)(p[0] & 0x07u) << 18) |
             ((uint32_t)(p[1] & 0x3Fu) << 12) |
             ((uint32_t)(p[2] & 0x3Fu) << 6) | (uint32_t)(p[3] & 0x3Fu);
        *pp += 4; return cp;
    }
    *pp += 1; return '?';
}

/* Найти/растеризовать глиф TrueType в кэше. Аналог orbfont::Font::render
 * в Redox: шрифт читается из файла, каждый глиф превращается в 8-битную
 * alpha-маску и затем смешивается с буфером поверхности. */
static dgl_ttf_glyph_t *dgl_ttf_glyph(DGLFont *font, uint32_t cp)
{
    int i, w = 0, h = 0, adv = 0, bx = 0, by = 0;
    dgl_ttf_glyph_t *e;
    if (!font || !font->ttf || cp == 0u) return NULL;
    /* Кэш ищем по cp, включая пустые глифы (пробел): раньше условие
     * e->alpha не давало закэшировать пробел, каждый пробел занимал новый
     * слот и вытеснял настоящие буквы, из-за чего текст пропадал. */
    for (i = 0; i < DGL_TTF_CACHE_MAX; i++) {
        e = &font->ttf_cache[i];
        if (e->cp == cp)
            return e;
    }
    if (!res_font_glyph(font->ttf, cp, font->ttf_px,
                        g_dgl_ttf_tmp, &w, &h, &adv, &bx, &by))
        return NULL;
    {
        int slot = font->ttf_cache_slot % DGL_TTF_CACHE_MAX;
        e = &font->ttf_cache[slot];
        if (e->alpha && !e->pooled)
            delta_free(e->alpha);
        e->alpha = NULL;
        e->pooled = 0;
        e->cp = 0u;
        e->w = 0; e->h = 0; e->adv = 0; e->bx = 0; e->by = 0;
        if (w > 0 && h > 0 && w <= 128 && h <= 128) {
            unsigned n = (unsigned)w * (unsigned)h;
            unsigned char *dst = NULL;
            int pooled = 0;
            if (w <= DGL_TTF_GLYPH_W && h <= DGL_TTF_GLYPH_H && font->ttf_pool) {
                dst = font->ttf_pool +
                      (unsigned)slot * DGL_TTF_GLYPH_BYTES;
                pooled = 1;
            }
            if (!dst) {
                dst = (unsigned char *)delta_alloc(n);
                if (!dst)
                    return NULL;
            }
            memcpy(dst, g_dgl_ttf_tmp, n);
            e->alpha = dst;
            e->pooled = pooled;
        }
        e->cp = cp;
        e->w = w; e->h = h; e->adv = adv; e->bx = bx; e->by = by;
        font->ttf_cache_slot = (slot + 1) % DGL_TTF_CACHE_MAX;
    }
    return e;
}

DGLFont *dglFontLoadTrueType(DGLFont *font, const char *path, int pixel_size)
{
    res_font_t *f;
    int i;
    if (!path || !path[0]) return font;
    if (!font) {
        font = (DGLFont *)delta_alloc((unsigned)sizeof(DGLFont));
        if (!font) return NULL;
        memset(font, 0, sizeof(*font));
        font->cw = DGL_FONT_CW;
        font->ch = DGL_FONT_CH;
        for (i = 0; i < DGL_FONT_CP_MAX; i++) font->map[i] = 0xFFFF;
    }
    f = res_font_load(path);
    if (!f) return font;
    if (font->ttf) res_font_free(font->ttf);
    for (i = 0; i < DGL_TTF_CACHE_MAX; i++) {
        if (font->ttf_cache[i].alpha && !font->ttf_cache[i].pooled)
            delta_free(font->ttf_cache[i].alpha);
        font->ttf_cache[i].alpha = NULL;
        font->ttf_cache[i].pooled = 0;
        font->ttf_cache[i].cp = 0;
    }
    if (font->ttf_pool) {
        delta_free(font->ttf_pool);
        font->ttf_pool = NULL;
    }
    font->ttf = f;
    font->ttf_px = (pixel_size >= 6 && pixel_size <= 64) ? pixel_size : 16;
    font->ttf_ascent = res_font_ascent(f, font->ttf_px);
    font->ttf_descent = res_font_descent(f, font->ttf_px);
    if (font->ttf_ascent < 1) font->ttf_ascent = font->ttf_px;
    if (font->ttf_descent < 0) font->ttf_descent = -font->ttf_descent;
    font->ttf_cache_slot = 0;
    /* Пул масок глифов выделяем сразу при загрузке шрифта, до загрузки
     * картинок/иконок приложением: иначе один большой блок мог не найтись
     * в куче позже, и каждый глиф занимал отдельный блок. */
    if (!font->ttf_pool)
        font->ttf_pool = (unsigned char *)delta_alloc(
            (unsigned)(DGL_TTF_CACHE_MAX * DGL_TTF_GLYPH_BYTES));
    if (!g_dgl_font) g_dgl_font = font;
    return font;
}

int dglFontIsTrueType(const DGLFont *font)
{
    return font && font->ttf != NULL;
}

DGLFont *dglFontLoadBuiltin(DGLFont *font)
{
    int i;
    dgl_palette_init();
    if (!font) {
        font = (DGLFont *)delta_alloc((unsigned)sizeof(DGLFont));
        if (!font) return NULL;
    }
    memset(font, 0, sizeof(*font));
    font->cw = DGL_FONT_CW;
    font->ch = DGL_FONT_CH;
    for (i = 0; i < DGL_FONT_CP_MAX; i++) font->map[i] = 0xFFFF;
    font->alpha = (unsigned char *)delta_alloc(DGL_ATLAS_W * DGL_ATLAS_H);
    if (!font->alpha) { delta_free(font); return NULL; }
    memset(font->alpha, 0, DGL_ATLAS_W * DGL_ATLAS_H);
    for (i = 0; i < FBFONT_COUNT; i++)
        dgl_font_add(font, (uint32_t)(FBFONT_FIRST + i),
                     &fbfont_glyphs[i][0][0]);
    if (!g_dgl_font) g_dgl_font = font;
    return font;
}

DGLFont *dglFontLoadFile(DGLFont *font, const char *path)
{
    unsigned size = 0, got = 0;
    int is_dir = 0;
    unsigned char *buf;
    unsigned count, stride, i;
    if (!path) return font;
    if (!fs_stat(path, &size, &is_dir) || is_dir || size < 4) return font;
    {
        unsigned char hdr[4];
        unsigned hg = 0;
        if (fs_file_read(path, hdr, 4u, &hg) && hg == 4u) {
            int ttf = (hdr[0] == 0x00 && hdr[1] == 0x01 &&
                       hdr[2] == 0x00 && hdr[3] == 0x00) ||
                      (hdr[0] == 'O' && hdr[1] == 'T' && hdr[2] == 'T' &&
                       hdr[3] == 'O') ||
                      (hdr[0] == 't' && hdr[1] == 'r' && hdr[2] == 'u' &&
                       hdr[3] == 'e') ||
                      (hdr[0] == 't' && hdr[1] == 't' && hdr[2] == 'c' &&
                       hdr[3] == 'f');
            if (ttf) {
                int px = (font && font->ttf_px) ? font->ttf_px : 16;
                return dglFontLoadTrueType(font, path, px);
            }
        }
    }
    if (!font || size < 16 || size > 131072u) return font;
    if (!font->alpha) {
        font->alpha = (unsigned char *)delta_alloc(DGL_ATLAS_W * DGL_ATLAS_H);
        if (!font->alpha) return font;
        memset(font->alpha, 0, DGL_ATLAS_W * DGL_ATLAS_H);
    }
    buf = (unsigned char *)delta_alloc(size);
    if (!buf) return font;
    if (!fs_file_read(path, buf, size, &got) || got != size ||
        buf[0] != 'D' || buf[1] != 'F' || buf[2] != 'N' || buf[3] != 'T' ||
        buf[4] != 1 || buf[5] != DGL_FONT_CW || buf[6] != DGL_FONT_CH ||
        buf[7] != 8) {
        delta_free(buf);
        return font;
    }
    count = (unsigned)buf[8] | ((unsigned)buf[9] << 8) |
            ((unsigned)buf[10] << 16) | ((unsigned)buf[11] << 24);
    stride = 4u + DGL_FONT_CW * DGL_FONT_CH;
    if (count == 0 || count > 768u || 16u + (uint64_t)count * stride != size) {
        delta_free(buf);
        return font;
    }
    for (i = 0; i < count; i++) {
        const unsigned char *e = buf + 16u + i * stride;
        uint32_t cp = (uint32_t)e[0] | ((uint32_t)e[1] << 8) |
                      ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
        dgl_font_add(font, cp, e + 4);
    }
    delta_free(buf);
    return font;
}

void dglFontFree(DGLFont *font)
{
    int i;
    if (!font) return;
    if (font->tex) glDeleteTextures(1, &font->tex);
    if (font->alpha) delta_free(font->alpha);
    if (font->ttf) res_font_free(font->ttf);
    for (i = 0; i < DGL_TTF_CACHE_MAX; i++) {
        if (font->ttf_cache[i].alpha && !font->ttf_cache[i].pooled)
            delta_free(font->ttf_cache[i].alpha);
    }
    if (font->ttf_pool) delta_free(font->ttf_pool);
    if (g_dgl_font == font) g_dgl_font = NULL;
    delta_free(font);
}
int dglFontHas(DGLFont *font, uint32_t cp)
{
    if (!font) return 0;
    if (font->ttf) return res_font_has_glyph(font->ttf, cp);
    return cp < DGL_FONT_CP_MAX && font->map[cp] != 0xFFFF;
}
int dglFontCellW(const DGLFont *font) { return font ? font->cw : DGL_FONT_CW; }
int dglFontCellH(const DGLFont *font) { return font ? font->ch : DGL_FONT_CH; }

static void dgl_font_upload(DGLFont *font)
{
    if (!font || font->uploaded || !font->alpha) return;
    if (!font->bits_ready) {
        int slot, gy, gx;
        for (slot = 0; slot < DGL_ATLAS_SLOTS; slot++) {
            int sx = (slot % DGL_ATLAS_COLS) * font->cw;
            int sy = (slot / DGL_ATLAS_COLS) * font->ch;
            for (gy = 0; gy < font->ch; gy++) {
                const u8 *row = font->alpha +
                                (sy + gy) * DGL_ATLAS_W + sx;
                uint16_t bits = 0;
                for (gx = 0; gx < font->cw && gx < 16; gx++)
                    if (row[gx]) bits |= (uint16_t)(1u << gx);
                font->bits[slot][gy] = bits;
            }
        }
        font->bits_ready = 1;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (!tex) return;
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, DGL_ATLAS_W, DGL_ATLAS_H, 0,
                 GL_ALPHA, GL_UNSIGNED_BYTE, font->alpha);
    glBindTexture(GL_TEXTURE_2D, 0);
    font->tex = tex;
    font->uploaded = 1;
}
void dglBindFont(DGLFont *font) { dgl_font_upload(font); }
void dglSetFont(DGLFont *font) { g_dgl_font = font; if (font) dgl_font_upload(font); }
DGLFont *dglGetFont(void) { return g_dgl_font; }
unsigned dglDrawTextCount(void) { return g_dgl_text_drawn; }

static uint32_t dgl_cell_rgb(const dgl_cell_t *c, int fg)
{
    if (fg) {
        uint32_t v = c->fg;
        return c->fg_idx ? dglFontPaletteGet(v) : (v & 0xFFFFFFu);
    } else {
        uint32_t v = c->bg;
        return c->bg_idx ? dglFontPaletteGet(v) : (v & 0xFFFFFFu);
    }
}
static void dgl_color_rgb(uint32_t rgb, float a)
{
    glColor4f((float)((rgb >> 16) & 255u) / 255.0f,
              (float)((rgb >> 8) & 255u) / 255.0f,
              (float)(rgb & 255u) / 255.0f, a);
}

void dglDrawCellsGL(DGLFont *font, int x, int y, int cols, int rows,
                    const dgl_cell_t *cells)
{
    int r, c;
    if (!font) font = g_dgl_font;
    if (!font || !cells || cols <= 0 || rows <= 0) return;
    dgl_font_upload(font);
    if (!font->tex) return;
    int cw = font->cw, ch = font->ch;

    /* Быстрый путь для 2D/TUI: прямая alpha-растеризация глифов из
     * атласа в текущий framebuffer контекста. Это тот же рендер OpenGL-
     * библиотеки, но без накладных расходов на квад/треугольник для
     * каждой буквы. */
    {
        DGLContext *fc = dgl_current_ctx();
        if (fc && fc->drawable && fc->draw && fc->draw->pixels && font->alpha &&
            !fc->caps[CAP_DEPTH] &&
            fc->color_mask[0] && fc->color_mask[1] && fc->color_mask[2]) {
            float m00 = fc->mv.m[0][0], m11 = fc->mv.m[1][1];
            float m01 = fc->mv.m[0][1], m10 = fc->mv.m[1][0];
            if (m00 > 0.999f && m00 < 1.001f && m11 > 0.999f && m11 < 1.001f &&
                m01 > -0.001f && m01 < 0.001f && m10 > -0.001f && m10 < 0.001f) {
                dgl_surface_t *ds = fc->draw;
                u32 *fb = (u32 *)ds->pixels;
                u32 stride = ds->pitch / 4u;
                unsigned fmt = ds->format;
                int cx0 = 0, cy0 = 0, cx1 = ds->width, cy1 = ds->height;
                float tx = fc->mv.m[0][3], ty = fc->mv.m[1][3];
                if (fc->caps[CAP_SCISSOR]) {
                    int sx = fc->scissor[0], sy = fc->scissor[1];
                    int sw = fc->scissor[2], sh = fc->scissor[3];
                    int top, bot;
                    if (sx > cx0) cx0 = sx;
                    if (sx + sw < cx1) cx1 = sx + sw;
                    top = ds->height - (sy + sh);
                    bot = ds->height - sy;
                    if (top > cy0) cy0 = top;
                    if (bot < cy1) cy1 = bot;
                }
                for (r = 0; r < rows; r++) {
                    uint32_t last_fg = 0xFFFFFFFFu;
                    uint32_t sr = 255u, sg = 255u, sb = 255u;
                    for (c = 0; c < cols; c++) {
                        const dgl_cell_t *cell = &cells[r * cols + c];
                        uint32_t cp = cell->ch;
                        int slot, gsx, gsy, gx, gy;
                        float fx, fy;
                        int px0, py0;
                        uint32_t fg_rgb;
                        if (cp == 0 || cp == ' ' || cp == 0xFFFFu) continue;
                        if (cp >= DGL_FONT_CP_MAX || font->map[cp] == 0xFFFF)
                            cp = '?';
                        if (font->map[cp] == 0xFFFF) continue;
                        slot = font->map[cp];
                        gsx = (slot % DGL_ATLAS_COLS) * cw;
                        gsy = (slot / DGL_ATLAS_COLS) * ch;
                        fx = (float)(x + c * cw) + tx;
                        fy = (float)(y + r * ch) + ty;
                        px0 = (int)fx;
                        if ((float)px0 > fx) px0--;
                        py0 = (int)fy;
                        if ((float)py0 > fy) py0--;
                        if (px0 + cw <= cx0 || px0 >= cx1 ||
                            py0 + ch <= cy0 || py0 >= cy1) continue;
                        fg_rgb = dgl_cell_rgb(cell, 1);
                        if (fg_rgb != last_fg) {
                            sr = (fg_rgb >> 16) & 255u;
                            sg = (fg_rgb >> 8) & 255u;
                            sb = fg_rgb & 255u;
                            last_fg = fg_rgb;
                        }
                        {
                            const uint16_t *gbits = font->bits[slot];
                            for (gy = 0; gy < ch; gy++) {
                                int dy = py0 + gy;
                                uint16_t bits = gbits[gy];
                                const u8 *arow;
                                if (!bits || dy < cy0 || dy >= cy1) continue;
                                arow = font->alpha +
                                       (gsy + gy) * DGL_ATLAS_W + gsx;
                                while (bits) {
                                    int gx = __builtin_ctz((unsigned)bits);
                                    int dx;
                                    u32 a, old, dr, dg, db, ia, nr, ng, nb;
                                    bits &= (uint16_t)(bits - 1u);
                                    dx = px0 + gx;
                                    if (dx < cx0 || dx >= cx1) continue;
                                    a = arow[gx];
                                    old = fb[(u64)dy * stride + (u32)dx];
                                    if (fmt == DELTA_FMT_XBGR8888_LE) {
                                        dr = old & 255u;
                                        dg = (old >> 8) & 255u;
                                        db = (old >> 16) & 255u;
                                    } else {
                                        dr = (old >> 16) & 255u;
                                        dg = (old >> 8) & 255u;
                                        db = old & 255u;
                                    }
                                    if (a >= 255u) {
                                        nr = sr; ng = sg; nb = sb;
                                    } else {
                                        ia = 255u - a;
                                        nr = dgl_div255(sr * a + dr * ia);
                                        ng = dgl_div255(sg * a + dg * ia);
                                        nb = dgl_div255(sb * a + db * ia);
                                    }
                                    fb[(u64)dy * stride + (u32)dx] =
                                        dgl_pack_fmt(nr, ng, nb, fmt);
                                }
                            }
                        }
                        g_dgl_text_drawn++;
                    }
                }
                return;
            }
        }
    }

    /* Фон рисует вызывающий код (быстрый путь по строкам); здесь только глифы. */
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_TEXTURE_2D);

    /* Глифы: атлас GL_ALPHA * цвет текста. */
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, font->tex);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glBegin(GL_QUADS);
    for (r = 0; r < rows; r++) {
        for (c = 0; c < cols; c++) {
            const dgl_cell_t *cell = &cells[r * cols + c];
            uint32_t cp = cell->ch;
            if (cp == 0 || cp == ' ' || cp == 0xFFFFu) continue;
            if (cp >= DGL_FONT_CP_MAX || font->map[cp] == 0xFFFF) cp = '?';
            if (font->map[cp] == 0xFFFF) continue;
            {
                int slot = font->map[cp];
                int sc = slot % DGL_ATLAS_COLS, sr = slot / DGL_ATLAS_COLS;
                float u0 = (float)(sc * cw) / (float)DGL_ATLAS_W;
                float v0 = (float)(sr * ch) / (float)DGL_ATLAS_H;
                float u1 = (float)((sc + 1) * cw) / (float)DGL_ATLAS_W;
                float v1 = (float)((sr + 1) * ch) / (float)DGL_ATLAS_H;
                float x0 = (float)(x + c * cw), y0 = (float)(y + r * ch);
                dgl_color_rgb(dgl_cell_rgb(cell, 1), 1.0f);
                glTexCoord2f(u0, v0); glVertex2f(x0, y0);
                glTexCoord2f(u1, v0); glVertex2f(x0 + cw, y0);
                glTexCoord2f(u1, v1); glVertex2f(x0 + cw, y0 + ch);
                glTexCoord2f(u0, v1); glVertex2f(x0, y0 + ch);
                g_dgl_text_drawn++;
            }
        }
    }
    glEnd();
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
}


static void dgl_draw_ttf_string(DGLFont *font, int x, int y,
                                const char *text, uint32_t fg)
{
    DGLContext *fc = dgl_current_ctx();
    dgl_surface_t *ds;
    u32 *fb;
    u32 stride, fmt;
    int pen, top, baseline, cx0 = 0, cy0 = 0, cx1, cy1;
    u32 sr, sg, sb;
    const char *p = text;
    if (!font || !font->ttf || !text || !fc || !fc->drawable ||
        !fc->draw || !fc->draw->pixels)
        return;
    ds = fc->draw;
    fb = (u32 *)ds->pixels;
    stride = ds->pitch / 4u;
    fmt = ds->format;
    cx1 = (int)ds->width;
    cy1 = (int)ds->height;
    if (fc->caps[CAP_SCISSOR]) {
        int sx = fc->scissor[0], sy = fc->scissor[1];
        int sw = fc->scissor[2], sh = fc->scissor[3];
        int top_s, bot_s;
        if (sx > cx0) cx0 = sx;
        if (sx + sw < cx1) cx1 = sx + sw;
        top_s = (int)ds->height - (sy + sh);
        bot_s = (int)ds->height - sy;
        if (top_s > cy0) cy0 = top_s;
        if (bot_s < cy1) cy1 = bot_s;
    }
    pen = x + (int)fc->mv.m[0][3];
    top = y + (int)fc->mv.m[1][3];
    baseline = top + font->ttf_ascent;
    sr = (fg >> 16) & 255u;
    sg = (fg >> 8) & 255u;
    sb = fg & 255u;
    while (*p) {
        uint32_t cp = dgl_utf8_next(&p);
        dgl_ttf_glyph_t *g;
        int gy;
        if (cp == '\n') {
            pen = x + (int)fc->mv.m[0][3];
            baseline += font->ttf_ascent + font->ttf_descent;
            continue;
        }
        g = dgl_ttf_glyph(font, cp);
        if (!g) {
            pen += font->ttf_px / 2;
            continue;
        }
        if (g->alpha && g->w > 0 && g->h > 0) {
            int gx0 = pen + g->bx;
            int gy0 = top + g->by;
            for (gy = 0; gy < g->h; gy++) {
                int dy = gy0 + gy;
                int gx;
                if (dy < cy0 || dy >= cy1) continue;
                for (gx = 0; gx < g->w; gx++) {
                    int dx = gx0 + gx;
                    u32 a, old, dr, dg, db, ia, nr, ng, nb;
                    if (dx < cx0 || dx >= cx1) continue;
                    a = g->alpha[(unsigned)gy * (unsigned)g->w + (unsigned)gx];
                    if (!a) continue;
                    old = fb[(u64)dy * stride + (u32)dx];
                    if (fmt == DELTA_FMT_XBGR8888_LE) {
                        dr = old & 255u;
                        dg = (old >> 8) & 255u;
                        db = (old >> 16) & 255u;
                    } else {
                        dr = (old >> 16) & 255u;
                        dg = (old >> 8) & 255u;
                        db = old & 255u;
                    }
                    if (a >= 255u) {
                        nr = sr; ng = sg; nb = sb;
                    } else {
                        ia = 255u - a;
                        nr = dgl_div255(sr * a + dr * ia);
                        ng = dgl_div255(sg * a + dg * ia);
                        nb = dgl_div255(sb * a + db * ia);
                    }
                    fb[(u64)dy * stride + (u32)dx] = dgl_pack_fmt(nr, ng, nb, fmt);
                }
            }
        }
        pen += g->adv > 0 ? g->adv : font->ttf_px / 2;
        g_dgl_text_drawn++;
    }
}

int dglTextWidth(DGLFont *font, const char *text, int *out_height)
{
    int w = 0;
    const char *p;
    if (!font) font = g_dgl_font;
    if (out_height) *out_height = 0;
    if (!font || !text) return 0;
    if (font->ttf) {
        int h = font->ttf_ascent + font->ttf_descent;
        if (h < 1) h = font->ttf_px;
        p = text;
        while (*p) {
            uint32_t cp = dgl_utf8_next(&p);
            if (cp == '\n') continue;
            {
                dgl_ttf_glyph_t *g = dgl_ttf_glyph(font, cp);
                if (g && g->adv > 0) w += g->adv;
                else w += font->ttf_px / 2;
            }
        }
        if (out_height) *out_height = h;
        return w;
    }
    p = text;
    while (*p) {
        dgl_utf8_next(&p);
        w += font->cw;
    }
    if (out_height) *out_height = font->ch;
    return w;
}

void dglDrawStringGL(DGLFont *font, int x, int y, const char *text, uint32_t fg)
{
    if (!font) font = g_dgl_font;
    if (!font || !text) return;
    if (font->ttf) {
        dgl_draw_ttf_string(font, x, y, text, fg);
        return;
    }
    dglDrawTextGL(font, x, y, text, fg, 0);
}

void dglDrawTextGL(DGLFont *font, int x, int y, const char *text,
                   uint32_t fg, uint32_t bg)
{
    dgl_cell_t cells[96];
    int n = 0;
    const char *p;
    if (!font) font = g_dgl_font;
    if (!text) return;
    if (font && font->ttf) {
        dgl_draw_ttf_string(font, x, y, text, fg);
        return;
    }
    p = text;
    while (*p && n < 96) {
        uint32_t cp = dgl_utf8_next(&p);
        cells[n].ch = cp;
        cells[n].fg = fg;
        cells[n].bg = bg;
        cells[n].fg_idx = 0;
        cells[n].bg_idx = 0;
        n++;
    }
    dglDrawCellsGL(font, x, y, n, 1, cells);
}

