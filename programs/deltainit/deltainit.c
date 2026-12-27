/* programs/deltainit/deltainit.c — DeltaOS init и сервисный менеджер
 * в стиле OpenRC. Запускается как pid 1; проходит runlevels sysinit ->
 * boot -> default, поднимает сервисы и запускает текстовую сессию DeltaTerminal
 * (/system/bin/cmd.elf), которая сама запускает интерпретатор deltaos_comand_line_interpretator.elf.
 * Графический уровень поднимает meteoritd (WM/композитор), после чего
 * сессия DeltaTerminal открывает окно командной строки с обработчиком deltaos_comand_line_interpretator.elf. */
#include "libdelta.h"

#define DI_MAX_SERVICES 16
#define DI_NAME_MAX     48
#define DI_PATH_MAX     96
#define DI_LEVEL_MAX    16
#define DI_ARGS_MAX     96

typedef struct di_service {
    char name[DI_NAME_MAX];
    char path[DI_PATH_MAX];
    char level[DI_LEVEL_MAX];
    char args[DI_ARGS_MAX];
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
    (void)delta_log_send("deltaInit", s);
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
                           const char *level, const char *args,
                           int session, int builtin)
{
    di_service_t *s;
    if (g_service_count >= DI_MAX_SERVICES)
        return;
    s = &g_services[g_service_count++];
    di_set_text(s->name, sizeof(s->name), name);
    di_set_text(s->path, sizeof(s->path), path);
    di_set_text(s->level, sizeof(s->level), level);
    di_set_text(s->args, sizeof(s->args), args ? args : "");
    s->pid = 0;
    s->started = 0;
    s->session = session;
    s->builtin_started = builtin ? 1 : 0;
}

static int di_ends_with(const char *s, const char *suffix)
{
    unsigned n = 0, m = 0, i;
    if (!s || !suffix) return 0;
    while (s[n]) n++;
    while (suffix[m]) m++;
    if (m > n) return 0;
    for (i = 0; i < m; i++) {
        if (s[n - m + i] != suffix[i]) return 0;
    }
    return 1;
}

static void di_trim(char *s)
{
    char *p = s;
    unsigned n;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) {
        unsigned i = 0;
        while (p[i]) { s[i] = p[i]; i++; }
        s[i] = '\0';
    }
    n = 0;
    while (s[n]) n++;
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r'))
        s[--n] = '\0';
}

static int di_truthy(const char *s)
{
    if (!s || !*s) return 0;
    if (s[0] == '0' || s[0] == 'n' || s[0] == 'N') return 0;
    return 1;
}

static void di_parse_link(const char *filename, const char *data, unsigned len)
{
    char name[DI_NAME_MAX];
    char level[DI_LEVEL_MAX];
    char exec[DI_PATH_MAX];
    char args[DI_ARGS_MAX];
    int session = 0, builtin = 0;
    unsigned n = 0, i, li = 0;
    char line[160];

    di_set_text(level, sizeof(level), "default");
    exec[0] = '\0';
    args[0] = '\0';
    while (filename[n] && n + 1 < sizeof(name)) { name[n] = filename[n]; n++; }
    name[n] = '\0';
    if (n > 5 && di_ends_with(name, ".link")) name[n - 5] = '\0';

    for (i = 0; i <= len; i++) {
        char c = (i < len) ? data[i] : '\n';
        if (c == '\n' || c == '\r') {
            char *eq;
            if (li == 0) continue;
            line[li] = '\0';
            li = 0;
            di_trim(line);
            if (!line[0] || line[0] == '#') continue;
            eq = line;
            while (*eq && *eq != '=') eq++;
            if (*eq == '=') {
                char *key = line;
                char *val = eq + 1;
                *eq = '\0';
                di_trim(key);
                di_trim(val);
                if (di_streq(key, "level") || di_streq(key, "runlevel"))
                    di_set_text(level, sizeof(level), val);
                else if (di_streq(key, "exec") || di_streq(key, "path") ||
                         di_streq(key, "program"))
                    di_set_text(exec, sizeof(exec), val);
                else if (di_streq(key, "args") || di_streq(key, "argv"))
                    di_set_text(args, sizeof(args), val);
                else if (di_streq(key, "session"))
                    session = di_truthy(val);
                else if (di_streq(key, "builtin"))
                    builtin = di_truthy(val);
            } else if (!exec[0]) {
                di_set_text(exec, sizeof(exec), line);
            }
            continue;
        }
        if (li + 1 < sizeof(line)) line[li++] = c;
    }
    if (!exec[0] && !builtin)
        return;
    di_add_service(name, exec, level, args, session, builtin);
}

static void di_load_services(void)
{
    struct sys_dirent ents[64];
    int n, i;
    g_service_count = 0;
    n = delta_read_dir("/etc/services", ents, 64);
    if (n <= 0) {
        di_say("[deltaInit] /etc/services not found or empty\n");
        return;
    }
    for (i = 0; i < n; i++) {
        char path[128];
        char buf[512];
        unsigned len = 0, pos = 0;
        if (ents[i].is_dir || !di_ends_with(ents[i].name, ".link"))
            continue;
        di_append(path, sizeof(path), &pos, "/etc/services/");
        di_append(path, sizeof(path), &pos, ents[i].name);
        if (!fs_file_read(path, buf, sizeof(buf) - 1u, &len))
            continue;
        if (len >= sizeof(buf)) len = sizeof(buf) - 1u;
        buf[len] = '\0';
        di_parse_link(ents[i].name, buf, len);
    }
    {
        char line[160];
        unsigned pos = 0;
        di_append(line, sizeof(line), &pos, "[deltaInit] loaded /etc/services/*.link count=");
        {
            char num[12]; unsigned v = (unsigned)g_service_count, k = 0, j;
            if (!v) num[k++] = '0';
            while (v && k < sizeof(num)) { num[k++] = (char)('0' + v % 10u); v /= 10u; }
            for (j = 0; j < k; j++) {
                if (pos + 1u < sizeof(line)) line[pos++] = num[k - 1u - j];
            }
        }
        di_append(line, sizeof(line), &pos, "\n");
        di_say(line);
    }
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
    delta_set_prog_args(s->args);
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

static const char *di_basename(const char *path)
{
    const char *p = path ? path : "";
    const char *b = p;
    for (; *p; p++) {
        if (*p == '/' || *p == ':')
            b = p + 1;
    }
    return b;
}

static di_service_t *di_find_session(void)
{
    for (int i = 0; i < g_service_count; i++) {
        di_service_t *s = &g_services[i];
        if (s->session && di_file_exists(s->path))
            return s;
    }
    return 0;
}

static int di_run_session(void)
{
    di_service_t *s = di_find_session();
    const char *base;
    if (!s || !di_file_exists(s->path)) {
        di_say("[deltaInit] session program missing\n");
        return -1;
    }
    base = di_basename(s->path);
    {
        int status = 0;
        delta_set_prog_args(s->args);
        int pid = delta_spawn(s->path, 0);
        if (pid <= 0) {
            di_say("[deltaInit] session failed to start\n");
            return -1;
        }
        s->pid = pid;
        s->started = 1;
        di_log_kv("[deltaInit] session=", base);
        for (;;) {
            int r = delta_wait(pid, &status);
            if (r == pid || r < 0)
                break;
            delta_sleep(50);
        }
        di_log_kv("[deltaInit] session exited; respawning: ", base);
    }
    return 0;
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
        di_load_services();
        return di_cmd_status();
    }
    if (di_streq(tok, "rc-service")) {
        char svc[DI_NAME_MAX];
        n = 0;
        while (*args && *args != ' ' && *args != '\t' && n + 1 < sizeof(svc))
            svc[n++] = *args++;
        svc[n] = '\0';
        di_load_services();
        if (!di_find_service(svc)) {
            di_say("[deltaInit] rc-service: unknown service\n");
            return 1;
        }
        di_log_kv("[deltaInit] rc-service requested: ", svc);
        return 0;
    }
    if (di_streq(tok, "openrc") || di_streq(tok, "rc-update")) {
        di_load_services();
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
    /* Подсистема логирования действий: deltaInit использует уже
     * запущенный ядром log_system.elf (он стартует до delta-driver, чтобы
     * захватить его действия), либо запускает его сам. */
    {
        int lpid = (di_file_exists("/system/bin/log_system.elf") ||
                    delta_find_process("log_system.elf") > 0)
                       ? delta_find_process("log_system.elf") : 0;
        if (lpid <= 0 && di_file_exists("/system/bin/log_system.elf")) {
            delta_set_prog_args("");
            lpid = delta_spawn("/system/bin/log_system.elf", 0);
        }
        if (lpid > 0) {
            char line[96];
            unsigned pos = 0;
            di_append(line, sizeof(line), &pos, "[deltaInit] log_system.elf pid=");
            {
                char num[12];
                unsigned v = (unsigned)lpid, k = 0, j;
                if (!v) num[k++] = '0';
                while (v && k < sizeof(num)) { num[k++] = (char)('0' + v % 10u); v /= 10u; }
                for (j = 0; j < k; j++) {
                    if (pos + 1u < sizeof(line)) line[pos++] = num[k - 1u - j];
                }
            }
            di_append(line, sizeof(line), &pos, "\n");
            di_say(line);
        } else {
            di_say("[deltaInit] log_system.elf failed to start\n");
        }
    }
    di_load_services();
    di_say("[deltaInit] OpenRC runlevels: sysinit -> boot -> default\n");
    di_run_level("sysinit");
    di_run_level("boot");
    /* Графический уровень: meteoritd становится WM/композитором. Терминал
     * по умолчанию не запускается (cmd.link → manual) и открывается из
     * меню «Пуск»; если в /etc/services появится session=1, она стартует
     * как раньше. */
    di_run_level("graphics");
    di_cmd_status();
    for (;;) {
        di_run_level("default");
        di_run_level("graphics");
        if (di_find_session() && di_run_session() != 0)
            di_say("[deltaInit] no session available\n");
        delta_sleep(500);
    }
    return 0;
}
