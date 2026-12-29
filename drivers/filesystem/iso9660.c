/* Read-only ISO9660 (CD/DVD) filesystem driver. See iso9660.h for the
 * contract. All disc access goes through block_read2048(), so the same
 * code runs in the kernel (ATAPI packet reads) and in host tests
 * (tests/test_iso9660.c stubs the block layer over a memory image). */
#include "iso9660.h"
#include "block.h"
#include "fatfs/string.h" /* memcpy/memcmp/strchr (also works on host) */

#define ISO_BLOCK_SIZE 2048u
#define ISO_NAME_MAX 128u /* decoded name buffer incl. NUL */

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Single shared raw-block cache (see iso9660.h). All driver access is
 * sequential: lookups extract record fields before the next fetch, and
 * file reads copy out before advancing, so sharing one buffer between
 * mounts is safe. Keyed by drive+LBA, so volumes never cross-talk. */
static uint8_t iso_block_cache[ISO_BLOCK_SIZE];
static uint32_t iso_cache_lba;
static unsigned iso_cache_drive;
static int iso_cache_valid;

/* SMP: block cache and lookups are shared by all CPUs. Serialize ISO
 * operations without cli (block_read2048 may poll timer ticks). */
static volatile int iso_lock_word;

static void iso_lock(void)
{
    while (__sync_lock_test_and_set(&iso_lock_word, 1)) {
        while (iso_lock_word)
            __asm__ volatile("pause");
    }
}

static void iso_unlock(void)
{
    __sync_lock_release(&iso_lock_word);
}

static const uint8_t *iso_get_block(const delta_iso_t *vol, uint32_t lba)
{
    if (!iso_cache_valid || iso_cache_drive != vol->drive ||
        iso_cache_lba != lba) {
        if (!block_read2048(vol->drive, lba, iso_block_cache)) {
            iso_cache_valid = 0;
            return 0;
        }
        iso_cache_drive = vol->drive;
        iso_cache_lba = lba;
        iso_cache_valid = 1;
    }
    return iso_block_cache;
}

typedef struct {
    uint32_t extents[DELTA_ISO_MAX_EXTENTS];
    uint32_t sizes[DELTA_ISO_MAX_EXTENTS];
    unsigned nextents;
    int is_dir;
    uint64_t size; /* concatenated size over all segments */
} iso_entry_t;

/* Decode a directory-record name. Plain names lose the ";version"
 * suffix and a trailing '.'; the special one-byte names 0x00/0x01
 * decode to "." / "..". Joliet UCS-2BE folds to ASCII ('?' when the
 * character cannot be represented). */
static void decode_name(const delta_iso_t *vol, const uint8_t *name,
                        unsigned len, char *out, unsigned capacity)
{
    unsigned o = 0;
    if (!vol->joliet) {
        if (len == 1 && name[0] == 0x00) {
            if (capacity > 1) { out[0] = '.'; out[1] = '\0'; }
            else if (capacity) out[0] = '\0';
            return;
        }
        if (len == 1 && name[0] == 0x01) {
            if (capacity > 2) { out[0] = '.'; out[1] = '.'; out[2] = '\0'; }
            else if (capacity) out[0] = '\0';
            return;
        }
        for (unsigned i = 0; i < len; ++i) {
            char c = (char)name[i];
            if (c == ';') break;
            if (o + 1 < capacity) out[o++] = c;
        }
        if (o && out[o - 1] == '.') --o; /* "FILE.;1" -> "FILE" */
        out[o] = '\0';
        return;
    }
    /* Joliet special names: UCS-2BE 0x0000 = ".", 0x0001 = "..". */
    if (len == 2 && name[0] == 0x00 && (name[1] == 0x00 || name[1] == 0x01)) {
        if (capacity > 2) {
            out[0] = '.';
            out[1] = name[1] ? '.' : '\0';
            out[2] = '\0';
        } else if (capacity) {
            out[0] = '\0';
        }
        return;
    }
    for (unsigned i = 0; i + 1 < len && o + 1 < capacity; i += 2) {
        uint8_t hi = name[i], lo = name[i + 1];
        char c = (hi == 0 && lo >= 0x20 && lo < 0x7f) ? (char)lo : '?';
        if (c == ';') break;
        out[o++] = c;
    }
    out[o] = '\0';
}

static int name_eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 'a' + 'A');
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 'a' + 'A');
        if (ca != cb) return 0;
        ++a;
        ++b;
    }
    return *a == *b;
}

/* Sequential scan over a directory's extent segments. Records never
 * cross a 2048-byte block boundary (ISO9660); a zero length byte skips
 * to the next block. Returns 1 record, 0 end, -1 hard error. */
typedef struct {
    delta_iso_t *vol;
    uint32_t extents[DELTA_ISO_MAX_EXTENTS];
    uint32_t sizes[DELTA_ISO_MAX_EXTENTS];
    unsigned nextents;
    unsigned seg;
    uint32_t seg_pos;
    char name[ISO_NAME_MAX];
    uint32_t extent;
    uint32_t size;
    uint8_t flags;
} iso_dir_cursor_t;

static void cursor_init(iso_dir_cursor_t *cur, delta_iso_t *vol,
                        const iso_entry_t *entry)
{
    memset(cur, 0, sizeof(*cur));
    cur->vol = vol;
    memcpy(cur->extents, entry->extents, sizeof(cur->extents));
    memcpy(cur->sizes, entry->sizes, sizeof(cur->sizes));
    cur->nextents = entry->nextents;
}

static int cursor_next(iso_dir_cursor_t *cur)
{
    while (cur->seg < cur->nextents) {
        uint32_t seg_size = cur->sizes[cur->seg];
        uint32_t blk_off, blk;
        const uint8_t *rec;
        unsigned len;
        if (cur->seg_pos >= seg_size) {
            ++cur->seg;
            cur->seg_pos = 0;
            continue;
        }
        blk_off = cur->seg_pos % ISO_BLOCK_SIZE;
        blk = cur->extents[cur->seg] + cur->seg_pos / ISO_BLOCK_SIZE;
        {
            const uint8_t *blkdata = iso_get_block(cur->vol, blk);
            if (!blkdata) return -1;
            rec = blkdata + blk_off;
        }
        len = rec[0];
        if (len == 0) {
            cur->seg_pos += ISO_BLOCK_SIZE - blk_off;
            continue;
        }
        if (blk_off + len > ISO_BLOCK_SIZE ||
            cur->seg_pos + len > seg_size)
            return 0; /* malformed tail: treat as end */
        cur->extent = rd_le32(rec + 2);
        cur->size = rd_le32(rec + 10);
        cur->flags = rec[25];
        decode_name(cur->vol, rec + 33, rec[32], cur->name,
                    sizeof(cur->name));
        cur->seg_pos += len;
        return 1;
    }
    return 0;
}

/* Entry for the record the cursor just returned, following the
 * multi-extent chain (flag 0x80: another record of the same name
 * follows). */
static int entry_from_cursor(iso_dir_cursor_t *cur, iso_entry_t *entry)
{
    unsigned n = 0;
    entry->is_dir = (cur->flags & 2u) != 0;
    entry->size = 0;
    for (;;) {
        if (n >= DELTA_ISO_MAX_EXTENTS) return 0;
        entry->extents[n] = cur->extent;
        entry->sizes[n] = cur->size;
        entry->size += cur->size;
        ++n;
        if (!(cur->flags & 0x80u)) break;
        if (cursor_next(cur) != 1) return 0; /* broken chain */
    }
    entry->nextents = n;
    return 1;
}

static int iso_lookup(delta_iso_t *vol, const char *path, iso_entry_t *out)
{
    iso_entry_t cur;
    const char *p;
    if (!vol || !path) return 0;
    memset(&cur, 0, sizeof(cur));
    cur.nextents = 1;
    cur.extents[0] = vol->root_extent;
    cur.sizes[0] = vol->root_size;
    cur.is_dir = 1;
    cur.size = vol->root_size;

    p = path;
    while (*p) {
        const char *start;
        unsigned clen;
        char comp[ISO_NAME_MAX];
        iso_dir_cursor_t cursor;
        int found = 0;
        while (*p == '/') ++p;
        if (!*p) break;
        if (!cur.is_dir) return 0;
        start = p;
        while (*p && *p != '/') ++p;
        clen = (unsigned)(p - start);
        if (clen == 1 && start[0] == '.') continue; /* "." stays put */
        if (clen + 1 > sizeof(comp)) return 0;
        memcpy(comp, start, clen);
        comp[clen] = '\0';
        /* Tolerate a typed ";version" suffix like the stored names. */
        {
            char *semi = strchr(comp, ';');
            if (semi) *semi = '\0';
        }
        cursor_init(&cursor, vol, &cur);
        while (cursor_next(&cursor) == 1) {
            if (name_eq(cursor.name, comp)) {
                iso_entry_t next;
                memset(&next, 0, sizeof(next));
                if (!entry_from_cursor(&cursor, &next)) return 0;
                cur = next;
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    }
    *out = cur;
    return 1;
}

static int iso_mount_locked(delta_iso_t *vol, unsigned drive)
{
    int have_pvd = 0, have_joliet = 0;
    uint32_t pvd_extent = 0, pvd_size = 0, joliet_extent = 0, joliet_size = 0;
    uint32_t blk;

    if (!vol) return 0;
    memset(vol, 0, sizeof(*vol));
    vol->drive = drive;

    for (blk = 16; blk < 16 + 64; ++blk) {
        uint8_t type;
        const uint8_t *desc = iso_get_block(vol, blk);
        if (!desc) return 0;
        if (memcmp(desc + 1, "CD001", 5) != 0) break;
        type = desc[0];
        if (type == 255) break; /* volume descriptor terminator */
        if (type == 1 && !have_pvd) {
            unsigned len = 0;
            memcpy(vol->label, desc + 40, 32);
            vol->label[32] = '\0';
            while (len < 32 && vol->label[len]) ++len;
            while (len && vol->label[len - 1] == ' ')
                vol->label[--len] = '\0';
            vol->volume_blocks = rd_le32(desc + 80);
            pvd_extent = rd_le32(desc + 156 + 2);
            pvd_size = rd_le32(desc + 156 + 10);
            have_pvd = 1;
        } else if (type == 2 && !have_joliet) {
            const uint8_t *esc = desc + 88;
            if (esc[0] == '%' && esc[1] == '/' &&
                (esc[2] == '@' || esc[2] == 'C' || esc[2] == 'E')) {
                joliet_extent = rd_le32(desc + 156 + 2);
                joliet_size = rd_le32(desc + 156 + 10);
                have_joliet = 1;
            }
        }
    }
    if (!have_pvd) return 0;
    if (have_joliet) {
        vol->root_extent = joliet_extent;
        vol->root_size = joliet_size;
        vol->joliet = 1;
    } else {
        vol->root_extent = pvd_extent;
        vol->root_size = pvd_size;
    }
    return vol->root_size != 0;
}

static int iso_stat_locked(delta_iso_t *vol, const char *path, int *is_dir,
                           uint64_t *size)
{
    iso_entry_t entry;
    if (!iso_lookup(vol, path, &entry)) return 0;
    if (is_dir) *is_dir = entry.is_dir;
    if (size) *size = entry.size;
    return 1;
}

static int iso_list_locked(delta_iso_t *vol, const char *path,
                           delta_iso_list_cb cb, void *ctx)
{
    iso_entry_t entry;
    iso_dir_cursor_t cursor;
    int r;
    if (!cb || !iso_lookup(vol, path, &entry) || !entry.is_dir) return 0;
    cursor_init(&cursor, vol, &entry);
    {
        int continuation = 0; /* previous record had flag 0x80 set */
        while ((r = cursor_next(&cursor)) == 1) {
            int more = (cursor.flags & 0x80u) != 0;
            if (!continuation &&
                !name_eq(cursor.name, ".") && !name_eq(cursor.name, "..")) {
                if (cb(cursor.name, (cursor.flags & 2u) != 0, ctx))
                    return 1;
            }
            continuation = more;
        }
    }
    return r == 0;
}

static int iso_label_locked(delta_iso_t *vol, char *buffer, unsigned capacity)
{
    unsigned i = 0;
    if (!vol || !buffer || !capacity) return 0;
    while (vol->label[i] && i + 1 < capacity) {
        buffer[i] = vol->label[i];
        ++i;
    }
    buffer[i] = '\0';
    return 1;
}

static int iso_open_file_locked(delta_iso_t *vol, const char *path,
                                delta_iso_file_t *out)
{
    iso_entry_t entry;
    if (!out || !iso_lookup(vol, path, &entry) || entry.is_dir) return 0;
    memset(out, 0, sizeof(*out));
    out->vol = vol;
    memcpy(out->extents, entry.extents, sizeof(out->extents));
    memcpy(out->sizes, entry.sizes, sizeof(out->sizes));
    out->nextents = entry.nextents;
    out->total = entry.size;
    return 1;
}

uint64_t delta_iso_file_size(delta_iso_file_t *file)
{
    return file ? file->total : 0;
}

static int iso_read_file_locked(delta_iso_file_t *file, void *buffer,
                                unsigned length)
{
    unsigned done = 0;
    uint8_t *dst = buffer;
    if (!file || !file->vol || !buffer) return -1;
    while (done < length) {
        uint32_t seg_size, blk_off, blk, chunk;
        if (file->seg >= file->nextents) break;
        seg_size = file->sizes[file->seg];
        if (file->seg_off >= seg_size) {
            ++file->seg;
            file->seg_off = 0;
            continue;
        }
        blk_off = file->seg_off % ISO_BLOCK_SIZE;
        blk = file->extents[file->seg] + file->seg_off / ISO_BLOCK_SIZE;
        {
            const uint8_t *blkdata = iso_get_block(file->vol, blk);
            if (!blkdata) return done ? (int)done : -1;
            chunk = ISO_BLOCK_SIZE - blk_off;
            if (chunk > seg_size - file->seg_off)
                chunk = seg_size - file->seg_off;
            if (chunk > length - done)
                chunk = length - done;
            memcpy(dst + done, blkdata + blk_off, chunk);
        }
        file->seg_off += chunk;
        done += chunk;
    }
    return (int)done;
}

void delta_iso_close_file(delta_iso_file_t *file)
{
    (void)file; /* caller-owned handle: nothing to release */
}

int delta_iso_mount(delta_iso_t *vol, unsigned drive)
{
    int r;
    iso_lock();
    r = iso_mount_locked(vol, drive);
    iso_unlock();
    return r;
}

int delta_iso_stat(delta_iso_t *vol, const char *path, int *is_dir,
                   uint64_t *size)
{
    int r;
    iso_lock();
    r = iso_stat_locked(vol, path, is_dir, size);
    iso_unlock();
    return r;
}

int delta_iso_list(delta_iso_t *vol, const char *path, delta_iso_list_cb cb,
                   void *ctx)
{
    int r;
    iso_lock();
    r = iso_list_locked(vol, path, cb, ctx);
    iso_unlock();
    return r;
}

int delta_iso_label(delta_iso_t *vol, char *buffer, unsigned capacity)
{
    int r;
    iso_lock();
    r = iso_label_locked(vol, buffer, capacity);
    iso_unlock();
    return r;
}

int delta_iso_open_file(delta_iso_t *vol, const char *path,
                        delta_iso_file_t *out)
{
    int r;
    iso_lock();
    r = iso_open_file_locked(vol, path, out);
    iso_unlock();
    return r;
}

int delta_iso_read_file(delta_iso_file_t *file, void *buffer,
                        unsigned length)
{
    int r;
    iso_lock();
    r = iso_read_file_locked(file, buffer, length);
    iso_unlock();
    return r;
}
