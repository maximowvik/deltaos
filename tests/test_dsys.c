/* Host test for programs/common/dsys.c: *.dsys manifest parser. */
#include <stdio.h>
#include <string.h>

#include "dsys.h"

#ifndef DSYS_TEST_FILE
#define DSYS_TEST_FILE "drivers/system/services/compositor/compositor.dsys"
#endif

static int checks, failures;

#define CHECK(cond, what) do { \
    ++checks; \
    if (!(cond)) { \
        ++failures; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what)); \
    } \
} while (0)

static int parse_ok(const char *json, dsys_manifest_t *out)
{
    return dsys_parse(json, (unsigned)strlen(json), out) == 0;
}

static void test_parse(void)
{
    dsys_manifest_t m;
    FILE *f;
    char buf[2048];
    size_t n;

    CHECK(parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                   "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "minimal manifest accepted");
    CHECK(strcmp(m.name, "x") == 0 && strcmp(m.version, "1.0") == 0 &&
          strcmp(m.binary, "x.drv") == 0 && strcmp(m.elf, "x.elf") == 0 &&
          strcmp(m.type, "generic") == 0 && m.max_restarts == 0 &&
          m.ring == 2u && m.dep_count == 0, "minimal defaults");
    CHECK(parse_ok("{\"format\":1,\"abi\":1,\"name\":\"comp\",\"version\":\"1.2.3\","
                   "\"binary\":\"comp.drv\",\"elf\":\"comp.elf\","
                   "\"type\":\"compositor\",\"max_restarts\":1,\"ring\":1,"
                   "\"deps\":[\"drm-kms\"],\"description\":\"test\"}", &m),
          "full manifest accepted");
    CHECK(strcmp(m.type, "compositor") == 0 && m.max_restarts == 1 &&
          m.ring == 1u && m.dep_count == 1 &&
          strcmp(m.deps[0], "drm-kms") == 0, "full fields");

    CHECK(!parse_ok("", &m), "empty rejected");
    CHECK(!parse_ok("[]", &m), "array rejected");
    CHECK(!parse_ok("{\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "missing format rejected");
    CHECK(!parse_ok("{\"format\":2,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "wrong format rejected");
    CHECK(!parse_ok("{\"format\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "missing abi rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":2,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "wrong abi rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\"}", &m), "missing elf rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"elf\":\"x.elf\"}", &m), "missing binary rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"../x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "bad name rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"}", &m),
          "bad version rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.elf\",\"elf\":\"x.elf\"}", &m),
          "binary must be .drv");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.drv\"}", &m),
          "elf must be .elf");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\",\"bogus\":1}", &m),
          "unknown key rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\"} x", &m),
          "trailing garbage rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\",\"ring\":3}", &m),
          "ring 3 rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\",\"max_restarts\":4}",
                    &m), "too many restarts rejected");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\",\"deps\":\"bad\"}",
                    &m), "deps must be array");
    CHECK(!parse_ok("{\"format\":1,\"abi\":1,\"name\":\"x\",\"version\":\"1.0\","
                    "\"binary\":\"x.drv\",\"elf\":\"x.elf\",\"deps\":[\"a\"]}"
                    " ,", &m), "trailing comma rejected");

    /* Repository compositor manifest. */
    f = fopen(DSYS_TEST_FILE, "rb");
    CHECK(f != 0, "compositor.dsys file opens");
    if (f) {
        n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = '\0';
        CHECK(parse_ok(buf, &m), "compositor.dsys parses");
        CHECK(m.format == 1 && m.abi == 1 &&
              strcmp(m.name, "compositor") == 0 &&
              strcmp(m.version, "1.0.0") == 0 &&
              strcmp(m.binary, "compositor.drv") == 0 &&
              strcmp(m.elf, "compositor.elf") == 0 &&
              strcmp(m.type, "input") == 0, "compositor.dsys identity fields");
        CHECK(m.ring == 2u && m.max_restarts == 0 && m.dep_count == 1 &&
              strcmp(m.deps[0], "drm-kms") == 0, "compositor.dsys manifest fields");
    }
}

int main(void)
{
    test_parse();
    if (failures) {
        printf("FAIL: dsys host test: %d failures (%d checks)\n", failures,
               checks);
        return 1;
    }
    printf("PASS: dsys manifest parser (%d checks)\n", checks);
    return 0;
}
