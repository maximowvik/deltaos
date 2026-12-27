/* sh_vars.c — строковые помощники, таблицы переменных/функций/алиасов,
 * вывод в консоль/файл и сопоставление с шаблоном (glob). */
#include "myshell.h"

sh_var_t sh_vars[SH_MAX_VARS];
sh_func_t sh_funcs[SH_MAX_FUNCS];
sh_alias_t sh_aliases[SH_MAX_ALIASES];
char sh_arg0[128];
char sh_posargs[SH_MAX_POS][SH_VAL_LEN];
int sh_posargc;
int sh_status;
int sh_break_flag;
int sh_continue_flag;
int sh_return_flag;
int sh_default_in = -1;
int sh_default_out = -1;
int sh_default_err = -1;
int sh_alias_depth;

int sh_strcmp(const char *a, const char *b)
{
    if (!a) a = "";
    if (!b) b = "";
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int sh_strncmp(const char *a, const char *b, int n)
{
    int i = 0;
    if (!a) a = "";
    if (!b) b = "";
    while (i < n && a[i] && a[i] == b[i]) i++;
    if (i >= n) return 0;
    return (unsigned char)a[i] - (unsigned char)b[i];
}

char *sh_strstr(const char *h, const char *n)
{
    int nl;
    if (!h || !n) return 0;
    nl = (int)strlen(n);
    if (nl == 0) return (char *)h;
    while (*h) {
        int i = 0;
        while (i < nl && h[i] == n[i]) i++;
        if (i == nl) return (char *)h;
        h++;
    }
    return 0;
}

void sh_copy_str(char *dst, const char *src, int cap)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (!src) src = "";
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

void sh_append_str(char *dst, const char *src, int cap)
{
    int n;
    if (!dst || !src || cap <= 0) return;
    n = (int)strlen(dst);
    while (*src && n + 1 < cap) dst[n++] = *src++;
    dst[n] = '\0';
}

int sh_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

int sh_is_digit(char c)
{
    return c >= '0' && c <= '9';
}

int sh_is_name_start(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

int sh_is_name_char(char c)
{
    return sh_is_name_start(c) || sh_is_digit(c);
}

int sh_parse_int(const char *s, int *out)
{
    int neg = 0;
    long v = 0;
    int any = 0;
    if (!s || !out) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while (*s) {
            int d;
            if (*s >= '0' && *s <= '9') d = *s - '0';
            else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
            else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
            else break;
            v = v * 16 + d;
            any = 1;
            s++;
        }
    } else {
        while (sh_is_digit(*s)) {
            v = v * 10 + (*s - '0');
            any = 1;
            s++;
        }
    }
    while (*s == ' ' || *s == '\t') s++;
    if (!any || *s != '\0') return 0;
    *out = (int)(neg ? -v : v);
    return 1;
}

void sh_utoa(unsigned v, char *buf, int cap, int base, int upper)
{
    char tmp[40];
    int n = 0, i = 0;
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (!buf || cap <= 0) return;
    if (v == 0) tmp[n++] = '0';
    while (v && n < (int)sizeof(tmp)) {
        tmp[n++] = dig[v % (unsigned)base];
        v /= (unsigned)base;
    }
    while (n > 0 && i + 1 < cap) buf[i++] = tmp[--n];
    buf[i] = '\0';
}

void sh_itoa(int v, char *buf, int cap)
{
    char tmp[24];
    int n = 0, i = 0;
    unsigned u;
    if (!buf || cap <= 0) return;
    if (v < 0) {
        if (cap > 1) buf[i++] = '-';
        u = (unsigned)(-(v + 1)) + 1u;
    } else {
        u = (unsigned)v;
    }
    if (u == 0) tmp[n++] = '0';
    while (u) {
        tmp[n++] = (char)('0' + (u % 10u));
        u /= 10u;
    }
    while (n > 0 && i + 1 < cap) buf[i++] = tmp[--n];
    buf[i] = '\0';
}

int sh_var_valid_name(const char *name)
{
    int i = 0;
    if (!name || !sh_is_name_start(name[0])) return 0;
    for (i = 1; name[i]; i++)
        if (!sh_is_name_char(name[i])) return 0;
    return 1;
}

const char *sh_var_get(const char *name)
{
    int i;
    static char numbuf[32];
    if (!name) return 0;
    if (name[0] == '?' && name[1] == '\0') {
        sh_itoa(sh_status, numbuf, sizeof(numbuf));
        return numbuf;
    }
    if ((name[0] == '$' && name[1] == '\0')) {
        sh_itoa(delta_getpid(), numbuf, sizeof(numbuf));
        return numbuf;
    }
    if (name[0] == '#' && name[1] == '\0') {
        sh_itoa(sh_posargc, numbuf, sizeof(numbuf));
        return numbuf;
    }
    if (name[0] == '0' && name[1] == '\0') return sh_arg0;
    if (name[0] >= '1' && name[0] <= '9' && name[1] == '\0') {
        int idx = name[0] - '0';
        if (idx <= sh_posargc) return sh_posargs[idx - 1];
        return "";
    }
    for (i = 0; i < SH_MAX_VARS; i++) {
        if (sh_vars[i].set && sh_strcmp(sh_vars[i].name, name) == 0)
            return sh_vars[i].val;
    }
    return 0;
}

int sh_var_set(const char *name, const char *val, int exported)
{
    int i, free_slot = -1;
    if (!name || !name[0]) return -1;
    if (!val) val = "";
    for (i = 0; i < SH_MAX_VARS; i++) {
        if (sh_vars[i].set && sh_strcmp(sh_vars[i].name, name) == 0) {
            sh_copy_str(sh_vars[i].val, val, SH_VAL_LEN);
            if (exported) sh_vars[i].exported = 1;
            return 0;
        }
        if (!sh_vars[i].set && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return -1;
    sh_copy_str(sh_vars[free_slot].name, name, SH_NAME_LEN);
    sh_copy_str(sh_vars[free_slot].val, val, SH_VAL_LEN);
    sh_vars[free_slot].set = 1;
    sh_vars[free_slot].exported = exported ? 1 : 0;
    return 0;
}

int sh_var_unset(const char *name)
{
    int i;
    for (i = 0; i < SH_MAX_VARS; i++) {
        if (sh_vars[i].set && sh_strcmp(sh_vars[i].name, name) == 0) {
            sh_vars[i].set = 0;
            sh_vars[i].name[0] = '\0';
            sh_vars[i].val[0] = '\0';
            return 0;
        }
    }
    return 0;
}

int sh_func_find(const char *name)
{
    int i;
    for (i = 0; i < SH_MAX_FUNCS; i++) {
        if (sh_funcs[i].name[0] &&
            sh_strcmp(sh_funcs[i].name, name) == 0)
            return i;
    }
    return -1;
}

int sh_func_define(const char *name, const char *body)
{
    int i, slot = -1;
    if (!name || !name[0]) return -1;
    for (i = 0; i < SH_MAX_FUNCS; i++) {
        if (sh_funcs[i].name[0] &&
            sh_strcmp(sh_funcs[i].name, name) == 0) {
            slot = i;
            break;
        }
        if (!sh_funcs[i].name[0] && slot < 0) slot = i;
    }
    if (slot < 0) return -1;
    sh_copy_str(sh_funcs[slot].name, name, SH_NAME_LEN);
    sh_copy_str(sh_funcs[slot].body, body ? body : "", SH_BODY_LEN);
    return 0;
}

const char *sh_alias_get(const char *name)
{
    int i;
    for (i = 0; i < SH_MAX_ALIASES; i++) {
        if (sh_aliases[i].name[0] &&
            sh_strcmp(sh_aliases[i].name, name) == 0)
            return sh_aliases[i].val;
    }
    return 0;
}

int sh_alias_set(const char *name, const char *val)
{
    int i, slot = -1;
    if (!name || !name[0]) return -1;
    for (i = 0; i < SH_MAX_ALIASES; i++) {
        if (sh_aliases[i].name[0] &&
            sh_strcmp(sh_aliases[i].name, name) == 0) {
            slot = i;
            break;
        }
        if (!sh_aliases[i].name[0] && slot < 0) slot = i;
    }
    if (slot < 0) return -1;
    sh_copy_str(sh_aliases[slot].name, name, SH_NAME_LEN);
    sh_copy_str(sh_aliases[slot].val, val ? val : "", SH_VAL_LEN);
    return 0;
}

int sh_alias_unset(const char *name)
{
    int i;
    for (i = 0; i < SH_MAX_ALIASES; i++) {
        if (sh_aliases[i].name[0] &&
            sh_strcmp(sh_aliases[i].name, name) == 0) {
            sh_aliases[i].name[0] = '\0';
            sh_aliases[i].val[0] = '\0';
            return 0;
        }
    }
    return 0;
}

static void sh_console_write(const char *s, int len)
{
    char tmp[128];
    while (len > 0) {
        int k = len > 127 ? 127 : len;
        int i;
        for (i = 0; i < k; i++) tmp[i] = s[i];
        tmp[k] = '\0';
        delta_vga_print(tmp);
        delta_serial_print(tmp);
        s += k;
        len -= k;
    }
}

void sh_emit(int fd, const char *s, int len)
{
    if (!s) return;
    if (len < 0) len = (int)strlen(s);
    if (len == 0) return;
    if (fd < 0) {
        sh_console_write(s, len);
        return;
    }
    while (len > 0) {
        int n = fs_write(fd, s, (unsigned)len);
        if (n <= 0) break;
        s += n;
        len -= n;
    }
}

void sh_out(int fd, const char *s)
{
    sh_emit(fd, s, -1);
}

void sh_err(int fd, const char *s)
{
    sh_emit(fd == -1 ? sh_default_err : fd, s, -1);
}

void sh_init_state(void)
{
    char pwd[160];
    int len;
    int i;
    for (i = 0; i < SH_MAX_VARS; i++) sh_vars[i].set = 0;
    for (i = 0; i < SH_MAX_FUNCS; i++) sh_funcs[i].name[0] = '\0';
    for (i = 0; i < SH_MAX_ALIASES; i++) sh_aliases[i].name[0] = '\0';
    sh_copy_str(sh_arg0, "/system/bin/deltaos_comand_line_interpretator.elf", sizeof(sh_arg0));
    sh_posargc = 0;
    sh_status = 0;
    sh_copy_str(pwd, "/", sizeof(pwd));
    len = delta_get_cwd(pwd, sizeof(pwd));
    if (len < 0) sh_copy_str(pwd, "/", sizeof(pwd));
    sh_var_set("HOME", "/", 1);
    sh_var_set("PATH", "/system/bin:/programs:/programs/debug", 1);
    sh_var_set("PWD", pwd, 0);
    sh_var_set("OLDPWD", "", 0);
    sh_var_set("IFS", " \t\n", 0);
    sh_var_set("PS1", "\\w \\$ ", 0);
    sh_var_set("SHELL", "/system/bin/deltaos_comand_line_interpretator.elf", 1);
    sh_var_set("TERM", "vt220", 1);
    sh_var_set("BASH_VERSION", "5.2-deltaos", 0);
    sh_var_set("0", sh_arg0, 0);
}

/* Сопоставление строки шаблону с * и ? (рекурсивно, без regex). */
int sh_glob_match(const char *pat, const char *str)
{
    if (!pat || !str) return 0;
    if (*pat == '\0') return *str == '\0';
    if (*pat == '*') {
        while (*pat == '*') pat++;
        if (*pat == '\0') return 1;
        while (*str) {
            if (sh_glob_match(pat, str)) return 1;
            str++;
        }
        return sh_glob_match(pat, str);
    }
    if (*pat == '?' || *pat == *str) {
        if (*str == '\0' && *pat != '?') return 0;
        if (*pat == '?')
            return *str ? sh_glob_match(pat + 1, str + 1) : 0;
        return sh_glob_match(pat + 1, str + 1);
    }
    return 0;
}
