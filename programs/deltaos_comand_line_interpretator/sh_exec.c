/* sh_exec.c — простые команды, конвейеры, перенаправления, внешние ELF. */
#include "myshell.h"

#define SH_PIPE_MAX 8

static int sh_str_is_word(const sh_tok_t *t, const char *w)
{
    return t && t->type == TK_WORD && !t->quoted && sh_strcmp(t->s, w) == 0;
}

static int sh_tok_is_op(const sh_tok_t *t, const char *op)
{
    return t && t->type == TK_OP && sh_strcmp(t->s, op) == 0;
}

static int is_compound_start(void)
{
    sh_tok_t *t;
    if (sh_pos >= sh_ntok) return 0;
    t = &sh_tok[sh_pos];
    if (sh_tok_is_op(t, "(")) return 1;
    if (t->type != TK_WORD) return 0;
    if (!t->quoted) {
        if (sh_strcmp(t->s, "{") == 0 ||
            sh_strcmp(t->s, "if") == 0 ||
            sh_strcmp(t->s, "for") == 0 ||
            sh_strcmp(t->s, "while") == 0 ||
            sh_strcmp(t->s, "until") == 0 ||
            sh_strcmp(t->s, "case") == 0 ||
            sh_strcmp(t->s, "function") == 0)
            return 1;
    }
    if (sh_pos + 2 < sh_ntok &&
        sh_tok_is_op(&sh_tok[sh_pos + 1], "(") &&
        sh_tok_is_op(&sh_tok[sh_pos + 2], ")"))
        return 1;
    return 0;
}

static void parse_simple(sh_simple_t *sm)
{
    sm->nwords = 0;
    sm->nredirs = 0;
    while (sh_pos < sh_ntok) {
        sh_tok_t *t = &sh_tok[sh_pos];
        if (t->type == TK_OP) {
            int op = 0;
            int fd = 1;
            if (sh_strcmp(t->s, "|") == 0 || sh_strcmp(t->s, "&&") == 0 ||
                sh_strcmp(t->s, "||") == 0 || sh_strcmp(t->s, ";") == 0 ||
                sh_strcmp(t->s, "&") == 0 || sh_strcmp(t->s, ";;") == 0 ||
                sh_strcmp(t->s, ")") == 0)
                break;
            if (sh_strcmp(t->s, "<") == 0 || sh_strcmp(t->s, "<<") == 0) {
                op = R_IN;
                fd = 0;
            } else if (sh_strcmp(t->s, ">") == 0) {
                op = R_OUT;
                fd = 1;
            } else if (sh_strcmp(t->s, ">>") == 0) {
                op = R_APPEND;
                fd = 1;
            } else if (sh_strcmp(t->s, "2>") == 0) {
                op = R_ERR_OUT;
                fd = 2;
            } else if (sh_strcmp(t->s, "2>>") == 0) {
                op = R_ERR_APPEND;
                fd = 2;
            } else if (sh_strcmp(t->s, "&>") == 0) {
                op = R_BOTH_OUT;
                fd = 1;
            } else if (sh_strcmp(t->s, "2>&1") == 0) {
                op = R_DUP;
                fd = 2;
            } else if (sh_strcmp(t->s, "1>&2") == 0) {
                op = R_DUP;
                fd = 1;
            } else {
                break;
            }
            sh_pos++;
            if (sh_pos >= sh_ntok || sh_tok[sh_pos].type != TK_WORD)
                break;
            if (sm->nredirs < SH_MAX_REDIRS) {
                sm->redirs[sm->nredirs].fd = fd;
                sm->redirs[sm->nredirs].op = op;
                if (op == R_DUP) {
                    if (sh_strcmp(t->s, "2>&1") == 0)
                        sm->redirs[sm->nredirs].target = "1";
                    else
                        sm->redirs[sm->nredirs].target = "2";
                } else {
                    sm->redirs[sm->nredirs].target = sh_tok[sh_pos].s;
                }
                sm->nredirs++;
            }
            sh_pos++;
            continue;
        }
        if (sm->nwords < SH_MAX_ARGS)
            sm->words[sm->nwords++] = t->s;
        sh_pos++;
    }
}

/* --- поиск ELF ---------------------------------------------------------- */

static int try_path(const char *cand, char *out, int cap)
{
    unsigned size = 0;
    int is_dir = 0;
    if (!cand || !cand[0]) return 0;
    if (!fs_stat(cand, &size, &is_dir) || is_dir) return 0;
    sh_copy_str(out, cand, cap);
    return 1;
}

int sh_find_elf(const char *name, char *out, int cap)
{
    char cand[200];
    unsigned n;
    const char *base;
    static const char *prefixes[] = { "/programs/", "/system/bin/", "" };
    int p;
    int has_slash = 0;
    int has_elf = 0;
    int i;

    if (!name || !name[0]) return 0;
    for (i = 0; name[i]; i++)
        if (name[i] == '/') has_slash = 1;
    n = (unsigned)strlen(name);
    if (n >= 4 && name[n - 4] == '.' && name[n - 3] == 'e' &&
        name[n - 2] == 'l' && name[n - 1] == 'f')
        has_elf = 1;

    if (has_slash) {
        if (try_path(name, out, cap)) return 1;
        if (!has_elf) {
            sh_copy_str(cand, name, sizeof(cand));
            sh_append_str(cand, ".elf", sizeof(cand));
            if (try_path(cand, out, cap)) return 1;
        }
        return 0;
    }

    if (try_path(name, out, cap)) return 1;
    if (!has_elf) {
        sh_copy_str(cand, name, sizeof(cand));
        sh_append_str(cand, ".elf", sizeof(cand));
        if (try_path(cand, out, cap)) return 1;
    }
    base = name;
    for (p = 0; p < 3; p++) {
        sh_copy_str(cand, prefixes[p], sizeof(cand));
        sh_append_str(cand, base, sizeof(cand));
        if (try_path(cand, out, cap)) return 1;
        if (!has_elf) {
            sh_copy_str(cand, prefixes[p], sizeof(cand));
            sh_append_str(cand, base, sizeof(cand));
            sh_append_str(cand, ".elf", sizeof(cand));
            if (try_path(cand, out, cap)) return 1;
        }
    }
    return 0;
}

/* --- перенаправления для встроенных команд (в родителе) ---------------- */

static void close_opened(int *opened, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (opened[i] >= 3) fs_close(opened[i]);
}

static int add_opened(int *opened, int *n, int fd)
{
    if (fd >= 3 && *n < SH_MAX_REDIRS * 2) {
        int i;
        for (i = 0; i < *n; i++)
            if (opened[i] == fd) return 0;
        opened[(*n)++] = fd;
    }
    return 0;
}

static int apply_parent_redirs(sh_simple_t *sm, char **rtargets,
                               int *in_fd, int *out_fd, int *err_fd,
                               int *opened, int *nopened)
{
    int i;
    for (i = 0; i < sm->nredirs; i++) {
        sh_redir_t *r = &sm->redirs[i];
        const char *target = rtargets[i] ? rtargets[i] : "";
        int fd;
        int flags;
        if (r->op == R_DUP) {
            if (sh_strcmp(r->target, "1") == 0)
                *err_fd = (*out_fd != -1) ? *out_fd : -1;
            else
                *out_fd = (*err_fd != -1) ? *err_fd : -1;
            continue;
        }
        if (r->op == R_IN) {
            fd = fs_open(target, SYS_O_RDONLY);
            if (fd < 0) {
                sh_err(*err_fd, "shell: cannot open for reading: ");
                sh_err(*err_fd, target);
                sh_err(*err_fd, "\n");
                return -1;
            }
            *in_fd = fd;
            add_opened(opened, nopened, fd);
            continue;
        }
        flags = SYS_O_WRONLY | SYS_O_CREAT;
        if (r->op == R_APPEND || r->op == R_ERR_APPEND)
            flags |= SYS_O_APPEND;
        else
            flags |= SYS_O_TRUNC;
        fd = fs_open(target, flags);
        if (fd < 0) {
            sh_err(*err_fd, "shell: cannot open for writing: ");
            sh_err(*err_fd, target);
            sh_err(*err_fd, "\n");
            return -1;
        }
        add_opened(opened, nopened, fd);
        if (r->op == R_OUT || r->op == R_APPEND)
            *out_fd = fd;
        else if (r->op == R_ERR_OUT || r->op == R_ERR_APPEND)
            *err_fd = fd;
        else if (r->op == R_BOTH_OUT) {
            *out_fd = fd;
            *err_fd = fd;
        }
    }
    return 0;
}

/* --- перенаправления в дочернем процессе перед exec ------------------- */

static int apply_child_redirs(sh_simple_t *sm, char **rtargets,
                              int have_out_pipe)
{
    int i;
    const char *out_path = 0;
    const char *err_path = 0;
    int out_is_file = 0;
    int err_is_file = 0;

    for (i = 0; i < sm->nredirs; i++) {
        sh_redir_t *r = &sm->redirs[i];
        const char *target = rtargets[i] ? rtargets[i] : "";
        int fd, flags, dst;
        if (r->op == R_DUP) {
            if (sh_strcmp(r->target, "1") == 0) {
                if (out_is_file) {
                    fd = fs_open(out_path, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND);
                    if (fd >= 0) { delta_dup2(fd, 2); fs_close(fd); }
                } else if (have_out_pipe) {
                    delta_dup2(1, 2);
                }
            } else {
                if (err_is_file) {
                    fd = fs_open(err_path, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND);
                    if (fd >= 0) { delta_dup2(fd, 1); fs_close(fd); }
                } else if (have_out_pipe) {
                    delta_dup2(2, 1);
                }
            }
            continue;
        }
        if (r->op == R_IN) {
            fd = fs_open(target, SYS_O_RDONLY);
            if (fd < 0) return -1;
            delta_dup2(fd, 0);
            fs_close(fd);
            continue;
        }
        flags = SYS_O_WRONLY | SYS_O_CREAT;
        if (r->op == R_APPEND || r->op == R_ERR_APPEND)
            flags |= SYS_O_APPEND;
        else
            flags |= SYS_O_TRUNC;
        dst = (r->op == R_ERR_OUT || r->op == R_ERR_APPEND) ? 2 : 1;
        fd = fs_open(target, flags);
        if (fd < 0) return -1;
        delta_dup2(fd, dst);
        fs_close(fd);
        if (dst == 1) {
            out_is_file = 1;
            out_path = target;
        } else {
            err_is_file = 1;
            err_path = target;
        }
        if (r->op == R_BOTH_OUT) {
            fd = fs_open(target, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND);
            if (fd >= 0) { delta_dup2(fd, 2); fs_close(fd); err_is_file = 1; err_path = target; }
        }
    }
    return 0;
}

static void build_arg_string(int argc, char **argv, int start, char *out, int cap)
{
    int i;
    out[0] = '\0';
    for (i = start; i < argc; i++) {
        if (i > start) sh_append_str(out, " ", cap);
        sh_append_str(out, argv[i], cap);
    }
}

static int shell_arg_needs_quote(const char *s)
{
    int i;
    for (i = 0; s && s[i]; i++)
        if (s[i] == ' ' || s[i] == '\t') return 1;
    return 0;
}

static void append_shell_quoted_arg(char *out, int cap, const char *arg)
{
    int i, has_dq = 0, has_sq = 0;
    if (!shell_arg_needs_quote(arg)) {
        sh_append_str(out, arg, cap);
        return;
    }
    for (i = 0; arg[i]; i++) {
        if (arg[i] == '"') has_dq = 1;
        if (arg[i] == '\'') has_sq = 1;
    }
    if (!has_dq) {
        sh_append_str(out, "\"", cap);
        sh_append_str(out, arg, cap);
        sh_append_str(out, "\"", cap);
    } else if (!has_sq) {
        sh_append_str(out, "'", cap);
        sh_append_str(out, arg, cap);
        sh_append_str(out, "'", cap);
    } else {
        sh_append_str(out, arg, cap);
    }
}

/* kernel-shell разбирает два аргумента через shell_two_args(), поэтому
 * для cp/mv/rename пути с пробелами нужно передать в кавычках. Одиночные
 * команды (ls/cat/rm) получают весь остаток строки как один путь. */
static void build_shell_line(int argc, char **argv, char *out, int cap)
{
    int i, quote = 0;
    if (!argc || !argv || !argv[0]) { out[0] = '\0'; return; }
    if (sh_strcmp(argv[0], "cp") == 0 || sh_strcmp(argv[0], "mv") == 0 ||
        sh_strcmp(argv[0], "rename") == 0)
        quote = 1;
    out[0] = '\0';
    sh_append_str(out, argv[0], cap);
    for (i = 1; i < argc; i++) {
        sh_append_str(out, " ", cap);
        if (quote) append_shell_quoted_arg(out, cap, argv[i]);
        else sh_append_str(out, argv[i], cap);
    }
}

static int wait_child(int pid)
{
    int st = 0;
    if (pid <= 0) return 1;
    delta_wait(pid, &st);
    return st;
}

/* Запуск внешнего ELF в текущем (дочернем) процессе. */
static void exec_external_here(const char *path, const char *args,
                               sh_simple_t *sm, char **rtargets,
                               int have_out_pipe)
{
    char msg[256];
    if (apply_child_redirs(sm, rtargets, have_out_pipe) != 0) {
        sh_err(sh_default_err, "shell: redirection failed\n");
        delta_posix_exit(1);
    }
    delta_set_prog_args(args);
    delta_exec(path);
    sh_copy_str(msg, "shell: cannot execute: ", sizeof(msg));
    sh_append_str(msg, path, sizeof(msg));
    sh_append_str(msg, "\n", sizeof(msg));
    sh_err(sh_default_err, msg);
    delta_posix_exit(127);
}

/* --- функция ------------------------------------------------------------ */

static int run_function_call(int idx, int argc, char **argv, int in_fd,
                             int out_fd, int err_fd)
{
    char *save_args;
    int save_argc = sh_posargc;
    int save_in = sh_default_in, save_out = sh_default_out, save_err = sh_default_err;
    int i, st = 0;

    save_args = (char *)delta_alloc((unsigned)(sh_posargc * SH_VAL_LEN));
    if (save_args) {
        for (i = 0; i < sh_posargc; i++)
            sh_copy_str(save_args + i * SH_VAL_LEN, sh_posargs[i], SH_VAL_LEN);
    }
    sh_posargc = argc;
    for (i = 0; i < argc && i < SH_MAX_POS; i++)
        sh_copy_str(sh_posargs[i], argv[i], SH_VAL_LEN);
    sh_default_in = in_fd;
    sh_default_out = out_fd;
    sh_default_err = err_fd;
    sh_return_flag = 0;
    st = sh_parse_and_exec(sh_funcs[idx].body);
    sh_return_flag = 0;
    sh_default_in = save_in;
    sh_default_out = save_out;
    sh_default_err = save_err;
    sh_posargc = save_argc;
    if (save_args) {
        for (i = 0; i < save_argc; i++)
            sh_copy_str(sh_posargs[i], save_args + i * SH_VAL_LEN, SH_VAL_LEN);
        delta_free(save_args);
    }
    return st;
}

/* --- простая команда ---------------------------------------------------- */

int sh_exec_simple(sh_simple_t *sm, int exec, int in_fd, int out_fd,
                   int err_fd, int in_child)
{
    char *abuf;
    char *rbuf;
    char *argv[SH_MAX_ARGS];
    int argc = 0;
    char *rtargets[SH_MAX_REDIRS];
    int used = 0, rused = 0;
    int wi = 0, i;
    int bin, bout, berr;
    int opened[SH_MAX_REDIRS * 2];
    int nopened = 0;
    int status = 0;

    if (!exec) return 0;
    abuf = (char *)delta_alloc(SH_ARG_BUF);
    rbuf = (char *)delta_alloc(1024);
    if (!abuf || !rbuf) {
        if (abuf) delta_free(abuf);
        if (rbuf) delta_free(rbuf);
        return 1;
    }
    for (i = 0; i < SH_MAX_REDIRS; i++) rtargets[i] = 0;

    /* раскрыть цели перенаправлений */
    for (i = 0; i < sm->nredirs; i++) {
        if (sm->redirs[i].op == R_DUP) {
            rtargets[i] = sm->redirs[i].target;
        } else {
            char rb[512];
            int rl = sh_expand_to_string(sm->redirs[i].target, rb, sizeof(rb));
            if (rused + rl + 1 < 1024) {
                char *dst = rbuf + rused;
                sh_copy_str(dst, rb, 1024 - rused);
                rtargets[i] = dst;
                rused += rl + 1;
            } else {
                rtargets[i] = "";
            }
        }
    }

    /* ведущие присваивания NAME=VALUE */
    while (wi < sm->nwords) {
        const char *raw = sm->words[wi];
        int eq = -1;
        int j;
        char name[SH_NAME_LEN];
        int nl = 0;
        for (j = 0; raw[j]; j++) {
            if (raw[j] == '=') { eq = j; break; }
            if (!(j == 0 ? sh_is_name_start(raw[j]) : sh_is_name_char(raw[j])))
                break;
        }
        if (eq <= 0 || eq >= (int)sizeof(name)) break;
        for (j = 0; j < eq; j++) name[j] = raw[j];
        name[eq] = '\0';
        if (!sh_var_valid_name(name)) break;
        (void)nl;
        {
            char val[SH_VAL_LEN];
            sh_expand_to_string(raw + eq + 1, val, sizeof(val));
            sh_var_set(name, val, 0);
        }
        wi++;
    }

    if (wi >= sm->nwords) {
        /* только присваивания и/или перенаправления */
        bin = in_fd == -1 ? sh_default_in : in_fd;
        bout = out_fd == -1 ? sh_default_out : out_fd;
        berr = err_fd == -1 ? sh_default_err : err_fd;
        if (sm->nredirs > 0) {
            if (apply_parent_redirs(sm, rtargets, &bin, &bout, &berr,
                                    opened, &nopened) != 0)
                status = 1;
            close_opened(opened, nopened);
        }
        delta_free(abuf);
        delta_free(rbuf);
        return status;
    }

    for (i = wi; i < sm->nwords; i++)
        sh_expand_to_argv(sm->words[i], argv, &argc, SH_MAX_ARGS,
                          abuf, &used, SH_ARG_BUF);
    if (argc == 0) {
        delta_free(abuf);
        delta_free(rbuf);
        return 0;
    }

    /* алиасы */
    if (sh_alias_depth < 8) {
        const char *av = sh_alias_get(argv[0]);
        if (av && av[0]) {
            char line[SH_LINE_MAX];
            sh_copy_str(line, av, sizeof(line));
            for (i = 1; i < argc; i++) {
                sh_append_str(line, " ", sizeof(line));
                sh_append_str(line, argv[i], sizeof(line));
            }
            sh_alias_depth++;
            status = sh_parse_and_exec(line);
            sh_alias_depth--;
            delta_free(abuf);
            delta_free(rbuf);
            return status;
        }
    }

    /* общие базовые fds */
    bin = in_fd == -1 ? sh_default_in : in_fd;
    bout = out_fd == -1 ? sh_default_out : out_fd;
    berr = err_fd == -1 ? sh_default_err : err_fd;

    /* функции */
    {
        int fi = sh_func_find(argv[0]);
        if (fi >= 0) {
            if (apply_parent_redirs(sm, rtargets, &bin, &bout, &berr,
                                    opened, &nopened) != 0) {
                close_opened(opened, nopened);
                delta_free(abuf);
                delta_free(rbuf);
                return 1;
            }
            status = run_function_call(fi, argc - 1, argv + 1, bin, bout, berr);
            close_opened(opened, nopened);
            delta_free(abuf);
            delta_free(rbuf);
            return status;
        }
    }

    /* специальные команды ядра (ls/cp/mv/сканирование) — делегируем
     * старому backend, если нет конвейера и перенаправлений. */
    if (!in_child && sm->nredirs == 0 && in_fd == -1 && out_fd == -1 &&
        err_fd == -1 && sh_default_in == -1 && sh_default_out == -1 &&
        sh_default_err == -1 && sh_is_backend_builtin(argv[0])) {
        char line[512];
        build_shell_line(argc, argv, line, sizeof(line));
        status = delta_shell_cmd(line);
        delta_free(abuf);
        delta_free(rbuf);
        return status < 0 ? 1 : status;
    }

    /* встроенные команды */
    if (sh_is_builtin(argv[0])) {
        if (apply_parent_redirs(sm, rtargets, &bin, &bout, &berr,
                                opened, &nopened) != 0) {
            close_opened(opened, nopened);
            delta_free(abuf);
            delta_free(rbuf);
            return 1;
        }
        status = sh_builtin_run(argv[0], argc, argv, bin, bout, berr);
        close_opened(opened, nopened);
        delta_free(abuf);
        delta_free(rbuf);
        return status;
    }

    /* внешний ELF */
    {
        char path[200];
        char args[160];
        if (sh_find_elf(argv[0], path, sizeof(path))) {
            build_arg_string(argc, argv, 1, args, sizeof(args));
            if (in_child) {
                int have_pipe = (sh_default_out == 1);
                exec_external_here(path, args, sm, rtargets, have_pipe);
            } else {
                int pid = delta_fork();
                if (pid == 0) {
                    exec_external_here(path, args, sm, rtargets, 0);
                }
                status = wait_child(pid);
            }
            delta_free(abuf);
            delta_free(rbuf);
            return status;
        }
    }

    /* неизвестная команда: backend (даёт "Unknown command"), если
     * контекст это позволяет; иначе сообщение оболочки. */
    if (!in_child && sm->nredirs == 0 && in_fd == -1 && out_fd == -1 &&
        err_fd == -1 && sh_default_in == -1 && sh_default_out == -1 &&
        sh_default_err == -1) {
        char line[512];
        build_arg_string(argc, argv, 0, line, sizeof(line));
        status = delta_shell_cmd(line);
        delta_free(abuf);
        delta_free(rbuf);
        return status < 0 ? 1 : status;
    }
    {
        char msg[256];
        sh_copy_str(msg, argv[0], sizeof(msg));
        sh_append_str(msg, ": command not found\n", sizeof(msg));
        sh_err(berr, msg);
        status = 127;
    }
    delta_free(abuf);
    delta_free(rbuf);
    return status;
}

/* --- конвейер ----------------------------------------------------------- */

static int exec_pipeline_fork(sh_simple_t *stages, int ns)
{
    int pipes[SH_PIPE_MAX][2];
    int pids[SH_PIPE_MAX];
    int i, j;
    int last = 0;

    for (i = 0; i < SH_PIPE_MAX; i++) {
        pipes[i][0] = -1;
        pipes[i][1] = -1;
        pids[i] = 0;
    }
    for (i = 0; i < ns - 1; i++) {
        if (delta_pipe(pipes[i]) != 0) {
            for (j = 0; j < i; j++) { fs_close(pipes[j][0]); fs_close(pipes[j][1]); }
            return 1;
        }
    }
    for (i = 0; i < ns; i++) {
        int pid = delta_fork();
        if (pid == 0) {
            /* ребёнок: подключаем stdin/stdout к трубам */
            if (i > 0) delta_dup2(pipes[i - 1][0], 0);
            if (i < ns - 1) delta_dup2(pipes[i][1], 1);
            for (j = 0; j < ns - 1; j++) {
                if (pipes[j][0] >= 3) fs_close(pipes[j][0]);
                if (pipes[j][1] >= 3) fs_close(pipes[j][1]);
            }
            sh_default_in = 0;
            sh_default_out = 1;
            sh_default_err = 2;
            {
                int st = sh_exec_simple(&stages[i], 1, -1, -1, -1, 1);
                delta_posix_exit(st);
            }
        }
        pids[i] = pid;
    }
    for (j = 0; j < ns - 1; j++) {
        if (pipes[j][0] >= 3) fs_close(pipes[j][0]);
        if (pipes[j][1] >= 3) fs_close(pipes[j][1]);
    }
    for (i = 0; i < ns; i++) {
        int st = wait_child(pids[i]);
        if (i == ns - 1) last = st;
    }
    return last;
}

int sh_exec_pipeline(int exec, int stop_mask)
{
    int negate = 0;
    int status = 0;

    while (sh_pos < sh_ntok && sh_str_is_word(&sh_tok[sh_pos], "!")) {
        negate = !negate;
        sh_pos++;
    }
    if (sh_pos < sh_ntok && is_compound_start())
        status = sh_exec_command(exec, stop_mask);
    else {
        sh_simple_t stages[SH_PIPE_MAX];
        int ns = 0;
        for (;;) {
            if (ns >= SH_PIPE_MAX) break;
            parse_simple(&stages[ns]);
            ns++;
            if (sh_pos < sh_ntok && sh_tok_is_op(&sh_tok[sh_pos], "|")) {
                sh_pos++;
                continue;
            }
            break;
        }
        if (ns == 1) {
            status = sh_exec_simple(&stages[0], exec, -1, -1, -1, 0);
        } else if (!exec) {
            status = 0;
        } else {
            status = exec_pipeline_fork(stages, ns);
        }
    }
    if (negate && exec) status = status ? 0 : 1;
    return status;
}
