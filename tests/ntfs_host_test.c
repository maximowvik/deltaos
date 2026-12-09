/* Host test for the vendored GRUB NTFS driver (drivers/filesystem/ntfs/)
 * through the deltaos wrapper API (drivers/filesystem/ntfs/ntfs_delta.h)
 * over a plain image file:
 * mount, label, root listing, stat and file reads (resident and
 * non-resident $DATA) must match the bytes seeded with ntfscp. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "drivers/filesystem/ntfs/ntfs_delta.h"
#include "drivers/filesystem/part.h"

extern int test_disk_open(const char *path);
extern void test_disk_close(void);

static unsigned checks, failures;
#define CHECK(cond, ...) do { \
    ++checks; \
    if (!(cond)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

static char listed[64][256];
static int listed_dir[64];
static unsigned listed_count;
static int list_cb(const char *name, int is_dir, void *ctx)
{
    (void)ctx;
    if (listed_count < 64) {
        snprintf(listed[listed_count], sizeof(listed[0]), "%s", name);
        listed_dir[listed_count] = is_dir;
        ++listed_count;
    }
    return 0;
}

static int saw(const char *name)
{
    unsigned i;
    for (i = 0; i < listed_count; ++i)
        if (strcmp(listed[i], name) == 0) return 1;
    return 0;
}

int main(int argc, char **argv)
{
    delta_ntfs_t vol;
    delta_ntfs_file_t *file = NULL;
    char label[64];
    char buf[8192];
    int is_dir = -1;
    uint64_t size = 0;
    int n, total;
    unsigned char big_head[64], big_tail[64];
    uint64_t big_size = 0;

    if (argc != 2 || !test_disk_open(argv[1])) {
        fprintf(stderr, "usage: %s NTFS_IMAGE\n", argv[0]);
        return 2;
    }

    /* Partition probe must see NTFS at sector 0 (superfloppy image). */
    CHECK(part_probe_fs(0, 0) == FSK_NTFS, "probe: kind=%d", part_probe_fs(0, 0));

    memset(&vol, 0, sizeof(vol));
    CHECK(delta_ntfs_mount(&vol, 0, 0), "mount failed");

    CHECK(delta_ntfs_label(&vol, label, sizeof(label)) && strcmp(label, "DELTAOS-NTFS") == 0,
          "label: '%s'", label);

    listed_count = 0;
    CHECK(delta_ntfs_list(&vol, "/", list_cb, NULL), "list / failed");
    CHECK(saw("hello.txt"), "root listing missing hello.txt (%u entries)", listed_count);
    CHECK(saw("big.bin"), "root listing missing big.bin");
    /* System files ($MFT, $Volume, ...) are present at driver level;
     * the fs layer filters '$'-prefixed names out of `ls` output. */

    CHECK(delta_ntfs_stat(&vol, "/", &is_dir, &size) && is_dir, "stat / is_dir=%d", is_dir);
    is_dir = -1; size = 0;
    CHECK(delta_ntfs_stat(&vol, "/hello.txt", &is_dir, &size), "stat hello.txt failed");
    CHECK(!is_dir && size == 29, "hello.txt is_dir=%d size=%llu", is_dir, (unsigned long long)size);
    /* GRUB matches Win32-namespace names case-insensitively and POSIX
     * names exactly; files seeded by ntfscp carry a POSIX name, so only
     * the exact spelling is asserted here. */
    CHECK(!delta_ntfs_stat(&vol, "/NOPE.TXT", NULL, NULL), "stat of missing file succeeded");

    CHECK(delta_ntfs_open_file(&vol, "/hello.txt", &file), "open hello.txt failed");
    memset(buf, 0, sizeof(buf));
    n = delta_ntfs_read_file(file, buf, sizeof(buf) - 1);
    CHECK(n == 29 && strcmp(buf, "hello ntfs world\nsecond line\n") == 0,
          "hello.txt content: n=%d '%s'", n, buf);
    CHECK(delta_ntfs_read_file(file, buf, 16) == 0, "read past EOF must return 0");
    delta_ntfs_close_file(file);
    file = NULL;

    /* Non-resident $DATA: 100000 bytes seeded from /dev/urandom is not
     * reproducible here, so this test checks size and that head != tail
     * slicing stays in bounds; byte equality is covered in QEMU where the
     * fixture is generated deterministically. */
    CHECK(delta_ntfs_stat(&vol, "/big.bin", &is_dir, &size), "stat big.bin failed");
    big_size = size;
    CHECK(size == 100000, "big.bin size=%llu", (unsigned long long)size);
    CHECK(delta_ntfs_open_file(&vol, "/big.bin", &file), "open big.bin failed");
    n = delta_ntfs_read_file(file, big_head, sizeof(big_head));
    CHECK(n == (int)sizeof(big_head), "big.bin head read n=%d", n);
    total = n;
    /* Skip to the last 64 bytes by reading through. */
    while ((n = delta_ntfs_read_file(file, buf, sizeof(buf))) > 0) {
        if (total + n >= (int)big_size - 64) {
            int tail_from = (int)big_size - 64 - total;
            if (tail_from < 0) tail_from = 0;
            if (n - tail_from >= 64)
                memcpy(big_tail, buf + (n - 64), 64);
        }
        total += n;
        if (total >= (int)big_size) break;
    }
    CHECK(total == (int)big_size, "big.bin total read %d of %llu", total, (unsigned long long)big_size);
    CHECK(memcmp(big_head, big_tail, 64) != 0, "big.bin head equals tail (slicing bug?)");
    delta_ntfs_close_file(file);

    delta_ntfs_unmount(&vol);
    /* A second mount after unmount must work (allocator reuse). */
    CHECK(delta_ntfs_mount(&vol, 0, 0), "remount failed");
    is_dir = -1;
    CHECK(delta_ntfs_stat(&vol, "/hello.txt", &is_dir, NULL) && !is_dir, "remount stat failed");
    delta_ntfs_unmount(&vol);

    test_disk_close();
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
