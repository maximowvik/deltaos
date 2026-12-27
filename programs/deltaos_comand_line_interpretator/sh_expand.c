/* sh_expand.c — раскрытие слов оболочки: кавычки, $VAR, ${...}, $(),
 * обратные кавычки, $((арифметика)), защита пробелов и разбиение на слова. */
#include "myshell.h"

static void exp_put(char *out, int cap, int *n, char c)
{
    if (*n + 1 < cap) out[*n] = c;
    (*n)++;
}

static void exp_put_prot(char *out, int cap, int *n, char c, int quoted)
{
    if (quoted && (c == ' ' || c == '\t' || c == '\n'))
        c = SH_PROTECT;
    exp_put(out, cap, n, c);
}

static void exp_put_str(char *out, int cap, int *n, const char *s, int quoted)
{
    if (!s) return;
    while (*s) {
        exp_put_prot(out, cap, n, *s, quoted);
        s++;
    }
}

static void exp_put_int(char *out, int cap, int *n, int v, int quoted)
{
    char tmp[24];
    sh_itoa(v, tmp, sizeof(tmp));
    exp_put_str(out, cap, n, tmp, quoted);
}

/* Найти закрывающую ')' для $(...), начиная после "$(". */
static int find_cmd_end(const char *p)
{
    int depth = 1;
    int i = 0;
    char q = 0;
    while (p[i]) {
        char c = p[i];
        if (q == '\'') {
            if (c == '\'') q = 0;
            i++;
            continue;
        }
        if (q == '"') {
            if (c == '\\' && p[i + 1]) { i += 2; continue; }
            if (c == '"') q = 0;
            i++;
            continue;
        }
        if (c == '\\' && p[i + 1]) { i += 2; continue; }
        if (c == '\'') { q = '\''; i++; continue; }
        if (c == '"') { q = '"'; i++; continue; }
        if (c == '(') depth++;
        else if (c == ')') {
            depth--;
            if (depth == 0) return i;
        }
        i++;
    }
    return -1;
}

/* Найти конец арифметики внутри $((...)); возвращает индекс первого ')'
 * закрывающей пары "))" (т.е. длину содержимого). */
static int find_arith_end(const char *p)
{
    int depth = 1;
    int i = 0;
    int q = 0;
    while (p[i]) {
        char c = p[i];
        if (q == '\'') {
            if (c == '\'') q = 0;
            i++;
            continue;
        }
        if (q == '"') {
            if (c == '\\' && p[i + 1]) { i += 2; continue; }
            if (c == '"') q = 0;
            i++;
            continue;
        }
        if (c == '\\' && p[i + 1]) { i += 2; continue; }
        if (c == '\'' || c == '"') { q = c; i++; continue; }
        if (c == '(') depth++;
        else if (c == ')') {
            depth--;
            if (depth == 0) return i;
        }
        i++;
    }
    return -1;
}

/* Запуск команды в подоболочке с перехватом stdout. */
static int capture_cmd(const char *cmd, int cmdlen, char *out, int cap)
{
    int fds[2];
    int pid;
    int total = 0;
    char *line;
    int st = 0;

    if (cap <= 0) return 0;
    out[0] = '\0';
    if (cmdlen <= 0) return 0;
    line = (char *)delta_alloc((unsigned)(cmdlen + 1));
    if (!line) return 0;
    {
        int i;
        for (i = 0; i < cmdlen; i++) line[i] = cmd[i];
        line[cmdlen] = '\0';
    }
    if (delta_pipe(fds) != 0) {
        delta_free(line);
        return 0;
    }
    pid = delta_fork();
    if (pid == 0) {
        delta_dup2(fds[1], 1);
        fs_close(fds[0]);
        fs_close(fds[1]);
        sh_default_in = 0;
        sh_default_out = 1;
        sh_default_err = 1;
        st = sh_parse_and_exec(line);
        delta_posix_exit(st);
    }
    if (pid < 0) {
        fs_close(fds[0]);
        fs_close(fds[1]);
        delta_free(line);
        return 0;
    }
    fs_close(fds[1]);
    for (;;) {
        char buf[128];
        int n = fs_read(fds[0], buf, sizeof(buf));
        int i;
        if (n <= 0) break;
        for (i = 0; i < n; i++) {
            if (total + 1 < cap) out[total] = buf[i];
            total++;
        }
    }
    fs_close(fds[0]);
    delta_wait(pid, &st);
    delta_free(line);
    if (total > cap - 1) total = cap - 1;
    while (total > 0 && (out[total - 1] == '\n' || out[total - 1] == '\r'))
        total--;
    out[total] = '\0';
    return total;
}

/* --- арифметика $((...)) ------------------------------------------------ */

typedef struct {
    const char *p;
    int ok;
} arith_t;

static void ar_skip(arith_t *a)
{
    while (a->p && (*a->p == ' ' || *a->p == '\t')) a->p++;
}

static int ar_expr(arith_t *a);

static int ar_primary(arith_t *a)
{
    int v = 0;
    ar_skip(a);
    if (!a->p || !*a->p) { a->ok = 0; return 0; }
    if (*a->p == '(') {
        a->p++;
        v = ar_expr(a);
        ar_skip(a);
        if (*a->p == ')') a->p++;
        else a->ok = 0;
        return v;
    }
    if (*a->p == '+' || *a->p == '-') {
        int neg = (*a->p == '-');
        a->p++;
        v = ar_primary(a);
        return neg ? -v : v;
    }
    if (sh_is_digit(*a->p)) {
        int any = 0;
        while (sh_is_digit(*a->p)) {
            v = v * 10 + (*a->p - '0');
            a->p++;
            any = 1;
        }
        if (!any) a->ok = 0;
        return v;
    }
    if (*a->p == '$') a->p++;
    if (sh_is_name_start(*a->p)) {
        char name[SH_NAME_LEN];
        int n = 0;
        const char *val;
        int iv;
        while (sh_is_name_char(*a->p) && n + 1 < (int)sizeof(name))
            name[n++] = *a->p++;
        name[n] = '\0';
        val = sh_var_get(name);
        if (val && sh_parse_int(val, &iv)) return iv;
        return 0;
    }
    a->ok = 0;
    return 0;
}

static int ar_mul(arith_t *a)
{
    int v = ar_primary(a);
    for (;;) {
        int op;
        ar_skip(a);
        if (*a->p == '*') op = '*';
        else if (*a->p == '/') op = '/';
        else if (*a->p == '%') op = '%';
        else break;
        a->p++;
        {
            int r = ar_primary(a);
            if (op == '*') v = v * r;
            else if (r == 0) { a->ok = 0; v = 0; }
            else if (op == '/') v = v / r;
            else v = v % r;
        }
    }
    return v;
}

static int ar_add(arith_t *a)
{
    int v = ar_mul(a);
    for (;;) {
        int op;
        ar_skip(a);
        if (*a->p == '+') op = '+';
        else if (*a->p == '-') op = '-';
        else break;
        a->p++;
        {
            int r = ar_mul(a);
            v = (op == '+') ? v + r : v - r;
        }
    }
    return v;
}

static int ar_cmp(arith_t *a)
{
    int v = ar_add(a);
    for (;;) {
        int op = 0;
        ar_skip(a);
        if (a->p[0] == '=' && a->p[1] == '=') { op = 1; a->p += 2; }
        else if (a->p[0] == '!' && a->p[1] == '=') { op = 2; a->p += 2; }
        else if (a->p[0] == '<' && a->p[1] == '=') { op = 3; a->p += 2; }
        else if (a->p[0] == '>' && a->p[1] == '=') { op = 4; a->p += 2; }
        else if (a->p[0] == '<') { op = 5; a->p++; }
        else if (a->p[0] == '>') { op = 6; a->p++; }
        else break;
        {
            int r = ar_add(a);
            if (op == 1) v = (v == r);
            else if (op == 2) v = (v != r);
            else if (op == 3) v = (v <= r);
            else if (op == 4) v = (v >= r);
            else if (op == 5) v = (v < r);
            else v = (v > r);
        }
    }
    return v;
}

static int ar_and(arith_t *a)
{
    int v = ar_cmp(a);
    for (;;) {
        ar_skip(a);
        if (a->p[0] == '&' && a->p[1] == '&') {
            a->p += 2;
            {
                int r = ar_cmp(a);
                v = (v != 0) && (r != 0);
            }
        } else break;
    }
    return v;
}

static int ar_or(arith_t *a)
{
    int v = ar_and(a);
    for (;;) {
        ar_skip(a);
        if (a->p[0] == '|' && a->p[1] == '|') {
            a->p += 2;
            {
                int r = ar_and(a);
                v = (v != 0) || (r != 0);
            }
        } else break;
    }
    return v;
}

static int ar_expr(arith_t *a)
{
    return ar_or(a);
}

int sh_arith_eval(const char *expr, int *ok)
{
    arith_t a;
    int v;
    if (!expr) { if (ok) *ok = 0; return 0; }
    a.p = expr;
    a.ok = 1;
    v = ar_expr(&a);
    ar_skip(&a);
    if (a.p && *a.p) a.ok = 0;
    if (ok) *ok = a.ok;
    return v;
}

/* --- раскрытие одного слова -------------------------------------------- */

static int expand_dollar(const char **pp, char *out, int cap, int *n,
                         int quoted);

static void expand_braced(const char **pp, char *out, int cap, int *n,
                          int quoted)
{
    const char *p = *pp; /* указывает на '{' */
    const char *end;
    char name[SH_NAME_LEN];
    const char *val = 0;
    int i = 0;
    int lenop = 0;

    /* найти закрывающую '}' */
    end = p + 1;
    while (*end && *end != '}') end++;
    if (!*end) {
        exp_put_prot(out, cap, n, '$', quoted);
        exp_put_prot(out, cap, n, '{', quoted);
        *pp = p + 1;
        return;
    }

    /* ${#name} */
    if (p[1] == '#') {
        const char *q = p + 2;
        int k = 0;
        while (q < end && k + 1 < (int)sizeof(name)) name[k++] = *q++;
        name[k] = '\0';
        if (sh_strcmp(name, "@") == 0 || sh_strcmp(name, "*") == 0)
            exp_put_int(out, cap, n, sh_posargc, quoted);
        else {
            val = sh_var_get(name);
            exp_put_int(out, cap, n, val ? (int)strlen(val) : 0, quoted);
        }
        *pp = end + 1;
        return;
    }

    /* скопировать имя до оператора :-, :=, :+, #, ##, %, %%, -, +, = */
    while (p + 1 + i < end) {
        char c = p[1 + i];
        if (c == ':' || c == '-' || c == '+' || c == '=' ||
            c == '#' || c == '%' || c == '?' || c == '[')
            break;
        i++;
    }
    if (i >= (int)sizeof(name)) i = (int)sizeof(name) - 1;
    {
        int k;
        for (k = 0; k < i; k++) name[k] = p[1 + k];
        name[i] = '\0';
    }

    if (sh_strcmp(name, "@") == 0 || sh_strcmp(name, "*") == 0) {
        /* позиционные параметры в фигурных скобках */
        int k;
        for (k = 0; k < sh_posargc; k++) {
            if (k > 0) exp_put_prot(out, cap, n, ' ', quoted);
            exp_put_str(out, cap, n, sh_posargs[k], quoted);
        }
        *pp = end + 1;
        return;
    }

    val = sh_var_get(name);

    /* Параметрические операторы: :- := :+ - + = и удаление префикса/суффикса */
    {
        const char *op = p + 1 + i;
        int colon = 0;
        char oper = 0;
        const char *word = 0;
        int wordlen = 0;

        if (op < end && *op == ':') { colon = 1; op++; }
        if (op < end) {
            if (*op == '#' || *op == '%') {
                int longest = 0;
                const char *s = val ? val : "";
                int slen = (int)strlen(s);
                char pat[SH_VAL_LEN];
                int pn = 0;
                int k;
                if (op + 1 < end && op[1] == *op) { longest = 1; op++; }
                {
                    int is_pct = (*op == '%');
                    op++;
                    while (op < end && pn + 1 < (int)sizeof(pat)) pat[pn++] = *op++;
                    pat[pn] = '\0';
                    if (is_pct) {
                    int keep = slen;
                    if (longest) {
                        for (k = 0; k <= slen; k++)
                            if (sh_glob_match(pat, s + k)) { keep = k; break; }
                    } else {
                        for (k = slen; k >= 0; k--)
                            if (sh_glob_match(pat, s + k)) { keep = k; break; }
                    }
                    for (k = 0; k < keep; k++)
                        exp_put_prot(out, cap, n, s[k], quoted);
                } else {
                    int start = 0;
                    if (longest) {
                        for (k = slen; k >= 0; k--) {
                            /* длинный префикс = маленький остаток */
                            if (sh_glob_match(pat, "")) break;
                        }
                        /* подбор по длине префикса: ищем максимальный m,
                         * для которого pat совпадает с s[0..m) */
                        for (k = slen; k >= 0; k--) {
                            char tmp[SH_VAL_LEN];
                            int j;
                            for (j = 0; j < k && j + 1 < (int)sizeof(tmp); j++)
                                tmp[j] = s[j];
                            tmp[j] = '\0';
                            if (sh_glob_match(pat, tmp)) { start = k; break; }
                        }
                    } else {
                        for (k = 0; k <= slen; k++) {
                            char tmp[SH_VAL_LEN];
                            int j;
                            for (j = 0; j < k && j + 1 < (int)sizeof(tmp); j++)
                                tmp[j] = s[j];
                            tmp[j] = '\0';
                            if (sh_glob_match(pat, tmp)) { start = k; break; }
                        }
                    }
                    for (k = start; k < slen; k++)
                        exp_put_prot(out, cap, n, s[k], quoted);
                    }
                }
                *pp = end + 1;
                return;
            }
            if (*op == ':' || *op == '-' || *op == '+' || *op == '=' || *op == '?') {
                oper = *op;
                if (oper == '?' ) oper = '-';
                word = op + 1;
                wordlen = (int)(end - word);
            }
        }

        if (oper) {
            int is_set = (val != 0);
            int is_nonempty = is_set && val[0] != '\0';
            int use_default = colon ? !is_nonempty : !is_set;
            if (oper == '+' || oper == ':') {
                /* :+ и + */
                if (colon ? is_nonempty : is_set) {
                    int before = *n;
                    int k;
                    sh_expand_raw(word, out + (*n < cap ? *n : cap),
                                  cap - (*n < cap ? *n : 0), &k, 0);
                    if (k > 0 && quoted) {
                        /* защитить пробелы в раскрытом слове */
                        int j;
                        for (j = 0; j < k && before + j + 1 < cap; j++)
                            if (out[before + j] == ' ')
                                out[before + j] = SH_PROTECT;
                    }
                    *n += k;
                }
            } else if (oper == '=') {
                if (colon ? !is_nonempty : !is_set) {
                    int k = 0;
                    int before = *n;
                    char valbuf[SH_VAL_LEN];
                    sh_expand_raw(word, valbuf, sizeof(valbuf), &k, 0);
                    valbuf[k <= 0 ? 0 : (k < (int)sizeof(valbuf) ? k : (int)sizeof(valbuf) - 1)] = '\0';
                    sh_var_set(name, valbuf, 0);
                    val = sh_var_get(name);
                    (void)before;
                }
                if (val) exp_put_str(out, cap, n, val, quoted);
            } else { /* '-' или ':' без второго символа */
                if (use_default) {
                    int before = *n;
                    int k = 0;
                    sh_expand_raw(word, out + (*n < cap ? *n : cap),
                                  cap - (*n < cap ? *n : 0), &k, 0);
                    if (k > 0 && quoted) {
                        int j;
                        for (j = 0; j < k && before + j + 1 < cap; j++)
                            if (out[before + j] == ' ')
                                out[before + j] = SH_PROTECT;
                    }
                    *n += k;
                } else if (val) {
                    exp_put_str(out, cap, n, val, quoted);
                }
            }
            (void)lenop;
            *pp = end + 1;
            return;
        }

        if (val) exp_put_str(out, cap, n, val, quoted);
        *pp = end + 1;
        return;
    }
}

static int expand_dollar(const char **pp, char *out, int cap, int *n,
                         int quoted)
{
    const char *p = *pp; /* p[0] == '$' */
    const char *q = p + 1;
    char name[SH_NAME_LEN];
    int k = 0;
    const char *val;

    if (*q == '\0') {
        exp_put_prot(out, cap, n, '$', quoted);
        *pp = q;
        return 0;
    }
    if (*q == '?') { exp_put_str(out, cap, n, sh_var_get("?"), quoted); *pp = q + 1; return 0; }
    if (*q == '$') { exp_put_int(out, cap, n, delta_getpid(), quoted); *pp = q + 1; return 0; }
    if (*q == '#') { exp_put_int(out, cap, n, sh_posargc, quoted); *pp = q + 1; return 0; }
    if (*q == '-') { exp_put_str(out, cap, n, "hB", quoted); *pp = q + 1; return 0; }
    if (*q == '!') { *pp = q + 1; return 0; }
    if (*q >= '0' && *q <= '9') {
        name[0] = *q; name[1] = '\0';
        exp_put_str(out, cap, n, sh_var_get(name), quoted);
        *pp = q + 1;
        return 0;
    }
    if (*q == '@' || *q == '*') {
        int i;
        for (i = 0; i < sh_posargc; i++) {
            if (i > 0) exp_put_prot(out, cap, n, ' ', quoted);
            exp_put_str(out, cap, n, sh_posargs[i], quoted);
        }
        *pp = q + 1;
        return 0;
    }
    if (*q == '{') {
        const char *save = q;
        *pp = save;
        expand_braced(pp, out, cap, n, quoted);
        return 0;
    }
    if (*q == '(') {
        if (q[1] == '(') {
            /* $(( арифметика )) */
            const char *start = q + 2;
            int end = find_arith_end(start);
            if (end < 0) {
                exp_put_prot(out, cap, n, '$', quoted);
                *pp = q;
                return 0;
            }
            {
                char expr[SH_LINE_MAX];
                int elen = end < (int)sizeof(expr) - 1 ? end : (int)sizeof(expr) - 1;
                int i, ok = 0, v;
                for (i = 0; i < elen; i++) expr[i] = start[i];
                expr[elen] = '\0';
                v = sh_arith_eval(expr, &ok);
                exp_put_int(out, cap, n, v, quoted);
                *pp = start + end + 2; /* пропустить "))" */
            }
            return 0;
        } else {
            /* $( команда ) */
            const char *start = q + 1;
            int end = find_cmd_end(start);
            char tmp[1024];
            if (end < 0) {
                exp_put_prot(out, cap, n, '$', quoted);
                *pp = q;
                return 0;
            }
            capture_cmd(start, end, tmp, sizeof(tmp));
            exp_put_str(out, cap, n, tmp, quoted);
            *pp = start + end + 1;
            return 0;
        }
    }
    if (sh_is_name_start(*q)) {
        while (sh_is_name_char(*q) && k + 1 < (int)sizeof(name))
            name[k++] = *q++;
        name[k] = '\0';
        val = sh_var_get(name);
        if (val) exp_put_str(out, cap, n, val, quoted);
        *pp = q;
        return 0;
    }
    exp_put_prot(out, cap, n, '$', quoted);
    *pp = q;
    return 0;
}

static int expand_scan(const char *raw, char *out, int cap, int *outlen,
                       int *had_quotes)
{
    int n = 0;
    int i = 0;
    int hq = 0;
    while (raw && raw[i]) {
        char c = raw[i];
        if (c == '\'') {
            hq = 1;
            i++;
            while (raw[i] && raw[i] != '\'') {
                exp_put_prot(out, cap, &n, raw[i], 1);
                i++;
            }
            if (raw[i] == '\'') i++;
            continue;
        }
        if (c == '"') {
            hq = 1;
            i++;
            while (raw[i] && raw[i] != '"') {
                if (raw[i] == '\\' && raw[i + 1] &&
                    (raw[i + 1] == '$' || raw[i + 1] == '`' ||
                     raw[i + 1] == '"' || raw[i + 1] == '\\' ||
                     raw[i + 1] == '\n')) {
                    if (raw[i + 1] != '\n')
                        exp_put_prot(out, cap, &n, raw[i + 1], 1);
                    i += 2;
                    continue;
                }
                if (raw[i] == '$') {
                    const char *pp = raw + i;
                    expand_dollar(&pp, out, cap, &n, 1);
                    i = (int)(pp - raw);
                    continue;
                }
                if (raw[i] == '`') {
                    int j = i + 1;
                    char tmp[1024];
                    while (raw[j] && raw[j] != '`') {
                        if (raw[j] == '\\' && raw[j + 1]) j += 2;
                        else j++;
                    }
                    if (raw[j] == '`') {
                        capture_cmd(raw + i + 1, j - i - 1, tmp, sizeof(tmp));
                        exp_put_str(out, cap, &n, tmp, 1);
                        i = j + 1;
                        continue;
                    }
                }
                exp_put_prot(out, cap, &n, raw[i], 1);
                i++;
            }
            if (raw[i] == '"') i++;
            continue;
        }
        if (c == '\\' && raw[i + 1]) {
            hq = 1;
            if (raw[i + 1] != '\n')
                exp_put_prot(out, cap, &n, raw[i + 1], 1);
            i += 2;
            continue;
        }
        if (c == '$') {
            const char *pp = raw + i;
            expand_dollar(&pp, out, cap, &n, 0);
            i = (int)(pp - raw);
            continue;
        }
        if (c == '`') {
            int j = i + 1;
            char tmp[1024];
            hq = 1;
            while (raw[j] && raw[j] != '`') {
                if (raw[j] == '\\' && raw[j + 1]) j += 2;
                else j++;
            }
            if (raw[j] == '`') {
                capture_cmd(raw + i + 1, j - i - 1, tmp, sizeof(tmp));
                exp_put_str(out, cap, &n, tmp, 0);
                i = j + 1;
                continue;
            }
        }
        if (c == '~' && (i == 0 || raw[i - 1] == '=') &&
            (raw[i + 1] == '\0' || raw[i + 1] == '/')) {
            const char *home = sh_var_get("HOME");
            exp_put_str(out, cap, &n, home ? home : "/", 0);
            i++;
            continue;
        }
        exp_put_prot(out, cap, &n, c, 0);
        i++;
    }
    if (outlen) *outlen = n;
    if (had_quotes) *had_quotes = hq;
    return n;
}

int sh_expand_raw(const char *raw, char *out, int cap, int *outlen,
                  int *had_quotes)
{
    int n = 0;
    if (cap <= 0) return 0;
    out[0] = '\0';
    if (!raw) { if (outlen) *outlen = 0; if (had_quotes) *had_quotes = 0; return 0; }
    expand_scan(raw, out, cap, &n, had_quotes);
    if (n >= cap) n = cap - 1;
    out[n] = '\0';
    if (outlen) *outlen = n;
    return n;
}

int sh_expand_to_string(const char *raw, char *out, int cap)
{
    char tmp[1024];
    int n = 0;
    int i;
    if (cap <= 0) return 0;
    out[0] = '\0';
    sh_expand_raw(raw, tmp, sizeof(tmp), &n, 0);
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    {
        int k = 0;
        for (i = 0; i < n && k + 1 < cap; i++)
            out[k++] = (tmp[i] == SH_PROTECT) ? ' ' : tmp[i];
        out[k] = '\0';
        return k;
    }
}

int sh_expand_to_argv(const char *raw, char **argv, int *argc, int max_args,
                      char *store, int *used, int cap)
{
    char tmp[1024];
    int n = 0, hq = 0;
    int i = 0;
    int added = 0;
    sh_expand_raw(raw, tmp, sizeof(tmp), &n, &hq);
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    while (i < n) {
        int start, k = 0;
        while (i < n && (tmp[i] == ' ' || tmp[i] == '\t' || tmp[i] == '\n'))
            i++;
        if (i >= n) break;
        start = i;
        while (i < n && !(tmp[i] == ' ' || tmp[i] == '\t' || tmp[i] == '\n'))
            i++;
        if (*argc < max_args && *used < cap) {
            char *dst;
            int len = i - start;
            if (*used + len + 1 > cap) len = cap - *used - 1;
            if (len < 0) len = 0;
            dst = store + *used;
            for (k = 0; k < len; k++)
                dst[k] = (tmp[start + k] == SH_PROTECT) ? ' ' : tmp[start + k];
            dst[k] = '\0';
            *used += k + 1;
            argv[(*argc)++] = dst;
            added++;
        }
    }
    if (added == 0 && hq && *argc < max_args && *used + 1 <= cap) {
        char *dst = store + *used;
        dst[0] = '\0';
        *used += 1;
        argv[(*argc)++] = dst;
    }
    return added;
}
