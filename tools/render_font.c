/* Генератор fbfont.h: рендерит глифы TTF в 8-битные alpha-маски ячеек.
 * Использование: render_font <font.ttf> <cell_w> <cell_h> <pixel_size> <first_cp> <last_cp> <out.h> */
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CELL_W 64
#define MAX_CELL_H 64

int main(int argc, char **argv) {
    if (argc != 8) {
        fprintf(stderr, "Usage: %s font.ttf cell_w cell_h pixel_size first_cp last_cp out.h\n", argv[0]);
        return 1;
    }
    const char *font_path = argv[1];
    int cw = atoi(argv[2]), ch = atoi(argv[3]), px = atoi(argv[4]);
    int first = (int)strtol(argv[5], 0, 0), last = (int)strtol(argv[6], 0, 0);
    const char *out_path = argv[7];
    if (cw < 1 || cw > MAX_CELL_W || ch < 1 || ch > MAX_CELL_H ||
        px < 1 || px > MAX_CELL_H || first > '?' || first < 0 ||
        last < '?' || last > 255) {
        fprintf(stderr, "Invalid atlas dimensions or character range (must include '?')\n");
        return 1;
    }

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
    printf("font: adv=%d asc=%d desc=%d baseline=%d cell=%dx%d px=%d range=0x%x..0x%x\n",
           adv, asc, desc, baseline, cw, ch, px, first, last);

    FILE *out = fopen(out_path, "w");
    if (!out) { perror("fopen"); return 1; }

    fprintf(out, "/* Сгенерировано tools/render_font: %s %s.\n", face->family_name, face->style_name);
    fprintf(out, " * Лицензия стандартного шрифта: DejaVu-LICENSE. */\n");
    fprintf(out, "#ifndef FBFONT_H\n#define FBFONT_H\n\n");
    fprintf(out, "#define FBFONT_CELL_W %d\n#define FBFONT_CELL_H %d\n", cw, ch);
    fprintf(out, "#define FBFONT_FIRST 0x%02X\n#define FBFONT_COUNT %d\n\n", first, last - first + 1);
    fprintf(out, "/* 8-битный alpha-канал на пиксель, row-major, для кодовых точек FBFONT_FIRST..+COUNT-1 */\n");
    fprintf(out, "static const unsigned char fbfont_glyphs[FBFONT_COUNT][FBFONT_CELL_H][FBFONT_CELL_W] = {\n");

    for (int cp = first; cp <= last; cp++) {
        unsigned char cell[MAX_CELL_H][MAX_CELL_W];
        memset(cell, 0, sizeof cell);

        if (FT_Load_Char(face, (FT_ULong)cp, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) == 0) {
            FT_GlyphSlot slot = face->glyph;
            FT_Bitmap *bm = &slot->bitmap;
            int origin_x = (cw - adv) / 2;
            int dx = origin_x + slot->bitmap_left;
            int dy = baseline - slot->bitmap_top;
            for (unsigned int y = 0; y < bm->rows; y++) {
                for (unsigned int x = 0; x < bm->width; x++) {
                    int px_ = dx + (int)x, py_ = dy + (int)y;
                    if (px_ >= 0 && px_ < cw && py_ >= 0 && py_ < ch) {
                        const unsigned char *row = bm->buffer + (long)y * bm->pitch;
                        unsigned char v = 0;
                        if (bm->pixel_mode == FT_PIXEL_MODE_GRAY && bm->num_grays > 1)
                            v = row[x] * 255u / (bm->num_grays - 1);
                        else if (bm->pixel_mode == FT_PIXEL_MODE_MONO)
                            v = (row[x / 8] & (0x80u >> (x % 8))) ? 255 : 0;
                        /* max, чтобы не затирать, если глиф чуть больше ячейки */
                        if (v > cell[py_][px_]) cell[py_][px_] = v;
                    }
                }
            }
        }

        fprintf(out, "    {\n");
        for (int y = 0; y < ch; y++) {
            fprintf(out, "        {");
            for (int x = 0; x < cw; x++)
                fprintf(out, "%3d%s", cell[y][x], x + 1 < cw ? ", " : "");
            fprintf(out, "},\n");
        }
        fprintf(out, "    }, /* 0x%02X '%c' */\n", cp, (cp >= 32 && cp < 127) ? cp : '?');
    }

    fprintf(out, "};\n\n#endif /* FBFONT_H */\n");
    fclose(out);

    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return 0;
}
