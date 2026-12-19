/* programs/deltainit/deltainit.c — DeltaOS init и сервисный менеджер
 * в стиле OpenRC. Запускается как pid 1; проходит runlevels sysinit ->
 * boot -> default, поднимает сервисы и запускает сессию
 * (/system/xfce4-session.elf, иначе /system/shell.elf). */
#include "libdelta.h"

#define DI_MAX_SERVICES 16
#define DI_NAME_MAX     24
#define DI_PATH_MAX     96
#define DI_LEVEL_MAX    16

typedef struct di_service {
    char name[DI_NAME_MAX];
    char path[DI_PATH_MAX];
    char level[DI_LEVEL_MAX];
    int pid;
    int started;
    int session;
    int builtin_started;
} di_service_t;

static di_service_t g_services[DI_MAX_SERVICES];
static int g_service_count;

static void di_say(const char *s)
{
    delta_serial_print(s);
    delta_vga_print(s);
}

static void di_append(char *dst, unsigned cap, unsigned *pos, const char *s)
{
    while (s && *s && *pos + 1u < cap)
        dst[(*pos)++] = *s++;
    dst[*pos] = '\0';
}

static void di_set_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;
    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int di_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int di_file_exists(const char *path)
{
    unsigned size = 0;
    int is_dir = 0;
    if (!fs_stat(path, &size, &is_dir))
        return 0;
    return !is_dir;
}

static void di_add_service(const char *name, const char *path,
                           const char *level, int session)
{
    di_service_t *s;
    if (g_service_count >= DI_MAX_SERVICES)
        return;
    s = &g_services[g_service_count++];
    di_set_text(s->name, sizeof(s->name), name);
    di_set_text(s->path, sizeof(s->path), path);
    di_set_text(s->level, sizeof(s->level), level);
    s->pid = 0;
    s->started = 0;
    s->session = session;
    s->builtin_started = !path || !path[0];
}

static di_service_t *di_find_service(const char *name)
{
    int i;
    for (i = 0; i < g_service_count; i++) {
        if (di_streq(g_services[i].name, name))
            return &g_services[i];
    }
    return 0;
}

static void di_log_kv(const char *prefix, const char *name)
{
    char line[160];
    unsigned pos = 0;
    di_append(line, sizeof(line), &pos, prefix);
    di_append(line, sizeof(line), &pos, name);
    di_append(line, sizeof(line), &pos, "\n");
    di_say(line);
}

static int di_start_service(di_service_t *s)
{
    if (!s || s->started)
        return s ? 0 : -1;
    if (s->builtin_started) {
        s->started = 1;
        di_log_kv("[deltaInit] OpenRC service already provided by kernel: ",
                  s->name);
        return 0;
    }
    if (!di_file_exists(s->path)) {
        di_log_kv("[deltaInit] OpenRC service skip (not installed): ",
                  s->name);
        return -1;
    }
    delta_set_prog_args("");
    s->pid = delta_spawn(s->path, 0);
    if (s->pid <= 0) {
        s->pid = 0;
        di_log_kv("[deltaInit] OpenRC service failed to start: ", s->name);
        return -1;
    }
    s->started = 1;
    di_log_kv("[deltaInit] OpenRC service started: ", s->name);
    return s->pid;
}

static void di_run_level(const char *level)
{
    int i;
    for (i = 0; i < g_service_count; i++) {
        di_service_t *s = &g_services[i];
        if (!di_streq(s->level, level))
            continue;
        if (s->session)
            continue; /* сессия запускается di_run_session(): xfce4 -> shell */
        (void)di_start_service(s);
    }
}

static int di_run_session(void)
{
    di_service_t *s = di_find_service("xfce4-session");
    if (s && di_file_exists(s->path)) {
        int status = 0;
        delta_set_prog_args("");
        int pid = delta_spawn(s->path, 0);
        if (pid > 0) {
            s->pid = pid;
            s->started = 1;
            di_say("[deltaInit] session=xfce4-session (replaces shell.elf)\n");
            for (;;) {
                int r = delta_wait(pid, &status);
                if (r == pid)
                    break;
                if (r < 0)
                    break;
                delta_sleep(50);
            }
            di_say("[deltaInit] xfce4-session exited; falling back to shell.elf\n");
        } else {
            di_say("[deltaInit] xfce4-session unavailable; falling back to shell.elf\n");
        }
    } else {
        di_say("[deltaInit] xfce4-session not installed; starting shell.elf\n");
    }
    s = di_find_service("shell");
    if (!s || !di_file_exists(s->path)) {
        di_say("[deltaInit] shell.elf missing\n");
        return -1;
    }
    {
        int status = 0;
        delta_set_prog_args("");
        int pid = delta_spawn(s->path, 0);
        if (pid <= 0) {
            di_say("[deltaInit] shell.elf failed to start\n");
            return -1;
        }
        s->pid = pid;
        s->started = 1;
        di_say("[deltaInit] session=shell.elf\n");
        for (;;) {
            int r = delta_wait(pid, &status);
            if (r == pid)
                break;
            if (r < 0)
                break;
            delta_sleep(50);
        }
        di_say("[deltaInit] shell.elf exited; respawning\n");
    }
    return 0;
}

static void di_init_services(void)
{
    di_add_service("drivers", "", "sysinit", 0);
    di_add_service("devfs", "", "sysinit", 0);
    di_add_service("compositor", "/system/compositor/compositor.elf", "boot", 0);
    di_add_service("xfce4-session", "/system/xfce4-session.elf", "default", 1);
    di_add_service("shell", "/system/shell.elf", "default", 1);
}

static int di_cmd_status(void)
{
    int i;
    for (i = 0; i < g_service_count; i++) {
        di_service_t *s = &g_services[i];
        di_log_kv(s->started ? "[deltaInit] rc-status started: "
                             : "[deltaInit] rc-status stopped: ", s->name);
    }
    return 0;
}

static int di_cli(const char *args)
{
    char tok[32];
    unsigned n = 0;
    while (*args == ' ' || *args == '\t') args++;
    while (*args && *args != ' ' && *args != '\t' && n + 1 < sizeof(tok))
        tok[n++] = *args++;
    tok[n] = '\0';
    while (*args == ' ' || *args == '\t') args++;
    if (di_streq(tok, "rc-status") || di_streq(tok, "status")) {
        di_init_services();
        return di_cmd_status();
    }
    if (di_streq(tok, "rc-service")) {
        char svc[DI_NAME_MAX];
        n = 0;
        while (*args && *args != ' ' && *args != '\t' && n + 1 < sizeof(svc))
            svc[n++] = *args++;
        svc[n] = '\0';
        di_init_services();
        if (!di_find_service(svc)) {
            di_say("[deltaInit] rc-service: unknown service\n");
            return 1;
        }
        di_log_kv("[deltaInit] rc-service requested: ", svc);
        return 0;
    }
    if (di_streq(tok, "openrc") || di_streq(tok, "rc-update")) {
        di_init_services();
        di_log_kv("[deltaInit] OpenRC runlevel operation: ", tok);
        return 0;
    }
    di_say("deltaInit — OpenRC-style service manager\n"
           "Usage: deltainit [rc-status|rc-service <name> start|stop|status]\n");
    return 0;
}

int delta_main(unsigned drive)
{
    char args[256];
    unsigned n;
    (void)drive;

    n = delta_prog_args(args, sizeof(args) - 1u);
    if (n >= sizeof(args)) n = sizeof(args) - 1u;
    args[n] = '\0';
    di_say("[deltaInit] starting\n");
    (void)delta_shell_info("refresh 60");
    if (delta_getpid() != 1 && args[0]) {
        di_say("[deltaInit] CLI mode\n");
        return di_cli(args);
    }
    di_init_services();
    di_say("[deltaInit] OpenRC runlevels: sysinit -> boot -> default\n");
    di_run_level("sysinit");
    di_run_level("boot");
    di_cmd_status();
    for (;;) {
        di_run_level("default");
        if (di_run_session() != 0)
            di_say("[deltaInit] no session available\n");
        delta_sleep(500);
    }
    return 0;
}
