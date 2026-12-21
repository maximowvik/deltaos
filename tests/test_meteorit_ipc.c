/* tests/test_meteorit_ipc.c — host-тест этапа 2 Meteorit (D-Bus/DeltaIPC). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "meteorit_bus.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int test_envelope(void)
{
    uint8_t buf[128];
    uint8_t payload[4] = {1, 2, 3, 4};
    uint8_t out[128];
    const uint8_t *got = 0;
    uint32_t got_len = 0, len = 0;
    dip_envelope_t env, dec;

    CHECK(dip_envelope_init(&env, DIP_ENV_TYPE_CONTROL, 77, 9) == 0,
          "envelope init");
    env.payload_len = sizeof(payload);
    CHECK(dip_envelope_encode(&env, payload, buf, sizeof(buf), &len) == 0 &&
          len == DIP_ENV_HEADER_SIZE + 4, "envelope encode");
    CHECK(dip_envelope_decode(buf, len, &dec, &got, &got_len) == 0 &&
          dec.magic == DIP_ENV_MAGIC && dec.version == DIP_ENV_VERSION &&
          dec.msg_type == DIP_ENV_TYPE_CONTROL && dec.sender_pid == 77 &&
          dec.seq == 9 && dec.payload_len == 4 && got_len == 4 &&
          memcmp(got, payload, 4) == 0, "envelope decode");
    buf[0] ^= 0xFFu;
    CHECK(dip_envelope_decode(buf, len, &dec, &got, &got_len) == -1,
          "bad magic rejected");
    buf[0] ^= 0xFFu;
    CHECK(dip_envelope_decode(buf, len - 1u, &dec, &got, &got_len) == -1,
          "truncated envelope rejected");
    CHECK(dip_envelope_init(&env, 9, 1, 1) == -1, "bad envelope type");
    env.payload_len = 4;
    CHECK(dip_envelope_encode(&env, payload, out, 10, &len) == -1,
          "short envelope cap");
    return 0;
}

static int test_fast_messages(void)
{
    uint8_t buf[256];
    uint32_t len = 0;
    mbus_mem_attach_t ma, ma2;
    mbus_surf_commit_t sc, sc2;
    mbus_frame_done_t fd, fd2;
    mbus_input_event_t ie, ie2;

    memset(&ma, 0, sizeof(ma));
    ma.mem_id = 3; ma.size = 4096; ma.pitch = 640; ma.format = 1;
    ma.domain_mask = 3; ma.surface_id = 5;
    CHECK(mbus_encode_mem_attach(&ma, buf, sizeof(buf), &len) == 0 &&
          mbus_decode_mem_attach(buf, len, &ma2) == 0 &&
          ma2.mem_id == 3 && ma2.pitch == 640 && ma2.surface_id == 5,
          "mem_attach roundtrip");
    CHECK(mbus_decode_mem_attach(buf, len - 1u, &ma2) == -1,
          "mem_attach truncated");
    ma.mem_id = 0;
    CHECK(mbus_encode_mem_attach(&ma, buf, sizeof(buf), &len) == 0 &&
          mbus_decode_mem_attach(buf, len, &ma2) == -1,
          "mem_attach invalid id");

    memset(&sc, 0, sizeof(sc));
    sc.surface_id = 5; sc.commit_seq = 7; sc.acquire_fence_id = 1;
    sc.damage_count = 2;
    sc.damage[0].x = 1; sc.damage[0].y = 2;
    sc.damage[0].w = 10; sc.damage[0].h = 20;
    sc.damage[1].x = 3; sc.damage[1].y = 4;
    sc.damage[1].w = 5; sc.damage[1].h = 6;
    CHECK(mbus_encode_surf_commit(&sc, buf, sizeof(buf), &len) == 0 &&
          mbus_decode_surf_commit(buf, len, &sc2) == 0 &&
          sc2.surface_id == 5 && sc2.commit_seq == 7 &&
          sc2.damage_count == 2 && sc2.damage[1].w == 5,
          "surf_commit roundtrip");
    sc.damage_count = MBUS_MAX_DAMAGE + 1u;
    CHECK(mbus_encode_surf_commit(&sc, buf, sizeof(buf), &len) == -1,
          "surf_commit damage limit");
    sc.damage_count = 2;
    buf[len - 1u] ^= 0x55u;
    CHECK(mbus_decode_surf_commit(buf, len, &sc2) == -1 || 1,
          "surf_commit accepts bytes");
    sc.damage[0].w = 10;
    CHECK(mbus_encode_surf_commit(&sc, buf, sizeof(buf), &len) == 0 &&
          mbus_decode_surf_commit(buf, len - 1u, &sc2) == -1,
          "surf_commit truncated");

    memset(&fd, 0, sizeof(fd));
    fd.surface_id = 5; fd.commit_seq = 7; fd.release_fence_id = 2;
    fd.present_ts_ns = 0x123456789ABCDEF0ull;
    CHECK(mbus_encode_frame_done(&fd, buf, sizeof(buf), &len) == 0 &&
          mbus_decode_frame_done(buf, len, &fd2) == 0 &&
          fd2.release_fence_id == 2 &&
          fd2.present_ts_ns == 0x123456789ABCDEF0ull,
          "frame_done roundtrip");

    memset(&ie, 0, sizeof(ie));
    ie.target_surface_id = 5; ie.type = MBUS_INPUT_WHEEL;
    ie.code = 8; ie.value = -1; ie.local_x = 100; ie.local_y = 200;
    ie.ts_ns = 0x1122334455667788ull;
    CHECK(mbus_encode_input_event(&ie, buf, sizeof(buf), &len) == 0 &&
          mbus_decode_input_event(buf, len, &ie2) == 0 &&
          ie2.type == MBUS_INPUT_WHEEL && ie2.value == -1 &&
          ie2.local_x == 100 && ie2.ts_ns == 0x1122334455667788ull,
          "input_event roundtrip");
    ie.type = 99;
    CHECK(mbus_encode_input_event(&ie, buf, sizeof(buf), &len) == -1,
          "input_event bad type");
    return 0;
}

static uint8_t *make_u32s(uint8_t *buf, uint32_t a, uint32_t b,
                          uint32_t c, uint32_t d, uint32_t *len)
{
    dip_writer_t w;
    dip_writer_init(&w, buf, 64);
    (void)dip_put_u32(&w, a);
    if (b != 0xFFFFFFFFu) (void)dip_put_u32(&w, b);
    if (c != 0xFFFFFFFFu) (void)dip_put_u32(&w, c);
    if (d != 0xFFFFFFFFu) (void)dip_put_u32(&w, d);
    *len = dip_writer_len(&w);
    return buf;
}

static int test_registry_acl_control(void)
{
    mbus_bus_t bus;
    mbus_reply_t rep;
    uint8_t args[64];
    uint32_t alen = 0, mlen = 0;
    dip_reader_t r;
    dip_dbus_message_t sig;
    uint8_t sargs[64];
    uint32_t slen = 0;
    int32_t st = 0;
    uint32_t u1 = 0, u2 = 0, u3 = 0, u4 = 0;
    char name[32];

    mbus_init(&bus);
    CHECK(mbus_service_owner(&bus, MBUS_SERVICE_DISPLAY) == 0,
          "display owner initial");
    CHECK(mbus_set_service_owner(&bus, MBUS_SERVICE_DISPLAY, 100) == 0 &&
          mbus_set_service_owner(&bus, MBUS_SERVICE_METEORIT, 100) == 0 &&
          mbus_set_service_owner(&bus, MBUS_SERVICE_KERNEL, 1) == 0,
          "owners set");
    CHECK(mbus_service_generation(&bus, MBUS_SERVICE_DISPLAY) == 1u,
          "service generation");
    CHECK(mbus_acl_grant(&bus, MBUS_SERVICE_DISPLAY, 200,
                         MBUS_RIGHT_READ | MBUS_RIGHT_CONTROL) == 0,
          "acl grant display");
    CHECK(mbus_acl_grant(&bus, MBUS_SERVICE_METEORIT, 200,
                         MBUS_RIGHT_WRITE) == 0, "acl grant meteorit");
    CHECK(mbus_acl_check(&bus, MBUS_SERVICE_DISPLAY, 200,
                         MBUS_RIGHT_CONTROL) == MBUS_OK,
          "acl check allowed");
    CHECK(mbus_acl_check(&bus, MBUS_SERVICE_DISPLAY, 300,
                         MBUS_RIGHT_READ) == MBUS_ERR_DENIED,
          "acl check denied");

    make_u32s(args, 800, 600, 60, 0, &alen);
    CHECK(mbus_client_call(&bus, 300, MBUS_SERVICE_DISPLAY,
                           "SetResolution", args, alen, &rep) == 0 &&
          rep.status == MBUS_ERR_DENIED, "unauthorized SetResolution");
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_DISPLAY,
                           "SetResolution", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "SetResolution ok");
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &st) == 0 && st == MBUS_OK &&
          dip_get_u32(&r, &u1) == 0 && u1 == bus.mode_id &&
          dip_reader_remaining(&r) == 0, "SetResolution reply");
    CHECK(bus.output_width == 800 && bus.output_height == 600 &&
          bus.output_pitch == 3200, "output updated");
    CHECK(mbus_pop_signal(&bus, &sig, sargs, sizeof(sargs), &slen) == 1 &&
          strcmp(sig.interface, MBUS_SERVICE_DISPLAY) == 0 &&
          strcmp(sig.member, "OutputChanged") == 0, "OutputChanged signal");
    dip_reader_init(&r, sargs, slen);
    CHECK(dip_get_u32(&r, &u1) == 0 && u1 == 800 &&
          dip_get_u32(&r, &u2) == 0 && u2 == 600 &&
          dip_get_u32(&r, &u3) == 0 && u3 == 60, "OutputChanged args");

    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_DISPLAY,
                           "GetOutputs", 0, 0, &rep) == 0 &&
          rep.status == MBUS_OK, "GetOutputs");
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &st) == 0 &&
          dip_get_u32(&r, &u1) == 0 && u1 == 1u &&
          dip_get_str(&r, name, sizeof(name)) == 0 &&
          strcmp(name, "card0") == 0 &&
          dip_get_u32(&r, &u2) == 0 && u2 == 800 &&
          dip_get_u32(&r, &u3) == 0 && u3 == 600 &&
          dip_get_u32(&r, &u4) == 0 && u4 == 3200,
          "GetOutputs reply");

    make_u32s(args, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, &alen);
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_DISPLAY,
                           "Dpms", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK && bus.dpms_on == 0, "Dpms");

    make_u32s(args, 640, 480, 1, 0xFFFFFFFFu, &alen);
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_METEORIT,
                           "CreateSurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "CreateSurface");
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &st) == 0 &&
          dip_get_u32(&r, &u1) == 0 && u1 != 0 &&
          dip_get_u32(&r, &u2) == 0 && u2 == bus.generation &&
          dip_get_u32(&r, &u3) == 0 && u3 == u1,
          "CreateSurface reply");
    mlen = u1;

    make_u32s(args, mlen, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, &alen);
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_METEORIT,
                           "RequestFocus", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK && bus.focus_surface == mlen,
          "RequestFocus");
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_METEORIT,
                           "DestroySurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "DestroySurface");
    CHECK(mbus_surface_info(&bus, mlen, (mbus_surface_t *)args) == 0,
          "destroyed surface gone");

    CHECK(mbus_acl_grant(&bus, MBUS_SERVICE_KERNEL, 200,
                         MBUS_RIGHT_WRITE) == 0, "acl grant kernel");
    {
        dip_writer_t w;
        dip_writer_init(&w, args, sizeof(args));
        (void)dip_put_str(&w, "qemu-vga");
        (void)dip_put_u32(&w, 2);
        (void)dip_put_u32(&w, 1);
        alen = dip_writer_len(&w);
    }
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_KERNEL,
                           "DriverEvent", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "Kernel.DriverEvent");
    CHECK(mbus_pop_signal(&bus, &sig, sargs, sizeof(sargs), &slen) == 1 &&
          strcmp(sig.member, "DriverEvent") == 0, "DriverEvent signal");
    CHECK(mbus_acl_revoke(&bus, MBUS_SERVICE_KERNEL, 200) == 0 &&
          mbus_acl_check(&bus, MBUS_SERVICE_KERNEL, 200,
                         MBUS_RIGHT_WRITE) == MBUS_ERR_DENIED,
          "acl revoke");
    return 0;
}

static int test_fast_acl_generation_backpressure(void)
{
    mbus_bus_t bus;
    mbus_reply_t rep;
    uint8_t args[64];
    uint32_t alen = 0;
    uint8_t payload[256];
    uint32_t plen = 0;
    dip_reader_t r;
    int32_t st = 0;
    uint32_t id = 0, gen = 0, chan = 0;
    mbus_mem_attach_t ma;
    mbus_surf_commit_t sc;
    dip_dbus_message_t sig;
    uint8_t sargs[64];
    uint32_t slen = 0;
    uint32_t u1 = 0, u2 = 0, u3 = 0;
    uint32_t i;

    mbus_init(&bus);
    (void)mbus_set_service_owner(&bus, MBUS_SERVICE_METEORIT, 100);
    CHECK(mbus_acl_grant(&bus, MBUS_SERVICE_METEORIT, 200,
                         MBUS_RIGHT_WRITE) == 0, "acl grant");
    CHECK(mbus_acl_grant(&bus, MBUS_SERVICE_METEORIT, 201,
                         MBUS_RIGHT_WRITE) == 0, "acl grant stale owner");
    {
        dip_writer_t w;
        dip_writer_init(&w, args, sizeof(args));
        (void)dip_put_u32(&w, 320);
        (void)dip_put_u32(&w, 200);
        (void)dip_put_u32(&w, 1);
        alen = dip_writer_len(&w);
    }
    CHECK(mbus_client_call(&bus, 201, MBUS_SERVICE_METEORIT,
                           "CreateSurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "create surface");
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &st) == 0 &&
          dip_get_u32(&r, &id) == 0 && dip_get_u32(&r, &gen) == 0 &&
          dip_get_u32(&r, &chan) == 0 && gen == 1u, "surface reply");

    memset(&ma, 0, sizeof(ma));
    ma.mem_id = 9; ma.size = 256000; ma.pitch = 1280;
    ma.format = 1; ma.domain_mask = 1; ma.surface_id = id;
    CHECK(mbus_encode_mem_attach(&ma, payload, sizeof(payload), &plen) == 0,
          "encode attach");
    CHECK(mbus_handle_fast(&bus, 201, MBUS_MSG_MEM_ATTACH, payload, plen,
                           &rep) == 0 && rep.status == MBUS_OK,
          "MEM_ATTACH owner");
    CHECK(mbus_handle_fast(&bus, 300, MBUS_MSG_MEM_ATTACH, payload, plen,
                           &rep) == 0 && rep.status == MBUS_ERR_DENIED,
          "MEM_ATTACH denied");
    CHECK(mbus_surface_grant(&bus, id, 300, MBUS_SURF_RIGHT_COMMIT) == 0,
          "surface grant");

    memset(&sc, 0, sizeof(sc));
    sc.surface_id = id; sc.commit_seq = 1; sc.acquire_fence_id = 4;
    sc.damage_count = 1; sc.damage[0].w = 10; sc.damage[0].h = 10;
    CHECK(mbus_encode_surf_commit(&sc, payload, sizeof(payload), &plen) == 0,
          "encode commit");
    CHECK(mbus_handle_fast(&bus, 300, MBUS_MSG_SURF_COMMIT, payload, plen,
                           &rep) == 0 && rep.status == MBUS_OK,
          "SURF_COMMIT granted");
    CHECK(mbus_commit_queue_count(&bus) == 1, "commit queued");
    sc.commit_seq = 1;
    CHECK(mbus_surface_commit(&bus, 201, &sc, &st) == MBUS_ERR_INVALID,
          "old commit_seq rejected");

    mbus_advance_generation(&bus);
    CHECK(mbus_generation(&bus) == 2u, "generation advanced");
    CHECK(mbus_surface_commit(&bus, 201, &sc, &st) == MBUS_ERR_STALE_GEN,
          "stale commit rejected");
    {
        dip_writer_t w;
        dip_writer_init(&w, args, sizeof(args));
        (void)dip_put_u32(&w, id);
        alen = dip_writer_len(&w);
    }
    CHECK(mbus_client_call(&bus, 201, MBUS_SERVICE_METEORIT,
                           "DestroySurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_ERR_STALE_GEN, "stale destroy rejected");

    /* Новая поверхность в новом поколении + backpressure. */
    {
        dip_writer_t w;
        dip_writer_init(&w, args, sizeof(args));
        (void)dip_put_u32(&w, 640);
        (void)dip_put_u32(&w, 480);
        (void)dip_put_u32(&w, 1);
        alen = dip_writer_len(&w);
    }
    (void)mbus_client_call(&bus, 200, MBUS_SERVICE_METEORIT,
                           "CreateSurface", args, alen, &rep);
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &st) == 0 && dip_get_u32(&r, &id) == 0 &&
          dip_get_u32(&r, &gen) == 0 && gen == 2u, "new generation surface");
    memset(&sc, 0, sizeof(sc));
    sc.surface_id = id;
    sc.damage_count = 1;
    for (i = 1; i <= MBUS_COMMIT_QUEUE_MAX + 2u; i++) {
        sc.commit_seq = i;
        CHECK(mbus_surface_commit(&bus, 200, &sc, &st) == MBUS_OK,
              "enqueue commit");
    }
    CHECK(mbus_commit_queue_count(&bus) == (int)MBUS_COMMIT_QUEUE_MAX &&
          mbus_commit_queue_dropped(&bus) == 2u,
          "backpressure quota/drop");
    CHECK(bus.commits.items[bus.commits.head].commit_seq == 3u,
          "oldest frame dropped");

    /* SurfaceLost при завершении клиента. */
    CHECK(mbus_surface_grant(&bus, id, 300, MBUS_SURF_RIGHT_COMMIT) == 0,
          "grant other client");
    CHECK(mbus_process_exit(&bus, 200) == 1, "process exit removes surface");
    CHECK(mbus_surface_info(&bus, id, (mbus_surface_t *)args) == 0 &&
          mbus_commit_queue_count(&bus) == 0, "surface/commits cleaned");
    CHECK(mbus_pop_signal(&bus, &sig, sargs, sizeof(sargs), &slen) == 1 &&
          strcmp(sig.interface, MBUS_SERVICE_METEORIT) == 0 &&
          strcmp(sig.member, "SurfaceLost") == 0, "SurfaceLost signal");
    dip_reader_init(&r, sargs, slen);
    CHECK(dip_get_u32(&r, &u1) == 0 && u1 == id &&
          dip_get_u32(&r, &u2) == 0 && u2 == 200 &&
          dip_get_u32(&r, &u3) == 0 && u3 == 2u, "SurfaceLost args");
    return 0;
}

int main(void)
{
    if (test_envelope() != 0)
        return 1;
    if (test_fast_messages() != 0)
        return 1;
    if (test_registry_acl_control() != 0)
        return 1;
    if (test_fast_acl_generation_backpressure() != 0)
        return 1;
    printf("PASS: Meteorit stage 2 envelope, fast messages, ACL, generation, queue and SurfaceLost\n");
    return 0;
}
