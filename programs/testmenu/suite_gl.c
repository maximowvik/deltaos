/* gltest — проверка программного OpenGL 1.1 (система /system/src/meteorit). */

#include "libdelta.h"
#include "GL/gl.h"
#include "GL/glu.h"
#include "GL/dgl.h"
#include "meteorit/meteorit.h"
#include "meteorit/mgl.h"

static int fails;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}
static void say_u(unsigned v)
{
    char b[16];
    int n = 0;
    if (!v) { say("0"); return; }
    while (v && n < 15) { b[n++] = (char)('0' + v % 10u); v /= 10u; }
    while (n > 0) { char c[2] = { b[--n], 0 }; say(c); }
}
static void say_kv(const char *k, unsigned v, const char *suffix)
{
    say(k); say_u(v); say(suffix);
}
static int check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: "); say(what); say("\n");
    }
    return ok;
}
static int near(int a, int b, int tol)
{
    return a >= b - tol && a <= b + tol;
}

static void read_rgba(int x, int y, unsigned char *out)
{
    glFinish();
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
}
static int is_color(const unsigned char *px, int r, int g, int b, int tol)
{
    return near(px[0], r, tol) && near(px[1], g, tol) && near(px[2], b, tol);
}

static void begin_2d(int w, int h)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, w, h);
    glShadeModel(GL_SMOOTH);
    glColor4f(1, 1, 1, 1);
}

static void quad2d(float x0, float y0, float x1, float y1, float z)
{
    glBegin(GL_QUADS);
    glVertex3f(x0, y0, z);
    glVertex3f(x1, y0, z);
    glVertex3f(x1, y1, z);
    glVertex3f(x0, y1, z);
    glEnd();
}

static void test_clear_and_triangle(DGLContext *ctx)
{
    unsigned char px[4];
    begin_2d(256, 192);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    read_rgba(10, 10, px);
    check(px[0] == 255 && px[1] == 0 && px[2] == 0 && px[3] == 255,
          "clear color red");

    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(0, 1, 0, 1);
    glBegin(GL_TRIANGLES);
    glVertex2f(32, 32);
    glVertex2f(224, 32);
    glVertex2f(128, 160);
    glEnd();
    read_rgba(128, 80, px);
    check(px[0] < 10 && px[1] > 240 && px[2] < 10, "triangle interior green");
    read_rgba(10, 180, px);
    check(px[0] < 10 && px[1] < 10 && px[2] < 10, "triangle outside black");

    /* Градиентная заливка через smooth shading. */
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_TRIANGLES);
    glColor3f(1, 0, 0);
    glVertex2f(0, 0);
    glColor3f(0, 0, 1);
    glVertex2f(256, 0);
    glColor3f(0, 1, 0);
    glVertex2f(128, 192);
    glEnd();
    read_rgba(128, 80, px);
    check(px[1] > 50 && px[0] < 230 && px[2] < 230, "smooth color interpolation");
    glColor4f(1, 1, 1, 1);
    (void)ctx;
}

static void test_depth_and_cull(DGLContext *ctx)
{
    unsigned char px[4];
    begin_2d(128, 128);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-1, 1, -1, 1, -1, 1);
    glColor4f(1, 0, 0, 1);
    quad2d(-0.8f, -0.8f, 0.8f, 0.8f, -0.5f);
    glColor4f(0, 1, 0, 1);
    quad2d(-0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
    glColor4f(0, 0, 1, 1);
    quad2d(-0.2f, -0.2f, 0.2f, 0.2f, -0.9f);
    read_rgba(64, 64, px);
    check(px[1] > 230 && px[0] < 20, "z-buffer: near green wins over later far blue");
    glDisable(GL_DEPTH_TEST);

    begin_2d(64, 64);
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    glCullFace(GL_BACK);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(1, 0, 0, 1);
    glBegin(GL_TRIANGLES); /* CCW — лицевая */
    glVertex2f(4, 4); glVertex2f(60, 4); glVertex2f(32, 60);
    glEnd();
    read_rgba(32, 20, px);
    check(px[0] > 230 && px[1] < 20, "cull: CCW front visible");
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(0, 0, 1, 1);
    glBegin(GL_TRIANGLES); /* CW — оборотная, должна отсечься */
    glVertex2f(4, 4); glVertex2f(32, 60); glVertex2f(60, 4);
    glEnd();
    read_rgba(32, 20, px);
    check(px[0] < 20 && px[2] < 20, "cull: CW back face removed");
    glDisable(GL_CULL_FACE);
    (void)ctx;
}

static void test_scissor_and_blend(DGLContext *ctx)
{
    unsigned char px[4];
    begin_2d(128, 128);
    glEnable(GL_SCISSOR_TEST);
    glScissor(20, 20, 40, 30);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    read_rgba(30, 30, px);
    check(px[0] > 240 && px[1] < 10, "scissor: inside cleared");
    read_rgba(80, 80, px);
    check(px[0] < 10 && px[1] < 10, "scissor: outside untouched");

    begin_2d(128, 128);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(1, 0, 0, 0.5f);
    quad2d(0, 0, 128, 128, 0);
    read_rgba(64, 64, px);
    check(near(px[0], 127, 3) && px[1] < 5 && near(px[2], 128, 3),
          "alpha blend red 0.5 over blue");
    glDisable(GL_BLEND);
    glColor4f(1, 1, 1, 1);
    (void)ctx;
}

static void test_texture_and_lighting(DGLContext *ctx)
{
    unsigned char px[4];
    GLuint tex = 0;
    static const unsigned char img[2 * 2 * 4] = {
        255, 0, 0, 255,  0, 255, 0, 255,
        0, 0, 255, 255,  255, 255, 255, 255
    };
    glGenTextures(1, &tex);
    check(tex != 0 && glIsTexture(tex), "texture generation");
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, img);

    begin_2d(128, 128);
    glEnable(GL_TEXTURE_2D);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(0, 0);
    glTexCoord2f(1, 0); glVertex2f(128, 0);
    glTexCoord2f(1, 1); glVertex2f(128, 128);
    glTexCoord2f(0, 1); glVertex2f(0, 128);
    glEnd();
    read_rgba(32, 32, px);
    check(px[0] > 230 && px[1] < 20 && px[2] < 20, "texture bottom-left red");
    read_rgba(96, 96, px);
    check(px[0] > 230 && px[1] > 230 && px[2] > 230, "texture top-right white");
    read_rgba(96, 32, px);
    check(px[1] > 230 && px[0] < 20, "texture bottom-right green");
    glDisable(GL_TEXTURE_2D);

    begin_2d(128, 128);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    {
        GLfloat amb[4] = { 0.1f, 0.1f, 0.1f, 1.0f };
        GLfloat dif[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        GLfloat pos[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
        GLfloat mat[4] = { 1.0f, 0.05f, 0.05f, 1.0f };
        glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
        glLightfv(GL_LIGHT0, GL_POSITION, pos);
        glMaterialfv(GL_FRONT, GL_DIFFUSE, mat);
        glMaterialfv(GL_FRONT, GL_AMBIENT, mat);
    }
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(1, 0.05f, 0.05f, 1);
    glNormal3f(0, 0, 1);
    glBegin(GL_QUADS);
    glNormal3f(0, 0, 1);
    glVertex3f(16, 16, 0);
    glVertex3f(112, 16, 0);
    glVertex3f(112, 112, 0);
    glVertex3f(16, 112, 0);
    glEnd();
    read_rgba(64, 64, px);
    check(px[0] > 180 && px[1] < 80, "directional light on material");
    glDisable(GL_LIGHTING);
    glDisable(GL_COLOR_MATERIAL);
    glDeleteTextures(1, &tex);
    (void)ctx;
}

static void test_arrays_lists_glu(DGLContext *ctx)
{
    unsigned char px[4];
    static const GLfloat verts[] = {
        0, 0, 0,  128, 0, 0,  128, 128, 0,  0, 128, 0
    };
    static const GLubyte cols[] = {
        255, 0, 0, 255,  0, 255, 0, 255,
        0, 0, 255, 255,  255, 255, 0, 255
    };
    static const GLubyte idx[] = { 0, 1, 2, 0, 2, 3 };
    begin_2d(128, 128);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, verts);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, cols);
    glColor4f(1, 1, 1, 1);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, idx);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    read_rgba(64, 64, px);
    check(px[0] > 40 || px[1] > 40 || px[2] > 40, "vertex arrays drawElements");

    GLuint list = glGenLists(1);
    check(list != 0, "display list allocation");
    glNewList(list, GL_COMPILE);
    glColor4f(0, 1, 0, 1);
    quad2d(0, 0, 128, 128, 0);
    glEndList();
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(1, 1, 1, 1);
    glCallList(list);
    read_rgba(64, 64, px);
    check(px[1] > 230 && px[0] < 20, "display list replay");
    glDeleteLists(list, 1);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(60.0, 1.0, 0.1, 100.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(0, 0, 5, 0, 0, 0, 0, 1, 0);
    GLdouble proj[16], model[16], wx, wy, wz, ux, uy, uz;
    glGetDoublev(GL_PROJECTION_MATRIX, proj);
    glGetDoublev(GL_MODELVIEW_MATRIX, model);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    check(gluProject(0, 0, 0, model, proj, vp, &wx, &wy, &wz) &&
          near((int)wx, 64, 2) && near((int)wy, 64, 2),
          "gluProject center");
    check(gluUnProject(wx, wy, wz, model, proj, vp, &ux, &uy, &uz) &&
          ux > -0.1 && ux < 0.1 && uy > -0.1 && uy < 0.1 &&
          uz > -0.1 && uz < 0.1, "gluUnProject roundtrip");
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    (void)ctx;
}

static void test_2d_api(DGLContext *ctx)
{
    unsigned char px[4];
    dgl2dClear(ctx, 0xFF000000u);
    dgl2dFillRect(ctx, 10, 10, 40, 20, 0xFF00FF00u);
    glReadPixels(20, 191 - 15, 1, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE, px);
    check(px[1] > 230 && px[0] < 20, "2D fill rect");
    dgl2dFillRect(ctx, 10, 10, 1, 1, 0xFFFF0000u);
    glReadPixels(10, 191 - 10, 1, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE, px);
    check(px[0] > 230 && px[1] < 20, "2D 1px fill rect");
    dgl2dGradientRect(ctx, 0, 0, 64, 64, 0xFFFF0000u, 0xFF0000FFu, 1);
    glReadPixels(32, 191 - 32, 1, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE, px);
    check(px[0] > 80 && px[2] > 80, "2D gradient");
    dgl2dFillRect(ctx, 0, 0, 8, 8, 0xFF0000FFu);
    static const uint32_t pix = 0x80FF0000u;
    dgl2dBlitAlpha(ctx, 0, 0, &pix, 1, 1, 4, 0);
    glReadPixels(0, 191, 1, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE, px);
    check(px[0] > 80 && px[2] > 80, "2D alpha blit");
}

static void test_perf(DGLContext *ctx)
{
    DGLContext *pc = dglCreateContext(320, 240, 24, 0);
    if (!check(pc != NULL, "perf context")) return;
    dglMakeCurrent(pc);
    unsigned ms0 = delta_uptime_ms();
    for (int i = 0; i < 200; i++)
        dgl2dClear(pc, 0xFF102030u);
    unsigned ms_clear = delta_uptime_ms() - ms0;
    ms0 = delta_uptime_ms();
    for (int i = 0; i < 200; i++)
        dgl2dFillRect(pc, 10, 10, 300, 220, 0xFF204060u);
    unsigned ms_fill = delta_uptime_ms() - ms0;

    begin_2d(320, 240);
    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(55.0, 320.0 / 240.0, 0.5, 50.0);
    glMatrixMode(GL_MODELVIEW);
    ms0 = delta_uptime_ms();
    const int frames = 12;
    unsigned tris = 0;
    dglResetStats(pc);
    for (int f = 0; f < frames; f++) {
        glClearColor(0.02f, 0.03f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glLoadIdentity();
        glTranslatef(0, 0, -4.5f);
        glRotatef(35.0f + f * 8.0f, 0.0f, 1.0f, 0.0f);
        glRotatef(25.0f, 1.0f, 0.0f, 0.0f);
        glBegin(GL_QUADS);
        for (int face = 0; face < 6; face++) {
            static const float n[6][3] = {
                {0,0,1},{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}
            };
            float ax = n[face][0], ay = n[face][1], az = n[face][2];
            float ux = (face < 2 || face >= 4) ? 1.0f : 0.0f;
            float uy = (face >= 4) ? 0.0f : 1.0f;
            float uz = (face < 2) ? 0.0f : 1.0f;
            float vx = ay * uz - az * uy;
            float vy = az * ux - ax * uz;
            float vz = ax * uy - ay * ux;
            for (int k = 0; k < 4; k++) {
                float sx = (k == 0 || k == 3) ? -1.0f : 1.0f;
                float sy = (k < 2) ? -1.0f : 1.0f;
                glColor3f((float)(face + 1) / 6.0f, 0.8f, 0.3f);
                glVertex3f(ax + ux * sx + vx * sy,
                           ay + uy * sx + vy * sy,
                           az + uz * sx + vz * sy);
            }
        }
        glEnd();
    }
    unsigned ms_tri = delta_uptime_ms() - ms0;
    dgl_stats_t st;
    dglGetStats(pc, &st);
    tris = st.triangles;
    say_kv("GL PERF: clear_ms=", ms_clear, "");
    say_kv(" fill_ms=", ms_fill, "");
    say_kv(" frames=", frames, "");
    say_kv(" triangles=", tris, "");
    say_kv(" ms=", ms_tri, "\n");
    unsigned fps_x10 = ms_tri ? (frames * 10000u / ms_tri) : 0;
    say_kv("GL PERF: fps_x10=", fps_x10, "");
    say_kv(" pixels=", st.pixels, "\n");
    check(ms_tri < 30000u && tris > 0, "3D performance completes");
    dglDestroyContext(pc);
    dglMakeCurrent(ctx);
}

int test_gl_run(unsigned drive)
{
    char args[64];
    (void)drive;
    args[0] = 0;
    delta_prog_args(args, sizeof(args));
    say("gltest: OpenGL 1.1 software pipeline\n");
    const GLubyte *ver = glGetString(GL_VERSION);
    say("GL VERSION: ");
    say((const char *)ver);
    say("\n");
    check(ver && ver[0] == '1', "GL version string");

    {
        MeteoritDisplay *dpy = NULL;
        MeteoritDisplayInfo di;
        MGLContext *mctx;
        if (check(meteorit_init(&dpy) == 0 && dpy != NULL,
                  "meteorit_init") &&
            check(meteorit_get_display_info(dpy, &di) == 0 &&
                  di.width > 0 && di.bpp == 32,
                  "meteorit display info")) {
            say("METEORIT: ");
            say(meteorit_version());
            say(" display=");
            say_u(di.width); say("x"); say_u(di.height);
            say(" bpp="); say_u(di.bpp);
            say(" driver="); say(di.driver);
            say("\n");
        }
        if (dpy) meteorit_shutdown(dpy);
        mctx = mglCreateContext(64, 64, 24, 1);
        if (check(mctx != NULL, "MGL context")) {
            mglMakeCurrent(mctx);
            mglSwapBuffers(mctx);
            mglDestroyContext(mctx);
            mglMakeCurrent(NULL);
            say("MGL: "); say(mglVersion()); say("\n");
        }
    }
    {
        MeteoritDisplay *wdpy = NULL;
        MeteoritWindow *win = NULL;
        MeteoritWindowDesc wd;
        MeteoritDisplayInfo wdi;
        MGLContext *wctx = NULL;
        unsigned i;
        for (i = 0; i < sizeof(wd); i++) ((unsigned char *)&wd)[i] = 0;
        wd.width = 160;
        wd.height = 120;
        wd.background = 0;
        wd.title[0] = 'g'; wd.title[1] = 'l'; wd.title[2] = 't';
        wd.title[3] = 'e'; wd.title[4] = 's'; wd.title[5] = 't';
        wd.title[6] = '\0';
        if (check(meteorit_init(&wdpy) == 0 && wdpy != NULL &&
                  meteorit_get_display_info(wdpy, &wdi) == 0,
                  "MGL client display init") &&
            check(meteorit_window_create(wdpy, &wd, &win) == 0 && win != NULL,
                  "MGL client window create")) {
            wctx = mglCreateContextWindow(win, 24, 1);
            if (check(wctx != NULL, "MGL client window context")) {
                mglMakeCurrent(wctx);
                dgl2dClear(wctx, 0xFF102030u);
                dgl2dFillRect(wctx, 10, 10, 80, 50, 0xFFE0A040u);
                mglSwapBuffers(wctx);
                mglMakeCurrent(NULL);
                mglDestroyContext(wctx);
                say("MGL CLIENT: PASS size=160x120 driver=");
                say(wdi.driver);
                say("\n");
            }
            meteorit_window_destroy(win);
        }
        if (wdpy) meteorit_shutdown(wdpy);
    }

    DGLContext *ctx = dglCreateContext(256, 192, 24, 1);
    if (!check(ctx != NULL, "create GL context")) {
        say("GL TEST: FAIL\n");
        return 1;
    }
    dglMakeCurrent(ctx);
    glGetError();
    test_clear_and_triangle(ctx);
    test_depth_and_cull(ctx);
    test_scissor_and_blend(ctx);
    test_texture_and_lighting(ctx);
    test_arrays_lists_glu(ctx);
    test_2d_api(ctx);
    {
        GLenum e = glGetError();
        if (e != GL_NO_ERROR) {
            say("GL error: 0x");
            static const char hx[] = "0123456789ABCDEF";
            char h[9]; unsigned v = e;
            for (int i = 7; i >= 0; i--) { h[i] = hx[v & 15u]; v >>= 4; }
            h[8] = 0; say(h); say("\n");
        }
        check(e == GL_NO_ERROR, "no GL errors");
    }
    test_perf(ctx);
    dglDestroyContext(ctx);
    dglMakeCurrent(NULL);

    if (fails) {
        say("GL TEST: FAIL\n");
        return 1;
    }
    say("GL TEST: PASS\n");
    return 0;
}
