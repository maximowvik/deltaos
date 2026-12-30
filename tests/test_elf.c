/* tests/test_elf.c — host-тесты валидации ELF64 (ELF-002, make test-elf). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/elf_validate.h"

#define BUFLEN 0x4000u
#define PHOFF  64u
#define PROG_BASE 0x400000ULL
#define LOAD_LIMIT 0x1F00000ULL

static uint8_t g_buf[BUFLEN];
static int g_failures;

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static void set_phdr(unsigned idx, uint32_t type, uint32_t flags,
                     uint64_t offset, uint64_t vaddr, uint64_t filesz,
                     uint64_t memsz, uint64_t align)
{
    uint8_t *p = g_buf + PHOFF + idx * 56u;

    put32(p + 0, type);
    put32(p + 4, flags);
    put64(p + 8, offset);
    put64(p + 16, vaddr);
    put64(p + 24, 0);
    put64(p + 32, filesz);
    put64(p + 40, memsz);
    put64(p + 48, align);
}

static void valid_fixture(void)
{
    memset(g_buf, 0, sizeof(g_buf));
    g_buf[0] = 0x7F;
    g_buf[1] = 'E';
    g_buf[2] = 'L';
    g_buf[3] = 'F';
    g_buf[4] = 2; /* ELFCLASS64 */
    g_buf[5] = 1; /* ELFDATA2LSB */
    g_buf[6] = 1; /* EV_CURRENT */
    put16(g_buf + 16, 2);  /* ET_EXEC */
    put16(g_buf + 18, 62); /* EM_X86_64 */
    put32(g_buf + 20, 1);
    put64(g_buf + 24, PROG_BASE); /* entry */
    put64(g_buf + 32, PHOFF);
    put16(g_buf + 52, 64);
    put16(g_buf + 54, 56);
    put16(g_buf + 56, 2);
    /* RX text: [0x400000, 0x400100). */
    set_phdr(0, 1, 1u | 4u, 0x1000, PROG_BASE, 0x100, 0x100, 0x1000);
    /* RW data + BSS: [0x401000, 0x401200), BSS = 0x100. */
    set_phdr(1, 1, 2u | 4u, 0x2000, 0x401000, 0x100, 0x200, 0x1000);
}

static const char *validate_with(uint64_t base, uint64_t limit,
                                 elf_validated_image_t *img)
{
    return elf_validate_image(g_buf, sizeof(g_buf), base, limit, img);
}

static const char *validate(void)
{
    elf_validated_image_t img;
    return validate_with(PROG_BASE, LOAD_LIMIT, &img);
}

static void expect_ok(const char *what)
{
    const char *err = validate();
    if (err) {
        fprintf(stderr, "FAIL: %s: unexpected error: %s\n", what, err);
        g_failures++;
    }
}

static void expect_error(const char *what)
{
    const char *err = validate();
    if (!err) {
        fprintf(stderr, "FAIL: expected error: %s\n", what);
        g_failures++;
    }
}

static void test_valid(void)
{
    elf_validated_image_t img;
    const char *err;

    valid_fixture();
    err = validate_with(PROG_BASE, LOAD_LIMIT, &img);
    if (err || img.segment_count != 2u || img.entry != PROG_BASE ||
        img.segments[0].vaddr != PROG_BASE ||
        img.segments[0].filesz != 0x100u ||
        img.segments[0].flags != 5u ||
        img.segments[1].vaddr != 0x401000u ||
        img.segments[1].memsz != 0x200u ||
        img.segments[1].filesz != 0x100u) {
        fprintf(stderr, "FAIL: valid ELF parsed incorrectly: %s\n",
                err ? err : "(bad struct)");
        g_failures++;
    }

    /* p_align == 0 и 1 допустимы (без проверки конгруэнтности). */
    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x100, 0x100, 0);
    set_phdr(1, 1, 6u, 0x2000, 0x401000, 0x100, 0x200, 1);
    expect_ok("p_align 0/1");

    /* Соседние страницы с разными правами не пересекаются. */
    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x1000, 0x1000, 0x1000);
    set_phdr(1, 1, 6u, 0x2000, 0x401000, 0x1000, 0x1000, 0x1000);
    expect_ok("adjacent pages");

    /* Вход не обязан быть первым байтом сегмента. */
    valid_fixture();
    put64(g_buf + 24, PROG_BASE + 0x80u);
    expect_ok("entry inside text");

    /* Два сегмента с одинаковыми правами в одной странице допустимы,
     * если их байтовые диапазоны не пересекаются. */
    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x100, 0x100, 0);
    set_phdr(1, 1, 5u, 0x1100, PROG_BASE + 0x100u, 0x100, 0x100, 0);
    expect_ok("shared page same permissions");
}

static void test_header_errors(void)
{
    const char *fields[] = {
        "short header", "bad magic", "bad class", "bad data",
        "bad ident version", "bad e_type", "bad e_machine",
        "bad e_version", "bad e_ehsize", "bad e_phentsize",
        "zero phnum", "too many phnum", "phoff inside header",
        "ph table past end", "empty phdr range"
    };
    (void)fields;

    valid_fixture();
    g_buf[0] = 'X';
    expect_error("bad magic");
    valid_fixture();
    g_buf[4] = 1;
    expect_error("bad class");
    valid_fixture();
    g_buf[5] = 2;
    expect_error("bad data");
    valid_fixture();
    g_buf[6] = 2;
    expect_error("bad ident version");
    valid_fixture();
    put16(g_buf + 16, 3);
    expect_error("bad e_type");
    valid_fixture();
    put16(g_buf + 18, 3);
    expect_error("bad e_machine");
    valid_fixture();
    put32(g_buf + 20, 2);
    expect_error("bad e_version");
    valid_fixture();
    put16(g_buf + 52, 63);
    expect_error("bad e_ehsize");
    valid_fixture();
    put16(g_buf + 54, 55);
    expect_error("bad e_phentsize");
    valid_fixture();
    put16(g_buf + 56, 0);
    expect_error("zero phnum");
    valid_fixture();
    put16(g_buf + 56, 33);
    expect_error("too many phnum");
    valid_fixture();
    put64(g_buf + 32, 32);
    expect_error("phoff inside header");
    valid_fixture();
    put64(g_buf + 32, BUFLEN - 8u);
    expect_error("ph table past end");
    valid_fixture();
    put16(g_buf + 56, 1);
    put64(g_buf + 32, BUFLEN);
    expect_error("phoff at end");

    /* Слишком короткий файл и NULL-аргументы. */
    valid_fixture();
    {
        elf_validated_image_t img;
        if (elf_validate_image(g_buf, 63, PROG_BASE, LOAD_LIMIT, &img) == NULL) {
            fprintf(stderr, "FAIL: short file accepted\n");
            g_failures++;
        }
        if (elf_validate_image(NULL, 64, PROG_BASE, LOAD_LIMIT, &img) == NULL) {
            fprintf(stderr, "FAIL: NULL buffer accepted\n");
            g_failures++;
        }
        if (elf_validate_image(g_buf, BUFLEN, PROG_BASE, LOAD_LIMIT, NULL) == NULL) {
            fprintf(stderr, "FAIL: NULL output accepted\n");
            g_failures++;
        }
        if (validate_with(PROG_BASE, PROG_BASE, &img) == NULL) {
            fprintf(stderr, "FAIL: empty load area accepted\n");
            g_failures++;
        }
    }
}

static void test_segment_errors(void)
{
    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x200, 0x100, 0x1000);
    expect_error("filesz > memsz");

    valid_fixture();
    set_phdr(0, 1, 5u, BUFLEN + 1u, PROG_BASE, 0x100, 0x100, 0);
    expect_error("offset past file");

    valid_fixture();
    set_phdr(0, 1, 5u, BUFLEN - 0x100u, PROG_BASE, 0x200, 0x200, 0);
    expect_error("filesz past end of file");

    valid_fixture();
    set_phdr(0, 1, 5u, 0, PROG_BASE - 0x1000u, 0x100, 0x100, 0);
    expect_error("vaddr below program base");

    valid_fixture();
    set_phdr(0, 1, 5u, 0, LOAD_LIMIT, 0x100, 0x100, 0);
    expect_error("vaddr at load limit");

    valid_fixture();
    set_phdr(0, 1, 5u, 0, LOAD_LIMIT - 0x10000u, 0x100, 0x20000u, 0);
    expect_error("segment crosses load limit");

    valid_fixture();
    set_phdr(0, 1, 5u, 0, PROG_BASE, 0x100, UINT64_MAX, 0);
    expect_error("64-bit memsz overflow");

    valid_fixture();
    set_phdr(0, 1, 5u, 0x1001, PROG_BASE, 0x100, 0x100, 0x1000);
    expect_error("p_offset/vaddr alignment mismatch");

    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x100, 0x100, 3);
    expect_error("p_align not power of two");

    valid_fixture();
    set_phdr(0, 1, 7u, 0x1000, PROG_BASE, 0x100, 0x100, 0x1000);
    expect_error("W^X segment");

    valid_fixture();
    set_phdr(1, 1, 6u, 0x2000, PROG_BASE + 0x80u, 0x80, 0x80, 0);
    expect_error("overlapping byte ranges");

    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x100, 0x100, 0);
    set_phdr(1, 1, 2u, 0x1100, PROG_BASE + 0x100u, 0x100, 0x100, 0);
    expect_error("overlapping page with different permissions");

    /* Только не-PT_LOAD и только пустые PT_LOAD. */
    valid_fixture();
    set_phdr(0, 4, 4u, 0, 0, 0, 0, 0);
    set_phdr(1, 4, 4u, 0, 0, 0, 0, 0);
    expect_error("no PT_LOAD segments");

    valid_fixture();
    set_phdr(0, 1, 5u, 0, 0, 0, 0, 0);
    set_phdr(1, 1, 6u, 0, 0, 0, 0, 0);
    expect_error("empty PT_LOAD segments");

    /* 64->32-преобразование размера: при огромном окне memsz > UINT32_MAX. */
    valid_fixture();
    put16(g_buf + 56, 1);
    set_phdr(0, 1, 5u, 0, 0x1000, 0, 0x100000000ULL, 0);
    {
        elf_validated_image_t img;
        const char *err = validate_with(0, UINT64_MAX, &img);
        if (!err || strstr(err, "32-bit") == NULL) {
            fprintf(stderr, "FAIL: 64-bit size conversion not rejected: %s\n",
                    err ? err : "(accepted)");
            g_failures++;
        }
    }

    /* Проверка переполнения округления последней страницы. */
    valid_fixture();
    put16(g_buf + 56, 1);
    set_phdr(0, 1, 5u, 0, UINT64_MAX - 0xF00ULL, 0, 0x100, 0);
    {
        elf_validated_image_t img;
        const char *err = validate_with(0, UINT64_MAX, &img);
        if (!err) {
            fprintf(stderr, "FAIL: page range overflow accepted\n");
            g_failures++;
        }
    }
}

static void test_entry_errors(void)
{
    valid_fixture();
    put64(g_buf + 24, 0x401000u);
    expect_error("entry in non-executable data");

    valid_fixture();
    put64(g_buf + 24, PROG_BASE + 0x100u);
    expect_error("entry at end of text filesz");

    valid_fixture();
    put64(g_buf + 24, PROG_BASE - 1u);
    expect_error("entry below program base");

    valid_fixture();
    set_phdr(0, 1, 5u, 0x1000, PROG_BASE, 0x100, 0x200, 0x1000);
    put64(g_buf + 24, PROG_BASE + 0x180u);
    expect_error("entry in BSS tail");
}

int main(void)
{
    test_valid();
    test_header_errors();
    test_segment_errors();
    test_entry_errors();
    if (g_failures) {
        fprintf(stderr, "ELF validation tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("PASS: ELF validation (headers, segments, alignment, overlaps, entry)\n");
    return 0;
}
