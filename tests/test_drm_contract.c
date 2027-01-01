/* tests/test_drm_contract.c — contract tests единого контракта DRM/KMS
 * (GFX-008) на software-реализации: версия API и capabilities, коды ошибок,
 * владелец экрана (один compositor), create/map/unmap/destroy буферов,
 * проверки format/pitch/размеров/прав, set mode, commit и очередь событий. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "drm_contract.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static uint8_t g_vram[4u * 1024u * 1024u];

static drmc_fb_req_t make_req(uint32_t w, uint32_t h, uint32_t bpp,
                              uint32_t fmt, uint32_t pitch, uint32_t flags)
{
    drmc_fb_req_t r;

    r.width = w;
    r.height = h;
    r.bpp = bpp;
    r.format = fmt;
    r.pitch = pitch;
    r.flags = flags;
    return r;
}

static int test_abi_caps(void)
{
    drmc_dev_t dev;
    drmc_caps_req_t req;
    drmc_caps_info_t info;
    uint32_t caps = DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB;

    CHECK(drmc_abi_version() == DRMC_ABI_VERSION, "abi version");
    CHECK(DRMC_ABI_VERSION == 1u, "abi version is 1");
    CHECK(DRMC_CAP_MODESET == DRM_CAP_MODESET &&
          DRMC_CAP_PAGE_FLIP == DRM_CAP_PAGE_FLIP &&
          DRMC_CAP_MAP_FB == DRM_CAP_MAP_FB, "contract caps match DRM caps");

    memset(&dev, 0, sizeof(dev));
    CHECK(drmc_init(0, g_vram, sizeof(g_vram), caps, 1280, 1024) ==
          DRMC_ERR_INVALID, "null dev rejected");
    CHECK(drmc_init(&dev, 0, sizeof(g_vram), caps, 1280, 1024) ==
          DRMC_ERR_INVALID, "null vram rejected");
    CHECK(drmc_init(&dev, g_vram, 0u, caps, 1280, 1024) ==
          DRMC_ERR_INVALID, "zero vram rejected");
    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram), caps, 0u, 1024) ==
          DRMC_ERR_INVALID, "zero max width rejected");
    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram), caps | 0x80000000u,
                    1280, 1024) == DRMC_ERR_INVALID, "unknown cap rejected");
    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram), caps,
                    DRMC_MAX_DIM + 1u, 1024) == DRMC_ERR_SIZE,
          "oversize max width rejected");
    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram), caps, 1280, 1024) ==
          DRMC_OK, "init ok");
    CHECK(drmc_screen_owner(&dev) == 0, "no owner at init");
    CHECK(drmc_vram_used(&dev) == 0u, "vram empty at init");

    memset(&req, 0, sizeof(req));
    req.abi_version = DRMC_ABI_VERSION;
    req.required = DRMC_CAP_MODESET | DRMC_CAP_MAP_FB;
    req.optional = DRMC_CAP_LEASE;
    CHECK(drmc_query_caps(&dev, &req, &info) == DRMC_OK, "caps query ok");
    CHECK(info.abi_version == DRMC_ABI_VERSION, "info abi");
    CHECK(info.caps == caps, "info caps echo");
    CHECK(info.max_width == 1280u && info.max_height == 1024u,
          "info limits");
    CHECK(info.vram_size == sizeof(g_vram), "info vram size");
    CHECK((info.formats & (1u << DELTA_FMT_XRGB8888_LE)) != 0u &&
          (info.formats & (1u << DELTA_FMT_ARGB8888_LE)) != 0u &&
          (info.formats & (1u << DELTA_FMT_RGB565_LE)) != 0u,
          "supported formats advertised");
    CHECK((info.formats & (1u << DELTA_FMT_NV12)) == 0u,
          "nv12 not advertised");
    CHECK(info.mode_count == 0u, "no modes at init");

    req.required = DRM_CAP_LEASE;
    CHECK(drmc_query_caps(&dev, &req, &info) == DRMC_ERR_CAP,
          "missing required cap rejected");
    req.required = 0x80000000u;
    CHECK(drmc_query_caps(&dev, &req, &info) == DRMC_ERR_CAP,
          "unknown required cap rejected");
    req.required = 0u;
    req.abi_version = DRMC_ABI_VERSION + 1u;
    CHECK(drmc_query_caps(&dev, &req, &info) == DRMC_ERR_ABI,
          "wrong abi rejected");
    CHECK(drmc_query_caps(&dev, 0, &info) == DRMC_ERR_INVALID,
          "null req rejected");
    CHECK(drmc_query_caps(&dev, &req, 0) == DRMC_ERR_INVALID,
          "null out rejected");

    CHECK(strcmp(drmc_error_name(DRMC_OK), "OK") == 0, "err name OK");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_INVALID), "INVALID") == 0,
          "err name INVALID");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_ABI), "ABI") == 0, "err name ABI");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_CAP), "CAP") == 0, "err name CAP");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_FORMAT), "FORMAT") == 0,
          "err name FORMAT");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_PITCH), "PITCH") == 0,
          "err name PITCH");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_SIZE), "SIZE") == 0,
          "err name SIZE");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_PERM), "PERM") == 0,
          "err name PERM");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_NOENT), "NOENT") == 0,
          "err name NOENT");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_BUSY), "BUSY") == 0,
          "err name BUSY");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_NOMEM), "NOMEM") == 0,
          "err name NOMEM");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_MODE), "MODE") == 0,
          "err name MODE");
    CHECK(strcmp(drmc_error_name(DRMC_ERR_STATE), "STATE") == 0,
          "err name STATE");
    CHECK(strcmp(drmc_error_name(1234), "?") == 0, "unknown err name");
    return 0;
}

static int test_screen_owner(void)
{
    drmc_dev_t dev;
    drmc_event_t ev;
    uint32_t caps = DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram), caps, 1280, 1024) ==
          DRMC_OK, "init");
    CHECK(drmc_screen_owner(&dev) == 0, "no screen owner");
    CHECK(drmc_screen_claim(&dev, 0, "x") == DRMC_ERR_INVALID,
          "zero pid rejected");
    CHECK(drmc_screen_claim(&dev, 1001, 0) == DRMC_ERR_INVALID,
          "null name rejected");
    CHECK(drmc_screen_claim(&dev, 1001, "") == DRMC_ERR_INVALID,
          "empty name rejected");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK,
          "claim screen");
    CHECK(drmc_screen_owner(&dev) == 1001, "owner pid");
    CHECK(strcmp(dev.owner_name, "compositor") == 0, "owner name stored");
    CHECK(drmc_screen_claim(&dev, 1002, "other") == DRMC_ERR_BUSY,
          "second compositor rejected");
    CHECK(drmc_screen_owner(&dev) == 1001, "owner unchanged");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK,
          "same owner reclaim ok");
    CHECK(drmc_event_pending(&dev) == 1u,
          "idempotent reclaim emits no extra event");
    CHECK(drmc_screen_release(&dev, 1002) == DRMC_ERR_PERM,
          "non-owner release denied");
    CHECK(drmc_screen_release(&dev, 1001) == DRMC_OK, "owner release");
    CHECK(drmc_screen_owner(&dev) == 0, "owner cleared");
    CHECK(drmc_screen_release(&dev, 1001) == DRMC_ERR_PERM,
          "double release denied");

    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_OWNER_SET && ev.pid == 1001 && ev.seq == 1u,
          "owner set event");
    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_OWNER_RELEASED && ev.pid == 1001 &&
          ev.seq == 2u, "owner released event");
    CHECK(drmc_event_poll(&dev, &ev) == 0, "event queue empty");
    return 0;
}

static int test_modes(void)
{
    drmc_dev_t dev;
    drmc_mode_t m;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram),
                    DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB,
                    1280, 1024) == DRMC_OK, "init");
    m = (drmc_mode_t){ 640, 480, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add 640x480");
    m = (drmc_mode_t){ 800, 600, 32, 0, 60, DRM_MODE_PREFERRED };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add 800x600 preferred");
    m = (drmc_mode_t){ 640, 480, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_BUSY, "duplicate mode rejected");
    m = (drmc_mode_t){ 0, 480, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_INVALID,
          "zero width mode rejected");
    m = (drmc_mode_t){ 2000, 480, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_SIZE,
          "mode beyond max rejected");
    m = (drmc_mode_t){ 640, 480, 7, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_MODE, "bad bpp mode rejected");
    m = (drmc_mode_t){ 640, 480, 32, 100, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_PITCH,
          "small pitch mode rejected");
    m = (drmc_mode_t){ 640, 480, 32, 2562, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_PITCH,
          "unaligned pitch mode rejected");
    m = (drmc_mode_t){ 640, 480, 32, 0, 60, 0x80000000u };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_INVALID,
          "unknown mode flag rejected");
    CHECK(drmc_mode_add(&dev, 0) == DRMC_ERR_INVALID, "null mode rejected");
    CHECK(dev.mode_count == 2u, "two modes registered");
    CHECK(dev.modes[0].pitch == 2560u && dev.modes[1].pitch == 3200u,
          "mode pitch computed");

    CHECK(drmc_set_mode(&dev, 1001, 640, 480, 32) == DRMC_ERR_PERM,
          "set_mode without owner denied");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK, "claim");
    CHECK(drmc_set_mode(&dev, 1001, 1024, 768, 32) == DRMC_ERR_MODE,
          "unknown mode rejected");
    CHECK(drmc_set_mode(&dev, 1001, 640, 480, 16) == DRMC_ERR_MODE,
          "wrong bpp mode rejected");
    CHECK(dev.mode_set == 0u, "failed set_mode keeps state");
    CHECK(drmc_set_mode(&dev, 1001, 640, 480, 32) == DRMC_OK,
          "set mode 640x480");
    CHECK(dev.mode_set == 1u && dev.cur_width == 640u &&
          dev.cur_height == 480u && dev.cur_bpp == 32u &&
          dev.cur_pitch == 2560u, "mode applied");
    CHECK(drmc_set_mode(&dev, 1001, 800, 600, 0) == DRMC_OK,
          "set mode auto bpp");
    CHECK(dev.cur_width == 800u && dev.cur_height == 600u &&
          dev.cur_bpp == 32u, "auto bpp mode applied");
    CHECK(dev.mode_sets == 2u, "mode_sets counter");

    {
        drmc_event_t ev;
        CHECK(drmc_event_poll(&dev, &ev) == 1 && ev.seq == 1u &&
              ev.type == DRMC_EVT_OWNER_SET, "owner event first");
        CHECK(drmc_event_poll(&dev, &ev) == 1 && ev.seq == 2u &&
              ev.type == DRMC_EVT_MODE_SET && ev.width == 640u &&
              ev.height == 480u && ev.bpp == 32u && ev.pid == 1001,
              "mode set event 1");
        CHECK(drmc_event_poll(&dev, &ev) == 1 && ev.seq == 3u &&
              ev.type == DRMC_EVT_MODE_SET && ev.width == 800u &&
              ev.height == 600u, "mode set event 2");
        CHECK(drmc_event_poll(&dev, &ev) == 0, "no extra events");
    }
    return 0;
}

static int test_fb_validation(void)
{
    drmc_dev_t dev;
    drmc_fb_req_t req;
    drmc_fb_info_t info;
    drmc_mode_t m;
    uint32_t id = 0u;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram),
                    DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB |
                    DRMC_CAP_CURSOR_PLANE, 1280, 1024) == DRMC_OK, "init");
    m = (drmc_mode_t){ 640, 480, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add mode");
    req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_PERM,
          "create without screen owner denied");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK, "claim");
    CHECK(drmc_set_mode(&dev, 1001, 640, 480, 32) == DRMC_OK, "set mode");

    CHECK(drmc_fb_create(&dev, 1002, &req, &id) == DRMC_ERR_PERM,
          "non-owner create denied");
    CHECK(drmc_fb_create(0, 1001, &req, &id) == DRMC_ERR_INVALID,
          "null dev rejected");
    CHECK(drmc_fb_create(&dev, 1001, 0, &id) == DRMC_ERR_INVALID,
          "null req rejected");
    CHECK(drmc_fb_create(&dev, 1001, &req, 0) == DRMC_ERR_INVALID,
          "null id out rejected");

    /* format */
    req.format = 99u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_FORMAT,
          "unknown format rejected");
    req.format = DELTA_FMT_NV12;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_FORMAT,
          "nv12 buffer rejected");
    req.format = DELTA_FMT_XRGB8888_LE;
    req.bpp = 16u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_FORMAT,
          "bpp mismatch format rejected");
    req.bpp = 0u;

    /* размеры */
    req.width = 0u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_INVALID,
          "zero width rejected");
    req.width = 2000u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_SIZE,
          "width over max rejected");
    req.width = 64u;
    req.height = 0u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_INVALID,
          "zero height rejected");
    req.height = 2000u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_SIZE,
          "height over max rejected");
    req.height = 64u;

    /* pitch */
    req.pitch = 128u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_PITCH,
          "pitch too small rejected");
    req.pitch = 258u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_PITCH,
          "unaligned pitch rejected");
    req.pitch = 0xFFFFFFFCu;
    req.height = 2u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_SIZE,
          "pitch*height overflow rejected");
    req.pitch = 0u;
    req.height = 64u;

    /* flags */
    req.flags = 0u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_INVALID,
          "zero flags rejected");
    req.flags = DRM_FB_SCANOUT | 0x80000000u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_INVALID,
          "unknown flags rejected");
    req.flags = DRM_FB_ACTIVE | DRM_FB_SCANOUT;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_INVALID,
          "client active flag rejected");
    req.flags = DRM_FB_SCANOUT | DRM_FB_RENDER;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_INVALID,
          "render+scanout rejected");
    req.flags = DRM_FB_OFFSCREEN | DRM_FB_RENDER;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_OK,
          "render offscreen accepted");
    CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_OK, "destroy render BO");
    req.flags = DRM_FB_CURSOR;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_FORMAT,
          "cursor must be ARGB8888");
    req.format = DELTA_FMT_ARGB8888_LE;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_OK,
          "cursor 64x64 ARGB accepted");
    CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_OK, "destroy cursor");
    req.width = 32u;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_ERR_SIZE,
          "cursor must be 64x64");
    req.width = 64u;
    req.format = DELTA_FMT_XRGB8888_LE;

    /* успешное создание и информация */
    req.flags = DRM_FB_SCANOUT;
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_OK,
          "create 64x64 scanout");
    CHECK(id != 0u, "fb id assigned");
    CHECK(drmc_fb_info(&dev, 1001, id, &info) == DRMC_OK, "fb info");
    CHECK(info.id == id && info.owner_pid == 1001, "fb info id/owner");
    CHECK(info.width == 64u && info.height == 64u && info.bpp == 32u,
          "fb info dims");
    CHECK(info.format == DELTA_FMT_XRGB8888_LE, "fb info format");
    CHECK(info.pitch == 256u, "auto pitch 64*4");
    CHECK(info.size == 64u * 256u, "fb size");
    CHECK((info.flags & DRM_FB_ACTIVE) == 0u, "not active before commit");
    CHECK(info.ptr == 0, "not mapped yet");
    CHECK(drmc_fb_info(&dev, 1002, id, &info) == DRMC_ERR_PERM,
          "info of other pid denied");
    CHECK(drmc_fb_info(&dev, 1001, 999999u, &info) == DRMC_ERR_NOENT,
          "info unknown id");
    CHECK(drmc_fb_info(&dev, 1001, id, 0) == DRMC_ERR_INVALID,
          "info null out rejected");

    /* map / unmap */
    {
        void *ptr = 0;
        uint32_t size = 0u;
        uint32_t *words;

        CHECK(drmc_fb_map(&dev, 1002, id, &ptr, &size) == DRMC_ERR_PERM,
              "map other pid denied");
        CHECK(drmc_fb_map(&dev, 1001, 999999u, &ptr, &size) ==
              DRMC_ERR_NOENT, "map unknown id");
        CHECK(drmc_fb_map(&dev, 1001, id, 0, &size) == DRMC_ERR_INVALID,
              "map null ptr out rejected");
        CHECK(drmc_fb_map(&dev, 1001, id, &ptr, 0) == DRMC_ERR_INVALID,
              "map null size out rejected");
        CHECK(drmc_fb_map(&dev, 1001, id, &ptr, &size) == DRMC_OK,
              "map ok");
        CHECK(ptr != 0 && size == info.size, "map ptr/size");
        CHECK((uint8_t *)ptr == g_vram + info.offset,
              "map points into vram at offset");
        words = (uint32_t *)ptr;
        words[0] = 0x00112233u;
        CHECK(words[0] == 0x00112233u, "mapped memory writable");
        CHECK(drmc_fb_info(&dev, 1001, id, &info) == DRMC_OK &&
              info.ptr == ptr, "mapped ptr reported");
        CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_ERR_BUSY,
              "destroy mapped rejected");
        CHECK(drmc_fb_unmap(&dev, 1001, id) == DRMC_OK, "unmap ok");
        CHECK(drmc_fb_unmap(&dev, 1001, id) == DRMC_ERR_STATE,
              "double unmap rejected");
        CHECK(drmc_fb_unmap(&dev, 1002, id) == DRMC_ERR_PERM,
              "unmap other pid denied");
        words[0] = 0u;
    }

    CHECK(drmc_fb_destroy(&dev, 1002, id) == DRMC_ERR_PERM,
          "destroy other pid denied");
    CHECK(drmc_fb_destroy(&dev, 1001, 999999u) == DRMC_ERR_NOENT,
          "destroy unknown id");
    CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_OK, "destroy ok");
    CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_ERR_NOENT,
          "double destroy rejected");
    CHECK(drmc_vram_used(&dev) == 0u, "vram released after destroy");

    /* RGB565: bpp 16, авто pitch = width*2 */
    req = make_req(16, 16, 0, DELTA_FMT_RGB565_LE, 0, DRM_FB_SCANOUT);
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_OK,
          "rgb565 scanout created");
    CHECK(drmc_fb_info(&dev, 1001, id, &info) == DRMC_OK, "rgb565 info");
    CHECK(info.bpp == 16u && info.pitch == 32u && info.size == 32u * 16u,
          "rgb565 pitch/size");
    CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_OK, "destroy rgb565");
    return 0;
}

static int test_commit_events(void)
{
    drmc_dev_t dev;
    drmc_fb_req_t req;
    drmc_fb_info_t info;
    drmc_mode_t m;
    drmc_event_t ev;
    uint32_t fb0 = 0u, fb1 = 0u, fb_off = 0u, fb_small = 0u;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram),
                    DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB,
                    1280, 1024) == DRMC_OK, "init");
    m = (drmc_mode_t){ 64, 64, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add small mode");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK, "claim");

    req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
    CHECK(drmc_fb_create(&dev, 1001, &req, &fb0) == DRMC_OK, "create fb0");
    CHECK(drmc_commit(&dev, 1001, fb0) == DRMC_ERR_STATE,
          "commit before set_mode rejected");
    CHECK(drmc_commit(&dev, 1002, fb0) == DRMC_ERR_PERM,
          "commit non-owner denied");
    CHECK(drmc_commit(&dev, 1001, 0u) == DRMC_ERR_INVALID,
          "commit zero fb id rejected");
    CHECK(drmc_active_fb(&dev) == 0u, "no active fb after failed commits");

    CHECK(drmc_set_mode(&dev, 1001, 64, 64, 32) == DRMC_OK, "set mode");
    CHECK(drmc_commit(&dev, 1001, 999999u) == DRMC_ERR_NOENT,
          "commit unknown fb");
    CHECK(drmc_fb_create(&dev, 1001, &req, &fb1) == DRMC_OK, "create fb1");

    req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_OFFSCREEN);
    CHECK(drmc_fb_create(&dev, 1001, &req, &fb_off) == DRMC_OK,
          "create offscreen fb");
    CHECK(drmc_commit(&dev, 1001, fb_off) == DRMC_ERR_INVALID,
          "commit offscreen fb rejected");

    req = make_req(32, 32, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
    CHECK(drmc_fb_create(&dev, 1001, &req, &fb_small) == DRMC_OK,
          "create small scanout");
    CHECK(drmc_commit(&dev, 1001, fb_small) == DRMC_ERR_SIZE,
          "commit size mismatch rejected");
    CHECK(drmc_fb_destroy(&dev, 1001, fb_small) == DRMC_OK,
          "destroy small scanout");

    CHECK(drmc_commit(&dev, 1001, fb0) == DRMC_OK, "commit fb0");
    CHECK(drmc_active_fb(&dev) == fb0, "active fb is fb0");
    CHECK(drmc_fb_info(&dev, 1001, fb0, &info) == DRMC_OK &&
          (info.flags & DRM_FB_ACTIVE) != 0u, "fb0 active flag");
    CHECK(drmc_fb_destroy(&dev, 1001, fb0) == DRMC_ERR_BUSY,
          "destroy active fb rejected");

    CHECK(drmc_commit(&dev, 1001, fb1) == DRMC_OK, "commit fb1");
    CHECK(drmc_active_fb(&dev) == fb1, "active fb is fb1");
    CHECK(drmc_fb_info(&dev, 1001, fb0, &info) == DRMC_OK &&
          (info.flags & DRM_FB_ACTIVE) == 0u,
          "fb0 deactivated after flip");
    CHECK(drmc_fb_destroy(&dev, 1001, fb0) == DRMC_OK,
          "destroy old framebuffer");
    CHECK(drmc_fb_destroy(&dev, 1001, fb_off) == DRMC_OK,
          "destroy offscreen");

    /* смена режима другой геометрии сбрасывает активный scanout */
    m = (drmc_mode_t){ 128, 96, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add second mode");
    CHECK(drmc_set_mode(&dev, 1001, 128, 96, 32) == DRMC_OK,
          "switch mode");
    CHECK(drmc_active_fb(&dev) == 0u,
          "active fb cleared on geometry change");
    CHECK(drmc_fb_destroy(&dev, 1001, fb1) == DRMC_OK,
          "destroy fb1 after mode change");
    CHECK(drmc_vram_used(&dev) == 0u, "vram clean");

    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_OWNER_SET && ev.pid == 1001 && ev.seq == 1u,
          "event owner set");
    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_MODE_SET && ev.width == 64u &&
          ev.height == 64u && ev.bpp == 32u && ev.seq == 2u,
          "event mode set 1");
    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_FLIP_COMPLETE && ev.fb_id == fb0 &&
          ev.width == 64u && ev.height == 64u && ev.seq == 3u,
          "event flip fb0");
    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_FLIP_COMPLETE && ev.fb_id == fb1 &&
          ev.seq == 4u, "event flip fb1");
    CHECK(drmc_event_poll(&dev, &ev) == 1 &&
          ev.type == DRMC_EVT_MODE_SET && ev.width == 128u &&
          ev.height == 96u && ev.seq == 5u, "event mode set 2");
    CHECK(drmc_event_poll(&dev, &ev) == 0, "event queue empty");
    CHECK(dev.page_flips == 2u && dev.mode_sets == 2u, "counters");
    return 0;
}

static int test_owner_cleanup(void)
{
    drmc_dev_t dev;
    drmc_fb_req_t req;
    drmc_fb_info_t info;
    drmc_mode_t m;
    drmc_event_t ev;
    uint32_t fb = 0u, id2 = 0u;
    uint32_t owner_sets = 0u, owner_releases = 0u, flips = 0u, modes = 0u;
    int rc;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram),
                    DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB,
                    1280, 1024) == DRMC_OK, "init");
    m = (drmc_mode_t){ 64, 64, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add mode");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK,
          "claim 1001");
    CHECK(drmc_set_mode(&dev, 1001, 64, 64, 32) == DRMC_OK, "set mode");
    req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
    CHECK(drmc_fb_create(&dev, 1001, &req, &fb) == DRMC_OK, "create fb");
    CHECK(drmc_commit(&dev, 1001, fb) == DRMC_OK, "commit fb");
    CHECK(drmc_screen_release(&dev, 1001) == DRMC_OK, "release owner");
    CHECK(drmc_screen_owner(&dev) == 0, "owner gone");
    CHECK(drmc_active_fb(&dev) == 0u, "active fb cleared on release");
    CHECK(drmc_vram_used(&dev) == 0u, "owner buffers freed");
    CHECK(drmc_fb_info(&dev, 1001, fb, &info) == DRMC_ERR_NOENT,
          "fb gone with owner");

    CHECK(drmc_screen_claim(&dev, 1002, "compositor2") == DRMC_OK,
          "claim 1002");
    CHECK(drmc_fb_create(&dev, 1002, &req, &id2) == DRMC_OK,
          "create fb for new owner");
    CHECK(drmc_commit(&dev, 1002, id2) == DRMC_OK,
          "commit for new owner");
    CHECK(drmc_screen_release(&dev, 1002) == DRMC_OK, "release 1002");
    CHECK(drmc_vram_used(&dev) == 0u, "clean again");

    for (;;) {
        rc = drmc_event_poll(&dev, &ev);
        if (rc == 0)
            break;
        CHECK(rc == 1, "poll ok");
        if (ev.type == DRMC_EVT_OWNER_SET)
            owner_sets++;
        else if (ev.type == DRMC_EVT_OWNER_RELEASED)
            owner_releases++;
        else if (ev.type == DRMC_EVT_FLIP_COMPLETE)
            flips++;
        else if (ev.type == DRMC_EVT_MODE_SET)
            modes++;
    }
    CHECK(owner_sets == 2u && owner_releases == 2u, "owner events");
    CHECK(flips == 2u && modes == 1u, "frame/mode events");
    return 0;
}

static int test_limits(void)
{
    drmc_dev_t dev;
    drmc_fb_req_t req;
    drmc_mode_t m;
    uint32_t ids[DRMC_MAX_FBS];
    uint32_t extra = 0u, i;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram),
                    DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP | DRMC_CAP_MAP_FB,
                    1280, 1024) == DRMC_OK, "init");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK, "claim");
    req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
    for (i = 0u; i < DRMC_MAX_FBS; i++)
        CHECK(drmc_fb_create(&dev, 1001, &req, &ids[i]) == DRMC_OK,
              "create many fbs");
    CHECK(drmc_fb_create(&dev, 1001, &req, &extra) == DRMC_ERR_NOMEM,
          "fb table limit enforced");
    for (i = 0u; i < DRMC_MAX_FBS; i++)
        CHECK(drmc_fb_destroy(&dev, 1001, ids[i]) == DRMC_OK,
              "destroy many fbs");
    CHECK(drmc_vram_used(&dev) == 0u, "all vram freed");

    /* лимит таблицы режимов */
    for (i = 0u; i < DRMC_MAX_MODES; i++) {
        m = (drmc_mode_t){ i + 1u, 1u, 32u, 0u, 60u, 0u };
        CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "add mode limit");
    }
    m = (drmc_mode_t){ 100u, 1u, 32u, 0u, 60u, 0u };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_ERR_NOMEM,
          "mode table limit enforced");

    /* нехватка VRAM */
    {
        drmc_dev_t small;

        CHECK(drmc_init(&small, g_vram, 100000u,
                        DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP |
                        DRMC_CAP_MAP_FB, 1280, 1024) == DRMC_OK,
              "small vram init");
        CHECK(drmc_screen_claim(&small, 2001, "compositor") == DRMC_OK,
              "small claim");
        req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
        for (i = 0u; i < 6u; i++)
            CHECK(drmc_fb_create(&small, 2001, &req, &ids[i]) == DRMC_OK,
                  "small vram fb fits");
        CHECK(drmc_fb_create(&small, 2001, &req, &extra) == DRMC_ERR_NOMEM,
              "vram exhaustion reported");
        CHECK(small.fbs[0].offset == 0u &&
              small.fbs[1].offset >= small.fbs[0].size, "vram alloc offsets");
    }

    /* исчерпание очереди событий (конечная очередь) */
    {
        drmc_dev_t q;
        uint32_t ev_count = 0u;

        CHECK(drmc_init(&q, g_vram, sizeof(g_vram),
                        DRMC_CAP_MODESET | DRMC_CAP_PAGE_FLIP |
                        DRMC_CAP_MAP_FB, 1280, 1024) == DRMC_OK, "q init");
        m = (drmc_mode_t){ 64, 64, 32, 0, 60, 0 };
        CHECK(drmc_mode_add(&q, &m) == DRMC_OK, "q mode");
        for (i = 0u; i <= DRMC_MAX_EVENTS; i++)
            CHECK(drmc_set_mode(&q, 3001 + (int32_t)i, 64, 64, 32) ==
                  DRMC_ERR_PERM, "q set mode without owner");
        /* освободим очередь и заполним до предела через владельца */
        CHECK(drmc_screen_claim(&q, 4001, "q-owner") == DRMC_OK,
              "q claim");
        for (i = 0u; i <= DRMC_MAX_EVENTS; i++)
            CHECK(drmc_set_mode(&q, 4001, 64, 64, 32) == DRMC_OK,
                  "q mode storm");
        CHECK(drmc_events_dropped(&q) >= 1u, "queue overflow counted");
        for (;;) {
            drmc_event_t ev;
            int r = drmc_event_poll(&q, &ev);
            if (r == 0)
                break;
            CHECK(r == 1, "q poll");
            ev_count++;
        }
        CHECK(ev_count == DRMC_MAX_EVENTS, "queue bounded by DRMC_MAX_EVENTS");
    }
    return 0;
}

static int test_caps_enforced(void)
{
    drmc_dev_t dev;
    drmc_mode_t m;
    drmc_fb_req_t req;
    drmc_caps_req_t creq;
    drmc_caps_info_t cinfo;
    uint32_t id = 0u;
    void *ptr = 0;
    uint32_t size = 0u;

    CHECK(drmc_init(&dev, g_vram, sizeof(g_vram), 0u, 1280, 1024) ==
          DRMC_OK, "init without caps");
    m = (drmc_mode_t){ 64, 64, 32, 0, 60, 0 };
    CHECK(drmc_mode_add(&dev, &m) == DRMC_OK, "mode add without caps");
    CHECK(drmc_screen_claim(&dev, 1001, "compositor") == DRMC_OK, "claim");
    CHECK(drmc_set_mode(&dev, 1001, 64, 64, 32) == DRMC_ERR_CAP,
          "set_mode requires MODESET cap");
    req = make_req(64, 64, 0, DELTA_FMT_XRGB8888_LE, 0, DRM_FB_SCANOUT);
    CHECK(drmc_fb_create(&dev, 1001, &req, &id) == DRMC_OK,
          "create fb without caps");
    CHECK(drmc_fb_map(&dev, 1001, id, &ptr, &size) == DRMC_ERR_CAP,
          "map requires MAP_FB cap");
    CHECK(drmc_commit(&dev, 1001, id) == DRMC_ERR_CAP,
          "commit requires PAGE_FLIP cap");
    CHECK(drmc_fb_destroy(&dev, 1001, id) == DRMC_OK, "destroy works");
    memset(&creq, 0, sizeof(creq));
    creq.abi_version = DRMC_ABI_VERSION;
    creq.required = DRMC_CAP_MODESET;
    CHECK(drmc_query_caps(&dev, &creq, &cinfo) == DRMC_ERR_CAP,
          "caps query reports missing capability");
    creq.required = 0u;
    CHECK(drmc_query_caps(&dev, &creq, &cinfo) == DRMC_OK,
          "caps query with no requirements ok");
    CHECK(cinfo.caps == 0u, "caps echo zero");
    return 0;
}

int main(void)
{
    if (test_abi_caps() != 0)
        return 1;
    if (test_screen_owner() != 0)
        return 1;
    if (test_modes() != 0)
        return 1;
    if (test_fb_validation() != 0)
        return 1;
    if (test_commit_events() != 0)
        return 1;
    if (test_owner_cleanup() != 0)
        return 1;
    if (test_limits() != 0)
        return 1;
    if (test_caps_enforced() != 0)
        return 1;
    printf("DRM CONTRACT TEST: PASS\n");
    return 0;
}
