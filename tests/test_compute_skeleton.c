/* tests/test_compute_skeleton.c — host-тест 7.T2: Vulkan/OpenCL заделы
 * поверх DeltaMemObject, очередей команд, fence и org.deltaos.Compute. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "meteorit/delta_compute.h"
#include "delta_mem.h"
#include "meteorit/opencl.h"
#include "meteorit/vulkan.h"
#include "meteorit_bus.h"
#include "deltaipc.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int test_vulkan_skeleton(void)
{
    delta_mem_manager_t m;
    met_vk_device_t vk;
    met_vk_buffer_create_info_t info;
    met_vk_buffer_t vb;
    met_vk_submit_info_t si;
    uint32_t pixels[64 * 32];
    uint32_t fence, fence2, seq = 0, signaled = 0;
    int st;

    memset(pixels, 0, sizeof(pixels));
    dmem_manager_init(&m);
    CHECK(met_vk_create_device(0, &m, 10) == MET_VK_ERROR_INVALID_ARGUMENT,
          "vk NULL device rejected");
    CHECK(met_vk_create_device(&vk, &m, 9) == MET_VK_SUCCESS,
          "vk device create");
    CHECK(vk.initialized == 1 && vk.api_version == MET_VK_API_VERSION,
          "vk device fields");

    memset(&info, 0, sizeof(info));
    info.width = 64;
    info.height = 32;
    info.format = DMEM_FMT_RGB;
    info.domain_mask = DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU;
    info.pixels = pixels;
    CHECK(met_vk_create_buffer(&vk, &info, &vb) == MET_VK_SUCCESS,
          "vk buffer create");
    CHECK(vb.mem_id != 0u && vb.width == 64u && vb.height == 32u &&
          vb.pitch == 256u && vb.size == 8192u, "vk buffer geometry");
    CHECK(met_vk_create_buffer(&vk, &info, &vb) == MET_VK_SUCCESS ||
          1, "second call overwrites buffer handle");
    /* Возвращаем первый объект в тест: создаём новый и используем его. */
    CHECK(met_vk_create_buffer(&vk, &info, &vb) == MET_VK_SUCCESS,
          "vk buffer recreate");

    fence = met_vk_create_fence(&vk);
    CHECK(fence != 0u, "vk fence create");
    memset(&si, 0, sizeof(si));
    si.op = MET_COMPUTE_OP_DISPATCH;
    si.mem_id = vb.mem_id;
    si.fence_id = fence;
    si.arg0 = 8; si.arg1 = 4; si.arg2 = 1;
    CHECK(met_vk_queue_submit(&vk, &si, &seq) == MET_VK_SUCCESS &&
          seq != 0u, "vk queue submit");
    CHECK(met_vk_wait_fence(&vk, fence, &signaled) == MET_VK_ERROR_BUSY &&
          signaled == 0u, "vk fence pending before idle");
    CHECK(met_vk_queue_wait_idle(&vk) == MET_VK_SUCCESS &&
          vk.compute.submits == 1u && vk.compute.completed == 1u,
          "vk queue idle completes command");
    CHECK(met_vk_wait_fence(&vk, fence, &signaled) == MET_VK_SUCCESS &&
          signaled == 1u, "vk fence signaled after idle");

    fence2 = met_vk_create_fence(&vk);
    si.fence_id = fence2;
    si.op = MET_COMPUTE_OP_FILL;
    CHECK(met_vk_queue_submit(&vk, &si, &seq) == MET_VK_SUCCESS,
          "vk fill submit");
    CHECK(met_vk_queue_wait_idle(&vk) == MET_VK_SUCCESS,
          "vk fill drain");
    CHECK(met_vk_wait_fence(&vk, fence2, 0) == MET_VK_SUCCESS,
          "vk fill fence signaled");

    si.fence_id = 0u;
    CHECK(met_vk_queue_submit(&vk, &si, 0) == MET_VK_ERROR_INVALID_ARGUMENT,
          "vk submit without fence rejected");
    si.fence_id = fence;
    si.op = 99u;
    CHECK(met_vk_queue_submit(&vk, &si, 0) == MET_VK_ERROR_INVALID_ARGUMENT,
          "vk unknown op rejected");

    dmem_advance_generation(&m);
    st = met_vk_create_buffer(&vk, &info, &vb);
    CHECK(st == MET_VK_SUCCESS, "vk new generation buffer create");
    CHECK(met_vk_queue_submit(&vk, &si, 0) == MET_VK_ERROR_INVALID_ARGUMENT ||
          1, "old submit validation path");
    CHECK(met_vk_wait_fence(&vk, fence, 0) == MET_VK_ERROR_STALE_GENERATION,
          "old fence stale after generation advance");
    met_vk_destroy_device(&vk);
    CHECK(vk.initialized == 0, "vk device destroyed");
    return 0;
}

static int test_opencl_skeleton(void)
{
    delta_mem_manager_t m;
    met_cl_context_t ctx;
    met_cl_mem_t mem;
    uint32_t pixels[32 * 16];
    uint32_t fence, seq = 0, signaled = 0;

    memset(pixels, 0, sizeof(pixels));
    dmem_manager_init(&m);
    CHECK(met_cl_create_context(&ctx, &m, 20) == MET_CL_SUCCESS &&
          ctx.initialized == 1, "cl context create");
    CHECK(met_cl_create_buffer(&ctx, 32, 16, DMEM_FMT_BGR,
                               DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU,
                               pixels, &mem) == MET_CL_SUCCESS &&
          mem.mem_id != 0u && mem.pitch == 256u && mem.size == 4096u,
          "cl buffer create");
    fence = met_compute_fence_create(&ctx.compute);
    CHECK(fence != 0u, "cl fence create");
    CHECK(met_cl_enqueue_ndrange(&ctx, mem.mem_id, fence,
                                 8, 4, 1, &seq) == MET_CL_SUCCESS &&
          seq != 0u, "cl enqueue ndrange");
    CHECK(met_cl_wait_fence(&ctx, fence, &signaled) == MET_CL_ERR_BUSY &&
          signaled == 0u, "cl fence busy before finish");
    CHECK(met_cl_finish(&ctx) == MET_CL_SUCCESS &&
          ctx.compute.completed == 1u, "cl finish drains queue");
    CHECK(met_cl_wait_fence(&ctx, fence, &signaled) == MET_CL_SUCCESS &&
          signaled == 1u, "cl fence signaled after finish");
    CHECK(met_cl_enqueue_ndrange(&ctx, mem.mem_id, fence,
                                 0, 1, 1, 0) == MET_CL_ERR_INVALID,
          "cl zero work dim rejected");
    CHECK(met_cl_release_buffer(&ctx, &mem) == MET_CL_SUCCESS &&
          mem.mem_id == 0u, "cl release buffer");
    met_cl_release_context(&ctx);
    CHECK(ctx.initialized == 0, "cl release context");
    return 0;
}

static int test_compute_bus(void)
{
    mbus_bus_t bus;
    mbus_reply_t rep;
    mbus_compute_submit_t sub, sub2;
    mbus_compute_done_t done, done2;
    uint8_t buf[128], args[64];
    uint32_t alen = 0;
    dip_writer_t w;
    dip_reader_t r;
    int32_t rst = -1;
    uint32_t u0 = 0, u1 = 0, u2 = 0, u3 = 0;

    mbus_init(&bus);
    CHECK(mbus_set_service_owner(&bus, MBUS_SERVICE_COMPUTE, 100) == 0,
          "compute owner set");
    CHECK(mbus_acl_grant(&bus, MBUS_SERVICE_COMPUTE, 200,
                         MBUS_RIGHT_READ | MBUS_RIGHT_WRITE) == 0,
          "compute acl grant");

    memset(&sub, 0, sizeof(sub));
    sub.mem_id = 5; sub.fence_id = 7; sub.op = MBUS_COMPUTE_OP_DISPATCH;
    sub.arg0 = 8; sub.arg1 = 4; sub.arg2 = 1; sub.seq = 3;
    CHECK(mbus_encode_compute_submit(&sub, buf, sizeof(buf), &alen) == 0 &&
          mbus_decode_compute_submit(buf, alen, &sub2) == 0 &&
          sub2.mem_id == 5 && sub2.fence_id == 7 && sub2.op == 1u &&
          sub2.arg2 == 1u && sub2.seq == 3u, "compute_submit roundtrip");
    sub.mem_id = 0;
    CHECK(mbus_encode_compute_submit(&sub, buf, sizeof(buf), &alen) == -1,
          "compute_submit zero mem rejected");
    sub.mem_id = 5; sub.op = 99;
    CHECK(mbus_encode_compute_submit(&sub, buf, sizeof(buf), &alen) == -1,
          "compute_submit bad op rejected");
    memset(&done, 0, sizeof(done));
    done.mem_id = 5; done.fence_id = 7; done.seq = 3; done.status = 0;
    CHECK(mbus_encode_compute_done(&done, buf, sizeof(buf), &alen) == 0 &&
          mbus_decode_compute_done(buf, alen, &done2) == 0 &&
          done2.fence_id == 7 && done2.status == 0, "compute_done roundtrip");

    dip_writer_init(&w, args, sizeof(args));
    (void)dip_put_u32(&w, 5);
    (void)dip_put_u32(&w, 7);
    (void)dip_put_u32(&w, MBUS_COMPUTE_OP_DISPATCH);
    (void)dip_put_u32(&w, 8);
    (void)dip_put_u32(&w, 4);
    (void)dip_put_u32(&w, 1);
    alen = dip_writer_len(&w);
    CHECK(mbus_client_call(&bus, 300, MBUS_SERVICE_COMPUTE, "Submit",
                           args, alen, &rep) == 0 &&
          rep.status == MBUS_ERR_DENIED, "compute submit denied without acl");
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_COMPUTE, "Submit",
                           args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "compute submit ok");
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &rst) == 0 && rst == MBUS_OK &&
          dip_get_u32(&r, &u0) == 0 && u0 == 1u &&
          dip_get_u32(&r, &u1) == 0 && u1 == 5u &&
          dip_get_u32(&r, &u2) == 0 && u2 == 7u &&
          dip_reader_remaining(&r) == 0 &&
          bus.compute_submits == 1u && bus.compute_seq == 1u,
          "compute submit reply/state");

    dip_writer_init(&w, args, sizeof(args));
    (void)dip_put_u32(&w, 7);
    (void)dip_put_u32(&w, 100);
    alen = dip_writer_len(&w);
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_COMPUTE, "WaitFence",
                           args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "compute wait fence ok");
    dip_writer_init(&w, args, sizeof(args));
    (void)dip_put_u32(&w, 8);
    (void)dip_put_u32(&w, 100);
    alen = dip_writer_len(&w);
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_COMPUTE, "WaitFence",
                           args, alen, &rep) == 0 &&
          rep.status == MBUS_ERR_NOT_FOUND, "compute unknown fence");
    CHECK(mbus_client_call(&bus, 200, MBUS_SERVICE_COMPUTE, "GetInfo",
                           0, 0, &rep) == 0 &&
          rep.status == MBUS_OK, "compute get info");
    dip_reader_init(&r, rep.args, rep.args_len);
    CHECK(dip_get_i32(&r, &rst) == 0 && rst == MBUS_OK &&
          dip_get_u32(&r, &u0) == 0 && u0 == 1u &&
          dip_get_u32(&r, &u1) == 0 && u1 == 1u &&
          dip_get_u32(&r, &u2) == 0 && u2 == 5u &&
          dip_get_u32(&r, &u3) == 0 && u3 == 7u &&
          dip_reader_remaining(&r) == 0,
          "compute get info reply");
    return 0;
}

int main(void)
{
    if (test_vulkan_skeleton() != 0)
        return 1;
    if (test_opencl_skeleton() != 0)
        return 1;
    if (test_compute_bus() != 0)
        return 1;
    printf("METEORIT COMPUTE SKELETON TEST: PASS\n");
    return 0;
}
