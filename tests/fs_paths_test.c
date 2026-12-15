/* Integration tests: production fs.c + production FatFs + a disposable FAT image. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/fatfs/ff.h"

extern int test_disk_open(const char *path);
extern void test_disk_close(void);
extern int test_disk_available;

static char output[65536];
static size_t output_len;
static unsigned checks, failures;

/* Replace the VGA console with a bounded captured output buffer. */
void print_string(const char *s, unsigned short fg, unsigned short bg)
{
    size_t n = strlen(s);
    (void)fg; (void)bg;
    if (n >= sizeof(output) - output_len) {
        fprintf(stderr, "VGA output overflow\n");
        exit(2);
    }
    memcpy(output + output_len, s, n + 1);
    output_len += n;
}
void print_dec(unsigned int n, unsigned short fg, unsigned short bg)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%u", n);
    print_string(buf, fg, bg);
}
static void clear_output(void) { output_len = 0; output[0] = 0; }

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

static void fixture_dir(const char *path)
{
    FRESULT r = f_mkdir(path);
    if (r != FR_OK) { fprintf(stderr, "fixture mkdir %s: %d\n", path, r); exit(2); }
}
static void fixture_file(const char *path, const char *content)
{
    FIL f;
    UINT written = 0;
    FRESULT r = f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS);
    if (r == FR_OK) r = f_write(&f, content, (UINT)strlen(content), &written);
    if (r == FR_OK && written == strlen(content)) r = f_close(&f);
    else if (r == FR_OK) r = FR_DISK_ERR;
    if (r != FR_OK) { fprintf(stderr, "fixture file %s: %d\n", path, r); exit(2); }
}
static void expect_entry(const char *path, int kind)
{
    FILINFO info;
    FRESULT r = f_stat(path, &info);
    if (kind == 0) {
        CHECK(r == FR_NO_FILE || r == FR_NO_PATH, "%s should be absent, f_stat=%d", path, r);
    } else {
        CHECK(r == FR_OK && !!(info.fattrib & AM_DIR) == (kind == 2),
              "%s should be a %s, f_stat=%d", path, kind == 2 ? "directory" : "file", r);
    }
}
static void expect_cd(const char *path, int succeeds, const char *cwd)
{
    int result;
    clear_output();
    result = fs_change_dir(path);
    CHECK(!!result == succeeds, "cd(%s) returned %d; output: %s", path ? path : "NULL", result, output);
    CHECK(strcmp(fs_get_cur_dir(), cwd) == 0, "cd(%s): cwd '%s', expected '%s'", path ? path : "NULL", fs_get_cur_dir(), cwd);
    if (!succeeds) CHECK(output_len != 0, "cd(%s) failed without diagnostic", path ? path : "NULL");
}
static void command(const char *cmd, const char *arg, int succeeds, const char *cwd)
{
    char expected[128];
    snprintf(expected, sizeof(expected), "%s", cwd);
    clear_output();
    fs_command(cmd, arg);
    CHECK(strcmp(fs_get_cur_dir(), expected) == 0, "%s %s changed cwd to '%s' (expected '%s')", cmd, arg ? arg : "NULL", fs_get_cur_dir(), expected);
    if (succeeds && strcmp(cmd, "ls") != 0)
        CHECK(output_len == 0, "%s %s unexpectedly printed: %s", cmd, arg ? arg : "NULL", output);
    if (!succeeds) {
        CHECK(output_len != 0, "%s %s failed without diagnostic", cmd, arg ? arg : "NULL");
        if (strcmp(cmd, "ls") == 0)
            CHECK(!strstr(output, "[dir]  ") && !strstr(output, "[file] "),
                  "ls %s listed entries instead of failing: %s", arg ? arg : "NULL", output);
    }
}
static void contains(const char *text)
{
    CHECK(strstr(output, text) != NULL, "listing missing '%s': %s", text, output);
}

int main(int argc, char **argv)
{
    char path127[128], too_long[140], rel_long[140], boundary_file[129], truncated[128];
    FIL f;
    UINT n;
    char data[16] = {0};
    FRESULT r;
    if (argc != 2 || !test_disk_open(argv[1])) {
        fprintf(stderr, "usage: %s TEMPORARY_FAT_IMAGE\n", argv[0]);
        return 2;
    }

    CHECK(strcmp(fs_get_cur_dir(), "/") == 0, "initial cwd should be /");
    test_disk_available = 0;
    expect_cd("/", 0, "/"); /* failure to mount must not poison future attempts */
    test_disk_available = 1;
    expect_cd("/", 1, "/");

    fixture_dir("/ALPHA");
    fixture_dir("/ALPHA/BETA");
    fixture_dir("/ALPHA/BETA/DEEP");
    fixture_dir("/OTHER");
    fixture_file("/ALPHA/FILE.TXT", "keep-this-data");

    expect_cd("///", 1, "/");
    expect_cd("../../..", 1, "/");
    expect_cd("//ALPHA///BETA//", 1, "/ALPHA/BETA");
    expect_cd(".", 1, "/ALPHA/BETA");
    expect_cd("./DEEP/..", 1, "/ALPHA/BETA");
    expect_cd("..", 1, "/ALPHA");
    expect_cd("../OTHER", 1, "/OTHER");
    expect_cd("/ALPHA/BETA/../../ALPHA/./BETA", 1, "/ALPHA/BETA");
    expect_cd("NOPE", 0, "/ALPHA/BETA");
    expect_cd("../FILE.TXT", 0, "/ALPHA/BETA");
    expect_cd("../FILE.TXT/", 0, "/ALPHA/BETA");
    expect_cd("../FILE.TXT/..", 0, "/ALPHA/BETA");
    expect_cd("NOPE/..", 0, "/ALPHA/BETA");
    expect_cd("NOPE/.", 0, "/ALPHA/BETA");
    expect_cd("NOPE/../DEEP", 0, "/ALPHA/BETA");
    expect_cd("../FILE.TXT/DEEP", 0, "/ALPHA/BETA");
    expect_cd("BAD*NAME", 0, "/ALPHA/BETA");
    expect_cd("sdb:/", 0, "/ALPHA/BETA"); /* no second host disk */
    expect_cd("sda:OTHER", 0, "/ALPHA/BETA");
    expect_cd("sdc:/", 0, "/ALPHA/BETA");
    expect_cd("0:/OTHER", 0, "/ALPHA/BETA"); /* numeric locators are gone */
    expect_cd("sda:/OTHER", 1, "/OTHER");
    expect_cd("", 1, "/");
    expect_cd("ALPHA/BETA", 1, "/ALPHA/BETA");
    expect_cd(NULL, 1, "/");
    expect_cd("/ALPHA/BETA", 1, "/ALPHA/BETA");

    command("ls", NULL, 1, "/ALPHA/BETA"); contains("[dir]  DEEP\n");
    command("ls", "", 1, "/ALPHA/BETA"); contains("[dir]  DEEP\n");
    command("ls", "..", 1, "/ALPHA/BETA"); contains("[file] FILE.TXT\n");
    command("ls", "//ALPHA///", 1, "/ALPHA/BETA"); contains("[dir]  BETA\n");
    command("ls", "../FILE.TXT", 0, "/ALPHA/BETA");
    command("ls", "NOPE/..", 0, "/ALPHA/BETA");
    command("mkdir", "", 0, "/ALPHA/BETA");
    command("touch", NULL, 0, "/ALPHA/BETA");
    command("mkdir", "./NEW//", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW", 2);
    command("mkdir", "NEW/CHILD", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW/CHILD", 2);
    command("touch", "NEW/CHILD/../ONE.TXT", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW/ONE.TXT", 1);
    command("touch", "../PARENT.TXT", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/PARENT.TXT", 1);
    command("touch", "/OTHER/ABS.TXT", 1, "/ALPHA/BETA"); expect_entry("/OTHER/ABS.TXT", 1);
    command("touch", "../FILE.TXT", 1, "/ALPHA/BETA");
    r = f_open(&f, "/ALPHA/FILE.TXT", FA_READ);
    n = 0;
    if (r == FR_OK) { r = f_read(&f, data, sizeof(data) - 1, &n); f_close(&f); }
    CHECK(r == FR_OK && n == strlen("keep-this-data") && strcmp(data, "keep-this-data") == 0,
          "touch must not truncate existing file (r=%d, bytes=%u, data='%s')", r, n, data);
    command("mkdir", "NOPE/../EVIL", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/EVIL", 0);
    command("touch", "NOPE/../EVIL", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/EVIL", 0);
    command("touch", "../FILE.TXT/../EVIL", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/EVIL", 0);
    command("rm -rf", "NOPE/../DEEP", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/DEEP", 2);
    command("rm -rf", "../FILE.TXT/../BETA", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA", 2);
    command("touch", "NEW/NOFILE/", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW/NOFILE", 0);
    command("rm", "NEW/ONE.TXT/", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW/ONE.TXT", 1);
    command("rm", "NEW", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW", 2);
    command("rm", "NEW/./ONE.TXT", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW/ONE.TXT", 0);
    command("rm -rf", "./NEW", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/NEW", 0);
    expect_entry("/ALPHA/BETA/DEEP", 2);
    command("rm", "../PARENT.TXT", 1, "/ALPHA/BETA"); expect_entry("/ALPHA/PARENT.TXT", 0);
    command("rm -rf", ".", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/DEEP", 2);
    command("rm -rf", "DEEP/./", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/DEEP", 2);
    command("rm -rf", "DEEP/../", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA/DEEP", 2);
    command("rm", "../", 0, "/ALPHA/BETA"); expect_entry("/ALPHA/BETA", 2);
    command("rm -rf", "/../", 0, "/ALPHA/BETA"); expect_entry("/ALPHA", 2);
    command("rm -rf", "/", 0, "/ALPHA/BETA"); expect_entry("/ALPHA", 2);
    command("touch", "/", 0, "/ALPHA/BETA");
    command("mkdir", "/", 0, "/ALPHA/BETA");
    command("rm", "/", 0, "/ALPHA/BETA");

    /* Three 31-character components and one 30-character component: 127 bytes. */
    path127[0] = 0;
    for (int i = 0; i < 4; ++i) {
        size_t base = strlen(path127);
        size_t component_len = i == 3 ? 30 : 31;
        path127[base++] = '/';
        memset(path127 + base, 'A' + i, component_len);
        path127[base + component_len] = 0;
        fixture_dir(path127);
    }
    CHECK(strlen(path127) == 127, "boundary fixture has length %zu, not 127", strlen(path127));
    expect_cd(path127, 1, path127);
    command("touch", "X", 0, path127); /* resolved path would overflow */
    expect_cd("X", 0, path127);
    expect_cd("..", 1, "/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA/BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB/CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC");
    snprintf(boundary_file, sizeof(boundary_file), "%s/%s", fs_get_cur_dir(), "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
    CHECK(strlen(boundary_file) == 127, "boundary file fixture has length %zu", strlen(boundary_file));
    command("touch", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", 1, fs_get_cur_dir());
    expect_entry(boundary_file, 1);
    command("rm", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", 1, fs_get_cur_dir());
    expect_entry(boundary_file, 0);
    snprintf(boundary_file, sizeof(boundary_file), "%s/%s", fs_get_cur_dir(), "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
    CHECK(strlen(boundary_file) == 128, "overflow file fixture has length %zu", strlen(boundary_file));
    command("touch", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", 0, fs_get_cur_dir());
    boundary_file[127] = 0; /* If truncated, this name would have been created. */
    expect_entry(boundary_file, 0);
    expect_cd("/ALPHA/BETA", 1, "/ALPHA/BETA");
    memset(too_long, 'Z', 128); too_long[128] = 0;
    expect_cd(too_long, 0, "/ALPHA/BETA");
    command("touch", too_long, 0, "/ALPHA/BETA");
    memset(rel_long, 'Z', 116); rel_long[116] = 0; /* input fits; resolved absolute path does not */
    command("touch", rel_long, 0, "/ALPHA/BETA");
    snprintf(truncated, sizeof(truncated), "/ALPHA/BETA/%.115s", rel_long);
    CHECK(strlen(truncated) == 127, "truncation fixture has length %zu", strlen(truncated));
    expect_entry(truncated, 0);
    expect_cd(rel_long, 0, "/ALPHA/BETA");

    test_disk_close();
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
