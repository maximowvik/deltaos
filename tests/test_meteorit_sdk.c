/* Host-тест клиентского протокола Meteorit SDK (этап 5.T2). */
#include <stdio.h>
#include <string.h>

#include "system/meteorit/src/meteorit_client.h"
#include "system/meteorit/include/meteorit/meteorit.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

struct wait_ctx {
    int calls;
    int busy_until;
    int result;
    unsigned slept;
};

static int wait_poll(void *ctx)
{
    struct wait_ctx *w = (struct wait_ctx *)ctx;
    w->calls++;
    if (w->calls < w->busy_until)
        return MCL_ERR_BUSY;
    return w->result;
}

static void wait_sleep(void *ctx, unsigned ms)
{
    ((struct wait_ctx *)ctx)->slept += ms;
}

int main(void)
{
    mcl_msg_t req, dec, resp;
    mcl_event_t ev;
    uint8_t buf[MCL_IPC_MAX_WIRE];
    uint32_t args[6] = {10u, 20u, 30u, 40u, 50u, 60u};
    unsigned len;

    check(METEORIT_ERR_STALE_GEN == -2 && METEORIT_ERR_TIMEOUT == -3 &&
          METEORIT_ERR_DENIED == -4 && METEORIT_ERR_INVALID == -5 &&
          METEORIT_ERR_BUSY == -6 && METEORIT_ERR_NO_RES == -7 &&
          METEORIT_ERR_BUS == -8 && METEORIT_ERR_SERVER == -9,
          "explicit public error codes");
    memset(&req, 0, sizeof(req));
    check(mcl_make_request(&req, MCL_OP_ATTACH_MEM, 42, 7u, args) == 0,
          "make request");
    len = mcl_encode(&req, buf, sizeof(buf));
    check(len == MCL_IPC_WIRE_SIZE && len == 56u, "encoded length");
    check(mcl_encode(&req, buf, 10u) == 0u, "short buffer rejected");
    check(mcl_decode(buf, len, &dec) == 0, "decode request");
    check(dec.magic == MCL_IPC_MAGIC && dec.kind == MCL_KIND_REQ &&
          dec.op == MCL_OP_ATTACH_MEM && dec.pid == 42 &&
          dec.seq == 7u && dec.generation == 0u, "decoded request fields");
    check(dec.v[0] == 10u && dec.v[5] == 60u, "decoded args");
    check(mcl_make_request_gen(&req, MCL_OP_COMMIT, 42, 8u, 0x1234u,
                               args) == 0 &&
          mcl_encode(&req, buf, sizeof(buf)) == 56u &&
          mcl_decode(buf, 56u, &dec) == 0 &&
          dec.generation == 0x1234u, "request generation roundtrip");
    req.damage_count = 2u;
    req.damage[0][0] = -3; req.damage[0][1] = 4;
    req.damage[0][2] = 100; req.damage[0][3] = 50;
    req.damage[1][0] = 10; req.damage[1][1] = 20;
    req.damage[1][2] = 30; req.damage[1][3] = 40;
    len = mcl_encode(&req, buf, sizeof(buf));
    check(len == 56u + 16u && mcl_decode(buf, len, &dec) == 0 &&
          dec.damage_count == 2u && dec.damage[0][0] == -3 &&
          dec.damage[1][2] == 30, "damage array roundtrip");
    req.damage_count = 5u;
    check(mcl_encode(&req, buf, sizeof(buf)) == 0u,
          "too many damage rects rejected");
    req.damage_count = 0u;

    memset(&resp, 0, sizeof(resp));
    resp.magic = MCL_IPC_MAGIC;
    resp.kind = MCL_KIND_RESP;
    resp.op = MCL_OP_ATTACH_MEM;
    resp.pid = 1;
    resp.seq = 7u;
    resp.status = 0;
    resp.v[0] = 3u;
    resp.v[1] = 99u;
    len = mcl_encode(&resp, buf, sizeof(buf));
    check(len == MCL_IPC_WIRE_SIZE && len == 56u &&
          mcl_decode(buf, len, &dec) == 0, "decode response");
    check(mcl_is_response(&dec, 7u) == 1, "matching response seq");
    check(mcl_is_response(&dec, 8u) == 0, "mismatched response seq");
    check(mcl_map_status(0) == MCL_OK, "ok status");
    check(mcl_map_status(-4) == MCL_ERR_STALE_GEN, "stale generation mapping");
    check(mcl_map_status(-2) == MCL_ERR_STALE_GEN, "lost surface mapping");
    check(mcl_map_status(-7) == MCL_ERR_BUSY, "busy fence mapping");
    check(mcl_map_status(-5) == MCL_ERR_BUSY, "queue full maps to busy");
    check(mcl_map_status(-8) == MCL_ERR_DENIED, "denied mapping");
    check(mcl_map_status(-1) == MCL_ERR_SERVER, "server error mapping");

    {
        struct wait_ctx wc;
        memset(&wc, 0, sizeof(wc));
        wc.busy_until = 3;
        wc.result = MCL_OK;
        check(mcl_wait_fence(100u, 10u, wait_poll, wait_sleep, &wc) == MCL_OK,
              "fence wait after busy polls");
        check(wc.calls == 3 && wc.slept == 20u, "fence wait poll/sleep accounting");

        memset(&wc, 0, sizeof(wc));
        wc.busy_until = 100;
        wc.result = MCL_OK;
        check(mcl_wait_fence(25u, 10u, wait_poll, wait_sleep, &wc) ==
              MCL_ERR_TIMEOUT, "fence wait timeout");
        check(wc.calls == 3 && wc.slept == 20u, "fence timeout accounting");

        memset(&wc, 0, sizeof(wc));
        wc.busy_until = 1;
        wc.result = MCL_ERR_STALE_GEN;
        check(mcl_wait_fence(100u, 10u, wait_poll, wait_sleep, &wc) ==
              MCL_ERR_STALE_GEN, "fence wait stale propagation");
        check(wc.calls == 1 && wc.slept == 0u, "stale fence no sleep");

        memset(&wc, 0, sizeof(wc));
        wc.busy_until = 1;
        wc.result = MCL_ERR_BUS;
        check(mcl_wait_fence(100u, 10u, wait_poll, wait_sleep, &wc) ==
              MCL_ERR_BUS, "fence wait bus error propagation");
        check(wc.calls == 1 && wc.slept == 0u, "bus error no sleep");
    }

    memset(&dec, 0, sizeof(dec));
    dec.magic = MCL_IPC_MAGIC;
    dec.kind = MCL_KIND_EVENT;
    dec.op = MCL_INPUT_REL;
    dec.v[0] = 5u; dec.v[1] = 0u; dec.v[2] = 12u;
    dec.v[3] = (uint32_t)-3; dec.v[4] = 17u; dec.v[5] = 1u;
    dec.seq = 0x11223344u;
    dec.flags = 0x00000001u;
    check(mcl_decode_event(&dec, &ev) == 0 && ev.target_surface == 5u &&
          ev.type == MCL_INPUT_REL && ev.code == 0u && ev.value == 12 &&
          ev.local_x == -3 && ev.local_y == 17 && ev.buttons == 1u &&
          ev.ts_ns == 0x0000000111223344ull, "decode input event + ts");
    dec.op = MCL_INPUT_TEXT;
    dec.v[0] = 5u; dec.v[1] = 0x0444u; dec.v[2] = 0u;
    check(mcl_decode_event(&dec, &ev) == 0 && ev.type == MCL_INPUT_TEXT &&
          ev.code == 0x0444u, "decode text input event");
    dec.op = MCL_INPUT_BUTTON;
    dec.v[0] = 5u; dec.v[1] = 1u; dec.v[2] = 0u; dec.v[5] = 0u;
    check(mcl_decode_event(&dec, &ev) == 0 &&
          ev.type == MCL_INPUT_BUTTON && ev.code == 1u &&
          ev.value == 0, "decode button release event");
    dec.op = MCL_EVENT_FOCUS_IN;
    check(mcl_decode_event(&dec, &ev) == 0 &&
          ev.type == MCL_EVENT_FOCUS_IN && ev.target_surface == 5u,
          "decode focus event");
    dec.op = MCL_EVENT_FRAME_DONE;
    dec.v[0] = 9u; dec.v[1] = 41u; dec.v[2] = 1234u; dec.v[3] = 77u;
    dec.v[4] = 1u; dec.v[5] = 16666667u;
    check(mcl_decode_event(&dec, &ev) == 0 && ev.target_surface == 9u &&
          ev.type == MCL_EVENT_FRAME_DONE && ev.code == 41u &&
          ev.fence == 1234u &&
          ev.present_ts_ns == ((1ull << 32) | 77ull) &&
          ev.refresh_period_ns == 16666667u, "decode frame_done event");
    dec.kind = MCL_KIND_REQ;
    check(mcl_decode_event(&dec, &ev) != 0, "non-event rejected");
    check(mcl_decode(buf, 10u, &dec) != 0, "short decode rejected");
    buf[0] ^= 0xFFu;
    check(mcl_decode(buf, len, &dec) != 0, "bad magic rejected");

    check(MCL_OP_GET_STATS_EXT == 23u, "extended stats opcode stable");
    if (fails) {
        printf("METEORIT SDK TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("METEORIT SDK TEST: PASS\n");
    return 0;
}
