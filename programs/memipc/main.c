/* programs/memipc/main.c — межпроцессная проверка DeltaMemObject через
 * kernel shm (этап 4.1.5): parent создаёт объект >64 КиБ, рисует в него;
 * child импортирует shm_id, проверяет данные/выравнивание и пишет метку;
 * parent видит изменения в своей mapping (zero-copy между процессами). */

#include "libdelta.h"
#include "system/meteorit/delta_mem.h"

#define MEMIPC_INFO_PATH "/system/services/meteoritd/memipc.info"
#define MEMIPC_WIDTH     300u
#define MEMIPC_HEIGHT    240u
#define MEMIPC_FORMAT    DMEM_FMT_RGB
#define MEMIPC_DOMAIN    (DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU | DMEM_DOMAIN_DISPLAY)
#define MEMIPC_SENTINEL  0xABC00DEFu
#define MEMIPC_CHILD_PX  0x00C0FFEEu

static void mip_say(const char *s)
{
    delta_serial_print(s);
}

static void mip_uint(char *buf, unsigned *pos, unsigned cap, uint32_t v)
{
    char tmp[12];
    unsigned n = 0, i;
    if (v == 0u)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n; i++) {
        if (*pos + 1u < cap)
            buf[(*pos)++] = tmp[n - 1u - i];
    }
    if (cap)
        buf[*pos < cap ? *pos : cap - 1u] = '\0';
}

static void mip_str(char *buf, unsigned *pos, unsigned cap, const char *s)
{
    while (s && *s) {
        if (*pos + 1u < cap)
            buf[(*pos)++] = *s;
        s++;
    }
    if (cap)
        buf[*pos < cap ? *pos : cap - 1u] = '\0';
}

static int mip_has(const char *args, const char *needle)
{
    unsigned i, j;
    for (i = 0; args && args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
    }
    return 0;
}

static int mip_parse_u32(const char *s, unsigned *pos, uint32_t *out)
{
    uint32_t v = 0;
    int digits = 0;
    while (s[*pos] == ' ' || s[*pos] == '\t')
        (*pos)++;
    while (s[*pos] >= '0' && s[*pos] <= '9') {
        if (v > 100000000u)
            return 0;
        v = v * 10u + (uint32_t)(s[*pos] - '0');
        (*pos)++;
        digits = 1;
    }
    if (!digits)
        return 0;
    *out = v;
    return 1;
}

static int mip_child(void)
{
    char buf[128];
    unsigned len = 0, pos = 0;
    uint32_t shm_id = 0, size = 0, pitch = 0, width = 0, height = 0, format = 0;
    delta_mem_manager_t dm;
    delta_mem_t *obj = 0;
    uint32_t *px;
    uint32_t stride;

    if (!fs_file_read(MEMIPC_INFO_PATH, buf, sizeof(buf) - 1u, &len)) {
        mip_say("MEMIPC: FAIL child read-info\n");
        return 1;
    }
    buf[len] = '\0';
    if (!mip_parse_u32(buf, &pos, &shm_id) ||
        !mip_parse_u32(buf, &pos, &size) ||
        !mip_parse_u32(buf, &pos, &pitch) ||
        !mip_parse_u32(buf, &pos, &width) ||
        !mip_parse_u32(buf, &pos, &height) ||
        !mip_parse_u32(buf, &pos, &format) ||
        shm_id == 0u || pitch < width * 4u || size < pitch * height) {
        mip_say("MEMIPC: FAIL child parse\n");
        return 1;
    }
    dmem_manager_init(&dm);
    if (dmem_os_import(&dm, delta_getpid(), shm_id, size, width, height,
                       pitch, format, MEMIPC_DOMAIN, &obj) != DMEM_OK ||
        !obj || !obj->pixels || obj->pitch != pitch) {
        mip_say("MEMIPC: FAIL child import\n");
        return 1;
    }
    px = (uint32_t *)obj->pixels;
    stride = pitch / 4u;
    if (px[0] != MEMIPC_SENTINEL || px[stride - 1u] != 0xDEADBEEFu ||
        px[stride + 5u] != 0x00112233u) {
        mip_say("MEMIPC: FAIL child data/pitch\n");
        (void)dmem_os_release(&dm, obj->mem_id, delta_getpid(), 0);
        return 1;
    }
    /* Метка для parent: общий физический кадр kernel shm. */
    px[10u * stride + 10u] = MEMIPC_CHILD_PX;
    if (dmem_os_release(&dm, obj->mem_id, delta_getpid(), 0) != DMEM_OK) {
        mip_say("MEMIPC: FAIL child release\n");
        return 1;
    }
    mip_say("MEMIPC: CHILD PASS\n");
    return 0;
}

static int mip_parent(void)
{
    char args[64], info[128];
    unsigned pos = 0;
    delta_mem_manager_t dm;
    delta_mem_t *obj = 0;
    uint32_t *px, stride;
    uint32_t y, x;
    int pid, status = -1, r;

    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    dmem_manager_init(&dm);
    if (dmem_os_create(&dm, delta_getpid(), MEMIPC_WIDTH, MEMIPC_HEIGHT,
                       MEMIPC_FORMAT, MEMIPC_DOMAIN, &obj) != DMEM_OK ||
        !obj || !obj->pixels || obj->shm_id == 0u ||
        obj->shm_pages <= 16u) {
        mip_say("MEMIPC: FAIL parent create\n");
        return 1;
    }
    px = (uint32_t *)obj->pixels;
    stride = obj->pitch / 4u;
    if (obj->pitch < MEMIPC_WIDTH * 4u || stride == 0u) {
        mip_say("MEMIPC: FAIL parent pitch\n");
        return 1;
    }
    for (y = 0; y < MEMIPC_HEIGHT; y++)
        for (x = 0; x < MEMIPC_WIDTH; x++)
            px[y * stride + x] = 0x00112233u;
    px[0] = MEMIPC_SENTINEL;
    px[stride - 1u] = 0xDEADBEEFu;

    mip_str(info, &pos, sizeof(info), "");
    mip_uint(info, &pos, sizeof(info), obj->shm_id);
    mip_str(info, &pos, sizeof(info), " ");
    mip_uint(info, &pos, sizeof(info), obj->size);
    mip_str(info, &pos, sizeof(info), " ");
    mip_uint(info, &pos, sizeof(info), obj->pitch);
    mip_str(info, &pos, sizeof(info), " ");
    mip_uint(info, &pos, sizeof(info), obj->width);
    mip_str(info, &pos, sizeof(info), " ");
    mip_uint(info, &pos, sizeof(info), obj->height);
    mip_str(info, &pos, sizeof(info), " ");
    mip_uint(info, &pos, sizeof(info), obj->format);
    mip_str(info, &pos, sizeof(info), "\n");
    if (!fs_file_write(MEMIPC_INFO_PATH, info, pos)) {
        mip_say("MEMIPC: FAIL parent write-info\n");
        return 1;
    }
    delta_set_prog_args("child");
    pid = delta_spawn("/programs/memipc.elf", 0);
    delta_set_prog_args("");
    if (pid <= 0) {
        mip_say("MEMIPC: FAIL spawn\n");
        return 1;
    }
    r = delta_wait(pid, &status);
    if (r != pid || status != 0) {
        mip_say("MEMIPC: FAIL wait\n");
        return 1;
    }
    if (px[10u * stride + 10u] != MEMIPC_CHILD_PX ||
        px[0] != MEMIPC_SENTINEL || px[stride - 1u] != 0xDEADBEEFu ||
        px[stride + 5u] != 0x00112233u) {
        mip_say("MEMIPC: FAIL cross-process/zero-copy\n");
        return 1;
    }
    {
        char line[160];
        unsigned p = 0;
        mip_str(line, &p, sizeof(line), "MEMIPC: PASS shm=");
        mip_uint(line, &p, sizeof(line), obj->shm_id);
        mip_str(line, &p, sizeof(line), " size=");
        mip_uint(line, &p, sizeof(line), obj->size);
        mip_str(line, &p, sizeof(line), " pages=");
        mip_uint(line, &p, sizeof(line), obj->shm_pages);
        mip_str(line, &p, sizeof(line), " pitch=");
        mip_uint(line, &p, sizeof(line), obj->pitch);
        mip_str(line, &p, sizeof(line), " cross_process=ok zero_copy=ok\n");
        mip_say(line);
    }
    (void)dmem_os_release(&dm, obj->mem_id, delta_getpid(), 1);
    return 0;
}

int delta_main(unsigned drive)
{
    char args[64];
    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    if (mip_has(args, "child"))
        return mip_child();
    return mip_parent();
}
