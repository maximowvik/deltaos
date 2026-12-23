/* tests/test_meteorit_memory.c — host-тест этапа 4 Meteorit (DeltaMemObject). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "system/meteorit/delta_mem.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int test_pitch_and_lifecycle(void)
{
    delta_mem_manager_t m;
    delta_mem_t *o = 0, got;
    uint32_t pixels[64 * 32];

    CHECK(dmem_align_pitch(10, 32, 64) == 64, "pitch align 64");
    CHECK(dmem_align_pitch(13, 32, 256) == 256, "pitch align 256");
    CHECK(dmem_align_pitch(100, 32, 0) == 512, "default pitch align 256");
    CHECK(dmem_align_pitch(4, 32, 8) == 16, "pitch align 8");
    memset(pixels, 0, sizeof(pixels));

    dmem_manager_init(&m);
    CHECK(dmem_generation(&m) == 1u, "initial generation");
    CHECK(dmem_create(&m, 10, 64, 32, DMEM_FMT_RGB,
                      DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU, pixels, &o) == DMEM_OK,
          "create mem object");
    CHECK(o != 0 && o->mem_id != 0u && o->owner_pid == 10,
          "created object fields");
    CHECK(o->pitch == 256u && o->size == 256u * 32u,
          "object pitch/size aligned");
    CHECK(o->pixels == pixels && o->generation == 1u,
          "zero-copy pixels pointer and generation");
    CHECK(dmem_get(&m, o->mem_id, &got) == DMEM_OK &&
          got.mem_id == o->mem_id && got.pitch == 256u &&
          got.domain_mask == (DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU),
          "get object copy");
    CHECK(dmem_check(&m, o->mem_id, 10, DMEM_DOMAIN_GPU) == DMEM_OK,
          "owner domain check");
    CHECK(dmem_check(&m, o->mem_id, 20, DMEM_DOMAIN_GPU) == DMEM_ERR_DENIED,
          "foreign check denied before attach");
    CHECK(dmem_attach(&m, o->mem_id, 20, DMEM_DOMAIN_GPU) == DMEM_OK,
          "shared attach foreign pid");
    CHECK(dmem_check(&m, o->mem_id, 20, DMEM_DOMAIN_GPU) == DMEM_OK,
          "import domain allowed");
    CHECK(dmem_check(&m, o->mem_id, 20, DMEM_DOMAIN_CPU) == DMEM_ERR_DENIED,
          "import does not grant other domains");
    CHECK(dmem_attach(&m, o->mem_id, 21, DMEM_DOMAIN_DISPLAY) ==
          DMEM_ERR_INVALID, "attach domain not in object mask");
    CHECK(dmem_detach(&m, o->mem_id, 20) == DMEM_OK,
          "detach import");
    CHECK(dmem_check(&m, o->mem_id, 20, DMEM_DOMAIN_GPU) == DMEM_ERR_DENIED,
          "detached import denied");
    CHECK(dmem_attach(&m, o->mem_id, 10, DMEM_DOMAIN_CPU) == DMEM_OK &&
          dmem_detach(&m, o->mem_id, 10) == DMEM_OK,
          "owner attach/detach");
    CHECK(dmem_destroy(&m, o->mem_id, 20) == DMEM_ERR_DENIED,
          "destroy foreign denied");

    /* Занятость объекта блокирует destroy (backpressure/fence). */
    o->pending_ops = 1u;
    CHECK(dmem_destroy(&m, o->mem_id, 10) == DMEM_ERR_BUSY,
          "destroy busy rejected");
    o->pending_ops = 0u;
    CHECK(dmem_destroy(&m, o->mem_id, 10) == DMEM_OK &&
          dmem_get(&m, o->mem_id, &got) == DMEM_ERR_NOT_FOUND,
          "destroy owner");
    CHECK(dmem_set_format(&m, 999u, DMEM_FMT_BGR, 0) == DMEM_ERR_NOT_FOUND,
          "missing object error");

    /* format/pitch validation */
    CHECK(dmem_create(&m, 11, 32, 16, DMEM_FMT_RGB, DMEM_DOMAIN_ALL, 0, &o) ==
          DMEM_OK, "create second");
    CHECK(dmem_set_format(&m, o->mem_id, DMEM_FMT_BGR, 0) == DMEM_OK &&
          o->format == DMEM_FMT_BGR && o->pitch == 256u &&
          o->size == 256u * 16u, "set format default aligned pitch");
    CHECK(dmem_set_format(&m, o->mem_id, DMEM_FMT_BGR, 120u) ==
          DMEM_ERR_ALIGN, "pitch smaller than width*4 rejected");
    CHECK(dmem_set_format(&m, o->mem_id, DMEM_FMT_BGR, 142u) ==
          DMEM_ERR_ALIGN, "pitch not 4-byte aligned rejected");

    /* Очистка при завершении процесса-владельца/импортёра. */
    CHECK(dmem_attach(&m, o->mem_id, 20, DMEM_DOMAIN_CPU) == DMEM_OK,
          "attach before exit");
    CHECK(dmem_process_exit(&m, 20) == 0, "exit importer keeps object");
    CHECK(dmem_check(&m, o->mem_id, 20, DMEM_DOMAIN_CPU) == DMEM_ERR_DENIED,
          "importer rights removed");
    CHECK(dmem_process_exit(&m, 11) == 1, "owner exit removes object");
    CHECK(dmem_get(&m, o->mem_id, &got) == DMEM_ERR_NOT_FOUND,
          "object gone after owner exit");

    /* Поколения: старые хендлы отклоняются. */
    CHECK(dmem_create(&m, 12, 16, 16, DMEM_FMT_RGB, DMEM_DOMAIN_GPU, 0, &o) ==
          DMEM_OK, "create before generation advance");
    dmem_advance_generation(&m);
    CHECK(dmem_generation(&m) == 2u, "generation advanced");
    CHECK(dmem_check(&m, o->mem_id, 12, DMEM_DOMAIN_GPU) ==
          DMEM_ERR_STALE_GEN, "stale check rejected");
    CHECK(dmem_get(&m, o->mem_id, &got) == DMEM_ERR_STALE_GEN,
          "stale get rejected");
    CHECK(dmem_attach(&m, o->mem_id, 12, DMEM_DOMAIN_GPU) ==
          DMEM_ERR_STALE_GEN, "stale attach rejected");
    CHECK(dmem_create(&m, 12, 16, 16, DMEM_FMT_RGB, DMEM_DOMAIN_GPU, 0, &o) ==
          DMEM_OK && o->generation == 2u, "new object in new generation");
    return 0;
}

static int test_fences_sync_queue(void)
{
    delta_mem_manager_t m;
    delta_mem_t *o = 0;
    delta_sync_t *s = 0, sg;
    uint32_t fence, signaled = 0, gen = 0;
    int32_t owner = 0;
    delta_cmd_t cmd;
    uint32_t i;

    dmem_manager_init(&m);
    CHECK(dmem_create(&m, 10, 16, 16, DMEM_FMT_RGB,
                      DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU, 0, &o) == DMEM_OK,
          "create for sync");
    fence = dmem_fence_create(&m, 10);
    CHECK(fence != 0u, "fence create");
    CHECK(dmem_fence_check(&m, fence) == 0, "new fence pending");
    CHECK(dmem_fence_info(&m, fence, &signaled, &gen, &owner) == DMEM_OK &&
          signaled == 0u && gen == 1u && owner == 10, "fence info");
    CHECK(dmem_fence_signal(&m, fence) == DMEM_OK &&
          dmem_fence_check(&m, fence) == 1, "fence signal");
    CHECK(dmem_fence_signal(&m, 999u) == DMEM_ERR_NOT_FOUND,
          "signal missing fence");
    CHECK(dmem_fence_info(&m, 999u, &signaled, &gen, &owner) ==
          DMEM_ERR_NOT_FOUND, "info missing fence");

    CHECK(dsync_create(&m, o->mem_id, 10, &s) == DMEM_OK &&
          s != 0 && s->id != 0u && s->fence_id != 0u,
          "sync create");
    CHECK(dsync_wait(&m, s->id, 0) == DMEM_ERR_BUSY,
          "unsignaled sync wait busy");
    CHECK(dsync_signal(&m, s->id) == DMEM_OK &&
          dsync_wait(&m, s->id, 0) == DMEM_OK, "sync signal/wait");
    CHECK(dmem_fence_check(&m, s->fence_id) == 1,
          "sync signals its fence");
    CHECK(dsync_get(&m, s->id, &sg) == DMEM_OK && sg.state == 1u &&
          sg.mem_id == o->mem_id, "sync get");
    CHECK(dsync_release(&m, s->id, 20) == DMEM_ERR_DENIED,
          "release foreign denied");
    CHECK(dsync_release(&m, s->id, 10) == DMEM_OK,
          "release owner");
    CHECK(dsync_get(&m, s->id, &sg) == DMEM_ERR_NOT_FOUND,
          "released sync gone");

    /* cmd_queue: квота/backpressure, порядок, завершение. */
    cmdq_init(&m.queue);
    for (i = 0; i < DMEM_MAX_CMDS + 2u; i++) {
        CHECK(cmdq_submit(&m, 7u + i, o->mem_id, 0u, i, 0u, 0u) == DMEM_OK,
              "submit cmd");
    }
    CHECK(cmdq_count(&m.queue) == DMEM_MAX_CMDS &&
          m.queue.dropped == 2u, "cmd queue backpressure drops oldest");
    CHECK(cmdq_peek(&m.queue, &cmd) == DMEM_OK && cmd.op == 9u &&
          cmd.arg0 == 2u, "oldest pending command is first kept");
    CHECK(cmdq_pop(&m.queue, &cmd) == DMEM_OK && cmd.op == 9u &&
          cmd.arg0 == 2u, "cmd pop order");
    CHECK(cmdq_count(&m.queue) == DMEM_MAX_CMDS - 1u, "count after pop");
    CHECK(cmdq_complete(&m.queue) == DMEM_OK &&
          m.queue.completed == 1u, "cmd complete");
    while (cmdq_pop(&m.queue, &cmd) == DMEM_OK)
        (void)cmdq_complete(&m.queue);
    CHECK(cmdq_count(&m.queue) == 0u &&
          cmdq_pop(&m.queue, &cmd) == DMEM_ERR_NOT_FOUND,
          "empty queue");
    CHECK(m.queue.submitted == DMEM_MAX_CMDS + 2u &&
          m.queue.completed == DMEM_MAX_CMDS, "queue counters");

    /* Поколения инвалидируют fence/sync/cmd queue. */
    dmem_advance_generation(&m);
    CHECK(dmem_fence_check(&m, fence) == DMEM_ERR_STALE_GEN,
          "fence stale after generation advance");
    CHECK(cmdq_count(&m.queue) == 0u, "queue reset on new generation");
    return 0;
}


static int test_budget_and_pitch256(void)
{
    delta_mem_manager_t m;
    delta_mem_t *o = 0, *o2 = 0;

    dmem_manager_init(&m);
    /* Объект больше бюджета процесса отклоняется до выделения shm. */
    CHECK(dmem_create(&m, 61, 8192, 4320, DMEM_FMT_RGB, DMEM_DOMAIN_ALL,
                      0, &o) == DMEM_ERR_NO_RES,
          "object exceeding per-process budget rejected");
    CHECK(o == 0, "rejected object not created");
    CHECK(dmem_create(&m, 61, 4096, 2160, DMEM_FMT_RGB, DMEM_DOMAIN_ALL,
                      0, &o) == DMEM_OK, "first large object accepted");
    CHECK(dmem_create(&m, 61, 4096, 2160, DMEM_FMT_RGB, DMEM_DOMAIN_ALL,
                      0, &o2) == DMEM_ERR_NO_RES,
          "second object over budget rejected");
    CHECK(dmem_destroy(&m, o->mem_id, 61) == DMEM_OK,
          "destroy first large object");
    CHECK(dmem_owner_bytes(&m, 61) == 0u, "owner bytes freed after destroy");

    /* pitch должен быть выровнен на 256 байт на всех уровнях. */
    CHECK(dmem_create(&m, 62, 32, 16, DMEM_FMT_RGB, DMEM_DOMAIN_ALL,
                      0, &o) == DMEM_OK, "create pitch256 object");
    CHECK(dmem_set_format(&m, o->mem_id, DMEM_FMT_BGR, 512u) == DMEM_OK &&
          o->pitch == 512u, "512-byte pitch accepted");
    CHECK(dmem_set_format(&m, o->mem_id, DMEM_FMT_BGR, 384u) ==
          DMEM_ERR_ALIGN, "non-256 pitch rejected");
    CHECK(dmem_destroy(&m, o->mem_id, 62) == DMEM_OK, "cleanup pitch object");
    return 0;
}
int main(void)
{
    if (test_pitch_and_lifecycle() != 0)
        return 1;
    if (test_fences_sync_queue() != 0)
        return 1;
    if (test_budget_and_pitch256() != 0)
        return 1;
    printf("METEORIT MEMORY TEST: PASS\n");
    return 0;
}
