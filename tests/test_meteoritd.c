/* tests/test_meteoritd.c — host-тест этапа 3 Meteorit (meteoritd core). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define METEORITD_HOST_TEST 1
#include "system/meteoritd/meteoritd.h"
#include "system/meteoritd/meteoritd_ipc.h"
#include "system/meteoritd/meteoritd_policy.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static uint32_t g_fb[128 * 128];
static uint32_t g_px0[32 * 32];
static uint32_t g_px1[32 * 32];
static uint32_t g_px2[32 * 32];
static uint32_t g_px3[32 * 32];

static void fill_px(uint32_t *px, uint32_t w, uint32_t h, uint32_t color)
{
    uint32_t i;
    for (i = 0; i < w * h; i++)
        px[i] = color;
}

static int attach_commit(md_compositor_t *c, uint32_t id, md_buffer_t *b,
                         uint32_t seq, const md_rect_t *damage,
                         uint32_t damage_count)
{
    int idx = md_surface_attach_buffer(c, id, b);
    if (idx < 0)
        return -1;
    return md_surface_commit(c, id, seq, 0u, (uint32_t)idx, damage,
                             damage_count);
}

static int test_scene_zorder_damage(void)
{
    md_compositor_t c;
    uint32_t a = 0, b = 0;
    md_buffer_t b0, b1;
    md_rect_t dmg[2];
    md_rect_t out;

    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFFFF0000u);
    fill_px(g_px1, 32, 32, 0xFF00FF00u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 11, 32, 32, 0, MD_FMT_RGB, &a) == MD_OK,
          "create surface A");
    CHECK(md_surface_create(&c, 12, 32, 32, 0, MD_FMT_RGB, &b) == MD_OK,
          "create surface B");
    CHECK(md_surface_z(&c, b) > md_surface_z(&c, a),
          "new surface is on top");
    memset(&b0, 0, sizeof(b0));
    b0.pixels = g_px0; b0.width = 32; b0.height = 32; b0.pitch = 128;
    b0.format = MD_FMT_RGB; b0.size = 4096;
    memset(&b1, 0, sizeof(b1));
    b1.pixels = g_px1; b1.width = 32; b1.height = 32; b1.pitch = 128;
    b1.format = MD_FMT_RGB; b1.size = 4096;
    CHECK(md_surface_move(&c, a, 4, 4) == MD_OK, "move A");
    CHECK(md_surface_move(&c, b, 20, 20) == MD_OK, "move B");
    CHECK(attach_commit(&c, a, &b0, 1, 0, 0) == MD_OK, "commit A");
    CHECK(attach_commit(&c, b, &b1, 1, 0, 0) == MD_OK, "commit B");
    /* Перекрытие: B сверху */
    CHECK(md_surface_at(&c, 24, 24) == b, "top surface B at overlap");
    CHECK(md_surface_at(&c, 5, 5) == a, "surface A outside overlap");
    CHECK(md_surface_at(&c, 100, 100) == 0, "empty desktop");
    CHECK(md_apply_pending_commits(&c) == 2, "apply pending surfaces");
    CHECK(md_compose(&c) == 1, "first compose draws");
    /* Пиксели после композитинга (B поверх A в (24,24), A левее). */
    CHECK((g_fb[24 * 128 + 24] & 0xFFFFFFu) == 0x00FF00u, "pixel B green at overlap");
    CHECK((g_fb[5 * 128 + 5] & 0xFFFFFFu) == 0xFF0000u, "pixel A red in fb");
    CHECK(md_surface_at(&c, 24, 24) == b, "B top still");

    /* Damage rects: два непересекающихся объединяются? */
    md_damage_reset(&c);
    dmg[0] = (md_rect_t){0, 0, 10, 10};
    dmg[1] = (md_rect_t){20, 20, 10, 10};
    CHECK(attach_commit(&c, a, &b0, 2, dmg, 2) == MD_OK, "commit with damage");
    CHECK(md_apply_pending_commits(&c) == 1, "apply damage frame");
    CHECK(md_damage_count(&c) == 2, "two separate damage rects");
    /* Пересекающийся прямоугольник объединяется. */
    md_damage_reset(&c);
    dmg[0] = (md_rect_t){0, 0, 10, 10};
    dmg[1] = (md_rect_t){5, 5, 10, 10};
    CHECK(attach_commit(&c, a, &b0, 3, dmg, 2) == MD_OK, "overlap damage");
    CHECK(md_apply_pending_commits(&c) == 1, "apply overlap frame");
    CHECK(md_damage_count(&c) == 1, "overlap merged into one rect");
    CHECK(md_damage_get(&c, 0, &out) == MD_OK && out.w == 15 && out.h == 15,
          "merged damage bounds");

    /* Перемещение: damage старого и нового места. */
    md_damage_reset(&c);
    CHECK(md_surface_move(&c, b, 40, 40) == MD_OK, "move B");
    CHECK(md_damage_count(&c) >= 1, "move adds damage");
    CHECK(md_compose(&c) == 1, "compose after move");
    CHECK((g_fb[24 * 128 + 24] & 0xFFFFFFu) == 0xFF0000u,
          "old B area restored to A red");
    CHECK((g_fb[42 * 128 + 42] & 0xFFFFFFu) == 0x00FF00u, "new B area green");

    /* Z-order: поднять A наверх. */
    CHECK(md_surface_move(&c, a, 20, 20) == MD_OK, "move A overlap");
    CHECK(md_surface_raise_to_top(&c, a) == MD_OK, "raise A top");
    CHECK(md_surface_z(&c, a) > md_surface_z(&c, b), "A above B");
    CHECK(md_surface_at(&c, 24, 24) == a, "A top at overlap");
    CHECK(md_compose(&c) == 1, "compose zorder");
    CHECK((g_fb[24 * 128 + 24] & 0xFFFFFFu) == 0xFF0000u, "A red on top");
    CHECK(md_surface_lower_to_bottom(&c, a) == MD_OK, "lower A bottom");
    CHECK(md_surface_z(&c, a) < md_surface_z(&c, b), "A below B");
    CHECK(md_surface_place_above(&c, a, b) == MD_OK &&
          md_surface_z(&c, a) > md_surface_z(&c, b), "place A above B");
    CHECK(md_surface_place_below(&c, a, b) == MD_OK &&
          md_surface_z(&c, a) < md_surface_z(&c, b), "place A below B");

    /* Фокус и клавиатура. */
    CHECK(md_focus(&c, b) == MD_OK && md_focused(&c) == b, "focus B");
    {
        md_input_event_t ev;
        CHECK(md_key_event(&c, 28, 0, &ev) == MD_OK &&
              ev.target_surface_id == b && ev.type == MD_INPUT_KEY &&
              ev.code == 28, "key to focused surface");
        CHECK(md_focus(&c, a) == MD_OK && md_focused(&c) == a, "focus A");
    }
    return 0;
}

static int test_buffers_backpressure_grab_cursor(void)
{
    md_compositor_t c;
    uint32_t id = 0;
    md_buffer_t bufs[3];
    md_input_event_t ev;

    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFF112233u);
    fill_px(g_px1, 32, 32, 0xFF445566u);
    fill_px(g_px2, 32, 32, 0xFF778899u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 7, 32, 32, MD_SURF_FOCUSABLE, MD_FMT_RGB,
                            &id) == MD_OK, "create");
    memset(bufs, 0, sizeof(bufs));
    bufs[0].pixels = g_px0; bufs[0].width = 32; bufs[0].height = 32;
    bufs[0].pitch = 128; bufs[0].format = MD_FMT_RGB; bufs[0].size = 4096;
    bufs[1] = bufs[0]; bufs[1].pixels = g_px1;
    bufs[2] = bufs[0]; bufs[2].pixels = g_px2;
    CHECK(md_surface_attach_buffer(&c, id, &bufs[0]) == 0, "attach 0");
    CHECK(md_surface_attach_buffer(&c, id, &bufs[1]) == 1, "attach 1");
    CHECK(md_surface_attach_buffer(&c, id, &bufs[2]) == 2, "attach 2");
    CHECK(md_surface_attach_buffer(&c, id, &bufs[0]) == 0,
          "existing buffer reattached by identity");
    fill_px(g_px3, 32, 32, 0xFFAABBCCu);
    bufs[0] = bufs[0];
    {
        md_buffer_t extra = bufs[0];
        extra.pixels = g_px3;
        CHECK(md_surface_attach_buffer(&c, id, &extra) == MD_ERR_QUEUE_FULL,
              "fourth distinct buffer rejected (triple buffering)");
    }
    md_surface_move(&c, id, 0, 0);
    CHECK(md_surface_commit(&c, id, 1, 0, 0, 0, 0) == MD_OK, "commit 1");
    CHECK(md_surface_commit(&c, id, 2, 0, 1, 0, 0) == MD_OK, "commit 2");
    CHECK(md_surface_commit(&c, id, 3, 0, 2, 0, 0) == MD_ERR_QUEUE_FULL,
          "third queued commit rejected deterministically");
    CHECK(md_dropped_commits(&c) == 1, "rejected commit counted");
    CHECK(md_apply_pending_commits(&c) == 1, "apply first pending");
    CHECK(md_compose(&c) == 1, "compose");
    CHECK(md_surface_get(&c, id)->display_seq == 1, "next frame is seq 1");
    CHECK(md_apply_pending_commits(&c) == 1, "apply second pending");
    CHECK(md_compose(&c) == 1, "compose second");
    CHECK(md_surface_get(&c, id)->display_seq == 2, "then seq 2");
    CHECK(md_surface_commit(&c, id, 3, 0, 2, 0, 0) == MD_OK,
          "commit accepted after pending drained");
    CHECK(md_apply_pending_commits(&c) == 1, "apply third pending");
    CHECK(md_compose(&c) == 1, "compose third");
    CHECK(md_surface_get(&c, id)->display_seq == 3, "then seq 3");
    {
        uint32_t fence = 0;
        CHECK(md_frame_done(&c, id, 3, &fence) == MD_OK && fence != 0,
              "frame done release fence");
        CHECK(md_surface_get(&c, id)->release_seq == 3, "release seq");
    }

    /* Курсор: damage при перемещении, рисуется поверх окна. */
    md_cursor_init(&c.cursor);
    md_cursor_set_visible(&c, 1);
    md_damage_reset(&c);
    md_cursor_set_position(&c, 4, 4);
    CHECK(md_damage_count(&c) >= 1, "cursor move adds damage");
    CHECK(md_compose(&c) == 1, "compose with cursor");
    CHECK((g_fb[4 * 128 + 4] & 0xFFFFFFu) == 0xF2F2F2u,
          "cursor pixel drawn");
    /* Перемещение курсора: damage старой и новой позиции, старая область
     * перерисовывается фоном/окном, новая содержит курсор. */
    md_damage_reset(&c);
    md_cursor_set_position(&c, 80, 80);
    CHECK(md_damage_count(&c) >= 2u, "cursor move damages old and new");
    CHECK(md_compose(&c) == 1, "compose moved cursor");
    CHECK((g_fb[4 * 128 + 4] & 0xFFFFFFu) != 0xF2F2F2u,
          "old cursor location cleared");
    CHECK((g_fb[80 * 128 + 80] & 0xFFFFFFu) == 0xF2F2F2u,
          "cursor pixel drawn at new position");
    /* L1.2: фон под полностью непрозрачным окном не очищается (occlusion
     * culling), поэтому проверяем pixels_cleared на открытом участке. */
    md_damage_reset(&c);
    md_damage_add(&c, (md_rect_t){100, 100, 8, 8});
    CHECK(md_compose(&c) == 1, "compose desktop damage");
    /* 9.1.2: расширенные счётчики производительности. */
    CHECK(c.commits == 3u, "commit counter");
    CHECK(c.frames_dropped == 1u, "dropped frame counter");
    CHECK(c.frames_presented >= 4u, "presented frame counter");
    CHECK(c.damage_rects > 0u && c.damage_area_px > 0u,
          "damage counters");
    CHECK(c.pixels_cleared > 0u && c.pixels_copied > 0u,
          "pixel counters");
    md_note_frame_time(&c, 1000u);
    md_note_frame_time(&c, 2000u);
    CHECK(c.frame_time_last_us == 2000u && c.frame_time_p95_us == 2000u,
          "frame time p95");
    CHECK(c.fps_x100 == 50000u, "fps_x100 derived from frame time");
    md_note_flip_latency(&c, 123u);
    CHECK(c.flip_latency_us == 123u, "flip latency counter");

    /* Ввод и implicit grab. */
    md_surface_move(&c, id, 10, 10);
    md_damage_reset(&c);
    md_pointer_move(&c, 12, 13, 0, &ev);
    CHECK(ev.target_surface_id == id && ev.local_x == 2 && ev.local_y == 3,
          "pointer local coords");
    CHECK(md_pointer_button(&c, 1, 1, &ev) == MD_OK &&
          md_grab_surface(&c) == id && ev.target_surface_id == id,
          "button press grabs surface");
    md_pointer_move(&c, 90, 90, 1, &ev);
    CHECK(ev.target_surface_id == id && ev.local_x == 80 && ev.local_y == 80,
          "motion still delivered to grabbed surface");
    CHECK(md_pointer_wheel(&c, -1, &ev) == MD_OK &&
          ev.target_surface_id == id && ev.type == MD_INPUT_WHEEL &&
          ev.value == -1, "wheel to grabbed surface");
    CHECK(md_pointer_button(&c, 1, 0, &ev) == MD_OK &&
          md_grab_surface(&c) == 0 && ev.target_surface_id == id,
          "release ends implicit grab");
    md_pointer_move(&c, 0, 0, 0, &ev);
    CHECK(ev.target_surface_id == 0, "motion outside surfaces targets none");

    /* Resize / minimize / SurfaceLost (process exit). */
    md_damage_reset(&c);
    CHECK(md_surface_resize(&c, id, 50, 40) == MD_OK &&
          md_surface_get(&c, id)->width == 50, "resize");
    CHECK(md_damage_count(&c) >= 1, "resize damage");
    CHECK(md_surface_minimize(&c, id, 1) == MD_OK &&
          md_surface_get(&c, id)->minimized == 1, "minimize");
    CHECK(md_surface_at(&c, 12, 13) == 0, "minimized not hit-testable");
    CHECK(md_surface_minimize(&c, id, 0) == MD_OK, "restore");
    CHECK(md_process_exit(&c, 7) == 1 && !md_surface_exists(&c, id),
          "process exit frees surfaces");
    return 0;
}

static int test_modeset(void)
{
    md_compositor_t c;
    uint32_t id = 0;
    uint32_t fb2[64 * 64];
    md_buffer_t b;
    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFF00FF00u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 1, 32, 32, 0, MD_FMT_RGB, &id) == MD_OK,
          "create");
    memset(&b, 0, sizeof(b));
    b.pixels = g_px0; b.width = 32; b.height = 32; b.pitch = 128;
    b.format = MD_FMT_RGB; b.size = 4096;
    CHECK(attach_commit(&c, id, &b, 1, 0, 0) == MD_OK, "commit");
    CHECK(md_apply_pending_commits(&c) == 1, "apply old mode");
    CHECK(md_compose(&c) == 1, "compose old mode");
    CHECK(md_modeset_prepare(&c, 64, 64, 64 * 4, MD_FMT_RGB, fb2) == MD_OK,
          "modeset prepare");
    CHECK(md_modeset_pending(&c) == 1, "pending");
    CHECK(md_modeset_commit(&c) == MD_OK && c.width == 64 && c.height == 64 &&
          c.fb == fb2, "modeset commit swaps fb");
    CHECK(md_damage_full(&c) == 1, "modeset invalidates full frame");
    CHECK(md_compose(&c) == 1, "compose new mode");
    CHECK(fb2[0] != 0 || (fb2[32 * 64 + 32] & 0xFFFFFFu) == 0x00FF00u,
          "new fb composed");
    CHECK(md_modeset_prepare(&c, 80, 60, 320, MD_FMT_RGB, fb2) == MD_OK,
          "second prepare");
    md_modeset_release(&c);
    CHECK(!md_modeset_pending(&c), "release cancels pending");
    CHECK(md_selftest(0, 0) == 0, "core selftest");
    return 0;
}


static int test_ipc_codec(void)
{
    md_ipc_msg_t m, out;
    uint8_t buf[MD_IPC_MAX_WIRE];
    unsigned len;
    memset(&m, 0, sizeof(m));
    m.magic = MD_IPC_MAGIC;
    m.kind = MD_IPC_KIND_REQ;
    m.op = MD_OP_COMMIT;
    m.pid = 42;
    m.seq = 7;
    m.status = -3;
    m.generation = 0x12345678u;
    m.damage_count = 1u;
    m.damage[0][0] = -2; m.damage[0][1] = 3;
    m.damage[0][2] = 10; m.damage[0][3] = 11;
    m.v[0] = 5; m.v[1] = 2; m.v[2] = 9; m.v[3] = 1; m.v[4] = 0x00100010u;
    len = md_ipc_encode(&m, buf, sizeof(buf));
    CHECK(len == MD_IPC_WIRE_SIZE + MD_IPC_DAMAGE_WIRE, "ipc encode");
    CHECK(md_ipc_decode(buf, len, &out) == 0, "ipc decode");
    CHECK(out.magic == MD_IPC_MAGIC && out.kind == MD_IPC_KIND_REQ &&
          out.op == MD_OP_COMMIT && out.pid == 42 && out.seq == 7 &&
          out.status == -3 && out.generation == 0x12345678u &&
          out.damage_count == 1u && out.damage[0][0] == -2 &&
          out.v[0] == 5 && out.v[4] == 0x00100010u,
          "ipc roundtrip fields");
    buf[0] ^= 0xFFu;
    CHECK(md_ipc_decode(buf, len, &out) != 0, "bad ipc magic rejected");
    CHECK(md_ipc_encode(&m, buf, 10) == 0, "short ipc buffer rejected");
    m.magic = 1234;
    CHECK(md_ipc_encode(&m, buf, sizeof(buf)) == 0, "bad magic encode");
    return 0;
}

static int test_policy_acl_lifecycle(void)
{
    md_compositor_t c;
    md_buffer_t b;
    uint32_t a = 0, b_id = 0, lost[MD_MAX_SURFACES];
    uint32_t lost_count = 0;

    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFF112233u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    md_set_generation(&c, 0xABC00001u);
    CHECK(md_generation(&c) == 0xABC00001u, "set generation");
    CHECK(md_policy_generation_allowed(MD_OP_PING, 0, 0xABC00001u),
          "ping allowed with zero gen");
    CHECK(md_policy_generation_allowed(MD_OP_GET_INFO, 0, 0xABC00001u),
          "info allowed with zero gen");
    CHECK(!md_policy_generation_allowed(MD_OP_COMMIT, 0, 0xABC00001u),
          "commit requires generation");
    CHECK(!md_policy_generation_allowed(MD_OP_COMMIT, 0xABC00000u, 0xABC00001u),
          "old generation rejected");
    CHECK(md_policy_generation_allowed(MD_OP_COMMIT, 0xABC00001u, 0xABC00001u),
          "current generation accepted");
    CHECK(md_surface_create(&c, 11, 32, 32, 0, MD_FMT_RGB, &a) == MD_OK,
          "create owner A");
    CHECK(md_surface_create(&c, 12, 32, 32, 0, MD_FMT_RGB, &b_id) == MD_OK,
          "create owner B");
    CHECK(md_policy_authorize(&c, 11, MD_OP_COMMIT, a, 11) == MD_OK,
          "owner commit allowed");
    CHECK(md_policy_authorize(&c, 12, MD_OP_COMMIT, a, 12) == MD_ERR_DENIED,
          "foreign surface commit denied");
    CHECK(md_policy_authorize(&c, 12, MD_OP_DESTROY_SURFACE, a, 12) ==
          MD_ERR_DENIED, "foreign destroy denied");
    CHECK(md_policy_authorize(&c, 12, MD_OP_COMMIT, a, 11) == MD_ERR_DENIED,
          "spoofed pid denied");
    {
        static const uint16_t ops[] = {
            MD_OP_DESTROY_SURFACE, MD_OP_ATTACH_MEM, MD_OP_COMMIT,
            MD_OP_FRAME_DONE, MD_OP_FENCE_WAIT, MD_OP_FOCUS, MD_OP_MOVE,
            MD_OP_RESIZE, MD_OP_MINIMIZE, MD_OP_RAISE, MD_OP_LOWER,
            MD_OP_SET_TITLE
        };
        uint32_t oi;
        for (oi = 0u; oi < sizeof(ops) / sizeof(ops[0]); oi++)
            CHECK(md_policy_authorize(&c, 12, ops[oi], a, 12) ==
                  MD_ERR_DENIED, "foreign operation denied");
    }
    CHECK(md_policy_authorize(&c, 12, MD_OP_PING, 0, 12) == MD_OK,
          "public ping allowed");
    CHECK(md_policy_authorize(&c, 12, MD_OP_COMMIT, 999, 12) ==
          MD_ERR_NOT_FOUND, "missing surface rejected");
    memset(&b, 0, sizeof(b));
    b.pixels = g_px0; b.width = 32; b.height = 32; b.pitch = 128;
    b.format = MD_FMT_RGB; b.size = 4096;
    CHECK(attach_commit(&c, a, &b, 1, 0, 0) == MD_OK, "owner commit works");
    CHECK(md_process_exit_ex(&c, 11, lost, MD_MAX_SURFACES, &lost_count) == 1 &&
          lost_count == 1 && lost[0] == a && !md_surface_exists(&c, a),
          "process exit reports lost surface");
    CHECK(md_evicted_surfaces(&c) == 1u, "evicted surface counter");
    CHECK(md_surface_exists(&c, b_id), "other owner surface survives");
    CHECK(md_process_exit_ex(&c, 12, lost, MD_MAX_SURFACES, &lost_count) == 1 &&
          lost_count == 1 && lost[0] == b_id,
          "second owner cleanup");
    return 0;
}

static int test_policy_rights_and_validation(void)
{
    md_compositor_t c;
    uint32_t id = 0;
    md_ipc_msg_t m;

    memset(g_fb, 0, sizeof(g_fb));
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    md_set_generation(&c, 0xABC00002u);
    CHECK(md_surface_create(&c, 21, 32, 32, 0, MD_FMT_RGB, &id) == MD_OK,
          "create rights surface");
    CHECK(md_policy_authorize(&c, 21, MD_OP_SET_TITLE, id, 21) == MD_OK,
          "set title allowed with all rights");
    CHECK(md_policy_authorize(&c, 21, MD_OP_FENCE_SIGNAL, 0x55u, 21) == MD_OK,
          "fence signal allowed for client");
    CHECK(md_policy_generation_allowed(MD_OP_GET_STATS, 0, 0xABC00002u),
          "stats allowed with any generation");
    md_surface_get(&c, id)->rights = MD_RIGHT_READ;
    CHECK(md_policy_authorize(&c, 21, MD_OP_FENCE_WAIT, id, 21) == MD_OK,
          "read right allows fence wait");
    CHECK(md_policy_authorize(&c, 21, MD_OP_COMMIT, id, 21) == MD_ERR_DENIED,
          "write right required for commit");
    CHECK(md_policy_authorize(&c, 21, MD_OP_FRAME_DONE, id, 21) ==
          MD_ERR_DENIED, "display right required for frame_done");
    md_surface_get(&c, id)->rights = MD_RIGHT_WRITE;
    CHECK(md_policy_authorize(&c, 21, MD_OP_COMMIT, id, 21) == MD_OK,
          "write right allows commit");
    md_surface_get(&c, id)->rights = MD_RIGHT_ALL;

    memset(&m, 0, sizeof(m));
    m.magic = MD_IPC_MAGIC;
    m.kind = MD_IPC_KIND_REQ;
    m.op = MD_OP_CREATE_SURFACE;
    m.pid = 21;
    m.generation = 0xABC00002u;
    m.v[0] = 0; m.v[1] = 32; m.v[2] = 0; m.v[3] = 0;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "zero width rejected");
    m.v[0] = 8193;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "too wide rejected");
    m.v[0] = 32; m.v[2] = 0x80000000u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "unknown surface flags rejected");
    m.v[2] = 0; m.v[3] = MD_FMT_ARGB + 1u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "unknown format rejected");
    m.op = MD_OP_COMMIT;
    m.v[0] = id; m.v[1] = 1; m.v[3] = MD_MAX_BUFFERS;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "buffer index out of range rejected");
    m.v[3] = 0; m.damage_count = MD_IPC_MAX_DAMAGE + 1u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "too many damage rects rejected");
    m.damage_count = 1u;
    m.damage[0][0] = 0x7FFFFFF0; m.damage[0][1] = 0;
    m.damage[0][2] = 100; m.damage[0][3] = 1;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "damage x+w overflow rejected");
    m.damage[0][0] = 0; m.damage[0][1] = 0;
    m.damage[0][2] = 10; m.damage[0][3] = 10;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "valid commit accepted");
    /* 9.6.3: горячий COMMIT с NO_REPLY — допустимый one-way запрос. */
    m.flags = MD_FLAG_NO_REPLY;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "no-reply flag accepted for commit");
    CHECK(md_policy_check_request(&c, 21, &m) == MD_OK,
          "one-way commit passes full policy check");
    m.flags = 1u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "unknown protocol flags rejected");
    m.flags = MD_FLAG_NO_REPLY | 1u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "unknown bits along with no-reply rejected");
    m.flags = 0u;
    m.magic = 0u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "bad protocol magic rejected");

    {
        uint32_t ids[MD_MAX_SURFACES_PER_CLIENT];
        uint32_t k;
        for (k = 0u; k < MD_MAX_SURFACES_PER_CLIENT; k++) {
            CHECK(md_surface_create(&c, 22, 16, 16, 0, MD_FMT_RGB,
                                    &ids[k]) == MD_OK,
                  "per-client surface quota create");
        }
        CHECK(md_surface_create(&c, 22, 16, 16, 0, MD_FMT_RGB,
                                &id) == MD_ERR_NO_RESOURCES,
              "per-client surface quota exceeded");
        for (k = 0u; k < MD_MAX_SURFACES_PER_CLIENT; k++)
            CHECK(md_surface_destroy(&c, ids[k]) == MD_OK,
                  "quota cleanup");
    }

    /* Разделение Wayland-ролей: новые WM-операции и их валидация. */
    memset(&m, 0, sizeof(m));
    m.magic = MD_IPC_MAGIC;
    m.kind = MD_IPC_KIND_REQ;
    m.pid = 21;
    m.generation = 0xABC00002u;
    m.op = MD_OP_WM_MINIMIZE;
    m.v[0] = id;
    m.v[1] = 1u;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "wm minimize validate");
    m.v[1] = 2u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "wm minimize mode reject");
    m.op = MD_OP_WM_MAXIMIZE;
    m.v[1] = 2u;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "wm maximize validate");
    m.v[1] = 3u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "wm maximize mode reject");
    m.op = MD_OP_WM_CONFIGURE;
    m.v[0] = id;
    m.v[1] = 10u;
    m.v[2] = 20u;
    m.v[3] = 32u;
    m.v[4] = 32u;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "wm configure validate");
    m.v[3] = 0u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "wm configure size reject");
    m.v[3] = 32u;
    m.v[4] = 8193u;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "wm configure too high reject");
    m.op = MD_OP_WM_BEGIN_RESIZE;
    m.v[0] = id;
    m.v[1] = MD_HIT_RESIZE_E;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "wm begin resize validate");
    m.v[1] = MD_HIT_CONTENT;
    CHECK(md_policy_validate_request(&m) == MD_ERR_INVALID,
          "wm resize edge reject");
    m.op = MD_OP_WM_METRICS;
    CHECK(md_policy_validate_request(&m) == MD_OK,
          "wm metrics validate");
    CHECK(md_policy_authorize(&c, 30, MD_OP_WM_ATTACH, 0, 30) == MD_OK &&
          md_policy_authorize(&c, 30, MD_OP_WM_CONFIGURE, 0, 30) == MD_OK &&
          md_policy_authorize(&c, 30, MD_OP_WM_BEGIN_MOVE, 0, 30) == MD_OK,
          "wm protocol ops authorized");
    return 0;
}

static int test_generation_restart_collision(void)
{
    md_compositor_t oldc, newc;
    md_ipc_msg_t m;
    uint32_t old_id = 0, new_id = 0;

    md_init(&oldc, 64, 64, 64 * 4, MD_FMT_RGB, g_fb);
    md_set_generation(&oldc, 0x11110001u);
    CHECK(md_surface_create(&oldc, 7, 16, 16, 0, MD_FMT_RGB, &old_id) ==
          MD_OK, "old generation surface");
    md_init(&newc, 64, 64, 64 * 4, MD_FMT_RGB, g_fb);
    md_set_generation(&newc, 0x22220002u);
    CHECK(md_surface_create(&newc, 7, 16, 16, 0, MD_FMT_RGB, &new_id) ==
          MD_OK, "new generation surface");
    CHECK(old_id == new_id, "restart reuses numeric surface id");

    memset(&m, 0, sizeof(m));
    m.magic = MD_IPC_MAGIC;
    m.kind = MD_IPC_KIND_REQ;
    m.op = MD_OP_COMMIT;
    m.pid = 7;
    m.generation = 0x11110001u;
    m.v[0] = new_id;
    m.v[1] = 1u;
    m.v[2] = 0u;
    m.v[3] = 0u;
    CHECK(md_policy_check_request(&newc, 7, &m) == MD_ERR_STALE_GEN,
          "old generation rejected despite same numeric id");
    m.generation = 0x22220002u;
    CHECK(md_policy_check_request(&newc, 7, &m) == MD_OK,
          "new generation accepted");
    m.pid = 8;
    CHECK(md_policy_check_request(&newc, 8, &m) == MD_ERR_DENIED,
          "claimed pid mismatch rejected in check_request");
    m.pid = 7;
    m.magic = 0u;
    CHECK(md_policy_check_request(&newc, 7, &m) == MD_ERR_INVALID,
          "invalid magic rejected in check_request");
    return 0;
}

static int test_policy_fuzz_invalid_sequences(void)
{
    uint32_t seed = 0xC0FFEE01u;
    unsigned i;
    for (i = 0u; i < 512u; i++) {
        md_ipc_msg_t m;
        uint8_t buf[MD_IPC_MAX_WIRE + 8u];
        int st;
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        memset(&m, 0, sizeof(m));
        memset(buf, 0, sizeof(buf));
        m.magic = (seed & 7u) ? MD_IPC_MAGIC : (seed ^ 0x1234u);
        m.kind = (uint16_t)(seed & 3u);
        m.op = (uint16_t)(seed >> 4);
        m.pid = (int32_t)(seed >> 8);
        m.generation = seed * 2654435761u;
        m.flags = (seed >> 3) & 0xFFu;
        m.damage_count = (seed >> 11) & 0x1Fu;
        m.v[0] = seed ^ 0xA5A5A5A5u;
        m.v[1] = (seed << 1) | 1u;
        m.v[2] = (seed << 2) | 3u;
        m.v[3] = (seed << 3) | 7u;
        m.damage[0][0] = (int32_t)seed;
        m.damage[0][1] = (int32_t)(seed ^ 0xFFFFu);
        m.damage[0][2] = (int32_t)(seed >> 7);
        m.damage[0][3] = (int32_t)(seed >> 9);
        st = md_policy_validate_request(&m);
        CHECK(st == MD_OK || st == MD_ERR_INVALID ||
              st == MD_ERR_UNSUPPORTED,
              "fuzz validator returns bounded status");
        (void)md_ipc_encode(&m, buf, sizeof(buf));
        (void)md_ipc_decode(buf, (unsigned)(i % sizeof(buf)), &m);
    }
    return 0;
}

static int test_swapchain_fences_age_damage(void)
{
    md_compositor_t c;
    md_buffer_t b0, b1, b2;
    md_rect_t dmg;
    uint32_t id = 0;

    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFF112233u);
    fill_px(g_px1, 32, 32, 0xFF445566u);
    fill_px(g_px2, 32, 32, 0xFF778899u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 31, 32, 32, 0, MD_FMT_RGB, &id) == MD_OK,
          "swapchain create");
    memset(&b0, 0, sizeof(b0));
    b0.pixels = g_px0; b0.width = 32; b0.height = 32; b0.pitch = 128;
    b0.format = MD_FMT_RGB; b0.size = 4096; b0.mem_id = 1;
    b1 = b0; b1.pixels = g_px1; b1.mem_id = 2;
    b2 = b0; b2.pixels = g_px2; b2.mem_id = 3;
    CHECK(md_surface_attach_buffer(&c, id, &b0) == 0 &&
          md_surface_attach_buffer(&c, id, &b1) == 1 &&
          md_surface_attach_buffer(&c, id, &b2) == 2,
          "attach 3 swapchain buffers");

    CHECK(md_surface_commit(&c, id, 1, 0x55u, 0, 0, 0) ==
          MD_ERR_BUSY, "unsignaled acquire fence rejected");
    CHECK(md_dropped_commits(&c) == 1u, "busy commit counted");
    md_fence_signal(&c, 0x55u);
    CHECK(md_fence_signaled(&c, 0x55u), "fence signaled");
    CHECK(md_surface_commit(&c, id, 1, 0x55u, 0, 0, 0) == MD_OK,
          "commit with issued fence");
    CHECK(md_surface_request_frame(&c, id) == MD_OK &&
          md_surface_get(&c, id)->frame_callback_count == 1u,
          "frame callback requested");
    CHECK(md_apply_pending_commits(&c) == 1, "apply frame 1");
    CHECK(md_buffer_age(&c, id, 0) == 1u && md_buffer_age(&c, id, 1) == 0u,
          "buffer age first use");
    CHECK(md_surface_commit(&c, id, 2, 0u, 1, 0, 0) == MD_OK,
          "commit buffer 1");
    CHECK(md_apply_pending_commits(&c) == 1, "apply frame 2");
    CHECK(md_buffer_age(&c, id, 0) == 2u &&
          md_buffer_age(&c, id, 1) == 1u &&
          md_buffer_age(&c, id, 2) == 0u, "buffer ages after frame 2");
    CHECK(md_surface_commit(&c, id, 3, 0u, 2, 0, 0) == MD_OK,
          "commit buffer 2");
    CHECK(md_apply_pending_commits(&c) == 1, "apply frame 3");
    CHECK(md_buffer_age(&c, id, 0) == 3u &&
          md_buffer_age(&c, id, 1) == 2u &&
          md_buffer_age(&c, id, 2) == 1u, "buffer ages after frame 3");
    CHECK(md_compose(&c) == 1, "compose full baseline");
    md_damage_reset(&c);
    dmg = (md_rect_t){0, 0, 4, 4};
    CHECK(md_surface_commit(&c, id, 4, 0u, 0, &dmg, 1) == MD_OK,
          "commit partial damage frame");
    CHECK(md_apply_pending_commits(&c) == 1, "apply partial frame");
    g_fb[100 * 128 + 100] = 0x00ABCDEFu;
    CHECK(md_compose(&c) == 1, "partial compose");
    CHECK((g_fb[100 * 128 + 100] & 0xFFFFFFu) == 0xABCDEFu,
          "partial compose leaves outside pixel intact");
    CHECK(c.last_compose_rects == 1u, "partial compose one rect");

    md_damage_reset(&c);
    md_damage_add(&c, (md_rect_t){0, 0, 4, 4});
    md_damage_add(&c, (md_rect_t){20, 20, 4, 4});
    CHECK(md_damage_union(&c) == MD_OK && md_damage_count(&c) == 2u,
          "damage union keeps disjoint rects");
    return 0;
}

static int test_partial_occlusion_title_resize(void)
{
    md_compositor_t c;
    md_buffer_t b0, b1, b2;
    md_rect_t dmg;
    uint32_t a = 0, b = 0;
    char long_title[40];
    unsigned i;

    memset(g_fb, 0x5A, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFFFF0000u);
    fill_px(g_px1, 32, 32, 0xFF0000FFu);
    fill_px(g_px2, 16, 12, 0xFF00CC00u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    md_set_background(&c, 0x00112233u);
    CHECK(md_compose(&c) == 1, "initial full compose");
    md_damage_reset(&c);
    CHECK(md_surface_create(&c, 41, 32, 32, 0, MD_FMT_RGB, &a) == MD_OK,
          "create partial surface");
    memset(&b0, 0, sizeof(b0));
    b0.pixels = g_px0; b0.width = 32; b0.height = 32; b0.pitch = 128;
    b0.format = MD_FMT_RGB; b0.size = 4096; b0.mem_id = 10;
    CHECK(attach_commit(&c, a, &b0, 1u, 0, 0u) == MD_OK,
          "first full commit");
    CHECK(md_apply_pending_commits(&c) == 1, "apply first frame");
    CHECK(md_damage_full(&c) == 0 && md_damage_count(&c) == 1,
          "first frame is surface rect");
    CHECK(md_compose(&c) == 1, "compose first frame");

    md_damage_reset(&c);
    g_px0[2 * 32 + 2] = 0xFF00FF00u;
    dmg = (md_rect_t){0, 0, 8, 8};
    CHECK(md_surface_commit(&c, a, 2u, 0u, 0u, &dmg, 1u) == MD_OK,
          "partial commit");
    CHECK(md_damage_count(&c) == 0,
          "commit does not add damage to compositor");
    CHECK(md_apply_pending_commits(&c) == 1, "apply partial frame");
    CHECK(md_damage_full(&c) == 0 && md_damage_count(&c) == 1,
          "partial damage applied");
    CHECK(md_damage_get(&c, 0u, &dmg) == MD_OK && dmg.w == 8 && dmg.h == 8,
          "partial damage kept small");
    g_fb[100 * 128 + 100] = 0x00123456u;
    CHECK(md_compose(&c) == 1, "compose partial frame");
    CHECK((g_fb[100 * 128 + 100] & 0xFFFFFFu) == 0x123456u,
          "outside partial damage untouched");
    CHECK((g_fb[2 * 128 + 2] & 0xFFFFFFu) == 0x00FF00u,
          "damaged pixel updated");
    CHECK(c.last_compose_rects == 1u && c.last_compose_area == 64u,
          "partial compose area is small");

    CHECK(md_surface_create(&c, 42, 16, 16, 0, MD_FMT_RGB, &b) == MD_OK,
          "create opaque cover surface");
    memset(&b1, 0, sizeof(b1));
    b1.pixels = g_px1; b1.width = 16; b1.height = 16; b1.pitch = 64;
    b1.format = MD_FMT_RGB; b1.size = 1024; b1.mem_id = 11;
    CHECK(md_surface_move(&c, b, 0, 0) == MD_OK, "move cover");
    CHECK(attach_commit(&c, b, &b1, 1u, 0, 0u) == MD_OK, "commit cover");
    CHECK(md_apply_pending_commits(&c) == 1, "apply cover");
    CHECK(md_compose(&c) == 1, "compose cover");
    md_damage_reset(&c);
    g_px0[1 * 32 + 1] = 0xFFFF00FFu;
    dmg = (md_rect_t){0, 0, 4, 4};
    CHECK(md_surface_commit(&c, a, 3u, 0u, 0u, &dmg, 1u) == MD_OK,
          "commit under opaque cover");
    CHECK(md_apply_pending_commits(&c) == 1, "apply under cover");
    CHECK(md_compose(&c) == 1, "compose under cover");
    CHECK((g_fb[1 * 128 + 1] & 0xFFFFFFu) == 0x0000FFu,
          "occlusion keeps top opaque pixel");
    CHECK((g_fb[1 * 128 + 1] & 0xFFFFFFu) != 0x112233u,
          "background clear skipped under opaque cover");

    CHECK(md_surface_set_title(&c, a, "swapchain-test") == MD_OK,
          "set title");
    CHECK(strcmp(md_surface_title(&c, a), "swapchain-test") == 0,
          "title stored for decoration/panel");
    for (i = 0u; i < 39u; i++)
        long_title[i] = 'x';
    long_title[39] = '\0';
    CHECK(md_surface_set_title(&c, a, long_title) == MD_OK,
          "set long title");
    CHECK(strlen(md_surface_title(&c, a)) == 31u, "long title truncated");
    CHECK(md_surface_set_title(&c, 999u, "x") == MD_ERR_NOT_FOUND,
          "title on missing surface rejected");

    CHECK(md_surface_destroy(&c, b) == MD_OK, "destroy cover");
    md_damage_reset(&c);
    CHECK(md_surface_resize(&c, a, 16, 12) == MD_OK, "resize surface");
    CHECK(md_surface_get(&c, a)->buffer_count == 0u &&
          md_surface_get(&c, a)->display_seq == 0u,
          "resize clears old buffers and frame seq");
    CHECK(md_damage_count(&c) >= 1u, "resize adds old/new damage");
    CHECK(md_surface_commit(&c, a, 4u, 0u, 0u, 0, 0u) == MD_ERR_INVALID,
          "commit reuses no old buffer after resize");
    memset(&b2, 0, sizeof(b2));
    b2.pixels = g_px2; b2.width = 16; b2.height = 12; b2.pitch = 64;
    b2.format = MD_FMT_RGB; b2.size = 768; b2.mem_id = 12;
    CHECK(attach_commit(&c, a, &b2, 4u, 0, 0u) == MD_OK,
          "commit new-size buffer");
    CHECK(md_apply_pending_commits(&c) == 1, "apply resized frame");
    CHECK(md_compose(&c) == 1, "compose resized frame");
    CHECK((g_fb[0] & 0xFFFFFFu) == 0x00CC00u, "resized buffer pixel");
    CHECK((g_fb[20 * 128 + 20] & 0xFFFFFFu) == 0x112233u,
          "old area restored to background");
    return 0;
}

static int test_input_cursor_wm_84(void)
{
    md_compositor_t c;
    md_input_event_t e1, e2;
    md_rect_t r, outer;
    uint32_t a = 0, b = 0, d = 0, e = 0, sid = 0;
    uint32_t cp = 0, mods = 0;
    int part = 0;
    uint32_t pix[4] = {0xFFFF0000u, 0x8000FF00u, 0x00000000u, 0xFF0000FFu};

    memset(g_fb, 0, sizeof(g_fb));
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    md_set_shell_ui(&c, 1);

    /* 8.4.1: REL-дельты до/после движения, ABS-валидация, захват. */
    CHECK(md_pointer_move_abs(&c, 20, 30, 0u, &e1) == MD_OK &&
          e1.type == MD_INPUT_ABS && e1.value == 20 && e1.abs_x == 20 &&
          e1.abs_y == 30 && e1.local_x == 20 && e1.local_y == 30,
          "absolute pointer move within bounds");
    CHECK(md_pointer_move2(&c, 26, 38, 0u, &e1, &e2) == MD_OK &&
          e1.type == MD_INPUT_REL && e1.code == 0u && e1.value == 6 &&
          e1.rel_dx == 6 && e1.rel_dy == 8 &&
          e2.code == 1u && e2.value == 8 && e2.rel_dx == 6 &&
          e2.rel_dy == 8, "positive relative pointer delta");
    CHECK(md_pointer_move2(&c, 15, 25, 0u, &e1, &e2) == MD_OK &&
          e1.value == -11 && e2.value == -13 &&
          e1.rel_dx == -11 && e1.rel_dy == -13,
          "negative relative pointer delta");
    CHECK(md_pointer_move_abs(&c, -1, 0, 0u, &e1) == MD_ERR_INVALID &&
          md_pointer_move_abs(&c, 128, 0, 0u, &e1) == MD_ERR_INVALID &&
          md_pointer_move_abs(&c, 0, 128, 0u, &e1) == MD_ERR_INVALID,
          "absolute pointer bounds validation");
    CHECK(md_surface_create(&c, 1, 40, 40, MD_SURF_FOCUSABLE,
                            MD_FMT_RGB, &a) == MD_OK &&
          md_surface_move(&c, a, 10, 10) == MD_OK,
          "create focusable surface");
    CHECK(md_pointer_move_abs(&c, 12, 14, 0u, &e1) == MD_OK &&
          e1.target_surface_id == a && e1.local_x == 2 && e1.local_y == 4,
          "ABS local coordinates target surface");
    CHECK(md_pointer_button(&c, 1u, 1, &e1) == MD_OK &&
          md_grab_surface(&c) == a && e1.type == MD_INPUT_BUTTON &&
          e1.code == 1u && e1.pressed == 1 && e1.target_surface_id == a,
          "button press implicit grab");
    CHECK(md_pointer_move2(&c, 100, 100, 1u, &e1, &e2) == MD_OK &&
          e1.target_surface_id == a && e1.local_x == 90 && e1.local_y == 90,
          "motion delivered to implicitly grabbed surface");
    CHECK(md_surface_create(&c, 2, 30, 30, MD_SURF_FOCUSABLE,
                            MD_FMT_RGB, &b) == MD_OK &&
          md_surface_move(&c, b, 70, 70) == MD_OK,
          "create second surface for explicit grab");
    CHECK(md_grab_pointer(&c, b) == MD_OK && md_pointer_grab(&c) == b,
          "explicit pointer grab");
    CHECK(md_pointer_move2(&c, 20, 20, 1u, &e1, &e2) == MD_OK &&
          e1.target_surface_id == b,
          "motion redirected by explicit pointer grab");
    md_ungrab_pointer(&c);
    CHECK(md_pointer_button(&c, 1u, 0, &e1) == MD_OK &&
          md_grab_surface(&c) == 0u, "button release clears implicit grab");

    /* 8.4.2: keymap US/РУС, press/release, TEXT UTF-8, AltGr dead keys,
     * отдельный захват клавиатуры и монотонная метка времени. */
    CHECK(md_keymap_translate(30u, 0u, MD_KEY_LAYOUT_US, &cp, &mods) &&
          cp == 'a', "US keymap lower");
    CHECK(md_keymap_translate(30u, MD_MOD_SHIFT, MD_KEY_LAYOUT_US,
                              &cp, &mods) && cp == 'A', "US keymap shift");
    CHECK(md_keymap_translate(30u, MD_MOD_CAPS, MD_KEY_LAYOUT_US,
                              &cp, &mods) && cp == 'A', "US keymap caps");
    CHECK(md_keymap_translate(35u, 0u, MD_KEY_LAYOUT_US, &cp, &mods) &&
          cp == 'h', "US keymap QWERTY H");
    CHECK(md_keymap_translate(31u, 0u, MD_KEY_LAYOUT_US, &cp, &mods) &&
          cp == 's', "US keymap QWERTY S");
    CHECK(md_keymap_translate(44u, 0u, MD_KEY_LAYOUT_US, &cp, &mods) &&
          cp == 'z' && md_keymap_translate(49u, 0u, MD_KEY_LAYOUT_US,
          &cp, &mods) && cp == 'n', "US keymap QWERTY Z/N");
    CHECK(md_keymap_translate(30u, 0u, MD_KEY_LAYOUT_RU, &cp, &mods) &&
          cp == 0x0444u, "RU keymap lower");
    CHECK(md_keymap_translate(30u, MD_MOD_SHIFT, MD_KEY_LAYOUT_RU,
                              &cp, &mods) && cp == 0x0424u, "RU keymap upper");
    CHECK(md_keymap_translate(12u, MD_MOD_SHIFT, MD_KEY_LAYOUT_US,
                              &cp, &mods) && cp == '_', "US punctuation shift");
    md_set_keyboard_layout(&c, MD_KEY_LAYOUT_US);
    CHECK(md_focus(&c, a) == MD_OK, "focus A for key events");
    md_set_input_time(&c, 123456789ull);
    CHECK(md_key_event_ex(&c, 30u, 0u, 1, 0, &e1, &e2) == MD_OK &&
          e1.type == MD_INPUT_KEY && e1.target_surface_id == a &&
          e1.code == 30u && e1.pressed == 1 && e1.repeat == 0u &&
          (e1.value & MD_KEY_PRESSED) != 0 && e1.ts_ns == 123456789ull &&
          e2.type == MD_INPUT_TEXT && e2.codepoint == 'a' &&
          e2.text_len == 1u && e2.text[0] == 'a',
          "KEY press + TEXT US");
    CHECK(md_key_event_ex(&c, 30u, 0u, 0, 0, &e1, &e2) == MD_OK &&
          e1.pressed == 0 && (e1.value & MD_KEY_PRESSED) == 0 &&
          e2.text_len == 0u, "KEY release");
    CHECK(md_key_event_ex(&c, 30u, 0u, 1, 1, &e1, &e2) == MD_OK &&
          e1.repeat == 1u && (e1.value & MD_KEY_REPEAT) != 0,
          "KEY autorepeat flag");
    md_set_keyboard_layout(&c, MD_KEY_LAYOUT_RU);
    CHECK(md_key_event_ex(&c, 30u, 0u, 1, 0, &e1, &e2) == MD_OK &&
          e2.codepoint == 0x0444u && e2.text_len == 2u &&
          (unsigned char)e2.text[0] == 0xD1u &&
          (unsigned char)e2.text[1] == 0x84u, "RU TEXT UTF-8");
    md_set_keyboard_layout(&c, MD_KEY_LAYOUT_US);
    CHECK(md_key_event_ex(&c, 41u, MD_MOD_ALTGR, 1, 0, &e1, &e2) == MD_OK &&
          c.dead_key == 0x300u && e2.text_len == 0u,
          "AltGr dead grave armed");
    CHECK(md_key_event_ex(&c, 30u, 0u, 1, 0, &e1, &e2) == MD_OK &&
          e2.codepoint == 0xE0u && e2.text_len == 2u &&
          (unsigned char)e2.text[0] == 0xC3u &&
          (unsigned char)e2.text[1] == 0xA0u && c.dead_key == 0u,
          "dead grave combines with vowel");
    CHECK(md_grab_keyboard(&c, b) == MD_OK && md_keyboard_grab(&c) == b &&
          md_focus(&c, a) == MD_OK, "keyboard grab survives focus change");
    CHECK(md_key_event_ex(&c, 30u, 0u, 1, 0, &e1, &e2) == MD_OK &&
          e1.target_surface_id == b, "key event routed to grab owner");
    md_ungrab_keyboard(&c);
    CHECK(md_key_event_ex(&c, 30u, 0u, 1, 0, &e1, &e2) == MD_OK &&
          e1.target_surface_id == a, "key event returns to focused surface");

    /* 8.4.3: формы курсора, hot-spot, fallback и bitmap/alpha. */
    md_cursor_set_visible(&c, 1);
    md_pointer_move_abs(&c, 50, 60, 0u, &e1);
    md_cursor_set_shape(&c, MD_CURSOR_TEXT);
    md_cursor_rect(&c.cursor, &r);
    CHECK(c.cursor.shape == MD_CURSOR_TEXT && c.cursor.hot_x == 8 &&
          c.cursor.hot_y == 9 && r.x == 42 && r.y == 51 &&
          r.w == 16u && r.h == 20u, "cursor TEXT shape and hotspot");
    md_cursor_set_shape(&c, 999u);
    CHECK(c.cursor.shape == MD_CURSOR_ARROW && c.cursor.hot_x == 0,
          "cursor invalid shape falls back to arrow");
    md_cursor_set_bitmap(&c, pix, 2u, 2u, 1, 1);
    md_cursor_rect(&c.cursor, &r);
    CHECK(c.cursor.has_pixels == 1 && c.cursor.width == 2u &&
          c.cursor.height == 2u && r.w == 2u && r.h == 2u &&
          r.x == 49 && r.y == 59, "cursor RGBA bitmap and hotspot");
    md_cursor_set_bitmap(&c, 0, 0u, 0u, 0, 0);
    CHECK(c.cursor.has_pixels == 0, "cursor bitmap fallback to vector");

    /* 8.4.4: флаги окон, декорации/hit-test, maximize/minimize. */
    CHECK(md_surface_create(&c, 3, 16, 16, 0x8000u, MD_FMT_RGB, &d) ==
          MD_ERR_INVALID, "unknown surface flag rejected");
    CHECK(md_surface_create(&c, 3, 64, 48, MD_SURF_DECORATED |
                            MD_SURF_FOCUSABLE, MD_FMT_RGB, &d) == MD_OK &&
          md_surface_move(&c, d, 20, 20) == MD_OK &&
          md_surface_set_buttons(&c, d, 0u) == MD_OK,
          "create decorated window");
    md_surface_outer_rect(&c, md_surface_get(&c, d), &outer);
    CHECK(md_window_hit(&c, 60, 60, &sid, &part) == 1 &&
          sid == d && part == MD_HIT_CONTENT, "window content hit-test");
    CHECK(md_window_hit(&c, outer.x + 10, outer.y + 5, &sid, &part) == 1 &&
          sid == d && part == MD_HIT_TITLE, "window title bar hit-test");
    CHECK(md_surface_toggle_maximize(&c, d) == MD_OK &&
          md_surface_get(&c, d)->maximized == 1,
          "window maximize");
    CHECK(md_surface_toggle_maximize(&c, d) == MD_OK &&
          md_surface_get(&c, d)->maximized == 0 &&
          md_surface_get(&c, d)->width == 64u,
          "window restore from maximize");
    CHECK(md_surface_minimize(&c, d, 1) == MD_OK &&
          md_window_hit(&c, 60, 60, &sid, &part) == 0,
          "minimized window skipped by hit-test");
    CHECK(md_surface_minimize(&c, d, 0) == MD_OK, "restore minimized window");
    CHECK(md_surface_create(&c, 4, 32, 24, MD_SURF_POPUP |
                            MD_SURF_FOCUSABLE, MD_FMT_RGB, &e) == MD_OK &&
          md_surface_move(&c, e, 5, 5) == MD_OK,
          "create popup window");
    md_surface_outer_rect(&c, md_surface_get(&c, e), &outer);
    CHECK(outer.w == 32u && outer.h == 24u,
          "popup is not decorated");
    CHECK(md_window_hit(&c, 8, 8, &sid, &part) == 1 &&
          sid == e && part == MD_HIT_CONTENT, "popup hit-test");
    CHECK(md_surface_toggle_maximize(&c, e) == MD_ERR_UNSUPPORTED,
          "popup maximize unsupported");

    /* Компоновка с курсором обновляет счётчики/повреждает только область. */
    md_damage_reset(&c);
    md_cursor_set_shape(&c, MD_CURSOR_ARROW);
    md_compose(&c);
    return 0;
}


static int test_pipeline_92_direct_occlusion_accel(void)
{
    md_compositor_t c;
    uint32_t id = 0, sid = 0, id2 = 0;
    md_buffer_t b, b2;
    static uint32_t full[128 * 128];
    static uint32_t scale[16 * 16];
    static uint32_t blend[16 * 16];
    md_rect_t dmg;

    /* 9.2.1: одиночное fullscreen-окно без оверлеев → direct scanout. */
    memset(g_fb, 0, sizeof(g_fb));
    fill_px(full, 128, 128, 0xFF112233u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 31, 128, 128, MD_SURF_FULLSCREEN,
                            MD_FMT_RGB, &id) == MD_OK, "direct create");
    memset(&b, 0, sizeof(b));
    b.pixels = full; b.width = 128; b.height = 128; b.pitch = 128 * 4;
    b.format = MD_FMT_RGB; b.size = sizeof(full);
    CHECK(attach_commit(&c, id, &b, 1u, 0, 0u) == MD_OK,
          "direct commit");
    CHECK(md_apply_pending_commits(&c) == 1, "direct apply");
    md_damage_reset(&c);
    md_damage_add(&c, (md_rect_t){0, 0, 128, 128});
    CHECK(md_can_direct_scanout(&c, &sid) == 1 && sid == id,
          "direct eligibility");
    CHECK(md_compose_direct(&c) == 1, "direct compose");
    CHECK((g_fb[0] & 0xFFFFFFu) == 0x112233u, "direct payload");
    CHECK((g_fb[127 * 128 + 127] & 0xFFFFFFu) == 0x112233u,
          "direct last pixel");
    CHECK(c.direct_scanouts == 1u && md_damage_count(&c) == 0u,
          "direct counters/damage reset");
    md_cursor_set_visible(&c, 1);
    CHECK(md_can_direct_scanout(&c, &sid) == 0,
          "cursor disables direct scanout");
    md_cursor_set_visible(&c, 0);
    CHECK(md_surface_create(&c, 32, 32, 32, 0, MD_FMT_RGB, &id2) == MD_OK,
          "direct overlay create");
    CHECK(md_can_direct_scanout(&c, &sid) == 0,
          "second visible surface disables direct scanout");
    md_surface_destroy(&c, id2);

    /* 9.2.3: верхняя непрозрачная поверхность отсекает нижнюю (occlusion). */
    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFFFF0000u);
    fill_px(g_px1, 32, 32, 0xFF00FF00u);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 41, 32, 32, 0, MD_FMT_RGB, &id) == MD_OK &&
          md_surface_create(&c, 42, 32, 32, 0, MD_FMT_RGB, &id2) == MD_OK,
          "occlusion surfaces");
    memset(&b, 0, sizeof(b));
    b.pixels = g_px0; b.width = 32; b.height = 32; b.pitch = 128;
    b.format = MD_FMT_RGB; b.size = sizeof(g_px0);
    b2 = b; b2.pixels = g_px1;
    CHECK(attach_commit(&c, id, &b, 1u, 0, 0u) == MD_OK &&
          attach_commit(&c, id2, &b2, 1u, 0, 0u) == MD_OK,
          "occlusion commits");
    CHECK(md_apply_pending_commits(&c) == 2, "occlusion apply");
    md_surface_move(&c, id, 0, 0);
    md_surface_move(&c, id2, 0, 0);
    md_damage_reset(&c);
    dmg = (md_rect_t){0, 0, 32, 32};
    md_damage_add(&c, dmg);
    CHECK(md_compose(&c) == 1, "occlusion compose");
    CHECK((g_fb[0] & 0xFFFFFFu) == 0x00FF00u, "top opaque pixel");
    CHECK(c.occlusion_culled >= 1u, "occlusion culls lower surface");

    /* 9.2.2: nearest-neighbor масштабирование с фиксированной точкой. */
    memset(scale, 0, sizeof(scale));
    fill_px(scale, 16, 16, 0xFFFF0000u);
    scale[15] = 0xFF00FF00u;                 /* (15,0) */
    scale[15 * 16] = 0xFF0000FFu;            /* (0,15) */
    scale[15 * 16 + 15] = 0xFFFFFF00u;       /* (15,15) */
    memset(g_fb, 0, sizeof(g_fb));
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 51, 32, 32, 0, MD_FMT_RGB, &id) == MD_OK,
          "scale create");
    memset(&b, 0, sizeof(b));
    b.pixels = scale; b.width = 16; b.height = 16; b.pitch = 64;
    b.format = MD_FMT_RGB; b.size = sizeof(scale);
    CHECK(attach_commit(&c, id, &b, 1u, 0, 0u) == MD_OK,
          "scale commit");
    CHECK(md_apply_pending_commits(&c) == 1, "scale apply");
    md_damage_reset(&c);
    md_damage_add(&c, (md_rect_t){0, 0, 32, 32});
    CHECK(md_compose(&c) == 1, "scale compose");
    CHECK((g_fb[0] & 0xFFFFFFu) == 0xFF0000u &&
          (g_fb[31] & 0xFFFFFFu) == 0x00FF00u &&
          (g_fb[31 * 128] & 0xFFFFFFu) == 0x0000FFu &&
          (g_fb[31 * 128 + 31] & 0xFFFFFFu) == 0xFFFF00u,
          "scaled nearest-neighbor quadrants");

    /* 9.2.2: ARGB blend fast-path (alpha=128 красный на чёрном). */
    fill_px(blend, 16, 16, 0x80FF0000u);
    memset(g_fb, 0, sizeof(g_fb));
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    md_set_background(&c, 0x00000000u);
    CHECK(md_surface_create(&c, 61, 16, 16, 0, MD_FMT_ARGB, &id) == MD_OK,
          "blend create");
    memset(&b, 0, sizeof(b));
    b.pixels = blend; b.width = 16; b.height = 16; b.pitch = 64;
    b.format = MD_FMT_ARGB; b.size = sizeof(blend);
    CHECK(attach_commit(&c, id, &b, 1u, 0, 0u) == MD_OK,
          "blend commit");
    CHECK(md_apply_pending_commits(&c) == 1, "blend apply");
    md_damage_reset(&c);
    md_damage_add(&c, (md_rect_t){0, 0, 16, 16});
    CHECK(md_compose(&c) == 1, "blend compose");
    CHECK(((g_fb[0] >> 16) & 0xFFu) == 128u &&
          ((g_fb[0] >> 8) & 0xFFu) == 0u &&
          (g_fb[0] & 0xFFu) == 0u &&
          c.pixels_blended > 0u, "argb blend result/counter");

    /* 9.2.2: RGB→BGR смена каналов через SSE2 swap. */
    fill_px(g_px0, 16, 16, 0x00FF0000u);
    memset(g_fb, 0, sizeof(g_fb));
    md_init(&c, 128, 128, 128 * 4, MD_FMT_BGR, g_fb);
    CHECK(md_surface_create(&c, 71, 16, 16, 0, MD_FMT_RGB, &id) == MD_OK,
          "swap create");
    memset(&b, 0, sizeof(b));
    b.pixels = g_px0; b.width = 16; b.height = 16; b.pitch = 64;
    b.format = MD_FMT_RGB; b.size = sizeof(g_px0);
    CHECK(attach_commit(&c, id, &b, 1u, 0, 0u) == MD_OK, "swap commit");
    CHECK(md_apply_pending_commits(&c) == 1, "swap apply");
    md_damage_reset(&c);
    md_damage_add(&c, (md_rect_t){0, 0, 16, 16});
    CHECK(md_compose(&c) == 1, "swap compose");
    CHECK(g_fb[0] == 0xFF0000FFu, "rgb->bgr swapped pixel");
    return 0;
}


static int test_perf_96_damage_proportional(void)
{
    md_compositor_t c;
    uint32_t id = 0;
    md_buffer_t b;
    uint32_t cleared0, copied0;

    memset(g_fb, 0, sizeof(g_fb));
    fill_px(g_px0, 32, 32, 0xFFFFFFFFu);
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    CHECK(md_surface_create(&c, 96, 32, 32, 0, MD_FMT_RGB, &id) == MD_OK,
          "perf96 create");
    memset(&b, 0, sizeof(b));
    b.pixels = g_px0; b.width = 32; b.height = 32; b.pitch = 128;
    b.format = MD_FMT_RGB; b.size = sizeof(g_px0);
    CHECK(attach_commit(&c, id, &b, 1u, 0, 0u) == MD_OK, "perf96 commit");
    CHECK(md_apply_pending_commits(&c) == 1, "perf96 apply");
    md_surface_move(&c, id, 64, 64);
    md_damage_reset(&c);
    cleared0 = c.pixels_cleared;
    copied0 = c.pixels_copied;
    md_damage_add(&c, (md_rect_t){0, 0, 64, 64});
    CHECK(md_compose(&c) == 1, "perf96 partial compose");
    CHECK(c.last_compose_area == 64u * 64u &&
          c.pixels_cleared - cleared0 == 64u * 64u,
          "partial damage clears only damage area");
    CHECK(c.bytes_copied_front_back == 0u,
          "retained damage does not copy front->back");
    {
        uint32_t partial_cleared = c.pixels_cleared - cleared0;
        uint32_t copied_partial = c.pixels_copied - copied0;
        md_damage_reset(&c);
        cleared0 = c.pixels_cleared;
        copied0 = c.pixels_copied;
        md_damage_add(&c, (md_rect_t){0, 0, 128, 128});
        CHECK(md_compose(&c) == 1, "perf96 full compose");
        CHECK(c.last_compose_area == 128u * 128u,
              "full damage area exact");
        /* L1.2: область непрозрачного окна 32x32 не очищается (occlusion). */
        CHECK(c.pixels_cleared - cleared0 ==
              4u * partial_cleared - 32u * 32u,
              "clear cost scales with damage area minus opaque window");
        CHECK(c.pixels_copied - copied0 == 32u * 32u && copied_partial == 0u,
              "surface blit only where damaged");
    }
    return 0;
}

static int test_start_menu_incremental_damage(void)
{
    md_compositor_t c;
    static const char *items[] = {"One", "Two"};
    md_rect_t menu, expected, dmg;

    memset(g_fb, 0, sizeof(g_fb));
    md_init(&c, 128, 128, 128 * 4, MD_FMT_RGB, g_fb);
    md_set_shell_ui(&c, 1);
    md_set_start_menu_items(&c, items, 2u);
    md_damage_reset(&c);
    md_set_start_menu_open(&c, 1);
    CHECK(md_start_menu_open(&c) == 1, "start menu opened");
    CHECK(md_damage_full(&c) == 0, "menu open is incremental damage");
    CHECK(md_start_menu_rect(&c, &menu) == 1, "start menu rect available");
    expected = menu;
    if (expected.x + (int32_t)expected.w > 128)
        expected.w = (uint32_t)(128 - expected.x);
    if (expected.y + (int32_t)expected.h > 128)
        expected.h = (uint32_t)(128 - expected.y);
    CHECK(md_damage_count(&c) == 1u, "menu open adds one damage rect");
    CHECK(md_damage_get(&c, 0u, &dmg) == MD_OK &&
          dmg.x == expected.x && dmg.y == expected.y &&
          dmg.w == expected.w && dmg.h == expected.h,
          "menu open damages only menu rect");
    CHECK(md_compose(&c) == 1, "compose menu open");
    md_damage_reset(&c);
    md_set_start_menu_open(&c, 0);
    CHECK(md_start_menu_open(&c) == 0, "start menu closed");
    CHECK(md_damage_full(&c) == 0, "menu close is incremental damage");
    CHECK(md_damage_count(&c) == 1u, "menu close adds one damage rect");
    CHECK(md_damage_get(&c, 0u, &dmg) == MD_OK &&
          dmg.x == expected.x && dmg.y == expected.y &&
          dmg.w == expected.w && dmg.h == expected.h,
          "menu close damages old menu rect");
    return 0;
}

int main(void)
{
    if (test_scene_zorder_damage() != 0)
        return 1;
    if (test_buffers_backpressure_grab_cursor() != 0)
        return 1;
    if (test_modeset() != 0)
        return 1;
    if (test_ipc_codec() != 0)
        return 1;
    if (test_policy_acl_lifecycle() != 0)
        return 1;
    if (test_policy_rights_and_validation() != 0)
        return 1;
    if (test_generation_restart_collision() != 0)
        return 1;
    if (test_policy_fuzz_invalid_sequences() != 0)
        return 1;
    if (test_swapchain_fences_age_damage() != 0)
        return 1;
    if (test_partial_occlusion_title_resize() != 0)
        return 1;
    if (test_input_cursor_wm_84() != 0)
        return 1;
    if (test_pipeline_92_direct_occlusion_accel() != 0)
        return 1;
    if (test_perf_96_damage_proportional() != 0)
        return 1;
    if (test_start_menu_incremental_damage() != 0)
        return 1;
    printf("METEORITD TEST: PASS\n");
    return 0;
}
