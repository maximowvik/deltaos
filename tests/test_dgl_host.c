/* Host-тест оптимизаций DGL (9.3.1-9.3.4): математика/MVP, растеризатор,
 * 2D-градиенты, текстуры. Компилируется с system/meteorit/src/dgl.c. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "GL/gl.h"
#include "GL/dgl.h"

static int live_allocs;
void *delta_alloc(unsigned size)
{
    void *p = malloc(size);
    if (p) live_allocs++;
    return p;
}
void delta_free(void *p)
{
    if (!p) return;
    live_allocs--;
    free(p);
}
uint32_t delta_uptime_ms(void) { static uint32_t t; return ++t; }
void delta_sleep(unsigned milliseconds) { (void)milliseconds; }
static const char *host_path(const char *path)
{
    if (path && path[0] == '/' && path[1] == 's' && path[2] == 'y' &&
        path[3] == 's' && path[4] == 't' && path[5] == 'e' && path[6] == 'm' &&
        path[7] == '/')
        return path + 1; /* /system/resources/... -> system/resources/... */
    return path;
}
int fs_stat(const char *path, unsigned *size, int *is_dir)
{
    FILE *f = fopen(host_path(path), "rb");
    long n;
    if (!f) { if (size) *size = 0; if (is_dir) *is_dir = 0; return 0; }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    if (n < 0) return 0;
    if (size) *size = (unsigned)n;
    if (is_dir) *is_dir = 0;
    return 1;
}
int fs_file_read(const char *path, void *buffer, unsigned capacity,
                 unsigned *out_len)
{
    FILE *f = fopen(host_path(path), "rb");
    size_t n;
    if (!f) { if (out_len) *out_len = 0; return 0; }
    n = fread(buffer, 1, capacity, f);
    fclose(f);
    if (out_len) *out_len = (unsigned)n;
    return 1;
}

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) { fails++; printf("FAIL: %s\n", what); }
}

int main(void)
{
    DGLContext *c = dglCreateContext(64, 64, 16, 0);
    check(c != NULL, "create context");
    if (!c) return 1;
    dglMakeCurrent(c);
    dgl_surface_t s;
    check(dglGetSurface(c, &s) == 0 && s.pixels && s.width == 64, "surface");

    /* 2D: SSE2 clear + fixed-point gradient без делений в цикле. */
    dgl2dClear(c, 0xFF102030u);
    check(((uint32_t *)s.pixels)[0] == 0x00102030u, "2d clear");
    dgl2dGradientRect(c, 0, 0, 64, 64, 0xFFFF0000u, 0xFF0000FFu, 1);
    {
        uint32_t *p = (uint32_t *)s.pixels;
        check((p[0] & 0xFFFFFFu) == 0xFF0000u, "vertical gradient top");
        check((p[63 * 64] & 0xFFFFFFu) == 0x0000FFu, "vertical gradient bottom");
    }
    dgl2dGradientRect(c, 0, 0, 64, 64, 0xFFFF0000u, 0xFF0000FFu, 0);
    {
        uint32_t *p = (uint32_t *)s.pixels;
        check((p[0] & 0xFFFFFFu) == 0xFF0000u, "horizontal gradient left");
        check((p[63] & 0xFFFFFFu) == 0x0000FFu, "horizontal gradient right");
    }

    /* GL: MVP cache + SSE2 mat_mul_vec4 + early-z + triangle raster. */
    dgl2dClear(c, 0xFF000000u);
    glViewport(0, 0, 64, 64);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 64, 0, 64, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(16.0f, 16.0f, 0.0f);
    glColor4f(1.0f, 0.0f, 0.0f, 1.0f);
    glBegin(GL_TRIANGLES);
    glVertex2f(0.0f, 0.0f);
    glVertex2f(32.0f, 0.0f);
    glVertex2f(0.0f, 32.0f);
    glEnd();
    {
        dgl_surface_t out;
        dglGetSurface(c, &out);
        uint32_t *p = (uint32_t *)out.pixels;
        unsigned row = 63u - 20u;
        check((p[row * 64 + 20] & 0xFFFFFFu) == 0xFF0000u,
              "translated triangle red");
        dgl_stats_t st;
        dglGetStats(c, &st);
        check(st.triangles >= 1u, "triangle counter");
    }

    /* Текстуры: ALPHA upload, bounds check glTexSubImage2D. */
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    unsigned char alpha[16];
    memset(alpha, 0x80, sizeof(alpha));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 4, 4, 0, GL_ALPHA,
                 GL_UNSIGNED_BYTE, alpha);
    check(glGetError() == GL_NO_ERROR, "tex image alpha");
    unsigned char sub[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    glTexSubImage2D(GL_TEXTURE_2D, 0, 3, 3, 2, 2, GL_ALPHA,
                    GL_UNSIGNED_BYTE, sub);
    check(glGetError() == GL_INVALID_VALUE, "tex subimage bounds rejected");
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 1, 2, 2, GL_ALPHA,
                    GL_UNSIGNED_BYTE, sub);
    check(glGetError() == GL_NO_ERROR, "tex subimage in bounds accepted");
    {
        dgl_stats_t st;
        dglGetStats(c, &st);
        check(st.texture_bytes >= 4u * 4u * 4u, "texture memory accounting");
        check(st.depth_bytes == 0u, "depth freed while depth test disabled");
        glEnable(GL_DEPTH_TEST);
        dglGetStats(c, &st);
        check(st.depth_bytes > 0u, "depth allocated on enable");
        glDisable(GL_DEPTH_TEST);
        dglGetStats(c, &st);
        check(st.depth_bytes == 0u, "depth freed on disable");
    }

    /* glReadPixels / glCopyTexImage2D без двойной временной копии. */
    unsigned char px[4 * 4 * 4];
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, px);
    check(glGetError() == GL_NO_ERROR, "read pixels");
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, 4, 4, 0);
    check(glGetError() == GL_NO_ERROR, "copy tex image");

    /* Redox/orbfont-подобный TrueType путь: загрузка TTF из файла,
     * кэш глифов и вывод alpha-смешиванием в поверхность. */
    {
        DGLFont *tf = dglFontLoadTrueType(0,
            "/system/resources/fonts/OpenSans-Regular.ttf", 16);
        check(tf != NULL, "load TrueType font");
        if (tf) {
            int tw = 0, th = 0;
            dgl2dClear(c, 0xFF000000u);
            tw = dglTextWidth(tf, "Test", &th);
            check(tw > 0 && th > 0, "TrueType text metrics");
            dglDrawStringGL(tf, 2, 2, "Test", 0xFFFFFFu);
            {
                dgl_surface_t out;
                uint32_t *px;
                int changed = 0, i;
                dglGetSurface(c, &out);
                px = (uint32_t *)out.pixels;
                for (i = 0; i < 64 * 64; i++) {
                    if ((px[i] & 0xFFFFFFu) != 0u) { changed = 1; break; }
                }
                check(changed, "TrueType glyph pixels");
            }
            dglFontFree(tf);
        }
    }
    dglDestroyContext(c);
    /* 9.6.5: повторное создание/уничтожение контекстов, depth и текстур
     * не должно оставлять выделений (live_allocs == 0). */
    for (int i = 0; i < 16; i++) {
        DGLContext *lc = dglCreateContext(32, 16, 16, 0);
        check(lc != NULL, "leak-loop context");
        if (!lc) break;
        dglMakeCurrent(lc);
        GLuint lt = 0;
        glGenTextures(1, &lt);
        glBindTexture(GL_TEXTURE_2D, lt);
        unsigned char tex[16];
        memset(tex, 0x55, sizeof(tex));
        glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 4, 4, 0, GL_ALPHA,
                     GL_UNSIGNED_BYTE, tex);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_DEPTH_TEST);
        dglDestroyContext(lc);
    }
    check(live_allocs == 0, "no leaked allocations after destroy");
    if (fails) {
        printf("DGL HOST TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("DGL HOST TEST: PASS\n");
    return 0;
}
