/* tests/test_meteorit_ipc_fuzz.c — GFX-012: fuzz/unit-тесты разбора
 * сообщений IPC compositor. Проверяют, что некорректные/случайные байты
 * отклоняются без выхода за границы, v4-заголовок с version/length
 * проверяется строго, а лимитер частоты ограничивает всплеск запросов. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "system/meteoritd/meteoritd_ipc.h"
#include "system/meteoritd/meteoritd_policy.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static uint32_t fuzz_next(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static int test_v4_roundtrip_and_reject(void)
{
    static const uint16_t ops[] = {
        MD_OP_HELLO, MD_OP_CREATE_SURFACE, MD_OP_ATTACH, MD_OP_DAMAGE,
        MD_OP_COMMIT, MD_OP_FRAME_DONE, MD_OP_HELLO
    };
    uint8_t buf[MD_IPC_MAX_MESSAGE];
    uint8_t bad[MD_IPC_MAX_MESSAGE + 8u];
    unsigned oi;
    for (oi = 0u; oi < sizeof(ops) / sizeof(ops[0]); oi++) {
        md_ipc_msg_t m, out;
        unsigned len, k;
        memset(&m, 0, sizeof(m));
        m.magic = MD_IPC_MAGIC;
        m.kind = MD_IPC_KIND_REQ;
        m.op = ops[oi];
        m.pid = 42;
        m.seq = 7u + oi;
        m.generation = 0x12345678u;
        m.flags = MD_FLAG_NO_REPLY;
        m.damage_count = (ops[oi] == MD_OP_DAMAGE || ops[oi] == MD_OP_COMMIT)
                             ? MD_IPC_MAX_DAMAGE : 0u;
        for (k = 0u; k < 6u; k++)
            m.v[k] = 10u + k;
        for (k = 0u; k < m.damage_count; k++) {
            m.damage[k][0] = (int32_t)k;
            m.damage[k][1] = (int32_t)(k + 1u);
            m.damage[k][2] = 8u;
            m.damage[k][3] = 9u;
        }
        len = md_ipc_encode_v4(&m, buf, sizeof(buf));
        CHECK(len == MD_IPC_V4_WIRE_SIZE +
                     m.damage_count * MD_IPC_DAMAGE_WIRE,
              "v4 encode length");
        CHECK(md_ipc_decode_any(buf, len, &out) == 0 &&
              out.wire_version == MD_IPC_V4_VERSION &&
              out.op == m.op && out.kind == m.kind && out.pid == m.pid &&
              out.seq == m.seq && out.flags == m.flags &&
              out.damage_count == m.damage_count &&
              out.v[5] == m.v[5],
              "v4 roundtrip");
        if (m.damage_count) {
            CHECK(out.damage[0][0] == 0 && out.damage[0][1] == 1 &&
                  out.damage[0][2] == 8u && out.damage[0][3] == 9u,
                  "v4 damage roundtrip");
        }
    }

    memset(&((md_ipc_msg_t){0}), 0, 0);
    {
        md_ipc_msg_t m, out;
        unsigned len;
        memset(&m, 0, sizeof(m));
        m.magic = MD_IPC_MAGIC;
        m.kind = MD_IPC_KIND_REQ;
        m.op = MD_OP_COMMIT;
        m.pid = 1;
        m.seq = 1u;
        len = md_ipc_encode_v4(&m, buf, sizeof(buf));
        CHECK(len == MD_IPC_V4_WIRE_SIZE, "v4 empty damage length");
        memcpy(bad, buf, len);
        bad[0] ^= 0xFFu;
        CHECK(md_ipc_decode_any(bad, len, &out) != 0, "bad v4 magic rejected");
        memcpy(bad, buf, len);
        bad[4] = 3u;
        CHECK(md_ipc_decode_any(bad, len, &out) != 0, "bad v4 version rejected");
        memcpy(bad, buf, len);
        bad[8] = 99u;
        CHECK(md_ipc_decode_any(bad, len, &out) != 0, "unknown v4 op rejected");
        memcpy(bad, buf, len);
        bad[16] = (uint8_t)(len + 1u);
        CHECK(md_ipc_decode_any(bad, len, &out) != 0, "bad v4 length rejected");
        memcpy(bad, buf, len);
        bad[36] = (uint8_t)(MD_IPC_MAX_DAMAGE + 1u);
        CHECK(md_ipc_decode_any(bad, len, &out) != 0,
              "too many v4 damage rects rejected");
        CHECK(md_ipc_decode_any(buf, len - 1u, &out) != 0,
              "truncated v4 message rejected");
        memcpy(bad, buf, len);
        bad[len] = 0xAAu;
        CHECK(md_ipc_decode_any(bad, len + 1u, &out) != 0,
              "v4 trailing bytes rejected");
        /* legacy-провод остаётся совместимым */
        memset(&m, 0, sizeof(m));
        m.magic = MD_IPC_MAGIC;
        m.kind = MD_IPC_KIND_REQ;
        m.op = MD_OP_COMMIT;
        m.damage_count = 1u;
        m.damage[0][0] = -2; m.damage[0][1] = 3;
        m.damage[0][2] = 10u; m.damage[0][3] = 11u;
        len = md_ipc_encode(&m, buf, sizeof(buf));
        CHECK(len == MD_IPC_WIRE_SIZE + MD_IPC_DAMAGE_WIRE,
              "legacy encode length");
        CHECK(md_ipc_decode_any(buf, len, &out) == 0 &&
              out.wire_version == MD_IPC_VERSION &&
              out.damage[0][0] == -2 && out.damage[0][2] == 10u,
              "legacy decode still compatible");
    }
    return 0;
}

static int test_random_and_mutation_fuzz(void)
{
    uint32_t seed = 0xC0FFEE12u;
    unsigned i;
    uint8_t buf[MD_IPC_MAX_MESSAGE + 16u];
    for (i = 0u; i < 20000u; i++) {
        md_ipc_msg_t m, out;
        unsigned len = fuzz_next(&seed) % (sizeof(buf) + 1u);
        unsigned k;
        int st;
        for (k = 0u; k < len; k++)
            buf[k] = (uint8_t)(fuzz_next(&seed) & 0xFFu);
        memset(&out, 0, sizeof(out));
        if (md_ipc_decode_any(buf, len, &out) == 0) {
            st = md_policy_validate_request(&out);
            CHECK(st == MD_OK || st == MD_ERR_INVALID ||
                  st == MD_ERR_UNSUPPORTED || st == MD_ERR_DENIED ||
                  st == MD_ERR_BUSY,
                  "random decode gives bounded policy status");
        }
        (void)m;
    }
    /* Мутации корректного v4-сообщения. */
    {
        md_ipc_msg_t m, out;
        uint8_t base[MD_IPC_MAX_MESSAGE];
        unsigned base_len;
        memset(&m, 0, sizeof(m));
        m.magic = MD_IPC_MAGIC;
        m.kind = MD_IPC_KIND_REQ;
        m.op = MD_OP_DAMAGE;
        m.pid = 9;
        m.seq = 1u;
        m.generation = 0x55u;
        m.damage_count = 2u;
        m.damage[0][0] = 1; m.damage[0][1] = 2;
        m.damage[0][2] = 3u; m.damage[0][3] = 4u;
        m.damage[1][0] = 5; m.damage[1][1] = 6;
        m.damage[1][2] = 7u; m.damage[1][3] = 8u;
        base_len = md_ipc_encode_v4(&m, base, sizeof(base));
        for (i = 0u; i < 4096u; i++) {
            unsigned flen = base_len;
            memcpy(buf, base, base_len);
            if ((fuzz_next(&seed) & 3u) == 0u)
                flen = fuzz_next(&seed) % (base_len + 1u);
            else {
                unsigned pos = fuzz_next(&seed) % base_len;
                buf[pos] ^= (uint8_t)(1u + (fuzz_next(&seed) % 255u));
            }
            memset(&out, 0, sizeof(out));
            if (md_ipc_decode_any(buf, flen, &out) == 0) {
                int st = md_policy_validate_request(&out);
                CHECK(st == MD_OK || st == MD_ERR_INVALID ||
                      st == MD_ERR_UNSUPPORTED || st == MD_ERR_DENIED ||
                      st == MD_ERR_BUSY,
                      "mutated decode gives bounded policy status");
            }
        }
    }
    return 0;
}

static int test_rate_limit(void)
{
    md_ipc_rate_t r;
    unsigned i;
    md_ipc_rate_reset(&r);
    for (i = 0u; i < MD_IPC_RATE_BURST; i++)
        CHECK(md_ipc_rate_allow(&r, 1000u, 1u) == 1, "burst allow");
    CHECK(md_ipc_rate_allow(&r, 1000u, 1u) == 0, "burst reject");
    CHECK(r.dropped == 1u, "dropped counter");
    CHECK(md_ipc_rate_allow(&r, 2001u, 1u) == 1, "window reset allow");
    return 0;
}

int main(void)
{
    if (test_v4_roundtrip_and_reject() != 0)
        return 1;
    if (test_random_and_mutation_fuzz() != 0)
        return 1;
    if (test_rate_limit() != 0)
        return 1;
    printf("METEORIT IPC FUZZ: PASS\n");
    return 0;
}
