/* sh_builtins.c — встроенные команды bash-совместимого deltaos_comand_line_interpretator.elf. */
#include "myshell.h"

static int bi_strcmp(const char *a, const char *b) { return sh_strcmp(a, b); }

static void bi_out_line(int fd, const char *s)
{
    sh_out(fd, s);
    sh_out(fd, "\n");
}

static int bi_echo(int argc, char **argv, int out_fd)
{
    int i = 1;
    int newline = 1;
    int escapes = 0;
    int first = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        int j = 1;
        int ok = 1;
        for (; argv[i][j]; j++) {
            if (argv[i][j] == 'n') newline = 0;
            else if (argv[i][j] == 'e') escapes = 1;
            else if (argv[i][j] == 'E') escapes = 0;
            else { ok = 0; break; }
        }
        if (!ok) break;
        i++;
    }
    for (; i < argc; i++) {
        const char *p = argv[i];
        if (!first) sh_out(out_fd, " ");
        first = 0;
        if (!escapes) {
            sh_out(out_fd, p);
        } else {
            char buf[256];
            int n = 0;
            while (*p) {
                if (*p == '\\' && p[1]) {
                    p++;
                    if (*p == 'n') { buf[n++] = '\n'; }
                    else if (*p == 't') { buf[n++] = '\t'; }
                    else if (*p == 'r') { buf[n++] = '\r'; }
                    else if (*p == '\\') { buf[n++] = '\\'; }
                    else if (*p == '0') { buf[n++] = '\0'; }
                    else { buf[n++] = '\\'; buf[n++] = *p; }
                    p++;
                } else {
                    buf[n++] = *p++;
                }
                if (n > (int)sizeof(buf) - 4) {
                    sh_emit(out_fd, buf, n);
                    n = 0;
                }
            }
            sh_emit(out_fd, buf, n);
        }
    }
    if (newline) sh_out(out_fd, "\n");
    return 0;
}

static int bi_printf(int argc, char **argv, int out_fd)
{
    const char *fmt;
    int ai = 2;
    int converted;
    if (argc < 2) return 1;
    fmt = argv[1];
    do {
        const char *p = fmt;
        char chunk[128];
        int cn = 0;
        converted = 0;
        while (*p) {
            if (*p == '\\' && p[1]) {
                p++;
                if (*p == 'n') chunk[cn++] = '\n';
                else if (*p == 't') chunk[cn++] = '\t';
                else if (*p == 'r') chunk[cn++] = '\r';
                else if (*p == 'a') chunk[cn++] = '\a';
                else if (*p == 'b') chunk[cn++] = '\b';
                else if (*p == '\\') chunk[cn++] = '\\';
                else if (*p == '0') chunk[cn++] = '\0';
                else chunk[cn++] = *p;
                p++;
            } else if (*p == '%' && p[1]) {
                const char *s;
                char num[40];
                p++;
                if (*p == '%') { chunk[cn++] = '%'; p++; }
                else {
                    /* пропустить флаги/ширину/точность */
                    while (*p == '#' || *p == '0' || *p == '-' || *p == '+' ||
                           *p == ' ' || (*p >= '1' && *p <= '9') || *p == '.')
                        p++;
                    if (*p == 's') {
                        s = (ai < argc) ? argv[ai++] : "";
                        p++;
                        converted = 1;
                        sh_emit(out_fd, chunk, cn);
                        cn = 0;
                        sh_out(out_fd, s);
                        continue;
                    } else if (*p == 'c') {
                        int ch = (ai < argc && argv[ai][0]) ? (unsigned char)argv[ai][0] : 0;
                        if (ai < argc) ai++;
                        p++;
                        chunk[cn++] = (char)ch;
                        converted = 1;
                    } else if (*p == 'd' || *p == 'i') {
                        int v = 0;
                        if (ai < argc) sh_parse_int(argv[ai++], &v);
                        p++;
                        sh_itoa(v, num, sizeof(num));
                        converted = 1;
                        sh_emit(out_fd, chunk, cn);
                        cn = 0;
                        sh_out(out_fd, num);
                        continue;
                    } else if (*p == 'u' || *p == 'x' || *p == 'X') {
                        int v = 0;
                        int base = (*p == 'u') ? 10 : 16;
                        if (ai < argc) sh_parse_int(argv[ai++], &v);
                        sh_utoa((unsigned)v, num, sizeof(num), base, *p == 'X');
                        p++;
                        converted = 1;
                        sh_emit(out_fd, chunk, cn);
                        cn = 0;
                        sh_out(out_fd, num);
                        continue;
                    } else {
                        chunk[cn++] = '%';
                        chunk[cn++] = *p ? *p++ : '\0';
                    }
                }
            } else {
                chunk[cn++] = *p++;
            }
            if (cn > (int)sizeof(chunk) - 4) {
                sh_emit(out_fd, chunk, cn);
                cn = 0;
            }
        }
        if (cn > 0) sh_emit(out_fd, chunk, cn);
    } while (converted && ai < argc);
    return 0;
}

static int bi_pwd(int out_fd)
{
    char buf[200];
    int n = delta_get_cwd_locator(buf, sizeof(buf));
    if (n < 0 || !buf[0]) n = delta_get_cwd(buf, sizeof(buf));
    if (n < 0) { buf[0] = '/'; buf[1] = '\0'; }
    bi_out_line(out_fd, buf);
    return 0;
}

static int bi_cd(int argc, char **argv, int out_fd, int err_fd)
{
    char oldpwd[SH_VAL_LEN];
    char target[SH_VAL_LEN];
    const char *p;
    if (argc > 1) p = argv[1];
    else p = sh_var_get("HOME") ? sh_var_get("HOME") : "/";
    if (sh_strcmp(p, "-") == 0) {
        p = sh_var_get("OLDPWD");
        if (!p || !p[0]) { sh_err(err_fd, "cd: OLDPWD not set\n"); return 1; }
        bi_out_line(out_fd, p);
    }
    sh_copy_str(target, p, sizeof(target));
    if (target[0] == '~' && (target[1] == '\0' || target[1] == '/')) {
        const char *home = sh_var_get("HOME");
        char tmp[SH_VAL_LEN];
        sh_copy_str(tmp, home ? home : "/", sizeof(tmp));
        sh_append_str(tmp, target + 1, sizeof(tmp));
        sh_copy_str(target, tmp, sizeof(target));
    }
    sh_copy_str(oldpwd, sh_var_get("PWD") ? sh_var_get("PWD") : "", sizeof(oldpwd));
    if (delta_chdir(target) != 0) {
        char msg[256];
        sh_copy_str(msg, "cd: ", sizeof(msg));
        sh_append_str(msg, target, sizeof(msg));
        sh_append_str(msg, ": No such file or directory\n", sizeof(msg));
        sh_err(err_fd, msg);
        return 1;
    }
    sh_var_set("OLDPWD", oldpwd, 0);
    {
        char cwd[SH_VAL_LEN];
        int n = delta_get_cwd(cwd, sizeof(cwd));
        if (n < 0) sh_copy_str(cwd, target, sizeof(cwd));
        sh_var_set("PWD", cwd, 0);
    }
    return 0;
}

static int bi_export(int argc, char **argv, int err_fd)
{
    int i;
    if (argc == 1) {
        for (i = 0; i < SH_MAX_VARS; i++) {
            if (sh_vars[i].set && sh_vars[i].exported) {
                char line[SH_NAME_LEN + SH_VAL_LEN + 8];
                sh_copy_str(line, "export ", sizeof(line));
                sh_append_str(line, sh_vars[i].name, sizeof(line));
                sh_append_str(line, "=", sizeof(line));
                sh_append_str(line, sh_vars[i].val, sizeof(line));
                sh_append_str(line, "\n", sizeof(line));
                sh_out(-1, line);
            }
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *eq = strchr(a, '=');
        if (eq) {
            char name[SH_NAME_LEN];
            int n = (int)(eq - a);
            if (n >= SH_NAME_LEN) n = SH_NAME_LEN - 1;
            {
                int j;
                for (j = 0; j < n; j++) name[j] = a[j];
                name[n] = '\0';
            }
            if (!sh_var_valid_name(name)) {
                sh_err(err_fd, "export: not a valid identifier\n");
                continue;
            }
            sh_var_set(name, eq + 1, 1);
        } else if (sh_var_valid_name(a)) {
            const char *v = sh_var_get(a);
            sh_var_set(a, v ? v : "", 1);
        } else {
            sh_err(err_fd, "export: not a valid identifier\n");
        }
    }
    return 0;
}

static int bi_unset(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] == 'f') {
            int j;
            for (j = 2; j < argc; j++) {
                int k;
                for (k = 0; k < SH_MAX_FUNCS; k++)
                    if (bi_strcmp(sh_funcs[k].name, argv[j]) == 0)
                        sh_funcs[k].name[0] = '\0';
            }
            return 0;
        }
        sh_var_unset(argv[i]);
        sh_alias_unset(argv[i]);
    }
    return 0;
}

static int bi_set(int argc, char **argv)
{
    int i;
    if (argc == 1) {
        for (i = 0; i < SH_MAX_VARS; i++) {
            if (sh_vars[i].set) {
                char line[SH_NAME_LEN + SH_VAL_LEN + 4];
                sh_copy_str(line, sh_vars[i].name, sizeof(line));
                sh_append_str(line, "=", sizeof(line));
                sh_append_str(line, sh_vars[i].val, sizeof(line));
                sh_append_str(line, "\n", sizeof(line));
                sh_out(-1, line);
            }
        }
        return 0;
    }
    if (argc > 2 && bi_strcmp(argv[1], "--") == 0) {
        int k = 0;
        for (i = 2; i < argc && k < SH_MAX_POS; i++, k++)
            sh_copy_str(sh_posargs[k], argv[i], SH_VAL_LEN);
        sh_posargc = k;
    }
    return 0;
}

static int bi_shift(int argc, char **argv)
{
    int n = 1, i;
    if (argc > 1) sh_parse_int(argv[1], &n);
    if (n < 0) return 1;
    if (n > sh_posargc) n = sh_posargc;
    for (i = 0; i + n < sh_posargc; i++)
        sh_copy_str(sh_posargs[i], sh_posargs[i + n], SH_VAL_LEN);
    sh_posargc -= n;
    return 0;
}

static int bi_read(int argc, char **argv, int in_fd)
{
    char line[512];
    int len = 0;
    int start = 1;
    int i;
    int fd = (in_fd == -1) ? 0 : in_fd;
    while (start < argc && argv[start][0] == '-') start++;
    for (;;) {
        char c;
        int r = fs_read(fd, &c, 1);
        if (r <= 0) break;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (len + 1 < (int)sizeof(line)) line[len++] = c;
    }
    line[len] = '\0';
    if (start >= argc) {
        sh_var_set("REPLY", line, 0);
        return 0;
    }
    /* простое разделение по IFS-пробелам */
    {
        int pos = 0;
        for (i = start; i < argc; i++) {
            char word[SH_VAL_LEN];
            int n = 0;
            while (line[pos] == ' ' || line[pos] == '\t') pos++;
            if (i == argc - 1) {
                sh_copy_str(word, line + pos, sizeof(word));
                pos = len;
            } else {
                while (line[pos] && line[pos] != ' ' && line[pos] != '\t' &&
                       n + 1 < (int)sizeof(word))
                    word[n++] = line[pos++];
                word[n] = '\0';
            }
            sh_var_set(argv[i], word, 0);
        }
    }
    return 0;
}

static int bi_test_eval(int argc, char **argv)
{
    int i = 1;
    int neg = 0;
    int res = 0;
    if (bi_strcmp(argv[0], "[") == 0) {
        if (argc > 0 && bi_strcmp(argv[argc - 1], "]") == 0) argc--;
    }
    while (i < argc && bi_strcmp(argv[i], "!") == 0) { neg = !neg; i++; }
    if (i >= argc) return neg ? 0 : 1;
    if (i + 1 == argc) res = argv[i][0] != '\0';
    else if (i + 2 == argc) {
        const char *op = argv[i];
        const char *arg = argv[i + 1];
        if (bi_strcmp(op, "-n") == 0) res = arg[0] != '\0';
        else if (bi_strcmp(op, "-z") == 0) res = arg[0] == '\0';
        else if (bi_strcmp(op, "-e") == 0) {
            unsigned sz = 0; int d = 0;
            res = fs_stat(arg, &sz, &d);
        } else if (bi_strcmp(op, "-f") == 0) {
            unsigned sz = 0; int d = 0;
            res = fs_stat(arg, &sz, &d) && !d;
        } else if (bi_strcmp(op, "-d") == 0) {
            unsigned sz = 0; int d = 0;
            res = fs_stat(arg, &sz, &d) && d;
        } else {
            res = arg[0] != '\0';
        }
    } else if (i + 3 <= argc) {
        const char *a = argv[i], *op = argv[i + 1], *b = argv[i + 2];
        if (bi_strcmp(op, "=") == 0 || bi_strcmp(op, "==") == 0)
            res = bi_strcmp(a, b) == 0;
        else if (bi_strcmp(op, "!=") == 0)
            res = bi_strcmp(a, b) != 0;
        else {
            int va = 0, vb = 0;
            sh_parse_int(a, &va);
            sh_parse_int(b, &vb);
            if (bi_strcmp(op, "-eq") == 0) res = va == vb;
            else if (bi_strcmp(op, "-ne") == 0) res = va != vb;
            else if (bi_strcmp(op, "-lt") == 0) res = va < vb;
            else if (bi_strcmp(op, "-le") == 0) res = va <= vb;
            else if (bi_strcmp(op, "-gt") == 0) res = va > vb;
            else if (bi_strcmp(op, "-ge") == 0) res = va >= vb;
            else res = 0;
        }
    }
    if (neg) res = !res;
    return res ? 0 : 1;
}

static int bi_source(int argc, char **argv, int err_fd)
{
    if (argc < 2) { sh_err(err_fd, "source: filename argument required\n"); return 1; }
    return sh_source_file(argv[1]);
}

static int bi_eval(int argc, char **argv)
{
    char line[SH_LINE_MAX];
    int i;
    line[0] = '\0';
    for (i = 1; i < argc; i++) {
        if (i > 1) sh_append_str(line, " ", sizeof(line));
        sh_append_str(line, argv[i], sizeof(line));
    }
    return sh_parse_and_exec(line);
}

static int bi_alias(int argc, char **argv)
{
    int i;
    if (argc == 1) {
        for (i = 0; i < SH_MAX_ALIASES; i++) {
            if (sh_aliases[i].name[0]) {
                char line[SH_NAME_LEN + SH_VAL_LEN + 8];
                sh_copy_str(line, sh_aliases[i].name, sizeof(line));
                sh_append_str(line, "='", sizeof(line));
                sh_append_str(line, sh_aliases[i].val, sizeof(line));
                sh_append_str(line, "'\n", sizeof(line));
                sh_out(-1, line);
            }
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq && eq > argv[i]) {
            char name[SH_NAME_LEN];
            int n = (int)(eq - argv[i]);
            if (n >= SH_NAME_LEN) n = SH_NAME_LEN - 1;
            {
                int j;
                for (j = 0; j < n; j++) name[j] = argv[i][j];
                name[n] = '\0';
            }
            sh_alias_set(name, eq + 1);
        } else {
            const char *v = sh_alias_get(argv[i]);
            if (v) {
                char line[SH_NAME_LEN + SH_VAL_LEN + 8];
                sh_copy_str(line, argv[i], sizeof(line));
                sh_append_str(line, "='", sizeof(line));
                sh_append_str(line, v, sizeof(line));
                sh_append_str(line, "'\n", sizeof(line));
                sh_out(-1, line);
            }
        }
    }
    return 0;
}

static int bi_type(int argc, char **argv, int out_fd)
{
    int i;
    for (i = 1; i < argc; i++) {
        char line[256];
        char path[200];
        if (sh_is_builtin(argv[i])) {
            sh_copy_str(line, argv[i], sizeof(line));
            sh_append_str(line, " is a shell builtin\n", sizeof(line));
        } else if (sh_func_find(argv[i]) >= 0) {
            sh_copy_str(line, argv[i], sizeof(line));
            sh_append_str(line, " is a function\n", sizeof(line));
        } else if (sh_alias_get(argv[i])) {
            sh_copy_str(line, argv[i], sizeof(line));
            sh_append_str(line, " is aliased to ", sizeof(line));
            sh_append_str(line, sh_alias_get(argv[i]), sizeof(line));
            sh_append_str(line, "\n", sizeof(line));
        } else if (sh_find_elf(argv[i], path, sizeof(path))) {
            sh_copy_str(line, argv[i], sizeof(line));
            sh_append_str(line, " is ", sizeof(line));
            sh_append_str(line, path, sizeof(line));
            sh_append_str(line, "\n", sizeof(line));
        } else {
            sh_copy_str(line, argv[i], sizeof(line));
            sh_append_str(line, ": not found\n", sizeof(line));
        }
        sh_out(out_fd, line);
    }
    return 0;
}

static int bi_help(int out_fd)
{
    static const char *text =
        "DeltaOS bash-compatible shell\n"
        "Built-ins: cd pwd echo printf export unset set read test [ true false : "
        "source . eval alias unalias type exit break continue return local\n"
        "File commands: ls cat mkdir touch rm cp SRC DST mv SRC DST rename OLD NEW\n"
        "System: lsblk lsusb dmesg date clear power off|reboot\n"
        "Syntax: | && || ; > >> < 2> 2>&1 &> $VAR ${VAR} $() $(( )) "
        "if/then/fi for/in/do/done while/until case/esac functions\n";
    sh_out(out_fd, text);
    return 0;
}

static int bi_power(int argc, char **argv, int err_fd)
{
    if (argc > 1 && bi_strcmp(argv[1], "off") == 0) { delta_power(0); return 0; }
    if (argc > 1 && bi_strcmp(argv[1], "reboot") == 0) { delta_power(1); return 0; }
    if (argc > 1 && bi_strcmp(argv[1], "sleep") == 0) {
        sh_err(err_fd, "Sleep (S3) is not supported yet.\n");
        return 0;
    }
    sh_err(err_fd, "power: usage: power off|reboot\n");
    return 1;
}

static int bi_kill(int argc, char **argv, int err_fd)
{
    int i = 1;
    int sig = 15;
    int pid = 0;
    if (argc > 1 && argv[1][0] == '-' && argv[1][1] == '9') { sig = 9; i = 2; }
    if (i >= argc || !sh_parse_int(argv[i], &pid)) {
        sh_err(err_fd, "kill: usage: kill [-9] pid\n");
        return 1;
    }
    return delta_kill(pid, sig) == 0 ? 0 : 1;
}

static int bi_wait(int argc, char **argv)
{
    int st = 0;
    if (argc > 1) {
        int pid = 0;
        if (sh_parse_int(argv[1], &pid)) delta_wait(pid, &st);
        return st;
    }
    for (;;) {
        int r = delta_wait(0, &st);
        if (r <= 0) break;
    }
    return st;
}

/* --- файловые встроенные команды --------------------------------------- */

int sh_builtin_ls(int argc, char **argv, int out_fd, int err_fd)
{
    static struct sys_dirent entries[128];
    int i;
    int npaths = 0;
    int start = 1;
    while (start < argc && argv[start][0] == '-' && argv[start][1]) start++;
    for (i = start; i < argc; i++) npaths++;
    if (npaths == 0) {
        char cwd[200];
        int n = delta_get_cwd(cwd, sizeof(cwd));
        if (n < 0) sh_copy_str(cwd, "/", sizeof(cwd));
        npaths = 1;
        start = -1; /* использовать cwd */
        for (i = 0; ; ) {
            int count = delta_read_dir(cwd, entries, 128);
            int k;
            if (count < 0) { sh_err(err_fd, "ls: cannot open directory\n"); return 1; }
            for (k = 0; k < count; k++) {
                char line[128];
                sh_copy_str(line, entries[k].is_dir ? "[dir]  " : "[file] ", sizeof(line));
                sh_append_str(line, entries[k].name, sizeof(line));
                sh_append_str(line, "\n", sizeof(line));
                sh_out(out_fd, line);
            }
            return 0;
        }
    }
    for (i = start; i < argc; i++) {
        int count;
        int k;
        int single = (argc - start == 1);
        count = delta_read_dir(argv[i], entries, 128);
        if (count < 0) {
            unsigned sz = 0; int is_dir = 0;
            if (fs_stat(argv[i], &sz, &is_dir) && !is_dir) {
                char line[160];
                sh_copy_str(line, "[file] ", sizeof(line));
                sh_append_str(line, argv[i], sizeof(line));
                sh_append_str(line, "\n", sizeof(line));
                sh_out(out_fd, line);
                continue;
            }
            sh_err(err_fd, "ls: cannot access directory\n");
            continue;
        }
        if (!single) {
            char hdr[160];
            sh_copy_str(hdr, argv[i], sizeof(hdr));
            sh_append_str(hdr, ":\n", sizeof(hdr));
            sh_out(out_fd, hdr);
        }
        for (k = 0; k < count; k++) {
            char line[128];
            sh_copy_str(line, entries[k].is_dir ? "[dir]  " : "[file] ", sizeof(line));
            sh_append_str(line, entries[k].name, sizeof(line));
            sh_append_str(line, "\n", sizeof(line));
            sh_out(out_fd, line);
        }
    }
    return 0;
}

int sh_builtin_cat(int argc, char **argv, int in_fd, int out_fd, int err_fd)
{
    int i;
    if (argc < 2) {
        int fd = (in_fd == -1) ? 0 : in_fd;
        char buf[256];
        for (;;) {
            int n = fs_read(fd, buf, sizeof(buf));
            if (n <= 0) break;
            sh_emit(out_fd, buf, n);
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        int fd = fs_open(argv[i], SYS_O_RDONLY);
        char buf[256];
        if (fd < 0) {
            char msg[256];
            sh_copy_str(msg, "cat: ", sizeof(msg));
            sh_append_str(msg, argv[i], sizeof(msg));
            sh_append_str(msg, ": No such file\n", sizeof(msg));
            sh_err(err_fd, msg);
            continue;
        }
        for (;;) {
            int n = fs_read(fd, buf, sizeof(buf));
            if (n <= 0) break;
            sh_emit(out_fd, buf, n);
        }
        fs_close(fd);
    }
    return 0;
}

static int bi_mkdir(int argc, char **argv, int err_fd)
{
    int i;
    int r = 0;
    for (i = 1; i < argc; i++)
        if (!fs_mkdir(argv[i])) { sh_err(err_fd, "mkdir: failed\n"); r = 1; }
    return r;
}

static int bi_touch(int argc, char **argv, int err_fd)
{
    int i;
    int r = 0;
    for (i = 1; i < argc; i++) {
        int fd = fs_open(argv[i], SYS_O_CREAT | SYS_O_WRONLY);
        if (fd < 0) { sh_err(err_fd, "touch: failed\n"); r = 1; }
        else fs_close(fd);
    }
    return r;
}

static int bi_rm(int argc, char **argv, int err_fd)
{
    int i;
    int r = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (!fs_unlink(argv[i])) { sh_err(err_fd, "rm: failed\n"); r = 1; }
    }
    return r;
}

int sh_builtin_cp(int argc, char **argv, int out_fd, int err_fd)
{
    char src[200], dst[200];
    unsigned size = 0;
    int is_dir = 0;
    void *buf;
    unsigned got = 0;
    (void)out_fd;
    if (argc < 3) { sh_err(err_fd, "cp: missing operand\n"); return 1; }
    sh_copy_str(src, argv[1], sizeof(src));
    sh_copy_str(dst, argv[2], sizeof(dst));
    if (!fs_stat(src, &size, &is_dir) || is_dir) {
        sh_err(err_fd, "cp: source not found\n");
        return 1;
    }
    {
        unsigned dsz = 0; int ddir = 0;
        if (fs_stat(dst, &dsz, &ddir) && ddir) {
            const char *base = src;
            int j;
            for (j = 0; src[j]; j++) if (src[j] == '/') base = src + j + 1;
            sh_append_str(dst, "/", sizeof(dst));
            sh_append_str(dst, base, sizeof(dst));
        }
    }
    if (size > 2097152u) { sh_err(err_fd, "cp: file too large\n"); return 1; }
    buf = delta_alloc(size ? size : 1);
    if (!buf) { sh_err(err_fd, "cp: out of memory\n"); return 1; }
    if (size && !fs_file_read(src, buf, size, &got)) {
        sh_err(err_fd, "cp: read failed\n");
        delta_free(buf);
        return 1;
    }
    if (!fs_file_write(dst, buf, got)) {
        sh_err(err_fd, "cp: write failed\n");
        delta_free(buf);
        return 1;
    }
    delta_free(buf);
    return 0;
}

int sh_builtin_mv(int argc, char **argv, int out_fd, int err_fd)
{
    char dst[200];
    (void)out_fd;
    if (argc < 3) { sh_err(err_fd, "mv: missing operand\n"); return 1; }
    sh_copy_str(dst, argv[2], sizeof(dst));
    {
        unsigned dsz = 0; int ddir = 0;
        if (fs_stat(dst, &dsz, &ddir) && ddir) {
            const char *base = argv[1];
            int j;
            for (j = 0; argv[1][j]; j++) if (argv[1][j] == '/') base = argv[1] + j + 1;
            sh_append_str(dst, "/", sizeof(dst));
            sh_append_str(dst, base, sizeof(dst));
        }
    }
    if (!fs_rename(argv[1], dst)) {
        sh_err(err_fd, "mv: rename failed\n");
        return 1;
    }
    return 0;
}

int sh_builtin_rename(int argc, char **argv, int out_fd, int err_fd)
{
    (void)out_fd;
    if (argc < 3) { sh_err(err_fd, "rename: missing operand\n"); return 1; }
    if (!fs_rename(argv[1], argv[2])) {
        sh_err(err_fd, "rename: failed\n");
        return 1;
    }
    return 0;
}

static int bi_wc(int argc, char **argv, int in_fd, int out_fd, int err_fd)
{
    int total_l = 0, total_w = 0, total_b = 0;
    int i;
    int start = 1;
    for (i = 1; i < argc; i++)
        if (argv[i][0] == '-') start = i + 1;
    if (start >= argc) {
        char buf[256];
        int inword = 0;
        for (;;) {
            int n = fs_read(in_fd == -1 ? 0 : in_fd, buf, sizeof(buf));
            int k;
            if (n <= 0) break;
            for (k = 0; k < n; k++) {
                total_b++;
                if (buf[k] == '\n') total_l++;
                if (buf[k] == ' ' || buf[k] == '\t' || buf[k] == '\n' || buf[k] == '\r') inword = 0;
                else if (!inword) { total_w++; inword = 1; }
            }
        }
        {
            char line[64];
            char num[24];
            line[0] = '\0';
            sh_itoa(total_l, num, sizeof(num)); sh_append_str(line, num, sizeof(line)); sh_append_str(line, " ", sizeof(line));
            sh_itoa(total_w, num, sizeof(num)); sh_append_str(line, num, sizeof(line)); sh_append_str(line, " ", sizeof(line));
            sh_itoa(total_b, num, sizeof(num)); sh_append_str(line, num, sizeof(line)); sh_append_str(line, "\n", sizeof(line));
            sh_out(out_fd, line);
        }
        return 0;
    }
    for (i = start; i < argc; i++) {
        int fd = fs_open(argv[i], SYS_O_RDONLY);
        char buf[256];
        int l = 0, w = 0, b = 0, inword = 0;
        if (fd < 0) { sh_err(err_fd, "wc: cannot open file\n"); continue; }
        for (;;) {
            int n = fs_read(fd, buf, sizeof(buf));
            int k;
            if (n <= 0) break;
            for (k = 0; k < n; k++) {
                b++;
                if (buf[k] == '\n') l++;
                if (buf[k] == ' ' || buf[k] == '\t' || buf[k] == '\n' || buf[k] == '\r') inword = 0;
                else if (!inword) { w++; inword = 1; }
            }
        }
        fs_close(fd);
        {
            char line[256];
            char num[24];
            line[0] = '\0';
            sh_itoa(l, num, sizeof(num)); sh_append_str(line, num, sizeof(line)); sh_append_str(line, " ", sizeof(line));
            sh_itoa(w, num, sizeof(num)); sh_append_str(line, num, sizeof(line)); sh_append_str(line, " ", sizeof(line));
            sh_itoa(b, num, sizeof(num)); sh_append_str(line, num, sizeof(line)); sh_append_str(line, " ", sizeof(line));
            sh_append_str(line, argv[i], sizeof(line)); sh_append_str(line, "\n", sizeof(line));
            sh_out(out_fd, line);
        }
        total_l += l; total_w += w; total_b += b;
    }
    return 0;
}

static int bi_grep(int argc, char **argv, int in_fd, int out_fd, int err_fd)
{
    int i = 1;
    int number = 0;
    const char *pat;
    while (i < argc && argv[i][0] == '-' && argv[i][1]) {
        if (strchr(argv[i], 'n')) number = 1;
        i++;
    }
    if (i >= argc) { sh_err(err_fd, "grep: missing pattern\n"); return 2; }
    pat = argv[i++];
    if (i >= argc) {
        char buf[512];
        int n = 0;
        int lineno = 1;
        char c;
        while (fs_read(in_fd == -1 ? 0 : in_fd, &c, 1) == 1) {
            if (c == '\n') {
                int k;
                buf[n] = '\0';
                n = 0;
                for (k = 0; buf[k]; k++) {
                    if (sh_strstr(buf + k, pat)) {
                        if (number) { char num[24]; sh_itoa(lineno, num, sizeof(num)); sh_out(out_fd, num); sh_out(out_fd, ":"); }
                        sh_out(out_fd, buf);
                        sh_out(out_fd, "\n");
                        break;
                    }
                }
                lineno++;
            } else if (n + 1 < (int)sizeof(buf)) buf[n++] = c;
        }
        return 0;
    }
    for (; i < argc; i++) {
        int fd = fs_open(argv[i], SYS_O_RDONLY);
        char buf[512];
        int n = 0;
        int lineno = 1;
        char c;
        if (fd < 0) { sh_err(err_fd, "grep: cannot open\n"); continue; }
        while (fs_read(fd, &c, 1) == 1) {
            if (c == '\n') {
                int k;
                buf[n] = '\0';
                n = 0;
                for (k = 0; buf[k]; k++) {
                    if (sh_strstr(buf + k, pat)) {
                        if (number) { char num[24]; sh_itoa(lineno, num, sizeof(num)); sh_out(out_fd, num); sh_out(out_fd, ":"); }
                        sh_out(out_fd, buf);
                        sh_out(out_fd, "\n");
                        break;
                    }
                }
                lineno++;
            } else if (n + 1 < (int)sizeof(buf)) buf[n++] = c;
        }
        fs_close(fd);
    }
    return 0;
}

static int bi_sleep(int argc, char **argv)
{
    int n = 0;
    if (argc > 1) sh_parse_int(argv[1], &n);
    if (n > 0) delta_sleep((unsigned)n * 1000u);
    return 0;
}

int sh_source_file(const char *path)
{
    int fd = fs_open(path, SYS_O_RDONLY);
    char *buf;
    int cap = 32768;
    int total = 0;
    char line[SH_LINE_MAX];
    int ln = 0;
    int i;
    int status = 0;
    if (fd < 0) {
        char msg[256];
        sh_copy_str(msg, "source: cannot open ", sizeof(msg));
        sh_append_str(msg, path, sizeof(msg));
        sh_append_str(msg, "\n", sizeof(msg));
        sh_err(-1, msg);
        return 1;
    }
    buf = (char *)delta_alloc((unsigned)cap);
    if (!buf) { fs_close(fd); return 1; }
    for (;;) {
        int n = fs_read(fd, buf + total, (unsigned)(cap - total));
        if (n <= 0) break;
        total += n;
        if (total >= cap) break;
    }
    fs_close(fd);
    for (i = 0; i < total; i++) {
        char c = buf[i];
        if (c == '\r') continue;
        if (c == '\n') {
            line[ln] = '\0';
            status = sh_parse_and_exec(line);
            ln = 0;
        } else if (ln + 1 < (int)sizeof(line)) {
            line[ln++] = c;
        }
    }
    if (ln > 0) {
        line[ln] = '\0';
        status = sh_parse_and_exec(line);
    }
    delta_free(buf);
    return status;
}

/* --- таблица имён встроенных команд ------------------------------------ */

int sh_is_backend_builtin(const char *name)
{
    static const char *names[] = {
        "ls", "cat", "mkdir", "touch", "rm", "cp", "mv", "rename",
        "mkfs", "drives", "lsblk", "lsusb", "dmesg", "date", "clear",
        "drmperf", "set-resolution", "delta-driver", "delta-debug",
        "power", "help"
    };
    int i;
    for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
        if (sh_strcmp(name, names[i]) == 0) return 1;
    return 0;
}

int sh_is_builtin(const char *name)
{
    static const char *names[] = {
        "cd", "pwd", "echo", "printf", "export", "unset", "set", "read",
        "test", "[", "true", "false", ":", "exit", "source", ".", "eval",
        "alias", "unalias", "type", "help", "power", "kill", "wait",
        "jobs", "umask", "break", "continue", "return", "local", "shift",
        "ls", "cat", "mkdir", "touch", "rm", "cp", "mv", "rename",
        "wc", "grep", "sleep", "clear", "date", "command"
    };
    int i;
    for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
        if (sh_strcmp(name, names[i]) == 0) return 1;
    return 0;
}

int sh_builtin_run(const char *name, int argc, char **argv, int in_fd,
                   int out_fd, int err_fd)
{
    if (bi_strcmp(name, "echo") == 0) return bi_echo(argc, argv, out_fd);
    if (bi_strcmp(name, "printf") == 0) return bi_printf(argc, argv, out_fd);
    if (bi_strcmp(name, "pwd") == 0) return bi_pwd(out_fd);
    if (bi_strcmp(name, "cd") == 0) return bi_cd(argc, argv, out_fd, err_fd);
    if (bi_strcmp(name, "export") == 0) return bi_export(argc, argv, err_fd);
    if (bi_strcmp(name, "unset") == 0) return bi_unset(argc, argv);
    if (bi_strcmp(name, "set") == 0) return bi_set(argc, argv);
    if (bi_strcmp(name, "shift") == 0) return bi_shift(argc, argv);
    if (bi_strcmp(name, "read") == 0) return bi_read(argc, argv, in_fd);
    if (bi_strcmp(name, "test") == 0 || bi_strcmp(name, "[") == 0)
        return bi_test_eval(argc, argv);
    if (bi_strcmp(name, "true") == 0 || bi_strcmp(name, ":") == 0) return 0;
    if (bi_strcmp(name, "false") == 0) return 1;
    if (bi_strcmp(name, "exit") == 0) {
        int st = sh_status;
        if (argc > 1) sh_parse_int(argv[1], &st);
        delta_posix_exit(st & 0xff);
    }
    if (bi_strcmp(name, "source") == 0 || bi_strcmp(name, ".") == 0)
        return bi_source(argc, argv, err_fd);
    if (bi_strcmp(name, "eval") == 0) return bi_eval(argc, argv);
    if (bi_strcmp(name, "alias") == 0) return bi_alias(argc, argv);
    if (bi_strcmp(name, "unalias") == 0) {
        int i;
        for (i = 1; i < argc; i++) sh_alias_unset(argv[i]);
        return 0;
    }
    if (bi_strcmp(name, "type") == 0) return bi_type(argc, argv, out_fd);
    if (bi_strcmp(name, "command") == 0) {
        if (argc > 2 && bi_strcmp(argv[1], "-v") == 0) return bi_type(argc - 1, argv + 1, out_fd);
        if (argc > 1) {
            char line[SH_LINE_MAX];
            int i;
            line[0] = '\0';
            for (i = 1; i < argc; i++) {
                if (i > 1) sh_append_str(line, " ", sizeof(line));
                sh_append_str(line, argv[i], sizeof(line));
            }
            return sh_parse_and_exec(line);
        }
        return 0;
    }
    if (bi_strcmp(name, "help") == 0) return bi_help(out_fd);
    if (bi_strcmp(name, "power") == 0) return bi_power(argc, argv, err_fd);
    if (bi_strcmp(name, "kill") == 0) return bi_kill(argc, argv, err_fd);
    if (bi_strcmp(name, "wait") == 0) return bi_wait(argc, argv);
    if (bi_strcmp(name, "jobs") == 0) { sh_out(out_fd, "No jobs\n"); return 0; }
    if (bi_strcmp(name, "umask") == 0) { sh_out(out_fd, "0022\n"); return 0; }
    if (bi_strcmp(name, "break") == 0) { sh_break_flag = 1; return 0; }
    if (bi_strcmp(name, "continue") == 0) { sh_continue_flag = 1; return 0; }
    if (bi_strcmp(name, "return") == 0) {
        int st = sh_status;
        if (argc > 1) sh_parse_int(argv[1], &st);
        sh_status = st;
        sh_return_flag = 1;
        return st;
    }
    if (bi_strcmp(name, "local") == 0) {
        int i;
        for (i = 1; i < argc; i++) {
            const char *eq = strchr(argv[i], '=');
            if (eq) {
                char nm[SH_NAME_LEN];
                int n = (int)(eq - argv[i]);
                if (n >= SH_NAME_LEN) n = SH_NAME_LEN - 1;
                { int j; for (j = 0; j < n; j++) nm[j] = argv[i][j]; nm[n] = '\0'; }
                sh_var_set(nm, eq + 1, 0);
            }
        }
        return 0;
    }
    if (bi_strcmp(name, "ls") == 0) return sh_builtin_ls(argc, argv, out_fd, err_fd);
    if (bi_strcmp(name, "cat") == 0) return sh_builtin_cat(argc, argv, in_fd, out_fd, err_fd);
    if (bi_strcmp(name, "mkdir") == 0) return bi_mkdir(argc, argv, err_fd);
    if (bi_strcmp(name, "touch") == 0) return bi_touch(argc, argv, err_fd);
    if (bi_strcmp(name, "rm") == 0) return bi_rm(argc, argv, err_fd);
    if (bi_strcmp(name, "cp") == 0) return sh_builtin_cp(argc, argv, out_fd, err_fd);
    if (bi_strcmp(name, "mv") == 0) return sh_builtin_mv(argc, argv, out_fd, err_fd);
    if (bi_strcmp(name, "rename") == 0) return sh_builtin_rename(argc, argv, out_fd, err_fd);
    if (bi_strcmp(name, "wc") == 0) return bi_wc(argc, argv, in_fd, out_fd, err_fd);
    if (bi_strcmp(name, "grep") == 0) return bi_grep(argc, argv, in_fd, out_fd, err_fd);
    if (bi_strcmp(name, "sleep") == 0) return bi_sleep(argc, argv);
    if (bi_strcmp(name, "clear") == 0) { (void)delta_shell_cmd("clear"); return 0; }
    if (bi_strcmp(name, "date") == 0) { (void)delta_shell_cmd("date"); return 0; }
    return 127;
}
