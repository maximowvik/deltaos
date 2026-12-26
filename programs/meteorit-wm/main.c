/* programs/meteorit-wm/main.c — клиент политики окон Meteorit.
 *
 * Пункт 5.2: отдельный бинарник без #include main.c. Подключается к
 * серверу meteoritd по существующему MD_IPC и использует WM-операции
 * MD_OP_WM_* для чтения списка окон/фокуса/декораций и управления ими. */
#include "libdelta.h"
#include "system/meteoritd/meteoritd.h"
#include "system/meteoritd/meteoritd_ipc.h"

static int32_t g_server_pid;
static uint32_t g_generation;
static uint32_t g_seq;

static void wm_zero(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--)
        *b++ = 0u;
}

static void wm_put_str(char *buf, unsigned *pos, unsigned cap, const char *s)
{
    while (s && *s && *pos + 1u < cap)
        buf[(*pos)++] = *s++;
    if (pos && *pos < cap)
        buf[*pos] = '\0';
}

static void wm_put_uint(char *buf, unsigned *pos, unsigned cap, uint32_t v)
{
    char tmp[12];
    unsigned n = 0u, i;
    if (v == 0u)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0u; i < n && *pos + 1u < cap; i++)
        buf[(*pos)++] = tmp[n - 1u - i];
    if (pos && *pos < cap)
        buf[*pos] = '\0';
}

static void wm_log(const char *s)
{
    delta_serial_print(s);
}

static int32_t wm_find_server(void)
{
    int32_t pid = (int32_t)delta_find_process("meteoritd.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteoritd");
    return pid;
}

static int wm_call(uint16_t op, const uint32_t args[6], uint32_t out[6],
                   int32_t *status_out)
{
    md_ipc_msg_t req, resp;
    unsigned i, tries;
    if (g_server_pid <= 0)
        return -1;
    wm_zero(&req, (unsigned)sizeof(req));
    req.magic = MD_IPC_MAGIC;
    req.kind = MD_IPC_KIND_REQ;
    req.op = op;
    req.pid = delta_getpid();
    req.seq = ++g_seq;
    req.generation = g_generation;
    req.status = 0;
    req.flags = 0u;
    req.damage_count = 0u;
    req.wire_version = 0u;
    for (i = 0u; i < 6u; i++)
        req.v[i] = args ? args[i] : 0u;
    if (md_ipc_send_msg(g_server_pid, MD_IPC_REQ_TYPE, &req) != 0)
        return -1;
    for (tries = 0u; tries < 300u; tries++) {
        if (md_ipc_recv_msg(MD_IPC_RESP_TYPE, &resp) == 0 &&
            resp.seq == req.seq) {
            if (status_out)
                *status_out = resp.status;
            if (out) {
                for (i = 0u; i < 6u; i++)
                    out[i] = resp.v[i];
            }
            return 0;
        }
        delta_yield();
        delta_sleep(2u);
    }
    return -1;
}

static int wm_attach(void)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t out[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    char line[192];
    unsigned pos = 0u;

    g_generation = 0u;
    if (wm_call(MD_OP_WM_ATTACH, args, out, &st) != 0 || st != MD_OK)
        return -1;
    g_generation = out[0];
    wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: ATTACHED pid=");
    wm_put_uint(line, &pos, sizeof(line), (uint32_t)delta_getpid());
    wm_put_str(line, &pos, sizeof(line), " gen=");
    wm_put_uint(line, &pos, sizeof(line), out[0]);
    wm_put_str(line, &pos, sizeof(line), " size=");
    wm_put_uint(line, &pos, sizeof(line), out[1]);
    wm_put_str(line, &pos, sizeof(line), "x");
    wm_put_uint(line, &pos, sizeof(line), out[2]);
    wm_put_str(line, &pos, sizeof(line), " windows=");
    wm_put_uint(line, &pos, sizeof(line), out[3]);
    wm_put_str(line, &pos, sizeof(line), " focus=");
    wm_put_uint(line, &pos, sizeof(line), out[4]);
    wm_put_str(line, &pos, sizeof(line), "\n");
    wm_log(line);
    return 0;
}

static int wm_connect(void)
{
    for (;;) {
        int32_t pid = wm_find_server();
        if (pid > 0) {
            g_server_pid = pid;
            if (wm_attach() == 0)
                return 0;
        }
        delta_sleep(50u);
        delta_yield();
    }
}

static void wm_log_surfaces(uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count && i < 16u; i++) {
        uint32_t a[6] = {i, 0u, 0u, 0u, 0u, 0u};
        uint32_t p[6] = {0, 0, 0, 0, 0, 0};
        uint32_t f[6] = {0, 0, 0, 0, 0, 0};
        int32_t st = 0;
        char line[224];
        unsigned pos = 0u;
        a[1] = 0u;
        if (wm_call(MD_OP_WM_SURFACE, a, p, &st) != 0 || st != MD_OK)
            continue;
        a[1] = 1u;
        if (wm_call(MD_OP_WM_SURFACE, a, f, &st) != 0 || st != MD_OK)
            continue;
        wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: window id=");
        wm_put_uint(line, &pos, sizeof(line), p[0]);
        wm_put_str(line, &pos, sizeof(line), " owner=");
        wm_put_uint(line, &pos, sizeof(line), p[1]);
        wm_put_str(line, &pos, sizeof(line), " geom=");
        wm_put_uint(line, &pos, sizeof(line), p[2]);
        wm_put_str(line, &pos, sizeof(line), ",");
        wm_put_uint(line, &pos, sizeof(line), p[3]);
        wm_put_str(line, &pos, sizeof(line), ",");
        wm_put_uint(line, &pos, sizeof(line), p[4]);
        wm_put_str(line, &pos, sizeof(line), "x");
        wm_put_uint(line, &pos, sizeof(line), p[5]);
        wm_put_str(line, &pos, sizeof(line), " flags=");
        wm_put_uint(line, &pos, sizeof(line), f[0]);
        wm_put_str(line, &pos, sizeof(line), " focused=");
        wm_put_uint(line, &pos, sizeof(line), f[3]);
        wm_put_str(line, &pos, sizeof(line), "\n");
        wm_log(line);
    }
}

int delta_main(unsigned drive)
{
    uint32_t last_count = 0xFFFFFFFFu;
    uint32_t last_focus = 0xFFFFFFFFu;
    int focus_tested = 0;
    (void)drive;

    wm_connect();
    for (;;) {
        uint32_t args[6] = {0, 0, 0, 0, 0, 0};
        uint32_t out[6] = {0, 0, 0, 0, 0, 0};
        int32_t st = 0;
        if (wm_call(MD_OP_WM_COUNT, args, out, &st) != 0 || st != MD_OK) {
            g_generation = 0u;
            g_server_pid = 0;
            wm_connect();
            last_count = 0xFFFFFFFFu;
            last_focus = 0xFFFFFFFFu;
            focus_tested = 0;
            continue;
        }
        {
            uint32_t count = out[0], focus = out[1];
            if (count != last_count || focus != last_focus) {
                char line[128];
                unsigned pos = 0u;
                last_count = count;
                last_focus = focus;
                wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: COUNT n=");
                wm_put_uint(line, &pos, sizeof(line), count);
                wm_put_str(line, &pos, sizeof(line), " focus=");
                wm_put_uint(line, &pos, sizeof(line), focus);
                wm_put_str(line, &pos, sizeof(line), "\n");
                wm_log(line);
                wm_log_surfaces(count);
            }
            if (!focus_tested && focus != 0u) {
                uint32_t fa[6] = {focus, 0, 0, 0, 0, 0};
                uint32_t fo[6] = {0, 0, 0, 0, 0, 0};
                if (wm_call(MD_OP_WM_FOCUS, fa, fo, &st) == 0 && st == MD_OK) {
                    char line[96];
                    unsigned pos = 0u;
                    wm_put_str(line, &pos, sizeof(line),
                               "METEORIT-WM: focus ok id=");
                    wm_put_uint(line, &pos, sizeof(line), focus);
                    wm_put_str(line, &pos, sizeof(line), "\n");
                    wm_log(line);
                }
                focus_tested = 1;
            }
        }
        delta_sleep(500u);
    }
    return 0;
}
