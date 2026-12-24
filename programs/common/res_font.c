/* res_font.c — TrueType (glyf) и OpenType/CFF (Type2) декодер шрифтов
 * менеджера ресурсов DeltaOS. Растеризация в 8-битную alpha-маску. */
#include "libdelta.h"
#include "resources.h"

static unsigned rd16(const unsigned char *p) { return ((unsigned)p[0]<<8)|p[1]; }
static int rd16s(const unsigned char *p) { return (int)(short)rd16(p); }
static unsigned rd32(const unsigned char *p) { return ((unsigned)p[0]<<24)|((unsigned)p[1]<<16)|((unsigned)p[2]<<8)|p[3]; }
static int rd32s(const unsigned char *p) { return (int)rd32(p); }
static void mzero(void *d, unsigned n) { unsigned char *p = (unsigned char*)d; while (n--) *p++ = 0; }
static void mcopy(void *d, const void *s, unsigned n) { unsigned char *a=d; const unsigned char *b=s; while(n--) *a++=*b++; }
static int tagcmp(const unsigned char *p, const char *t) { return p[0]==(unsigned char)t[0]&&p[1]==(unsigned char)t[1]&&p[2]==(unsigned char)t[2]&&p[3]==(unsigned char)t[3]; }

#define MAX_SEG 2048
#define MAX_W 128
#define MAX_H 128
typedef struct { float x0, y0, x1, y1; } seg_t;
typedef struct { seg_t s[MAX_SEG]; int n; int overflow; } path_t;
typedef struct { float a,b,c,d,e,f; } mat_t;

struct res_font {
    unsigned char *data;
    unsigned size;
    unsigned upem;
    int ascender, descender;
    int nglyphs, hmetrics;
    int loca_fmt;
    const unsigned char *cmap; unsigned cmap_len;
    const unsigned char *loca; unsigned loca_len;
    const unsigned char *glyf; unsigned glyf_len;
    const unsigned char *hmtx; unsigned hmtx_len;
    const unsigned char *cff; unsigned cff_len;
};

static void mat_identity(mat_t *m) { m->a=1;m->b=0;m->c=0;m->d=1;m->e=0;m->f=0; }
static void mat_apply(const mat_t *m, float x, float y, float *ox, float *oy)
{ *ox = m->a*x + m->c*y + m->e; *oy = m->b*x + m->d*y + m->f; }
static void mat_mul(mat_t *o, const mat_t *p, const mat_t *q)
{
    mat_t r;
    r.a = p->a*q->a + p->c*q->b; r.b = p->b*q->a + p->d*q->b;
    r.c = p->a*q->c + p->c*q->d; r.d = p->b*q->c + p->d*q->d;
    r.e = p->a*q->e + p->c*q->f + p->e;
    r.f = p->b*q->e + p->d*q->f + p->f;
    *o = r;
}
static void path_add(path_t *p, float x0, float y0, float x1, float y1)
{
    if (p->n >= MAX_SEG) { p->overflow = 1; return; }
    p->s[p->n].x0=x0; p->s[p->n].y0=y0; p->s[p->n].x1=x1; p->s[p->n].y1=y1; p->n++;
}
static void path_quad(path_t *p, float x0,float y0,float cx,float cy,float x1,float y1)
{
    int i; float px=x0, py=y0;
    for (i=1;i<=5;i++) {
        float t=(float)i/5.0f, mt=1.0f-t;
        float qx=mt*mt*x0+2*mt*t*cx+t*t*x1;
        float qy=mt*mt*y0+2*mt*t*cy+t*t*y1;
        path_add(p,px,py,qx,qy); px=qx; py=qy;
    }
}
static void path_cubic(path_t *p, float x0,float y0,float x1,float y1,float x2,float y2,float x3,float y3)
{
    int i; float px=x0, py=y0;
    for (i=1;i<=7;i++) {
        float t=(float)i/7.0f, mt=1.0f-t;
        float qx=mt*mt*mt*x0+3*mt*mt*t*x1+3*mt*t*t*x2+t*t*t*x3;
        float qy=mt*mt*mt*y0+3*mt*mt*t*y1+3*mt*t*t*y2+t*t*t*y3;
        path_add(p,px,py,qx,qy); px=qx; py=qy;
    }
}

static const unsigned char *find_table(res_font_t *f, const char *tag, unsigned *len)
{
    unsigned n, i;
    if (!f || f->size < 12) return 0;
    n = rd16(f->data + 4);
    for (i = 0; i < n; i++) {
        unsigned p = 12 + i * 16;
        if (p + 16 > f->size) break;
        if (tagcmp(f->data + p, tag)) {
            unsigned off = rd32(f->data + p + 8), l = rd32(f->data + p + 12);
            if (off + l > f->size) return 0;
            if (len) *len = l;
            return f->data + off;
        }
    }
    return 0;
}
static int font_gid(res_font_t *f, uint32_t cp)
{
    const unsigned char *c = f->cmap; unsigned len = f->cmap_len, off = 0;
    int best = -1; unsigned best_score = 0;
    if (!c || len < 4) return 0;
    {
        unsigned n = rd16(c + 2), i;
        for (i = 0; i < n; i++) {
            unsigned p = 4 + i * 8;
            unsigned pid, eid, so, fi, score = 0;
            if (p + 8 > len) break;
            pid = rd16(c+p); eid = rd16(c+p+2); so = rd32(c+p+4);
            if (so + 4 > len) continue;
            fi = rd16(c + so);
            if (fi == 12) score = (pid == 3 && eid == 10) ? 100 : (pid == 0 ? 90 : 50);
            else if (fi == 4) score = (pid == 3 && eid == 1) ? 80 : (pid == 0 ? 70 : 40);
            if (best < 0 || score > best_score) { best_score = score; best = (int)so; }
        }
    }
    if (best < 0) return 0;
    off = (unsigned)best;
    if (rd16(c + off) == 12) {
        unsigned ng = rd32(c + off + 12), i;
        for (i = 0; i < ng; i++) {
            unsigned p = off + 16 + i * 12;
            if (p + 12 > len) break;
            if (cp >= rd32(c+p) && cp <= rd32(c+p+4))
                return (int)(rd32(c+p+8) + (cp - rd32(c+p)));
        }
    } else if (rd16(c + off) == 4) {
        unsigned seg2 = rd16(c + off + 6), seg = seg2 / 2, i;
        unsigned endp = off + 14, startp = endp + seg2 + 2, deltap = startp + seg2, rangep = deltap + seg2;
        if (rangep > len) return 0;
        for (i = 0; i < seg; i++) {
            unsigned end = rd16(c + endp + i*2), start = rd16(c + startp + i*2);
            if (cp <= end && cp >= start) {
                unsigned delta = rd16(c + deltap + i*2);
                unsigned ro = rd16(c + rangep + i*2);
                if (!ro) return (int)((cp + delta) & 0xFFFFu);
                {
                    unsigned gp = rangep + i*2 + ro + (cp - start) * 2;
                    unsigned g;
                    if (gp + 2 > len) return 0;
                    g = rd16(c + gp);
                    if (!g) return 0;
                    return (int)((g + delta) & 0xFFFFu);
                }
            }
        }
    }
    return 0;
}
int res_font_has_glyph(res_font_t *f, uint32_t cp) { return f && font_gid(f, cp) != 0; }
static int font_advance_units(res_font_t *f, int gid)
{
    if (!f || !f->hmtx || f->hmetrics <= 0) return (int)f->upem / 2;
    if (gid < 0) gid = 0;
    if (gid >= f->hmetrics) gid = f->hmetrics - 1;
    return (int)rd16(f->hmtx + gid * 4);
}
int res_font_ascent(res_font_t *f, int px) { return f ? (int)((long)f->ascender * px / (int)f->upem) : 0; }
int res_font_descent(res_font_t *f, int px) { return f ? (int)((long)f->descender * px / (int)f->upem) : 0; }
/* Только advance без трассировки/растеризации контуров: используется
 * измерением ширины текста в WM. */
int res_font_advance(res_font_t *f, uint32_t cp, int px)
{
    int gid;
    if (!f || px < 6) return 0;
    gid = font_gid(f, cp);
    if (!gid) return 0;
    return (int)((long)font_advance_units(f, gid) * px / (int)f->upem);
}

/* ---------------------------- TrueType glyf --------------------------- */
static void tt_simple(const res_font_t *f, const unsigned char *g, unsigned len, path_t *p, const mat_t *m, int depth);
static void tt_glyph_path(res_font_t *f, int gid, path_t *p, const mat_t *m, int depth)
{
    unsigned off, end, len;
    const unsigned char *g; int nc;
    if (!f || !f->loca || !f->glyf || gid < 0 || gid >= f->nglyphs || depth > 4) return;
    if (f->loca_fmt == 0) {
        off = (unsigned)rd16(f->loca + gid * 2) * 2u;
        end = (unsigned)rd16(f->loca + (gid + 1) * 2) * 2u;
    } else {
        off = rd32(f->loca + gid * 4);
        end = rd32(f->loca + (gid + 1) * 4);
    }
    if (off >= end || off + 10 > f->glyf_len || end > f->glyf_len) return;
    g = f->glyf + off; len = end - off;
    nc = rd16s(g);
    if (nc >= 0) tt_simple(f, g, len, p, m, depth);
    else {
        unsigned pos = 10; int more = 1;
        while (more && pos + 4 <= len) {
            unsigned flags = rd16(g + pos), cgid = rd16(g + pos + 2); pos += 4;
            int dx = 0, dy = 0; float a=1,b=0,c=0,d=1;
            if (flags & 1) {
                if (pos + 4 > len) break;
                dx = rd16s(g + pos); dy = rd16s(g + pos + 2); pos += 4;
            } else {
                if (pos + 2 > len) break;
                dx = (signed char)g[pos]; dy = (signed char)g[pos+1]; pos += 2;
            }
            if (flags & 8) {
                if (pos + 2 > len) break;
                a = d = (float)rd16s(g + pos) / 16384.0f; pos += 2;
            } else if (flags & 0x40) {
                if (pos + 4 > len) break;
                a = (float)rd16s(g + pos) / 16384.0f; d = (float)rd16s(g + pos + 2) / 16384.0f; pos += 4;
            } else if (flags & 0x80) {
                if (pos + 8 > len) break;
                a = (float)rd16s(g+pos)/16384.0f; b = (float)rd16s(g+pos+2)/16384.0f;
                c = (float)rd16s(g+pos+4)/16384.0f; d = (float)rd16s(g+pos+6)/16384.0f; pos += 8;
            }
            {
                mat_t cm, cm2;
                cm.a=a; cm.b=b; cm.c=c; cm.d=d; cm.e=(float)dx; cm.f=(float)dy;
                mat_mul(&cm2, m, &cm);
                tt_glyph_path(f, (int)cgid, p, &cm2, depth + 1);
            }
            more = (flags & 0x20) != 0;
        }
    }
}
static unsigned s_endp[256];
static float s_xs[1024], s_ys[1024];
static unsigned char s_on[1024];
static unsigned char s_flags[1024];
static void tt_simple(const res_font_t *f, const unsigned char *g, unsigned len, path_t *p, const mat_t *m, int depth)
{
    int nc = rd16s(g), i, j;
    unsigned pos = 10, *endp = s_endp, npts = 0;
    float *xs = s_xs, *ys = s_ys; unsigned char *on = s_on;
    (void)f; (void)depth;
    if (nc <= 0 || nc > 256) return;
    for (i = 0; i < nc; i++) { if (pos + 2 > len) return; endp[i] = rd16(g + pos); pos += 2; if (endp[i] >= 1024) return; npts = endp[i] + 1; }
    if (pos + 2 > len) return;
    { unsigned il = rd16(g + pos); pos += 2 + il; if (pos > len) return; }
    mzero(xs, sizeof(xs)); mzero(ys, sizeof(ys)); mzero(on, sizeof(on));
    {
        unsigned char *flags = s_flags; unsigned nf = 0;
        while (nf < npts && pos < len) {
            unsigned fl = g[pos++];
            flags[nf++] = (unsigned char)fl;
            if (fl & 8) {
                unsigned rep = g[pos++];
                while (rep-- && nf < npts) flags[nf++] = (unsigned char)fl;
            }
        }
        if (nf != npts) return;
        for (i = 0; i < (int)npts; i++) on[i] = (flags[i] & 1) != 0;
        {
            int x = 0, y = 0;
            for (i = 0; i < (int)npts; i++) {
                unsigned fl = flags[i];
                if (fl & 2) { int d = g[pos++]; x += (fl & 16) ? d : -d; }
                else if (!(fl & 16)) { x += rd16s(g + pos); pos += 2; }
                xs[i] = (float)x;
            }
            for (i = 0; i < (int)npts; i++) {
                unsigned fl = flags[i];
                if (fl & 4) { int d = g[pos++]; y += (fl & 32) ? d : -d; }
                else if (!(fl & 32)) { y += rd16s(g + pos); pos += 2; }
                ys[i] = (float)y;
            }
        }
    }
    {
        unsigned start = 0;
        for (i = 0; i < nc; i++) {
            unsigned end = endp[i], n = end - start + 1, k;
            int first_on = -1;
            float sx, sy, cx, cy;
            if (n == 0 || end >= npts) { start = end + 1; continue; }
            for (k = 0; k < (int)n; k++) if (on[start + k]) { first_on = (int)k; break; }
            if (first_on < 0) {
                float x0 = xs[start], y0 = ys[start];
                float xl = xs[start + n - 1], yl = ys[start + n - 1];
                sx = (x0 + xl) * 0.5f; sy = (y0 + yl) * 0.5f;
                cx = sx; cy = sy;
                for (k = 0; k < (int)n; k++) {
                    unsigned idx = start + k;
                    float tx, ty;
                    mat_apply(m, xs[idx], ys[idx], &tx, &ty);
                    /* start point already transformed below; use transformed midpoint */
                    (void)tx; (void)ty;
                }
                {
                    float tx, ty;
                    mat_apply(m, sx, sy, &tx, &ty);
                    cx = tx; cy = ty;
                    for (k = 0; k < (int)n; k++) {
                        unsigned idx = start + ((unsigned)k % n);
                        unsigned nxt = start + (((unsigned)k + 1u) % n);
                        float px, py;
                        if (on[idx]) {
                            mat_apply(m, xs[idx], ys[idx], &px, &py);
                            path_add(p, cx, cy, px, py); cx = px; cy = py;
                        } else {
                            float qx, qy, ex, ey;
                            mat_apply(m, xs[idx], ys[idx], &qx, &qy);
                            mat_apply(m, xs[nxt], ys[nxt], &ex, &ey);
                            if (on[nxt]) {
                                path_quad(p, cx, cy, qx, qy, ex, ey); cx = ex; cy = ey; k++;
                            } else {
                                float mx, my, tx, ty;
                                mat_apply(m, (xs[idx] + xs[nxt]) * 0.5f, (ys[idx] + ys[nxt]) * 0.5f, &mx, &my);
                                path_quad(p, cx, cy, qx, qy, mx, my);
                                cx = mx; cy = my; (void)tx; (void)ty;
                            }
                        }
                    }
                    path_add(p, cx, cy, (float)0, (float)0);
                    {
                        float tx, ty;
                        mat_apply(m, sx, sy, &tx, &ty);
                        path_add(p, cx, cy, tx, ty);
                    }
                }
            } else {
                int idx = (int)((first_on + 1u) % n);
                float tx, ty;
                mat_apply(m, xs[start + (unsigned)first_on], ys[start + (unsigned)first_on], &tx, &ty);
                sx = tx; sy = ty; cx = tx; cy = ty;
                for (k = 0; k < (int)n; k++) {
                    unsigned cur = (unsigned)((first_on + 1 + k) % (int)n);
                    unsigned nxt = (unsigned)((first_on + 2 + k) % (int)n);
                    float px, py;
                    if (on[start + cur]) {
                        mat_apply(m, xs[start + cur], ys[start + cur], &px, &py);
                        path_add(p, cx, cy, px, py); cx = px; cy = py;
                    } else {
                        float qx, qy, ex, ey;
                        mat_apply(m, xs[start + cur], ys[start + cur], &qx, &qy);
                        if (on[start + nxt]) {
                            mat_apply(m, xs[start + nxt], ys[start + nxt], &ex, &ey);
                            path_quad(p, cx, cy, qx, qy, ex, ey); cx = ex; cy = ey; k++;
                        } else {
                            float mx, my;
                            mat_apply(m, (xs[start+cur] + xs[start+nxt]) * 0.5f, (ys[start+cur] + ys[start+nxt]) * 0.5f, &mx, &my);
                            path_quad(p, cx, cy, qx, qy, mx, my); cx = mx; cy = my;
                        }
                    }
                }
                path_add(p, cx, cy, sx, sy);
                (void)idx;
            }
            start = end + 1;
        }
    }
}

/* ------------------------------- CFF/OTF ------------------------------ */
typedef struct { unsigned count, offsz, data_off; const unsigned char *hdr; } cff_idx_t;
static int cff_index(const unsigned char *base, unsigned size, unsigned off, cff_idx_t *ix)
{
    unsigned count, offsz;
    if (!base || off + 2 > size) return 0;
    count = rd16(base + off);
    if (count == 0) { ix->count=0; ix->offsz=0; ix->data_off=off+2; ix->hdr=base+off; return 1; }
    if (off + 3 > size) return 0;
    offsz = base[off + 2];
    if (offsz < 1 || offsz > 4) return 0;
    if (off + 3 + (count + 1) * offsz > size) return 0;
    ix->count=count; ix->offsz=offsz; ix->data_off=off + 3 + (count + 1) * offsz; ix->hdr=base + off;
    return 1;
}
static unsigned cff_off(const cff_idx_t *ix, unsigned i)
{
    unsigned v = 0, k, p = 3 + i * ix->offsz;
    for (k = 0; k < ix->offsz; k++) v = (v << 8) | ix->hdr[p + k];
    return v;
}
static int cff_item(const unsigned char *base, unsigned size, const cff_idx_t *ix, unsigned i, const unsigned char **ptr, unsigned *len)
{
    unsigned s, e;
    if (!ix || i >= ix->count) return 0;
    s = ix->data_off + cff_off(ix, i) - 1;
    e = ix->data_off + cff_off(ix, i + 1) - 1;
    if (e > size || s > e) return 0;
    *ptr = base + s; *len = e - s; return 1;
}
typedef struct { const unsigned char *data; unsigned size; cff_idx_t gsubr, lsubr, charstr; int is_cid; } cff_font_t;
static void dict_num(const unsigned char **pp, const unsigned char *end, float *v)
{
    const unsigned char *p = *pp; unsigned b;
    (void)end;
    if (p >= end) { *v = 0; return; }
    b = *p++;
    if (b >= 32 && b <= 246) *v = (float)((int)b - 139);
    else if (b >= 247 && b <= 250 && p < end) { *v = (float)((b - 247) * 256 + *p++ + 108); }
    else if (b >= 251 && b <= 254 && p < end) { *v = (float)(-(int)(b - 251) * 256 - *p++ - 108); }
    else if (b == 28 && p + 2 <= end) { *v = (float)(short)((p[0] << 8) | p[1]); p += 2; }
    else if (b == 29 && p + 4 <= end) { *v = (float)(int)rd32(p); p += 4; }
    else if (b == 30) {
        int nib = 0; float val = 0.0f, frac = 0.0f, scale = 0.1f; int neg = 0, after = 0;
        for (;;) {
            unsigned n, d; int k;
            if (p >= end) break;
            n = *p++;
            for (k = 0; k < 2; k++) {
                d = k ? (n & 15u) : (n >> 4);
                if (d == 15) { nib = 1; break; }
                if (d == 12) { neg = 1; continue; }
                if (d == 10) { after = 1; continue; }
                if (d <= 9) {
                    if (after) { frac += (float)d * scale; scale *= 0.1f; }
                    else val = val * 10.0f + (float)d;
                }
            }
            if (nib) break;
        }
        *v = (neg ? -1.0f : 1.0f) * (val + frac);
    }
    else if (b == 255 && p + 4 <= end) { *v = (float)(int)rd32(p) / 65536.0f; p += 4; }
    else *v = 0.0f;
    *pp = p;
}
static void cff_parse_dict(const unsigned char *d, unsigned len, unsigned *charstr_off, unsigned *priv_size, unsigned *priv_off, unsigned *subrs_off)
{
    const unsigned char *p = d, *end = d + len; float stack[32]; int sp = 0;
    while (p < end) {
        unsigned b = *p;
        if ((b >= 32 && b <= 246) || b == 28 || b == 29 || b == 30 || b == 255) {
            float v = 0; dict_num(&p, end, &v); if (sp < 32) stack[sp++] = v; continue;
        }
        p++;
        if (b == 12) { if (p >= end) break; p++; sp = 0; continue; }
        if (b == 17 && sp > 0) *charstr_off = (unsigned)stack[sp-1];
        else if (b == 18 && sp >= 2) { *priv_size = (unsigned)stack[sp-2]; *priv_off = (unsigned)stack[sp-1]; }
        else if (b == 19 && sp > 0) *subrs_off = (unsigned)stack[sp-1];
        sp = 0;
    }
}
static void cff_parse_priv_subrs(res_font_t *f, unsigned psize, unsigned poff, unsigned *subrs_off)
{
    const unsigned char *p = f->cff + poff, *end = p + psize; float stack[32]; int sp = 0;
    if (poff + psize > f->cff_len) return;
    while (p < end) {
        unsigned b = *p;
        if ((b >= 32 && b <= 246) || b == 28 || b == 29 || b == 30 || b == 255) {
            float v = 0; dict_num(&p, end, &v); if (sp < 32) stack[sp++] = v; continue;
        }
        p++; if (b == 12) { if (p < end) p++; sp = 0; continue; }
        if (b == 19 && sp > 0) *subrs_off = (unsigned)stack[sp-1];
        sp = 0;
    }
}
typedef struct { cff_font_t *cf; int depth; int nstems; unsigned nstems_stack; } cs_state_t;
static void cff_cs_run(res_font_t *f, cff_font_t *cf, const unsigned char *cs, unsigned len, path_t *path, float *cx, float *cy, float sx, float sy, float *startx, float *starty, int *has_start, int depth, float *width_out)
{
    const unsigned char *p = cs, *end = cs + len;
    float st[48]; int sp = 0; int nstems = 0;
    (void)width_out;
    while (p < end) {
        unsigned b = *p;
        if ((b >= 32 && b <= 246) || b == 28 || b == 29 || b == 30 || b == 255) {
            float v = 0; dict_num(&p, end, &v);
            if (sp < 48) st[sp++] = v;
            continue;
        }
        p++;
        switch (b) {
        case 1: case 3: case 18: case 23:
            if (sp & 1) { /* width */ }
            nstems += sp / 2; sp = 0; break;
        case 4: if (sp >= 1) { *cy += st[sp-1]; } sp = 0; if (!*has_start) { *startx = *cx; *starty = *cy; *has_start = 1; } else path_add(path, *cx, *cy, *startx, *starty); break;
        case 21: if (sp >= 2) { *cx += st[sp-2]; *cy += st[sp-1]; } sp = 0; if (!*has_start) { *startx=*cx; *starty=*cy; *has_start=1; } else path_add(path, *cx, *cy, *startx, *starty); break;
        case 22: if (sp >= 1) { *cx += st[sp-1]; } sp = 0; if (!*has_start) { *startx=*cx; *starty=*cy; *has_start=1; } else path_add(path, *cx, *cy, *startx, *starty); break;
        case 5: { int i; for (i=0; i+1<sp; i+=2) { float nx=*cx+st[i], ny=*cy+st[i+1]; path_add(path,*cx,*cy,nx,ny); *cx=nx; *cy=ny; } sp=0; break; }
        case 6: { int i; float *vx = cx, *vy = cy; int horiz = 1; for (i=0; i<sp; i++) { if (horiz) *vx += st[i]; else *vy += st[i]; path_add(path,*cx,*cy,*cx+(horiz?0:0),*cy); /* fixed below */ horiz = !horiz; } sp=0; break; }
        case 7: { int i; int vert = 1; for (i=0; i<sp; i++) { float nx=*cx, ny=*cy; if (vert) ny += st[i]; else nx += st[i]; path_add(path,*cx,*cy,nx,ny); *cx=nx; *cy=ny; vert=!vert; } sp=0; break; }
        case 8: { int i; for (i=0; i+5<sp; i+=6) { float x1=*cx+st[i], y1=*cy+st[i+1], x2=x1+st[i+2], y2=y1+st[i+3], x3=x2+st[i+4], y3=y2+st[i+5]; path_cubic(path,*cx,*cy,x1,y1,x2,y2,x3,y3); *cx=x3; *cy=y3; } sp=0; break; }
        case 24: { int i=0; for (; i+5<sp-2; i+=6) { float x1=*cx+st[i], y1=*cy+st[i+1], x2=x1+st[i+2], y2=y1+st[i+3], x3=x2+st[i+4], y3=y2+st[i+5]; path_cubic(path,*cx,*cy,x1,y1,x2,y2,x3,y3); *cx=x3; *cy=y3; } if (i+1<sp) { float nx=*cx+st[i], ny=*cy+st[i+1]; path_add(path,*cx,*cy,nx,ny); *cx=nx; *cy=ny; } sp=0; break; }
        case 25: { int i=0; for (; i+1<sp-6; i+=2) { float nx=*cx+st[i], ny=*cy+st[i+1]; path_add(path,*cx,*cy,nx,ny); *cx=nx; *cy=ny; } if (i+5<sp) { float x1=*cx+st[i], y1=*cy+st[i+1], x2=x1+st[i+2], y2=y1+st[i+3], x3=x2+st[i+4], y3=y2+st[i+5]; path_cubic(path,*cx,*cy,x1,y1,x2,y2,x3,y3); *cx=x3; *cy=y3; } sp=0; break; }
        case 26: { int i=0; float dx=0; if ((sp & 1)==0) { /* optional dx? */ } if (sp % 1) {} /* simplified */ for (i=0; i+3<sp; i+=4) { float x1=*cx+st[i], y1=*cy, x2=x1+st[i+1], y2=y1+st[i+2], x3=x2, y3=y2+st[i+3]; path_cubic(path,*cx,*cy,x1,y1,x2,y2,x3,y3); *cx=x3; *cy=y3; } (void)dx; sp=0; break; }
        case 27: { int i; for (i=0; i+3<sp; i+=4) { float x1=*cx, y1=*cy+st[i], x2=x1+st[i+1], y2=y1+st[i+2], x3=x2+st[i+3], y3=y2; path_cubic(path,*cx,*cy,x1,y1,x2,y2,x3,y3); *cx=x3; *cy=y3; } sp=0; break; }
        case 30: case 31: { int i=0; int horiz = (b == 31); while (i + 3 < sp) { float x1,y1,x2,y2,x3,y3; if (horiz) { x1=*cx+st[i]; y1=*cy; x2=x1+st[i+1]; y2=y1+st[i+2]; if (i+5<sp) { x3=x2+st[i+5]; y3=y2+st[i+3]; } else { x3=x2; y3=y2+st[i+3]; } } else { x1=*cx; y1=*cy+st[i]; x2=x1+st[i+1]; y2=y1+st[i+2]; if (i+5<sp) { x3=x2+st[i+3]; y3=y2+st[i+5]; } else { x3=x2+st[i+3]; y3=y2; } } path_cubic(path,*cx,*cy,x1,y1,x2,y2,x3,y3); *cx=x3; *cy=y3; i += (i+5<sp)?6:4; horiz = !horiz; } sp=0; break; }
        case 10: case 29: {
            int idx = 0; const unsigned char *sp2; unsigned sl;
            if (sp > 0) idx = (int)st[--sp];
            if (b == 10) { int bias = cf->lsubr.count < 1240 ? 107 : (cf->lsubr.count < 33900 ? 1131 : 32768); idx += bias; if (cff_item(f->cff, f->cff_len, &cf->lsubr, (unsigned)idx, &sp2, &sl) && depth < 12) cff_cs_run(f, cf, sp2, sl, path, cx, cy, sx, sy, startx, starty, has_start, depth+1, width_out); }
            else { int bias = cf->gsubr.count < 1240 ? 107 : (cf->gsubr.count < 33900 ? 1131 : 32768); idx += bias; if (cff_item(f->cff, f->cff_len, &cf->gsubr, (unsigned)idx, &sp2, &sl) && depth < 12) cff_cs_run(f, cf, sp2, sl, path, cx, cy, sx, sy, startx, starty, has_start, depth+1, width_out); }
            break;
        }
        case 11: return;
        case 14: sp=0; if (*has_start) { path_add(path, *cx, *cy, *startx, *starty); *has_start=0; } break;
        case 19: case 20:
            if (sp & 1) sp--;
            nstems += sp / 2; sp = 0;
            { unsigned bytes = (unsigned)((nstems + 7) / 8); p += bytes; if (p > end) p = end; }
            break;
        case 12:
            if (p < end) { unsigned e = *p++; (void)e; sp = 0; }
            break;
        default: sp = 0; break;
        }
        (void)nstems; (void)sx; (void)sy;
    }
    if (*has_start) { path_add(path, *cx, *cy, *startx, *starty); *has_start = 0; }
}
static int cff_glyph_path(res_font_t *f, int gid, path_t *p)
{
    const unsigned char *base = f->cff; unsigned size = f->cff_len, hdr, off;
    cff_idx_t name, top, str, gsubr, csidx, lsubr; unsigned cs_off=0, ps=0, po=0, so=0;
    const unsigned char *td; unsigned tdl; float cx=0, cy=0, sx=0, sy=0; int hs=0;
    if (!base || size < 4) return 0;
    hdr = base[2];
    if (!cff_index(base, size, hdr, &name)) return 0;
    off = name.data_off + (name.count ? cff_off(&name, name.count) - 1 : 0);
    if (!cff_index(base, size, off, &top)) return 0;
    off = top.data_off + (top.count ? cff_off(&top, top.count) - 1 : 0);
    if (!cff_index(base, size, off, &str)) return 0;
    off = str.data_off + (str.count ? cff_off(&str, str.count) - 1 : 0);
    if (!cff_index(base, size, off, &gsubr)) return 0;
    if (!cff_item(base, size, &top, 0, &td, &tdl)) return 0;
    cff_parse_dict(td, tdl, &cs_off, &ps, &po, &so);
    if (!cs_off || !cff_index(base, size, cs_off, &csidx)) return 0;
    if (ps && po) {
        cff_parse_priv_subrs(f, ps, po, &so);
        if (so) cff_index(base, size, po + so, &lsubr);
    }
    {
        const unsigned char *cs; unsigned cl;
        if (!cff_item(base, size, &csidx, (unsigned)gid, &cs, &cl)) return 0;
        {
            cff_font_t cf; cf.data=base; cf.size=size; cf.gsubr=gsubr; cf.lsubr=lsubr; cf.charstr=csidx; cf.is_cid=0;
            cff_cs_run(f, &cf, cs, cl, p, &cx, &cy, 1, 1, &sx, &sy, &hs, 0, 0);
        }
    }
    return 1;
}

/* ------------------------------ Загрузка ------------------------------ */
res_font_t *res_font_load_mem(const unsigned char *data, unsigned size)
{
    res_font_t *f;
    const unsigned char *t; unsigned l;
    if (!data || size < 12) return 0;
    f = (res_font_t *)delta_alloc((unsigned)sizeof(*f));
    if (!f) return 0;
    mzero(f, sizeof(*f));
    f->data = (unsigned char *)delta_alloc(size);
    if (!f->data) { delta_free(f); return 0; }
    mcopy(f->data, data, size); f->size = size;
    t = find_table(f, "head", &l);
    f->upem = t ? rd16(t + 18) : 1000;
    if (!f->upem) f->upem = 1000;
    f->loca_fmt = t && l > 50 ? rd16s(t + 50) : 0;
    t = find_table(f, "maxp", &l);
    f->nglyphs = t && l >= 6 ? rd16(t + 4) : 0;
    t = find_table(f, "hhea", &l);
    if (t && l >= 36) { f->ascender = rd16s(t + 4); f->descender = rd16s(t + 6); f->hmetrics = rd16(t + 34); }
    else { f->ascender = (int)f->upem * 4 / 5; f->descender = -(int)f->upem / 5; }
    f->cmap = find_table(f, "cmap", &f->cmap_len);
    f->loca = find_table(f, "loca", &f->loca_len);
    f->glyf = find_table(f, "glyf", &f->glyf_len);
    f->hmtx = find_table(f, "hmtx", &f->hmtx_len);
    f->cff = find_table(f, "CFF ", &f->cff_len);
    if (!f->cmap || (!f->glyf && !f->cff)) { delta_free(f->data); delta_free(f); return 0; }
    return f;
}
res_font_t *res_font_load(const char *path)
{
    unsigned sz = 0, got = 0; int dir = 0; unsigned char *buf; res_font_t *f;
    if (!path || !fs_stat(path, &sz, &dir) || dir || sz < 12 || sz > 8u * 1024u * 1024u) return 0;
    buf = (unsigned char *)delta_alloc(sz);
    if (!buf) return 0;
    if (!fs_file_read(path, buf, sz, &got) || got != sz) { delta_free(buf); return 0; }
    f = res_font_load_mem(buf, sz);
    delta_free(buf);
    return f;
}
void res_font_free(res_font_t *f)
{
    if (!f) return;
    if (f->data) delta_free(f->data);
    delta_free(f);
}
int res_font_glyph(res_font_t *f, uint32_t cp, int px, unsigned char *alpha, int *out_w, int *out_h, int *advance, int *bear_x, int *bear_y)
{
    static path_t path; mat_t m; int gid; float minx=0,miny=0,maxx=0,maxy=0; int i, w, h, x, y;
    if (!f || !alpha || px < 6 || px > 64) return 0;
    gid = font_gid(f, cp);
    if (!gid) return 0;
    path.n = 0; path.overflow = 0;
    mat_identity(&m);
    if (f->glyf) tt_glyph_path(f, gid, &path, &m, 0);
    else if (f->cff) cff_glyph_path(f, gid, &path);
    if (path.n <= 0) { if (out_w) *out_w=0; if (out_h) *out_h=0; if (advance) *advance=(int)((long)font_advance_units(f,gid)*px/(int)f->upem); return 1; }
    minx = maxx = path.s[0].x0; miny = maxy = path.s[0].y0;
    for (i = 0; i < path.n; i++) {
        float xs[2] = { path.s[i].x0, path.s[i].x1 }, ys[2] = { path.s[i].y0, path.s[i].y1 }; int k;
        for (k = 0; k < 2; k++) { if (xs[k]<minx) minx=xs[k]; if (xs[k]>maxx) maxx=xs[k]; if (ys[k]<miny) miny=ys[k]; if (ys[k]>maxy) maxy=ys[k]; }
    }
    {
        float s = (float)px / (float)f->upem;
        float asc = (float)f->ascender * s;
        int left = (int)(minx * s) - 1, right = (int)(maxx * s) + 2;
        int top = (int)(asc - maxy * s) - 1, bottom = (int)(asc - miny * s) + 2;
        w = right - left; h = bottom - top;
        if (w < 1) w = 1; if (h < 1) h = 1;
        if (w > MAX_W) { left = (int)(minx*s); w = MAX_W; }
        if (h > MAX_H) { top = (int)(asc - maxy*s); h = MAX_H; }
        if (w > MAX_W || h > MAX_H) return 0;
        mzero(alpha, (unsigned)(w * h));
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            int sy, sx, cov = 0;
            for (sy = 0; sy < 4; sy++) for (sx = 0; sx < 4; sx++) {
                float fx = ((float)x + ((float)sx + 0.5f) / 4.0f + (float)left) / s;
                float fy = asc - ((float)y + ((float)sy + 0.5f) / 4.0f + (float)top);
                float fy_u = fy / s;
                int wn = 0;
                for (i = 0; i < path.n; i++) {
                    float x0 = path.s[i].x0, y0 = path.s[i].y0, x1 = path.s[i].x1, y1 = path.s[i].y1;
                    if (y0 <= fy_u && y1 > fy_u) {
                        float cross = (x1 - x0) * (fy_u - y0) - (fx - x0) * (y1 - y0);
                        if (cross > 0) wn++;
                    } else if (y1 <= fy_u && y0 > fy_u) {
                        float cross = (x1 - x0) * (fy_u - y0) - (fx - x0) * (y1 - y0);
                        if (cross < 0) wn--;
                    }
                }
                if (wn != 0) cov++;
            }
            alpha[y * w + x] = (unsigned char)(cov * 255 / 16);
        }
        if (out_w) *out_w = w; if (out_h) *out_h = h;
        if (advance) *advance = (int)((long)font_advance_units(f, gid) * px / (int)f->upem);
        if (bear_x) *bear_x = left; if (bear_y) *bear_y = top;
    }
    return 1;
}

/* ClearType-растеризация: 3 горизонтальных субпиксельных сэмпла на
 * пиксель (R/G/B) и 4 вертикальных (сглаживание по вертикали). */
int res_font_glyph_lcd(res_font_t *f, uint32_t cp, int px, unsigned char *rgb,
                       int *out_w, int *out_h, int *advance,
                       int *bear_x, int *bear_y)
{
    static path_t path; mat_t m; int gid; float minx=0,miny=0,maxx=0,maxy=0; int i, w, h, x, y;
    if (!f || !rgb || px < 6 || px > 64) return 0;
    gid = font_gid(f, cp);
    if (!gid) return 0;
    path.n = 0; path.overflow = 0;
    mat_identity(&m);
    if (f->glyf) tt_glyph_path(f, gid, &path, &m, 0);
    else if (f->cff) cff_glyph_path(f, gid, &path);
    if (path.n <= 0) {
        if (out_w) *out_w=0; if (out_h) *out_h=0;
        if (advance) *advance=(int)((long)font_advance_units(f,gid)*px/(int)f->upem);
        return 1;
    }
    minx = maxx = path.s[0].x0; miny = maxy = path.s[0].y0;
    for (i = 0; i < path.n; i++) {
        float xs[2] = { path.s[i].x0, path.s[i].x1 }, ys[2] = { path.s[i].y0, path.s[i].y1 }; int k;
        for (k = 0; k < 2; k++) {
            if (xs[k]<minx) minx=xs[k]; if (xs[k]>maxx) maxx=xs[k];
            if (ys[k]<miny) miny=ys[k]; if (ys[k]>maxy) maxy=ys[k];
        }
    }
    {
        float s = (float)px / (float)f->upem;
        float asc = (float)f->ascender * s;
        int left = (int)(minx * s) - 1, right = (int)(maxx * s) + 2;
        int top = (int)(asc - maxy * s) - 1, bottom = (int)(asc - miny * s) + 2;
        w = right - left; h = bottom - top;
        if (w < 1) w = 1; if (h < 1) h = 1;
        if (w > MAX_W) { left = (int)(minx*s); w = MAX_W; }
        if (h > MAX_H) { top = (int)(asc - maxy*s); h = MAX_H; }
        if (w > MAX_W || h > MAX_H) return 0;
        mzero(rgb, (unsigned)(w * h * 3));
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            int ch, sy, cov[3] = {0,0,0};
            for (sy = 0; sy < 3; sy++) {
                for (ch = 0; ch < 3; ch++) {
                    float fx = ((float)x + ((float)ch + 0.5f)/3.0f + (float)left) / s;
                    float fy_u = asc - ((float)y + ((float)sy + 0.5f)/3.0f + (float)top);
                    fy_u /= s;
                    int wn = 0;
                    for (i = 0; i < path.n; i++) {
                        float x0 = path.s[i].x0, y0 = path.s[i].y0, x1 = path.s[i].x1, y1 = path.s[i].y1;
                        if (y0 <= fy_u && y1 > fy_u) {
                            float cross = (x1 - x0) * (fy_u - y0) - (fx - x0) * (y1 - y0);
                            if (cross > 0) wn++;
                        } else if (y1 <= fy_u && y0 > fy_u) {
                            float cross = (x1 - x0) * (fy_u - y0) - (fx - x0) * (y1 - y0);
                            if (cross < 0) wn--;
                        }
                    }
                    if (wn != 0) cov[ch]++;
                }
            }
            rgb[(y * w + x) * 3 + 0] = (unsigned char)(cov[0] * 255 / 3);
            rgb[(y * w + x) * 3 + 1] = (unsigned char)(cov[1] * 255 / 3);
            rgb[(y * w + x) * 3 + 2] = (unsigned char)(cov[2] * 255 / 3);
        }
        if (out_w) *out_w = w; if (out_h) *out_h = h;
        if (advance) *advance = (int)((long)font_advance_units(f, gid) * px / (int)f->upem);
        if (bear_x) *bear_x = left; if (bear_y) *bear_y = top;
    }
    return 1;
}
