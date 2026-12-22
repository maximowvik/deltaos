#include "libdelta.h"
#include "resources.h"

const char *res_dir(unsigned kind)
{
    switch (kind) {
    case RES_KIND_ICON: return "/system/resources/icons";
    case RES_KIND_CURSOR: return "/system/resources/cursors/windows10";
    case RES_KIND_FONT: return "/system/resources/fonts";
    case RES_KIND_AUDIO: return "/system/resources/audio";
    default: return "";
    }
}
static int ext_ok(unsigned kind, const char *n)
{
    unsigned i = 0, j;
    const char *dot = 0;
    while (n && n[i]) { if (n[i] == '.') dot = n + i; i++; }
    if (!dot) return 0;
    dot++;
    for (j = 0; dot[j]; j++) {
        char c = dot[j];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (kind == RES_KIND_ICON)
            if ((j==2 && dot[0]=='s'&&dot[1]=='v'&&dot[2]=='g') ||
                (j==2 && dot[0]=='p'&&dot[1]=='n'&&dot[2]=='g') ||
                (j==2 && dot[0]=='i'&&dot[1]=='c'&&dot[2]=='o') ||
                (j==2 && dot[0]=='j'&&dot[1]=='p'&&dot[2]=='g')) return 1;
        if (kind == RES_KIND_CURSOR && j==2 && dot[0]=='c'&&dot[1]=='u'&&dot[2]=='r') return 1;
        if (kind == RES_KIND_FONT)
            if ((j==3 && dot[0]=='d'&&dot[1]=='f'&&dot[2]=='n'&&dot[3]=='t') ||
                (j==2 && dot[0]=='t'&&dot[1]=='t'&&dot[2]=='f') ||
                (j==2 && dot[0]=='o'&&dot[1]=='t'&&dot[2]=='f')) return 1;
        if (kind == RES_KIND_AUDIO)
            if ((j==2 && dot[0]=='w'&&dot[1]=='a'&&dot[2]=='v') ||
                (j==2 && dot[0]=='m'&&dot[1]=='p'&&dot[2]=='3') ||
                (j==3 && dot[0]=='o'&&dot[1]=='p'&&dot[2]=='u'&&dot[3]=='s')) return 1;
    }
    return 0;
}
int res_list(unsigned kind, res_entry_t *out, unsigned max)
{
    static struct sys_dirent ents[64];
    char base[64];
    const char *d = res_dir(kind);
    unsigned i, n = 0, pos;
    if (!out || !d[0]) return 0;
    int got = delta_read_dir(d, ents, 64);
    if (got <= 0 && kind == RES_KIND_FONT) {
        const char *old = "/system/fonts";
        got = delta_read_dir(old, ents, 64);
        for (pos = 0; old[pos] && pos + 1 < sizeof(base); pos++) base[pos] = old[pos];
        base[pos] = 0;
        d = base;
    }
    if (got <= 0) return 0;
    for (i = 0; i < (unsigned)got && n < max; i++) {
        unsigned p = 0;
        if (ents[i].is_dir || !ext_ok(kind, ents[i].name)) continue;
        for (pos = 0; ents[i].name[pos] && pos + 1 < sizeof(out[n].name); pos++)
            out[n].name[pos] = ents[i].name[pos];
        out[n].name[pos] = 0;
        for (pos = 0; d[pos] && p + 1 < sizeof(out[n].path); pos++)
            out[n].path[p++] = d[pos];
        if (p + 1 < sizeof(out[n].path)) out[n].path[p++] = '/';
        for (pos = 0; ents[i].name[pos] && p + 1 < sizeof(out[n].path); pos++)
            out[n].path[p++] = ents[i].name[pos];
        out[n].path[p] = 0;
        out[n].size = ents[i].size;
        n++;
    }
    return (int)n;
}
int res_path(unsigned kind, const char *name, char *out, unsigned cap)
{
    const char *d = res_dir(kind);
    unsigned p = 0, i;
    if (!out || cap < 2 || !name || !d[0]) return 0;
    for (i = 0; d[i] && p + 1 < cap; i++) out[p++] = d[i];
    if (p + 1 < cap) out[p++] = '/';
    for (i = 0; name[i] && p + 1 < cap; i++) out[p++] = name[i];
    out[p] = 0;
    return 1;
}
int res_exists(unsigned kind, const char *name)
{
    char p[160]; unsigned sz; int dir;
    return res_path(kind, name, p, sizeof(p)) && fs_stat(p, &sz, &dir) && !dir;
}
static int svg_num(const char *s, const char *key, int *out)
{
    unsigned k = 0, i = 0;
    while (key[k]) k++;
    while (s && s[i]) {
        unsigned j = 0;
        while (s[i] && s[i] != key[0]) i++;
        if (!s[i]) return 0;
        while (j < k && s[i+j] == key[j]) j++;
        if (j == k) {
            i += k;
            while (s[i] == ' ' || s[i] == '=' || s[i] == '"') i++;
            int v = 0, neg = 0;
            if (s[i] == '-') { neg = 1; i++; }
            while (s[i] >= '0' && s[i] <= '9') { v = v*10 + (s[i]-'0'); i++; }
            *out = neg ? -v : v; return 1;
        }
        i++;
    }
    return 0;
}
static uint32_t svg_color(const char *tag)
{
    unsigned i = 0;
    while (tag[i]) {
        if (tag[i] == 'f' && tag[i+1]=='i' && tag[i+2]=='l' && tag[i+3]=='l') {
            while (tag[i] && tag[i] != '#') i++;
            if (tag[i] == '#') {
                uint32_t v = 0; unsigned j;
                i++;
                for (j = 0; j < 6 && tag[i+j]; j++) {
                    char c = tag[i+j]; unsigned d;
                    if (c >= '0' && c <= '9') d = (unsigned)(c-'0');
                    else if (c >= 'a' && c <= 'f') d = (unsigned)(c-'a'+10);
                    else if (c >= 'A' && c <= 'F') d = (unsigned)(c-'A'+10);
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
int res_parse_svg(const char *path, res_shape_t *out, unsigned max)
{
    static char buf[4096];
    unsigned len = 0, off = 0, n = 0;
    if (!out || !max || !fs_file_read(path, buf, sizeof(buf)-1, &len)) return 0;
    buf[len] = 0;
    while (buf[off] && n < max) {
        if (buf[off] == '<' && buf[off+1] == 'r' && buf[off+2] == 'e' &&
            buf[off+3] == 'c' && buf[off+4] == 't') {
            unsigned e = off;
            char tag[256]; unsigned tl = 0;
            while (buf[e] && buf[e] != '>' && tl + 1 < sizeof(tag)) tag[tl++] = buf[e++];
            tag[tl] = 0;
            int x=0,y=0,w=8,h=8;
            svg_num(tag,"x",&x); svg_num(tag,"y",&y);
            if (!svg_num(tag,"width",&w)) w = 8;
            if (!svg_num(tag,"height",&h)) h = 8;
            if (w > 0 && h > 0) {
                out[n].x=x; out[n].y=y; out[n].w=w; out[n].h=h;
                out[n].argb = svg_color(tag); n++;
            }
            off = e;
        }
        if (buf[off]) off++;
    }
    return (int)n;
}
