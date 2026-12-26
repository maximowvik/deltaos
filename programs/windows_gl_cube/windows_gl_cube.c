/* glcube — демонстрация OpenGL 1.1 DeltaOS: 2D-фон + вращающийся
 * освещённый и текстурированный куб. Интерактивный режим рисует в DRM-
 * framebuffer через page flip; вращение продолжается до нажатия Esc.
 * Мышь отображается поверх 3D-сцены. */

#include "libdelta.h"
#include "GL/gl.h"
#include "GL/glu.h"
#include "meteorit_gl.h"
#include "meteorit/meteorit.h"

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
        if (args[i] == '=') i++;
        while (args[i] == ' ' || args[i] == '\t') i++;
        while (args[i] >= '0' && args[i] <= '9') {
            v = v * 10u + (unsigned)(args[i] - '0');
            i++;
        }
        return v;
    }
    return 0;
}

/* --size=WxH: окно фиксированного размера (для замеров 256×192 и т.п.). */
static void parse_size_arg(const char *args, const char *key,
                           unsigned *w_out, unsigned *h_out)
{
    unsigned i, j;
    for (i = 0; args && args[i]; i++) {
        for (j = 0; key[j] && args[i + j] == key[j]; j++) ;
        if (key[j]) continue;
        i += j;
        if (args[i] == '=') i++;
        while (args[i] == ' ' || args[i] == '\t') i++;
        {
            unsigned w = 0, h = 0;
            while (args[i] >= '0' && args[i] <= '9') {
                w = w * 10u + (unsigned)(args[i] - '0');
                i++;
            }
            if (w && (args[i] == 'x' || args[i] == 'X')) {
                i++;
                while (args[i] >= '0' && args[i] <= '9') {
                    h = h * 10u + (unsigned)(args[i] - '0');
                    i++;
                }
            }
            if (w && h) {
                *w_out = w;
                *h_out = h;
            }
        }
        return;
    }
}

static int arg_has(const char *args, const char *needle)
{
    unsigned i, j;
    for (i = 0; args && args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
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

/* 9.3.5: DGL-контекст создаётся на поверхности окна; при swapchain-present
 * SDK переключает back-буфер, поэтому перед кадром переподключаем контекст
 * к актуальному пиксельному буферу окна. */
static void glcube_sync_surface(MeteoritWindow *win,
                                meteorit_gl_context_t *gl,
                                dgl_surface_t *ds)
{
    MeteoritSurface *s;
    if (!win || !gl || !ds)
        return;
    s = meteorit_window_surface(win);
    if (!s || !s->pixels)
        return;
    if (ds->pixels == s->pixels && ds->width == s->width &&
        ds->height == s->height && ds->pitch == s->pitch &&
        ds->format == s->format)
        return;
    ds->pixels = s->pixels;
    ds->width = s->width;
    ds->height = s->height;
    ds->pitch = s->pitch;
    ds->format = s->format;
    (void)meteorit_gl_attach_surface(gl, ds);
    meteorit_gl_make_current(gl);
}

/* L0.5: клиент коммитит только damage — область реально изменившихся
 * пикселей (куб + стёртый хвост прошлого кадра). Фон детерминирован,
 * поэтому сравнение с прошлым кадром даёт точный bounding box. */
static uint32_t *g_prev_px;
static unsigned g_prev_cap;
static int g_prev_valid;

static void glcube_damage_reset(void)
{
    g_prev_valid = 0;
}

/* 1 — rect заполнен, 0 — изменений нет, -1 — нет буфера (present без damage). */
static int glcube_damage_rect(MeteoritSurface *s, MeteoritRect *out)
{
    unsigned w, h, y, x, n;
    int minx, miny, maxx, maxy;

    if (!s || !s->pixels || s->width <= 0 || s->height <= 0 || !out)
        return -1;
    w = (unsigned)s->width;
    h = (unsigned)s->height;
    n = w * h;
    if (!g_prev_px || g_prev_cap < n) {
        if (g_prev_px)
            delta_free(g_prev_px);
        g_prev_px = (uint32_t *)delta_alloc(n * 4u);
        g_prev_cap = g_prev_px ? n : 0u;
        g_prev_valid = 0;
        if (!g_prev_px)
            return -1;
    }
    if (!g_prev_valid) {
        for (y = 0; y < h; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)s->pixels +
                                         y * (unsigned)s->pitch);
            for (x = 0; x < w; x++)
                g_prev_px[y * w + x] = row[x];
        }
        g_prev_valid = 1;
        out->x = 0;
        out->y = 0;
        out->width = w;
        out->height = h;
        return 1;
    }
    minx = (int)w;
    miny = (int)h;
    maxx = -1;
    maxy = -1;
    for (y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)s->pixels +
                                     y * (unsigned)s->pitch);
        uint32_t *prev = g_prev_px + y * w;
        for (x = 0; x < w; x++) {
            if (row[x] != prev[x]) {
                prev[x] = row[x];
                if ((int)x < minx) minx = (int)x;
                if ((int)x > maxx) maxx = (int)x;
                if ((int)y < miny) miny = (int)y;
                if ((int)y > maxy) maxy = (int)y;
            }
        }
    }
    if (maxx < minx || maxy < miny)
        return 0;
    out->x = minx;
    out->y = miny;
    out->width = (unsigned)(maxx - minx + 1);
    out->height = (unsigned)(maxy - miny + 1);
    return 1;
}

/* 1 — кадр отправлен, 0 — изменений нет (ничего не отправляли), -1 — ошибка. */
static int glcube_present_damage(MeteoritWindow *win, unsigned frame)
{
    MeteoritSurface *s = meteorit_window_surface(win);
    MeteoritRect r;
    int rc = glcube_damage_rect(s, &r);
    if (rc == 0)
        return 0; /* кадр не изменился — не будим композитор */
    if (rc > 0)
        return meteorit_gl_present_damage(win, frame, &r, 1u) == 0 ? 1 : -1;
    return meteorit_gl_present(win, frame) == 0 ? 1 : -1;
}

static void glcube_present_and_wait(MeteoritWindow *win, unsigned frame)
{
    MeteoritEvent ev;
    if (glcube_present_damage(win, frame) == 1)
        (void)meteorit_window_wait_frame(win, 2000u, &ev);
}

int delta_main(unsigned drive)
{
    char args[128];
    unsigned frames, win_w = 0, win_h = 0;
    int fullscreen, virgl_scanout;
    MeteoritDisplay *dpy = 0;
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritWindow *win = 0;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    meteorit_gl_context_t gl;
    int OW, OH;
    (void)drive;
    args[0] = 0;
    delta_prog_args(args, sizeof(args));
    frames = parse_uint_arg(args, "--frames");
    if (frames > 240) frames = 240;
    parse_size_arg(args, "--size", &win_w, &win_h);
    fullscreen = arg_has(args, "--fullscreen");
    virgl_scanout = arg_has(args, "--virgl-scanout");
    if (virgl_scanout)
        gsay("GLCUBE: virgl-scanout enabled\n");

    if (meteorit_init(&dpy) != 0 || !dpy ||
        meteorit_get_display_info(dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        gsay("GLCUBE: FAIL no Meteorit display\n");
        if (dpy) meteorit_shutdown(dpy);
        return 1;
    }
    for (unsigned i = 0; i < sizeof(wd); i++) ((unsigned char *)&wd)[i] = 0;
    if (fullscreen) {
        wd.width = di.width;
        wd.height = di.height;
        wd.x = 0;
        wd.y = 0;
        wd.flags = METEORIT_WINDOW_FULLSCREEN;
    } else {
        unsigned ww = win_w ? win_w : (di.width > 640u ? 640u : di.width);
        unsigned hh = win_h ? win_h : (di.height > 480u ? 480u : di.height);
        if (ww > di.width) ww = di.width;
        if (hh > di.height) hh = di.height;
        wd.width = ww;
        wd.height = hh;
        wd.x = (int)((di.width - ww) / 2u);
        wd.y = (int)((di.height - hh) / 2u);
        wd.flags = METEORIT_WINDOW_DECORATED;
    }
    {
        static const char title[] = "windows_gl_cube";
        unsigned ti;
        for (ti = 0u; title[ti] && ti + 1u < sizeof(wd.title); ti++)
            wd.title[ti] = title[ti];
        wd.title[ti] = '\0';
    }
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
    OW = ws->width;
    OH = ws->height;
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    {
        meteorit_gl_config_t glcfg;
        meteorit_gl_config_default(&glcfg);
        glcfg.backend = virgl_scanout ? METEORIT_GL_BACKEND_VIRGL
                                      : METEORIT_GL_BACKEND_DGL;
        glcfg.allow_virgl = virgl_scanout ? 1 : 0;
        if (meteorit_gl_create(&gl, &ds, &glcfg) != 0) {
            gsay("GLCUBE: FAIL window context\n");
            meteorit_window_destroy(win);
            meteorit_shutdown(dpy);
            return 1;
        }
        meteorit_gl_make_current(&gl);
        if (gl.active_backend == METEORIT_GL_BACKEND_VIRGL)
            gsay("GLCUBE: backend=virgl\n");
        else
            gsay("GLCUBE: backend=dgl\n");
    }
    DGLContext *ctx = meteorit_gl_native(&gl);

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
        MeteoritEvent ev;
        int inflight = 0;
        for (unsigned f = 0; f < frames; f++) {
            glcube_sync_surface(win, &gl, &ds);
            cube_scene(ctx, OW, OH,
                       (float)f * 360.0f / (float)(frames ? frames : 1));
            glFinish();
            if (glcube_present_damage(win, f + 1u) == 1) {
                inflight++;
                /* 9.6.3: frame pacing — не более 2 кадров в полёте:
                 * пока сервер собирает предыдущий, рендерим следующий. */
                if (inflight > 1 &&
                    meteorit_window_wait_frame(win, 2000u, &ev) == 0)
                    inflight--;
            }
        }
        while (inflight > 0) {
            if (meteorit_window_wait_frame(win, 2000u, &ev) != 0)
                break;
            inflight--;
        }
        elapsed = delta_uptime_ms() - t0;
        if (!elapsed) elapsed = 1;
        total_frames = frames;
    } else {
        float angle = 0.0f;
        uint32_t last_t = delta_uptime_ms();
        unsigned frame_no = 0;
        gsay("GLCUBE: frame=");
        guint((unsigned)ws->width);
        gsay("x");
        guint((unsigned)ws->height);
        gsay(" mode=interactive (ESC to exit)\n");
        for (;;) {
            int key = 0;
            uint32_t frame_start = delta_uptime_ms();
            MeteoritEvent ev;
            while (meteorit_window_poll_event(win, &ev)) {
                if (ev.type == METEORIT_EVENT_KEY && ev.pressed) {
                    if (ev.key == 1)
                        key = 27;
                } else if (ev.type == METEORIT_EVENT_CLOSE) {
                    key = 27;
                } else if (ev.type == METEORIT_EVENT_TEXT &&
                           ev.codepoint == 27u) {
                    key = 27;
                } else if (ev.type == METEORIT_EVENT_CONFIGURE &&
                           ev.width > 0u && ev.height > 0u) {
                    if (meteorit_window_set_rect(win, ev.x, ev.y,
                                                 ev.width, ev.height) == 0) {
                        ws = meteorit_window_surface(win);
                        if (ws && ws->pixels) {
                            OW = ws->width;
                            OH = ws->height;
                            glcube_damage_reset();
                            glcube_sync_surface(win, &gl, &ds);
                        }
                    }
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
            glcube_sync_surface(win, &gl, &ds);
            cube_scene(ctx, OW, OH, angle);
            glFinish();
            frame_no++;
            glcube_present_and_wait(win, frame_no);
            total_frames++;
            /* L0.5: программная анимация ограничена 30 FPS. */
            {
                uint32_t spent = delta_uptime_ms() - frame_start;
                if (spent < 33u)
                    delta_sleep(33u - spent);
            }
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
    meteorit_gl_destroy(&gl);
    return 0;
}
