/* res_codecs.c — растровые декодеры менеджера ресурсов DeltaOS:
 * PNG (inflate + фильтры, color types 0/2/3/4/6), baseline JPEG,
 * ICO/CUR (BMP DIB и встроенный PNG), простой SVG (rect). */
#include "libdelta.h"
#include "resources.h"
#include "delta_media_decoder.h"

static int memcmp_p(const void *a, const void *b, unsigned n);
static unsigned rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned rd32(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1]<<8) | ((unsigned)p[2]<<16) | ((unsigned)p[3]<<24); }
static unsigned be16(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
static unsigned be32(const unsigned char *p) { return ((unsigned)p[0]<<24) | ((unsigned)p[1]<<16) | ((unsigned)p[2]<<8) | p[3]; }
static void *memset_p(void *d, int v, unsigned n) { unsigned char *p = (unsigned char *)d; while (n--) *p++ = (unsigned char)v; return d; }
static void *memcpy_p(void *d, const void *s, unsigned n) { unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }
static int alloc_image(res_image_t *out, int w, int h)
{
    uint64_t total;
    unsigned n;
    if (!out || w <= 0 || h <= 0) return 0;
    total = (uint64_t)(unsigned)w * (uint64_t)(unsigned)h * 4u;
    if (total > 0xFFFFFFFFu) return 0;
    n = (unsigned)total;
    out->pixels = (uint32_t *)delta_alloc(n);
    if (!out->pixels) return 0;
    out->width = w; out->height = h; out->hot_x = 0; out->hot_y = 0;
    out->is_animated = 0; out->frame_count = 0; out->frame_index = 0;
    out->frame_delay_ms = 0; out->frame_last_ms = 0; out->anim_pixels = 0;
    return 1;
}
void res_free_image(res_image_t *img)
{
    if (!img) return;
    if (img->anim_pixels) delta_free(img->anim_pixels);
    else if (img->pixels) delta_free(img->pixels);
    img->pixels = 0; img->anim_pixels = 0;
    img->width = 0; img->height = 0;
    img->is_animated = 0; img->frame_count = 0; img->frame_index = 0;
    img->frame_delay_ms = 0; img->frame_last_ms = 0;
}
static int read_file_all(const char *path, unsigned char **buf, unsigned *size, unsigned limit)
{
    unsigned sz = 0, got = 0; int is_dir = 0;
    unsigned char *b;
    if (!path || !buf || !size) return 0;
    if (!fs_stat(path, &sz, &is_dir) || is_dir || sz == 0 || sz > limit) return 0;
    b = (unsigned char *)delta_alloc(sz);
    if (!b) return 0;
    if (!fs_file_read(path, b, sz, &got) || got != sz) { delta_free(b); return 0; }
    *buf = b; *size = sz; return 1;
}

/* ------------------------- PNG / zlib inflate ------------------------- */
typedef struct { const unsigned char *s; unsigned n, pos; unsigned bitbuf; int bitcnt; } bitr_t;
static int br_bit(bitr_t *b)
{
    int v;
    if (b->bitcnt == 0) {
        if (b->pos >= b->n) return -1;
        b->bitbuf = b->s[b->pos++]; b->bitcnt = 8;
    }
    v = (int)(b->bitbuf & 1u); b->bitbuf >>= 1; b->bitcnt--; return v;
}
static int br_bits(bitr_t *b, int n)
{
    unsigned v = 0; int i;
    for (i = 0; i < n; i++) { int x = br_bit(b); if (x < 0) return -1; v |= ((unsigned)x << i); }
    return (int)v;
}
static void br_align(bitr_t *b) { b->bitcnt = 0; }
typedef struct { unsigned short count[16]; unsigned short sym[288]; } huff_t;
static int huff_build(huff_t *h, const unsigned char *lens, int n)
{
    unsigned short offs[16]; int i, len, total = 0;
    for (i = 0; i < 16; i++) h->count[i] = 0;
    for (i = 0; i < n; i++) { if (lens[i] > 15) return 0; h->count[lens[i]]++; }
    h->count[0] = 0;
    for (i = 1; i < 16; i++) { offs[i] = (unsigned short)total; total += h->count[i]; }
    if (total > 288) return 0;
    for (i = 0; i < n; i++) if (lens[i]) h->sym[offs[lens[i]]++] = (unsigned short)i;
    return 1;
}
static int huff_decode(bitr_t *b, const huff_t *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len <= 15; len++) {
        int bit = br_bit(b); int count;
        if (bit < 0) return -1;
        code |= bit;
        count = h->count[len];
        if (code - first < count) return h->sym[index + (code - first)];
        index += count; first = (first + count) << 1; code <<= 1;
    }
    return -1;
}
static int inflate_zlib(const unsigned char *src, unsigned n, unsigned char *dst, unsigned cap, unsigned *outlen)
{
    bitr_t b; unsigned char *dyn = 0; unsigned dpos = 0; int final = 0;
    static const unsigned short lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const unsigned char lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const unsigned short db[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const unsigned char dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    if (n < 2 || !src || !dst) return 0;
    if (((src[0] & 15) != 8) || ((src[0] >> 4) > 7) || ((src[1] & 0x20) != 0)) return 0;
    b.s = src + 2; b.n = n - 2; b.pos = 0; b.bitbuf = 0; b.bitcnt = 0;
    while (!final) {
        int type, x;
        final = br_bit(&b); type = br_bits(&b, 2);
        if (final < 0 || type < 0) break;
        if (type == 0) {
            unsigned len, nlen;
            br_align(&b);
            if (b.pos + 4 > b.n) break;
            len = rd16(b.s + b.pos); nlen = rd16(b.s + b.pos + 2); b.pos += 4;
            if ((len ^ 0xFFFFu) != nlen || b.pos + len > b.n) break;
            if (dpos + len > cap) break;
            memcpy_p(dst + dpos, b.s + b.pos, len); dpos += len; b.pos += len;
        } else {
            huff_t lit, dist; int i; unsigned lens[288+32]; unsigned nlen, ndist, ncode;
            static const unsigned char order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            if (type == 1) {
                for (i = 0; i <= 143; i++) lens[i] = 8;
                for (; i <= 255; i++) lens[i] = 9;
                for (; i <= 279; i++) lens[i] = 7;
                for (; i <= 287; i++) lens[i] = 8;
                for (i = 0; i < 32; i++) lens[288+i] = 5;
                nlen = 288; ndist = 32;
            } else {
                unsigned char clen[19]; huff_t ch; int total = 0;
                nlen = (unsigned)br_bits(&b, 5) + 257; ndist = (unsigned)br_bits(&b, 5) + 1;
                ncode = (unsigned)br_bits(&b, 4) + 4;
                if (nlen > 286 || ndist > 30) break;
                for (i = 0; i < 19; i++) clen[i] = 0;
                for (i = 0; i < (int)ncode; i++) clen[order[i]] = (unsigned char)br_bits(&b, 3);
                if (!huff_build(&ch, clen, 19)) break;
                while (total < (int)(nlen + ndist)) {
                    int c = huff_decode(&b, &ch); unsigned rep = 0; int val = 0;
                    if (c < 0) { total = -1; break; }
                    if (c < 16) { lens[total++] = (unsigned)c; continue; }
                    if (c == 16) { if (total == 0) { total = -1; break; } val = (int)lens[total-1]; rep = (unsigned)br_bits(&b, 2) + 3; }
                    else if (c == 17) rep = (unsigned)br_bits(&b, 3) + 3;
                    else if (c == 18) rep = (unsigned)br_bits(&b, 7) + 11;
                    if (total + (int)rep > (int)(nlen + ndist)) { total = -1; break; }
                    while (rep--) lens[total++] = (unsigned)val;
                }
                if (total < 0) break;
            }
            {
                unsigned char ll[288], dl[32];
                for (i = 0; i < (int)nlen; i++) ll[i] = (unsigned char)lens[i];
                for (i = 0; i < (int)ndist; i++) dl[i] = (unsigned char)lens[nlen + i];
                if (!huff_build(&lit, ll, (int)nlen) || !huff_build(&dist, dl, (int)ndist)) break;
            }
            for (;;) {
                int s = huff_decode(&b, &lit);
                if (s < 0) { dpos = cap + 1u; break; }
                if (s < 256) {
                    if (dpos >= cap) { dpos = cap + 1u; break; }
                    dst[dpos++] = (unsigned char)s;
                } else if (s == 256) break;
                else {
                    int li = s - 257, di, length, distance;
                    if (li < 0 || li >= 29) { dpos = cap + 1u; break; }
                    x = br_bits(&b, lext[li]); if (x < 0) { dpos = cap + 1u; break; }
                    length = lbase[li] + x;
                    di = huff_decode(&b, &dist); if (di < 0 || di >= 30) { dpos = cap + 1u; break; }
                    x = br_bits(&b, dext[di]); if (x < 0) { dpos = cap + 1u; break; }
                    distance = db[di] + x;
                    if ((unsigned)distance > dpos || dpos + (unsigned)length > cap) { dpos = cap + 1u; break; }
                    while (length--) { dst[dpos] = dst[dpos - (unsigned)distance]; dpos++; }
                }
            }
            if (dpos > cap) break;
        }
    }
    if (dyn) delta_free(dyn);
    *outlen = dpos; return dpos <= cap;
}
static int png_decode_mem(const unsigned char *data, unsigned size, res_image_t *out)
{
    unsigned pos = 8, w = 0, h = 0, depth = 0, ctype = 0, interlace = 0;
    unsigned char palette[256*3]; unsigned pal_n = 0;
    unsigned char trns[256]; unsigned trns_n = 0;
    unsigned char *idat = 0; unsigned idat_len = 0, idat_cap = 0;
    unsigned char *raw = 0; unsigned raw_len = 0;
    unsigned channels, rowbytes, y, x, bpp, pass;
    static const unsigned char sig[8] = {137,80,78,71,13,10,26,10};
    if (!data || size < 8 || memcmp_p(data, sig, 8) != 0) return 0;
    if (memcmp_p(data, sig, 8) != 0) return 0;
    while (pos + 12 <= size) {
        unsigned len = be32(data + pos), off = pos + 8;
        const unsigned char *type = data + pos + 4;
        if (off + len + 4 > size) { if (idat) delta_free(idat); return 0; }
        if (type[0]=='I'&&type[1]=='H'&&type[2]=='D'&&type[3]=='R') {
            if (len < 13) { if (idat) delta_free(idat); return 0; }
            w = be32(data+off); h = be32(data+off+4); depth = data[off+8];
            ctype = data[off+9]; interlace = data[off+12];
        } else if (type[0]=='P'&&type[1]=='L'&&type[2]=='T'&&type[3]=='E') {
            pal_n = len / 3; if (pal_n > 256) pal_n = 256;
            if (len >= 3) memcpy_p(palette, data + off, pal_n * 3);
        } else if (type[0]=='t'&&type[1]=='R'&&type[2]=='N'&&type[3]=='S') {
            trns_n = len; if (trns_n > 256) trns_n = 256;
            if (len) memcpy_p(trns, data + off, trns_n);
        } else if (type[0]=='I'&&type[1]=='D'&&type[2]=='A'&&type[3]=='T') {
            if (idat_len + len > idat_cap) {
                unsigned nc = (idat_len + len + 4095u) & ~4095u;
                unsigned char *nb = (unsigned char *)delta_alloc(nc);
                if (!nb) { if (idat) delta_free(idat); return 0; }
                if (idat) { memcpy_p(nb, idat, idat_len); delta_free(idat); }
                idat = nb; idat_cap = nc;
            }
            memcpy_p(idat + idat_len, data + off, len); idat_len += len;
        } else if (type[0]=='I'&&type[1]=='E'&&type[2]=='N'&&type[3]=='D') break;
        pos += 12 + len;
    }
    if (!idat || !w || !h || interlace != 0 ||
        (uint64_t)w * (uint64_t)h > 0x10000000ull) {
        if (idat) delta_free(idat); return 0;
    }
    if (depth != 8 && depth != 16 && depth != 1 && depth != 2 && depth != 4) { delta_free(idat); return 0; }
    if (ctype == 2) channels = 3; else if (ctype == 6) channels = 4; else if (ctype == 4) channels = 2;
    else if (ctype == 0) channels = 1; else if (ctype == 3) channels = 1; else { delta_free(idat); return 0; }
    bpp = (depth == 16) ? channels * 2u : channels;
    rowbytes = (w * (depth == 16 ? channels * 16u : channels * depth) + 7u) / 8u;
    if (depth == 16) rowbytes = w * channels * 2u;
    {
        uint64_t cap64 = (uint64_t)(rowbytes + 1u) * (uint64_t)h;
        unsigned cap;
        if (cap64 > 0x7FFFFFFFu) { delta_free(idat); return 0; }
        cap = (unsigned)cap64;
        raw = (unsigned char *)delta_alloc(cap);
        if (!raw || !inflate_zlib(idat, idat_len, raw, cap, &raw_len) || raw_len < cap) {
            if (raw) delta_free(raw); delta_free(idat); return 0;
        }
    }
    delta_free(idat);
    /* unfilter */
    for (y = 0; y < h; y++) {
        unsigned char *row = raw + y * (rowbytes + 1u);
        unsigned ftype = row[0];
        unsigned char *cur = row + 1;
        unsigned i;
        for (i = 0; i < rowbytes; i++) {
            int a = i >= bpp ? cur[i - bpp] : 0;
            int b = y > 0 ? raw[(y - 1) * (rowbytes + 1u) + 1u + i] : 0;
            int c = (y > 0 && i >= bpp) ? raw[(y - 1) * (rowbytes + 1u) + 1u + i - bpp] : 0;
            int v = cur[i];
            if (ftype == 1) v += a;
            else if (ftype == 2) v += b;
            else if (ftype == 3) v += (a + b) / 2;
            else if (ftype == 4) { int p = a + b - c, pa = p > a ? p-a : a-p, pb = p > b ? p-b : b-p, pc = p > c ? p-c : c-p; v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c); }
            cur[i] = (unsigned char)v;
        }
    }
    if (!alloc_image(out, (int)w, (int)h)) { delta_free(raw); return 0; }
    for (y = 0; y < h; y++) {
        const unsigned char *row = raw + y * (rowbytes + 1u) + 1u;
        for (x = 0; x < w; x++) {
            unsigned r = 0, g = 0, b = 0, a = 255;
            if (ctype == 3) {
                unsigned idx;
                if (depth == 8) idx = row[x];
                else { unsigned per = 8 / depth; unsigned byte = row[x / per]; unsigned shift = 8 - depth * ((x % per) + 1); idx = (byte >> shift) & ((1u << depth) - 1u); }
                if (idx < pal_n) { r = palette[idx*3]; g = palette[idx*3+1]; b = palette[idx*3+2]; }
                if (idx < trns_n) a = trns[idx];
            } else if (ctype == 0) {
                if (depth == 8) r = g = b = row[x];
                else if (depth == 16) r = g = b = row[x*2];
                else { unsigned per = 8 / depth; unsigned byte = row[x / per]; unsigned shift = 8 - depth * ((x % per) + 1); unsigned v = (byte >> shift) & ((1u << depth) - 1u); v = v * 255u / ((1u << depth) - 1u); r = g = b = v; }
            } else {
                unsigned step = (depth == 16) ? 2u : 1u;
                unsigned base = x * channels * step;
                r = row[base]; g = row[base + step]; b = row[base + 2u*step];
                if (channels == 4) a = row[base + 3u*step];
                else if (channels == 2) a = row[base + step];
                if (ctype == 0 && channels == 2) { r = g = b = row[base]; }
            }
            out->pixels[y * w + x] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        }
    }
    delta_free(raw);
    return 1;
}

static int memcmp_p(const void *a, const void *b, unsigned n)
{
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    while (n--) { if (*x != *y) return 1; x++; y++; }
    return 0;
}

/* --------------------------- baseline JPEG --------------------------- */
typedef struct { const unsigned char *d; unsigned n, pos; unsigned bb; int bc; } jbits_t;
static int jb_byte(jbits_t *b)
{
    while (b->pos < b->n) {
        unsigned v = b->d[b->pos++];
        if (v == 0xFF) {
            if (b->pos >= b->n) return -1;
            if (b->d[b->pos] == 0x00) { b->pos++; return 0xFF; }
            b->pos--;
            return -1;
        }
        return (int)v;
    }
    return -1;
}
static int jb_bits(jbits_t *b, int n)
{
    unsigned v = 0; int i;
    for (i = 0; i < n; i++) {
        if (b->bc == 0) {
            int c = jb_byte(b); if (c < 0) return -1;
            b->bb = (unsigned)c; b->bc = 8;
        }
        v = (v << 1) | ((b->bb >> (b->bc - 1)) & 1u);
        b->bc--;
    }
    return (int)v;
}
typedef struct { unsigned short count[17]; unsigned char sym[256]; } jhuff_t;
static int jhuff_build(jhuff_t *h, const unsigned char *cnt, const unsigned char *sym)
{
    int i, n = 0;
    for (i = 0; i < 16; i++) { h->count[i+1] = cnt[i]; n += cnt[i]; }
    h->count[0] = 0;
    if (n > 256) return 0;
    for (i = 0; i < n; i++) h->sym[i] = sym[i];
    return 1;
}
static int jhuff_dec(jbits_t *b, const jhuff_t *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len <= 16; len++) {
        int bit = jb_bits(b, 1), cnt;
        if (bit < 0) return -1;
        code = (code << 1) | bit;
        cnt = h->count[len];
        if (code - first < cnt) return h->sym[index + (code - first)];
        index += cnt; first = (first + cnt) << 1;
    }
    return -1;
}
static int jextend(int v, int t)
{
    if (t <= 0) return 0;
    if (v < (1 << (t - 1))) v -= (1 << t) - 1;
    return v;
}
static float jcosf(float x)
{
    const float pi = 3.14159265358979323846f;
    float term = 1.0f, sum = 1.0f; int i;
    while (x > pi) x -= 2.0f * pi;
    while (x < -pi) x += 2.0f * pi;
    for (i = 1; i < 12; i++) {
        term *= -x * x / (float)((2*i - 1) * (2*i));
        sum += term;
    }
    return sum;
}
static void jpeg_idct(const int *in, unsigned char *out, int stride)
{
    static float c[8][8]; static int ready = 0;
    float tmp[8][8]; int u, v, x, y;
    const float inv4 = 0.25f, is2 = 0.70710678118f;
    if (!ready) {
        for (u = 0; u < 8; u++) for (x = 0; x < 8; x++)
            c[u][x] = (u == 0 ? is2 : 1.0f) * jcosf((float)((2*x + 1) * u) * 3.14159265358979323846f / 16.0f);
        ready = 1;
    }
    for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) {
        float s = 0.0f;
        for (u = 0; u < 8; u++) s += in[y*8+u] * c[u][x];
        tmp[y][x] = s;
    }
    for (x = 0; x < 8; x++) for (y = 0; y < 8; y++) {
        float s = 0.0f; int vy;
        for (v = 0; v < 8; v++) s += tmp[v][x] * c[v][y];
        s = s * inv4 + 128.0f;
        vy = (int)s; if (vy < 0) vy = 0; if (vy > 255) vy = 255;
        out[y * stride + x] = (unsigned char)vy;
    }
}
typedef struct { int id, h, v, tq, dc, ac, pred, pw, ph; unsigned char *plane; } jcomp_t;
static int jpeg_decode_mem(const unsigned char *data, unsigned size, res_image_t *out)
{
    static const unsigned char zz[64] = {
        0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,
        21,28,35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,
        61,54,47,55,62,63
    };
    unsigned pos = 2, w = 0, h = 0, ncomp = 0, i, j;
    jcomp_t comp[4]; unsigned short qt[4][64]; jhuff_t hdc[4], hac[4];
    unsigned char dc_cnt[4][16], ac_cnt[4][16], dc_sym[4][256], ac_sym[4][256];
    int have_dc[4] = {0,0,0,0}, have_ac[4] = {0,0,0,0};
    int mx = 0, my = 0, mcu_cols, mcu_rows, mcux, mcuy;
    if (!data || size < 4 || data[0] != 0xFF || data[1] != 0xD8) return 0;
    memset_p(comp, 0, (unsigned)sizeof(comp));
    memset_p(have_dc, 0, sizeof(have_dc)); memset_p(have_ac, 0, sizeof(have_ac));
    memset_p(qt, 0, sizeof(qt));
    while (pos + 1 < size) {
        unsigned marker, seglen;
        if (data[pos] != 0xFF) { pos++; continue; }
        while (pos < size && data[pos] == 0xFF) pos++;
        if (pos >= size) break;
        marker = data[pos++];
        if (marker == 0xD8 || marker == 0xD9) { if (marker == 0xD9) break; continue; }
        if (pos + 2 > size) break;
        seglen = be16(data + pos);
        if (seglen < 2 || pos + seglen > size) break;
        {
            unsigned p = pos + 2, end = pos + seglen;
            if (marker == 0xDB) {
                while (p < end) {
                    unsigned pq = data[p] >> 4, tq = data[p] & 15; p++;
                    if (tq > 3) break;
                    if (pq) { for (i = 0; i < 64; i++) { qt[tq][zz[i]] = (unsigned short)be16(data + p); p += 2; } }
                    else { for (i = 0; i < 64; i++) qt[tq][zz[i]] = data[p++]; }
                }
            } else if (marker == 0xC0 || marker == 0xC1) {
                if (p + 6 > end) break;
                h = be16(data + p + 1); w = be16(data + p + 3); ncomp = data[p + 5]; p += 6;
                if (ncomp < 1 || ncomp > 4) return 0;
                for (i = 0; i < ncomp; i++) {
                    if (p + 3 > end) return 0;
                    comp[i].id = data[p]; comp[i].h = data[p+1] >> 4; comp[i].v = data[p+1] & 15; comp[i].tq = data[p+2]; p += 3;
                    if (comp[i].h < 1) comp[i].h = 1; if (comp[i].v < 1) comp[i].v = 1;
                    if (comp[i].h > mx) mx = comp[i].h; if (comp[i].v > my) my = comp[i].v;
                }
            } else if (marker == 0xC4) {
                while (p < end) {
                    unsigned id = data[p] & 15, cls = data[p] >> 4; int n = 0; p++;
                    if (p + 16 > end || id > 3) break;
                    for (i = 0; i < 16; i++) { if (cls == 0) dc_cnt[id][i] = data[p+i]; else ac_cnt[id][i] = data[p+i]; n += data[p+i]; }
                    p += 16;
                    if (p + (unsigned)n > end) break;
                    for (i = 0; i < (unsigned)n && i < 256; i++) { if (cls == 0) dc_sym[id][i] = data[p+i]; else ac_sym[id][i] = data[p+i]; }
                    p += (unsigned)n;
                    if (cls == 0) { jhuff_build(&hdc[id], dc_cnt[id], dc_sym[id]); have_dc[id] = 1; }
                    else { jhuff_build(&hac[id], ac_cnt[id], ac_sym[id]); have_ac[id] = 1; }
                }
            } else if (marker == 0xDD) {
                /* restart interval игнорируется: baseline без DRI поддерживается */
            } else if (marker == 0xDA) {
                unsigned ns = data[p++], sid, k; jbits_t br; int ok = 1;
                if (ns < 1 || ns > 4 || p + ns * 2 > end) return 0;
                for (i = 0; i < ns; i++) {
                    sid = data[p]; comp[i].dc = data[p+1] >> 4; comp[i].ac = data[p+1] & 15; p += 2;
                    for (k = 0; k < ncomp; k++) if (comp[k].id == (int)sid) break;
                    if (k < ncomp && k != i) { jcomp_t t = comp[k]; comp[k] = comp[i]; comp[i] = t; }
                }
                if (!w || !h || (uint64_t)w * (uint64_t)h > 0x10000000ull)
                    return 0;
                mcu_cols = (int)((w + 8u*mx - 1u) / (8u*mx));
                mcu_rows = (int)((h + 8u*my - 1u) / (8u*my));
                for (i = 0; i < ncomp; i++) {
                    comp[i].pw = mcu_cols * comp[i].h * 8;
                    comp[i].ph = mcu_rows * comp[i].v * 8;
                    comp[i].plane = (unsigned char *)delta_alloc((unsigned)comp[i].pw * (unsigned)comp[i].ph);
                    if (!comp[i].plane) { for (j = 0; j < i; j++) delta_free(comp[j].plane); return 0; }
                }
                br.d = data; br.n = size; br.pos = p + 3; br.bb = 0; br.bc = 0;
                for (mcuy = 0; mcuy < mcu_rows && ok; mcuy++) for (mcux = 0; mcux < mcu_cols && ok; mcux++) {
                    for (i = 0; i < ncomp && ok; i++) {
                        int by, bx;
                        for (by = 0; by < comp[i].v && ok; by++) for (bx = 0; bx < comp[i].h && ok; bx++) {
                            int block[64]; unsigned char pix[64]; int k;
                            memset_p(block, 0, sizeof(block));
                            {
                                int t, v;
                                if (comp[i].dc > 3 || comp[i].ac > 3 || !have_dc[comp[i].dc] || !have_ac[comp[i].ac]) { ok = 0; break; }
                                t = jhuff_dec(&br, &hdc[comp[i].dc]); if (t < 0) { ok = 0; break; }
                                v = jb_bits(&br, t); if (v < 0) { ok = 0; break; }
                                v = jextend(v, t); comp[i].pred += v;
                                block[0] = comp[i].pred * qt[comp[i].tq][0];
                            }
                            k = 1;
                            while (k < 64 && ok) {
                                int rs = jhuff_dec(&br, &hac[comp[i].ac]), s, r, v;
                                if (rs < 0) { ok = 0; break; }
                                s = rs & 15; r = rs >> 4;
                                if (s == 0) { if (r == 15) { k += 16; continue; } break; }
                                k += r; if (k >= 64) break;
                                v = jb_bits(&br, s); if (v < 0) { ok = 0; break; }
                                v = jextend(v, s);
                                block[zz[k]] = v * qt[comp[i].tq][zz[k]]; k++;
                            }
                            if (!ok) break;
                            jpeg_idct(block, pix, 8);
                            {
                                int ox = (mcux * comp[i].h + bx) * 8;
                                int oy = (mcuy * comp[i].v + by) * 8;
                                int yy2;
                                for (yy2 = 0; yy2 < 8; yy2++)
                                    memcpy_p(comp[i].plane + (oy + yy2) * comp[i].pw + ox, pix + yy2 * 8, 8);
                            }
                        }
                    }
                }
                if (!ok || !alloc_image(out, (int)w, (int)h)) { for (i = 0; i < ncomp; i++) if (comp[i].plane) delta_free(comp[i].plane); return 0; }
                for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
                    int sx[4], sy[4], k;
                    unsigned char sv[4];
                    for (k = 0; k < (int)ncomp; k++) {
                        sx[k] = (int)(i * (unsigned)comp[k].h / (unsigned)mx);
                        sy[k] = (int)(j * (unsigned)comp[k].v / (unsigned)my);
                        sv[k] = comp[k].plane[sy[k] * comp[k].pw + sx[k]];
                    }
                    if (ncomp == 1) {
                        out->pixels[j * w + i] = 0xFF000000u | ((uint32_t)sv[0] << 16) | ((uint32_t)sv[0] << 8) | sv[0];
                    } else {
                        float Y = sv[0], Cb = (float)sv[1] - 128.0f, Cr = (float)sv[2] - 128.0f;
                        int r = (int)(Y + 1.402f * Cr), g = (int)(Y - 0.344136f * Cb - 0.714136f * Cr), bb = (int)(Y + 1.772f * Cb);
                        if (r < 0) r = 0; if (r > 255) r = 255;
                        if (g < 0) g = 0; if (g > 255) g = 255;
                        if (bb < 0) bb = 0; if (bb > 255) bb = 255;
                        out->pixels[j * w + i] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bb;
                    }
                }
                for (i = 0; i < ncomp; i++) if (comp[i].plane) delta_free(comp[i].plane);
                return 1;
            }
        }
        pos += seglen;
    }
    return 0;
}

/* ----------------------------- ICO / CUR ----------------------------- */
static int ico_decode_mem(const unsigned char *data, unsigned size, res_image_t *out, int *hotx, int *hoty)
{
    unsigned count, i, best = 0; unsigned best_area = 0; unsigned off, bytes; int w, h, bpp, is_cur = 0;
    if (!data || size < 6) return 0;
    if (data[0] != 0 || data[1] != 0) return 0;
    if (data[2] == 1 || data[2] == 0) { if (data[2] != 1) { } }
    if (data[2] == 2) is_cur = 1; else if (data[2] != 1) return 0;
    count = rd16(data + 4);
    if (count < 1 || count > 256) return 0;
    for (i = 0; i < count; i++) {
        const unsigned char *e = data + 6 + i * 16;
        unsigned ew, eh, area, score, ebpp;
        if (6 + (i + 1) * 16 > size) return 0;
        ew = e[0] ? e[0] : 256; eh = e[1] ? e[1] : 256; area = ew * eh;
        ebpp = rd16(e + 6);
        /* Картинка: наибольший размер, при равном размере — максимальная
         * глубина цвета (32bpp вместо 4bpp/16-цветного варианта ICO).
         * Курсор WM: ближайший к 32x32 размер, затем глубина цвета. */
        if (is_cur) {
            unsigned bonus = 0;
            if (ew == 32 && eh == 32) bonus = 10000000u;
            else if (ew <= 32 && eh <= 32) bonus = 5000000u;
            score = bonus + area * 16u + ebpp;
        } else {
            score = area * 256u + ebpp;
        }
        if (score > best_area) { best_area = score; best = i; }
    }
    {
        const unsigned char *e = data + 6 + best * 16;
        w = e[0] ? e[0] : 256; h = e[1] ? e[1] : 256;
        if (is_cur) { if (hotx) *hotx = rd16(e + 4); if (hoty) *hoty = rd16(e + 6); }
        bytes = rd32(e + 8); off = rd32(e + 12);
        if (off + bytes > size) return 0;
    }
    if (bytes >= 8 && data[off] == 0x89 && data[off+1] == 'P' && data[off+2] == 'N' && data[off+3] == 'G')
        return png_decode_mem(data + off, bytes, out);
    if (bytes < 40) return 0;
    {
        unsigned hdrsz = rd32(data + off);
        int bw = (int)rd32(data + off + 4);
        int bh = (int)rd32(data + off + 8);
        int planes = (int)rd16(data + off + 12);
        int bits = (int)rd16(data + off + 14);
        unsigned comp = rd32(data + off + 16);
        unsigned clrused = rd32(data + off + 32);
        unsigned pal_off, rowbytes, xor_size, and_size, y, x;
        const unsigned char *pal, *xor_b, *and_b;
        (void)planes;
        if (bw <= 0 || bw > 4096 || bh == 0 || bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32) return 0;
        if (bh > 0) bh /= 2; else bh = -bh / 2;
        if (bh <= 0 || bh > 4096) return 0;
        if (comp != 0 && !(comp == 3 && bits == 32)) return 0;
        w = bw; h = bh;
        if (!clrused && bits <= 8) clrused = 1u << bits;
        pal_off = off + hdrsz;
        if (clrused > 256) return 0;
        pal = data + pal_off;
        rowbytes = ((unsigned)bw * (unsigned)bits + 31u) / 32u * 4u;
        xor_size = rowbytes * (unsigned)bh;
        and_size = ((unsigned)bw + 31u) / 32u * 4u * (unsigned)bh;
        xor_b = data + pal_off + clrused * 4u;
        and_b = xor_b + xor_size;
        if (xor_b + xor_size > data + off + bytes) return 0;
        if (!alloc_image(out, w, h)) return 0;
        for (y = 0; y < (unsigned)h; y++) {
            const unsigned char *row = xor_b + ((unsigned)h - 1u - y) * rowbytes;
            const unsigned char *arow = and_b + ((unsigned)h - 1u - y) * (((unsigned)w + 31u) / 32u * 4u);
            for (x = 0; x < (unsigned)w; x++) {
                unsigned r = 0, g = 0, bb = 0, a = 255;
                if (bits == 32) {
                    unsigned p = x * 4u; bb = row[p]; g = row[p+1]; r = row[p+2]; a = row[p+3];
                } else if (bits == 24) {
                    unsigned p = x * 3u; bb = row[p]; g = row[p+1]; r = row[p+2];
                } else {
                    unsigned idx = 0, per = 8u / (unsigned)bits, sh = 8u - (unsigned)bits * ((x % per) + 1u);
                    unsigned mask = (1u << bits) - 1u;
                    idx = (row[x / per] >> sh) & mask;
                    if (idx < clrused) { r = pal[idx*4+2]; g = pal[idx*4+1]; bb = pal[idx*4]; }
                }
                if (bits != 32) {
                    unsigned bit = (arow[x / 8u] >> (7u - (x % 8u))) & 1u;
                    a = bit ? 0u : 255u;
                }
                out->pixels[y * (unsigned)w + x] = (a << 24) | (r << 16) | (g << 8) | bb;
            }
        }
        return 1;
    }
}

/* ------------------------ Анимированные CUR (.ani) -------------------- */
static int ani_decode_mem(const unsigned char *data, unsigned size, res_image_t *out)
{
    unsigned pos, count = 0, seen = 0, w = 0, h = 0;
    uint32_t *pixbuf = 0;
    if (!data || !out || size < 12) return 0;
    if (memcmp_p(data, "RIFF", 4) != 0 || memcmp_p(data + 8, "ACON", 4) != 0)
        return 0;
    memset_p(out, 0, (unsigned)sizeof(*out));
    pos = 12;
    while (pos + 8 <= size) {
        unsigned csz = rd32(data + pos + 4);
        unsigned total = pos + 8 + csz + (csz & 1u);
        if (total < pos || total > size) break;
        if (memcmp_p(data + pos, "LIST", 4) == 0 && csz >= 4 &&
            memcmp_p(data + pos + 8, "fram", 4) == 0) {
            unsigned ip = pos + 12, iend = pos + 8 + csz;
            while (ip + 8 <= iend) {
                unsigned isz = rd32(data + ip + 4);
                unsigned inext = ip + 8 + isz + (isz & 1u);
                if (inext < ip || inext > iend) break;
                if (memcmp_p(data + ip, "icon", 4) == 0) count++;
                ip = inext;
            }
        }
        pos = total;
    }
    if (count == 0) return 0;
    /* В TCG декодирование 18 кадров 256x256 PNG в .ani занимает ~8 с и
     * блокирует главный цикл композитора. Для курсора достаточно первого
     * кадра: анимация остаётся отключённой, зато запуск системы не стоит. */
    count = 1;
    pos = 12;
    while (pos + 8 <= size && seen < count) {
        unsigned csz = rd32(data + pos + 4);
        unsigned total = pos + 8 + csz + (csz & 1u);
        if (total < pos || total > size) break;
        if (memcmp_p(data + pos, "LIST", 4) == 0 && csz >= 4 &&
            memcmp_p(data + pos + 8, "fram", 4) == 0) {
            unsigned ip = pos + 12, iend = pos + 8 + csz;
            while (ip + 8 <= iend && seen < count) {
                unsigned isz = rd32(data + ip + 4);
                unsigned inext = ip + 8 + isz + (isz & 1u);
                if (inext < ip || inext > iend) break;
                if (memcmp_p(data + ip, "icon", 4) == 0) {
                    res_image_t fr;
                    int hx = 0, hy = 0;
                    memset_p(&fr, 0, (unsigned)sizeof(fr));
                    if (!ico_decode_mem(data + ip + 8, isz, &fr, &hx, &hy) ||
                        !fr.pixels) {
                        res_free_image(&fr);
                        if (pixbuf) delta_free(pixbuf);
                        return 0;
                    }
                    if (!pixbuf) {
                        w = (unsigned)fr.width; h = (unsigned)fr.height;
                        if (!w || !h) {
                            res_free_image(&fr);
                            return 0;
                        }
                        pixbuf = (uint32_t *)delta_alloc(count * w * h * 4u);
                        if (!pixbuf) { res_free_image(&fr); return 0; }
                    } else if ((unsigned)fr.width != w || (unsigned)fr.height != h) {
                        res_free_image(&fr);
                        delta_free(pixbuf);
                        return 0;
                    }
                    memcpy_p(pixbuf + seen * w * h, fr.pixels, w * h * 4u);
                    out->frame_hot_x[seen] = hx;
                    out->frame_hot_y[seen] = hy;
                    res_free_image(&fr);
                    seen++;
                }
                ip = inext;
            }
        }
        pos = total;
    }
    if (seen == 0 || seen != count) {
        if (pixbuf) delta_free(pixbuf);
        return 0;
    }
    out->width = (int)w; out->height = (int)h;
    out->pixels = pixbuf;
    out->anim_pixels = pixbuf;
    out->is_animated = count > 1u ? 1 : 0;
    out->frame_count = (int)count;
    out->frame_index = 0;
    out->frame_delay_ms = 100u;
    out->frame_last_ms = 0;
    out->hot_x = out->frame_hot_x[0];
    out->hot_y = out->frame_hot_y[0];
    return 1;
}

int res_cursor_advance(res_image_t *img, uint32_t now_ms)
{
    uint32_t delay;
    if (!img || !img->is_animated || img->frame_count < 2 || !img->anim_pixels)
        return 0;
    delay = img->frame_delay_ms ? img->frame_delay_ms : 100u;
    if (img->frame_last_ms == 0u) {
        img->frame_last_ms = now_ms ? now_ms : 1u;
        return 0;
    }
    if ((uint32_t)(now_ms - img->frame_last_ms) < delay) return 0;
    img->frame_last_ms = now_ms;
    img->frame_index = (img->frame_index + 1) % img->frame_count;
    img->pixels = img->anim_pixels +
                  (uint32_t)img->frame_index *
                  (uint32_t)img->width * (uint32_t)img->height;
    img->hot_x = img->frame_hot_x[img->frame_index];
    img->hot_y = img->frame_hot_y[img->frame_index];
    return 1;
}

/* ------------------------- Загрузка изображений ----------------------- */
int res_load_image_mem(const unsigned char *data, unsigned size,
                       const char *hint_name, res_image_t *out)
{
    if (!data || !out || size < 4) return 0;
    if (size >= 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
        return png_decode_mem(data, size, out);
    if (data[0] == 0xFF && data[1] == 0xD8)
        return jpeg_decode_mem(data, size, out);
    if (size >= 6 && data[0] == 0 && data[1] == 0 && (data[2] == 1 || data[2] == 2) && data[3] == 0) {
        int hx = 0, hy = 0;
        return ico_decode_mem(data, size, out, &hx, &hy);
    }
    if (hint_name && memcmp_p(hint_name, "BM", 2) == 0) return 0;
    return 0;
}
int res_load_image(const char *path, res_image_t *out)
{
    unsigned char *buf = 0; unsigned size = 0;
    unsigned i = 0; const char *dot = 0;
    unsigned dmd_kind;
    if (!path || !out) return 0;
    while (path[i]) { if (path[i] == '.') dot = path + i + 1; i++; }
    /* Сначала спрашиваем внешний ELF-декодер подсистемы deltaMediaDecoder;
     * если сервис не запущен или не ответил — работаем локальным кодеком. */
    dmd_kind = dmd_kind_from_path(path);
    if (dmd_kind && dmd_decode_file(dmd_kind, path, out))
        return 1;
    if (dot && ((dot[0]=='s'||dot[0]=='S') && (dot[1]=='v'||dot[1]=='V') && (dot[2]=='g'||dot[2]=='G'))) {
        int ok;
        if (!read_file_all(path, &buf, &size, 64u * 1024u * 1024u)) return 0;
        ok = res_decode_svg_mem(buf, size, out);
        delta_free(buf);
        return ok;
    }
    if (!read_file_all(path, &buf, &size, 64u * 1024u * 1024u)) return 0;
    {
        int ok = 0;
        if (dot && (dot[0]=='c'||dot[0]=='C') && (dot[1]=='u'||dot[1]=='U') && (dot[2]=='r'||dot[2]=='R')) {
            int hx = 0, hy = 0;
            ok = ico_decode_mem(buf, size, out, &hx, &hy);
            if (ok) { out->hot_x = hx; out->hot_y = hy; }
        } else ok = res_load_image_mem(buf, size, dot ? dot - 1 : 0, out);
        delta_free(buf);
        return ok;
    }
}
int res_load_cursor(const char *path, res_image_t *out)
{
    unsigned char *buf = 0; unsigned size = 0; int hx = 0, hy = 0, ok;
    if (!path || !out ||
        !read_file_all(path, &buf, &size, 64u * 1024u * 1024u))
        return 0;
    if (size >= 12 && memcmp_p(buf, "RIFF", 4) == 0 &&
        memcmp_p(buf + 8, "ACON", 4) == 0) {
        ok = ani_decode_mem(buf, size, out);
    } else {
        ok = ico_decode_mem(buf, size, out, &hx, &hy);
        if (ok) { out->hot_x = hx; out->hot_y = hy; }
    }
    delta_free(buf);
    return ok;
}

/* ------------------- Публичные форматы для deltaMediaDecoder ---------- */
int res_decode_png_mem(const unsigned char *data, unsigned size,
                       res_image_t *out)
{
    if (!data || !out) return 0;
    memset_p(out, 0, (unsigned)sizeof(*out));
    return png_decode_mem(data, size, out);
}

int res_decode_jpeg_mem(const unsigned char *data, unsigned size,
                        res_image_t *out)
{
    if (!data || !out) return 0;
    memset_p(out, 0, (unsigned)sizeof(*out));
    return jpeg_decode_mem(data, size, out);
}

int res_decode_ico_mem(const unsigned char *data, unsigned size,
                       res_image_t *out, int *hot_x, int *hot_y)
{
    int hx = 0, hy = 0, ok;
    if (!data || !out) return 0;
    memset_p(out, 0, (unsigned)sizeof(*out));
    ok = ico_decode_mem(data, size, out, &hx, &hy);
    if (ok) {
        out->hot_x = hx;
        out->hot_y = hy;
    }
    if (hot_x) *hot_x = hx;
    if (hot_y) *hot_y = hy;
    return ok;
}

static int svg_attr_int(const char *tag, const char *key, int *out)
{
    unsigned k = 0, i = 0;
    while (key && key[k]) k++;
    while (tag && tag[i]) {
        unsigned j = 0;
        while (tag[i] && tag[i] != key[0]) i++;
        if (!tag[i]) return 0;
        while (j < k && tag[i + j] == key[j]) j++;
        if (j == k) {
            int v = 0, neg = 0;
            i += k;
            while (tag[i] == ' ' || tag[i] == '\t' ||
                   tag[i] == '=' || tag[i] == '"' || tag[i] == '\'')
                i++;
            if (tag[i] == '-') { neg = 1; i++; }
            while (tag[i] >= '0' && tag[i] <= '9') {
                v = v * 10 + (tag[i] - '0');
                i++;
            }
            *out = neg ? -v : v;
            return 1;
        }
        i++;
    }
    return 0;
}

static uint32_t svg_attr_color(const char *tag)
{
    unsigned i = 0;
    while (tag && tag[i]) {
        if (tag[i] == 'f' && tag[i + 1] == 'i' &&
            tag[i + 2] == 'l' && tag[i + 3] == 'l') {
            while (tag[i] && tag[i] != '#') i++;
            if (tag[i] == '#') {
                uint32_t v = 0;
                unsigned j;
                i++;
                for (j = 0; j < 6 && tag[i + j]; j++) {
                    char c = tag[i + j];
                    unsigned d;
                    if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
                    else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
                    else break;
                    v = (v << 4) | d;
                }
                return 0xFF000000u | (v & 0xFFFFFFu);
            }
        }
        i++;
    }
    return 0xFFC0C0C0u;
}

static int svg_parse_viewbox(const char *tag, int vb[4])
{
    unsigned i = 0;
    int k = 0;
    while (tag && tag[i]) {
        if (tag[i] == 'v' && tag[i+1] == 'i' && tag[i+2] == 'e' &&
            tag[i+3] == 'w' && tag[i+4] == 'B' && tag[i+5] == 'o' &&
            tag[i+6] == 'x') {
            i += 7;
            while (tag[i] == ' ' || tag[i] == '=' || tag[i] == '"' ||
                   tag[i] == '\'' || tag[i] == '\t')
                i++;
            while (k < 4 && tag[i]) {
                int v = 0, neg = 0;
                if (tag[i] == '-') { neg = 1; i++; }
                if (tag[i] < '0' || tag[i] > '9') break;
                while (tag[i] >= '0' && tag[i] <= '9') {
                    v = v * 10 + (tag[i] - '0');
                    i++;
                }
                vb[k++] = neg ? -v : v;
                while (tag[i] == ' ' || tag[i] == ',' || tag[i] == '\t')
                    i++;
            }
            break;
        }
        i++;
    }
    return k == 4;
}

int res_decode_svg_mem(const unsigned char *data, unsigned size,
                       res_image_t *out)
{
    char src[8192];
    unsigned n = 0, pos = 0;
    int out_w = 0, out_h = 0;
    int vb[4] = { 0, 0, 0, 0 };
    int have_vb = 0;
    if (!data || !out || size == 0) return 0;
    while (n + 1 < sizeof(src) && n < size) {
        src[n] = (char)data[n];
        n++;
    }
    src[n] = '\0';
    for (pos = 0; src[pos]; pos++) {
        if (src[pos] == '<' &&
            (src[pos + 1] == 's' || src[pos + 1] == 'S') &&
            (src[pos + 2] == 'v' || src[pos + 2] == 'V') &&
            (src[pos + 3] == 'g' || src[pos + 3] == 'G') &&
            (src[pos + 4] == ' ' || src[pos + 4] == '\t' ||
             src[pos + 4] == '>' || src[pos + 4] == '\n' ||
             src[pos + 4] == '\r')) {
            char tag[512];
            unsigned tl = 0, e = pos;
            while (src[e] && src[e] != '>' && tl + 1 < sizeof(tag))
                tag[tl++] = src[e++];
            tag[tl] = '\0';
            svg_attr_int(tag, "width", &out_w);
            svg_attr_int(tag, "height", &out_h);
            have_vb = svg_parse_viewbox(tag, vb);
            break;
        }
    }
    if (out_w <= 0)
        out_w = (have_vb && vb[2] > 0) ? vb[2] : 32;
    if (out_h <= 0)
        out_h = (have_vb && vb[3] > 0) ? vb[3] : 32;
    if (out_w > 2048) out_w = 2048;
    if (out_h > 2048) out_h = 2048;
    if (out_w < 1) out_w = 1;
    if (out_h < 1) out_h = 1;
    if (!alloc_image(out, out_w, out_h)) return 0;
    memset_p(out->pixels, 0, (unsigned)(out_w * out_h) * 4u);
    pos = 0;
    while (src[pos] && pos < n) {
        if (src[pos] == '<' && src[pos + 1] == 'r' &&
            src[pos + 2] == 'e' && src[pos + 3] == 'c' &&
            src[pos + 4] == 't') {
            char tag[256];
            unsigned tl = 0, e = pos;
            int x = 0, y = 0, w = 8, h = 8;
            uint32_t color;
            while (src[e] && src[e] != '>' && tl + 1 < sizeof(tag))
                tag[tl++] = src[e++];
            tag[tl] = '\0';
            svg_attr_int(tag, "x", &x);
            svg_attr_int(tag, "y", &y);
            if (!svg_attr_int(tag, "width", &w)) w = 8;
            if (!svg_attr_int(tag, "height", &h)) h = 8;
            color = svg_attr_color(tag);
            if (have_vb && vb[2] > 0 && vb[3] > 0) {
                x = (x - vb[0]) * out_w / vb[2];
                y = (y - vb[1]) * out_h / vb[3];
                w = w * out_w / vb[2];
                h = h * out_h / vb[3];
            } else if (out_w != 32 || out_h != 32) {
                x = x * out_w / 32;
                y = y * out_h / 32;
                w = w * out_w / 32;
                h = h * out_h / 32;
            }
            if (w > 0 && h > 0) {
                int yy, xx;
                for (yy = y; yy < y + h && yy < out_h; yy++) {
                    if (yy < 0) continue;
                    for (xx = x; xx < x + w && xx < out_w; xx++) {
                        if (xx < 0) continue;
                        out->pixels[(unsigned)yy * (unsigned)out_w +
                                    (unsigned)xx] = color;
                    }
                }
            }
            pos = e;
            continue;
        }
        pos++;
    }
    return 1;
}
