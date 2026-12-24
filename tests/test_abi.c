/* tests/test_abi.c — host-тест 10.1.1: границы слоёв и ABI-версии.
 *
 * Проверяются:
 *  - единый enum ошибок и совместимость старых METEORIT_ERR_*;
 *  - kernel ABI: версия/размер структуры, handle+generation, права,
 *    уничтожение и отклонение протухшего handle;
 *  - wire v2: явная схема атрибутов, отказ неизвестных тегов и
 *    legacy-v[6] shim через md_ipc_decode_any;
 *  - backend vtable: версия, реестр и изоляция двух контекстов без
 *    глобальных текущих контекстов. */
#include <stdio.h>
#include <string.h>

#include "kernel/meteorit_abi.h"
#include "meteorit/abi.h"
#include "meteorit/wire.h"
#include "meteorit/backend.h"
#include "meteorit/meteorit.h"
#include "system/meteorit/src/meteorit_client.h"
#include "system/meteoritd/meteoritd_ipc.h"

static int fails;

static void check(int ok, const char *msg)
{
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", msg);
    }
}

static meteorit_abi_call_t abi_call(uint32_t op)
{
    meteorit_abi_call_t c;
    memset(&c, 0, sizeof(c));
    c.version = METEORIT_ABI_VERSION;
    c.size = (uint32_t)sizeof(c);
    c.op = op;
    return c;
}

static void test_status_and_info(void)
{
    meteorit_abi_info_t info;
    meteorit_abi_call_t c;

    check(METEORIT_ERR_STALE_GEN == -2 && METEORIT_ERR_TIMEOUT == -3 &&
          METEORIT_ERR_DENIED == -4 && METEORIT_ERR_INVALID == -5 &&
          METEORIT_ERR_BUSY == -6 && METEORIT_ERR_NO_RES == -7 &&
          METEORIT_ERR_BUS == -8 && METEORIT_ERR_SERVER == -9,
          "legacy public error codes preserved");
    check(METEORIT_ERR_STALE_GEN == METEORIT_STATUS_STALE_GEN &&
          METEORIT_ERR_BUS == METEORIT_STATUS_BUS &&
          METEORIT_ERR_DENIED == METEORIT_STATUS_DENIED,
          "legacy errors alias unified enum");
    check(METEORIT_STATUS_VERSION_MISMATCH == -10 &&
          METEORIT_STATUS_STALE_HANDLE == -11,
          "new unified statuses stable");

    check(mcl_map_status(0) == METEORIT_STATUS_OK, "status ok mapping");
    check(mcl_map_status(-2) == MCL_ERR_STALE_GEN &&
          mcl_map_status(-4) == MCL_ERR_STALE_GEN,
          "stale mapping");
    check(mcl_map_status(-5) == MCL_ERR_BUSY &&
          mcl_map_status(-7) == MCL_ERR_BUSY,
          "busy mapping");
    check(mcl_map_status(-8) == MCL_ERR_DENIED, "denied mapping");
    check(mcl_map_status(-1) == MCL_ERR_SERVER, "server mapping");

    meteorit_abi_reset();
    check(meteorit_abi_info_get(&info) == METEORIT_STATUS_OK,
          "abi info get");
    check(info.size == sizeof(info) &&
          info.abi_version == METEORIT_ABI_VERSION &&
          info.min_abi_version == METEORIT_ABI_MIN_VERSION &&
          info.wire_version == METEORIT_WIRE_VERSION &&
          info.backend_version == METEORIT_BACKEND_ABI_VERSION,
          "abi info versions");
    check((info.features & (METEORIT_FEATURE_HANDLE_GENERATION |
                            METEORIT_FEATURE_RIGHTS |
                            METEORIT_FEATURE_COPY_USER |
                            METEORIT_FEATURE_WIRE_V2 |
                            METEORIT_FEATURE_BACKEND_VTABLE)) ==
          info.features, "abi info feature bits");

    c = abi_call(METEORIT_ABI_OP_INFO);
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK &&
          c.abi_version == METEORIT_ABI_VERSION &&
          c.wire_version == METEORIT_WIRE_VERSION &&
          c.backend_version == METEORIT_BACKEND_ABI_VERSION,
          "dispatch info");
    c = abi_call(METEORIT_ABI_OP_INFO);
    c.version = METEORIT_ABI_VERSION + 1u;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_VERSION_MISMATCH &&
          c.status == METEORIT_STATUS_VERSION_MISMATCH,
          "version mismatch rejected");
    c = abi_call(METEORIT_ABI_OP_INFO);
    c.size = 8u;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_INVALID,
          "short header rejected");
    c = abi_call(0xFFFFu);
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_UNSUPPORTED,
          "unknown abi op rejected");
}

static void test_handles_rights_lifetime(void)
{
    meteorit_abi_call_t c;
    uint32_t id1, gen1, id2, gen2;

    meteorit_abi_reset();
    c = abi_call(METEORIT_ABI_OP_HANDLE_CREATE);
    c.object_type = METEORIT_OBJECT_SURFACE;
    c.rights = METEORIT_RIGHT_READ | METEORIT_RIGHT_WRITE;
    c.value = 0x1234u;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK,
          "handle create");
    check(c.handle_id > 0u && c.handle_gen > 0u, "handle id/generation");
    id1 = c.handle_id;
    gen1 = c.handle_gen;

    c.op = METEORIT_ABI_OP_HANDLE_QUERY;
    c.rights = METEORIT_RIGHT_READ;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK &&
          c.value == 0x1234u && c.handle_id == id1 &&
          c.handle_gen == gen1, "query with sufficient rights");

    c.op = METEORIT_ABI_OP_HANDLE_QUERY;
    c.rights = METEORIT_RIGHT_DISPLAY;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_PERM_DENIED,
          "query with insufficient rights denied");

    c.op = METEORIT_ABI_OP_HANDLE_ACCESS;
    c.rights = METEORIT_RIGHT_WRITE;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK,
          "access with write right allowed");

    c = abi_call(METEORIT_ABI_OP_HANDLE_QUERY);
    c.handle_id = id1; c.handle_gen = gen1;
    c.rights = METEORIT_RIGHT_READ;
    check(meteorit_abi_dispatch(11, &c) == METEORIT_STATUS_PERM_DENIED,
          "foreign owner denied");

    c = abi_call(METEORIT_ABI_OP_HANDLE_DESTROY);
    c.handle_id = id1; c.handle_gen = gen1;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK,
          "handle destroy");
    c = abi_call(METEORIT_ABI_OP_HANDLE_QUERY);
    c.handle_id = id1; c.handle_gen = gen1; c.rights = METEORIT_RIGHT_READ;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_STALE_HANDLE,
          "destroyed handle stale");
    c.op = METEORIT_ABI_OP_HANDLE_DESTROY;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_STALE_HANDLE,
          "double destroy rejected");

    c = abi_call(METEORIT_ABI_OP_HANDLE_CREATE);
    c.object_type = METEORIT_OBJECT_SURFACE;
    c.rights = METEORIT_RIGHT_READ;
    c.value = 0x55u;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK,
          "handle recreate after destroy");
    id2 = c.handle_id; gen2 = c.handle_gen;
    check(gen2 != gen1, "generation increments on recreate");
    c = abi_call(METEORIT_ABI_OP_HANDLE_QUERY);
    c.handle_id = id1; c.handle_gen = gen1; c.rights = METEORIT_RIGHT_READ;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_STALE_HANDLE,
          "old handle remains stale after recreate");
    c.op = METEORIT_ABI_OP_HANDLE_QUERY;
    c.handle_id = id2; c.handle_gen = gen2; c.rights = METEORIT_RIGHT_READ;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK &&
          c.value == 0x55u, "new handle works");

    c = abi_call(METEORIT_ABI_OP_HANDLE_CREATE);
    c.object_type = METEORIT_OBJECT_BUFFER;
    c.rights = METEORIT_RIGHT_ADMIN | METEORIT_RIGHT_READ;
    c.value = 0x77u;
    check(meteorit_abi_dispatch(12, &c) == METEORIT_STATUS_OK,
          "admin handle create");
    id1 = c.handle_id; gen1 = c.handle_gen;
    c = abi_call(METEORIT_ABI_OP_HANDLE_QUERY);
    c.handle_id = id1; c.handle_gen = gen1; c.rights = METEORIT_RIGHT_READ;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK &&
          c.value == 0x77u, "admin handle cross-owner access");
    c.op = METEORIT_ABI_OP_HANDLE_DESTROY;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_OK,
          "admin handle cross-owner destroy");
    c = abi_call(METEORIT_ABI_OP_HANDLE_CREATE);
    c.object_type = METEORIT_OBJECT_SURFACE;
    c.rights = 0x80000000u;
    check(meteorit_abi_dispatch(10, &c) == METEORIT_STATUS_INVALID,
          "unknown rights rejected");
}

static void test_wire_v2_and_legacy_shim(void)
{
    meteorit_wire_msg_t req, resp, dec;
    const meteorit_wire_attr_t *a;
    uint8_t buf[256];
    unsigned len;
    md_ipc_msg_t legacy, md_out, md_resp;

    meteorit_wire_init(&req, METEORIT_WIRE_KIND_REQ, METEORIT_WIRE_OP_ABI_INFO,
                       42, 7u);
    len = meteorit_wire_encode(&req, buf, sizeof(buf));
    check(len == METEORIT_WIRE_HEADER_SIZE, "v2 ABI request encodes header");
    check(meteorit_wire_decode(buf, len, &dec) &&
          dec.kind == METEORIT_WIRE_KIND_REQ &&
          dec.op == METEORIT_WIRE_OP_ABI_INFO && dec.pid == 42 &&
          dec.seq == 7u && dec.attr_count == 0u, "v2 ABI request roundtrip");

    meteorit_wire_init(&resp, METEORIT_WIRE_KIND_RESP,
                       METEORIT_WIRE_OP_ABI_INFO, 1, 7u);
    check(meteorit_wire_attr_add(&resp, METEORIT_ATTR_ABI_VERSION, 4u, 1u, 0u) &&
          meteorit_wire_attr_add(&resp, METEORIT_ATTR_WIRE_VERSION, 4u, 2u, 0u) &&
          meteorit_wire_attr_add(&resp, METEORIT_ATTR_BACKEND_VERSION, 4u, 1u, 0u) &&
          meteorit_wire_attr_add(&resp, METEORIT_ATTR_FEATURES, 4u, 0x1fu, 0u),
          "v2 ABI response attrs");
    len = meteorit_wire_encode(&resp, buf, sizeof(buf));
    check(len == METEORIT_WIRE_HEADER_SIZE + 4u * METEORIT_WIRE_ATTR_SIZE,
          "v2 ABI response length");
    check(meteorit_wire_decode(buf, len, &dec) &&
          dec.status == 0 && dec.attr_count == 4u, "v2 ABI response decode");
    a = meteorit_wire_attr_find(&dec, METEORIT_ATTR_WIRE_VERSION);
    check(a && a->size == 4u && a->value == 2u, "v2 attr lookup");

    meteorit_wire_init(&req, METEORIT_WIRE_KIND_REQ, METEORIT_WIRE_OP_ABI_INFO,
                       42, 8u);
    check(meteorit_wire_attr_add(&req, 0x0999u, 4u, 1u, 0u) == 1,
          "unknown attr can be added");
    check(meteorit_wire_encode(&req, buf, sizeof(buf)) == 0u,
          "unknown attr rejected by schema");

    meteorit_wire_init(&resp, METEORIT_WIRE_KIND_RESP,
                       METEORIT_WIRE_OP_ABI_INFO, 1, 8u);
    (void)meteorit_wire_attr_add(&resp, METEORIT_ATTR_ABI_VERSION, 4u, 1u, 0u);
    check(meteorit_wire_encode(&resp, buf, sizeof(buf)) == 0u,
          "incomplete ABI response rejected");

    meteorit_wire_init(&req, METEORIT_WIRE_KIND_REQ, METEORIT_WIRE_OP_STATS,
                       42, 9u);
    check(meteorit_wire_attr_add(&req, METEORIT_ATTR_STATS_PAGE, 4u, 1u, 0u),
          "stats page attr");
    len = meteorit_wire_encode(&req, buf, sizeof(buf));
    check(len == METEORIT_WIRE_HEADER_SIZE + METEORIT_WIRE_ATTR_SIZE &&
          meteorit_wire_decode(buf, len, &dec) &&
          dec.op == METEORIT_WIRE_OP_STATS, "v2 stats request roundtrip");

    meteorit_wire_init(&resp, METEORIT_WIRE_KIND_RESP, METEORIT_WIRE_OP_STATS,
                       1, 9u);
    for (uint32_t i = 0u; i < 6u; i++)
        check(meteorit_wire_attr_add(&resp,
                                     (uint16_t)(METEORIT_ATTR_STAT0 + i),
                                     4u, 100u + i, 0u), "stats resp attr");
    len = meteorit_wire_encode(&resp, buf, sizeof(buf));
    check(len == METEORIT_WIRE_HEADER_SIZE + 6u * METEORIT_WIRE_ATTR_SIZE &&
          meteorit_wire_decode(buf, len, &dec) &&
          meteorit_wire_attr_find(&dec, METEORIT_ATTR_STAT5)->value == 105u,
          "v2 stats response roundtrip");

    check(!meteorit_wire_decode(buf, 10u, &dec), "short v2 decode rejected");
    buf[0] ^= 0xFFu;
    check(!meteorit_wire_decode(buf, len, &dec), "bad v2 magic rejected");
    buf[0] ^= 0xFFu;

    /* Legacy v[6] остаётся рабочим и распознаётся shim'ом. */
    memset(&legacy, 0, sizeof(legacy));
    legacy.magic = MD_IPC_MAGIC;
    legacy.kind = MD_IPC_KIND_REQ;
    legacy.op = MD_OP_GET_INFO;
    legacy.pid = 42;
    legacy.seq = 11u;
    legacy.v[0] = 0x1234u;
    len = md_ipc_encode(&legacy, buf, sizeof(buf));
    check(len == MD_IPC_WIRE_SIZE && len == 56u, "legacy wire encodes 56 bytes");
    check(md_ipc_decode(buf, len, &md_out) == 0 &&
          md_out.wire_version == MD_IPC_VERSION &&
          md_out.op == MD_OP_GET_INFO && md_out.v[0] == 0x1234u,
          "legacy wire roundtrip");
    check(md_ipc_decode_any(buf, len, &md_out) == 0 &&
          md_out.wire_version == MD_IPC_VERSION, "legacy shim accepts v[6]");

    /* v2 сообщение проходит через общий приёмник и сохраняет wire_version=2. */
    memset(&md_resp, 0, sizeof(md_resp));
    md_resp.magic = MD_IPC_MAGIC;
    md_resp.kind = MD_IPC_KIND_RESP;
    md_resp.op = MD_OP_ABI_INFO;
    md_resp.pid = 1;
    md_resp.seq = 12u;
    md_resp.wire_version = METEORIT_WIRE_VERSION;
    md_resp.v[0] = METEORIT_ABI_VERSION;
    md_resp.v[1] = METEORIT_WIRE_VERSION;
    md_resp.v[2] = METEORIT_BACKEND_ABI_VERSION;
    md_resp.v[3] = 0x1fu;
    len = md_ipc_encode_v2(&md_resp, buf, sizeof(buf));
    check(len == METEORIT_WIRE_HEADER_SIZE + 4u * METEORIT_WIRE_ATTR_SIZE,
          "md v2 response encodes attrs");
    check(md_ipc_decode_v2(buf, len, &md_out) == 0 &&
          md_out.wire_version == METEORIT_WIRE_VERSION &&
          md_out.op == MD_OP_ABI_INFO && md_out.v[0] == METEORIT_ABI_VERSION &&
          md_out.v[1] == METEORIT_WIRE_VERSION &&
          md_out.v[2] == METEORIT_BACKEND_ABI_VERSION &&
          md_out.v[3] == 0x1fu, "md v2 decode");
    check(md_ipc_decode_any(buf, len, &md_out) == 0 &&
          md_out.wire_version == METEORIT_WIRE_VERSION,
          "md decode_any handles v2");

    md_resp.op = MD_OP_STATS_V2;
    md_resp.kind = MD_IPC_KIND_REQ;
    md_resp.v[0] = 2u;
    len = md_ipc_encode_v2(&md_resp, buf, sizeof(buf));
    check(len == METEORIT_WIRE_HEADER_SIZE + METEORIT_WIRE_ATTR_SIZE &&
          md_ipc_decode_any(buf, len, &md_out) == 0 &&
          md_out.op == MD_OP_STATS_V2 && md_out.v[0] == 2u,
          "md v2 stats request shim");
}

typedef struct fake_backend {
    int init_calls;
    int shutdown_calls;
    int present_calls;
    int last_value;
} fake_backend_t;

static int fake_init(void *native)
{
    ((fake_backend_t *)native)->init_calls++;
    return 0;
}

static void fake_shutdown(void *native)
{
    ((fake_backend_t *)native)->shutdown_calls++;
}

static int fake_present(void *native, const void *surface)
{
    fake_backend_t *f = (fake_backend_t *)native;
    int v = surface ? *(const int *)surface : 0;
    f->present_calls++;
    f->last_value = v;
    return v == 9 ? METEORIT_STATUS_UNSUPPORTED : 0;
}

static const meteorit_backend_vtable_t g_fake1 = {
    METEORIT_BACKEND_ABI_VERSION, (uint32_t)sizeof(meteorit_backend_vtable_t),
    "fake1", 1u, 0x1u, fake_init, fake_shutdown, fake_present
};
static const meteorit_backend_vtable_t g_fake2 = {
    METEORIT_BACKEND_ABI_VERSION, (uint32_t)sizeof(meteorit_backend_vtable_t),
    "fake2", 2u, 0x2u, fake_init, fake_shutdown, fake_present
};

static void test_backend_context_isolation(void)
{
    meteorit_backend_vtable_t bad = g_fake1;
    meteorit_backend_context_t c1, c2, c3;
    fake_backend_t s1, s2;
    int surface = 7;

    memset(&s1, 0, sizeof(s1));
    memset(&s2, 0, sizeof(s2));
    meteorit_backend_reset();
    check(meteorit_backend_register(&g_fake1) == METEORIT_STATUS_OK,
          "backend register fake1");
    check(meteorit_backend_register(&g_fake2) == METEORIT_STATUS_OK,
          "backend register fake2");
    check(meteorit_backend_register(&g_fake1) == METEORIT_STATUS_OK,
          "backend re-register replaces");
    bad.abi_version = METEORIT_BACKEND_ABI_VERSION + 1u;
    check(meteorit_backend_register(&bad) ==
          METEORIT_STATUS_VERSION_MISMATCH, "backend abi version mismatch");
    check(meteorit_backend_abi_version() == METEORIT_BACKEND_ABI_VERSION,
          "backend abi version accessor");
    check(meteorit_backend_default() == &g_fake1, "backend default");
    check(meteorit_backend_find("fake2") == &g_fake2 &&
          meteorit_backend_find("missing") == NULL, "backend find");

    check(meteorit_backend_context_init(&c1, "fake1", &s1) == METEORIT_STATUS_OK &&
          c1.backend == &g_fake1 && c1.abi_version == METEORIT_BACKEND_ABI_VERSION &&
          s1.init_calls == 1, "context c1 init");
    check(meteorit_backend_context_init(&c2, "fake2", &s2) == METEORIT_STATUS_OK &&
          c2.backend == &g_fake2 && s2.init_calls == 1, "context c2 init");
    check(meteorit_backend_context_init(&c3, "missing", &s1) ==
          METEORIT_STATUS_NOT_FOUND && c3.backend == NULL,
          "unknown backend context rejected");

    check(meteorit_backend_context_present(&c1, &surface) == METEORIT_STATUS_OK &&
          s1.present_calls == 1 && s1.last_value == 7 &&
          s2.present_calls == 0 && c2.status == METEORIT_STATUS_OK,
          "present uses only c1");
    surface = 9;
    check(meteorit_backend_context_present(&c2, &surface) ==
          METEORIT_STATUS_UNSUPPORTED && s2.present_calls == 1 &&
          s2.last_value == 9 && c1.status == METEORIT_STATUS_OK &&
          c2.status == METEORIT_STATUS_UNSUPPORTED,
          "context error status isolated");
    surface = 11;
    check(meteorit_backend_context_present(&c1, &surface) == METEORIT_STATUS_OK &&
          s1.last_value == 11 && c1.status == METEORIT_STATUS_OK,
          "present c1 after c2 error");

    meteorit_backend_context_shutdown(&c1);
    meteorit_backend_context_shutdown(&c2);
    check(s1.shutdown_calls == 1 && s2.shutdown_calls == 1 &&
          c1.backend == NULL && c2.backend == NULL, "context shutdown");
    check(meteorit_backend_context_present(&c1, &surface) ==
          METEORIT_STATUS_NOT_FOUND, "shutdown context unusable");
}

int main(void)
{
    test_status_and_info();
    test_handles_rights_lifetime();
    test_wire_v2_and_legacy_shim();
    test_backend_context_isolation();
    if (fails) {
        printf("ABI TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("ABI TEST: PASS\n");
    return 0;
}
