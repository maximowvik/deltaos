/* Генератор бинарных шрифтов DeltaOS (.dfnt).
 * Использование:
 *   make_font <font.ttf> <cell_w> <cell_h> <pixel_size> <out.dfnt> <range>...
 * <range>: "first-last" или одиночная кодовая точка, в hex (0x..) или decimal.
 * Формат DFNT (little-endian):
 *   0  magic[4] = "DFNT"
 *   4  u8 version = 1
 *   5  u8 cell_w
 *   6  u8 cell_h
 *   7  u8 alpha_bits = 8
 *   8  u32 glyph_count
 *   12 u32 reserved = 0
 *   16 entries: u32 codepoint + cell_w*cell_h alpha bytes (row-major). */
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CELL_W 64
#define MAX_CELL_H 64
#define MAX_RANGES 32
#define MAX_CODEPOINTS 1024

typedef struct range { unsigned first, last; } range_t;

static int parse_cp(const char *s, char **end) {
    return (int)strtoul(s, end, 0);
}

int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "Usage: %s font.ttf cell_w cell_h pixel_size out.dfnt range...\n", argv[0]);
        return 2;
    }
    const char *font_path = argv[1];
    int cw = atoi(argv[2]), ch = atoi(argv[3]), px = atoi(argv[4]);
    const char *out_path = argv[5];
    if (cw < 1 || cw > MAX_CELL_W || ch < 1 || ch > MAX_CELL_H ||
        px < 1 || px > MAX_CELL_H) {
        fprintf(stderr, "Invalid cell dimensions or pixel size\n");
        return 1;
    }
    range_t ranges[MAX_RANGES];
    unsigned nr = 0;
    for (int i = 6; i < argc && nr < MAX_RANGES; i++) {
        char *end = NULL;
        unsigned first = (unsigned)parse_cp(argv[i], &end);
        if (!end || end == argv[i]) { fprintf(stderr, "bad range: %s\n", argv[i]); return 1; }
        unsigned last = first;
        if (*end == '-') {
            const char *p = end + 1;
            last = (unsigned)parse_cp(p, &end);
            if (!end || end == p || *end != '\0') { fprintf(stderr, "bad range: %s\n", argv[i]); return 1; }
        } else if (*end != '\0') {
            fprintf(stderr, "bad range: %s\n", argv[i]); return 1;
        }
        if (last < first) { unsigned t = first; first = last; last = t; }
        ranges[nr].first = first;
        ranges[nr].last = last;
        nr++;
    }
    if (nr == 0) { fprintf(stderr, "no ranges\n"); return 1; }

    FT_Library lib;
    FT_Face face;
    if (FT_Init_FreeType(&lib)) { fprintf(stderr, "FT_Init_FreeType failed\n"); return 1; }
    if (FT_New_Face(lib, font_path, 0, &face)) { fprintf(stderr, "FT_New_Face failed\n"); return 1; }
    if (FT_Set_Pixel_Sizes(face, 0, px)) { fprintf(stderr, "FT_Set_Pixel_Sizes failed\n"); return 1; }

    int adv = face->size->metrics.max_advance / 64;
    int asc = face->size->metrics.ascender / 64;
    int desc = -face->size->metrics.descender / 64;
    int pad = (ch - (asc + desc)) / 2;
    int baseline = pad + asc;
    int origin_x = (cw - adv) / 2;

    static unsigned codepoints[MAX_CODEPOINTS];
    unsigned count = 0;
    for (unsigned r = 0; r < nr; r++) {
        for (unsigned cp = ranges[r].first; cp <= ranges[r].last; cp++) {
            if (count >= MAX_CODEPOINTS) {
                fprintf(stderr, "too many codepoints\n");
                return 1;
            }
            if (FT_Get_Char_Index(face, cp) == 0)
                continue;
            int dup = 0;
            for (unsigned k = 0; k < count; k++) {
                if (codepoints[k] == cp) { dup = 1; break; }
            }
            if (!dup)
                codepoints[count++] = cp;
        }
    }
    if (count == 0) { fprintf(stderr, "no glyphs generated\n"); return 1; }

    unsigned char (*glyphs)[MAX_CELL_H][MAX_CELL_W] = calloc(count, sizeof(*glyphs));
    if (!glyphs) { fprintf(stderr, "out of memory\n"); return 1; }
    for (unsigned i = 0; i < count; i++) {
        FT_UInt gi = FT_Get_Char_Index(face, codepoints[i]);
        if (gi == 0)
            continue;
        if (FT_Load_Glyph(face, gi, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0)
            continue;
        FT_GlyphSlot slot = face->glyph;
        FT_Bitmap *bm = &slot->bitmap;
        int dx = origin_x + slot->bitmap_left;
        int dy = baseline - slot->bitmap_top;
        for (unsigned int y = 0; y < bm->rows; y++) {
            for (unsigned int x = 0; x < bm->width; x++) {
                int px_ = dx + (int)x, py_ = dy + (int)y;
                if (px_ < 0 || px_ >= cw || py_ < 0 || py_ >= ch)
                    continue;
                const unsigned char *row = bm->buffer + (long)y * bm->pitch;
                unsigned char v = 0;
                if (bm->pixel_mode == FT_PIXEL_MODE_GRAY && bm->num_grays > 1)
                    v = row[x] * 255u / (bm->num_grays - 1);
                else if (bm->pixel_mode == FT_PIXEL_MODE_MONO)
                    v = (row[x / 8] & (0x80u >> (x % 8))) ? 255 : 0;
                if (v > glyphs[i][py_][px_])
                    glyphs[i][py_][px_] = v;
            }
        }
    }

    FILE *out = fopen(out_path, "wb");
    if (!out) { perror("fopen"); free(glyphs); return 1; }
    unsigned char hdr[16];
    memcpy(hdr, "DFNT", 4);
    hdr[4] = 1;
    hdr[5] = (unsigned char)cw;
    hdr[6] = (unsigned char)ch;
    hdr[7] = 8;
    hdr[8] = (unsigned char)(count & 0xFF);
    hdr[9] = (unsigned char)((count >> 8) & 0xFF);
    hdr[10] = (unsigned char)((count >> 16) & 0xFF);
    hdr[11] = (unsigned char)((count >> 24) & 0xFF);
    hdr[12] = hdr[13] = hdr[14] = hdr[15] = 0;
    fwrite(hdr, 1, sizeof(hdr), out);
    for (unsigned i = 0; i < count; i++) {
        unsigned char cp[4];
        cp[0] = (unsigned char)(codepoints[i] & 0xFF);
        cp[1] = (unsigned char)((codepoints[i] >> 8) & 0xFF);
        cp[2] = (unsigned char)((codepoints[i] >> 16) & 0xFF);
        cp[3] = (unsigned char)((codepoints[i] >> 24) & 0xFF);
        fwrite(cp, 1, 4, out);
        for (int y = 0; y < ch; y++)
            fwrite(glyphs[i][y], 1, (size_t)cw, out);
    }
    fclose(out);
    free(glyphs);
    printf("font: %s %s\n", face->family_name, face->style_name);
    printf("cell=%dx%d px=%d adv=%d asc=%d desc=%d baseline=%d glyphs=%u -> %s\n",
           cw, ch, px, adv, asc, desc, baseline, count, out_path);
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return 0;
}
