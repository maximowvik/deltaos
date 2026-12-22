#include "libdelta.h"
#include "resources.h"
static void out(const char *s) { delta_serial_print(s); }
static const char *base_name(const char *p)
{
    const char *b = p; unsigned i = 0;
    while (p && p[i]) { if (p[i] == '/') b = p + i + 1; i++; }
    return b;
}
static int ends_font(const char *n)
{
    unsigned L = 0; while (n[L]) L++;
    return L >= 4 && n[L-4]=='.' &&
        (((n[L-3]=='t'||n[L-3]=='T') && (n[L-2]=='t'||n[L-2]=='T') && (n[L-1]=='f'||n[L-1]=='F')) ||
         ((n[L-3]=='o'||n[L-3]=='O') && (n[L-2]=='t'||n[L-2]=='T') && (n[L-1]=='f'||n[L-1]=='F')));
}
static int ends_dfnt(const char *n)
{
    unsigned L = 0; while (n[L]) L++;
    return L >= 5 && n[L-5]=='.' && n[L-4]=='d' && n[L-3]=='f' && n[L-2]=='n' && n[L-1]=='t';
}
int delta_main(unsigned drive)
{
    (void)drive;
    static const unsigned kinds[] = {RES_KIND_ICON, RES_KIND_CURSOR, RES_KIND_FONT, RES_KIND_AUDIO};
    static const char *names[] = {"icons", "cursor", "fonts", "audio"};
    res_entry_t e[32];
    unsigned k, i;
    out("DELTA RESOURCES MANAGER\n");
    for (k = 0; k < 4; k++) {
        int n = res_list(kinds[k], e, 32), loaded = 0, failed = 0;
        for (i = 0; i < (unsigned)n && i < 8; i++) {
            char line[200]; unsigned p = 0;
            const char *nm = base_name(e[i].path);
            int ok = 0;
            if (kinds[k] == RES_KIND_ICON) {
                res_image_t img; memset(&img,0,sizeof(img));
                ok = res_load_image(e[i].path, &img);
                if (ok) {
                    const char *tag = " IMG ";
                    for (p=0; tag[p]; p++) line[p] = tag[p];
                    line[p++] = (char)('0' + (img.width/100)%10); line[p++] = (char)('0' + (img.width/10)%10); line[p++] = (char)('0' + img.width%10);
                    line[p++] = 'x'; line[p++] = (char)('0' + (img.height/100)%10); line[p++] = (char)('0' + (img.height/10)%10); line[p++] = (char)('0' + img.height%10);
                    res_free_image(&img);
                }
            } else if (kinds[k] == RES_KIND_CURSOR) {
                res_image_t img; memset(&img,0,sizeof(img));
                ok = res_load_cursor(e[i].path, &img);
                if (ok) { const char *tag = " CUR "; for (p=0; tag[p]; p++) line[p] = tag[p]; res_free_image(&img); }
            } else if (kinds[k] == RES_KIND_FONT) {
                if (ends_dfnt(nm)) ok = 1;
                else if (ends_font(nm)) {
                    res_font_t *f = res_font_load(e[i].path);
                    if (f) {
                        static unsigned char alpha[128*128]; int w=0,h=0,adv=0,bx=0,by=0;
                        ok = res_font_has_glyph(f, 'A') && res_font_glyph(f, 'A', 24, alpha, &w,&h,&adv,&bx,&by);
                        res_font_free(f);
                        if (ok) { const char *tag = " FNT "; for (p=0; tag[p]; p++) line[p] = tag[p]; line[p++]=(char)('0'+w/10%10); line[p++]=(char)('0'+w%10); line[p++]='x'; line[p++]=(char)('0'+h/10%10); line[p++]=(char)('0'+h%10); }
                    }
                }
            } else {
                unsigned sz = 0; int dir = 0;
                ok = fs_stat(e[i].path, &sz, &dir) && !dir && sz > 0;
            }
            if (ok) loaded++; else failed++;
            if (!ok) line[p++] = '!';
            line[p++] = ' '; line[p++] = ' ';
            for (unsigned j = 0; nm[j] && p + 3 < sizeof(line); j++) line[p++] = nm[j];
            line[p++] = '\n'; line[p] = 0; out(line);
        }
        {
            char line[100]; unsigned p = 0;
            unsigned p2; (void)p2;
            for (i = 0; names[k] && names[k][i] && p + 2 < sizeof(line); i++) line[p++] = names[k][i];
            line[p++] = ':'; line[p++] = (char)('0' + (loaded % 10)); line[p++] = '/'; line[p++] = (char)('0' + (n % 10));
            line[p++] = '\n'; line[p] = 0; out(line);
        }
        (void)failed; (void)loaded;
    }
    return 0;
}
