/* DeltaOS port layer for the official fastfetch `flashfetch` front-end.
 *
 * The upstream source is kept verbatim in
 * programs/fastfetch/vendor/fastfetch/src/flashfetch.c (fastfetch-cli/fastfetch,
 * commit aeac42e, MIT).  This file implements the subset of the fastfetch API
 * used by that front-end on top of `libdelta` and the SYS_SYSINFO syscall.
 * Unsupported Linux-only modules simply add no line. */
#include "fastfetch.h"
#include "libdelta.h"
#include "logo/logo.h"
#include "logo_data.h"

FFinstance instance;

extern int main(void);

#define MAX_INFO_LINES 32
#define LINE_CAP 224
#define MAX_LOGO_LINES 8
#define LOGO_LINE_CAP 64

static char g_lines[MAX_INFO_LINES][LINE_CAP];
static unsigned g_line_count;
static struct sys_system_info g_sys;
static int g_sys_ok;
static int g_rendered;

static unsigned str_len(const char* s)
{
    unsigned n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    return n;
}

static void append_s(char* dst, unsigned* pos, unsigned cap, const char* src)
{
    while (src && *src && *pos + 1 < cap)
        dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static void append_c(char* dst, unsigned* pos, unsigned cap, char c)
{
    if (*pos + 1 < cap) dst[(*pos)++] = c;
    dst[*pos] = '\0';
}

static void append_u64(char* dst, unsigned* pos, unsigned cap, uint64_t value)
{
    char tmp[24];
    unsigned n = 0;
    if (value == 0) {
        append_c(dst, pos, cap, '0');
        return;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (value % 10u));
        value /= 10u;
    }
    while (n > 0 && *pos + 1 < cap)
        dst[(*pos)++] = tmp[--n];
    dst[*pos] = '\0';
}

static void append_size(char* dst, unsigned* pos, unsigned cap, uint64_t bytes)
{
    static const char* units[] = { "B", "KiB", "MiB", "GiB", "TiB" };
    uint64_t unit = 1;
    unsigned idx = 0;
    uint64_t whole, frac;
    while (idx + 1 < sizeof(units) / sizeof(units[0]) && bytes >= unit * 1024u) {
        unit *= 1024u;
        idx++;
    }
    if (idx == 0) {
        append_u64(dst, pos, cap, bytes);
        append_s(dst, pos, cap, " B");
        return;
    }
    whole = bytes / unit;
    frac = ((bytes % unit) * 100u) / unit;
    append_u64(dst, pos, cap, whole);
    append_c(dst, pos, cap, '.');
    append_c(dst, pos, cap, (char)('0' + (frac / 10u)));
    append_c(dst, pos, cap, (char)('0' + (frac % 10u)));
    append_c(dst, pos, cap, ' ');
    append_s(dst, pos, cap, units[idx]);
}

static void add_raw_line(const char* value)
{
    char* line;
    unsigned pos = 0;
    if (g_line_count >= MAX_INFO_LINES) return;
    line = g_lines[g_line_count++];
    append_s(line, &pos, LINE_CAP, value);
}

static void add_line(const char* key, const char* value)
{
    char* line;
    unsigned pos = 0;
    if (g_line_count >= MAX_INFO_LINES) return;
    line = g_lines[g_line_count++];
    append_s(line, &pos, LINE_CAP, key);
    append_s(line, &pos, LINE_CAP, ": ");
    append_s(line, &pos, LINE_CAP, value);
}

static void add_empty_line(void)
{
    if (g_line_count >= MAX_INFO_LINES) return;
    g_lines[g_line_count++][0] = '\0';
}

static void add_key_value(const FFModuleArgs* args, const char* fallback,
                          const char* value)
{
    const char* key = (args && args->key.chars && args->key.chars[0])
        ? args->key.chars : fallback;
    add_line(key, value);
}

static const char* safe(const char* s)
{
    return (s && s[0]) ? s : "unknown";
}

static void init_args(FFModuleArgs* args)
{
    ffStrbufSetStatic(&args->outputFormat, "");
    ffStrbufSetStatic(&args->key, "");
    ffStrbufSetStatic(&args->keyIcon, "");
}

void ffInitInstance(void)
{
    instance.config.display.sizeMaxPrefix = 2;
    instance.config.display.sizeNdigits = 2;
    instance.config.display.freqNdigits = 3;
    instance.config.display.freqSpaceBeforeUnit = FF_SPACE_BEFORE_UNIT_NEVER;
    instance.config.display.sizeSpaceBeforeUnit = FF_SPACE_BEFORE_UNIT_NEVER;
    instance.config.logo.type = 0;
    instance.config.general.detectVersion = true;
    g_line_count = 0;
    g_rendered = 0;
    g_sys_ok = 0;
}

void ffStart(void)
{
    unsigned i;
    for (i = 0; i < sizeof(g_sys); ++i)
        ((unsigned char*)&g_sys)[i] = 0;
    g_sys_ok = delta_sysinfo(&g_sys);
    g_line_count = 0;
    g_rendered = 0;
}

void ffFinish(void)
{
}

void ffDestroyInstance(void)
{
}

void ffLogoPrintDetected(FFLogoSize size)
{
    (void)size;
}

void ffLogoPrintRemaining(void)
{
    char logo[MAX_LOGO_LINES][LOGO_LINE_CAP];
    unsigned logo_count = sizeof(g_logo_lines) / sizeof(g_logo_lines[0]);
    unsigned logo_width = 0;
    unsigned info_width = 0;
    unsigned cols = vga_screen_cols();
    unsigned i, rows;
    int side_by_side;

    if (g_rendered) return;
    g_rendered = 1;
    if (cols < 40) cols = 80;

    for (i = 0; i < logo_count && i < MAX_LOGO_LINES; ++i) {
        const char* src = g_logo_lines[i];
        unsigned pos = 0;
        while (*src && pos + 1 < LOGO_LINE_CAP) {
            if (*src == '$' && src[1] >= '0' && src[1] <= '9') {
                src += 2;
                continue;
            }
            logo[i][pos++] = *src++;
        }
        logo[i][pos] = '\0';
        if (pos > logo_width) logo_width = pos;
    }
    if (logo_count > MAX_LOGO_LINES) logo_count = MAX_LOGO_LINES;
    for (i = 0; i < g_line_count; ++i) {
        unsigned len = str_len(g_lines[i]);
        if (len > info_width) info_width = len;
    }
    side_by_side = logo_width + 2u + info_width <= cols;
    rows = side_by_side
        ? (logo_count > g_line_count ? logo_count : g_line_count)
        : logo_count + g_line_count;

    for (i = 0; i < rows; ++i) {
        char out[LINE_CAP + LOGO_LINE_CAP + 8];
        unsigned pos = 0;
        if (side_by_side) {
            unsigned l = i < logo_count ? str_len(logo[i]) : 0;
            append_s(out, &pos, sizeof(out),
                     i < logo_count ? logo[i] : "");
            while (l < logo_width) {
                append_c(out, &pos, sizeof(out), ' ');
                ++l;
            }
            append_s(out, &pos, sizeof(out), "  ");
            if (i < g_line_count)
                append_s(out, &pos, sizeof(out), g_lines[i]);
        } else if (i < logo_count) {
            append_s(out, &pos, sizeof(out), logo[i]);
        } else {
            append_s(out, &pos, sizeof(out), g_lines[i - logo_count]);
        }
        append_s(out, &pos, sizeof(out), "\n");
        delta_vga_print(out);
        delta_serial_print(out);
    }
}

void ffInitTitleOptions(FFTitleOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyTitleOptions(FFTitleOptions* o) { (void)o; }
bool ffPrintTitle(FFTitleOptions* o) { (void)o; add_raw_line("deltaos@DeltaOS"); return true; }

void ffInitSeparatorOptions(FFSeparatorOptions* o) { init_args(&o->moduleArgs); }
void ffDestroySeparatorOptions(FFSeparatorOptions* o) { (void)o; }
bool ffPrintSeparator(FFSeparatorOptions* o) { (void)o; add_raw_line("----------------"); return true; }

void ffInitOSOptions(FFOSOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyOSOptions(FFOSOptions* o) { (void)o; }
bool ffPrintOS(FFOSOptions* o)
{
    char value[160];
    unsigned pos = 0;
    append_s(value, &pos, sizeof(value), safe(g_sys.os_name));
    append_s(value, &pos, sizeof(value), " ");
    append_s(value, &pos, sizeof(value), safe(g_sys.os_version));
    append_s(value, &pos, sizeof(value), " ");
    append_s(value, &pos, sizeof(value), safe(g_sys.arch));
    add_key_value(&o->moduleArgs, "OS", value);
    return true;
}

void ffInitHostOptions(FFHostOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyHostOptions(FFHostOptions* o) { (void)o; }
bool ffPrintHost(FFHostOptions* o) { add_key_value(&o->moduleArgs, "Host", "DeltaOS PC"); return true; }

void ffInitKernelOptions(FFKernelOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyKernelOptions(FFKernelOptions* o) { (void)o; }
bool ffPrintKernel(FFKernelOptions* o) { add_key_value(&o->moduleArgs, "Kernel", safe(g_sys.kernel_version)); return true; }

void ffInitUptimeOptions(FFUptimeOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyUptimeOptions(FFUptimeOptions* o) { (void)o; }
bool ffPrintUptime(FFUptimeOptions* o)
{
    uint64_t sec = g_sys.uptime_ms / 1000u;
    char value[96];
    unsigned pos = 0;
    append_u64(value, &pos, sizeof(value), sec / 3600u);
    append_s(value, &pos, sizeof(value), "h ");
    sec %= 3600u;
    append_u64(value, &pos, sizeof(value), sec / 60u);
    append_s(value, &pos, sizeof(value), "m ");
    append_u64(value, &pos, sizeof(value), sec % 60u);
    append_s(value, &pos, sizeof(value), "s");
    add_key_value(&o->moduleArgs, "Uptime", value);
    return true;
}

void ffInitPackagesOptions(FFPackagesOptions* o) { init_args(&o->moduleArgs); o->combined = false; }
void ffDestroyPackagesOptions(FFPackagesOptions* o) { (void)o; }
bool ffPrintPackages(FFPackagesOptions* o)
{
    static struct sys_dirent entries[32];
    char value[64];
    unsigned pos = 0;
    int n = delta_read_dir("/programs", entries, 32);
    unsigned count = 0, i;
    if (n > 0) {
        for (i = 0; i < (unsigned)n; ++i)
            if (!entries[i].is_dir) count++;
    }
    append_u64(value, &pos, sizeof(value), count);
    append_s(value, &pos, sizeof(value), " (programs)");
    add_key_value(&o->moduleArgs, "Packages", value);
    return true;
}

void ffInitShellOptions(FFShellOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyShellOptions(FFShellOptions* o) { (void)o; }
bool ffPrintShell(FFShellOptions* o) { add_key_value(&o->moduleArgs, "Shell", "deltaos_comand_line_interpretator.elf"); return true; }

void ffInitDisplayOptions(FFDisplayOptions* o) { init_args(&o->moduleArgs); o->compactType = 0; }
void ffDestroyDisplayOptions(FFDisplayOptions* o) { (void)o; }
bool ffPrintDisplay(FFDisplayOptions* o)
{
    char value[96];
    unsigned pos = 0;
    if (g_sys.display_width && g_sys.display_height) {
        append_u64(value, &pos, sizeof(value), g_sys.display_width);
        append_s(value, &pos, sizeof(value), "x");
        append_u64(value, &pos, sizeof(value), g_sys.display_height);
        if (g_sys.display_refresh) {
            append_s(value, &pos, sizeof(value), " @ ");
            append_u64(value, &pos, sizeof(value), g_sys.display_refresh);
            append_s(value, &pos, sizeof(value), " Hz");
        }
    } else {
        append_s(value, &pos, sizeof(value), "VGA text");
    }
    add_key_value(&o->moduleArgs, "Display", value);
    return true;
}

void ffInitDEOptions(FFDEOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyDEOptions(FFDEOptions* o) { (void)o; }
bool ffPrintDE(FFDEOptions* o) { add_key_value(&o->moduleArgs, "DE", "none"); return true; }

void ffInitWMOptions(FFWMOptions* o) { init_args(&o->moduleArgs); o->detectPlugin = false; }
void ffDestroyWMOptions(FFWMOptions* o) { (void)o; }
bool ffPrintWM(FFWMOptions* o) { add_key_value(&o->moduleArgs, "WM", "none"); return true; }

void ffInitWMThemeOptions(FFWMThemeOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyWMThemeOptions(FFWMThemeOptions* o) { (void)o; }
bool ffPrintWMTheme(FFWMThemeOptions* o) { (void)o; return false; }

void ffInitThemeOptions(FFThemeOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyThemeOptions(FFThemeOptions* o) { (void)o; }
bool ffPrintTheme(FFThemeOptions* o) { (void)o; return false; }

void ffInitIconsOptions(FFIconsOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyIconsOptions(FFIconsOptions* o) { (void)o; }
bool ffPrintIcons(FFIconsOptions* o) { (void)o; return false; }

void ffInitTerminalOptions(FFTerminalOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyTerminalOptions(FFTerminalOptions* o) { (void)o; }
bool ffPrintTerminal(FFTerminalOptions* o) { add_key_value(&o->moduleArgs, "Terminal", "DeltaTerminal"); return true; }

void ffInitTerminalFontOptions(FFTerminalFontOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyTerminalFontOptions(FFTerminalFontOptions* o) { (void)o; }
bool ffPrintTerminalFont(FFTerminalFontOptions* o) { add_key_value(&o->moduleArgs, "Terminal Font", "VGA 8x16"); return true; }

void ffInitCPUOptions(FFCPUOptions* o) { init_args(&o->moduleArgs); o->showPeCoreCount = false; }
void ffDestroyCPUOptions(FFCPUOptions* o) { (void)o; }
bool ffPrintCPU(FFCPUOptions* o)
{
    char value[128];
    unsigned pos = 0;
    append_s(value, &pos, sizeof(value), safe(g_sys.cpu_name));
    if (g_sys.cpu_count > 1) {
        append_s(value, &pos, sizeof(value), " (");
        append_u64(value, &pos, sizeof(value), g_sys.cpu_count);
        append_s(value, &pos, sizeof(value), ")");
    }
    add_key_value(&o->moduleArgs, "CPU", value);
    return true;
}

void ffInitGPUOptions(FFGPUOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyGPUOptions(FFGPUOptions* o) { (void)o; }
bool ffPrintGPU(FFGPUOptions* o)
{
    char value[96];
    unsigned pos = 0;
    append_s(value, &pos, sizeof(value), "VGA compatible controller");
    if (g_sys.display_driver[0]) {
        append_s(value, &pos, sizeof(value), " (");
        append_s(value, &pos, sizeof(value), g_sys.display_driver);
        append_s(value, &pos, sizeof(value), ")");
    }
    add_key_value(&o->moduleArgs, "GPU", value);
    return true;
}

void ffInitMemoryOptions(FFMemoryOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyMemoryOptions(FFMemoryOptions* o) { (void)o; }
bool ffPrintMemory(FFMemoryOptions* o)
{
    char value[128];
    unsigned pos = 0;
    append_size(value, &pos, sizeof(value), g_sys.memory_used);
    append_s(value, &pos, sizeof(value), " / ");
    append_size(value, &pos, sizeof(value), g_sys.memory_total);
    add_key_value(&o->moduleArgs, "Memory", value);
    return true;
}

void ffInitBreakOptions(FFBreakOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyBreakOptions(FFBreakOptions* o) { (void)o; }
bool ffPrintBreak(FFBreakOptions* o) { (void)o; add_empty_line(); return true; }

void ffInitColorsOptions(FFColorsOptions* o) { init_args(&o->moduleArgs); }
void ffDestroyColorsOptions(FFColorsOptions* o) { (void)o; }
bool ffPrintColors(FFColorsOptions* o) { add_key_value(&o->moduleArgs, "Colors", "VGA 16-color palette"); return true; }

int delta_main(unsigned drive)
{
    (void)drive;
    return main();
}
