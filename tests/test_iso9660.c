/* Host test for the read-only ISO9660/Joliet driver
 * (drivers/filesystem/iso9660.c). The block layer is stubbed over
 * in-memory disc images built by put_record()/put_pvd() below:
 *   drive 1: plain ISO9660 (KERNEL.BIN;1-style names, ;version suffixes,
 *            a subdirectory and a two-extent file)
 *   drive 2: the same label with a Joliet SVD (UCS-2BE tree preferred)
 *   drive 3: garbage (no CD001) — mount must fail
 * Run via `make test-iso9660`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drivers/filesystem/iso9660.h"
#include "drivers/filesystem/block.h" /* block_read2048 prototype */

#define SECT 2048u
#define NSECT 64u

static unsigned char img_plain[NSECT * SECT];
static unsigned char img_joliet[NSECT * SECT];
static unsigned char img_garbage[NSECT * SECT];

static unsigned checks, failures;

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

/* --- block layer stub: drive 1/2/3 -> the three images above --- */
int block_read2048(unsigned drive, uint32_t lba, void *buffer)
{
    const unsigned char *img;
    if (!buffer || lba >= NSECT) return 0;
    switch (drive) {
    case 1: img = img_plain; break;
    case 2: img = img_joliet; break;
    case 3: img = img_garbage; break;
    default: return 0;
    }
    memcpy(buffer, img + (size_t)lba * SECT, SECT);
    return 1;
}

/* --- minimal ISO9660 image builder --- */
static void put_le16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}
static void put_be16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}
static void put_le32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}
static void put_be32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}
static void put_both32(unsigned char *p, uint32_t v)
{
    put_le32(p, v);
    put_be32(p + 4, v);
}
static void put_both16(unsigned char *p, unsigned v)
{
    put_le16(p, v);
    put_be16(p + 2, v);
}

/* One directory record at buf+off; returns the record length. */
static unsigned put_record(unsigned char *buf, unsigned off, uint32_t extent,
                           uint32_t size, uint8_t flags,
                           const unsigned char *name, unsigned name_len)
{
    unsigned char *r = buf + off;
    unsigned len = 33 + name_len;
    if (len & 1) ++len; /* records are even-length */
    memset(r, 0, len);
    r[0] = (unsigned char)len;
    put_both32(r + 2, extent);
    put_both32(r + 10, size);
    r[25] = flags;
    put_both16(r + 28, 1);
    r[32] = (unsigned char)name_len;
    memcpy(r + 33, name, name_len);
    return len;
}

/* Primary (type 1) or supplementary (type 2) volume descriptor. */
static void put_descriptor(unsigned char *img, uint32_t lba, uint8_t type,
                           const char *label, uint32_t root_extent,
                           uint32_t root_size, const char *escape)
{
    unsigned char *d = img + (size_t)lba * SECT;
    d[0] = type;
    memcpy(d + 1, "CD001", 5);
    d[6] = 1;
    if (label) {
        size_t n = strlen(label);
        if (n > 32) n = 32;
        memset(d + 40, ' ', 32);
        memcpy(d + 40, label, n);
    }
    put_both32(d + 80, NSECT);
    put_both16(d + 128, SECT);
    put_record(d, 156, root_extent, root_size, 2,
               (const unsigned char *)"\0", 1);
    if (escape) memcpy(d + 88, escape, 3);
}

static const char HELLO_TEXT[] = "hello iso9660\n";
static const char README_TEXT[] = "readme in DOCS\n";
static const char BIG_PART1[] = "0123456789ABCDEF";
static const char BIG_PART2[] = "fedcba9876543210";

/* Blocks used by both images:
 *   plain:  PVD 16, term 17, root 18, DOCS 19, HELLO 20, BIG#1 21, BIG#2 22
 *   joliet: PVD 16, SVD 17, term 18, plain root 19, joliet root 20,
 *           HELLO 21, DOCS 22, README 23 */
static void build_plain(void)
{
    unsigned char *root = img_plain + 18 * SECT;
    unsigned char *docs = img_plain + 19 * SECT;
    unsigned off;
    put_descriptor(img_plain, 16, 1, "DELTAOS_TEST", 18, SECT, 0);
    img_plain[17 * SECT] = 255;
    memcpy(img_plain + 17 * SECT + 1, "CD001", 5);

    off = 0;
    off += put_record(root, off, 18, SECT, 2, (const unsigned char *)"\0", 1);
    off += put_record(root, off, 18, SECT, 2, (const unsigned char *)"\1", 1);
    off += put_record(root, off, 21, (uint32_t)strlen(BIG_PART1), 0x80,
                      (const unsigned char *)"BIG.BIN;1", 9);
    /* multi-extent continuation: same name, flag 0x80 clear here */
    off += put_record(root, off, 22, (uint32_t)strlen(BIG_PART2), 0,
                      (const unsigned char *)"BIG.BIN;1", 9);
    off += put_record(root, off, 19, SECT, 2,
                      (const unsigned char *)"DOCS", 4);
    off += put_record(root, off, 20, (uint32_t)strlen(HELLO_TEXT), 0,
                      (const unsigned char *)"HELLO.TXT;1", 11);

    off = 0;
    off += put_record(docs, off, 19, SECT, 2, (const unsigned char *)"\0", 1);
    off += put_record(docs, off, 18, SECT, 2, (const unsigned char *)"\1", 1);
    off += put_record(docs, off, 23, (uint32_t)strlen(README_TEXT), 0,
                      (const unsigned char *)"README.;1", 9);

    memcpy(img_plain + 20 * SECT, HELLO_TEXT, strlen(HELLO_TEXT));
    memcpy(img_plain + 21 * SECT, BIG_PART1, strlen(BIG_PART1));
    memcpy(img_plain + 22 * SECT, BIG_PART2, strlen(BIG_PART2));
    memcpy(img_plain + 23 * SECT, README_TEXT, strlen(README_TEXT));
}

/* UCS-2BE encode ASCII text into dst; returns byte length. */
static unsigned ucs2(const char *s, unsigned char *dst)
{
    unsigned n = 0;
    while (s[n]) {
        dst[2 * n] = 0;
        dst[2 * n + 1] = (unsigned char)s[n];
        ++n;
    }
    return 2 * n;
}

static void build_joliet(void)
{
    unsigned char *root = img_joliet + 20 * SECT;
    unsigned char *docs = img_joliet + 22 * SECT;
    unsigned char namebuf[64];
    unsigned off, nlen;

    put_descriptor(img_joliet, 16, 1, "JOLIET_TEST", 19, SECT, 0);
    put_descriptor(img_joliet, 17, 2, "JOLIET_TEST", 20, SECT, "%/C");
    img_joliet[18 * SECT] = 255;
    memcpy(img_joliet + 18 * SECT + 1, "CD001", 5);

    /* plain root: one decoy file the Joliet tree must shadow */
    off = 0;
    off += put_record(img_joliet + 19 * SECT, off, 19, SECT, 2,
                      (const unsigned char *)"\0", 1);
    off += put_record(img_joliet + 19 * SECT, off, 19, SECT, 2,
                      (const unsigned char *)"\1", 1);
    off += put_record(img_joliet + 19 * SECT, off, 21,
                      (uint32_t)strlen(HELLO_TEXT), 0,
                      (const unsigned char *)"DECOY.TXT;1", 11);

    /* Joliet root: hello.txt (file), Docs (dir) */
    off = 0;
    off += put_record(root, off, 20, SECT, 2,
                      (const unsigned char *)"\0\0", 2);
    off += put_record(root, off, 20, SECT, 2,
                      (const unsigned char *)"\0\1", 2);
    nlen = ucs2("hello.txt", namebuf);
    off += put_record(root, off, 21, (uint32_t)strlen(HELLO_TEXT), 0,
                      namebuf, nlen);
    nlen = ucs2("Docs", namebuf);
    off += put_record(root, off, 22, SECT, 2, namebuf, nlen);

    /* Joliet Docs: caf<U+00E9>.txt folds to "caf?.txt" */
    off = 0;
    off += put_record(docs, off, 22, SECT, 2,
                      (const unsigned char *)"\0\0", 2);
    off += put_record(docs, off, 20, SECT, 2,
                      (const unsigned char *)"\0\1", 2);
    {
        static const unsigned char cafe[] = {
            0, 'c', 0, 'a', 0, 'f', 0, 0xe9, 0, '.', 0, 't', 0, 'x', 0, 't'
        };
        off += put_record(docs, off, 23, (uint32_t)strlen(README_TEXT), 0,
                          cafe, sizeof(cafe));
    }

    memcpy(img_joliet + 21 * SECT, HELLO_TEXT, strlen(HELLO_TEXT));
    memcpy(img_joliet + 23 * SECT, README_TEXT, strlen(README_TEXT));
}

/* --- listing collector --- */
struct listing {
    char names[8][64];
    int is_dir[8];
    unsigned count;
};

static int collect_cb(const char *name, int is_dir, void *ctx)
{
    struct listing *l = ctx;
    if (l->count < 8) {
        size_t nl = strlen(name);
        if (nl >= sizeof(l->names[l->count]))
            nl = sizeof(l->names[l->count]) - 1;
        memcpy(l->names[l->count], name, nl);
        l->names[l->count][nl] = '\0';
        l->is_dir[l->count] = is_dir;
    }
    ++l->count;
    return 0;
}

static int listing_has(const struct listing *l, const char *name, int is_dir)
{
    for (unsigned i = 0; i < l->count && i < 8; ++i)
        if (strcmp(l->names[i], name) == 0 && l->is_dir[i] == is_dir)
            return 1;
    return 0;
}

/* Read a whole (small) file through the streaming API using several
 * odd-sized chunks; returns byte count or -1. */
static int read_all(delta_iso_t *vol, const char *path, char *buf,
                    unsigned capacity)
{
    delta_iso_file_t f;
    unsigned total = 0;
    if (!delta_iso_open_file(vol, path, &f)) return -1;
    for (;;) {
        int n = delta_iso_read_file(&f, buf + total, 3);
        if (n < 0) { delta_iso_close_file(&f); return -1; }
        if (n == 0) break;
        total += (unsigned)n;
        if (total >= capacity) { delta_iso_close_file(&f); return -2; }
    }
    delta_iso_close_file(&f);
    buf[total] = '\0';
    return (int)total;
}

static void test_plain(void)
{
    delta_iso_t vol;
    struct listing l;
    int is_dir = -1;
    uint64_t size = 0;
    char buf[128];
    char labelbuf[40];
    int n;

    CHECK(delta_iso_mount(&vol, 1), "plain mount failed");
    CHECK(!vol.joliet, "plain image must not be Joliet");
    CHECK(delta_iso_label(&vol, labelbuf, sizeof(labelbuf)) &&
          strcmp(labelbuf, "DELTAOS_TEST") == 0,
          "label mismatch: '%s'", labelbuf);

    memset(&l, 0, sizeof(l));
    CHECK(delta_iso_list(&vol, "/", collect_cb, &l), "list / failed");
    CHECK(l.count == 3, "root must have 3 entries, got %u", l.count);
    CHECK(listing_has(&l, "HELLO.TXT", 0), "HELLO.TXT missing in root list");
    CHECK(listing_has(&l, "DOCS", 1), "DOCS (dir) missing in root list");
    CHECK(listing_has(&l, "BIG.BIN", 0), "BIG.BIN missing in root list");

    CHECK(delta_iso_stat(&vol, "/HELLO.TXT;1", &is_dir, &size) &&
          !is_dir && size == strlen(HELLO_TEXT),
          "stat HELLO.TXT;1: dir=%d size=%llu", is_dir,
          (unsigned long long)size);
    CHECK(delta_iso_stat(&vol, "/docs/readme", &is_dir, &size) &&
          !is_dir && size == strlen(README_TEXT),
          "stat /docs/readme (case-insensitive, suffixless) failed");
    CHECK(delta_iso_stat(&vol, "/DOCS/../HELLO.TXT", &is_dir, &size) &&
          !is_dir, "stat via .. failed");
    CHECK(delta_iso_stat(&vol, "/./HELLO.TXT", &is_dir, &size) &&
          !is_dir, "stat via . failed");
    CHECK(!delta_iso_stat(&vol, "/NOPE.TXT", &is_dir, &size),
          "stat of missing file must fail");
    CHECK(!delta_iso_stat(&vol, "/HELLO.TXT/CHILD", &is_dir, &size),
          "stat below a file must fail");

    n = read_all(&vol, "/HELLO.TXT", buf, sizeof(buf) - 1);
    CHECK(n == (int)strlen(HELLO_TEXT) && strcmp(buf, HELLO_TEXT) == 0,
          "HELLO.TXT content mismatch (n=%d)", n);
    n = read_all(&vol, "/DOCS/README", buf, sizeof(buf) - 1);
    CHECK(n == (int)strlen(README_TEXT) && strcmp(buf, README_TEXT) == 0,
          "README content mismatch (n=%d)", n);
    n = read_all(&vol, "/BIG.BIN", buf, sizeof(buf) - 1);
    CHECK(n == (int)(strlen(BIG_PART1) + strlen(BIG_PART2)) &&
          strcmp(buf, "0123456789ABCDEF" "fedcba9876543210") == 0,
          "multi-extent BIG.BIN mismatch (n=%d)", n);

    {
        delta_iso_file_t f;
        CHECK(!delta_iso_open_file(&vol, "/DOCS", &f),
              "opening a directory must fail");
    }
    CHECK(!delta_iso_list(&vol, "/HELLO.TXT", collect_cb, &l),
          "listing a file must fail");
}

static void test_joliet(void)
{
    delta_iso_t vol;
    struct listing l;
    int is_dir = -1;
    uint64_t size = 0;
    char buf[128];
    int n;

    CHECK(delta_iso_mount(&vol, 2), "joliet mount failed");
    CHECK(vol.joliet, "Joliet SVD must be preferred over the PVD tree");

    memset(&l, 0, sizeof(l));
    CHECK(delta_iso_list(&vol, "/", collect_cb, &l), "joliet list / failed");
    CHECK(l.count == 2, "joliet root must have 2 entries, got %u", l.count);
    CHECK(listing_has(&l, "hello.txt", 0), "hello.txt missing in Joliet list");
    CHECK(listing_has(&l, "Docs", 1), "Docs (dir) missing in Joliet list");
    CHECK(!listing_has(&l, "DECOY.TXT", 0),
          "DECOY.TXT from the plain tree must be shadowed by Joliet");

    memset(&l, 0, sizeof(l));
    CHECK(delta_iso_list(&vol, "/docs", collect_cb, &l),
          "joliet list /docs failed");
    CHECK(listing_has(&l, "caf?.txt", 0),
          "non-ASCII Joliet name must fold to '?', got %u entries", l.count);

    CHECK(delta_iso_stat(&vol, "/HELLO.TXT", &is_dir, &size) &&
          !is_dir && size == strlen(HELLO_TEXT),
          "case-insensitive stat on Joliet tree failed");
    n = read_all(&vol, "/hello.txt", buf, sizeof(buf) - 1);
    CHECK(n == (int)strlen(HELLO_TEXT) && strcmp(buf, HELLO_TEXT) == 0,
          "Joliet hello.txt content mismatch (n=%d)", n);
    CHECK(delta_iso_stat(&vol, "/Docs/../hello.txt", &is_dir, &size) &&
          !is_dir, "Joliet .. lookup failed");
}

static void test_interleaved_and_garbage(void)
{
    delta_iso_t plain, joliet;
    char buf[64];
    int n;

    CHECK(delta_iso_mount(&plain, 1), "re-mount plain failed");
    CHECK(delta_iso_mount(&joliet, 2), "re-mount joliet failed");
    /* Alternate volumes: the shared block cache is keyed by drive+LBA,
     * so neither mount may see the other's sectors. */
    n = read_all(&plain, "/HELLO.TXT", buf, sizeof(buf) - 1);
    CHECK(n > 0 && strcmp(buf, HELLO_TEXT) == 0,
          "plain read after joliet mount mismatch");
    n = read_all(&joliet, "/hello.txt", buf, sizeof(buf) - 1);
    CHECK(n > 0 && strcmp(buf, HELLO_TEXT) == 0,
          "joliet read after plain read mismatch");
    n = read_all(&plain, "/DOCS/README", buf, sizeof(buf) - 1);
    CHECK(n > 0 && strcmp(buf, README_TEXT) == 0,
          "plain nested read after interleave mismatch");

    {
        delta_iso_t garbage;
        CHECK(!delta_iso_mount(&garbage, 3),
              "mount of garbage image must fail");
    }
    CHECK(!delta_iso_mount(&plain, 9), "mount of absent drive must fail");
}

int main(void)
{
    memset(img_garbage, 0xA5, sizeof(img_garbage));
    build_plain();
    build_joliet();
    test_plain();
    test_joliet();
    test_interleaved_and_garbage();
    printf("iso9660 host test: %u checks, %u failures\n", checks, failures);
    if (failures) {
        printf("FAIL\n");
        return 1;
    }
    printf("PASS\n");
    return 0;
}
