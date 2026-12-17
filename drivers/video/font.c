#include "font.h"
#include "fbfont.h"
#include "kernel/heap.h"
#include "kernel/printk.h"
#include "drivers/filesystem/fs.h"

typedef struct font_glyph_entry {
    uint32_t codepoint;
    const unsigned char *bitmap;
} font_glyph_entry_t;

static font_glyph_entry_t *g_glyphs;
static unsigned g_glyph_count;
static const unsigned char *g_files[FONT_MAX_FILES];
static unsigned g_file_count;

/* Найти позицию вставки (первый индекс с cp >= codepoint). */
static unsigned font_lower_bound(uint32_t cp)
{
    unsigned lo = 0, hi = g_glyph_count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (g_glyphs[mid].codepoint < cp)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static int font_insert(uint32_t cp, const unsigned char *bitmap)
{
    unsigned pos = font_lower_bound(cp);
    unsigned i;

    if (!g_glyphs)
        return 0;
    if (pos < g_glyph_count && g_glyphs[pos].codepoint == cp) {
        g_glyphs[pos].bitmap = bitmap;
        return 1;
    }
    if (g_glyph_count >= FONT_MAX_GLYPHS)
        return 0;
    for (i = g_glyph_count; i > pos; i--)
        g_glyphs[i] = g_glyphs[i - 1];
    g_glyphs[pos].codepoint = cp;
    g_glyphs[pos].bitmap = bitmap;
    g_glyph_count++;
    return 1;
}

void font_init(void)
{
    g_glyph_count = 0;
    g_file_count = 0;
}

const unsigned char *font_glyph(unsigned codepoint)
{
    unsigned pos = g_glyphs ? font_lower_bound(codepoint) : 0;
    if (pos < g_glyph_count && g_glyphs[pos].codepoint == codepoint)
        return g_glyphs[pos].bitmap;
    if (codepoint >= FBFONT_FIRST &&
        codepoint < FBFONT_FIRST + FBFONT_COUNT)
        return (const unsigned char *)fbfont_glyphs[codepoint - FBFONT_FIRST];
    return 0;
}

int font_has_glyph(unsigned codepoint)
{
    return font_glyph(codepoint) != 0;
}

static uint32_t font_u32le(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int font_load_file(const char *path)
{
    uint32_t fsize = 0;
    int is_dir = 0;
    unsigned char *buf;
    unsigned got = 0;
    uint32_t count;
    unsigned stride;
    unsigned i;

    if (!path || !path[0])
        return 0;
    if (g_file_count >= FONT_MAX_FILES)
        return 0;
    if (!fs_stat_path(path, &fsize, &is_dir) || is_dir ||
        fsize < 16u || fsize > FONT_FILE_MAX) {
        klog_print(KLOG_WARNING, "[font] cannot stat %s\n", path);
        return 0;
    }
    buf = (unsigned char *)kmalloc(fsize);
    if (!buf) {
        klog_print(KLOG_WARNING, "[font] out of memory for %s\n", path);
        return 0;
    }
    if (!fs_read_file_full(path, buf, fsize, &got) || got != fsize) {
        kfree(buf);
        klog_print(KLOG_WARNING, "[font] cannot read %s\n", path);
        return 0;
    }
    if (buf[0] != 'D' || buf[1] != 'F' || buf[2] != 'N' || buf[3] != 'T' ||
        buf[4] != 1 || buf[5] != font_cell_w() || buf[6] != font_cell_h() ||
        buf[7] != 8) {
        kfree(buf);
        klog_print(KLOG_WARNING, "[font] bad header: %s\n", path);
        return 0;
    }
    count = font_u32le(buf + 8);
    stride = 4u + font_cell_w() * font_cell_h();
    if (count == 0 || count > FONT_MAX_GLYPHS ||
        (uint64_t)16u + (uint64_t)count * stride != fsize) {
        kfree(buf);
        klog_print(KLOG_WARNING, "[font] bad size/count: %s\n", path);
        return 0;
    }
    if (!g_glyphs) {
        g_glyphs = (font_glyph_entry_t *)kmalloc(
            sizeof(font_glyph_entry_t) * FONT_MAX_GLYPHS);
        if (!g_glyphs) {
            kfree(buf);
            klog_print(KLOG_WARNING, "[font] out of memory for glyph table\n");
            return 0;
        }
    }
    if (g_glyph_count + count > FONT_MAX_GLYPHS) {
        kfree(buf);
        klog_print(KLOG_WARNING, "[font] glyph table full: %s\n", path);
        return 0;
    }
    g_files[g_file_count++] = buf;
    for (i = 0; i < count; i++) {
        const unsigned char *ent = buf + 16u + i * stride;
        uint32_t cp = font_u32le(ent);
        if (!font_insert(cp, ent + 4))
            break;
    }
    klog_print(KLOG_INFO, "[font] loaded %s: %u glyphs (total %u)\n",
               path, (unsigned)count, g_glyph_count);
    return 1;
}

/* Безопасный UTF-8 декодер для вывода в консоль. При ошибке возвращает
 * U+FFFD и сдвигает на один байт, чтобы не зациклиться. */
unsigned font_utf8_decode(const char *s, unsigned *advance)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned char b0, b1, b2, b3;
    uint32_t cp;

    if (advance)
        *advance = 1;
    if (!p || !p[0])
        return 0;
    b0 = p[0];
    if (b0 < 0x80u)
        return (unsigned)b0;
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        b1 = p[1];
        if (b1 < 0x80u || b1 > 0xBFu)
            return 0xFFFDu;
        cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(b1 & 0x3Fu);
        if (advance)
            *advance = 2;
        return (unsigned)cp;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        b1 = p[1];
        b2 = p[2];
        if (b1 < 0x80u || b1 > 0xBFu || b2 < 0x80u || b2 > 0xBFu)
            return 0xFFFDu;
        if (b0 == 0xE0u && b1 < 0xA0u)
            return 0xFFFDu;
        if (b0 == 0xEDu && b1 > 0x9Fu)
            return 0xFFFDu;
        cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
             ((uint32_t)(b1 & 0x3Fu) << 6) | (uint32_t)(b2 & 0x3Fu);
        if (advance)
            *advance = 3;
        return (unsigned)cp;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        b1 = p[1];
        b2 = p[2];
        b3 = p[3];
        if (b1 < 0x80u || b1 > 0xBFu || b2 < 0x80u || b2 > 0xBFu ||
            b3 < 0x80u || b3 > 0xBFu)
            return 0xFFFDu;
        if (b0 == 0xF0u && b1 < 0x90u)
            return 0xFFFDu;
        if (b0 == 0xF4u && b1 > 0x8Fu)
            return 0xFFFDu;
        cp = ((uint32_t)(b0 & 0x07u) << 18) |
             ((uint32_t)(b1 & 0x3Fu) << 12) |
             ((uint32_t)(b2 & 0x3Fu) << 6) | (uint32_t)(b3 & 0x3Fu);
        if (advance)
            *advance = 4;
        return (unsigned)cp;
    }
    return 0xFFFDu;
}

unsigned font_cell_w(void) { return FBFONT_CELL_W; }
unsigned font_cell_h(void) { return FBFONT_CELL_H; }
unsigned font_glyph_count(void) { return g_glyph_count; }
unsigned font_file_count(void) { return g_file_count; }
unsigned font_builtin_count(void) { return FBFONT_COUNT; }
