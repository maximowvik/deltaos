/* sh_parse.c — лексика, разбор и исполнение составных команд
 * (if/for/while/case, группы, подоболочки, определения функций).
 * Конвейеры и простые команды вынесены в sh_exec.c. */
#include "myshell.h"

sh_tok_t *sh_tok;
int sh_ntok;
int sh_pos;
char *sh_copy;

#define STOP_THEN   0x001
#define STOP_ELIF   0x002
#define STOP_ELSE   0x004
#define STOP_FI     0x008
#define STOP_DO     0x010
#define STOP_DONE   0x020
#define STOP_ESAC   0x040
#define STOP_DSEMI  0x080
#define STOP_RPAREN 0x100
#define STOP_RBRACE 0x200

static int sh_op_char(char c)
{
    return c == '|' || c == '&' || c == ';' || c == '<' ||
           c == '>' || c == '(' || c == ')';
}

static int sh_match_op(const char *p, int *len)
{
    if (p[0] == '2' && p[1] == '>' && p[2] == '&' && p[3] == '1') { *len = 4; return 1; }
    if (p[0] == '1' && p[1] == '>' && p[2] == '&' && p[3] == '2') { *len = 4; return 1; }
    if (p[0] == '2' && p[1] == '>' && p[2] == '>') { *len = 3; return 1; }
    if (p[0] == '2' && p[1] == '>') { *len = 2; return 1; }
    if (p[0] == '&' && p[1] == '>') { *len = 2; return 1; }
    if (p[0] == '&' && p[1] == '&') { *len = 2; return 1; }
    if (p[0] == '|' && p[1] == '|') { *len = 2; return 1; }
    if (p[0] == '>' && p[1] == '>') { *len = 2; return 1; }
    if (p[0] == '<' && p[1] == '<') { *len = 2; return 1; }
    if (p[0] == ';' && p[1] == ';') { *len = 2; return 1; }
    if (sh_op_char(p[0])) { *len = 1; return 1; }
    return 0;
}

static int lex_line(const char *line, sh_tok_t **out_tok, int *out_n,
                    char **out_copy)
{
    int len = (int)strlen(line);
    char *buf = (char *)delta_alloc((unsigned)(len + 1));
    char *pool;
    int pool_used = 0;
    sh_tok_t *tok;
    int ntok = 0;
    int i = 0;

    if (!buf) return -1;
    {
        int k;
        for (k = 0; k < len; k++) buf[k] = line[k];
        buf[len] = '\0';
    }
    pool = (char *)delta_alloc((unsigned)(len * 2 + 16));
    tok = (sh_tok_t *)delta_alloc((unsigned)((len + 3) * sizeof(sh_tok_t)));
    if (!pool || !tok) {
        delta_free(buf);
        if (pool) delta_free(pool);
        if (tok) delta_free(tok);
        return -1;
    }
    while (i < len) {
        int start, tlen;
        int quoted = 0;
        int dq = 0, sq = 0, bt = 0, par = 0, brace = 0;
        while (i < len && (buf[i] == ' ' || buf[i] == '\t' ||
                           buf[i] == '\n' || buf[i] == '\r'))
            i++;
        if (i >= len) break;
        if (buf[i] == '#') break;
        if (sh_match_op(buf + i, &tlen)) {
            int k;
            char *dst = pool + pool_used;
            for (k = 0; k < tlen; k++) dst[k] = buf[i + k];
            dst[tlen] = '\0';
            pool_used += tlen + 1;
            tok[ntok].s = dst;
            tok[ntok].type = TK_OP;
            tok[ntok].quoted = 0;
            ntok++;
            i += tlen;
            continue;
        }
        start = i;
        while (i < len) {
            char c = buf[i];
            if (sq) {
                if (c == '\'') { sq = 0; quoted = 1; }
                i++;
                continue;
            }
            if (dq) {
                if (c == '\\' && i + 1 < len) { i += 2; continue; }
                if (c == '"') { dq = 0; quoted = 1; }
                i++;
                continue;
            }
            if (bt) {
                if (c == '\\' && i + 1 < len) { i += 2; continue; }
                if (c == '`') { bt = 0; quoted = 1; }
                i++;
                continue;
            }
            if (par > 0) {
                if (c == '\'') { sq = 1; quoted = 1; i++; continue; }
                if (c == '"') { dq = 1; quoted = 1; i++; continue; }
                if (c == '(') par++;
                else if (c == ')') par--;
                i++;
                continue;
            }
            if (brace) {
                if (c == '}') brace = 0;
                i++;
                continue;
            }
            if (c == '\'') { sq = 1; quoted = 1; i++; continue; }
            if (c == '"') { dq = 1; quoted = 1; i++; continue; }
            if (c == '`') { bt = 1; quoted = 1; i++; continue; }
            if (c == '\\') { quoted = 1; i += (i + 1 < len) ? 2 : 1; continue; }
            if (c == '$' && i + 1 < len && buf[i + 1] == '(') {
                quoted = 1; par = 1; i += 2; continue;
            }
            if (c == '$' && i + 1 < len && buf[i + 1] == '{') {
                quoted = 1; brace = 1; i += 2; continue;
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') break;
            if (sh_op_char(c)) break;
            i++;
        }
        if (i == start) { i++; continue; }
        {
            int k, n = i - start;
            char *dst = pool + pool_used;
            for (k = 0; k < n; k++) dst[k] = buf[start + k];
            dst[n] = '\0';
            pool_used += n + 1;
            tok[ntok].s = dst;
            tok[ntok].type = TK_WORD;
            tok[ntok].quoted = quoted;
            ntok++;
        }
    }
    delta_free(buf);
    *out_tok = tok;
    *out_n = ntok;
    *out_copy = pool;
    return 0;
}

static int t_is_op(sh_tok_t *t, const char *op)
{
    return t && t->type == TK_OP && sh_strcmp(t->s, op) == 0;
}

static int t_is_word(sh_tok_t *t, const char *w)
{
    return t && t->type == TK_WORD && !t->quoted && sh_strcmp(t->s, w) == 0;
}

static int t_at(int pos, const char *s)
{
    if (pos < 0 || pos >= sh_ntok) return 0;
    if (sh_tok[pos].type == TK_OP) return sh_strcmp(sh_tok[pos].s, s) == 0;
    return !sh_tok[pos].quoted && sh_strcmp(sh_tok[pos].s, s) == 0;
}

static int t_word_at(int pos, const char *s)
{
    return pos >= 0 && pos < sh_ntok &&
           sh_tok[pos].type == TK_WORD && !sh_tok[pos].quoted &&
           sh_strcmp(sh_tok[pos].s, s) == 0;
}

static int is_stop_token(sh_tok_t *t, int mask)
{
    if (!t) return 0;
    if (t->type == TK_OP) {
        if (sh_strcmp(t->s, ")") == 0 && (mask & STOP_RPAREN)) return 1;
        if (sh_strcmp(t->s, ";;") == 0 && (mask & STOP_DSEMI)) return 1;
        return 0;
    }
    if (t->quoted) return 0;
    if (sh_strcmp(t->s, "then") == 0 && (mask & STOP_THEN)) return 1;
    if (sh_strcmp(t->s, "elif") == 0 && (mask & STOP_ELIF)) return 1;
    if (sh_strcmp(t->s, "else") == 0 && (mask & STOP_ELSE)) return 1;
    if (sh_strcmp(t->s, "fi") == 0 && (mask & STOP_FI)) return 1;
    if (sh_strcmp(t->s, "do") == 0 && (mask & STOP_DO)) return 1;
    if (sh_strcmp(t->s, "done") == 0 && (mask & STOP_DONE)) return 1;
    if (sh_strcmp(t->s, "esac") == 0 && (mask & STOP_ESAC)) return 1;
    if (sh_strcmp(t->s, "}") == 0 && (mask & STOP_RBRACE)) return 1;
    return 0;
}

static void consume_word(const char *w)
{
    if (sh_pos < sh_ntok && t_word_at(sh_pos, w)) sh_pos++;
}

int sh_exec_list(int exec, int stop_mask)
{
    int status = sh_status;
    while (sh_pos < sh_ntok) {
        sh_tok_t *t = &sh_tok[sh_pos];
        if (sh_break_flag || sh_continue_flag || sh_return_flag) break;
        if (t_is_op(t, ";") || t_is_op(t, "&")) { sh_pos++; continue; }
        if (t_is_op(t, ";;")) { if (stop_mask & STOP_DSEMI) break; sh_pos++; continue; }
        if (is_stop_token(t, stop_mask)) break;
        if (t_is_op(t, ")") && !(stop_mask & STOP_RPAREN)) { sh_pos++; continue; }
        if (t_is_word(t, "}") && !(stop_mask & STOP_RBRACE)) { sh_pos++; continue; }
        status = sh_exec_andor(exec, stop_mask);
        sh_status = status;
        if (sh_pos < sh_ntok) {
            sh_tok_t *n = &sh_tok[sh_pos];
            if (t_is_op(n, ";") || t_is_op(n, "&")) sh_pos++;
            else if (t_is_op(n, ";;")) { if (!(stop_mask & STOP_DSEMI)) sh_pos++; }
            else if (is_stop_token(n, stop_mask)) break;
            else if (t_is_op(n, ")") && (stop_mask & STOP_RPAREN)) break;
            else {
                /* непредвиденный токен: пропустить, чтобы не зациклиться */
                if (t_is_op(n, ")") || t_is_word(n, "}") ||
                    n->type == TK_WORD) sh_pos++;
                else break;
            }
        }
    }
    return status;
}

static int parse_function_def(int start)
{
    char name[SH_NAME_LEN];
    char body[SH_BODY_LEN];
    int p = start;
    int n = 0, b = 0;
    int depth = 0;

    if (t_word_at(p, "function")) p++;
    if (p >= sh_ntok || sh_tok[p].type != TK_WORD) return -1;
    sh_copy_str(name, sh_tok[p].s, sizeof(name));
    p++;
    if (t_is_op(&sh_tok[p < sh_ntok ? p : sh_ntok - 1], "(")) {
        if (p < sh_ntok && t_is_op(&sh_tok[p], "(")) p++;
        if (p < sh_ntok && t_is_op(&sh_tok[p], ")")) p++;
    }
    if (p < sh_ntok && t_is_op(&sh_tok[p], ";")) p++;
    if (p >= sh_ntok || !t_word_at(p, "{")) return -1;
    p++;
    /* собираем тело до парной '}' */
    for (; p < sh_ntok; p++) {
        if (t_word_at(p, "{")) depth++;
        else if (t_word_at(p, "}")) {
            if (depth == 0) { p++; break; }
            depth--;
        }
        {
            int sl = (int)strlen(sh_tok[p].s);
            if (b + sl + 2 < (int)sizeof(body)) {
                int k;
                for (k = 0; k < sl; k++) body[b++] = sh_tok[p].s[k];
                body[b++] = ' ';
            }
        }
        if (sh_tok[p].type == TK_OP && (t_is_op(&sh_tok[p], ";") ||
                                        sh_strcmp(sh_tok[p].s, ";;") == 0))
            ; /* точки с запятой уже добавлены как текст */
    }
    body[b > 0 ? b - 1 : 0] = '\0';
    sh_pos = p;
    sh_func_define(name, body);
    sh_pos = p;
    (void)n;
    return 0;
}

static int exec_if(int exec, int stop_mask)
{
    int status = 0;
    int done = 0;
    (void)stop_mask;
    sh_pos++; /* if */
    for (;;) {
        int c;
        int run;
        int s;
        /* условие до then */
        c = sh_exec_list(exec && !done, STOP_THEN);
        consume_word("then");
        run = exec && !done && (c == 0);
        s = sh_exec_list(run, STOP_ELIF | STOP_ELSE | STOP_FI);
        if (run) { status = s; done = 1; }
        if (sh_pos < sh_ntok && t_word_at(sh_pos, "elif")) {
            sh_pos++;
            continue;
        }
        if (sh_pos < sh_ntok && t_word_at(sh_pos, "else")) {
            int r2;
            sh_pos++;
            r2 = exec && !done;
            s = sh_exec_list(r2, STOP_FI);
            if (r2) { status = s; done = 1; }
        }
        break;
    }
    consume_word("fi");
    return status;
}

static int exec_for(int exec, int stop_mask)
{
    char var[SH_NAME_LEN];
    char *raw_words[24];
    int nraw = 0;
    char *vals[32];
    int nvals = 0;
    char *valbuf;
    int valused = 0;
    int body_start;
    int status = 0;
    int i;
    (void)stop_mask;

    sh_pos++; /* for */
    if (sh_pos < sh_ntok && sh_tok[sh_pos].type == TK_WORD) {
        sh_copy_str(var, sh_tok[sh_pos].s, sizeof(var));
        sh_pos++;
    } else {
        sh_copy_str(var, "x", sizeof(var));
    }
    if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ";")) sh_pos++;
    if (sh_pos < sh_ntok && t_word_at(sh_pos, "in")) {
        sh_pos++;
        while (sh_pos < sh_ntok) {
            sh_tok_t *t = &sh_tok[sh_pos];
            if (t_is_op(t, ";")) { sh_pos++; break; }
            if (t_word_at(sh_pos, "do")) break;
            if (t->type == TK_WORD && nraw < 24)
                raw_words[nraw++] = t->s;
            sh_pos++;
        }
    } else {
        /* for x; do — неявный список позиционных параметров */
        while (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ";")) sh_pos++;
        for (i = 0; i < sh_posargc && nraw < 24; i++)
            raw_words[nraw++] = sh_posargs[i];
    }
    if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ";")) sh_pos++;
    consume_word("do");
    body_start = sh_pos;

    valbuf = (char *)delta_alloc(1024);
    if (valbuf) {
        for (i = 0; i < nraw && nvals < 31; i++) {
            char *one[16];
            int ac = 0;
            int j;
            int before = valused;
            char *store = valbuf + valused;
            int cap = 1024 - valused;
            if (cap <= 0) break;
            sh_expand_to_argv(raw_words[i], one, &ac, 16, store, &valused, cap);
            for (j = 0; j < ac && nvals < 31; j++)
                vals[nvals++] = one[j];
            (void)before;
        }
    }

    if (exec && nvals > 0) {
        int first_done = -1;
        for (i = 0; i < nvals; i++) {
            sh_var_set(var, vals[i], 0);
            sh_pos = body_start;
            status = sh_exec_list(1, STOP_DONE);
            if (first_done < 0) first_done = sh_pos;
            if (sh_pos < sh_ntok && !t_word_at(sh_pos, "done"))
                sh_exec_list(0, STOP_DONE);
            if (first_done < 0) first_done = sh_pos;
            if (sh_break_flag) { sh_break_flag = 0; break; }
            if (sh_continue_flag) { sh_continue_flag = 0; continue; }
        }
        if (first_done >= 0) sh_pos = first_done;
        if (sh_pos < sh_ntok && !t_word_at(sh_pos, "done"))
            sh_exec_list(0, STOP_DONE);
    } else {
        sh_pos = body_start;
        sh_exec_list(0, STOP_DONE);
    }
    if (valbuf) delta_free(valbuf);
    consume_word("done");
    return status;
}

static int exec_while(int exec, int stop_mask)
{
    int until = 0;
    int cond_start;
    int body_start;
    int after_done;
    int status = 0;
    (void)stop_mask;

    if (t_word_at(sh_pos, "until")) until = 1;
    sh_pos++;
    cond_start = sh_pos;

    /* пробный проход для определения границ */
    sh_pos = cond_start;
    sh_exec_list(0, STOP_DO);
    if (sh_pos < sh_ntok && t_word_at(sh_pos, "do")) sh_pos++;
    body_start = sh_pos;
    sh_exec_list(0, STOP_DONE);
    if (sh_pos < sh_ntok && t_word_at(sh_pos, "done")) sh_pos++;
    after_done = sh_pos;
    if (!exec) return 0;

    for (;;) {
        int c;
        sh_pos = cond_start;
        c = sh_exec_list(1, STOP_DO);
        if (until ? (c == 0) : (c != 0)) break;
        sh_pos = body_start;
        status = sh_exec_list(1, STOP_DONE);
        if (sh_pos < sh_ntok && !t_word_at(sh_pos, "done"))
            sh_exec_list(0, STOP_DONE);
        if (sh_break_flag) { sh_break_flag = 0; break; }
        if (sh_continue_flag) { sh_continue_flag = 0; continue; }
        if (sh_return_flag) break;
    }
    sh_pos = after_done;
    return status;
}

static int exec_case(int exec, int stop_mask)
{
    char word[SH_VAL_LEN];
    int status = 0;
    int matched = 0;
    (void)stop_mask;

    sh_pos++; /* case */
    if (sh_pos < sh_ntok && sh_tok[sh_pos].type == TK_WORD) {
        sh_expand_to_string(sh_tok[sh_pos].s, word, sizeof(word));
        sh_pos++;
    } else {
        word[0] = '\0';
    }
    consume_word("in");
    while (sh_pos < sh_ntok && !t_word_at(sh_pos, "esac")) {
        int pat_match = 0;
        int run;
        int s;
        while (sh_pos < sh_ntok) {
            sh_tok_t *t = &sh_tok[sh_pos];
            if (t_is_op(t, ")")) { sh_pos++; break; }
            if (t_is_op(t, "|")) { sh_pos++; continue; }
            if (t->type == TK_WORD) {
                char pat[SH_VAL_LEN];
                sh_expand_to_string(t->s, pat, sizeof(pat));
                if (sh_glob_match(pat, word)) pat_match = 1;
                sh_pos++;
                continue;
            }
            if (t_is_op(t, "(")) { sh_pos++; continue; }
            sh_pos++;
        }
        run = exec && !matched && pat_match;
        s = sh_exec_list(run, STOP_DSEMI | STOP_ESAC);
        if (run) { status = s; matched = 1; }
        if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ";;")) sh_pos++;
    }
    consume_word("esac");
    return status;
}

int sh_exec_command(int exec, int stop_mask)
{
    sh_tok_t *t;
    if (sh_pos >= sh_ntok) return 0;
    t = &sh_tok[sh_pos];

    /* function name() { ... } / function name { ... } */
    if (t_word_at(sh_pos, "function")) {
        int r = parse_function_def(sh_pos);
        if (r == 0) return 0;
    }
    if (t->type == TK_WORD && sh_pos + 2 < sh_ntok &&
        t_is_op(&sh_tok[sh_pos + 1], "(") &&
        t_is_op(&sh_tok[sh_pos + 2], ")")) {
        int r = parse_function_def(sh_pos);
        if (r == 0) return 0;
    }
    if (t_word_at(sh_pos, "if")) return exec_if(exec, stop_mask);
    if (t_word_at(sh_pos, "for")) return exec_for(exec, stop_mask);
    if (t_word_at(sh_pos, "while") || t_word_at(sh_pos, "until"))
        return exec_while(exec, stop_mask);
    if (t_word_at(sh_pos, "case")) return exec_case(exec, stop_mask);
    if (t_is_word(t, "{")) {
        int st;
        sh_pos++;
        st = sh_exec_list(exec, stop_mask | STOP_RBRACE);
        consume_word("}");
        return st;
    }
    if (t_is_op(t, "(")) {
        int start;
        int pid;
        int st = 0;
        sh_pos++;
        start = sh_pos;
        if (!exec) {
            st = sh_exec_list(0, STOP_RPAREN);
            if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ")")) sh_pos++;
            return st;
        }
        pid = delta_fork();
        if (pid == 0) {
            sh_pos = start;
            st = sh_exec_list(1, STOP_RPAREN);
            if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ")")) sh_pos++;
            delta_posix_exit(st);
        }
        if (pid < 0) {
            st = 1;
            sh_pos = start;
            sh_exec_list(0, STOP_RPAREN);
            if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ")")) sh_pos++;
            return st;
        }
        sh_pos = start;
        sh_exec_list(0, STOP_RPAREN);
        if (sh_pos < sh_ntok && t_is_op(&sh_tok[sh_pos], ")")) sh_pos++;
        st = 0;
        delta_wait(pid, &st);
        return st;
    }
    /* простая команда/конвейер */
    return sh_exec_pipeline(exec, stop_mask);
}

int sh_exec_andor(int exec, int stop_mask)
{
    int status = sh_exec_pipeline(exec, stop_mask);
    while (sh_pos < sh_ntok) {
        sh_tok_t *t = &sh_tok[sh_pos];
        int is_and;
        int run;
        int s;
        if (t_is_op(t, "&&")) is_and = 1;
        else if (t_is_op(t, "||")) is_and = 0;
        else break;
        sh_pos++;
        run = exec && ((is_and && status == 0) || (!is_and && status != 0));
        s = sh_exec_pipeline(run, stop_mask);
        if (run) status = s;
    }
    return status;
}

int sh_parse_and_exec(const char *line)
{
    sh_tok_t *old_tok = sh_tok;
    int old_ntok = sh_ntok;
    int old_pos = sh_pos;
    char *old_copy = sh_copy;
    sh_tok_t *nt = 0;
    int nn = 0;
    char *nc = 0;
    int status = 0;

    if (!line || !line[0]) return sh_status;
    if (lex_line(line, &nt, &nn, &nc) != 0) return 1;
    sh_tok = nt;
    sh_ntok = nn;
    sh_pos = 0;
    sh_copy = nc;
    if (nn > 0) status = sh_exec_list(1, 0);
    sh_tok = old_tok;
    sh_ntok = old_ntok;
    sh_pos = old_pos;
    sh_copy = old_copy;
    delta_free(nc);
    delta_free(nt);
    return status;
}

int sh_run_line(const char *line)
{
    sh_break_flag = 0;
    sh_continue_flag = 0;
    sh_return_flag = 0;
    sh_status = sh_parse_and_exec(line);
    return sh_status;
}
