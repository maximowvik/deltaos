/* glcube — демонстрация OpenGL 1.1 DeltaOS: 2D-фон + вращающийся
 * освещённый и текстурированный куб. Интерактивный режим рисует в DRM-
 * framebuffer через page flip; вращение продолжается до нажатия Esc.
 * Мышь отображается поверх 3D-сцены. */

#include "libdelta.h"
#include "GL/gl.h"
#include "GL/glu.h"
#include "GL/dgl.h"
#include "meteorit/meteorit.h"
#include "glcursor.h"

static void gsay(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}
static void guint(unsigned v)
{
    char b[16];
    int n = 0;
    if (!v) { gsay("0"); return; }
    while (v && n < 15) { b[n++] = (char)('0' + v % 10u); v /= 10u; }
    while (n > 0) { char c[2] = { b[--n], 0 }; gsay(c); }
}
static void gkv(const char *k, unsigned v, const char *suf)
{
    gsay(k); guint(v); gsay(suf);
}
static unsigned parse_uint_arg(const char *args, const char *key)
{
    unsigned i, j;
    for (i = 0; args && args[i]; i++) {
        for (j = 0; key[j] && args[i + j] == key[j]; j++) ;
        if (key[j])
            continue;
        unsigned v = 0;
        i += j;
        while (args[i] >= '0' && args[i] <= '9') {
            v = v * 10u + (unsigned)(args[i] - '0');
            i++;
        }
        return v;
    }
    return 0;
}

static void draw_background(DGLContext *ctx, int w, int h)
{
    dgl2dClear(ctx, 0xFF0A1028u);
    dgl2dFillRect(ctx, 0, 0, w, 96, 0xFF172A5Cu);
    dgl2dFillRect(ctx, 0, h - 48, w, 48, 0xFF122044u);
    for (int i = 0; i < 8; i++)
        dgl2dFillRect(ctx, 32 + i * 124, 110, 88, 4, 0xFF2A6FC9u);
}

static void make_texture(GLuint tex)
{
    unsigned char *p = (unsigned char *)delta_alloc(16 * 16 * 3);
    if (!p) return;
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            unsigned char r = ((x ^ y) & 8) ? 245 : 40;
            unsigned char g = ((x & 4) ? 180 : 80);
            unsigned char b = ((y & 4) ? 220 : 90);
            p[(y * 16 + x) * 3] = r;
            p[(y * 16 + x) * 3 + 1] = g;
            p[(y * 16 + x) * 3 + 2] = b;
        }
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 16, 16, 0, GL_RGB,
                 GL_UNSIGNED_BYTE, p);
    delta_free(p);
}

static void draw_face(float ax, float ay, float az, float col)
{
    float ux = (ay != 0.0f) ? 1.0f : 0.0f;
    float uy = (ay == 0.0f && az != 0.0f) ? 1.0f : 0.0f;
    float uz = (az == 0.0f && ax != 0.0f) ? 1.0f : 0.0f;
    if (ax != 0.0f) { ux = 0.0f; uy = 1.0f; uz = 0.0f; }
    if (ay != 0.0f) { ux = 1.0f; uy = 0.0f; uz = 0.0f; }
    if (az != 0.0f) { ux = 1.0f; uy = 0.0f; uz = 0.0f; }
    float vx = ay * uz - az * uy;
    float vy = az * ux - ax * uz;
    float vz = ax * uy - ay * ux;
    glColor3f(col, 0.9f, 0.75f);
    glNormal3f(ax, ay, az);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(ax - ux - vx, ay - uy - vy, az - uz - vz);
    glTexCoord2f(1, 0); glVertex3f(ax + ux - vx, ay + uy - vy, az + uz - vz);
    glTexCoord2f(1, 1); glVertex3f(ax + ux + vx, ay + uy + vy, az + uz + vz);
    glTexCoord2f(0, 1); glVertex3f(ax - ux + vx, ay - uy + vy, az - uz + vz);
    glEnd();
}

static void draw_cube(float angle)
{
    glPushMatrix();
    glTranslatef(0.0f, 0.0f, -4.2f);
    glRotatef(angle, 0.0f, 1.0f, 0.0f);
    glRotatef(angle * 0.55f, 1.0f, 0.0f, 0.0f);
    draw_face(0, 0, 1, 1.0f);
    draw_face(0, 0, -1, 0.9f);
    draw_face(1, 0, 0, 0.95f);
    draw_face(-1, 0, 0, 0.85f);
    draw_face(0, 1, 0, 1.0f);
    draw_face(0, -1, 0, 0.8f);
    glPopMatrix();
}

static void cube_scene(DGLContext *ctx, int w, int h, float angle)
{
    draw_background(ctx, w, h);
    glClear(GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(52.0, (double)w / (double)h, 0.5, 50.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(0, 0, 0, 0, 0, -1, 0, 1, 0);
    draw_cube(angle);
}

static void blit_scale(uint32_t *dst, unsigned dw, unsigned dh, unsigned pitch,
                       unsigned format, const uint32_t *src, int sw, int sh)
{
    uint32_t dstride = pitch / 4u;
    int sx = (int)dw / sw;
    int sy = (int)dh / sh;

    if (sx < 1) sx = 1;
    if (sy < 1) sy = 1;
    if ((unsigned)(sw * sx) == dw && (unsigned)(sh * sy) == dh) {
        for (int y = 0; y < sh; y++) {
            const uint32_t *srow = src + (uint64_t)y * (unsigned)sw;
            for (int yy = 0; yy < sy; yy++) {
                uint32_t *drow = dst + (uint64_t)(y * sy + yy) * dstride;
                if (sx == 4) {
                    uint64_t *drow64 = (uint64_t *)drow;
                    for (int x = 0; x < sw; x++) {
                        uint32_t v = srow[x];
                        if (format == 1u)
                            v = ((v & 255u) << 16) | (v & 0xFF00u) |
                                ((v >> 16) & 255u);
                        uint64_t pair = ((uint64_t)v << 32) | v;
                        drow64[x * 2] = pair;
                        drow64[x * 2 + 1] = pair;
                    }
                } else {
                    for (int x = 0; x < sw; x++) {
                        uint32_t v = srow[x];
                        if (format == 1u)
                            v = ((v & 255u) << 16) | (v & 0xFF00u) |
                                ((v >> 16) & 255u);
                        for (int k = 0; k < sx && x * sx + k < (int)dw; k++)
                            drow[x * sx + k] = v;
                    }
                }
            }
        }
        return;
    }
    for (unsigned y = 0; y < dh; y++) {
        unsigned syy = y / (unsigned)sy;
        if (syy >= (unsigned)sh) syy = (unsigned)sh - 1;
        const uint32_t *srow = src + (uint64_t)syy * (unsigned)sw;
        uint32_t *drow = dst + (uint64_t)y * dstride;
        for (unsigned x = 0; x < dw; x++) {
            unsigned sxx = x / (unsigned)sx;
            if (sxx >= (unsigned)sw) sxx = (unsigned)sw - 1;
            uint32_t v = srow[sxx];
            if (format == 1u)
                v = ((v & 255u) << 16) | (v & 0xFF00u) |
                    ((v >> 16) & 255u);
            drow[x] = v;
        }
    }
}

int delta_main(unsigned drive)
{
    char args[64];
    unsigned frames;
    MeteoritDisplay *dpy = 0;
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritWindow *win = 0;
    MeteoritSurface *ws;
    const int OW = 256, OH = 192;
    (void)drive;
    args[0] = 0;
    delta_prog_args(args, sizeof(args));
    frames = parse_uint_arg(args, "--frames=");
    if (frames > 240) frames = 240;

    if (meteorit_init(&dpy) != 0 || !dpy ||
        meteorit_get_display_info(dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        gsay("GLCUBE: FAIL no Meteorit display\n");
        if (dpy) meteorit_shutdown(dpy);
        return 1;
    }
    for (unsigned i = 0; i < sizeof(wd); i++) ((unsigned char *)&wd)[i] = 0;
    wd.width = 0;
    wd.height = 0;
    wd.flags = METEORIT_WINDOW_FULLSCREEN;
    wd.title[0] = 'g'; wd.title[1] = 'l'; wd.title[2] = 'c';
    wd.title[3] = 'u'; wd.title[4] = 'b'; wd.title[5] = 'e';
    wd.title[6] = '\0';
    if (meteorit_window_create(dpy, &wd, &win) != 0 || !win) {
        gsay("GLCUBE: FAIL window create\n");
        meteorit_shutdown(dpy);
        return 1;
    }
    ws = meteorit_window_surface(win);
    if (!ws || !ws->pixels || ws->width <= 0 || ws->height <= 0) {
        gsay("GLCUBE: FAIL window surface\n");
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    DGLContext *ctx = dglCreateContext(OW, OH, 24, 0);
    if (!ctx) {
        gsay("GLCUBE: FAIL offscreen context\n");
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    dglMakeCurrent(ctx);

    GLuint tex = 0;
    glGenTextures(1, &tex);
    make_texture(tex);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    glCullFace(GL_BACK);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    {
        GLfloat amb[4] = { 0.25f, 0.25f, 0.30f, 1.0f };
        GLfloat dif[4] = { 1.0f, 0.95f, 0.85f, 1.0f };
        GLfloat spec[4] = { 0.8f, 0.8f, 0.8f, 1.0f };
        GLfloat pos[4] = { 2.0f, 3.0f, 4.0f, 0.0f };
        GLfloat matspec[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
        glLightfv(GL_LIGHT0, GL_SPECULAR, spec);
        glLightfv(GL_LIGHT0, GL_POSITION, pos);
        glMaterialfv(GL_FRONT, GL_SPECULAR, matspec);
        glMaterialf(GL_FRONT, GL_SHININESS, 32.0f);
    }

    unsigned t0 = delta_uptime_ms();
    unsigned elapsed = 0;
    unsigned total_frames = 0;
    dglResetStats(ctx);

    if (frames > 0) {
        for (unsigned f = 0; f < frames; f++)
            cube_scene(ctx, OW, OH,
                       (float)f * 360.0f / (float)(frames ? frames : 1));
        glFinish();
        elapsed = delta_uptime_ms() - t0;
        if (!elapsed) elapsed = 1;
        total_frames = frames;
        blit_scale((uint32_t *)ws->pixels, (unsigned)ws->width,
                   (unsigned)ws->height, ws->pitch, ws->format,
                   (const uint32_t *)dglGetFrontBuffer(ctx), OW, OH);
        (void)meteorit_window_present(win, 0);
    } else {
        float angle = 0.0f;
        uint32_t last_t = delta_uptime_ms();
        uint32_t mx = (uint32_t)ws->width / 2u;
        uint32_t my = (uint32_t)ws->height / 3u;
        int have_mouse = 0;
        gsay("GLCUBE: frame=");
        guint((unsigned)ws->width);
        gsay("x");
        guint((unsigned)ws->height);
        gsay(" mode=interactive (ESC to exit)\n");
        (void)meteorit_window_present(win, 0);
        for (;;) {
            int key = 0;
            MeteoritEvent ev;
            while (meteorit_poll_event(&ev)) {
                if (ev.type == METEORIT_EVENT_KEY)
                    key = ev.key;
                else if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                         ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                    if (ev.x >= 0) mx = (uint32_t)ev.x;
                    if (ev.y >= 0) my = (uint32_t)ev.y;
                    have_mouse = 1;
                }
            }
            if (key == 27)
                break;
            uint32_t now = delta_uptime_ms();
            if (now != last_t) {
                uint32_t dt = now - last_t;
                if (dt > 100u) dt = 16u;
                angle += (float)dt * 0.045f;
                if (angle >= 360.0f) angle -= 360.0f;
                last_t = now;
            }
            cube_scene(ctx, OW, OH, angle);
            glFinish();
            blit_scale((uint32_t *)ws->pixels, (unsigned)ws->width,
                       (unsigned)ws->height, ws->pitch, ws->format,
                       (const uint32_t *)dglGetFrontBuffer(ctx), OW, OH);
            if (have_mouse)
                glcursor_draw_pixels(ws->pixels, ws->width, ws->height,
                                     ws->pitch, ws->format, (int)mx, (int)my);
            (void)meteorit_window_present(win, total_frames);
            total_frames++;
            delta_yield();
        }
        glFinish();
        elapsed = delta_uptime_ms() - t0;
        if (!elapsed) elapsed = 1;
    }

    dgl_stats_t st;
    dglGetStats(ctx, &st);
    unsigned fps_x10 = total_frames * 10000u / elapsed;
    gkv("GLCUBE: frame=", (unsigned)ws->width, "x");
    guint((unsigned)ws->height);
    gkv(" frames=", total_frames, "");
    gkv(" triangles=", st.triangles, "");
    gkv(" fps_x10=", fps_x10, "\n");

    meteorit_window_destroy(win);
    meteorit_shutdown(dpy);
    dglDestroyContext(ctx);
    dglMakeCurrent(NULL);
    return 0;
}
