/* delta-driver — управление внешними пакетами драйверов /system/drivers.
 * Пункт 2.4: отдельная ELF-программа в /system/bin/delta-driver.elf.
 * Читает политику автозагрузки из /etc/drivers.conf, проверяет наличие
 * устройства через SYS_HW_MATCH и загружает только подходящие пакеты. */
#include "libdelta.h"
#include "kernel/drv_ipc.h"

#define DRV_CFG_PATH   "/etc/drivers.conf"
#define DRV_CFG_CAP    8192u
#define DRV_CFG_LINE_CAP 256u
#define DRV_MAX_POLICY 64u
#define DRV_NAME_CAP   20u
#define DRV_MATCH_CAP  256u
#define DRV_OUT_CAP    320u
#define DRV_PKG_MAX    64u
#define DRV_HOTPLUG_POLL_MS 1000u

typedef struct drv_policy {
    char name[DRV_NAME_CAP];
    char match[DRV_MATCH_CAP];
    int autoload;
    int configured;
} drv_policy_t;

static drv_policy_t g_policy[DRV_MAX_POLICY];
static unsigned g_policy_count;
static char g_cfg[DRV_CFG_CAP];
static unsigned g_cfg_len;

static char drv_capture_buf[4096];
static unsigned drv_capture_len;
static int drv_capture_on;

static unsigned drv_strlen(const char *s)
{
    unsigned n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int drv_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int drv_is_usb_hcd(const char *name)
{
    return drv_streq(name, "usb-uhci") || drv_streq(name, "usb-ohci") ||
           drv_streq(name, "usb-ehci") || drv_streq(name, "usb-xhci");
}

static void drv_copy(char *dst, unsigned cap, const char *src)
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

static void drv_append(char *dst, unsigned cap, unsigned *pos, const char *src)
{
    unsigned i = 0;
    if (!dst || !pos || !src)
        return;
    while (src[i] && *pos + 1 < cap) {
        dst[*pos] = src[i];
        *pos += 1;
        i++;
    }
    if (cap)
        dst[*pos] = '\0';
}

static void drv_append_char(char *dst, unsigned cap, unsigned *pos, char c)
{
    if (!dst || !pos || *pos + 1 >= cap)
        return;
    dst[*pos] = c;
    *pos += 1;
    dst[*pos] = '\0';
}

static void drv_append_uint(char *dst, unsigned cap, unsigned *pos, unsigned v)
{
    char tmp[12];
    unsigned n = 0;
    if (v == 0) {
        drv_append_char(dst, cap, pos, '0');
        return;
    }
    while (v > 0 && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0)
        drv_append_char(dst, cap, pos, tmp[--n]);
}

static void drv_capture_append(const char *s)
{
    if (!s || !drv_capture_on)
        return;
    while (*s && drv_capture_len + 1u < sizeof(drv_capture_buf))
        drv_capture_buf[drv_capture_len++] = *s++;
    drv_capture_buf[drv_capture_len] = '\0';
}

static void drv_out(const char *s, int to_vga, int to_serial)
{
    if (drv_capture_on) {
        drv_capture_append(s);
        return;
    }
    if (to_vga)
        delta_vga_print(s);
    if (to_serial)
        delta_serial_print(s);
    (void)delta_log_send("delta-driver", s);
}

static const char *drv_state_name(int state)
{
    if (state == USRDRV_STATE_RUNNING)
        return "RUNNING";
    if (state == USRDRV_STATE_STOPPED)
        return "STOPPED";
    if (state == USRDRV_STATE_CRASHED)
        return "CRASHED";
    if (state == USRDRV_STATE_FAILED)
        return "FAILED";
    return "UNKNOWN";
}

static void drv_policy_add(const char *name, const char *match, int autoload)
{
    unsigned i;
    if (!name || !name[0] || g_policy_count >= DRV_MAX_POLICY)
        return;
    for (i = 0; i < g_policy_count; i++) {
        if (drv_streq(g_policy[i].name, name))
            break;
    }
    if (i == g_policy_count)
        g_policy_count++;
    drv_copy(g_policy[i].name, sizeof(g_policy[i].name), name);
    drv_copy(g_policy[i].match, sizeof(g_policy[i].match), match ? match : "");
    g_policy[i].autoload = autoload;
    g_policy[i].configured = 0;
}

static void drv_policy_defaults(void)
{
    drv_policy_add("intel-hda", "pci-class:0403", 1);
    drv_policy_add("es1371", "pci:1274:1371|pci:1274:5000", 1);
    drv_policy_add("qemu-ac97", "pci:8086:2415", 1);
    drv_policy_add("sb16", "sb16:0x220", 1);
    drv_policy_add("qemu-vga", "pci:1234:1111", 1);
    drv_policy_add("virtio-gpu", "pci:1af4:1050", 1);
    drv_policy_add("e1000", "pci:8086:100e|pci:8086:100f|pci:8086:1004", 1);
    drv_policy_add("vboxguest", "pci:80ee:cafe", 1);
    drv_policy_add("vboxvideo", "pci:80ee:beef|pci:15ad:0405", 1);
    drv_policy_add("amd-gpu", "pci-vendor:1002", 1);
    drv_policy_add("amd-stoney", "pci:1002:98e4", 0);
    drv_policy_add("drm-kms", "any", 1);
    drv_policy_add("stdvga", "none", 0);
    drv_policy_add("usb-uhci", "pci-class:0c0300", 1);
    drv_policy_add("usb-ohci", "pci-class:0c0310", 1);
    drv_policy_add("usb-ehci", "pci-class:0c0320", 1);
    drv_policy_add("usb-xhci", "pci-class:0c0330", 1);
    drv_policy_add("cd-dvd", "cdrom", 1);
    drv_policy_add("acpi", "acpi", 1);
    drv_policy_add("intel-host", "pci:8086:1237|pci:8086:29c0", 1);
    drv_policy_add("intel-lpc", "pci:8086:7000|pci:8086:7110|pci:8086:2440|pci:8086:24d0|pci:8086:27b8|pci:8086:2918|pci:8086:3a18", 1);
    drv_policy_add("piix4-smbus", "pci:8086:7113", 1);
    drv_policy_add("i801-smbus", "pci:8086:2413|pci:8086:2443|pci:8086:24c3|pci:8086:24d3|pci:8086:266a|pci:8086:27da|pci:8086:283e|pci:8086:2930|pci:8086:3a30", 1);
    drv_policy_add("amd-host", "pci:1022:1100|pci:1022:1200|pci:1022:1300|pci:1022:1400|pci:1022:1440|pci:1022:1450|pci:1022:1480|pci:1022:1576", 1);
    drv_policy_add("amd-lpc", "pci:1022:439d|pci:1022:780e|pci:1022:790e", 1);
    drv_policy_add("amd-smbus", "pci:1022:4385|pci:1022:780b|pci:1022:790b", 1);
    drv_policy_add("usb-hub", "usb-class:09", 1);
    drv_policy_add("usb-storage", "usb-class:08", 1);
    drv_policy_add("usb-audio", "usb-class:01", 1);
    drv_policy_add("usb-mouse", "usb-class:03", 1);
    drv_policy_add("exfat", "fs:exfat", 1);
    drv_policy_add("ntfs", "fs:ntfs", 1);
    drv_policy_add("ext", "fs:ext", 1);
}

static int drv_policy_index(const char *name)
{
    unsigned i;
    for (i = 0; i < g_policy_count; i++) {
        if (drv_streq(g_policy[i].name, name))
            return (int)i;
    }
    return -1;
}

static void drv_trim(char *s)
{
    unsigned n, start = 0, end;
    if (!s)
        return;
    n = drv_strlen(s);
    while (s[start] == ' ' || s[start] == '\t' || s[start] == '\r')
        start++;
    end = n;
    while (end > start &&
           (s[end - 1] == ' ' || s[end - 1] == '\t' ||
            s[end - 1] == '\r' || s[end - 1] == '\n'))
        end--;
    if (start > 0) {
        unsigned i;
        for (i = start; i < end; i++)
            s[i - start] = s[i];
    }
    s[end - start] = '\0';
}

/* Разбор /etc/drivers.conf: строки "имя match [auto|manual|yes|no]".
 * Комментарии начинаются с '#'. */
static void drv_cfg_parse_line(char *line)
{
    char *p = line;
    char *name;
    char *match;
    char *flag;
    int autoload = 1;

    drv_trim(line);
    if (!*line || *line == '#')
        return;
    name = p;
    while (*p && *p != ' ' && *p != '\t')
        p++;
    if (*p)
        *p++ = '\0';
    while (*p == ' ' || *p == '\t')
        p++;
    match = p;
    while (*p && *p != ' ' && *p != '\t')
        p++;
    if (*p)
        *p++ = '\0';
    while (*p == ' ' || *p == '\t')
        p++;
    flag = p;
    if (*flag)
        drv_trim(flag);
    if (drv_streq(flag, "manual") || drv_streq(flag, "no") ||
        drv_streq(flag, "off") || drv_streq(flag, "0"))
        autoload = 0;
    drv_trim(name);
    drv_trim(match);
    if (!name[0])
        return;
    drv_policy_add(name, match, autoload);
}

static void drv_cfg_load(void)
{
    unsigned len = 0;
    unsigned start = 0, i;
    char line[DRV_CFG_LINE_CAP];

    g_cfg[0] = '\0';
    g_cfg_len = 0;
    drv_policy_defaults();
    if (!fs_file_read(DRV_CFG_PATH, g_cfg, DRV_CFG_CAP - 1u, &len))
        return;
    if (len >= DRV_CFG_CAP)
        len = DRV_CFG_CAP - 1u;
    g_cfg[len] = '\0';
    g_cfg_len = len;
    for (i = 0; i <= len; i++) {
        if (i == len || g_cfg[i] == '\n') {
            unsigned n = i - start;
            unsigned k;
            if (n >= sizeof(line))
                n = sizeof(line) - 1u;
            for (k = 0; k < n; k++)
                line[k] = g_cfg[start + k];
            line[n] = '\0';
            drv_cfg_parse_line(line);
            start = i + 1u;
        }
    }
}

static int drv_cfg_save(void)
{
    static char buf[DRV_CFG_CAP];
    unsigned pos = 0;
    unsigned i;

    for (i = 0; i < g_policy_count; i++) {
        drv_append(buf, sizeof(buf), &pos, g_policy[i].name);
        drv_append_char(buf, sizeof(buf), &pos, ' ');
        drv_append(buf, sizeof(buf), &pos,
                   g_policy[i].match[0] ? g_policy[i].match : "none");
        drv_append_char(buf, sizeof(buf), &pos, ' ');
        drv_append(buf, sizeof(buf), &pos,
                   g_policy[i].autoload ? "auto" : "manual");
        drv_append_char(buf, sizeof(buf), &pos, '\n');
    }
    return fs_file_write(DRV_CFG_PATH, buf, pos);
}

static int drv_match_one(const char *spec)
{
    char token[DRV_MATCH_CAP];
    unsigned n = 0;

    if (!spec || !spec[0])
        return 0;
    if (drv_streq(spec, "any") || drv_streq(spec, "*"))
        return 1;
    if (drv_streq(spec, "none"))
        return 0;
    while (spec[n] && spec[n] != '|' && n + 1u < sizeof(token)) {
        token[n] = spec[n];
        n++;
    }
    token[n] = '\0';
    drv_trim(token);
    if (!token[0])
        return 0;
    return delta_hw_match(token) == 1 ? 1 : 0;
}

static int drv_hw_present(const char *match)
{
    unsigned i = 0;
    if (!match || !match[0])
        return 0;
    if (drv_streq(match, "any") || drv_streq(match, "*"))
        return 1;
    if (drv_streq(match, "none"))
        return 0;
    while (match[i]) {
        unsigned start = i, n;
        char spec[DRV_MATCH_CAP];
        while (match[i] && match[i] != '|')
            i++;
        n = i - start;
        if (n >= sizeof(spec))
            n = sizeof(spec) - 1u;
        {
            unsigned k;
            for (k = 0; k < n; k++)
                spec[k] = match[start + k];
            spec[n] = '\0';
        }
        if (drv_match_one(spec))
            return 1;
        if (match[i] == '|')
            i++;
    }
    return 0;
}

static int drv_find_pkg(const char *name)
{
    int count = delta_drv_pkg_count();
    int i;
    for (i = 0; i < count; i++) {
        struct sys_drv_pkg_info info;
        if (!delta_drv_pkg_info((unsigned)i, &info))
            continue;
        if (drv_streq(info.name, name))
            return i;
    }
    return -1;
}

static int drv_get_info(const char *name, struct sys_drv_pkg_info *out)
{
    int idx = drv_find_pkg(name);
    if (idx < 0)
        return 0;
    return delta_drv_pkg_info((unsigned)idx, out);
}

static struct sys_drv_pkg_info g_auto_infos[DRV_PKG_MAX];
static unsigned g_auto_count;
static unsigned char g_auto_state[DRV_PKG_MAX];
static unsigned g_auto_order[DRV_PKG_MAX];

static void drv_load_pkgs(void)
{
    int count = delta_drv_pkg_count();
    unsigned i;
    g_auto_count = 0;
    for (i = 0; i < (unsigned)count && g_auto_count < DRV_PKG_MAX; i++) {
        struct sys_drv_pkg_info info;
        if (delta_drv_pkg_info(i, &info))
            g_auto_infos[g_auto_count++] = info;
    }
}

static int drv_auto_find(const char *name)
{
    unsigned i;
    for (i = 0; i < g_auto_count; i++) {
        if (drv_streq(g_auto_infos[i].name, name))
            return (int)i;
    }
    return -1;
}

static unsigned drv_auto_order_build(void)
{
    unsigned i, out = 0;
    int progress;
    for (i = 0; i < g_auto_count; i++)
        g_auto_state[i] = 0;
    do {
        progress = 0;
        for (i = 0; i < g_auto_count; i++) {
            unsigned d;
            int ready = 1;
            if (g_auto_state[i])
                continue;
            for (d = 0; d < g_auto_infos[i].dep_count &&
                        d < SYS_DRV_PKG_DEPS_MAX; d++) {
                int di = drv_auto_find(g_auto_infos[i].deps[d]);
                if (di < 0 || g_auto_state[di] != 2) {
                    ready = 0;
                    break;
                }
            }
            if (ready) {
                g_auto_state[i] = 2;
                g_auto_order[out++] = i;
                progress = 1;
            }
        }
    } while (progress);
    for (i = 0; i < g_auto_count; i++) {
        if (g_auto_state[i] != 2) {
            g_auto_state[i] = 2;
            g_auto_order[out++] = i;
        }
    }
    {
        unsigned tmp[DRV_PKG_MAX];
        unsigned k, n = 0;
        for (k = 0; k < out; k++) {
            if (drv_is_usb_hcd(g_auto_infos[g_auto_order[k]].name))
                tmp[n++] = g_auto_order[k];
        }
        for (k = 0; k < out; k++) {
            if (!drv_is_usb_hcd(g_auto_infos[g_auto_order[k]].name))
                tmp[n++] = g_auto_order[k];
        }
        for (k = 0; k < out; k++)
            g_auto_order[k] = tmp[k];
    }
    return out;
}

static const char *drv_first_missing_dep(const struct sys_drv_pkg_info *info)
{
    unsigned d;
    for (d = 0; d < info->dep_count && d < SYS_DRV_PKG_DEPS_MAX; d++) {
        struct sys_drv_pkg_info di;
        if (!info->deps[d][0])
            continue;
        if (!drv_get_info(info->deps[d], &di) ||
            di.state != USRDRV_STATE_RUNNING)
            return info->deps[d];
    }
    return NULL;
}

static void drv_append_deps(char *line, unsigned cap, unsigned *pos,
                            const struct sys_drv_pkg_info *info)
{
    unsigned d, n = info->dep_count;
    if (n > SYS_DRV_PKG_DEPS_MAX)
        n = SYS_DRV_PKG_DEPS_MAX;
    drv_append(line, cap, pos, " deps=");
    if (!n) {
        drv_append_char(line, cap, pos, '-');
        return;
    }
    for (d = 0; d < n; d++) {
        if (d)
            drv_append_char(line, cap, pos, ',');
        drv_append(line, cap, pos, info->deps[d]);
    }
}

static int drv_parse_u32(const char *s, unsigned *out)
{
    unsigned v = 0;
    int digits = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        if (v > 100000u) return 0;
        v = v * 10u + (unsigned)(*s - '0');
        digits++;
        s++;
    }
    while (*s == ' ' || *s == '\t') s++;
    if (!digits || *s) return 0;
    *out = v;
    return 1;
}

static int drv_cmd_set_resolution(const char *a1, const char *a2,
                                  int to_vga, int to_serial)
{
    char first[32];
    unsigned w = 0, h = 0, bpp = 32u;
    unsigned i;
    char sep = 0;
    char line[DRV_OUT_CAP];
    unsigned pos = 0;

    if (!a1 || !a1[0]) {
        drv_out("SET-RESOLUTION: usage: set-resolution WxH | W H [bpp]\n",
                to_vga, to_serial);
        return 1;
    }
    for (i = 0; a1[i] && i + 1 < sizeof(first); i++) {
        first[i] = a1[i];
        if (first[i] == 'x' || first[i] == 'X') sep = first[i];
    }
    first[i] = '\0';
    if (sep) {
        char *p = first;
        while (*p && *p != 'x' && *p != 'X') p++;
        if (!*p) return 1;
        *p = '\0';
        if (!drv_parse_u32(first, &w) || !drv_parse_u32(p + 1, &h)) {
            drv_out("SET-RESOLUTION: invalid resolution\n", to_vga, to_serial);
            return 1;
        }
    } else {
        if (!drv_parse_u32(first, &w) || !a2 ||
            !drv_parse_u32(a2, &h)) {
            drv_out("SET-RESOLUTION: expected WxH or W H\n", to_vga, to_serial);
            return 1;
        }
    }
    if (!w || !h) {
        drv_out("SET-RESOLUTION: invalid resolution\n", to_vga, to_serial);
        return 1;
    }
    if (delta_drm_set_mode(0, w, h, bpp) != 0) {
        drv_append(line, sizeof(line), &pos, "SET-RESOLUTION: failed ");
        drv_append_uint(line, sizeof(line), &pos, w);
        drv_append_char(line, sizeof(line), &pos, 'x');
        drv_append_uint(line, sizeof(line), &pos, h);
        drv_append(line, sizeof(line), &pos, " bpp=");
        drv_append_uint(line, sizeof(line), &pos, bpp);
        drv_append(line, sizeof(line), &pos,
                   " (driver not initialized or mode unsupported)\n");
        drv_out(line, to_vga, to_serial);
        return 1;
    }
    drv_append(line, sizeof(line), &pos, "SET-RESOLUTION: ok ");
    drv_append_uint(line, sizeof(line), &pos, w);
    drv_append_char(line, sizeof(line), &pos, 'x');
    drv_append_uint(line, sizeof(line), &pos, h);
    drv_append(line, sizeof(line), &pos, " bpp=");
    drv_append_uint(line, sizeof(line), &pos, bpp);
    drv_append_char(line, sizeof(line), &pos, '\n');
    drv_out(line, to_vga, to_serial);
    return 0;
}

static void drv_print_usage(void)
{
    static const char *lines =
        "Usage: delta-driver <command> [args]\n"
        "  list                 list packages and states\n"
        "  info <name>          package details\n"
        "  load <name> [--force] load if device present\n"
        "  unload <name>        unload package\n"
        "  restart <name>       hot-restart package driver (fallback if broken)\n"
        "  autoload             load configured packages with devices\n"
        "  hotplug [--once]     monitor/reload drivers on device appear\n"
        "  enable <name>        enable autoload in " DRV_CFG_PATH "\n"
        "  disable <name>       disable autoload in " DRV_CFG_PATH "\n"
        "  set-resolution WxH | W H [bpp]  set screen mode via DRM driver\n";
    drv_out(lines, 1, 1);
}

static int drv_cmd_list(int to_vga, int to_serial)
{
    int count = delta_drv_pkg_count();
    int i;
    char line[DRV_OUT_CAP];

    for (i = 0; i < count; i++) {
        struct sys_drv_pkg_info info;
        int pidx;
        unsigned pos = 0;
        if (!delta_drv_pkg_info((unsigned)i, &info))
            continue;
        pidx = drv_policy_index(info.name);
        drv_append(line, sizeof(line), &pos, "PKG ");
        drv_append(line, sizeof(line), &pos, info.name);
        drv_append_char(line, sizeof(line), &pos, ' ');
        drv_append(line, sizeof(line), &pos,
                   info.version[0] ? info.version : "?");
        drv_append(line, sizeof(line), &pos, " type=");
        drv_append_uint(line, sizeof(line), &pos, info.driver_type);
        drv_append(line, sizeof(line), &pos, " state=");
        drv_append(line, sizeof(line), &pos, drv_state_name(info.state));
        drv_append(line, sizeof(line), &pos, " pid=");
        drv_append_uint(line, sizeof(line), &pos,
                        (unsigned)(info.pid < 0 ? 0 : info.pid));
        drv_append(line, sizeof(line), &pos, " match=");
        if (pidx >= 0)
            drv_append(line, sizeof(line), &pos,
                       g_policy[pidx].match[0] ? g_policy[pidx].match : "none");
        else
            drv_append(line, sizeof(line), &pos, "none");
        drv_append(line, sizeof(line), &pos, " autoload=");
        drv_append(line, sizeof(line), &pos,
                   (pidx >= 0 && g_policy[pidx].autoload) ? "yes" : "no");
        drv_append_deps(line, sizeof(line), &pos, &info);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
    }
    {
        unsigned pos = 0;
        drv_append(line, sizeof(line), &pos, "PKG count=");
        drv_append_uint(line, sizeof(line), &pos, (unsigned)count);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
    }
    return 0;
}

static int drv_cmd_info(const char *name, int to_vga, int to_serial)
{
    struct sys_drv_pkg_info info;
    char line[DRV_OUT_CAP];
    unsigned pos = 0;
    int pidx;

    if (!drv_get_info(name, &info)) {
        drv_out("PKG error: package not found\n", to_vga, to_serial);
        return 1;
    }
    pidx = drv_policy_index(info.name);
    drv_append(line, sizeof(line), &pos, "PKG ");
    drv_append(line, sizeof(line), &pos, info.name);
    drv_append(line, sizeof(line), &pos, " ");
    drv_append(line, sizeof(line), &pos, info.version);
    drv_append(line, sizeof(line), &pos, " type=");
    drv_append_uint(line, sizeof(line), &pos, info.driver_type);
    drv_append(line, sizeof(line), &pos, " state=");
    drv_append(line, sizeof(line), &pos, drv_state_name(info.state));
    drv_append(line, sizeof(line), &pos, " pid=");
    drv_append_uint(line, sizeof(line), &pos,
                    (unsigned)(info.pid < 0 ? 0 : info.pid));
    drv_append(line, sizeof(line), &pos, " path=");
    drv_append(line, sizeof(line), &pos, info.path);
    drv_append(line, sizeof(line), &pos, " match=");
    drv_append(line, sizeof(line), &pos,
               (pidx >= 0 && g_policy[pidx].match[0]) ? g_policy[pidx].match : "none");
    drv_append(line, sizeof(line), &pos, " autoload=");
    drv_append(line, sizeof(line), &pos,
               (pidx >= 0 && g_policy[pidx].autoload) ? "yes" : "no");
    drv_append_deps(line, sizeof(line), &pos, &info);
    drv_append_char(line, sizeof(line), &pos, '\n');
    drv_out(line, to_vga, to_serial);
    return 0;
}

static int drv_cmd_load(const char *name, int force, int to_vga, int to_serial)
{
    struct sys_drv_pkg_info info;
    int pidx;
    char line[DRV_OUT_CAP];
    unsigned pos = 0;

    if (!drv_get_info(name, &info)) {
        drv_out("PKG error: package not found\n", to_vga, to_serial);
        return 1;
    }
    if (info.state == USRDRV_STATE_RUNNING) {
        drv_append(line, sizeof(line), &pos, "PKG already running: ");
        drv_append(line, sizeof(line), &pos, info.name);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
        return 0;
    }
    pidx = drv_policy_index(info.name);
    if (!force && pidx >= 0 && g_policy[pidx].match[0] &&
        !drv_hw_present(g_policy[pidx].match)) {
        drv_append(line, sizeof(line), &pos,
                   "PKG skip: device not present (use --force to override): ");
        drv_append(line, sizeof(line), &pos, info.name);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
        return 0;
    }
    if (delta_drv_pkg_load(info.name, 0) != 0) {
        drv_append(line, sizeof(line), &pos, "PKG load failed: ");
        drv_append(line, sizeof(line), &pos, name);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
        return 1;
    }
    drv_append(line, sizeof(line), &pos, "PKG loaded: ");
    drv_append(line, sizeof(line), &pos, info.name);
    drv_append_char(line, sizeof(line), &pos, '\n');
    drv_out(line, to_vga, to_serial);
    return 0;
}

static int drv_cmd_unload(const char *name, int to_vga, int to_serial)
{
    struct sys_drv_pkg_info info;
    char line[DRV_OUT_CAP];
    unsigned pos = 0;

    if (!drv_get_info(name, &info)) {
        drv_out("PKG error: package not found\n", to_vga, to_serial);
        return 1;
    }
    if (delta_drv_pkg_unload(name) != 0) {
        drv_append(line, sizeof(line), &pos, "PKG unload failed: ");
        drv_append(line, sizeof(line), &pos, name);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
        return 1;
    }
    drv_append(line, sizeof(line), &pos, "PKG unloaded: ");
    drv_append(line, sizeof(line), &pos, name);
    drv_append_char(line, sizeof(line), &pos, '\n');
    drv_out(line, to_vga, to_serial);
    return 0;
}

static int drv_cmd_restart(const char *name, int to_vga, int to_serial)
{
    struct sys_drv_pkg_info info;
    char line[DRV_OUT_CAP];
    unsigned pos = 0;

    if (!drv_get_info(name, &info)) {
        drv_out("PKG error: package not found\n", to_vga, to_serial);
        return 1;
    }
    if (delta_drv_pkg_restart(name) != 0) {
        drv_append(line, sizeof(line), &pos, "PKG restart failed: ");
        drv_append(line, sizeof(line), &pos, name);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
        return 1;
    }
    (void)drv_get_info(name, &info);
    drv_append(line, sizeof(line), &pos, "PKG restarted: ");
    drv_append(line, sizeof(line), &pos, info.name);
    drv_append(line, sizeof(line), &pos, " state=");
    drv_append(line, sizeof(line), &pos, drv_state_name(info.state));
    drv_append(line, sizeof(line), &pos, " pid=");
    drv_append_uint(line, sizeof(line), &pos,
                    (unsigned)(info.pid < 0 ? 0 : info.pid));
    drv_append_char(line, sizeof(line), &pos, '\n');
    drv_out(line, to_vga, to_serial);
    return 0;
}

static int drv_cmd_autoload(int to_vga, int to_serial)
{
    unsigned i, order_count;
    int loaded = 0, skipped = 0, failed = 0;
    char line[DRV_OUT_CAP];

    drv_load_pkgs();
    order_count = drv_auto_order_build();
    for (i = 0; i < order_count; i++) {
        struct sys_drv_pkg_info info = g_auto_infos[g_auto_order[i]];
        int pidx;
        const char *match;
        const char *dep;
        int autoload;
        unsigned pos = 0;

        if (!drv_get_info(info.name, &info))
            continue;
        if (info.state == USRDRV_STATE_RUNNING)
            continue;
        pidx = drv_policy_index(info.name);
        match = pidx >= 0 ? g_policy[pidx].match : "";
        autoload = pidx >= 0 ? g_policy[pidx].autoload : 0;
        if (!autoload) {
            drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: skip ");
            drv_append(line, sizeof(line), &pos, info.name);
            drv_append(line, sizeof(line), &pos, " (autoload disabled)\n");
            drv_out(line, to_vga, to_serial);
            skipped++;
            continue;
        }
        if (!match[0] || drv_streq(match, "none")) {
            drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: skip ");
            drv_append(line, sizeof(line), &pos, info.name);
            drv_append(line, sizeof(line), &pos,
                       " (no hardware match configured)\n");
            drv_out(line, to_vga, to_serial);
            skipped++;
            continue;
        }
        if (!drv_hw_present(match)) {
            drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: skip ");
            drv_append(line, sizeof(line), &pos, info.name);
            drv_append(line, sizeof(line), &pos, " (device not present)\n");
            drv_out(line, to_vga, to_serial);
            skipped++;
            continue;
        }
        dep = drv_first_missing_dep(&info);
        if (dep) {
            drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: skip ");
            drv_append(line, sizeof(line), &pos, info.name);
            drv_append(line, sizeof(line), &pos,
                       " (dependency not running: ");
            drv_append(line, sizeof(line), &pos, dep);
            drv_append(line, sizeof(line), &pos, ")\n");
            drv_out(line, to_vga, to_serial);
            skipped++;
            continue;
        }
        if (delta_drv_pkg_load(info.name, 0) != 0) {
            drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: failed ");
            drv_append(line, sizeof(line), &pos, info.name);
            drv_append_char(line, sizeof(line), &pos, '\n');
            drv_out(line, to_vga, to_serial);
            failed++;
            continue;
        }
        drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: loaded ");
        drv_append(line, sizeof(line), &pos, info.name);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
        if (drv_is_usb_hcd(info.name))
            delta_sleep(250);
        loaded++;
    }
    {
        unsigned pos = 0;
        drv_append(line, sizeof(line), &pos, "DELTA-DRIVER: autoload loaded=");
        drv_append_uint(line, sizeof(line), &pos, (unsigned)loaded);
        drv_append(line, sizeof(line), &pos, " skipped=");
        drv_append_uint(line, sizeof(line), &pos, (unsigned)skipped);
        drv_append(line, sizeof(line), &pos, " failed=");
        drv_append_uint(line, sizeof(line), &pos, (unsigned)failed);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
    }
    return failed ? 1 : 0;
}

static void drv_service_poll(void);

static int drv_cmd_hotplug(int once, int to_vga, int to_serial)
{
    unsigned char present[DRV_PKG_MAX];
    unsigned i, loaded = 0, failed = 0;
    char line[DRV_OUT_CAP];

    for (i = 0; i < DRV_PKG_MAX; i++)
        present[i] = 0;
    if (!once)
        drv_out("DELTA-HOTPLUG: watching\n", to_vga, to_serial);
    for (;;) {
        unsigned order_count, ord;
        if (!once)
            drv_service_poll();
        drv_load_pkgs();
        order_count = drv_auto_order_build();
        for (ord = 0; ord < order_count; ord++) {
            unsigned idx = g_auto_order[ord];
            struct sys_drv_pkg_info info = g_auto_infos[idx];
            const char *match;
            const char *dep;
            int pidx, autoload, is_present;
            unsigned pos = 0;

            if (!drv_get_info(info.name, &info))
                continue;
            pidx = drv_policy_index(info.name);
            match = pidx >= 0 ? g_policy[pidx].match : "";
            autoload = pidx >= 0 ? g_policy[pidx].autoload : 0;
            is_present = autoload && match[0] &&
                         !drv_streq(match, "none") &&
                         drv_hw_present(match);
            if (!is_present) {
                present[idx] = 0;
                continue;
            }
            if (info.state == USRDRV_STATE_RUNNING) {
                present[idx] = 1;
                continue;
            }
            if (info.state == USRDRV_STATE_FAILED) {
                present[idx] = 0;
                continue;
            }
            if (!once && present[idx])
                continue;
            dep = drv_first_missing_dep(&info);
            if (dep) {
                present[idx] = 0;
                continue;
            }
            if (delta_drv_pkg_load(info.name, 0) == 0) {
                present[idx] = 1;
                loaded++;
                drv_append(line, sizeof(line), &pos,
                           "DELTA-HOTPLUG: loaded ");
                drv_append(line, sizeof(line), &pos, info.name);
                drv_append_char(line, sizeof(line), &pos, '\n');
                drv_out(line, to_vga, to_serial);
            } else {
                present[idx] = 0;
                failed++;
                drv_append(line, sizeof(line), &pos,
                           "DELTA-HOTPLUG: failed ");
                drv_append(line, sizeof(line), &pos, info.name);
                drv_append_char(line, sizeof(line), &pos, '\n');
                drv_out(line, to_vga, to_serial);
            }
        }
        if (once)
            break;
        /* Не крутим delta_yield() в пустой петле: спим до IPC-запроса
         * (alias `delta-driver ...`) или до следующего периода сканирования. */
        if (delta_ipc_wait(DRV_IPC_REQ_TYPE, DRV_HOTPLUG_POLL_MS) > 0)
            drv_service_poll();
    }
    if (once) {
        unsigned pos = 0;
        drv_append(line, sizeof(line), &pos, "DELTA-HOTPLUG: scan loaded=");
        drv_append_uint(line, sizeof(line), &pos, loaded);
        drv_append(line, sizeof(line), &pos, " failed=");
        drv_append_uint(line, sizeof(line), &pos, failed);
        drv_append_char(line, sizeof(line), &pos, '\n');
        drv_out(line, to_vga, to_serial);
    }
    return 0;
}

static int drv_cmd_set_autoload(const char *name, int enabled)
{
    int pidx;
    char line[DRV_OUT_CAP];
    unsigned pos = 0;

    pidx = drv_policy_index(name);
    if (pidx < 0) {
        struct sys_drv_pkg_info info;
        if (!drv_get_info(name, &info)) {
            drv_out("PKG error: package not found\n", 1, 1);
            return 1;
        }
        drv_policy_add(name, "none", enabled ? 1 : 0);
        pidx = drv_policy_index(name);
    }
    if (pidx < 0)
        return 1;
    g_policy[pidx].autoload = enabled ? 1 : 0;
    if (drv_cfg_save()) {
        drv_out("PKG config saved: ", 1, 1);
        drv_out(name, 1, 1);
        drv_out(enabled ? " (autoload enabled)\n" : " (autoload disabled)\n",
                1, 1);
        return 0;
    }
    drv_append(line, sizeof(line), &pos, "PKG error: cannot write ");
    drv_append(line, sizeof(line), &pos, DRV_CFG_PATH);
    drv_append_char(line, sizeof(line), &pos, '\n');
    drv_out(line, 1, 1);
    return 1;
}

static int drv_exec_args(char *args, int to_vga, int to_serial,
                         int from_service)
{
    unsigned n;
    char *p;
    char *cmd;
    char *arg1 = NULL;
    char *arg2 = NULL;
    int force = 0;
    int rc = 0;

    n = drv_strlen(args);
    (void)n;
    p = args;
    while (*p == ' ' || *p == '\t')
        p++;
    cmd = p;
    while (*p && *p != ' ' && *p != '\t')
        p++;
    if (*p)
        *p++ = '\0';
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p) {
        arg1 = p;
        while (*p && *p != ' ' && *p != '\t')
            p++;
        if (*p)
            *p++ = '\0';
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p) {
            arg2 = p;
            while (*p && *p != ' ' && *p != '\t')
                p++;
            if (*p)
                *p = '\0';
            if (drv_streq(arg2, "--force"))
                force = 1;
        }
    }

    drv_cfg_load();

    if (!cmd[0] || drv_streq(cmd, "help") || drv_streq(cmd, "--help") ||
        drv_streq(cmd, "-h")) {
        drv_print_usage();
        return cmd[0] ? 0 : 1;
    }
    if (drv_streq(cmd, "list")) {
        rc = drv_cmd_list(to_vga, to_serial);
    } else if (drv_streq(cmd, "info")) {
        if (!arg1) {
            drv_out("PKG error: name required\n", to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_info(arg1, to_vga, to_serial);
        }
    } else if (drv_streq(cmd, "load")) {
        if (!arg1) {
            drv_out("PKG error: name required\n", to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_load(arg1, force, to_vga, to_serial);
        }
    } else if (drv_streq(cmd, "unload")) {
        if (!arg1) {
            drv_out("PKG error: name required\n", to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_unload(arg1, to_vga, to_serial);
        }
    } else if (drv_streq(cmd, "restart")) {
        if (!arg1) {
            drv_out("PKG error: name required\n", to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_restart(arg1, to_vga, to_serial);
        }
    } else if (drv_streq(cmd, "autoload")) {
        rc = drv_cmd_autoload(to_vga, to_serial);
    } else if (drv_streq(cmd, "hotplug")) {
        if (from_service && !(arg1 && drv_streq(arg1, "--once"))) {
            drv_out("PKG error: hotplug watcher already running\n",
                    to_vga, to_serial);
            rc = 1;
        } else if (arg1 && !drv_streq(arg1, "--once")) {
            drv_out("PKG error: usage: hotplug [--once]\n",
                    to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_hotplug(arg1 != NULL, to_vga, to_serial);
        }
    } else if (drv_streq(cmd, "enable")) {
        if (!arg1) {
            drv_out("PKG error: name required\n", to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_set_autoload(arg1, 1);
        }
    } else if (drv_streq(cmd, "disable")) {
        if (!arg1) {
            drv_out("PKG error: name required\n", to_vga, to_serial);
            rc = 1;
        } else {
            rc = drv_cmd_set_autoload(arg1, 0);
        }
    } else if (drv_streq(cmd, "set-resolution")) {
        rc = drv_cmd_set_resolution(arg1, arg2, to_vga, to_serial);
    } else {
        drv_out("PKG error: unknown command: ", to_vga, to_serial);
        drv_out(cmd, to_vga, to_serial);
        drv_out("\n", to_vga, to_serial);
        drv_print_usage();
        rc = 1;
    }
    return rc;
}

static void drv_ipc_reply(uint32_t pid, uint32_t seq, int32_t status)
{
    uint32_t total = (uint32_t)drv_capture_len;
    uint32_t off = 0;

    if (pid == 0)
        return;
    for (;;) {
        uint8_t msg[DRV_IPC_MSG_MAX];
        drv_ipc_chunk_t *h = (drv_ipc_chunk_t *)msg;
        uint32_t chunk = total - off;
        unsigned tries;

        if (chunk > DRV_IPC_DATA_MAX)
            chunk = DRV_IPC_DATA_MAX;
        h->seq = seq;
        h->status = status;
        h->offset = off;
        h->total = total;
        if (chunk) {
            uint32_t k;
            for (k = 0; k < chunk; k++)
                msg[DRV_IPC_HDR_SIZE + k] = (uint8_t)drv_capture_buf[off + k];
        }
        for (tries = 0; tries < 2000u; tries++) {
            if (delta_ipc_send((int)pid, DRV_IPC_RESP_TYPE, msg,
                               DRV_IPC_HDR_SIZE + chunk) == 0)
                break;
            delta_yield();
        }
        off += chunk;
        if (off >= total)
            break;
    }
}

static void drv_service_handle(const uint8_t *buf, int len)
{
    drv_ipc_request_t req;
    uint32_t seq;
    uint32_t pid;
    unsigned i;
    char args[256];
    int rc;

    if (!buf || len < (int)sizeof(req))
        return;
    for (i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = buf[i];
    if (req.cmd[DRV_IPC_CMD_MAX] != '\0') {
        /* last byte is reserved for NUL */
    }
    seq = req.seq;
    pid = req.pid;
    for (i = 0; i < sizeof(args) - 1 && i <= DRV_IPC_CMD_MAX; i++)
        args[i] = req.cmd[i];
    args[sizeof(args) - 1] = '\0';
    drv_cfg_load();
    drv_capture_len = 0;
    drv_capture_buf[0] = '\0';
    drv_capture_on = 1;
    rc = drv_exec_args(args, 0, 0, 1);
    drv_capture_on = 0;
    drv_ipc_reply(pid, seq, rc);
}

static void drv_service_poll(void)
{
    unsigned i;
    for (i = 0; i < 4u; i++) {
        uint8_t buf[DRV_IPC_MSG_MAX];
        int n = delta_ipc_recv(DRV_IPC_REQ_TYPE, buf, sizeof(buf));
        if (n <= 0)
            break;
        drv_service_handle(buf, n);
    }
}

int delta_main(unsigned drive)
{
    char args[256];
    unsigned n;

    if (drive == DRV_PKG_HOTPLUG_ARG) {
        drv_cfg_load();
        return drv_cmd_hotplug(0, 0, 1);
    }
    (void)drive;
    args[0] = '\0';
    n = delta_prog_args(args, sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = sizeof(args) - 1u;
    args[n] = '\0';
    return drv_exec_args(args, 1, 1, 0);
}
