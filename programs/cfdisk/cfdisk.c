/* cfdisk-style partition editor for MBR disks: a native re-implementation
 * of the util-linux cfdisk user interface (see en.wikipedia.org/wiki/Cfdisk)
 * for deltaos. Same screen layout and workflow as the Linux tool: disk
 * info header, partition table with free-space rows, bottom menu
 * [Sizes] [Delete] [Help] [Quit] [Tools] [Write], and modal dialogs for
 * sizes, partition type, confirmation and tools. Navigation uses the
 * arrow keys / Tab / Enter exactly like the original; j/k/h/l work too.
 *
 * Changes are held in memory until confirmed via [Write]. GPT disks are
 * displayed read-only: editing GPT safely needs header/entry CRCs, which
 * this editor does not fake. */
/* cfdisk for DeltaOS — user-space ELF program (programs/cfdisk.elf).
 *
 * This is the full util-linux-style cfdisk TUI, moved out of the kernel:
 * the same screen layout, dialogs and key handling that used to live in
 * kernel/cfdisk.c. All hardware access goes through the libdelta syscall
 * shim (libdelta.h/libdelta.c) over int 0x80: VGA cells, keyboard,
 * block devices and cache invalidation. Partition-table parsing helpers
 * (part_mbr_*) are linked in from drivers/filesystem/part.c, which talks
 * to the shim's block_read()/block_write() like it does in the kernel.
 *
 * Build: the top-level Makefile discovers this directory, builds
 * programs/cfdisk.elf with the shared programs/common/ objects and
 * copies it to /programs/cfdisk.elf on the FAT32 disk image (extra
 * sources: extra_sources.txt next to this file; see
 * Documents/PROGRAMS.md). Run in DeltaOS: cd programs, then
 * ./cfdisk.elf (a bare drive number may follow, e.g. ./cfdisk.elf 1;
 * default is the shell's current drive). Entry: delta_main() below
 * forwards to cfdisk_main(). */
#include "libdelta.h"

/* Print to both VGA and serial (used for early error messages before
 * the TUI takes over the screen). */
static void both_print(const char *s)
{
    vga_print(s);
    serial_print(s);
}

/* ---- shadow framebuffer ---------------------------------------------
 * Draw functions render into scr_*; screen_present() blits only cells
 * that changed since the last presentation. Row 0 is the shell status
 * bar and is never touched. This avoids any flicker: idle loops and
 * redraws of an unchanged screen cost zero VGA writes. */
#define SCR_ROWS 25
#define SCR_COLS 80
#define BG VGA_BLUE
#define FG VGA_LIGHTGRAY
static char scr_ch[SCR_ROWS][SCR_COLS];
static unsigned short scr_fg[SCR_ROWS][SCR_COLS];
static unsigned short scr_bg[SCR_ROWS][SCR_COLS];
static char shown_ch[SCR_ROWS][SCR_COLS];
static unsigned short shown_fg[SCR_ROWS][SCR_COLS];
static unsigned short shown_bg[SCR_ROWS][SCR_COLS];
static int shown_valid; /* 0 = screen content unknown, present everything */
/* Visible width in cells: 80 in text mode, but only 66 in the 800x600
 * graphics mode (12px cells). Everything drawn by the TUI is clipped
 * to this width so nothing falls off the right edge. */
static int scr_cols = 80;

static void put_text(int x, int y, const char *text, unsigned short fg, unsigned short bg)
{
    int i;
    if (y < 0 || y >= SCR_ROWS) return;
    for (i = 0; text[i] && x + i >= 0 && x + i < scr_cols; ++i) {
        scr_ch[y][x + i] = text[i];
        scr_fg[y][x + i] = fg;
        scr_bg[y][x + i] = bg;
    }
}

static void clear_row(int y)
{
    int x;
    if (y < 0 || y >= SCR_ROWS) return;
    for (x = 0; x < scr_cols; ++x) {
        scr_ch[y][x] = ' ';
        scr_fg[y][x] = FG;
        scr_bg[y][x] = BG;
    }
}

static void fill_screen(void)
{
    int y;
    for (y = 1; y < SCR_ROWS; ++y) clear_row(y);
}

static void screen_present(void)
{
    int x, y;
    for (y = 1; y < SCR_ROWS; ++y) {
        for (x = 0; x < scr_cols; ++x) {
            if (!shown_valid || scr_ch[y][x] != shown_ch[y][x] ||
                scr_fg[y][x] != shown_fg[y][x] || scr_bg[y][x] != shown_bg[y][x]) {
                vga_put_cell(x, y, scr_ch[y][x], scr_fg[y][x], scr_bg[y][x]);
                shown_ch[y][x] = scr_ch[y][x];
                shown_fg[y][x] = scr_fg[y][x];
                shown_bg[y][x] = scr_bg[y][x];
            }
        }
    }
    shown_valid = 1;
}

/* ---- tiny string builders ------------------------------------------- */
static unsigned app_uint(char *buf, unsigned len, unsigned value)
{
    char tmp[12];
    unsigned n = 0;
    if (!value) tmp[n++] = '0';
    while (value) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    while (n) buf[len++] = tmp[--n];
    buf[len] = '\0';
    return len;
}

static unsigned app_text(char *buf, unsigned len, const char *text)
{
    while (*text) buf[len++] = *text++;
    buf[len] = '\0';
    return len;
}

/* Left-justify: pad with spaces up to width (no-op if already wider). */
static unsigned app_pad(char *buf, unsigned len, unsigned width)
{
    while (len < width) buf[len++] = ' ';
    buf[len] = '\0';
    return len;
}

/* Right-justify a number in a field of the given width. */
static unsigned app_uint_rj(char *buf, unsigned len, unsigned value, unsigned width)
{
    char tmp[12];
    unsigned n = 0;
    unsigned start = len;
    if (!value) tmp[n++] = '0';
    while (value) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    while (len - start + n < width) buf[len++] = ' ';
    while (n) buf[len++] = tmp[--n];
    buf[len] = '\0';
    return len;
}

/* Right-justify a string in a field of the given width. */
static unsigned app_text_rj(char *buf, unsigned len, const char *text, unsigned width)
{
    unsigned tn = 0;
    while (text[tn]) ++tn;
    while (tn < width) { buf[len++] = ' '; ++tn; }
    while (*text) buf[len++] = *text++;
    buf[len] = '\0';
    return len;
}

/* util-linux style human size without space: "512B", "63M", "48.8M". */
static void human_size(char *buf, unsigned capacity, uint32_t sectors)
{
    static const char suffix[] = "KMGT";
    uint64_t bytes = (uint64_t)sectors * 512u;
    unsigned len = 0;
    unsigned u;
    buf[0] = '\0';
    if (bytes < 1024) {
        len = app_uint(buf, len, (unsigned)bytes);
        buf[len++] = 'B'; buf[len] = '\0';
        return;
    }
    for (u = 0; u < 4; ++u) {
        uint64_t unit = 1024ULL << (10 * u);
        if (bytes < unit * 1024 || u == 3) {
            uint64_t whole = bytes / unit;
            unsigned tenths = (unsigned)(((bytes % unit) * 10 + unit / 2) / unit);
            len = app_uint(buf, len, (unsigned)whole);
            if (tenths && tenths < 10 && (bytes % unit)) {
                buf[len++] = '.';
                buf[len++] = (char)('0' + tenths);
            }
            if (len + 1 < capacity) { buf[len++] = suffix[u]; buf[len] = '\0'; }
            return;
        }
    }
}

/* Header size with space: "64 MiB", "1.5 GiB" (util-linux format). */
static void human_size_spaced(char *buf, unsigned capacity, uint32_t sectors)
{
    char plain[16];
    unsigned len = 0;
    unsigned i;
    human_size(plain, sizeof(plain), sectors);
    for (i = 0; plain[i] && plain[i] != 'K' && plain[i] != 'M' &&
         plain[i] != 'G' && plain[i] != 'T' && plain[i] != 'B'; ++i)
        if (len + 1 < capacity) buf[len++] = plain[i];
    if (plain[i] == 'B') {           /* plain bytes: no unit conversion */
        if (len + 1 < capacity) buf[len++] = 'B';
        buf[len] = '\0';
        return;
    }
    if (len + 2 < capacity && plain[i]) {
        buf[len++] = plain[i];
        buf[len++] = 'i';
        buf[len++] = 'B';
    }
    buf[len] = '\0';
}

/* libfdisk-style type names for MBR type bytes. */
static const char *mbr_type_name(unsigned type)
{
    switch (type) {
    case 0x01: return "W95 FAT12";
    case 0x04: return "FAT16 <32M";
    case 0x06: return "W95 FAT16";
    case 0x07: return "HPFS/NTFS/exFAT";
    case 0x0B: return "W95 FAT32";
    case 0x0C: return "W95 FAT32 (LBA)";
    case 0x0E: return "W95 FAT16 (LBA)";
    case 0x05: return "DOS extended";
    case 0x0F: return "W95 Ext'd (LBA)";
    case 0x82: return "Linux swap / Solaris";
    case 0x83: return "Linux";
    case 0xEE: return "GPT";
    default:   return "Unknown";
    }
}

/* Types offered by the partition-type dialog, in display order. */
static const struct { unsigned char id; const char *name; } type_list[] = {
    { 0x83, "Linux" },
    { 0x07, "HPFS/NTFS/exFAT" },
    { 0x0C, "W95 FAT32 (LBA)" },
    { 0x0B, "W95 FAT32" },
    { 0x0E, "W95 FAT16 (LBA)" },
    { 0x06, "W95 FAT16" },
    { 0x01, "W95 FAT12" },
    { 0x82, "Linux swap / Solaris" },
    { 0x05, "DOS extended" },
    { 0x0F, "W95 Ext'd (LBA)" },
};
#define TYPE_COUNT (sizeof(type_list) / sizeof(type_list[0]))

struct cfdisk_state {
    unsigned drive;
    uint32_t total_sectors;
    char devname[16];          /* "/dev/sda" */
    char model[48];
    int is_gpt;
    int whole_disk_fs;
    part_table_t gpt_table;    /* GPT display mode */
    mbr_entry_t work[4];       /* MBR editing state */
    uint32_t disk_id;          /* MBR signature at offset 440 */
    int id_set;                /* disk_id edited, pending write */
    int dirty;                 /* unsaved changes */
    int extra_info;            /* 'x': extra data in the info box */
    char message[96];
    int message_error;
};

static void set_message(struct cfdisk_state *st, const char *text)
{
    unsigned i = 0;
    st->message_error = 0;
    while (text[i] && i + 1 < sizeof(st->message)) {
        st->message[i] = text[i];
        ++i;
    }
    st->message[i] = '\0';
}

static void set_error_message(struct cfdisk_state *st, const char *text)
{
    set_message(st, text);
    st->message_error = 1;
}

/* ---- table rows: partitions and free spaces interleaved ------------- */
typedef struct {
    int is_free;
    int slot;             /* 0..3 for a partition row, -1 for free space */
    uint32_t start;
    uint32_t end;         /* inclusive */
} row_t;

static row_t rows[16];
static unsigned row_count;

static void build_rows(struct cfdisk_state *st)
{
    /* Present partitions sorted by start sector. */
    int order[4];
    unsigned n = 0, i, j;
    uint32_t cursor = 0;
    row_count = 0;
    if (st->is_gpt) return; /* GPT rows come from gpt_table directly */
    for (i = 0; i < 4; ++i)
        if (st->work[i].present) order[n++] = (int)i;
    for (i = 0; i < n; ++i)
        for (j = i + 1; j < n; ++j)
            if (st->work[order[j]].start < st->work[order[i]].start) {
                int t = order[i]; order[i] = order[j]; order[j] = t;
            }
    for (i = 0; i < n; ++i) {
        const mbr_entry_t *e = &st->work[order[i]];
        uint32_t end = e->start + e->count - 1;
        if (e->count && e->start > cursor && row_count < 16) {
            rows[row_count].is_free = 1;
            rows[row_count].slot = -1;
            rows[row_count].start = cursor;
            rows[row_count].end = e->start - 1;
            ++row_count;
        }
        if (row_count < 16) {
            rows[row_count].is_free = 0;
            rows[row_count].slot = order[i];
            rows[row_count].start = e->start;
            rows[row_count].end = end;
            ++row_count;
        }
        if (end + 1 > cursor) cursor = end + 1;
    }
    if (st->total_sectors && cursor < st->total_sectors && row_count < 16) {
        rows[row_count].is_free = 1;
        rows[row_count].slot = -1;
        rows[row_count].start = cursor;
        rows[row_count].end = st->total_sectors - 1;
        ++row_count;
    }
}

static int find_row_of_slot(int slot)
{
    unsigned i;
    for (i = 0; i < row_count; ++i)
        if (!rows[i].is_free && rows[i].slot == slot) return (int)i;
    return -1;
}

/* Small string helpers (the project string.h has no strcmp). */
static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int str_eq_ci(const char *a, const char *b)
{
    for (;;) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        if (!ca) return 1;
        ++a; ++b;
    }
}

/* Bottom menus, exactly as util-linux cfdisk composes them: the items
 * depend on whether a partition or free space is selected. */
static const char *menu_partition[] = {
    "Bootable", "Delete", "Resize", "Quit", "Type", "Help", "Write", "Dump"
};
static const char *menu_free[] = {
    "New", "Quit", "Help", "Write", "Dump"
};
static const char *menu_gpt[] = {
    "Help", "Quit", "Dump"
};
#define MENU_PARTITION_COUNT 8
#define MENU_FREE_COUNT 5
#define MENU_GPT_COUNT 3

static const char **current_menu(struct cfdisk_state *st, unsigned row_sel,
                                 unsigned *count)
{
    if (st->is_gpt) {
        *count = MENU_GPT_COUNT;
        return menu_gpt;
    }
    if (row_sel < row_count && !rows[row_sel].is_free) {
        *count = MENU_PARTITION_COUNT;
        return menu_partition;
    }
    *count = MENU_FREE_COUNT;
    return menu_free;
}

static const char *menu_hint(const char *item)
{
    if (str_eq(item, "Bootable")) return "Toggle bootable flag";
    if (str_eq(item, "Delete"))   return "Delete the current partition";
    if (str_eq(item, "Resize"))   return "Reduce or enlarge the current partition";
    if (str_eq(item, "Quit"))     return "Quit program without writing changes";
    if (str_eq(item, "Type"))     return "Change the partition type";
    if (str_eq(item, "Help"))     return "Show help screen";
    if (str_eq(item, "Write"))    return "Write partition table to disk";
    if (str_eq(item, "Dump"))     return "Dump partition table to sfdisk script";
    if (str_eq(item, "New"))      return "Create new partition from free space";
    return "";
}

/* Column widths shared by header and MBR rows. */
/* Compact widths: the whole table (including the Type column start)
 * must fit the 66-column graphics console, not just 80-column text. */
#define COL_DEV 10   /* "/dev/sda1 " */
#define COL_BOOT 4   /* "Boot" */
#define COL_START 9
#define COL_END 9
#define COL_SECTORS 8
#define COL_SIZE 5   /* right-justified, e.g. "  63M" */
#define COL_ID 3     /* space + up to 2 hex digits, left-aligned */

static void draw_main(struct cfdisk_state *st, unsigned row_sel,
                      unsigned menu_sel, int focus_menu, unsigned table_offset)
{
    char line[192];
    char size[16];
    unsigned len, i;
    int y;

    (void)focus_menu; /* selection highlight does not depend on focus */
    fill_screen();
    put_text(0, 1, "cfdisk (util-linux 2.41.3)", VGA_WHITE, BG);

    len = 0; line[0] = '\0';
    len = app_text(line, len, "Disk: ");
    len = app_text(line, len, st->devname);
    put_text(0, 3, line, FG, BG);

    len = 0; line[0] = '\0';
    len = app_text(line, len, "Size: ");
    human_size_spaced(size, sizeof(size), st->total_sectors);
    len = app_text(line, len, size);
    len = app_text(line, len, ", ");
    len = app_uint(line, len, st->total_sectors * 512u);
    len = app_text(line, len, " bytes, ");
    len = app_uint(line, len, st->total_sectors);
    len = app_text(line, len, " sectors");
    put_text(0, 4, line, FG, BG);

    put_text(0, 5, "Units: sectors of 1 * 512 = 512 bytes", FG, BG);
    put_text(0, 6, "Sector size (logical/physical): 512 bytes / 512 bytes", FG, BG);
    put_text(0, 7, "I/O size (minimum/optimal): 512 bytes / 512 bytes", FG, BG);

    len = 0; line[0] = '\0';
    len = app_text(line, len, "Disklabel type: ");
    len = app_text(line, len, st->is_gpt ? "gpt" : "dos");
    if (!st->is_gpt && st->disk_id) {
        static const char hexd[] = "0123456789abcdef";
        unsigned sh;
        len = app_text(line, len, ", identifier: 0x");
        for (sh = 28;; sh -= 4) {
            line[len++] = hexd[(st->disk_id >> sh) & 0xFu];
            if (!sh) break;
        }
        line[len] = '\0';
    }
    put_text(0, 8, line, FG, BG);

    /* Table header. */
    len = 0; line[0] = '\0';
    len = app_text(line, len, "Device");  len = app_pad(line, len, COL_DEV);
    if (!st->is_gpt) { len = app_text(line, len, "Boot"); len = app_pad(line, len, COL_DEV + COL_BOOT); }
    {
        unsigned base = len;
        len = app_text(line, len, "Start");
        /* right-justify the word within COL_START */
        {
            unsigned w = COL_START, have = 5, k;
            char tmp[16]; unsigned tn = 0;
            for (k = 0; k < have; ++k) tmp[tn++] = line[base + k];
            len = base;
            while (len - base + tn < w) line[len++] = ' ';
            for (k = 0; k < tn; ++k) line[len++] = tmp[k];
            line[len] = '\0';
        }
    }
    {
        const char *words[3] = { "End", "Sectors", "Size" };
        unsigned widths[3] = { COL_END, COL_SECTORS, COL_SIZE };
        unsigned w;
        for (w = 0; w < 3; ++w) {
            unsigned base = len, k, tn = 0;
            char tmp[16];
            while (words[w][tn]) { tmp[tn] = words[w][tn]; ++tn; }
            while (len - base + tn < widths[w]) line[len++] = ' ';
            for (k = 0; k < tn; ++k) line[len++] = tmp[k];
            line[len] = '\0';
        }
    }
    if (!st->is_gpt) {
        len = app_text(line, len, " Id");
        len = app_pad(line, len, COL_DEV + COL_BOOT + COL_START + COL_END +
                                COL_SECTORS + COL_SIZE + COL_ID);
        len = app_text(line, len, "Type");
    } else {
        len = app_pad(line, len, COL_DEV + COL_START + COL_END +
                                COL_SECTORS + COL_SIZE + 1);
        len = app_text(line, len, "Type");
    }
    put_text(2, 10, line, FG, BG);

    y = 11;
    if (st->is_gpt) {
        for (i = table_offset; i < st->gpt_table.count && y <= 18; ++i, ++y) {
            const part_entry_t *p = &st->gpt_table.parts[i];
            unsigned short fg = FG, bg = BG;
            len = 0; line[0] = '\0';
            len = app_text(line, len, st->devname);
            line[len++] = (char)('0' + (p->slot % 10)); line[len] = '\0';
            len = app_pad(line, len, COL_DEV);
            len = app_uint_rj(line, len, p->start, COL_START);
            len = app_uint_rj(line, len, p->start + p->count - 1, COL_END);
            len = app_uint_rj(line, len, p->count, COL_SECTORS);
            human_size(size, sizeof(size), p->count);
            len = app_text_rj(line, len, size, COL_SIZE);
            len = app_text(line, len, " ");
            len = app_text(line, len,
                           p->type == GPT_MS_BASIC ? "Microsoft basic data" :
                           p->type == GPT_EFI_SYSTEM ? "EFI System" :
                           p->type == GPT_LINUX_FS ? "Linux filesystem" : "Unknown");
            if (i == row_sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
            put_text(2, y, line, fg, bg);
            if (i == row_sel) put_text(0, y, ">>", fg, bg);
        }
    } else {
        for (i = table_offset; i < row_count && y <= 18; ++i, ++y) {
            const row_t *r = &rows[i];
            unsigned short fg = FG, bg = BG;
            len = 0; line[0] = '\0';
            if (!r->is_free) {
                const mbr_entry_t *e = &st->work[r->slot];
                len = app_text(line, len, st->devname);
                line[len++] = (char)('0' + (r->slot + 1)); line[len] = '\0';
                len = app_pad(line, len, COL_DEV);
                len = app_text(line, len, e->bootable ? "*" : "");
                len = app_pad(line, len, COL_DEV + COL_BOOT);
                len = app_uint_rj(line, len, e->start, COL_START);
                len = app_uint_rj(line, len, r->end, COL_END);
                len = app_uint_rj(line, len, e->count, COL_SECTORS);
                human_size(size, sizeof(size), e->count);
                len = app_text_rj(line, len, size, COL_SIZE);
                len = app_text(line, len, " ");
                {
                    static const char hexd[] = "0123456789abcdef";
                    line[len++] = hexd[(e->type >> 4) & 0xF];
                    line[len++] = hexd[e->type & 0xF];
                    line[len] = '\0';
                    /* libfdisk prints the id without zero padding for
                     * single-digit values ("c", "7"): drop a leading 0 */
                    if (line[len - 2] == '0') {
                        line[len - 2] = line[len - 1];
                        line[len - 1] = '\0';
                        --len;
                    }
                }
                len = app_pad(line, len, COL_DEV + COL_BOOT + COL_START + COL_END + COL_SECTORS + COL_SIZE + COL_ID);
                len = app_text(line, len, mbr_type_name(e->type));
            } else {
                len = app_pad(line, len, COL_DEV + COL_BOOT);
                len = app_uint_rj(line, len, r->start, COL_START);
                len = app_uint_rj(line, len, r->end, COL_END);
                len = app_uint_rj(line, len, r->end - r->start + 1, COL_SECTORS);
                human_size(size, sizeof(size), r->end - r->start + 1);
                len = app_text_rj(line, len, size, COL_SIZE);
                len = app_pad(line, len, COL_DEV + COL_BOOT + COL_START + COL_END + COL_SECTORS + COL_SIZE + COL_ID);
                len = app_text(line, len, "Free space");
            }
            if (i == row_sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
            put_text(2, y, line, fg, bg);
            if (i == row_sel) put_text(0, y, ">>", fg, bg);
        }
    }

    /* Info box (rows 19-22): details of the selected line, like the
     * boxed "Partition type: ..." area in util-linux cfdisk. */
    {
        char info1[96];
        char info2[96];
        unsigned ilen = 0;
        info1[0] = '\0'; info2[0] = '\0';
        if (st->is_gpt) {
            const part_entry_t *p = (row_sel < st->gpt_table.count)
                ? &st->gpt_table.parts[row_sel] : 0;
            ilen = app_text(info1, ilen, "Partition type: ");
            ilen = app_text(info1, ilen, p ?
                (p->type == GPT_MS_BASIC ? "Microsoft basic data" :
                 p->type == GPT_EFI_SYSTEM ? "EFI System" :
                 p->type == GPT_LINUX_FS ? "Linux filesystem" : "Unknown") : "");
            if (st->extra_info)
                app_text(info2, 0, "GPT entries are read-only in deltaos cfdisk");
        } else if (row_sel < row_count && !rows[row_sel].is_free) {
            const mbr_entry_t *e = &st->work[rows[row_sel].slot];
            static const char hexd[] = "0123456789abcdef";
            ilen = app_text(info1, ilen, "Partition type: ");
            ilen = app_text(info1, ilen, mbr_type_name(e->type));
            ilen = app_text(info1, ilen, " (");
            line[0] = hexd[(e->type >> 4) & 0xFu];
            line[1] = hexd[e->type & 0xFu]; line[2] = '\0';
            ilen = app_text(info1, ilen, line);
            ilen = app_text(info1, ilen, ")");
            if (st->extra_info) {
                unsigned l2 = 0;
                l2 = app_text(info2, l2, "Filesystem: ");
                l2 = app_text(info2, l2, part_fs_name(part_probe_fs(st->drive, e->start)));
                l2 = app_text(info2, l2, e->bootable ? ", bootable" : ", not bootable");
            }
        } else if (row_sel < row_count) {
            ilen = app_text(info1, ilen, "Free space");
            if (st->extra_info) {
                unsigned l2 = 0;
                char sz[16];
                l2 = app_text(info2, l2, "Size: ");
                human_size(sz, sizeof(sz), rows[row_sel].end - rows[row_sel].start + 1);
                l2 = app_text(info2, l2, sz);
                l2 = app_text(info2, l2, " (");
                l2 = app_uint(info2, l2, rows[row_sel].end - rows[row_sel].start + 1);
                l2 = app_text(info2, l2, " sectors)");
            }
        }
        /* borders */
        {
            int x;
            for (x = 0; x < scr_cols; ++x)
                put_text(x, 19, "-", FG, BG);
            put_text(0, 19, "+", FG, BG);
            put_text(scr_cols - 1, 19, "+", FG, BG);
            for (x = 0; x < scr_cols; ++x)
                put_text(x, 22, "-", FG, BG);
            put_text(0, 22, "+", FG, BG);
            put_text(scr_cols - 1, 22, "+", FG, BG);
            put_text(0, 20, "|", FG, BG); put_text(scr_cols - 1, 20, "|", FG, BG);
            put_text(0, 21, "|", FG, BG); put_text(scr_cols - 1, 21, "|", FG, BG);
        }
        put_text(2, 20, info1, VGA_WHITE, BG);
        if (info2[0]) put_text(2, 21, info2, FG, BG);
    }

    /* Bottom menu (row 23) and hint/message line (row 24). */
    {
        const char **items;
        unsigned count, x = 1;
        items = current_menu(st, row_sel, &count);
        for (i = 0; i < count; ++i) {
            unsigned short fg = FG, bg = BG;
            char item[24];
            unsigned ilen = 0;
            ilen = app_text(item, ilen, "[");
            ilen = app_text(item, ilen, items[i]);
            ilen = app_text(item, ilen, "]");
            /* The selected item is always highlighted (like in Linux
             * cfdisk, where e.g. [Quit] starts out reversed). */
            if (i == menu_sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
            put_text((int)x, 23, item, fg, bg);
            x += ilen + 1;
        }
        if (st->message[0])
            put_text(0, 24, st->message,
                     st->message_error ? VGA_LIGHTRED : VGA_YELLOW, BG);
        else if (menu_sel < count)
            put_text(0, 24, menu_hint(items[menu_sel]), FG, BG);
    }
}

/* ---- modal dialogs ---------------------------------------------------
 * Each dialog redraws the main screen, draws a box over the shadow
 * framebuffer and presents; input is polled one key at a time and the
 * screen is redrawn only after a handled key (no flicker). */

static void draw_box(int x, int y, int w, int h, const char *title)
{
    int xx, yy;
    for (yy = y; yy < y + h; ++yy) {
        if (yy < 1 || yy >= SCR_ROWS) continue;
        for (xx = x; xx < x + w; ++xx) {
            if (xx < 0 || xx >= scr_cols) continue;
            scr_ch[yy][xx] = ' ';
            scr_fg[yy][xx] = FG;
            scr_bg[yy][xx] = BG;
        }
    }
    for (xx = x; xx < x + w; ++xx) {
        put_text(xx, y, "-", FG, BG);
        put_text(xx, y + h - 1, "-", FG, BG);
    }
    for (yy = y; yy < y + h; ++yy) {
        put_text(x, yy, "|", FG, BG);
        put_text(x + w - 1, yy, "|", FG, BG);
    }
    put_text(x, y, "+", FG, BG);
    put_text(x + w - 1, y, "+", FG, BG);
    put_text(x, y + h - 1, "+", FG, BG);
    put_text(x + w - 1, y + h - 1, "+", FG, BG);
    if (title) put_text(x + 2, y, title, VGA_WHITE, BG);
}

/* One-line text input in a centred box. Returns 1 on ENTER (text copied
 * to out), 0 on ESC. initial may be NULL. */
static int prompt_text(struct cfdisk_state *st, unsigned row_sel,
                       unsigned menu_sel, int focus_menu, unsigned offset,
                       const char *title, const char *label,
                       const char *initial, const char *hint,
                       const char *error, char *out, unsigned capacity)
{
    char buf[48];
    unsigned len = 0;
    if (initial)
        while (initial[len] && len + 1 < sizeof(buf)) {
            buf[len] = initial[len];
            ++len;
        }
    buf[len] = '\0';
    for (;;) {
        char shown[56];
        unsigned sl = 0;
        int key;
        draw_main(st, row_sel, menu_sel, focus_menu, offset);
        {
            int bw = scr_cols - 6, bx, inner, input_row;
            if (bw > 70) bw = 70;
            if (bw < 30) bw = scr_cols - 2;
            bx = (scr_cols - bw) / 2;
            inner = bw - 4;
            draw_box(bx, 9, bw, 7, title);
            /* Wrap the label at word boundaries into at most 2 lines so
             * the Linux-style write question fits a 66-column screen. */
            {
                char l1[80], l2[80];
                unsigned a = 0, b = 0, i2;
                int two = 0;
                const char *s = label;
                unsigned col = 0;
                *l1 = '\0'; *l2 = '\0';
                while (*s) {
                    unsigned wl = 0;
                    while (s[wl] && s[wl] != ' ') ++wl;
                    if (col && col + 1 + wl > (unsigned)inner) {
                        two = 1; /* s already points at the word start */
                        break;
                    }
                    if (col) l1[a++] = ' ';
                    for (i2 = 0; i2 < wl; ++i2) l1[a++] = s[i2];
                    col += wl + (col ? 1 : 0);
                    s += wl;
                    while (*s == ' ') ++s;
                }
                l1[a] = '\0';
                (void)b;
                if (two) {
                    a = 0;
                    while (*s && a + 1 < (unsigned)inner) l2[a++] = *s++;
                    l2[a] = '\0';
                }
                put_text(bx + 2, 11, l1, FG, BG);
                input_row = 12;
                if (two) {
                    put_text(bx + 2, 12, l2, FG, BG);
                    input_row = 13;
                }
            }
            while (buf[sl] && sl + 1 < sizeof(shown)) { shown[sl] = buf[sl]; ++sl; }
            shown[sl++] = '_';
            shown[sl] = '\0';
            put_text(bx + 2, input_row, shown, VGA_WHITE, BG);
            if (error && error[0])
                put_text(bx + 2, input_row + 1, error, VGA_LIGHTRED, BG);
            else if (hint)
                put_text(bx + 2, input_row + 1, hint, FG, BG);
        }
        screen_present();

        key = keyboard_poll_key();
        if (!key) continue;
        if (key == 27) return 0;                 /* ESC */
        if (key == '\n' || key == '\r') {
            unsigned i;
            for (i = 0; buf[i] && i + 1 < capacity; ++i) out[i] = buf[i];
            out[i] = '\0';
            return 1;
        }
        if (key == '\b' || key == 127 || key == KEY_DEL) {
            if (len) buf[--len] = '\0';
        } else if (key >= 32 && key < 127 && len + 1 < sizeof(buf)) {
            buf[len++] = (char)key;
            buf[len] = '\0';
        }
    }
}

/* util-linux size syntax: number [KiB|MiB|GiB|TiB|K|M|G|T|B|S].
 * No suffix means MiB; "S" means sectors. Returns 1 on success. */
static int parse_size_sectors(const char *s, uint32_t *out)
{
    uint64_t value = 0;
    uint64_t unit_bytes;
    uint64_t bytes, sectors;
    unsigned digits = 0;
    char c;
    while (*s == ' ') ++s;
    while (*s >= '0' && *s <= '9') {
        if (value > (1ULL << 52)) return 0;
        value = value * 10 + (uint64_t)(*s - '0');
        ++s; ++digits;
    }
    if (!digits) return 0;
    c = *s;
    if (c == '\0') {
        unit_bytes = 1024ULL * 1024ULL;
    } else if (c == 'S' || c == 's') {
        ++s;
        unit_bytes = 512;
    } else if (c == 'B' || c == 'b') {
        ++s;
        unit_bytes = 1;
    } else if (c == 'K' || c == 'k' || c == 'M' || c == 'm' ||
               c == 'G' || c == 'g' || c == 'T' || c == 't') {
        unsigned power = (c == 'K' || c == 'k') ? 1 :
                         (c == 'M' || c == 'm') ? 2 :
                         (c == 'G' || c == 'g') ? 3 : 4;
        unit_bytes = 1;
        while (power--) unit_bytes <<= 10;
        ++s;
        if (*s == 'i' || *s == 'I') ++s;
        if (*s == 'B' || *s == 'b') ++s;
    } else {
        return 0;
    }
    while (*s == ' ') ++s;
    if (*s != '\0') return 0;
    bytes = value * unit_bytes;
    sectors = (bytes + 511) / 512;
    if (!sectors || sectors > 0xFFFFFFFFULL) return 0;
    *out = (uint32_t)sectors;
    return 1;
}

/* Size prompt used by New ('n') and Resize ('r'): prefilled with the
 * default, ENTER on empty text accepts the default as well. */
static int prompt_size(struct cfdisk_state *st, unsigned row_sel,
                       unsigned menu_sel, int focus_menu, unsigned offset,
                       const char *label, const char *initial,
                       uint32_t default_sectors, uint32_t *out_sectors)
{
    char text[48];
    char next[48];
    unsigned i;
    const char *error = "";
    i = 0;
    if (initial)
        for (; initial[i] && i + 1 < sizeof(text); ++i) text[i] = initial[i];
    text[i] = '\0';
    for (;;) {
        if (!prompt_text(st, row_sel, menu_sel, focus_menu, offset,
                         "cfdisk", label, text,
                         "May be followed by M for MiB, G for GiB, T for TiB, or S for sectors.",
                         error, next, sizeof(next)))
            return 0;
        if (!next[0]) {
            *out_sectors = default_sectors;
            return 1;
        }
        if (parse_size_sectors(next, out_sectors))
            return 1;
        for (i = 0; next[i] && i + 1 < sizeof(text); ++i) text[i] = next[i];
        text[i] = '\0';
        error = "Invalid size - try again, or press ESC to cancel.";
    }
}

/* yes/no question exactly like the real cfdisk write prompt: the user
 * must type "yes" (a bare "y" is also accepted); ESC means no. */
static int confirm_dialog(struct cfdisk_state *st, unsigned row_sel,
                          unsigned menu_sel, int focus_menu, unsigned offset,
                          const char *question)
{
    char text[48];
    if (!prompt_text(st, row_sel, menu_sel, focus_menu, offset,
                     "cfdisk", question, "",
                     "Type \"yes\" or \"no\", or press ESC to leave this dialog.",
                     "", text, sizeof(text)))
        return 0;
    return str_eq_ci(text, "yes") || str_eq_ci(text, "y");
}

/* Partition-type list dialog ('t'): arrows + ENTER, ESC cancels. */
static int prompt_type(struct cfdisk_state *st, unsigned row_sel,
                       unsigned menu_sel, int focus_menu, unsigned offset,
                       unsigned char current, unsigned char *out_type)
{
    unsigned sel = 0, i;
    for (i = 0; i < TYPE_COUNT; ++i)
        if (type_list[i].id == current) sel = i;
    for (;;) {
        int key;
        draw_main(st, row_sel, menu_sel, focus_menu, offset);
        int tbx;
        {
            int bw = 44;
            if (bw > scr_cols - 4) bw = scr_cols - 4;
            tbx = (scr_cols - bw) / 2;
            draw_box(tbx, 5, bw, (int)TYPE_COUNT + 4, "Select partition type");
        }
        for (i = 0; i < TYPE_COUNT; ++i) {
            static const char hexd[] = "0123456789abcdef";
            char line[40];
            unsigned len = 0;
            unsigned short fg = FG, bg = BG;
            line[len++] = hexd[(type_list[i].id >> 4) & 0xF];
            line[len++] = hexd[type_list[i].id & 0xF];
            line[len++] = ' ';
            line[len++] = ' ';
            len = app_text(line, len, type_list[i].name);
            if (i == sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
            put_text(tbx + 2, 7 + (int)i, line, fg, bg);
        }
        put_text(tbx + 2, 7 + (int)TYPE_COUNT, "Arrows: select, ENTER: OK, ESC: cancel", FG, BG);
        screen_present();

        key = keyboard_poll_key();
        if (!key) continue;
        if (key == 27) return 0;
        if (key == '\n' || key == '\r') {
            *out_type = type_list[sel].id;
            return 1;
        }
        if (key == KEY_UP || key == 'k')
            sel = sel ? sel - 1 : TYPE_COUNT - 1;
        else if (key == KEY_DOWN || key == 'j')
            sel = (sel + 1) % TYPE_COUNT;
        else if (key == KEY_HOME || key == KEY_PGUP)
            sel = 0;
        else if (key == KEY_END || key == KEY_PGDN)
            sel = TYPE_COUNT - 1;
    }
}

/* 'h': full-screen help, any key returns (like the Linux original). */
static void show_help(void)
{
    static const char *lines[] = {
        "This is cfdisk, a curses-based disk partitioning program.",
        "It lets you create, delete, and modify partitions.",
        "Command  Meaning",
        "b  Toggle bootable flag       t  Change partition type",
        "d  Delete partition           u  Dump sfdisk script",
        "h  Print this screen          W  Write table (uppercase W)",
        "n  Create new partition       x  Toggle extra information",
        "q  Quit without writing       r  Resize current partition",
        "s  Fix partitions order",
        "",
        "Up/Down arrows move between partitions; Left/Right",
        "select a menu item, ENTER executes it. TAB switches",
        "between table and menu; j/k move too. ESC in a dialog",
        "returns to the main screen.",
        "",
        "Write asks you to type \"yes\" to confirm (like Linux).",
        "Changes are kept in memory until confirmed with Write.",
        "DeltaOS notes: GPT disks are read-only here. New",
        "partitions default to type 0x0c (W95 FAT32 LBA).",
        "",
        "",
        "",
        "Press a key to continue."
    };
    unsigned i;
    fill_screen();
    for (i = 0; i < sizeof(lines) / sizeof(lines[0]) && i < 24; ++i)
        put_text(0, 1 + (int)i, lines[i], FG, BG);
    screen_present();
    while (!keyboard_poll_key()) { }
}

/* 'u': dump the in-memory table as an sfdisk-compatible script. */
static void show_dump(struct cfdisk_state *st)
{
    char line[128];
    unsigned len, i;
    int y = 1;
    fill_screen();
    put_text(0, y++, "Dump (sfdisk script)", VGA_WHITE, BG);
    ++y;
    len = 0; line[0] = '\0';
    len = app_text(line, len, "label: ");
    len = app_text(line, len, st->is_gpt ? "gpt" : "dos");
    put_text(0, y++, line, FG, BG);
    if (!st->is_gpt) {
        static const char hexd[] = "0123456789abcdef";
        unsigned sh;
        len = 0; line[0] = '\0';
        len = app_text(line, len, "label-id: 0x");
        for (sh = 28;; sh -= 4) {
            line[len++] = hexd[(st->disk_id >> sh) & 0xFu];
            if (!sh) break;
        }
        line[len] = '\0';
        put_text(0, y++, line, FG, BG);
    }
    len = 0; line[0] = '\0';
    len = app_text(line, len, "device: ");
    len = app_text(line, len, st->devname);
    put_text(0, y++, line, FG, BG);
    put_text(0, y++, "unit: sectors", FG, BG);
    put_text(0, y++, "sector-size: 512", FG, BG);
    ++y;
    if (st->is_gpt) {
        for (i = 0; i < st->gpt_table.count && y < 22; ++i) {
            const part_entry_t *p = &st->gpt_table.parts[i];
            len = 0; line[0] = '\0';
            len = app_text(line, len, st->devname);
            len = app_uint(line, len, p->slot);
            len = app_text(line, len, " : start=");
            len = app_uint(line, len, p->start);
            len = app_text(line, len, ", size=");
            len = app_uint(line, len, p->count);
            len = app_text(line, len, ", type=");
            len = app_text(line, len,
                           p->type == GPT_MS_BASIC ? "Microsoft basic data" :
                           p->type == GPT_EFI_SYSTEM ? "EFI System" :
                           p->type == GPT_LINUX_FS ? "Linux filesystem" : "Unknown");
            put_text(0, y++, line, FG, BG);
        }
        put_text(0, y++, "# GPT entries are read-only in deltaos cfdisk", FG, BG);
    } else {
        build_rows(st);
        for (i = 0; i < 4 && y < 22; ++i) {
            static const char hexd[] = "0123456789abcdef";
            if (!st->work[i].present) continue;
            len = 0; line[0] = '\0';
            len = app_text(line, len, st->devname);
            line[len++] = (char)('0' + i + 1); line[len] = '\0';
            len = app_text(line, len, " : start=");
            len = app_uint(line, len, st->work[i].start);
            len = app_text(line, len, ", size=");
            len = app_uint(line, len, st->work[i].count);
            len = app_text(line, len, ", type=");
            if (st->work[i].type >= 16) line[len++] = hexd[(st->work[i].type >> 4) & 0xF];
            line[len++] = hexd[st->work[i].type & 0xF];
            line[len] = '\0';
            if (st->work[i].bootable)
                len = app_text(line, len, ", bootable");
            put_text(0, y++, line, FG, BG);
        }
        for (i = 0; i < row_count && y < 22; ++i) {
            if (!rows[i].is_free) continue;
            len = 0; line[0] = '\0';
            len = app_text(line, len, "# free space: start=");
            len = app_uint(line, len, rows[i].start);
            len = app_text(line, len, ", size=");
            len = app_uint(line, len, rows[i].end - rows[i].start + 1);
            put_text(0, y++, line, FG, BG);
        }
    }
    put_text(0, 24, "Press a key to continue.", FG, BG);
    screen_present();
    while (!keyboard_poll_key()) { }
}

static int first_free_slot(struct cfdisk_state *st)
{
    unsigned i;
    for (i = 0; i < 4; ++i)
        if (!st->work[i].present) return (int)i;
    return -1;
}

/* 'n': create a partition in the selected free extent (or the largest
 * one), after asking for its size like the original. Returns the new
 * row index, or -1 when cancelled/failed. */
static int do_new_partition(struct cfdisk_state *st, unsigned row_sel,
                            unsigned menu_sel, int focus_menu, unsigned offset)
{
    uint32_t extent_start, extent_count, wanted;
    char initial[16];
    int slot;
    if (st->whole_disk_fs) {
        set_error_message(st, "Disk contains a filesystem without a partition table.");
        return -1;
    }
    if (row_sel < row_count && rows[row_sel].is_free) {
        extent_start = rows[row_sel].start;
        extent_count = rows[row_sel].end - rows[row_sel].start + 1;
    } else if (!part_mbr_largest_free(st->work, st->total_sectors,
                                      &extent_start, &extent_count) || !extent_count) {
        set_error_message(st, "No free space for a new partition.");
        return -1;
    }
    slot = first_free_slot(st);
    if (slot < 0) {
        set_error_message(st, "No free MBR slot for a new partition.");
        return -1;
    }
    human_size(initial, sizeof(initial), extent_count);
    if (!prompt_size(st, row_sel, menu_sel, focus_menu, offset,
                     "Partition size:", initial, extent_count, &wanted))
        return -1;
    if (!wanted || wanted > extent_count) {
        set_error_message(st, "Partition size exceeds the free space.");
        return -1;
    }
    /* Align the start to 1 MiB (2048 sectors) when it still fits,
     * mirroring libfdisk's default alignment. */
    {
        uint32_t aligned = (extent_start + 2047u) & ~2047u;
        uint64_t extent_end = (uint64_t)extent_start + extent_count;
        if (extent_start == 0) aligned = 2048;
        if (aligned > extent_start && (uint64_t)aligned < extent_end) {
            if ((uint64_t)aligned + wanted > extent_end)
                wanted = (uint32_t)(extent_end - aligned);
            extent_start = aligned;
        }
    }
    st->work[slot].present = 1;
    st->work[slot].bootable = 0;
    st->work[slot].type = 0x0C; /* DeltaOS default: W95 FAT32 (LBA) */
    st->work[slot].start = extent_start;
    st->work[slot].count = wanted;
    st->dirty = 1;
    build_rows(st);
    return find_row_of_slot(slot);
}

/* 'r': change the selected partition's size after asking for it. */
static int do_resize_partition(struct cfdisk_state *st, unsigned row_sel,
                               unsigned menu_sel, int focus_menu, unsigned offset)
{
    int slot;
    uint32_t first, last, wanted;
    char initial[16];
    unsigned i;
    if (row_sel >= row_count || rows[row_sel].is_free) {
        set_error_message(st, "Select a partition to resize it.");
        return -1;
    }
    slot = rows[row_sel].slot;
    first = st->work[slot].start;
    last = st->total_sectors ? st->total_sectors - 1 : first;
    for (i = 0; i < 4; ++i) {
        if (i == (unsigned)slot || !st->work[i].present) continue;
        if (st->work[i].start > first && st->work[i].start - 1 < last)
            last = st->work[i].start - 1;
    }
    human_size(initial, sizeof(initial), st->work[slot].count);
    if (!prompt_size(st, row_sel, menu_sel, focus_menu, offset,
                     "New size:", initial, st->work[slot].count, &wanted))
        return -1;
    if (!wanted || (uint64_t)first + wanted - 1 > last) {
        set_error_message(st, "New size does not fit on this disk.");
        return -1;
    }
    st->work[slot].count = wanted;
    st->dirty = 1;
    build_rows(st);
    return find_row_of_slot(slot);
}

static int do_write(struct cfdisk_state *st)
{
    static unsigned char sector[512];
    if (st->is_gpt) {
        set_error_message(st, "GPT disks are read-only in deltaos cfdisk.");
        return 0;
    }
    if (st->whole_disk_fs) {
        set_error_message(st, "Disk contains a filesystem without a partition table.");
        return 0;
    }
    if (!block_read(st->drive, 0, sector)) {
        set_error_message(st, "Failed to read disk sector 0.");
        return 0;
    }
    part_mbr_encode(sector, st->work);
    if (!block_write(st->drive, 0, sector)) {
        set_error_message(st, "Failed to write the partition table to disk.");
        return 0;
    }
    st->dirty = 0;
    fs_invalidate_drive(st->drive);
    set_message(st, "The partition table has been written to disk.");
    return 1;
}

/* 's': renumber partitions in ascending start-sector order. */
static unsigned do_sort(struct cfdisk_state *st, unsigned row_sel)
{
    mbr_entry_t sorted[4];
    int selected_start = -1;
    unsigned i, j, n = 0;
    int changed = 0;
    if (row_sel < row_count && !rows[row_sel].is_free)
        selected_start = (int)st->work[rows[row_sel].slot].start;
    for (i = 0; i < 4; ++i)
        if (st->work[i].present) sorted[n++] = st->work[i];
    for (i = 0; i < n; ++i)
        for (j = i + 1; j < n; ++j)
            if (sorted[j].start < sorted[i].start) {
                mbr_entry_t tmp = sorted[i];
                sorted[i] = sorted[j];
                sorted[j] = tmp;
            }
    for (i = 0; i < 4; ++i) {
        mbr_entry_t empty;
        empty.present = 0; empty.bootable = 0; empty.type = 0;
        empty.start = 0; empty.count = 0;
        if (i < n) {
            if (!st->work[i].present || st->work[i].start != sorted[i].start)
                changed = 1;
            st->work[i] = sorted[i];
        } else {
            if (st->work[i].present) changed = 1;
            st->work[i] = empty;
        }
    }
    if (changed) {
        st->dirty = 1;
        set_message(st, "The partition table has been reordered.");
    } else {
        set_message(st, "Partitions are already in ascending order.");
    }
    build_rows(st);
    if (selected_start >= 0) {
        for (i = 0; i < row_count; ++i)
            if (!rows[i].is_free &&
                (int)st->work[rows[i].slot].start == selected_start)
                return i;
    }
    return row_count ? 0 : 0;
}

/* ---- actions shared by menu items and letter commands ---------------- */

static unsigned default_menu_sel(struct cfdisk_state *st, unsigned row_sel)
{
    if (st->is_gpt) return 1;                 /* Quit */
    if (row_sel < row_count && !rows[row_sel].is_free) return 3; /* Quit */
    return 1;                                 /* Quit in the free-space menu */
}

static void act_bootable(struct cfdisk_state *st, unsigned row_sel)
{
    int slot;
    if (st->is_gpt) {
        set_error_message(st, "GPT disks are read-only in deltaos cfdisk.");
        return;
    }
    if (row_sel >= row_count || rows[row_sel].is_free) {
        set_error_message(st, "Select a partition to toggle its bootable flag.");
        return;
    }
    slot = rows[row_sel].slot;
    st->work[slot].bootable = !st->work[slot].bootable;
    st->dirty = 1;
}

static void act_delete(struct cfdisk_state *st, unsigned *row_sel_io)
{
    unsigned row_sel = *row_sel_io;
    int slot;
    uint32_t deleted_start;
    unsigned i;
    if (st->is_gpt) {
        set_error_message(st, "GPT disks are read-only in deltaos cfdisk.");
        return;
    }
    if (row_sel >= row_count || rows[row_sel].is_free) {
        set_error_message(st, "Select a partition to delete it.");
        return;
    }
    slot = rows[row_sel].slot;
    deleted_start = st->work[slot].start;
    st->work[slot].present = 0;
    st->work[slot].bootable = 0;
    st->work[slot].type = 0;
    st->work[slot].start = 0;
    st->work[slot].count = 0;
    st->dirty = 1;
    build_rows(st);
    *row_sel_io = row_sel < row_count ? row_sel : (row_count ? row_count - 1 : 0);
    for (i = 0; i < row_count; ++i)
        if (rows[i].is_free && deleted_start >= rows[i].start &&
            deleted_start <= rows[i].end) {
            *row_sel_io = i;
            break;
        }
}

static void act_type(struct cfdisk_state *st, unsigned row_sel,
                     unsigned menu_sel, int focus_menu, unsigned offset)
{
    unsigned char new_type;
    int slot;
    if (st->is_gpt) {
        set_error_message(st, "GPT disks are read-only in deltaos cfdisk.");
        return;
    }
    if (row_sel >= row_count || rows[row_sel].is_free) {
        set_error_message(st, "Select a partition to change its type.");
        return;
    }
    slot = rows[row_sel].slot;
    if (prompt_type(st, row_sel, menu_sel, focus_menu, offset,
                    st->work[slot].type, &new_type)) {
        st->work[slot].type = new_type;
        st->dirty = 1;
    }
}

static void act_write(struct cfdisk_state *st, unsigned row_sel,
                      unsigned menu_sel, int focus_menu, unsigned offset)
{
    if (st->is_gpt || st->whole_disk_fs) {
        do_write(st); /* sets the precise error message */
        return;
    }
    if (confirm_dialog(st, row_sel, menu_sel, focus_menu, offset,
                       "Are you sure you want to write the partition table to disk?"))
        do_write(st);
    else
        set_message(st, "Partition table write aborted.");
}

static int act_quit(struct cfdisk_state *st, unsigned row_sel,
                    unsigned menu_sel, int focus_menu, unsigned offset)
{
    if (!st->dirty) return 1;
    return confirm_dialog(st, row_sel, menu_sel, focus_menu, offset,
                          "Quit program without writing changes?");
}

/* Executes the highlighted bottom-menu item. Returns 1 to quit. */
static int execute_menu_item(struct cfdisk_state *st, unsigned *row_sel_io,
                             unsigned menu_sel, int focus_menu, unsigned offset)
{
    const char **items;
    unsigned count;
    int r;
    items = current_menu(st, *row_sel_io, &count);
    if (menu_sel >= count) return 0;
    if (str_eq(items[menu_sel], "Bootable")) {
        act_bootable(st, *row_sel_io);
    } else if (str_eq(items[menu_sel], "Delete")) {
        act_delete(st, row_sel_io);
    } else if (str_eq(items[menu_sel], "Resize")) {
        r = do_resize_partition(st, *row_sel_io, menu_sel, focus_menu, offset);
        if (r >= 0) *row_sel_io = (unsigned)r;
    } else if (str_eq(items[menu_sel], "New")) {
        r = do_new_partition(st, *row_sel_io, menu_sel, focus_menu, offset);
        if (r >= 0) *row_sel_io = (unsigned)r;
    } else if (str_eq(items[menu_sel], "Type")) {
        act_type(st, *row_sel_io, menu_sel, focus_menu, offset);
    } else if (str_eq(items[menu_sel], "Help")) {
        show_help();
    } else if (str_eq(items[menu_sel], "Dump")) {
        show_dump(st);
    } else if (str_eq(items[menu_sel], "Write")) {
        act_write(st, *row_sel_io, menu_sel, focus_menu, offset);
    } else if (str_eq(items[menu_sel], "Quit")) {
        return act_quit(st, *row_sel_io, menu_sel, focus_menu, offset);
    }
    return 0;
}

static unsigned selection_count(struct cfdisk_state *st)
{
    return st->is_gpt ? st->gpt_table.count : row_count;
}

void cfdisk_main(unsigned drive)
{
    struct cfdisk_state st;
    part_table_t table;
    unsigned row_sel = 0, menu_sel, offset = 0;
    int focus_menu = 0;
    static unsigned char sector[512];
    unsigned linux_index;
    unsigned i;

    memset(&st, 0, sizeof(st));
    st.drive = drive;
    switch (drive) {
    case 1:  linux_index = 2; break; /* secondary master -> sdc */
    case 2:  linux_index = 1; break; /* primary slave   -> sdb */
    default: linux_index = drive;    /* 0 -> sda, 3 -> sdd */
    }
    {
        const char *prefix = "/dev/sd";
        unsigned len = 0;
        while (prefix[len]) { st.devname[len] = prefix[len]; ++len; }
        st.devname[len++] = (char)('a' + linux_index);
        st.devname[len] = '\0';
    }

    if (drive >= BLOCK_DRIVE_COUNT || !block_present(drive)) {
        both_print("cfdisk: no such device: ");
        both_print(st.devname);
        both_print("\n");
        return;
    }
    st.total_sectors = block_sector_count(drive);
    block_model(drive, st.model, sizeof(st.model));
    if (!part_read_table(drive, &table)) {
        both_print("cfdisk: cannot read the partition table on ");
        both_print(st.devname);
        both_print("\n");
        return;
    }
    if (table.is_gpt) {
        st.is_gpt = 1;
        st.gpt_table = table;
    } else {
        if (!block_read(drive, 0, sector)) {
            both_print("cfdisk: cannot read sector 0 on ");
            both_print(st.devname);
            both_print("\n");
            return;
        }
        part_mbr_decode(sector, st.work);
        st.disk_id = (uint32_t)sector[440] | ((uint32_t)sector[441] << 8) |
                     ((uint32_t)sector[442] << 16) | ((uint32_t)sector[443] << 24);
        st.id_set = st.disk_id != 0;
        st.whole_disk_fs = table.whole_disk_fs;
        build_rows(&st);
    }
    if (selection_count(&st) == 0 && !st.is_gpt) {
        both_print("cfdisk: no partition table or free space on ");
        both_print(st.devname);
        both_print("\n");
        return;
    }
    menu_sel = default_menu_sel(&st, row_sel);

    shown_valid = 0;
    scr_cols = (int)vga_screen_cols();
    if (scr_cols < 40) scr_cols = 40;
    if (scr_cols > SCR_COLS) scr_cols = SCR_COLS;
    vga_cursor_set_visibility(0);
    for (;;) {
        unsigned count, mcount;
        int key, r;
        const char **items;

        count = selection_count(&st);
        if (row_sel >= count) row_sel = count ? count - 1 : 0;
        items = current_menu(&st, row_sel, &mcount);
        (void)items;
        if (menu_sel >= mcount) menu_sel = mcount - 1;
        /* focus_menu is kept for state compat; the highlighted item is
         * always the selected one in the current UI. */
        if (row_sel < offset) offset = row_sel;
        if (row_sel >= offset + 8) offset = row_sel - 7;

        draw_main(&st, row_sel, menu_sel, focus_menu, offset);
        screen_present();

        key = keyboard_poll_key();
        if (!key) continue; /* idle: screen is not touched, no flicker */
        set_message(&st, "");

        if (key == KEY_UP || key == 'k') {
            if (row_sel) --row_sel;
            focus_menu = 0;
            menu_sel = default_menu_sel(&st, row_sel);
        } else if (key == KEY_DOWN || key == 'j') {
            if (count && row_sel + 1 < count) ++row_sel;
            focus_menu = 0;
            menu_sel = default_menu_sel(&st, row_sel);
        } else if (key == KEY_HOME || key == KEY_PGUP) {
            row_sel = 0;
            focus_menu = 0;
            menu_sel = default_menu_sel(&st, row_sel);
        } else if (key == KEY_END || key == KEY_PGDN) {
            row_sel = count ? count - 1 : 0;
            focus_menu = 0;
            menu_sel = default_menu_sel(&st, row_sel);
        } else if (key == KEY_LEFT) {
            /* Left always moves the selection (and grabs menu focus):
             * pressing it first must visibly move [Quit] etc. */
            focus_menu = 1;
            menu_sel = menu_sel ? menu_sel - 1 : mcount - 1;
        } else if (key == KEY_RIGHT) {
            focus_menu = 1;
            menu_sel = (menu_sel + 1) % mcount;
        } else if (key == '\t') {
            focus_menu = !focus_menu;
        } else if (key == 27) {              /* ESC */
            focus_menu = 0;
        } else if (key == '\n' || key == '\r') {
            if (focus_menu) {
                if (execute_menu_item(&st, &row_sel, menu_sel, focus_menu, offset))
                    break;
                focus_menu = 0;
                menu_sel = default_menu_sel(&st, row_sel);
            } else {
                focus_menu = 1;
            }
        } else if (key >= 32 && key < 127) {
            char c = (char)key;
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            switch (c) {
            case 'b':
                act_bootable(&st, row_sel);
                break;
            case 'd':
                act_delete(&st, &row_sel);
                menu_sel = default_menu_sel(&st, row_sel);
                break;
            case 'h':
                show_help();
                break;
            case 'n':
                r = do_new_partition(&st, row_sel, menu_sel, focus_menu, offset);
                if (r >= 0) {
                    row_sel = (unsigned)r;
                    menu_sel = default_menu_sel(&st, row_sel);
                }
                break;
            case 'q':
                if (act_quit(&st, row_sel, menu_sel, focus_menu, offset))
                    goto done;
                break;
            case 'r':
                r = do_resize_partition(&st, row_sel, menu_sel, focus_menu, offset);
                if (r >= 0) row_sel = (unsigned)r;
                break;
            case 's':
                if (st.is_gpt)
                    set_error_message(&st, "GPT disks are read-only in deltaos cfdisk.");
                else
                    row_sel = do_sort(&st, row_sel);
                break;
            case 't':
                act_type(&st, row_sel, menu_sel, focus_menu, offset);
                break;
            case 'u':
                show_dump(&st);
                break;
            case 'w': /* Linux requires uppercase W; accepting both is friendlier */
                act_write(&st, row_sel, menu_sel, focus_menu, offset);
                break;
            case 'x':
                st.extra_info = !st.extra_info;
                break;
            default:
                break;
            }
            (void)i;
        }
    }

done:
    vga_cursor_set_visibility(1);
    vga_clear_screen();
    shown_valid = 0;
}

/* Unified DeltaOS entry point (programs/common/crt0.S): the shell
 * passes the chosen drive in EBX; crt0 turns our return into
 * SYS_EXIT. See Documents/PROGRAMS.md. */
int delta_main(unsigned drive)
{
    cfdisk_main(drive);
    return 0;
}
