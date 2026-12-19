/* system/meteorit/src/glu.c — GLU: проекции, камера, квадратики и утилиты. */

#include "GL/glu.h"
#include "GL/gl.h"

typedef struct glu_vec3 { float x, y, z; } glu_vec3_t;

static float g_sqrtf(float x)
{
    if (x <= 0.0f) return 0.0f;
    float g = x > 1.0f ? x * 0.5f : 1.0f;
    for (int i = 0; i < 24; i++) g = 0.5f * (g + x / g);
    return g;
}
static float g_sinf(float x)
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
static float g_cosf(float x) { return g_sinf(x + 1.5707963267948966f); }
static float g_tanf(float x) { return g_sinf(x) / g_cosf(x); }

static void g_norm3(glu_vec3_t *v)
{
    float l = g_sqrtf(v->x * v->x + v->y * v->y + v->z * v->z);
    if (l > 0.000001f) { v->x /= l; v->y /= l; v->z /= l; }
}

void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble zNear, GLdouble zFar)
{
    if (aspect <= 0.0 || zNear <= 0.0 || zFar <= zNear) return;
    float half = (float)fovy * 0.5f * 0.0174532925199433f;
    float top = (float)zNear * g_tanf(half);
    float right = top * (float)aspect;
    glFrustum(-right, right, -top, top, zNear, zFar);
}
void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top)
{
    glOrtho(left, right, bottom, top, -1.0, 1.0);
}
void gluLookAt(GLdouble eyeX, GLdouble eyeY, GLdouble eyeZ,
               GLdouble centerX, GLdouble centerY, GLdouble centerZ,
               GLdouble upX, GLdouble upY, GLdouble upZ)
{
    glu_vec3_t eye = { (float)eyeX, (float)eyeY, (float)eyeZ };
    glu_vec3_t f = { (float)centerX - eye.x, (float)centerY - eye.y,
                     (float)centerZ - eye.z };
    glu_vec3_t up = { (float)upX, (float)upY, (float)upZ };
    g_norm3(&f);
    glu_vec3_t s = {
        f.y * up.z - f.z * up.y,
        f.z * up.x - f.x * up.z,
        f.x * up.y - f.y * up.x
    };
    g_norm3(&s);
    glu_vec3_t u = {
        s.y * f.z - s.z * f.y,
        s.z * f.x - s.x * f.z,
        s.x * f.y - s.y * f.x
    };
    GLfloat m[16] = {
        s.x, u.x, -f.x, 0.0f,
        s.y, u.y, -f.y, 0.0f,
        s.z, u.z, -f.z, 0.0f,
        -(s.x * eye.x + s.y * eye.y + s.z * eye.z),
        -(u.x * eye.x + u.y * eye.y + u.z * eye.z),
        (f.x * eye.x + f.y * eye.y + f.z * eye.z),
        1.0f
    };
    glMultMatrixf(m);
}

void gluSphere(GLdouble radius, GLint slices, GLint stacks)
{
    if (slices < 3) slices = 3;
    if (stacks < 2) stacks = 2;
    float r = (float)radius;
    for (int i = 0; i < stacks; i++) {
        float lat0 = 3.14159265358979323846f * (-0.5f + (float)i / stacks);
        float lat1 = 3.14159265358979323846f * (-0.5f + (float)(i + 1) / stacks);
        float z0 = g_sinf(lat0), zr0 = g_cosf(lat0);
        float z1 = g_sinf(lat1), zr1 = g_cosf(lat1);
        glBegin(GL_QUAD_STRIP);
        for (int j = 0; j <= slices; j++) {
            float lon = 2.0f * 3.14159265358979323846f * (float)j / slices;
            float x = g_cosf(lon), y = g_sinf(lon);
            float u = (float)j / slices;
            glNormal3f(x * zr0, y * zr0, z0);
            glTexCoord2f(u, (float)i / stacks);
            glVertex3f(r * x * zr0, r * y * zr0, r * z0);
            glNormal3f(x * zr1, y * zr1, z1);
            glTexCoord2f(u, (float)(i + 1) / stacks);
            glVertex3f(r * x * zr1, r * y * zr1, r * z1);
        }
        glEnd();
    }
}

void gluCylinder(GLdouble base, GLdouble top, GLdouble height,
                 GLint slices, GLint stacks)
{
    if (slices < 3) slices = 3;
    if (stacks < 1) stacks = 1;
    float rb = (float)base, rt = (float)top, h = (float)height;
    glBegin(GL_QUAD_STRIP);
    for (int j = 0; j <= slices; j++) {
        float lon = 2.0f * 3.14159265358979323846f * (float)j / slices;
        float x = g_cosf(lon), y = g_sinf(lon);
        glNormal3f(x, y, rb > 0 ? (rb - rt) / h : 0.0f);
        glTexCoord2f((float)j / slices, 0.0f);
        glVertex3f(rb * x, rb * y, 0.0f);
        glTexCoord2f((float)j / slices, 1.0f);
        glVertex3f(rt * x, rt * y, h);
    }
    glEnd();
    (void)stacks;
}

void gluDisk(GLdouble inner, GLdouble outer, GLint slices, GLint loops)
{
    if (slices < 3) slices = 3;
    if (loops < 1) loops = 1;
    float ri = (float)inner, ro = (float)outer;
    for (int l = 0; l < loops; l++) {
        float r0 = ri + (ro - ri) * (float)l / loops;
        float r1 = ri + (ro - ri) * (float)(l + 1) / loops;
        glBegin(GL_QUAD_STRIP);
        for (int j = 0; j <= slices; j++) {
            float lon = 2.0f * 3.14159265358979323846f * (float)j / slices;
            float x = g_cosf(lon), y = g_sinf(lon);
            glNormal3f(0.0f, 0.0f, 1.0f);
            glTexCoord2f(x * r0 / (ro ? ro : 1.0f), y * r0 / (ro ? ro : 1.0f));
            glVertex3f(r0 * x, r0 * y, 0.0f);
            glTexCoord2f(x * r1 / (ro ? ro : 1.0f), y * r1 / (ro ? ro : 1.0f));
            glVertex3f(r1 * x, r1 * y, 0.0f);
        }
        glEnd();
    }
}

static int glu_mul_vec(const GLdouble m[16], const GLdouble v[4], GLdouble o[4])
{
    for (int r = 0; r < 4; r++)
        o[r] = m[0 * 4 + r] * v[0] + m[1 * 4 + r] * v[1] +
               m[2 * 4 + r] * v[2] + m[3 * 4 + r] * v[3];
    return 1;
}
static int glu_invert(const GLdouble m[16], GLdouble inv[16])
{
    GLdouble a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) a[r][c] = m[c * 4 + r];
        for (int c = 0; c < 4; c++) a[r][4 + c] = (r == c) ? 1.0 : 0.0;
    }
    for (int col = 0; col < 4; col++) {
        int piv = col;
        for (int r = col + 1; r < 4; r++)
            if (a[r][col] * a[r][col] > a[piv][col] * a[piv][col]) piv = r;
        if (a[piv][col] < 0.0000001 && a[piv][col] > -0.0000001) return 0;
        if (piv != col)
            for (int c = 0; c < 8; c++) { GLdouble t = a[col][c]; a[col][c] = a[piv][c]; a[piv][c] = t; }
        GLdouble d = a[col][col];
        for (int c = 0; c < 8; c++) a[col][c] /= d;
        for (int r = 0; r < 4; r++) {
            if (r == col) continue;
            GLdouble f = a[r][col];
            for (int c = 0; c < 8; c++) a[r][c] -= f * a[col][c];
        }
    }
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) inv[c * 4 + r] = a[r][4 + c];
    return 1;
}
static void glu_mul_mat(const GLdouble a[16], const GLdouble b[16], GLdouble o[16])
{
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            GLdouble s = 0.0;
            for (int k = 0; k < 4; k++)
                s += a[k * 4 + row] * b[col * 4 + k];
            o[col * 4 + row] = s;
        }
    }
}

int gluProject(GLdouble objX, GLdouble objY, GLdouble objZ,
               const GLdouble *model, const GLdouble *proj,
               const GLint *view, GLdouble *winX, GLdouble *winY,
               GLdouble *winZ)
{
    if (!model || !proj || !view) return 0;
    GLdouble mv[16], pv[16];
    glu_mul_mat(proj, model, pv);
    GLdouble in[4] = { objX, objY, objZ, 1.0 }, out[4];
    glu_mul_vec(pv, in, out);
    if (out[3] == 0.0) return 0;
    GLdouble nx = out[0] / out[3], ny = out[1] / out[3], nz = out[2] / out[3];
    if (winX) *winX = view[0] + (nx * 0.5 + 0.5) * view[2];
    if (winY) *winY = view[1] + (ny * 0.5 + 0.5) * view[3];
    if (winZ) *winZ = nz * 0.5 + 0.5;
    (void)mv;
    return 1;
}
int gluUnProject(GLdouble winX, GLdouble winY, GLdouble winZ,
                 const GLdouble *model, const GLdouble *proj,
                 const GLint *view, GLdouble *objX, GLdouble *objY,
                 GLdouble *objZ)
{
    if (!model || !proj || !view) return 0;
    GLdouble mv[16], inv[16], vin[4], vout[4];
    glu_mul_mat(proj, model, mv);
    if (!glu_invert(mv, inv)) return 0;
    vin[0] = (winX - view[0]) / view[2] * 2.0 - 1.0;
    vin[1] = (winY - view[1]) / view[3] * 2.0 - 1.0;
    vin[2] = winZ * 2.0 - 1.0;
    vin[3] = 1.0;
    glu_mul_vec(inv, vin, vout);
    if (vout[3] == 0.0) return 0;
    if (objX) *objX = vout[0] / vout[3];
    if (objY) *objY = vout[1] / vout[3];
    if (objZ) *objZ = vout[2] / vout[3];
    return 1;
}
const GLubyte *gluErrorString(GLenum error)
{
    switch (error) {
    case GL_NO_ERROR: return (const GLubyte *)"no error";
    case GL_INVALID_ENUM: return (const GLubyte *)"invalid enumerant";
    case GL_INVALID_VALUE: return (const GLubyte *)"invalid value";
    case GL_INVALID_OPERATION: return (const GLubyte *)"invalid operation";
    case GL_STACK_OVERFLOW: return (const GLubyte *)"stack overflow";
    case GL_STACK_UNDERFLOW: return (const GLubyte *)"stack underflow";
    case GL_OUT_OF_MEMORY: return (const GLubyte *)"out of memory";
    default: return (const GLubyte *)"unknown error";
    }
}
int gluBuild2DMipmaps(GLenum target, GLint internalFormat,
                      GLsizei width, GLsizei height,
                      GLenum format, GLenum type, const void *data)
{
    glTexImage2D(target, 0, internalFormat, width, height, 0, format, type, data);
    return 0;
}
