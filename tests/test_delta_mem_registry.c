/* tests/test_delta_mem_registry.c — host-тест системного реестра
 * DeltaMemObject (TODO 10.1.2) с mock-backend'ом (shm/KMS BO/lease). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/delta_mem.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

typedef struct mock_shm {
    int used;
    uint32_t id;
    uint32_t size;
    uint32_t pages;
} mock_shm_t;

typedef struct mock_map {
    int used;
    uint32_t id;
    int32_t pid;
    uint32_t virt;
    uint32_t pages;
    int is_fb;
} mock_map_t;

typedef struct mock_state {
    mock_shm_t shms[16];
    mock_map_t maps[64];
    uint32_t next_shm;
    uint32_t next_fb;
    int shm_destroyed;
    int fb_destroyed;
    int unmap_count;
    int fb_map_count;
    int lease_ok_pid;
    int fail_shm;
} mock_state_t;

static mock_state_t M;

static int mock_shm_create(uint32_t size, uint32_t *shm_id, uint32_t *pages)
{
    int i;
    if (M.fail_shm)
        return -1;
    for (i = 0; i < 16; i++) {
        if (!M.shms[i].used) {
            M.shms[i].used = 1;
            M.shms[i].id = ++M.next_shm;
            M.shms[i].size = size;
            M.shms[i].pages = (size + 4095u) / 4096u;
            *shm_id = M.shms[i].id;
            *pages = M.shms[i].pages;
            return 0;
        }
    }
    return -1;
}

static mock_shm_t *find_shm(uint32_t id)
{
    int i;
    for (i = 0; i < 16; i++)
        if (M.shms[i].used && M.shms[i].id == id)
            return &M.shms[i];
    return 0;
}

static int mock_shm_destroy(uint32_t shm_id)
{
    mock_shm_t *s = find_shm(shm_id);
    if (!s)
        return -1;
    s->used = 0;
    M.shm_destroyed++;
    return 0;
}

static int mock_shm_info(uint32_t shm_id, uint32_t *size, uint32_t *pages)
{
    mock_shm_t *s = find_shm(shm_id);
    if (!s)
        return -1;
    *size = s->size;
    *pages = s->pages;
    return 0;
}

static int mock_shm_map(uint32_t shm_id, int32_t pid, uint32_t *virt,
                        uint32_t *pages)
{
    mock_shm_t *s = find_shm(shm_id);
    int i;
    if (!s || pid <= 0)
        return -1;
    for (i = 0; i < 64; i++) {
        if (!M.maps[i].used) {
            M.maps[i].used = 1;
            M.maps[i].id = shm_id;
            M.maps[i].pid = pid;
            M.maps[i].virt = 0x200000u + (uint32_t)i * 0x10000u;
            M.maps[i].pages = s->pages;
            M.maps[i].is_fb = 0;
            *virt = M.maps[i].virt;
            *pages = s->pages;
            return 0;
        }
    }
    return -1;
}

static int mock_shm_unmap(uint32_t shm_id, int32_t pid, uint32_t virt,
                          uint32_t pages)
{
    int i;
    (void)pages;
    for (i = 0; i < 64; i++) {
        if (M.maps[i].used && !M.maps[i].is_fb && M.maps[i].id == shm_id &&
            M.maps[i].pid == pid && M.maps[i].virt == virt) {
            M.maps[i].used = 0;
            M.unmap_count++;
            return 0;
        }
    }
    return -1;
}

static int mock_fb_create(uint32_t width, uint32_t height, uint32_t format,
                          uint32_t flags, uint32_t *fb_id, uint32_t *pitch,
                          uint32_t *size)
{
    (void)format; (void)flags;
    if (!fb_id || !pitch || !size || width == 0 || height == 0)
        return -1;
    *fb_id = ++M.next_fb;
    *pitch = width * 4u;
    *size = *pitch * height;
    return 0;
}

static int mock_fb_destroy(uint32_t fb_id)
{
    (void)fb_id;
    M.fb_destroyed++;
    return 0;
}

static int mock_fb_map(uint32_t fb_id, int32_t pid, uint32_t *virt,
                       uint32_t *pages)
{
    int i;
    if (!fb_id || pid <= 0)
        return -1;
    for (i = 0; i < 64; i++) {
        if (!M.maps[i].used) {
            M.maps[i].used = 1;
            M.maps[i].id = fb_id;
            M.maps[i].pid = pid;
            M.maps[i].virt = 0x400000u + (uint32_t)i * 0x10000u;
            M.maps[i].pages = 4u;
            M.maps[i].is_fb = 1;
            *virt = M.maps[i].virt;
            *pages = 4u;
            M.fb_map_count++;
            return 0;
        }
    }
    return -1;
}

static int mock_fb_unmap(uint32_t fb_id, int32_t pid, uint32_t virt,
                         uint32_t pages)
{
    int i;
    (void)pages;
    for (i = 0; i < 64; i++) {
        if (M.maps[i].used && M.maps[i].is_fb && M.maps[i].id == fb_id &&
            M.maps[i].pid == pid && M.maps[i].virt == virt) {
            M.maps[i].used = 0;
            M.unmap_count++;
            return 0;
        }
    }
    return -1;
}

static int mock_lease_check(int32_t pid)
{
    return pid == M.lease_ok_pid;
}

static void mock_reset(void)
{
    memset(&M, 0, sizeof(M));
    M.lease_ok_pid = 40;
    delta_mem_registry_reset();
    {
        delta_mem_backend_t b;
        memset(&b, 0, sizeof(b));
        b.shm_create = mock_shm_create;
        b.shm_destroy = mock_shm_destroy;
        b.shm_info = mock_shm_info;
        b.shm_map = mock_shm_map;
        b.shm_unmap = mock_shm_unmap;
        b.fb_create = mock_fb_create;
        b.fb_destroy = mock_fb_destroy;
        b.fb_map = mock_fb_map;
        b.fb_unmap = mock_fb_unmap;
        b.lease_check = mock_lease_check;
        check(delta_mem_registry_init(&b) == DMEM_OK, "registry init");
    }
}

static void call_init(delta_mem_call_t *c, uint32_t op)
{
    memset(c, 0, sizeof(*c));
    c->version = DMEM_SYSCALL_VERSION;
    c->size = sizeof(*c);
    c->op = op;
}

static delta_mem_call_t make_create(uint32_t w, uint32_t h, uint32_t placement)
{
    delta_mem_call_t c;
    call_init(&c, DMEM_OP_CREATE);
    c.width = w;
    c.height = h;
    c.format = DMEM_FMT_RGB;
    c.domain_mask = DMEM_DOMAIN_ALL;
    c.placement = placement;
    c.share_rights = DMEM_RIGHT_ALL;
    return c;
}

static int run_call(int pid, delta_mem_call_t *c)
{
    return delta_mem_registry_call(pid, c);
}

static int test_core(void)
{
    delta_mem_call_t c, q;
    uint32_t mem_id, gen, shm_id;
    uint32_t virt = 0, virt2 = 0;

    mock_reset();
    /* create SYSTEM */
    c = make_create(64, 32, DMEM_PLACE_SYSTEM);
    check(run_call(10, &c) == DMEM_OK, "create system");
    mem_id = c.mem_id;
    gen = c.generation;
    shm_id = c.shm_id;
    check(mem_id > 0 && gen > 0 && shm_id > 0, "create ids");
    check(c.pitch == 256u && c.size_bytes == 8192u, "create geometry");
    check(c.placement == DMEM_PLACE_SYSTEM && (c.flags & DMEM_F_SHM),
          "create placement");
    check(c.owner_pid == 10u && c.refcount == 1u, "create owner/refcount");
    check(delta_mem_registry_owner_bytes(10) == 8192u, "owner bytes");
    check(delta_mem_registry_total_bytes() == 8192u, "total bytes");

    /* info: owner OK, non-owner denied, stale generation */
    call_init(&q, DMEM_OP_INFO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(10, &q) == DMEM_OK && q.size_bytes == 8192u, "info owner");
    call_init(&q, DMEM_OP_INFO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(20, &q) == DMEM_ERR_DENIED, "info no rights denied");
    call_init(&q, DMEM_OP_INFO);
    q.mem_id = mem_id;
    q.generation = gen + 1u;
    check(run_call(10, &q) == DMEM_ERR_STALE_GEN, "info stale generation");

    /* attach importer with limited rights/domain */
    call_init(&q, DMEM_OP_ATTACH);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ | DMEM_RIGHT_DISPLAY;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(20, &q) == DMEM_OK, "attach importer");
    call_init(&q, DMEM_OP_INFO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(20, &q) == DMEM_OK && q.rights ==
          (DMEM_RIGHT_READ | DMEM_RIGHT_DISPLAY), "info importer rights");

    /* map rights/domain enforcement */
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(20, &q) == DMEM_OK && q.map_virt != 0u, "map importer");
    virt = q.map_virt;
    check(q.map_count == 1u, "map count");
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_WRITE;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(20, &q) == DMEM_ERR_DENIED, "map write denied");
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_GPU;
    check(run_call(20, &q) == DMEM_ERR_DENIED, "map wrong domain denied");

    /* set_rights restricts new imports, existing importer keeps rights */
    call_init(&q, DMEM_OP_SET_RIGHTS);
    q.mem_id = mem_id;
    q.generation = gen;
    q.share_rights = DMEM_RIGHT_READ;
    check(run_call(10, &q) == DMEM_OK, "set rights read");
    call_init(&q, DMEM_OP_ATTACH);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_WRITE;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(21, &q) == DMEM_ERR_DENIED, "attach write denied");
    call_init(&q, DMEM_OP_ATTACH);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_CPU;
    check(run_call(21, &q) == DMEM_OK, "attach reader");
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_CPU;
    check(run_call(21, &q) == DMEM_OK && q.map_virt != 0u, "map reader");
    virt2 = q.map_virt;

    /* export metadata */
    call_init(&q, DMEM_OP_EXPORT);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(20, &q) == DMEM_OK && q.shm_id == shm_id &&
          q.pitch == 256u && q.size_bytes == 8192u &&
          q.placement == DMEM_PLACE_SYSTEM &&
          (q.flags & DMEM_F_DMABUF) != 0u &&
          q.handle == DMEM_HANDLE(gen, mem_id), "export metadata");

    /* import existing shm returns same global object and attaches */
    call_init(&q, DMEM_OP_IMPORT);
    q.shm_id = shm_id;
    q.width = 64;
    q.height = 32;
    q.pitch = 256;
    q.format = DMEM_FMT_RGB;
    q.size_bytes = 8192u;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    q.rights = DMEM_RIGHT_READ;
    check(run_call(22, &q) == DMEM_OK && q.mem_id == mem_id &&
          q.generation == gen, "import existing shm");

    /* unmap importer 20, detach */
    call_init(&q, DMEM_OP_UNMAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.map_virt = virt;
    check(run_call(20, &q) == DMEM_OK, "unmap importer");
    call_init(&q, DMEM_OP_DETACH);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(20, &q) == DMEM_OK, "detach importer");
    call_init(&q, DMEM_OP_INFO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(20, &q) == DMEM_ERR_DENIED, "detached info denied");

    /* set format owner */
    call_init(&q, DMEM_OP_SET_FORMAT);
    q.mem_id = mem_id;
    q.generation = gen;
    q.format = DMEM_FMT_BGR;
    q.pitch = 256;
    check(run_call(10, &q) == DMEM_OK && q.format == DMEM_FMT_BGR,
          "set format");

    /* stats: own + lease owner target, forbidden target */
    call_init(&q, DMEM_OP_STATS);
    check(run_call(10, &q) == DMEM_OK && q.owner_bytes == 8192u &&
          q.object_count == 1u, "stats owner");
    call_init(&q, DMEM_OP_STATS);
    q.owner_pid = 10u;
    check(run_call(40, &q) == DMEM_OK && q.owner_bytes == 8192u,
          "stats lease target");
    call_init(&q, DMEM_OP_STATS);
    q.owner_pid = 10u;
    check(run_call(20, &q) == DMEM_ERR_DENIED, "stats foreign target denied");

    /* process_exit owner 10: destroys object and unmaps maps of other pids */
    check(delta_mem_registry_process_exit(10) == 1, "owner exit removes");
    check(delta_mem_registry_owner_bytes(10) == 0u, "owner bytes cleared");
    check(M.shm_destroyed >= 1, "shm destroy on owner exit");
    check(M.unmap_count >= 2, "maps unmapped on owner exit");
    call_init(&q, DMEM_OP_INFO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(21, &q) == DMEM_ERR_NOT_FOUND, "object gone after exit");
    (void)virt2;

    /* create failure on shm backend and per-process limit */
    M.fail_shm = 1;
    c = make_create(16, 16, DMEM_PLACE_SYSTEM);
    check(run_call(10, &c) == DMEM_ERR_NO_RES, "shm create failure");
    M.fail_shm = 0;
    c = make_create(8192, 4320, DMEM_PLACE_SYSTEM);
    check(run_call(10, &c) == DMEM_ERR_NO_RES, "per-process limit");

    /* invalid version/size */
    call_init(&q, DMEM_OP_STATS);
    q.version = 99u;
    check(run_call(10, &q) == DMEM_ERR_INVALID, "invalid version");
    call_init(&q, DMEM_OP_STATS);
    q.size = 8u;
    check(run_call(10, &q) == DMEM_ERR_INVALID, "invalid size");
    return fails;
}

static int test_vram_and_exit(void)
{
    delta_mem_call_t c, q;
    uint32_t mem_id, gen, virt;

    mock_reset();
    /* VRAM object: map before bind unsupported, bind only lease owner */
    c = make_create(128, 64, DMEM_PLACE_VRAM);
    check(run_call(30, &c) == DMEM_OK, "create vram");
    mem_id = c.mem_id;
    gen = c.generation;
    check(c.fb_id == 0u && (c.flags & DMEM_F_VRAM), "vram no fb yet");
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(30, &q) == DMEM_ERR_UNSUPPORTED, "vram map before bind");
    call_init(&q, DMEM_OP_BIND_BO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(30, &q) == DMEM_ERR_DENIED, "bind without lease denied");
    call_init(&q, DMEM_OP_BIND_BO);
    q.mem_id = mem_id;
    q.generation = gen;
    check(run_call(40, &q) == DMEM_OK && q.fb_id != 0u &&
          q.pitch == 512u && q.size_bytes == 512u * 64u, "bind BO");
    check(M.fb_map_count == 0, "no fb map before map op");
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(30, &q) == DMEM_OK && q.map_virt != 0u, "vram map");
    virt = q.map_virt;
    check(M.fb_map_count == 1, "fb map called");

    /* importer 50 attaches; process_exit(30) destroys object + fb */
    call_init(&q, DMEM_OP_ATTACH);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(50, &q) == DMEM_OK, "vram attach importer");
    call_init(&q, DMEM_OP_MAP);
    q.mem_id = mem_id;
    q.generation = gen;
    q.rights = DMEM_RIGHT_READ;
    q.domain_mask = DMEM_DOMAIN_DISPLAY;
    check(run_call(50, &q) == DMEM_OK, "vram map importer");
    check(delta_mem_registry_process_exit(30) == 1, "vram owner exit");
    check(M.fb_destroyed == 1, "fb destroy on owner exit");
    check(M.unmap_count >= 2, "vram unmap on owner exit");
    (void)virt;

    /* import existing fb without registry object -> NOT_FOUND */
    call_init(&q, DMEM_OP_IMPORT);
    q.fb_id = 777u;
    check(run_call(30, &q) == DMEM_ERR_NOT_FOUND, "import unknown fb");
    return fails;
}

int main(void)
{
    test_core();
    test_vram_and_exit();
    delta_mem_registry_reset();
    if (fails) {
        printf("DELTA MEM REGISTRY TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("DELTA MEM REGISTRY TEST: PASS\n");
    return 0;
}
