/* Host test for kernel/driverpkg_parse.c (driver_manifest.json external drivers). */
#include <stdio.h>
#include <string.h>

#include "driverpkg_parse.h"

static int checks;
static int fails;

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

static int parse_ok(const char *json, driverpkg_manifest_t *out)
{
    return driverpkg_parse_manifest(json, (unsigned)strlen(json), out) == 0;
}

int main(void)
{
    driverpkg_manifest_t m;

    check(parse_ok("{\"format\":1,\"name\":\"okdrv\",\"version\":\"1.0.0\"}", &m),
          "minimal manifest accepted");
    check(strcmp(m.name, "okdrv") == 0 && strcmp(m.binary, "okdrv.drv") == 0 &&
          strcmp(m.version, "1.0.0") == 0 && m.driver_type == LCOMPAT_DRV_GENERIC &&
          m.max_restarts == 0 && !m.has_conf && m.dep_count == 0 &&
          m.ring == 2u && m.description[0] == '\0',
          "minimal defaults");

    check(parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                   "\"ring\":1}", &m) && m.ring == 1u,
          "explicit ring=1 accepted");
    check(parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                   "\"ring\":2}", &m) && m.ring == 2u,
          "explicit ring=2 accepted");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"ring\":0}", &m),
          "ring=0 rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"ring\":3}", &m),
          "ring=3 rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"ring\":1,\"ring\":2}", &m),
          "duplicate ring rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"ring\":\"1\"}", &m),
          "string ring rejected");

    check(parse_ok("{\"format\":1,\"name\":\"net_drv\",\"version\":\"2.5\","
                   "\"binary\":\"net.drv\",\"conf\":\"net.conf\","
                   "\"type\":\"net\",\"max_restarts\":3,"
                   "\"description\":\"test driver\"}", &m),
          "full manifest accepted");
    check(strcmp(m.binary, "net.drv") == 0 && strcmp(m.conf, "net.conf") == 0 &&
          m.has_conf && m.driver_type == LCOMPAT_DRV_NET &&
          m.max_restarts == 3,
          "full manifest fields");

    check(parse_ok("{\"format\":1,\"name\":\"amd-gpu\",\"version\":\"1.0.0\","
                   "\"type\":\"drm_kms\",\"max_restarts\":2,"
                   "\"deps\":[\"drm-kms\"],"
                   "\"description\":\"AMD/ATI GPU display driver (firmware framebuffer, software 2D/cursor/vblank)\"}",
                   &m) &&
          strcmp(m.description,
                 "AMD/ATI GPU display driver (firmware framebuffer, software 2D/cursor/vblank)") == 0 &&
          m.dep_count == 1 && strcmp(m.deps[0], "drm-kms") == 0,
          "long description and deps accepted");
    check(parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                   "\"description\":\"\"}", &m) &&
          m.description[0] == '\0',
          "empty description accepted");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"description\":\"x\",\"description\":\"y\"}", &m),
          "duplicate description rejected");
    {
        char json[512];
        char desc[300];
        memset(desc, 'x', sizeof(desc) - 1);
        desc[sizeof(desc) - 1] = '\0';
        snprintf(json, sizeof(json),
                 "{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                 "\"description\":\"%s\"}", desc);
        check(!parse_ok(json, &m), "overlong description rejected");
    }

    check(parse_ok("{\"format\":1,\"name\":\"net_drv\",\"version\":\"1.0\","
                   "\"deps\":[\"base\",\"bus\"]}", &m) &&
          m.dep_count == 2 && strcmp(m.deps[0], "base") == 0 &&
          strcmp(m.deps[1], "bus") == 0,
          "deps array parsed in order");
    check(parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                   "\"deps\":[]}", &m) && m.dep_count == 0,
          "empty deps array accepted");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[\"b\",\"b\"]}", &m),
          "duplicate dependency rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[\"b\",\"c\",\"d\",\"e\",\"f\"]}", &m),
          "too many dependencies rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[\"../bad\"]}", &m),
          "bad dependency name rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[\"a\"]}", &m),
          "self dependency rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":\"b\"}", &m),
          "deps must be array");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[1]}", &m),
          "non-string dependency rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[\"b\",]}", &m),
          "trailing comma in deps rejected");
    check(parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                   "\"deps\":[\"b\"]}", &m),
          "valid deps sanity");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\","
                    "\"deps\":[\"b\"],\"deps\":[\"c\"]}", &m),
          "duplicate deps key rejected");
    check(parse_ok("{\"format\":1,\"name\":\"a_b\",\"version\":\"1.2\","
                   "\"type\":\"audio\"}", &m) && m.driver_type == LCOMPAT_DRV_ALSA,
          "audio alias maps to ALSA");
    check(parse_ok("{\"format\":1,\"name\":\"a_b\",\"version\":\"1.2\","
                   "\"type\":\"gpu\"}", &m) && m.driver_type == LCOMPAT_DRV_DRM_KMS,
          "gpu alias maps to DRM/KMS");

    check(!parse_ok("", &m), "empty rejected");
    check(!parse_ok("[]", &m), "array rejected");
    check(!parse_ok("{\"name\":\"a\",\"version\":\"1.0\"}", &m),
          "missing format rejected");
    check(!parse_ok("{\"format\":2,\"name\":\"a\",\"version\":\"1.0\"}", &m),
          "wrong format rejected");
    check(!parse_ok("{\"format\":1,\"version\":\"1.0\"}", &m),
          "missing name rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"../bad\",\"version\":\"1.0\"}", &m),
          "name traversal rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"\",\"version\":\"1.0\"}", &m),
          "empty name rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"this_name_is_too_long\",\"version\":\"1.0\"}", &m),
          "too long name rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1\"}", &m),
          "version needs minor");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.2.3.4\"}", &m),
          "version with four parts rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.x\"}", &m),
          "non-numeric version rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"binary\":\"a.bin\"}", &m),
          "non-drv binary rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"binary\":\"../a.drv\"}", &m),
          "binary traversal rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"conf\":\"a.json\"}", &m),
          "non-conf conf rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"type\":\"usb\"}", &m),
          "unknown type rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"max_restarts\":9}", &m),
          "too many restarts rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",}", &m),
          "trailing comma rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\"} x", &m),
          "trailing garbage rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\"", &m),
          "missing closing brace rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"name\":\"b\"}", &m),
          "duplicate key rejected");
    check(!parse_ok("{\"format\":1,\"name\":\"a\",\"version\":\"1.0\",\"unknown\":1}", &m),
          "unknown key rejected");

    if (fails) {
        printf("DRIVERPKG PARSE TEST: FAIL (%d/%d)\n", fails, checks);
        return 1;
    }
    printf("PASS: %d checks (driverpkg manifest parser)\n", checks);
    return 0;
}
