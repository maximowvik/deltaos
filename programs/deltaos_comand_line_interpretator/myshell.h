/* myshell.h — общие объявления bash-совместимого deltaos_comand_line_interpretator.elf (DeltaOS).
 *
 * deltaos_comand_line_interpretator.elf получает готовые строки от DeltaTerminal по DeltaIPC и выполняет их
 * полноценным UNIX-интерпретатором: кавычки, переменные, подстановки,
 * перенаправления, конвейеры, управляющие конструкции и функции.
 * Реализация разделена по файлам:
 *   shell.c        — точка входа и DeltaIPC-цикл
 *   sh_vars.c      — строки, переменные, функции, алиасы, вывод
 *   sh_expand.c    — раскрытие слов, $(), $(( )), арифметика
 *   sh_parse.c     — лексика, разбор, исполнение, конвейеры/редиректы
 *   sh_builtins.c  — встроенные команды
 */
#ifndef DELTA_MYSHELL_H
#define DELTA_MYSHELL_H

#include "libdelta.h"
#include "dtty_proto.h"

#define SH_MAX_ARGS    48
#define SH_MAX_REDIRS  12
#define SH_MAX_VARS    80
#define SH_MAX_FUNCS   24
#define SH_MAX_ALIASES 24
#define SH_MAX_POS     16
#define SH_NAME_LEN    40
#define SH_VAL_LEN     256
#define SH_BODY_LEN    1024
#define SH_LINE_MAX    1024
#define SH_ARG_BUF     8192
#define SH_PROTECT     0x1f

enum { TK_WORD = 0, TK_OP = 1, TK_EOF = 2 };

typedef struct {
    char *s;
    int type;
    int quoted;
} sh_tok_t;

enum {
    R_IN = 1,       /* < file */
    R_OUT,          /* > file */
    R_APPEND,       /* >> file */
    R_ERR_OUT,      /* 2> file */
    R_ERR_APPEND,   /* 2>> file */
    R_BOTH_OUT,     /* &> file */
    R_DUP           /* 2>&1 / 1>&2 */
};

typedef struct {
    int fd;       /* 0, 1 или 2 */
    int op;
    char *target; /* путь или номер fd */
} sh_redir_t;

typedef struct {
    char *words[SH_MAX_ARGS];
    int nwords;
    sh_redir_t redirs[SH_MAX_REDIRS];
    int nredirs;
} sh_simple_t;

typedef struct {
    char name[SH_NAME_LEN];
    char val[SH_VAL_LEN];
    int set;
    int exported;
} sh_var_t;

typedef struct {
    char name[SH_NAME_LEN];
    char body[SH_BODY_LEN];
} sh_func_t;

typedef struct {
    char name[SH_NAME_LEN];
    char val[SH_VAL_LEN];
} sh_alias_t;

/* Состояние разбора (сохраняется/восстанавливается при вложенных вызовах). */
extern sh_tok_t *sh_tok;
extern int sh_ntok;
extern int sh_pos;
extern char *sh_copy;

/* Текущий статус и управляющие флаги (break/continue/return). */
extern int sh_status;
extern int sh_break_flag;
extern int sh_continue_flag;
extern int sh_return_flag;

/* fds по умолчанию: -1 = консоль DeltaOS (VGA+COM1). */
extern int sh_default_in;
extern int sh_default_out;
extern int sh_default_err;

extern int sh_alias_depth;

/* Таблицы оболочки. */
extern sh_var_t sh_vars[SH_MAX_VARS];
extern sh_func_t sh_funcs[SH_MAX_FUNCS];
extern sh_alias_t sh_aliases[SH_MAX_ALIASES];

/* Позиционные параметры ($0, $1.., $@, $#). */
extern char sh_arg0[128];
extern char sh_posargs[SH_MAX_POS][SH_VAL_LEN];
extern int sh_posargc;

/* --- sh_vars.c --------------------------------------------------------- */
int sh_strcmp(const char *a, const char *b);
int sh_strncmp(const char *a, const char *b, int n);
char *sh_strstr(const char *h, const char *n);
void sh_copy_str(char *dst, const char *src, int cap);
void sh_append_str(char *dst, const char *src, int cap);
int sh_is_space(char c);
int sh_is_digit(char c);
int sh_is_name_start(char c);
int sh_is_name_char(char c);
int sh_parse_int(const char *s, int *out);
void sh_itoa(int v, char *buf, int cap);
void sh_utoa(unsigned v, char *buf, int cap, int base, int upper);
void sh_init_state(void);
const char *sh_var_get(const char *name);
int sh_var_set(const char *name, const char *val, int exported);
int sh_var_unset(const char *name);
int sh_var_valid_name(const char *name);
int sh_func_find(const char *name);
int sh_func_define(const char *name, const char *body);
const char *sh_alias_get(const char *name);
int sh_alias_set(const char *name, const char *val);
int sh_alias_unset(const char *name);
void sh_emit(int fd, const char *s, int len);
void sh_out(int fd, const char *s);
void sh_err(int fd, const char *s);
int sh_glob_match(const char *pat, const char *str);

/* --- sh_expand.c ------------------------------------------------------- */
int sh_expand_raw(const char *raw, char *out, int cap, int *outlen,
                  int *had_quotes);
int sh_expand_to_string(const char *raw, char *out, int cap);
int sh_expand_to_argv(const char *raw, char **argv, int *argc, int max_args,
                      char *store, int *used, int cap);
int sh_arith_eval(const char *expr, int *ok);

/* --- sh_parse.c -------------------------------------------------------- */
int sh_run_line(const char *line);
int sh_parse_and_exec(const char *line);
int sh_exec_list(int exec, int stop_mask);
int sh_exec_pipeline(int exec, int stop_mask);
int sh_exec_andor(int exec, int stop_mask);
int sh_exec_command(int exec, int stop_mask);

/* --- sh_exec.c --------------------------------------------------------- */
int sh_exec_simple(sh_simple_t *sm, int exec, int in_fd, int out_fd,
                   int err_fd, int in_child);
int sh_find_elf(const char *name, char *out, int cap);

/* --- sh_builtins.c ----------------------------------------------------- */
int sh_is_builtin(const char *name);
int sh_builtin_run(const char *name, int argc, char **argv, int in_fd,
                   int out_fd, int err_fd);
int sh_is_backend_builtin(const char *name);
int sh_builtin_ls(int argc, char **argv, int out_fd, int err_fd);
int sh_builtin_cat(int argc, char **argv, int in_fd, int out_fd, int err_fd);
int sh_builtin_cp(int argc, char **argv, int out_fd, int err_fd);
int sh_builtin_mv(int argc, char **argv, int out_fd, int err_fd);
int sh_builtin_rm(int argc, char **argv, int out_fd, int err_fd);
int sh_builtin_mkdir(int argc, char **argv, int out_fd, int err_fd);
int sh_builtin_touch(int argc, char **argv, int out_fd, int err_fd);
int sh_source_file(const char *path);

#endif /* DELTA_MYSHELL_H */
