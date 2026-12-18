/* MBR/GPT partition parsing and boot-sector filesystem probing. */
#include "part.h"
#include "block.h"
#include "fatfs/string.h"

static uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const unsigned char *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static int same_bytes(const unsigned char *a, const char *b, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        if (a[i] != (unsigned char)b[i]) return 0;
    return 1;
}

static int is_power_of_two(unsigned v)
{
    return v && (v & (v - 1)) == 0;
}

/* Classify a boot sector (first 512 bytes of a volume). */
static int classify_boot_sector(const unsigned char *sec)
{
    uint16_t bps = rd16(sec + 11);
    unsigned spc = sec[13];

    /* DeltaFS superblock has no 0x55AA boot signature: magic "DFS1" at 0,
     * version 0x100 at 4, 4096-byte block size at 8, total blocks at 12. */
    if (rd32(sec) == 0x31534644u && rd32(sec + 4) == 0x00000100u &&
        rd32(sec + 8) == 4096u) {
        uint32_t total = rd32(sec + 12);
        if (total >= 32u && total <= 2048u) return FSK_DELTAFS;
        return FSK_UNKNOWN;
    }
    if (sec[510] != 0x55 || sec[511] != 0xaa) return FSK_NONE;
    if (same_bytes(sec + 3, "NTFS    ", 8)) {
        if (is_power_of_two(bps) && bps >= 256 && bps <= 4096 &&
            is_power_of_two(spc))
            return FSK_NTFS;
        return FSK_UNKNOWN;
    }
    if (same_bytes(sec + 3, "EXFAT   ", 8)) return FSK_EXFAT;
    /* FAT: require a plausible BPB plus the fstype string mkfs writes. */
    if (!is_power_of_two(bps) || bps < 512 || bps > 4096) return FSK_NONE;
    if (!is_power_of_two(spc) || spc > 128) return FSK_NONE;
    if (rd16(sec + 14) == 0) return FSK_NONE; /* reserved sectors */
    if (sec[16] != 1 && sec[16] != 2) return FSK_NONE; /* FAT count */
    if (same_bytes(sec + 82, "FAT32   ", 8)) return FSK_FAT32;
    if (same_bytes(sec + 54, "FAT12   ", 8) || same_bytes(sec + 54, "FAT16   ", 8) ||
        same_bytes(sec + 82, "FAT12   ", 8) || same_bytes(sec + 82, "FAT16   ", 8)) {
        /* Distinguish FAT12 from FAT16 by cluster count. */
        uint32_t total = rd16(sec + 19);
        uint32_t fat16 = rd16(sec + 22);
        uint32_t root_entries = rd16(sec + 17);
        uint32_t data_sec;
        uint32_t clusters;
        if (!total) total = rd32(sec + 32);
        data_sec = total - (rd16(sec + 14) + (uint32_t)sec[16] * fat16 + root_entries / (bps / 32));
        clusters = data_sec / spc;
        return clusters < 4085 ? FSK_FAT12 : FSK_FAT16;
    }
    return FSK_NONE;
}

/* ISO9660 volume descriptor scan on ATAPI units: the first descriptor
 * sits at byte 32768 (16th 2048-byte block = 512-sector start+64).
 * Only ATAPI drives are checked, so stray "CD001" bytes inside a hard
 * disk image cannot misclassify a FAT/NTFS volume. */
static int probe_iso9660(unsigned drive, uint32_t start_sector)
{
    unsigned char sec[512];
    if (block_kind(drive) != BLOCK_KIND_ATAPI) return FSK_NONE;
    if (!block_read(drive, start_sector + 64u, sec)) return FSK_NONE;
    if (sec[0] != 1 && sec[0] != 2) return FSK_NONE; /* PVD or SVD */
    if (!same_bytes(sec + 1, "CD001", 5)) return FSK_NONE;
    return FSK_ISO9660;
}

static int probe_ext(unsigned drive, uint32_t start_sector)
{
    unsigned char sec[512];
    uint32_t incompat, compat, ro_compat;
    if (!block_read(drive, start_sector + 2u, sec)) return FSK_NONE;
    if (rd16(sec + 56) != 0xEF53u) return FSK_NONE;
    compat = rd32(sec + 92);
    incompat = rd32(sec + 96);
    ro_compat = rd32(sec + 100);
    if (incompat & (0x40u | 0x80u | 0x200u | 0x400u) ||
        (ro_compat & 0x400u))
        return FSK_EXT4;
    if (compat & 0x4u) return FSK_EXT3;
    return FSK_EXT2;
}

int part_probe_fs(unsigned drive, uint32_t start_sector)
{
    unsigned char sec[512];
    int kind;
    if (!block_read(drive, start_sector, sec)) return FSK_NONE;
    kind = classify_boot_sector(sec);
    if (kind == FSK_NONE) kind = probe_ext(drive, start_sector);
    if (kind == FSK_NONE) kind = probe_iso9660(drive, start_sector);
    return kind;
}

const char *part_fs_name(int kind)
{
    switch (kind) {
    case FSK_FAT12: return "FAT12";
    case FSK_FAT16: return "FAT16";
    case FSK_FAT32: return "FAT32";
    case FSK_EXFAT: return "exFAT";
    case FSK_NTFS: return "NTFS";
    case FSK_ISO9660: return "ISO9660";
    case FSK_DELTAFS: return "DeltaFS";
    case FSK_EXT2: return "ext2";
    case FSK_EXT3: return "ext3";
    case FSK_EXT4: return "ext4";
    case FSK_UNKNOWN: return "unknown";
    default: return "none";
    }
}

void part_fat_label(unsigned drive, uint32_t start_sector, char *buffer, unsigned capacity)
{
    unsigned char sec[512];
    const unsigned char *label = NULL;
    unsigned len = 0;
    unsigned i;

    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (!block_read(drive, start_sector, sec)) return;
    if (classify_boot_sector(sec) == FSK_FAT32) {
        label = sec + 71;
        len = 11;
    } else if (sec[54] == 'F') {
        label = sec + 43;
        len = 11;
    } else {
        return;
    }
    for (i = 0; i < len; ++i) {
        char c = (char)label[i];
        if (c == '\0') break;
        if (i + 1 < capacity) buffer[i] = c;
    }
    if (i + 1 < capacity) buffer[i] = '\0';
    else buffer[capacity - 1] = '\0';
    /* Trim trailing spaces left in the 11-byte field. */
    len = strlen(buffer);
    while (len && buffer[len - 1] == ' ') buffer[--len] = '\0';
}

/* GPT type GUIDs in on-disk (mixed-endian) byte order. */
static const unsigned char guid_ms_basic[16] = {
    0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
    0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4
};
static const unsigned char guid_efi_system[16] = {
    0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
    0xBD, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B
};
static const unsigned char guid_linux_fs[16] = {
    0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
    0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE5
};

static int read_gpt(unsigned drive, part_table_t *table)
{
    unsigned char sec[512];
    uint64_t entries_lba, num_entries;
    uint32_t entry_size;
    unsigned char entry_sec[512];
    uint64_t entry_sector = 0xffffffffffffffffULL;
    unsigned slot;

    if (!block_read(drive, 1, sec)) return 0;
    if (!same_bytes(sec, "EFI PART", 8)) return 0;
    entries_lba = rd64(sec + 72);
    num_entries = rd32(sec + 80);
    entry_size = rd32(sec + 84);
    if (entry_size < 56 || entry_size > 512) return 0;

    table->is_gpt = 1;
    for (slot = 0; slot < num_entries && table->count < PART_MAX; ++slot) {
        uint64_t offset = (uint64_t)slot * entry_size;
        uint64_t lba = entries_lba + offset / 512;
        const unsigned char *entry;
        uint64_t first, last;
        unsigned empty_gud = 1;
        unsigned i;
        part_entry_t *part;

        if (lba != entry_sector) {
            if (lba > 0xffffffffULL || !block_read(drive, (uint32_t)lba, entry_sec))
                break;
            entry_sector = lba;
        }
        entry = entry_sec + (offset % 512);
        if (offset % 512 + entry_size > 512) continue; /* entry spans sectors: skip */
        for (i = 0; i < 16; ++i)
            if (entry[i]) empty_gud = 0;
        if (empty_gud) continue;
        first = rd64(entry + 32);
        last = rd64(entry + 40);
        if (last < first) continue;
        part = &table->parts[table->count++];
        part->slot = slot + 1;
        part->start = first > 0xffffffffULL ? 0xffffffffu : (uint32_t)first;
        {
            uint64_t count = last - first + 1;
            part->count = count > 0xffffffffULL ? 0xffffffffu : (uint32_t)count;
        }
        part->bootable = 0;
        if (memcmp(entry, guid_ms_basic, 16) == 0) part->type = GPT_MS_BASIC;
        else if (memcmp(entry, guid_efi_system, 16) == 0) part->type = GPT_EFI_SYSTEM;
        else if (memcmp(entry, guid_linux_fs, 16) == 0) part->type = GPT_LINUX_FS;
        else part->type = GPT_OTHER;
    }
    return 1;
}

int part_read_table(unsigned drive, part_table_t *table)
{
    unsigned char sec[512];
    unsigned i;

    memset(table, 0, sizeof(*table));
    if (!block_present(drive)) return 0;
    if (!block_read(drive, 0, sec)) return 0;
    table->present = 1;

    if (block_kind(drive) == BLOCK_KIND_ATAPI) {
        /* CD/DVD: no partition-table model here; the whole disc is one
         * ISO9660 volume (hybrid GPT layouts on data discs are ignored). */
        table->whole_disk_fs = probe_iso9660(drive, 0) == FSK_ISO9660;
        return 1;
    }

    if (sec[510] == 0x55 && sec[511] == 0xaa && sec[446 + 4] == 0xee &&
        read_gpt(drive, table))
        return 1;

    if (sec[510] != 0x55 || sec[511] != 0xaa) {
        /* A filesystem boot sector at sector 0 means an unpartitioned disk. */
        if (classify_boot_sector(sec) != FSK_NONE ||
            probe_ext(drive, 0) != FSK_NONE) table->whole_disk_fs = 1;
        return 1;
    }

    /* Sane-looking MBR entries win over a boot-sector signature at 0:
     * fdisk can convert a superfloppy by writing entries into the
     * (unused) tail of its boot sector, and mkfs.fat/NTFS leave that area
     * zeroed, so a plain whole-disk filesystem has no entries here. */
    {
        uint32_t total = block_sector_count(drive);
        int any = 0, sane = 1;
        for (i = 0; i < 4; ++i) {
            const unsigned char *entry = sec + 446 + i * 16;
            uint32_t start = rd32(entry + 8);
            uint32_t count = rd32(entry + 12);
            if (entry[4] == 0 && count == 0) continue;
            if (entry[4] == 0 || count == 0 || start == 0 ||
                (entry[0] != 0x00 && entry[0] != 0x80) ||
                (total && (uint64_t)start + count > total)) {
                sane = 0;
                break;
            }
            any = 1;
        }
        if (!any || !sane) {
            if (classify_boot_sector(sec) != FSK_NONE ||
                probe_ext(drive, 0) != FSK_NONE) {
                table->whole_disk_fs = 1;
                return 1;
            }
            if (!any) return 1; /* valid signature, empty table */
        }
    }

    for (i = 0; i < 4; ++i) {
        const unsigned char *entry = sec + 446 + i * 16;
        part_entry_t *part;
        if (entry[4] == 0) continue;
        part = &table->parts[table->count++];
        part->slot = i + 1;
        part->bootable = entry[0] == 0x80;
        part->type = entry[4];
        part->start = rd32(entry + 8);
        part->count = rd32(entry + 12);
    }
    return 1;
}

void part_mbr_decode(const unsigned char sector[512], mbr_entry_t entries[4])
{
    unsigned i;
    for (i = 0; i < 4; ++i) {
        const unsigned char *entry = sector + 446 + i * 16;
        entries[i].bootable = entry[0] == 0x80;
        entries[i].type = entry[4];
        entries[i].start = rd32(entry + 8);
        entries[i].count = rd32(entry + 12);
        entries[i].present = entry[4] != 0 && entries[i].count != 0;
    }
}

void part_mbr_encode(unsigned char sector[512], const mbr_entry_t entries[4])
{
    unsigned i;
    for (i = 0; i < 4; ++i) {
        unsigned char *entry = sector + 446 + i * 16;
        memset(entry, 0, 16);
        if (!entries[i].present) continue;
        entry[0] = entries[i].bootable ? 0x80 : 0x00;
        entry[1] = 0xFE;
        entry[2] = 0xFF;
        entry[3] = 0xFF;
        entry[4] = entries[i].type;
        entry[5] = 0xFE;
        entry[6] = 0xFF;
        entry[7] = 0xFF;
        wr32(entry + 8, entries[i].start);
        wr32(entry + 12, entries[i].count);
    }
    sector[510] = 0x55;
    sector[511] = 0xaa;
}

int part_mbr_largest_free(const mbr_entry_t entries[4], uint32_t total_sectors,
                          uint32_t *start, uint32_t *count)
{
    /* Occupied ranges are sorted with a tiny insertion pass over at most
     * four entries; gaps are scanned from sector 1 (sector 0 is the MBR). */
    uint32_t ranges[4][2];
    unsigned n = 0;
    unsigned i, j;
    uint32_t cursor = 1;
    uint32_t best_start = 0, best_count = 0;

    *start = 0;
    *count = 0;
    if (total_sectors <= 1) return 0;
    for (i = 0; i < 4; ++i) {
        if (!entries[i].present) continue;
        ranges[n][0] = entries[i].start;
        ranges[n][1] = entries[i].start + entries[i].count;
        if (ranges[n][1] < ranges[n][0]) ranges[n][1] = 0xffffffffu;
        ++n;
    }
    for (i = 0; i < n; ++i)
        for (j = i + 1; j < n; ++j)
            if (ranges[j][0] < ranges[i][0]) {
                uint32_t tmp = ranges[i][0];
                ranges[i][0] = ranges[j][0];
                ranges[j][0] = tmp;
                tmp = ranges[i][1];
                ranges[i][1] = ranges[j][1];
                ranges[j][1] = tmp;
            }
    for (i = 0; i <= n; ++i) {
        uint32_t end = (i < n) ? ranges[i][0] : total_sectors;
        if (end > total_sectors) end = total_sectors;
        if (end > cursor && end - cursor > best_count) {
            best_start = cursor;
            best_count = end - cursor;
        }
        if (i < n && ranges[i][1] > cursor) cursor = ranges[i][1];
    }
    if (!best_count) return 0;
    *start = best_start;
    *count = best_count;
    return 1;
}
