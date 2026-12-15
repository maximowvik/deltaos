/* cfdisk-style partition editor for MBR disks: a native port of the
 * official util-linux cfdisk (2.42.4) user interface to DeltaOS.
 * Layout and workflow follow upstream cfdisk: centred Disk/Size/Label
 * header, partition table with free-space rows, wrapped bottom menu,
 * info/warn line and hint line. Dialogs are inline prompts/centred
 * lists; navigation uses arrows, Tab, Enter and letter keys like the
 * original. Help pages and the type menu scroll, and the whole TUI is
 * laid out from vga_screen_cols()/vga_screen_rows() (80x25 text mode,
 * 66x25 in the 800x600 framebuffer, and larger/smaller consoles).
 *
 * Changes are held in memory until confirmed via [Write] ("yes").
 * Both MBR and standard GPT (128 x 128-byte entries) are editable;
 * GPT writes update primary and backup headers, entry arrays and CRCs.
 * With several disks attached, cfdisk offers a disk chooser (and the
 * [Disks] menu item) so AHCI/IDE disks beyond the current one are reachable. */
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
#define SCR_MAX_ROWS 64
#define SCR_MAX_COLS 160
#define BG VGA_BLUE
#define FG VGA_LIGHTGRAY
static char scr_ch[SCR_MAX_ROWS][SCR_MAX_COLS];
static unsigned short scr_fg[SCR_MAX_ROWS][SCR_MAX_COLS];
static unsigned short scr_bg[SCR_MAX_ROWS][SCR_MAX_COLS];
static char shown_ch[SCR_MAX_ROWS][SCR_MAX_COLS];
static unsigned short shown_fg[SCR_MAX_ROWS][SCR_MAX_COLS];
static unsigned short shown_bg[SCR_MAX_ROWS][SCR_MAX_COLS];
static int shown_valid; /* 0 = screen content unknown, present everything */
static int scr_rows = 25;
static int scr_cols = 80;

/* Read the current console geometry and make the shadow framebuffer
 * follow it. Row 0 is the shell status bar and is never touched. */
static void screen_update_size(void)
{
    int c = (int)vga_screen_cols();
    int r = (int)vga_screen_rows();
    if (c < 20) c = 20;
    if (c > SCR_MAX_COLS) c = SCR_MAX_COLS;
    if (r < 10) r = 10;
    if (r > SCR_MAX_ROWS) r = SCR_MAX_ROWS;
    if (c != scr_cols || r != scr_rows) {
        scr_cols = c;
        scr_rows = r;
        shown_valid = 0;
    }
}

/* Official util-linux layout (shifted down by one row for the status bar):
 *   row 1 Disk: ...; row 2 Size: ...; row 3 Label: ...
 *   table header, then partition rows
 *   menu (up to two lines), info/warn line, hint line */
static int ui_table_header_y(void)
{
    return scr_rows >= 14 ? 5 : 4;
}

static int ui_table_first_y(void)
{
    return ui_table_header_y() + 1;
}

static int ui_menu_y(void)
{
    int y = scr_rows - 4;
    if (y < ui_table_header_y() + 2)
        y = ui_table_header_y() + 2;
    if (y > scr_rows - 4)
        y = scr_rows - 4;
    return y;
}

static int ui_table_last_y(void)
{
    return ui_menu_y() - 1;
}

static int ui_info_y(void)
{
    return scr_rows - 2;
}

static int ui_hint_y(void)
{
    return scr_rows - 1;
}

static void put_text(int x, int y, const char *text, unsigned short fg, unsigned short bg)
{
    int i;
    if (y < 1 || y >= scr_rows) return;
    for (i = 0; text[i] && x + i >= 0 && x + i < scr_cols; ++i) {
        scr_ch[y][x + i] = text[i];
        scr_fg[y][x + i] = fg;
        scr_bg[y][x + i] = bg;
    }
}

static int text_width(const char *text)
{
    int n = 0;
    while (text && text[n]) ++n;
    return n;
}

static void put_center(int y, const char *text, unsigned short fg, unsigned short bg)
{
    int len = text_width(text);
    int x = (scr_cols - len) / 2;
    if (x < 0) x = 0;
    put_text(x, y, text, fg, bg);
}

static void clear_row(int y)
{
    int x;
    if (y < 1 || y >= scr_rows) return;
    for (x = 0; x < scr_cols; ++x) {
        scr_ch[y][x] = ' ';
        scr_fg[y][x] = FG;
        scr_bg[y][x] = BG;
    }
}

static void fill_screen(void)
{
    int y;
    for (y = 1; y < scr_rows; ++y) clear_row(y);
}

static void screen_present(void)
{
    int x, y;
    for (y = 1; y < scr_rows; ++y) {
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
    part_table_t gpt_table;    /* GPT read-only fallback display */
    mbr_entry_t work[4];       /* MBR editing state */
    uint32_t disk_id;          /* MBR signature at offset 440 */
    int id_set;                /* disk_id edited, pending write */
    int dirty;                 /* unsaved changes */
    int extra_info;            /* 'x': extra data in the info box */
    char message[96];
    int message_error;
};

/* ---- raw GPT editing state ----------------------------------------- */
#define CF_GPT_MAX_ENTRIES 128
#define CF_GPT_ENTRY_SIZE 128
#define CF_GPT_ENTRY_BYTES (CF_GPT_MAX_ENTRIES * CF_GPT_ENTRY_SIZE)

static unsigned char cf_gpt_entries[CF_GPT_ENTRY_BYTES];
static unsigned char cf_gpt_header[512];
static uint32_t cf_gpt_num_entries;
static uint32_t cf_gpt_entry_size;
static uint32_t cf_gpt_entries_lba;
static uint32_t cf_gpt_backup_lba;
static uint32_t cf_gpt_first_usable;
static uint32_t cf_gpt_last_usable;
static int cf_gpt_editable;

static const unsigned char cf_guid_ms_basic[16] = {
    0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
    0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4
};
static const unsigned char cf_guid_efi_system[16] = {
    0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
    0xBD, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B
};
static const unsigned char cf_guid_linux_fs[16] = {
    0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
    0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE5
};

static uint32_t gpt_rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t gpt_rd64(const unsigned char *p)
{
    return (uint64_t)gpt_rd32(p) | ((uint64_t)gpt_rd32(p + 4) << 32);
}

static void gpt_wr32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static void gpt_wr64(unsigned char *p, uint64_t v)
{
    gpt_wr32(p, (uint32_t)v);
    gpt_wr32(p + 4, (uint32_t)(v >> 32));
}

static int gpt_guid_eq(const unsigned char *a, const unsigned char *b)
{
    unsigned i;
    for (i = 0; i < 16; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int gpt_guid_zero(const unsigned char *a)
{
    unsigned i;
    for (i = 0; i < 16; ++i)
        if (a[i]) return 0;
    return 1;
}

static unsigned char *gpt_entry(unsigned idx)
{
    return cf_gpt_entries + (unsigned)idx * CF_GPT_ENTRY_SIZE;
}

static int gpt_entry_present(unsigned idx)
{
    if (idx >= cf_gpt_num_entries) return 0;
    return !gpt_guid_zero(gpt_entry(idx));
}

static int gpt_entry_kind(unsigned idx)
{
    unsigned char *e = gpt_entry(idx);
    if (gpt_guid_eq(e, cf_guid_ms_basic)) return GPT_MS_BASIC;
    if (gpt_guid_eq(e, cf_guid_efi_system)) return GPT_EFI_SYSTEM;
    if (gpt_guid_eq(e, cf_guid_linux_fs)) return GPT_LINUX_FS;
    return GPT_OTHER;
}

static const char *gpt_kind_name(int kind)
{
    switch (kind) {
    case GPT_MS_BASIC: return "Microsoft basic data";
    case GPT_EFI_SYSTEM: return "EFI System";
    case GPT_LINUX_FS: return "Linux filesystem";
    default: return "Unknown";
    }
}

static int gpt_entry_bounds(unsigned idx, uint32_t *start, uint32_t *count)
{
    unsigned char *e;
    uint64_t first, last;
    if (!gpt_entry_present(idx)) return 0;
    e = gpt_entry(idx);
    first = gpt_rd64(e + 32);
    last = gpt_rd64(e + 40);
    if (last < first) return 0;
    if (last > 0xFFFFFFFFULL) return 0;
    *start = (uint32_t)first;
    {
        uint64_t n = last - first + 1;
        if (n > 0xFFFFFFFFULL) n = 0xFFFFFFFFULL;
        *count = (uint32_t)n;
    }
    return 1;
}

static void gpt_clear_entry(unsigned idx)
{
    unsigned char *e = gpt_entry(idx);
    unsigned i;
    for (i = 0; i < CF_GPT_ENTRY_SIZE; ++i) e[i] = 0;
}

static void gpt_unique_guid(unsigned char out[16], unsigned idx,
                            unsigned skip_idx)
{
    const unsigned char *dg = cf_gpt_header + 56;
    unsigned attempt, i, j;
    for (attempt = 0; attempt < 32; ++attempt) {
        int dup = 0;
        for (i = 0; i < 16; ++i)
            out[i] = (unsigned char)(dg[i] ^
                                     (unsigned char)(0x3C + i * 17 + attempt * 53) ^
                                     (unsigned char)(idx * 29 + i * 7));
        out[7] = (unsigned char)((out[7] & 0x0F) | 0x40);
        out[8] = (unsigned char)((out[8] & 0x3F) | 0x80);
        for (j = 0; j < cf_gpt_num_entries && !dup; ++j) {
            if (j == skip_idx || !gpt_entry_present(j)) continue;
            if (gpt_guid_eq(out, gpt_entry(j))) dup = 1;
        }
        if (!dup) return;
    }
}

static void gpt_set_entry(unsigned idx, uint32_t start, uint32_t count, int kind)
{
    unsigned char *e = gpt_entry(idx);
    const unsigned char *tg = kind == GPT_EFI_SYSTEM ? cf_guid_efi_system :
                              kind == GPT_MS_BASIC ? cf_guid_ms_basic :
                              cf_guid_linux_fs;
    const char *name = kind == GPT_EFI_SYSTEM ? "EFI System" :
                       kind == GPT_MS_BASIC ? "Microsoft basic data" :
                       "Linux filesystem";
    unsigned i;
    for (i = 0; i < CF_GPT_ENTRY_SIZE; ++i) e[i] = 0;
    for (i = 0; i < 16; ++i) e[i] = tg[i];
    gpt_unique_guid(e + 16, idx, idx);
    gpt_wr64(e + 32, start);
    gpt_wr64(e + 40, (uint64_t)start + count - 1);
    for (i = 0; name[i] && i < 35; ++i) {
        e[56 + i * 2] = (unsigned char)name[i];
        e[56 + i * 2 + 1] = 0;
    }
}

static int gpt_find_free_entry(void)
{
    unsigned i;
    for (i = 0; i < cf_gpt_num_entries; ++i)
        if (!gpt_entry_present(i)) return (int)i;
    return -1;
}

static uint32_t gpt_crc32(const unsigned char *data, unsigned len)
{
    uint32_t crc = 0xFFFFFFFFu;
    unsigned i, b;
    for (i = 0; i < len; ++i) {
        crc ^= data[i];
        for (b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static int gpt_load(struct cfdisk_state *st)
{
    unsigned char sec[512];
    uint32_t hsize, num, esz;
    uint64_t backup, first, last, entries_lba, entry_secs;
    unsigned i, entry_bytes;
    cf_gpt_editable = 0;
    if (!st || !block_read(st->drive, 1, sec)) return 0;
    if (sec[0] != 'E' || sec[1] != 'F' || sec[2] != 'I' || sec[3] != ' ' ||
        sec[4] != 'P' || sec[5] != 'A' || sec[6] != 'R' || sec[7] != 'T')
        return 0;
    hsize = gpt_rd32(sec + 12);
    backup = gpt_rd64(sec + 32);
    first = gpt_rd64(sec + 40);
    last = gpt_rd64(sec + 48);
    entries_lba = gpt_rd64(sec + 72);
    num = gpt_rd32(sec + 80);
    esz = gpt_rd32(sec + 84);
    if (hsize < 92 || hsize > 512 || esz != CF_GPT_ENTRY_SIZE ||
        num == 0 || num > CF_GPT_MAX_ENTRIES)
        return 0;
    if (first > last || last >= st->total_sectors || backup >= st->total_sectors)
        return 0;
    entry_bytes = num * CF_GPT_ENTRY_SIZE;
    entry_secs = ((uint64_t)entry_bytes + 511) / 512;
    if (entries_lba < 2 || entries_lba + entry_secs >= backup)
        return 0;
    if (entries_lba + entry_secs > st->total_sectors)
        return 0;
    for (i = 0; i < 512; ++i) cf_gpt_header[i] = sec[i];
    for (i = 0; i < entry_bytes; ++i) cf_gpt_entries[i] = 0;
    for (i = 0; i < (unsigned)entry_secs; ++i) {
        unsigned off = i * 512;
        unsigned chunk = entry_bytes - off;
        if (chunk > 512) chunk = 512;
        if (!block_read(st->drive, (uint32_t)entries_lba + i, sec)) {
            cf_gpt_editable = 0;
            return 0;
        }
        {
            unsigned j;
            for (j = 0; j < chunk; ++j) cf_gpt_entries[off + j] = sec[j];
        }
    }
    cf_gpt_num_entries = num;
    cf_gpt_entry_size = esz;
    cf_gpt_entries_lba = (uint32_t)entries_lba;
    cf_gpt_backup_lba = (uint32_t)backup;
    cf_gpt_first_usable = (uint32_t)first;
    cf_gpt_last_usable = (uint32_t)last;
    cf_gpt_editable = 1;
    return 1;
}

static int cfdisk_switch_disk(struct cfdisk_state *st, unsigned *row_sel_io);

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
    int slot;             /* MBR: 0..3; GPT: 1-based entry number; free: -1 */
    uint32_t start;
    uint32_t end;         /* inclusive */
    int gpt_kind;         /* enum gpt_type_kind for GPT rows */
} row_t;

#define CF_MAX_ROWS 260
static row_t rows[CF_MAX_ROWS];
static unsigned row_count;

static void add_row(int is_free, int slot, uint32_t start, uint32_t end,
                    int gpt_kind)
{
    if (row_count >= CF_MAX_ROWS || end < start) return;
    rows[row_count].is_free = is_free;
    rows[row_count].slot = slot;
    rows[row_count].start = start;
    rows[row_count].end = end;
    rows[row_count].gpt_kind = gpt_kind;
    ++row_count;
}

static void build_rows(struct cfdisk_state *st)
{
    /* Present partitions sorted by start sector. */
    int order[4];
    unsigned n = 0, i, j;
    uint32_t cursor = 0;
    row_count = 0;
    if (st->is_gpt) {
        if (cf_gpt_editable) {
            struct { uint32_t start, end; int slot, kind; } items[CF_GPT_MAX_ENTRIES];
            unsigned cnt = 0;
            uint32_t lo = cf_gpt_first_usable;
            uint32_t hi = cf_gpt_last_usable;
            uint64_t cur;
            if (hi >= st->total_sectors) hi = st->total_sectors - 1;
            if (lo > hi) { lo = 0; hi = st->total_sectors - 1; }
            for (i = 0; i < cf_gpt_num_entries; ++i) {
                uint32_t start, count;
                if (!gpt_entry_bounds(i, &start, &count) || !count) continue;
                items[cnt].start = start;
                items[cnt].end = start + count - 1;
                items[cnt].slot = (int)i + 1;
                items[cnt].kind = gpt_entry_kind(i);
                ++cnt;
            }
            for (i = 0; i < cnt; ++i)
                for (j = i + 1; j < cnt; ++j)
                    if (items[j].start < items[i].start) {
                        typeof(items[0]) t = items[i];
                        items[i] = items[j];
                        items[j] = t;
                    }
            cur = lo;
            for (i = 0; i < cnt; ++i) {
                if (items[i].start > cur && cur <= hi) {
                    uint32_t e = items[i].start - 1;
                    if (e > hi) e = hi;
                    add_row(1, -1, (uint32_t)cur, e, 0);
                }
                add_row(0, items[i].slot, items[i].start, items[i].end,
                        items[i].kind);
                if ((uint64_t)items[i].end + 1 > cur)
                    cur = (uint64_t)items[i].end + 1;
            }
            if (cur <= hi) add_row(1, -1, (uint32_t)cur, hi, 0);
        } else {
            for (i = 0; i < st->gpt_table.count && i < PART_MAX; ++i) {
                const part_entry_t *p = &st->gpt_table.parts[i];
                if (!p->count) continue;
                add_row(0, (int)p->slot, p->start,
                        p->start + p->count - 1, (int)p->type);
            }
        }
        return;
    }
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
        if (e->count && e->start > cursor) {
            add_row(1, -1, cursor, e->start - 1, 0);
        }
        if (e->count) add_row(0, order[i], e->start, end, 0);
        if (end + 1 > cursor) cursor = end + 1;
    }
    if (st->total_sectors && cursor < st->total_sectors)
        add_row(1, -1, cursor, st->total_sectors - 1, 0);
}

static int find_row_of_slot(int slot)
{
    unsigned i;
    for (i = 0; i < row_count; ++i)
        if (!rows[i].is_free && rows[i].slot == slot) return (int)i;
    return -1;
}

static int find_gpt_row(unsigned idx)
{
    return find_row_of_slot((int)idx + 1);
}

/* Small string helper (the project string.h has no strcmp). */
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

/* Main menu as composed by util-linux cfdisk. Disabled items are hidden
 * exactly like cfdisk's ignore callback: New only on free space, Edit
 * actions only on a partition, Sort only when entries are out of order,
 * and GPT stays read-only in DeltaOS. */
typedef struct {
    char key;
    const char *name;
    const char *desc;
} cf_menu_item_t;

static const cf_menu_item_t cf_menu_items[] = {
    { 'b', "Bootable", "Toggle bootable flag of the current partition" },
    { 'd', "Delete", "Delete the current partition" },
    { 'r', "Resize", "Reduce or enlarge the current partition" },
    { 'n', "New", "Create new partition from free space" },
    { 'q', "Quit", "Quit program without writing changes" },
    { 't', "Type", "Change the partition type" },
    { 'h', "Help", "Print help screen" },
    { 's', "Sort", "Fix partitions order" },
    { 'W', "Write", "Write partition table to disk (this might destroy data)" },
    { 'u', "Dump", "Dump partition table to sfdisk compatible script file" },
    { 'D', "Disks", "Select another connected disk" },
};
#define MENU_ITEM_COUNT (unsigned)(sizeof(cf_menu_items) / sizeof(cf_menu_items[0]))
static const char *menu_active_names[MENU_ITEM_COUNT];
static int menu_active_indices[MENU_ITEM_COUNT];
static unsigned menu_active_count;

static int mbr_wrong_order(const struct cfdisk_state *st)
{
    uint32_t prev = 0;
    int seen = 0, i;
    if (st->is_gpt) return 0;
    for (i = 0; i < 4; ++i) {
        if (!st->work[i].present) continue;
        if (seen && st->work[i].start < prev) return 1;
        prev = st->work[i].start;
        seen = 1;
    }
    return 0;
}

static int menu_item_enabled(const struct cfdisk_state *st, unsigned row_sel,
                             unsigned idx)
{
    char key = cf_menu_items[idx].key;
    int selected_part = row_sel < row_count && !rows[row_sel].is_free;

    if (key == 'q' || key == 'h' || key == 'u' || key == 'D')
        return 1;
    if (st->is_gpt) {
        if (!cf_gpt_editable) return 0;
        if (key == 'W') return 1;
        if (key == 'n') return !selected_part;
        if (key == 'd') return selected_part;
        return 0;
    }
    if (key == 'W')
        return 1;
    if (key == 's')
        return mbr_wrong_order(st);
    if (key == 'n')
        return !selected_part;
    if (key == 'b' || key == 'd' || key == 'r' || key == 't')
        return selected_part;
    return 0;
}

static const char **current_menu(struct cfdisk_state *st, unsigned row_sel,
                                 unsigned *count)
{
    unsigned i, n = 0;
    for (i = 0; i < MENU_ITEM_COUNT; ++i) {
        if (!menu_item_enabled(st, row_sel, i)) continue;
        menu_active_indices[n] = (int)i;
        menu_active_names[n] = cf_menu_items[i].name;
        ++n;
    }
    menu_active_count = n;
    *count = n;
    return menu_active_names;
}

static const char *menu_hint_at(unsigned active_idx)
{
    if (active_idx >= menu_active_count) return "";
    return cf_menu_items[(unsigned)menu_active_indices[active_idx]].desc;
}

/* Column layout computed for the current width; the Type column takes
 * the remaining width and is truncated, while less important columns
 * are dropped when the console is extremely narrow. */
typedef struct {
    int w_dev, w_boot, w_start, w_end, w_sec, w_size, w_id, w_type;
    int x_dev, x_boot, x_start, x_end, x_sec, x_size, x_id, x_type;
    int show_boot, show_sec, show_id;
} cf_cols_t;

static unsigned app_field_text(char *buf, unsigned len, const char *text,
                               unsigned width)
{
    unsigned n = 0;
    if (!width) return len;
    while (text && text[n] && n < width) {
        buf[len++] = text[n];
        ++n;
    }
    while (n < width) {
        buf[len++] = ' ';
        ++n;
    }
    buf[len] = '\0';
    return len;
}

static unsigned app_field_uint(char *buf, unsigned len, unsigned value,
                               unsigned width, int right)
{
    char tmp[16];
    unsigned n = 0, start = len;
    if (!width) return len;
    if (!value) tmp[n++] = '0';
    while (value) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    if ((unsigned)n > width) {
        while (n > width) --n;
        start = len;
    }
    if (right) {
        while (len - start + n < width) buf[len++] = ' ';
    }
    while (n) buf[len++] = tmp[--n];
    if (!right) {
        while (len - start < width) buf[len++] = ' ';
    }
    buf[len] = '\0';
    return len;
}

static void compute_columns(const struct cfdisk_state *st, cf_cols_t *c)
{
    int avail = scr_cols - 4;
    int fixed;
    memset(c, 0, sizeof(*c));
    c->w_dev = st->is_gpt ? 9 : 10;
    c->w_boot = st->is_gpt ? 0 : 4;
    c->w_start = 9;
    c->w_end = 9;
    c->w_sec = 8;
    c->w_size = 6;
    c->w_id = st->is_gpt ? 0 : 3;

    fixed = c->w_dev + c->w_boot + c->w_start + c->w_end +
            c->w_sec + c->w_size + c->w_id;
    if (fixed + 4 > avail) {
        c->w_sec = 0;
        fixed = c->w_dev + c->w_boot + c->w_start + c->w_end +
                c->w_sec + c->w_size + c->w_id;
    }
    if (fixed + 4 > avail) {
        c->w_boot = 0;
        c->w_id = 0;
        fixed = c->w_dev + c->w_boot + c->w_start + c->w_end +
                c->w_sec + c->w_size + c->w_id;
    }
    if (fixed + 3 > avail) {
        c->w_dev = 8;
        c->w_start = 7;
        c->w_end = 7;
        c->w_size = 5;
        fixed = c->w_dev + c->w_boot + c->w_start + c->w_end +
                c->w_sec + c->w_size + c->w_id;
    }
    if (fixed + 1 > avail) {
        c->w_dev = 6;
        c->w_start = 5;
        c->w_end = 5;
        c->w_size = 4;
        fixed = c->w_dev + c->w_boot + c->w_start + c->w_end +
                c->w_sec + c->w_size + c->w_id;
    }
    c->w_type = avail - fixed;
    if (c->w_type < 1) c->w_type = 1;

    c->show_boot = c->w_boot > 0;
    c->show_sec = c->w_sec > 0;
    c->show_id = c->w_id > 0;
    c->x_dev = 4;
    c->x_boot = c->x_dev + c->w_dev;
    c->x_start = c->x_boot + c->w_boot;
    c->x_end = c->x_start + c->w_start;
    c->x_sec = c->x_end + c->w_end;
    c->x_size = c->x_sec + c->w_sec;
    c->x_id = c->x_size + c->w_size;
    c->x_type = c->x_id + c->w_id;
}

static unsigned app_field_text_r(char *buf, unsigned len, const char *text,
                                 unsigned width)
{
    unsigned n = 0, start = len, i;
    if (!width) return len;
    while (text && text[n]) ++n;
    if (n > width) n = width;
    while (len - start + n < width) buf[len++] = ' ';
    for (i = 0; i < n; ++i) buf[len++] = text[i];
    buf[len] = '\0';
    return len;
}

static void draw_main(struct cfdisk_state *st, unsigned row_sel,
                      unsigned menu_sel, int focus_menu, unsigned table_offset)
{
    char line[256];
    char size[24];
    char info[192];
    unsigned len, i;
    int y, last_y;
    cf_cols_t c;
    const char **items;
    unsigned count;

    (void)focus_menu;
    screen_update_size();
    fill_screen();

    /* Header, centred like util-linux cfdisk. */
    len = 0; line[0] = '\0';
    len = app_text(line, len, "Disk: ");
    len = app_text(line, len, st->devname);
    put_center(1, line, VGA_WHITE, BG);

    len = 0; line[0] = '\0';
    len = app_text(line, len, "Size: ");
    human_size_spaced(size, sizeof(size), st->total_sectors);
    len = app_text(line, len, size);
    len = app_text(line, len, ", ");
    len = app_uint(line, len, st->total_sectors * 512u);
    len = app_text(line, len, " bytes, ");
    len = app_uint(line, len, st->total_sectors);
    len = app_text(line, len, " sectors");
    put_center(2, line, FG, BG);

    len = 0; line[0] = '\0';
    len = app_text(line, len, "Label: ");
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
    put_center(3, line, FG, BG);

    compute_columns(st, &c);

    /* Table header. */
    len = 0; line[0] = '\0';
    len = app_field_text(line, len, "Device", (unsigned)c.w_dev);
    if (c.show_boot)
        len = app_field_text(line, len, "Boot", (unsigned)c.w_boot);
    len = app_field_text_r(line, len, "Start", (unsigned)c.w_start);
    len = app_field_text_r(line, len, "End", (unsigned)c.w_end);
    if (c.show_sec)
        len = app_field_text_r(line, len, "Sectors", (unsigned)c.w_sec);
    len = app_field_text_r(line, len, "Size", (unsigned)c.w_size);
    if (c.show_id)
        len = app_field_text(line, len, "Id", (unsigned)c.w_id);
    len = app_field_text(line, len, "Type", (unsigned)c.w_type);
    put_text(4, ui_table_header_y(), line, VGA_WHITE, BG);

    y = ui_table_first_y();
    last_y = ui_table_last_y();
    for (i = table_offset; i < row_count && y <= last_y; ++i, ++y) {
        const row_t *r = &rows[i];
        unsigned short fg = FG, bg = BG;
        char dev[24];
        unsigned dl = 0;
        len = 0; line[0] = '\0';
        if (!r->is_free) {
            const mbr_entry_t *e = st->is_gpt ? 0 : &st->work[r->slot];
            while (st->devname[dl] && dl + 1 < sizeof(dev)) {
                dev[dl] = st->devname[dl];
                ++dl;
            }
            dev[dl] = '\0';
            dl = app_uint(dev, dl, st->is_gpt ? (unsigned)r->slot :
                                          (unsigned)r->slot + 1);
            (void)dl;
            len = app_field_text(line, len, dev, (unsigned)c.w_dev);
            if (c.show_boot)
                len = app_field_text(line, len,
                                     e && e->bootable ? "*" : "",
                                     (unsigned)c.w_boot);
            len = app_field_uint(line, len, r->start,
                                 (unsigned)c.w_start, 1);
            len = app_field_uint(line, len, r->end,
                                 (unsigned)c.w_end, 1);
            if (c.show_sec)
                len = app_field_uint(line, len, r->end - r->start + 1,
                                     (unsigned)c.w_sec, 1);
            human_size(size, sizeof(size), r->end - r->start + 1);
            len = app_field_text_r(line, len, size,
                                   (unsigned)c.w_size);
            if (c.show_id) {
                static const char hexd[] = "0123456789abcdef";
                char id[4];
                if (st->is_gpt) {
                    id[0] = '\0';
                } else {
                    id[0] = hexd[(e->type >> 4) & 0xF];
                    id[1] = hexd[e->type & 0xF];
                    id[2] = '\0';
                    if (id[0] == '0') {
                        id[0] = id[1];
                        id[1] = '\0';
                    }
                }
                len = app_field_text(line, len, id, (unsigned)c.w_id);
            }
            len = app_field_text(line, len,
                                 st->is_gpt ? gpt_kind_name(r->gpt_kind) :
                                              mbr_type_name(e->type),
                                 (unsigned)c.w_type);
        } else {
            len = app_field_text(line, len, "", (unsigned)c.w_dev);
            if (c.show_boot)
                len = app_field_text(line, len, "", (unsigned)c.w_boot);
            len = app_field_uint(line, len, r->start,
                                 (unsigned)c.w_start, 1);
            len = app_field_uint(line, len, r->end,
                                 (unsigned)c.w_end, 1);
            if (c.show_sec)
                len = app_field_uint(line, len, r->end - r->start + 1,
                                     (unsigned)c.w_sec, 1);
            human_size(size, sizeof(size), r->end - r->start + 1);
            len = app_field_text_r(line, len, size,
                                   (unsigned)c.w_size);
            if (c.show_id)
                len = app_field_text(line, len, "", (unsigned)c.w_id);
            len = app_field_text(line, len, "Free space",
                                 (unsigned)c.w_type);
        }
        if (i == row_sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
        put_text(0, y, i == row_sel ? ">>  " : "    ", fg, bg);
        put_text(4, y, line, fg, bg);
    }

    /* Info/warn line (ui_lines - 2): status message or selected row info. */
    info[0] = '\0';
    if (st->message[0]) {
        put_center(ui_info_y(), st->message,
                   st->message_error ? VGA_LIGHTRED : VGA_YELLOW, BG);
    } else {
        unsigned il = 0;
        if (row_sel < row_count && !rows[row_sel].is_free) {
            const row_t *rr = &rows[row_sel];
            il = app_text(info, il, "Partition type: ");
            if (st->is_gpt) {
                il = app_text(info, il, gpt_kind_name(rr->gpt_kind));
                if (st->extra_info) {
                    il = app_text(info, il, ", filesystem: ");
                    il = app_text(info, il,
                        part_fs_name(part_probe_fs(st->drive, rr->start)));
                }
            } else {
                const mbr_entry_t *e = &st->work[rr->slot];
                static const char hexd[] = "0123456789abcdef";
                il = app_text(info, il, mbr_type_name(e->type));
                il = app_text(info, il, " (");
                line[0] = hexd[(e->type >> 4) & 0xFu];
                line[1] = hexd[e->type & 0xFu]; line[2] = '\0';
                il = app_text(info, il, line);
                il = app_text(info, il, ")");
                if (st->extra_info) {
                    il = app_text(info, il, ", filesystem: ");
                    il = app_text(info, il,
                        part_fs_name(part_probe_fs(st->drive, e->start)));
                    il = app_text(info, il, e->bootable ? ", bootable" : ", not bootable");
                }
            }
        } else if (row_sel < row_count) {
            il = app_text(info, il, "Free space");
            if (st->extra_info) {
                char sz[16];
                human_size(sz, sizeof(sz),
                           rows[row_sel].end - rows[row_sel].start + 1);
                il = app_text(info, il, ", size ");
                il = app_text(info, il, sz);
            }
        }
        if (info[0])
            put_center(ui_info_y(), info, VGA_WHITE, BG);
    }

    /* Bottom menu (util-linux layout: up to two wrapped lines). */
    items = current_menu(st, row_sel, &count);
    if (count > 0) {
        unsigned maxlen = 0, item_w, cell_w, per_line, cap, start = 0;
        int my = ui_menu_y();
        for (i = 0; i < count; ++i) {
            unsigned n = (unsigned)text_width(items[i]);
            if (n > maxlen) maxlen = n;
        }
        item_w = maxlen + 2;       /* [name] */
        cell_w = item_w + 2;       /* two-column gap */
        per_line = (unsigned)scr_cols / cell_w;
        if (per_line < 1) per_line = 1;
        cap = per_line * 2;
        if (count > cap) {
            start = (menu_sel / cap) * cap;
            if (start + cap > count) start = count - cap;
        }
        for (i = 0; i < 2; ++i) {
            unsigned base = start + i * per_line;
            unsigned n, j;
            int totalw, x;
            if (base >= count) break;
            if (my + (int)i >= ui_info_y()) break;
            n = count - base;
            if (n > per_line) n = per_line;
            totalw = (int)(n * cell_w) - 2;
            if (totalw < 0) totalw = 0;
            x = (scr_cols - totalw) / 2;
            if (x < 0) x = 0;
            for (j = 0; j < n; ++j) {
                unsigned short fg = FG, bg = BG;
                char item[64];
                unsigned il = 0;
                il = app_text(item, il, "[");
                il = app_text(item, il, items[base + j]);
                il = app_text(item, il, "]");
                while (il < item_w) item[il++] = ' ';
                item[il] = '\0';
                if (base + j == menu_sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
                put_text(x, my + (int)i, item, fg, bg);
                x += (int)cell_w;
            }
        }
    }

    /* Hint line (ui_lines - 1): description of the highlighted menu item. */
    if (menu_sel < count) {
        put_center(ui_hint_y(), menu_hint_at(menu_sel), FG, BG);
    }

    (void)app_pad;
    (void)app_uint_rj;
    (void)app_text_rj;
}

/* ---- modal dialogs ---------------------------------------------------
 * Each dialog redraws the main screen, draws a box over the shadow
 * framebuffer and presents; input is polled one key at a time and the
 * screen is redrawn only after a handled key (no flicker). */

static void draw_box(int x, int y, int w, int h, const char *title)
{
    int xx, yy;
    if (w < 2 || h < 2) return;
    if (y < 1) { h -= 1 - y; y = 1; }
    if (y + h > scr_rows) h = scr_rows - y;
    if (x < 0) { w += x; x = 0; }
    if (x + w > scr_cols) w = scr_cols - x;
    if (w < 2 || h < 2) return;
    for (yy = y; yy < y + h; ++yy) {
        if (yy < 1 || yy >= scr_rows) continue;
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

/* Official cfdisk inline prompt at the menu line. Returns 1 on ENTER
 * (text copied to out), 0 on ESC. Supports cursor editing, not just
 * append/backspace. */
static int prompt_text(struct cfdisk_state *st, unsigned row_sel,
                       unsigned menu_sel, int focus_menu, unsigned offset,
                       const char *title, const char *label,
                       const char *initial, const char *hint,
                       const char *error, char *out, unsigned capacity)
{
    char buf[128];
    unsigned len = 0, cur = 0, start = 0;
    (void)title;
    if (initial)
        while (initial[len] && len + 1 < sizeof(buf)) {
            buf[len] = initial[len];
            ++len;
        }
    buf[len] = '\0';
    cur = len;
    for (;;) {
        char shown[160];
        unsigned sl = 0, i;
        int key;
        int py, plen, input_x, avail;
        draw_main(st, row_sel, menu_sel, focus_menu, offset);
        py = ui_menu_y();
        clear_row(py);
        if (py + 1 < ui_info_y()) clear_row(py + 1);
        plen = text_width(label);
        put_text(1, py, label, VGA_WHITE, BG);
        input_x = 1 + plen;
        if (input_x >= scr_cols - 1) input_x = scr_cols - 1;
        avail = scr_cols - input_x - 1;
        if (avail < 1) avail = 1;
        if (cur < start) start = cur;
        if (cur >= start + (unsigned)avail)
            start = cur - (unsigned)avail + 1;
        if (start > len) start = len;
        for (i = 0; i < (unsigned)avail && start + i < len; ++i)
            shown[sl++] = buf[start + i];
        shown[sl] = '\0';
        put_text(input_x, py, shown, VGA_WHITE, BG);
        if (error && error[0])
            put_center(ui_info_y(), error, VGA_LIGHTRED, BG);
        if (hint)
            put_center(ui_hint_y(), hint, FG, BG);
        screen_present();
        vga_cursor_set_visibility(1);
        delta_set_cursor(input_x + (int)(cur - start), py);

        key = keyboard_poll_key();
        if (!key) continue;
        if (key == 27) {
            vga_cursor_set_visibility(0);
            return 0;
        }
        if (key == '\n' || key == '\r') {
            unsigned j;
            for (j = 0; buf[j] && j + 1 < capacity; ++j) out[j] = buf[j];
            out[j] = '\0';
            vga_cursor_set_visibility(0);
            return 1;
        }
        if (key == '\b' || key == 127) {
            if (cur > 0) {
                for (i = cur - 1; i < len; ++i) buf[i] = buf[i + 1];
                --len;
                --cur;
            }
        } else if (key == KEY_DEL) {
            if (cur < len) {
                for (i = cur; i < len; ++i) buf[i] = buf[i + 1];
                --len;
            }
        } else if (key == KEY_LEFT) {
            if (cur > 0) --cur;
        } else if (key == KEY_RIGHT) {
            if (cur < len) ++cur;
        } else if (key == KEY_HOME) {
            cur = 0;
        } else if (key == KEY_END) {
            cur = len;
        } else if (key >= 32 && key < 127 && len + 1 < sizeof(buf)) {
            for (i = len + 1; i > cur; --i) buf[i] = buf[i - 1];
            buf[cur] = (char)key;
            ++len;
            ++cur;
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
    return str_eq_ci(text, "yes");
}

/* Partition-type list dialog ('t'): arrows + ENTER, ESC cancels.
 * The dialog is centred and scrolls its list on short screens. */
static int prompt_type(struct cfdisk_state *st, unsigned row_sel,
                       unsigned menu_sel, int focus_menu, unsigned offset,
                       unsigned char current, unsigned char *out_type)
{
    unsigned sel = 0, top = 0, i;
    for (i = 0; i < TYPE_COUNT; ++i)
        if (type_list[i].id == current) sel = i;
    for (;;) {
        int key, bw, bh, by, bx, list_rows;
        screen_update_size();
        draw_main(st, row_sel, menu_sel, focus_menu, offset);
        bw = 44;
        if (bw > scr_cols - 4) bw = scr_cols - 4;
        if (bw < 20) bw = scr_cols - 2;
        bh = (int)TYPE_COUNT + 2;
        if (bh > scr_rows - 2) bh = scr_rows - 2;
        if (bh < 4) bh = 4;
        bx = (scr_cols - bw) / 2;
        by = (scr_rows - bh) / 2;
        if (by < 1) by = 1;
        if (by + bh > scr_rows) by = scr_rows - bh;
        if (by < 1) by = 1;
        draw_box(bx, by, bw, bh, "Select partition type");
        list_rows = bh - 2;
        if (list_rows < 1) list_rows = 1;
        if (sel < top) top = sel;
        if (sel >= top + (unsigned)list_rows)
            top = sel - (unsigned)list_rows + 1;
        for (i = 0; i < (unsigned)list_rows && top + i < TYPE_COUNT; ++i) {
            unsigned idx = top + i;
            static const char hexd[] = "0123456789abcdef";
            char line[64];
            unsigned len = 0;
            unsigned short fg = FG, bg = BG;
            line[len++] = hexd[(type_list[idx].id >> 4) & 0xF];
            line[len++] = hexd[type_list[idx].id & 0xF];
            line[len++] = ' ';
            line[len++] = ' ';
            len = app_text(line, len, type_list[idx].name);
            if (idx == sel) { fg = VGA_BLACK; bg = VGA_LIGHTGRAY; }
            put_text(bx + 2, by + 1 + (int)i, line, fg, bg);
        }
        put_center(ui_hint_y(), "Arrows: select, ENTER: OK, ESC: cancel", FG, BG);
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

/* 'h': full-screen help from util-linux cfdisk, paged on short screens. */
static void show_help(void)
{
    static const char *lines[] = {
        "This is cfdisk, a curses-based disk partitioning program.",
        "It lets you create, delete, and modify partitions on a block device.",
        "  ",
        "Command      Meaning",
        "-------      -------",
        "  b          Toggle bootable flag of the current partition;",
        "               implemented for DOS (MBR) and SGI labels only",
        "  d          Delete the current partition",
        "  h          Print this screen",
        "  n          Create new partition from free space",
        "  q          Quit program without writing partition table",
        "  r          Reduce or enlarge the current partition",
        "  s          Fix partitions order (only when in disarray)",
        "  t          Change the partition type",
        "  u          Dump disk layout to sfdisk compatible script file",
        "  W          Write partition table to disk (you must enter uppercase W);",
        "               since this might destroy data on the disk, you must either",
        "               confirm or deny the write by entering 'yes' or 'no'",
        "  x          Display/hide extra information about a partition",
        "Up Arrow     Move cursor to the previous partition",
        "Down Arrow   Move cursor to the next partition",
        "Left Arrow   Move cursor to the previous menu item",
        "Right Arrow  Move cursor to the next menu item",
        "  ",
        "Note: All of the commands can be entered with either upper or lower",
        "case letters (except for Write).",
        "  ",
        "Use lsblk(8) or partx(8) to see more details about the device.",
        "  ",
        "  ",
        "Copyright (C) 2014-2023 Karel Zak <kzak@redhat.com>"
    };
    unsigned n = sizeof(lines) / sizeof(lines[0]);
    unsigned page = 0;
    screen_update_size();
    for (;;) {
        unsigned i, per_page;
        int key;
        fill_screen();
        per_page = (unsigned)(scr_rows - 3);
        if (per_page < 1) per_page = 1;
        for (i = 0; i < per_page && page * per_page + i < n; ++i)
            put_text(1, 1 + (int)i, lines[page * per_page + i], FG, BG);
        put_center(ui_hint_y(),
                   (page + 1) * per_page < n ?
                       "Press a key for more..." : "Press a key to continue.",
                   FG, BG);
        screen_present();
        do { key = keyboard_poll_key(); } while (!key);
        if (key == 27 || key == 'q') return;
        ++page;
        if (page * per_page >= n) return;
    }
}

/* 'u': write the in-memory table as an sfdisk-compatible script file. */
static void show_dump(struct cfdisk_state *st)
{
    static char script[4096];
    char path[128];
    char line[192];
    unsigned len, sl = 0, i;
    const char *p;
    if (!prompt_text(st, 0, 0, 0, 0, "cfdisk",
                     "Enter script file name: ", "",
                     "Enter a path and press ENTER; ESC cancels.",
                     "", path, sizeof(path)))
        return;
    if (!path[0]) {
        set_error_message(st, "Please, specify a file name.");
        return;
    }
    p = "label: "; while (*p) script[sl++] = *p++;
    p = st->is_gpt ? "gpt" : "dos"; while (*p) script[sl++] = *p++;
    script[sl++] = '\n';
    if (!st->is_gpt) {
        static const char hexd[] = "0123456789abcdef";
        unsigned sh;
        p = "label-id: 0x"; while (*p) script[sl++] = *p++;
        for (sh = 28;; sh -= 4) {
            script[sl++] = hexd[(st->disk_id >> sh) & 0xFu];
            if (!sh) break;
        }
        script[sl++] = '\n';
    }
    p = "device: "; while (*p) script[sl++] = *p++;
    p = st->devname; while (*p) script[sl++] = *p++;
    script[sl++] = '\n';
    p = "unit: sectors\nsector-size: 512\n\n";
    while (*p) script[sl++] = *p++;

    if (!st->is_gpt) {
        build_rows(st);
        for (i = 0; i < 4 && sl + 160 < sizeof(script); ++i) {
            static const char hexd[] = "0123456789abcdef";
            if (!st->work[i].present) continue;
            p = st->devname; while (*p) script[sl++] = *p++;
            line[0] = (char)('0' + i + 1); line[1] = '\0';
            script[sl++] = line[0];
            p = " : start="; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, st->work[i].start);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            p = ", size="; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, st->work[i].count);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            p = ", type="; while (*p) script[sl++] = *p++;
            if (st->work[i].type >= 16)
                script[sl++] = hexd[(st->work[i].type >> 4) & 0xF];
            script[sl++] = hexd[st->work[i].type & 0xF];
            if (st->work[i].bootable) {
                p = ", bootable"; while (*p) script[sl++] = *p++;
            }
            script[sl++] = '\n';
        }
        for (i = 0; i < row_count && sl + 80 < sizeof(script); ++i) {
            if (!rows[i].is_free) continue;
            p = "# free space: start="; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, rows[i].start);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            p = ", size="; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, rows[i].end - rows[i].start + 1);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            script[sl++] = '\n';
        }
    } else {
        build_rows(st);
        for (i = 0; i < row_count && sl + 180 < sizeof(script); ++i) {
            if (rows[i].is_free) continue;
            p = st->devname; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, (unsigned)rows[i].slot);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            p = " : start="; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, rows[i].start);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            p = ", size="; while (*p) script[sl++] = *p++;
            len = 0; line[0] = '\0';
            len = app_uint(line, len, rows[i].end - rows[i].start + 1);
            for (len = 0; line[len]; ++len) script[sl++] = line[len];
            p = ", type="; while (*p) script[sl++] = *p++;
            p = gpt_kind_name(rows[i].gpt_kind);
            while (*p) script[sl++] = *p++;
            script[sl++] = '\n';
        }
    }
    script[sl] = '\0';
    if (fs_file_write(path, script, sl))
        set_message(st, "Disk layout successfully dumped.");
    else
        set_error_message(st, "Failed to write script.");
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
    if (st->is_gpt) {
        int gslot;
        unsigned i;
        if (!cf_gpt_editable) {
            set_error_message(st, "GPT disk is not editable (unsupported header).");
            return -1;
        }
        extent_start = 0;
        extent_count = 0;
        if (row_sel < row_count && rows[row_sel].is_free) {
            extent_start = rows[row_sel].start;
            extent_count = rows[row_sel].end - rows[row_sel].start + 1;
        } else {
            for (i = 0; i < row_count; ++i) {
                uint32_t cnt;
                if (!rows[i].is_free) continue;
                cnt = rows[i].end - rows[i].start + 1;
                if (cnt > extent_count) {
                    extent_count = cnt;
                    extent_start = rows[i].start;
                }
            }
        }
        if (!extent_count) {
            set_error_message(st, "No free space for a new partition.");
            return -1;
        }
        gslot = gpt_find_free_entry();
        if (gslot < 0) {
            set_error_message(st, "No free GPT entry for a new partition.");
            return -1;
        }
        human_size(initial, sizeof(initial), extent_count);
        if (!prompt_size(st, row_sel, menu_sel, focus_menu, offset,
                         "Partition size: ", initial, extent_count, &wanted))
            return -1;
        if (!wanted || wanted > extent_count) {
            set_error_message(st, "Partition size exceeds the free space.");
            return -1;
        }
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
        gpt_set_entry((unsigned)gslot, extent_start, wanted, GPT_LINUX_FS);
        st->dirty = 1;
        build_rows(st);
        return find_gpt_row((unsigned)gslot);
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
                     "Partition size: ", initial, extent_count, &wanted))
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
                     "New size: ", initial, st->work[slot].count, &wanted))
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

static int gpt_write_entries(unsigned drive, uint32_t lba, unsigned bytes)
{
    unsigned char sec[512];
    unsigned secs = (bytes + 511) / 512;
    unsigned s, i;
    for (s = 0; s < secs; ++s) {
        unsigned off = s * 512;
        for (i = 0; i < 512; ++i) sec[i] = 0;
        for (i = 0; i < 512 && off + i < bytes; ++i)
            sec[i] = cf_gpt_entries[off + i];
        if (!block_write(drive, lba + s, sec)) return 0;
    }
    return 1;
}

static int gpt_write(struct cfdisk_state *st)
{
    unsigned char hdr[512], backup_hdr[512];
    unsigned bytes, entry_secs, hsize, i;
    uint32_t crc;
    uint64_t backup_entries;
    if (!cf_gpt_editable) {
        set_error_message(st, "GPT disk is not editable (unsupported header).");
        return 0;
    }
    bytes = cf_gpt_num_entries * cf_gpt_entry_size;
    entry_secs = (bytes + 511) / 512;
    if (cf_gpt_backup_lba >= st->total_sectors ||
        cf_gpt_entries_lba >= st->total_sectors) {
        set_error_message(st, "GPT metadata is outside the disk.");
        return 0;
    }
    backup_entries = (uint64_t)cf_gpt_backup_lba - entry_secs;
    if (backup_entries < (uint64_t)cf_gpt_entries_lba + entry_secs) {
        set_error_message(st, "GPT backup area overlaps primary entries.");
        return 0;
    }
    crc = gpt_crc32(cf_gpt_entries, bytes);
    for (i = 0; i < 512; ++i) hdr[i] = cf_gpt_header[i];
    gpt_wr64(hdr + 24, 1);
    gpt_wr64(hdr + 32, cf_gpt_backup_lba);
    gpt_wr64(hdr + 72, cf_gpt_entries_lba);
    gpt_wr32(hdr + 80, cf_gpt_num_entries);
    gpt_wr32(hdr + 84, cf_gpt_entry_size);
    gpt_wr32(hdr + 88, crc);
    hsize = gpt_rd32(hdr + 12);
    if (hsize < 92 || hsize > 512) hsize = 92;
    gpt_wr32(hdr + 12, hsize);
    gpt_wr32(hdr + 16, 0);
    crc = gpt_crc32(hdr, hsize);
    gpt_wr32(hdr + 16, crc);

    for (i = 0; i < 512; ++i) backup_hdr[i] = hdr[i];
    gpt_wr64(backup_hdr + 24, cf_gpt_backup_lba);
    gpt_wr64(backup_hdr + 32, 1);
    gpt_wr64(backup_hdr + 72, backup_entries);
    gpt_wr32(backup_hdr + 16, 0);
    crc = gpt_crc32(backup_hdr, hsize);
    gpt_wr32(backup_hdr + 16, crc);

    if (!gpt_write_entries(st->drive, (uint32_t)backup_entries, bytes) ||
        !block_write(st->drive, cf_gpt_backup_lba, backup_hdr) ||
        !gpt_write_entries(st->drive, cf_gpt_entries_lba, bytes) ||
        !block_write(st->drive, 1, hdr)) {
        set_error_message(st, "Failed to write the GPT partition table to disk.");
        return 0;
    }
    st->dirty = 0;
    fs_invalidate_drive(st->drive);
    set_message(st, "The partition table has been altered.");
    return 1;
}

static int do_write(struct cfdisk_state *st)
{
    static unsigned char sector[512];
    if (st->is_gpt) return gpt_write(st);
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
    set_message(st, "The partition table has been altered.");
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
    unsigned count, i;
    char want;
    current_menu(st, row_sel, &count);
    if (count == 0) return 0;
    want = (row_sel < row_count && rows[row_sel].is_free) ? 'n' : 'q';
    for (i = 0; i < count; ++i) {
        if (cf_menu_items[(unsigned)menu_active_indices[i]].key == want)
            return i;
    }
    return 0;
}

static void act_bootable(struct cfdisk_state *st, unsigned row_sel)
{
    int slot;
    if (st->is_gpt) {
        set_error_message(st, "Bootable flag is not available for GPT.");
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
        if (!cf_gpt_editable) {
            set_error_message(st, "GPT disk is not editable (unsupported header).");
            return;
        }
        if (row_sel >= row_count || rows[row_sel].is_free) {
            set_error_message(st, "Select a partition to delete it.");
            return;
        }
        slot = rows[row_sel].slot - 1;
        deleted_start = rows[row_sel].start;
        gpt_clear_entry((unsigned)slot);
        st->dirty = 1;
        build_rows(st);
        *row_sel_io = row_sel < row_count ? row_sel : (row_count ? row_count - 1 : 0);
        for (i = 0; i < row_count; ++i)
            if (rows[i].is_free && deleted_start >= rows[i].start &&
                deleted_start <= rows[i].end) {
                *row_sel_io = i;
                break;
            }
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
        set_error_message(st, "Changing GPT partition type is not supported.");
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
    if (st->whole_disk_fs || (st->is_gpt && !cf_gpt_editable)) {
        do_write(st); /* sets the precise error message */
        return;
    }
    if (confirm_dialog(st, row_sel, menu_sel, focus_menu, offset,
                       "Are you sure you want to write the partition table to disk? "))
        do_write(st);
    else
        set_message(st, "Did not write partition table to disk.");
}

static int act_quit(struct cfdisk_state *st, unsigned row_sel,
                    unsigned menu_sel, int focus_menu, unsigned offset)
{
    (void)st; (void)row_sel; (void)menu_sel; (void)focus_menu; (void)offset;
    return 1; /* like util-linux cfdisk: quit without writing changes */
}

/* Executes the highlighted bottom-menu item. Returns 1 to quit. */
static int execute_menu_item(struct cfdisk_state *st, unsigned *row_sel_io,
                             unsigned menu_sel, int focus_menu, unsigned offset)
{
    unsigned count;
    int r;
    char key;
    current_menu(st, *row_sel_io, &count);
    if (menu_sel >= count) return 0;
    key = cf_menu_items[(unsigned)menu_active_indices[menu_sel]].key;
    if (key == 'b') {
        act_bootable(st, *row_sel_io);
    } else if (key == 'd') {
        act_delete(st, row_sel_io);
    } else if (key == 'r') {
        r = do_resize_partition(st, *row_sel_io, menu_sel, focus_menu, offset);
        if (r >= 0) *row_sel_io = (unsigned)r;
    } else if (key == 'n') {
        r = do_new_partition(st, *row_sel_io, menu_sel, focus_menu, offset);
        if (r >= 0) *row_sel_io = (unsigned)r;
    } else if (key == 't') {
        act_type(st, *row_sel_io, menu_sel, focus_menu, offset);
    } else if (key == 'h') {
        show_help();
    } else if (key == 's') {
        *row_sel_io = do_sort(st, *row_sel_io);
    } else if (key == 'u') {
        show_dump(st);
    } else if (key == 'W') {
        act_write(st, *row_sel_io, menu_sel, focus_menu, offset);
    } else if (key == 'D') {
        cfdisk_switch_disk(st, row_sel_io);
    } else if (key == 'q') {
        return act_quit(st, *row_sel_io, menu_sel, focus_menu, offset);
    }
    return 0;
}

static unsigned selection_count(struct cfdisk_state *st)
{
    (void)st;
    return row_count;
}

static unsigned cfdisk_usable_disks(void)
{
    unsigned i, n = 0;
    for (i = 0; i < BLOCK_DRIVE_COUNT; ++i) {
        if (!block_present(i)) continue;
        if (block_kind(i) == BLOCK_KIND_ATAPI) continue;
        ++n;
    }
    return n;
}

static int cfdisk_is_usable_disk(unsigned drive)
{
    if (drive >= BLOCK_DRIVE_COUNT || !block_present(drive)) return 0;
    return block_kind(drive) != BLOCK_KIND_ATAPI;
}

static unsigned cfdisk_first_usable_disk(void)
{
    unsigned i;
    for (i = 0; i < BLOCK_DRIVE_COUNT; ++i)
        if (cfdisk_is_usable_disk(i)) return i;
    return BLOCK_DRIVE_COUNT;
}

static void cfdisk_devname(unsigned drive, char *out, unsigned capacity)
{
    char name[16];
    unsigned len = 0, i = 0;
    if (!out || !capacity) return;
    out[0] = '\0';
    block_name(drive, name, sizeof(name));
    if (!name[0]) {
        unsigned li;
        switch (drive) {
        case 1: li = 2; break;
        case 2: li = 1; break;
        default: li = drive; break;
        }
        name[0] = 's'; name[1] = 'd';
        name[2] = (char)('a' + (li % 26));
        name[3] = '\0';
    }
    {
        const char *prefix = "/dev/";
        while (prefix[len] && len + 1 < capacity) {
            out[len] = prefix[len];
            ++len;
        }
    }
    for (i = 0; name[i] && len + 1 < capacity; ++i) out[len++] = name[i];
    out[len] = '\0';
}

static int cfdisk_select_disk(unsigned current)
{
    unsigned drives[BLOCK_DRIVE_COUNT];
    unsigned n = 0, i;
    int sel = 0, top = 0;
    for (i = 0; i < BLOCK_DRIVE_COUNT; ++i) {
        if (!block_present(i)) continue;
        if (block_kind(i) == BLOCK_KIND_ATAPI) continue;
        drives[n++] = i;
        if (i == current) sel = (int)n - 1;
    }
    if (n == 0) return -1;
    if (n == 1) return (int)drives[0];
    screen_update_size();
    for (;;) {
        int y, maxrows, key;
        fill_screen();
        put_center(1, "Select disk", VGA_WHITE, BG);
        maxrows = scr_rows - 5;
        if (maxrows < 1) maxrows = 1;
        if ((unsigned)sel < (unsigned)top) top = sel;
        if ((unsigned)sel >= (unsigned)(top + maxrows))
            top = sel - maxrows + 1;
        for (y = 0; y < maxrows && (unsigned)(top + y) < n; ++y) {
            unsigned d = drives[top + y];
            char nm[16], sz[24], model[48], line[160];
            unsigned l = 0, j;
            unsigned short fg = FG, bg = BG;
            block_name(d, nm, sizeof(nm));
            block_model(d, model, sizeof(model));
            human_size_spaced(sz, sizeof(sz), block_sector_count(d));
            l = app_text(line, l, "Drive ");
            l = app_uint(line, l, d);
            l = app_text(line, l, ": /dev/");
            l = app_text(line, l, nm[0] ? nm : "sd?");
            l = app_text(line, l, "  (");
            l = app_text(line, l, sz);
            l = app_text(line, l, ")");
            if (model[0]) {
                l = app_text(line, l, "  ");
                l = app_text(line, l, model);
            }
            if (top + y == sel) {
                fg = VGA_BLACK; bg = VGA_LIGHTGRAY;
                for (j = l; j + 1 < (unsigned)scr_cols && j + 1 < sizeof(line); ++j)
                    line[j] = ' ';
                line[j] = '\0';
            }
            put_text(1, 3 + y, top + y == sel ? "> " : "  ", fg, bg);
            put_text(3, 3 + y, line, fg, bg);
        }
        put_center(ui_hint_y(),
                   "Up/Down: select  ENTER: open  ESC: cancel", FG, BG);
        screen_present();
        key = keyboard_poll_key();
        if (!key) continue;
        if (key == 27) return -1;
        if (key == KEY_UP || key == 'k') {
            if (sel > 0) --sel;
        } else if (key == KEY_DOWN || key == 'j') {
            if ((unsigned)(sel + 1) < n) ++sel;
        } else if (key == KEY_HOME) {
            sel = 0;
        } else if (key == KEY_END) {
            sel = (int)n - 1;
        } else if (key == '\n' || key == '\r') {
            return (int)drives[sel];
        }
    }
}

static int cfdisk_load_drive(struct cfdisk_state *st, unsigned drive)
{
    part_table_t table;
    static unsigned char sector[512];
    memset(st, 0, sizeof(*st));
    cf_gpt_num_entries = 0;
    cf_gpt_entry_size = 0;
    cf_gpt_entries_lba = 0;
    cf_gpt_backup_lba = 0;
    cf_gpt_first_usable = 0;
    cf_gpt_last_usable = 0;
    cf_gpt_editable = 0;
    memset(cf_gpt_entries, 0, sizeof(cf_gpt_entries));
    memset(cf_gpt_header, 0, sizeof(cf_gpt_header));
    st->drive = drive;
    cfdisk_devname(drive, st->devname, sizeof(st->devname));
    if (drive >= BLOCK_DRIVE_COUNT || !block_present(drive)) {
        both_print("cfdisk: no such device: ");
        both_print(st->devname);
        both_print("\n");
        return 0;
    }
    if (block_kind(drive) == BLOCK_KIND_ATAPI) {
        both_print("cfdisk: ");
        both_print(st->devname);
        both_print(" is a CD/DVD-ROM, not a hard disk\n");
        return 0;
    }
    st->total_sectors = block_sector_count(drive);
    block_model(drive, st->model, sizeof(st->model));
    if (!part_read_table(drive, &table)) {
        both_print("cfdisk: cannot read the partition table on ");
        both_print(st->devname);
        both_print("\n");
        return 0;
    }
    if (table.is_gpt) {
        st->is_gpt = 1;
        st->gpt_table = table;
        if (!gpt_load(st)) cf_gpt_editable = 0;
        build_rows(st);
    } else {
        if (!block_read(drive, 0, sector)) {
            both_print("cfdisk: cannot read sector 0 on ");
            both_print(st->devname);
            both_print("\n");
            return 0;
        }
        part_mbr_decode(sector, st->work);
        st->disk_id = (uint32_t)sector[440] | ((uint32_t)sector[441] << 8) |
                      ((uint32_t)sector[442] << 16) | ((uint32_t)sector[443] << 24);
        st->id_set = st->disk_id != 0;
        st->whole_disk_fs = table.whole_disk_fs;
        build_rows(st);
    }
    if (row_count == 0 && !st->is_gpt) {
        both_print("cfdisk: no partition table or free space on ");
        both_print(st->devname);
        both_print("\n");
        return 0;
    }
    return 1;
}

static int cfdisk_switch_disk(struct cfdisk_state *st, unsigned *row_sel_io)
{
    int chosen;
    if (st->dirty) {
        set_error_message(st, "Write changes before switching disks.");
        return 0;
    }
    chosen = cfdisk_select_disk(st->drive);
    if (chosen < 0) return 0;
    if ((unsigned)chosen == st->drive) return 0;
    if (!cfdisk_load_drive(st, (unsigned)chosen)) {
        set_error_message(st, "Cannot open selected disk.");
        return 0;
    }
    *row_sel_io = 0;
    return 1;
}

static int cfdisk_parse_disk_arg(const char *arg, unsigned *drive_out)
{
    char buf[32];
    unsigned n = 0, i;
    if (!arg) return 0;
    while (*arg == ' ' || *arg == '\t') ++arg;
    while (arg[n] && arg[n] != ' ' && arg[n] != '\t' && n + 1 < sizeof(buf)) {
        buf[n] = arg[n];
        ++n;
    }
    buf[n] = '\0';
    if (!n) return 0;
    if (buf[0] >= '0' && buf[0] <= '9') {
        unsigned v = 0, j;
        for (j = 0; j < n; ++j) {
            if (buf[j] < '0' || buf[j] > '9') return 0;
            v = v * 10 + (unsigned)(buf[j] - '0');
        }
        if (v < BLOCK_DRIVE_COUNT) {
            *drive_out = v;
            return 1;
        }
        return 0;
    }
    {
        char name[16];
        const char *p = buf;
        if (n > 5 && p[0] == '/' && p[1] == 'd' && p[2] == 'e' && p[3] == 'v' && p[4] == '/')
            p += 5;
        for (i = 0; i < BLOCK_DRIVE_COUNT; ++i) {
            if (!block_present(i)) continue;
            block_name(i, name, sizeof(name));
            if (name[0] && str_eq_ci(name, p)) {
                *drive_out = i;
                return 1;
            }
        }
    }
    return 0;
}

static int cfdisk_explicit_drive;

void cfdisk_main(unsigned drive)
{
    struct cfdisk_state st;
    unsigned row_sel = 0, menu_sel, offset = 0;
    int focus_menu = 0;

    screen_update_size();
    if (!cfdisk_explicit_drive) {
        unsigned usable = cfdisk_usable_disks();
        if (!usable) {
            both_print("cfdisk: no hard disk found (CD/DVD-ROM is not editable)\n");
            return;
        }
        if (!cfdisk_is_usable_disk(drive)) {
            if (usable == 1) {
                drive = cfdisk_first_usable_disk();
            } else {
                int chosen = cfdisk_select_disk(drive);
                if (chosen < 0) return;
                drive = (unsigned)chosen;
            }
        } else if (drive == fs_get_cur_drive() && usable > 1) {
            int chosen = cfdisk_select_disk(drive);
            if (chosen < 0) return;
            drive = (unsigned)chosen;
        }
    }
    if (!cfdisk_load_drive(&st, drive)) return;
    menu_sel = default_menu_sel(&st, row_sel);

    shown_valid = 0;
    vga_cursor_set_visibility(0);
    for (;;) {
        unsigned count, mcount, i, visible_rows;
        int key, r, vis;
        const char **items;
        char c;

        screen_update_size();
        count = selection_count(&st);
        if (row_sel >= count) row_sel = count ? count - 1 : 0;
        items = current_menu(&st, row_sel, &mcount);
        (void)items;
        if (mcount == 0) menu_sel = 0;
        else if (menu_sel >= mcount) menu_sel = mcount - 1;
        vis = ui_table_last_y() - ui_table_first_y() + 1;
        if (vis < 1) vis = 1;
        visible_rows = (unsigned)vis;
        if (row_sel < offset) offset = row_sel;
        if (row_sel >= offset + visible_rows)
            offset = row_sel - visible_rows + 1;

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
            focus_menu = 1;
            if (mcount) menu_sel = menu_sel ? menu_sel - 1 : mcount - 1;
        } else if (key == KEY_RIGHT) {
            focus_menu = 1;
            if (mcount) menu_sel = (menu_sel + 1) % mcount;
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
        } else if (key == KEY_DEL) {
            act_delete(&st, &row_sel);
            menu_sel = default_menu_sel(&st, row_sel);
        } else if (key >= 32 && key < 127) {
            c = (char)key;
            if (c != 'W' && c != 'D' && c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            if (c == 'x') {
                st.extra_info = !st.extra_info;
                continue;
            }
            if (c == '?') c = 'h';
            for (i = 0; i < mcount; ++i)
                if (cf_menu_items[(unsigned)menu_active_indices[i]].key == c)
                    break;
            if (i >= mcount) continue;
            switch (c) {
            case 'b':
                act_bootable(&st, row_sel);
                break;
            case 'd':
                act_delete(&st, &row_sel);
                break;
            case 'r':
                r = do_resize_partition(&st, row_sel, menu_sel, focus_menu, offset);
                if (r >= 0) row_sel = (unsigned)r;
                break;
            case 'n':
                r = do_new_partition(&st, row_sel, menu_sel, focus_menu, offset);
                if (r >= 0) row_sel = (unsigned)r;
                break;
            case 'q':
                goto done;
            case 't':
                act_type(&st, row_sel, menu_sel, focus_menu, offset);
                break;
            case 'h':
                show_help();
                break;
            case 's':
                row_sel = do_sort(&st, row_sel);
                break;
            case 'u':
                show_dump(&st);
                break;
            case 'W':
                act_write(&st, row_sel, menu_sel, focus_menu, offset);
                break;
            case 'D':
                cfdisk_switch_disk(&st, &row_sel);
                break;
            default:
                break;
            }
            menu_sel = default_menu_sel(&st, row_sel);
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
    char args[128];
    unsigned parsed;
    args[0] = '\0';
    (void)prog_args(args, sizeof(args));
    if (args[0] && cfdisk_parse_disk_arg(args, &parsed)) {
        drive = parsed;
        cfdisk_explicit_drive = 1;
    }
    cfdisk_main(drive);
    return 0;
}
