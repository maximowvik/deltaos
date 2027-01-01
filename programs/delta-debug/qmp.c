/* programs/delta-debug/qmp.c — QMP поверх serial/COM1.
 *
 * Минимальный JSON-парсер + транспорт, поверх которого сервер delta-debug
 * получает команды как {"execute":"name","arguments":{...}} и отвечает
 * {"return":"<output>"} или {"error":{"class":"CommandError","desc":"..."}}.
 *
 * Протокол (JSON построчно, '\n'-разделитель):
 *   сервер: {"QMP":{"version":{"major":1,"minor":0,"micro":0},"capabilities":["qmp_capabilities"]}}\n
 *   клиент: {"execute":"qmp_capabilities"}\n
 *   сервер: {"return":{}}\n
 *   клиент: {"execute":"cmd","arguments":{"k":"v",...}}\n
 *   сервер: {"return":"<output>"}\n | {"error":{...}}\n
 *
 * Команды выполняются через execute_line() через dbg_qmp_execute(), JSON —
 * только транспортный слой. Транспорт — delta_serial_read / delta_serial_write_raw (без timestamp).
 */

#include "libdelta.h"
#include "qmp.h"

/* --- базовые строки (без libc) --- */

static unsigned qj_slen(const char *s)
{
    unsigned n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static void qj_putc(char *dst, unsigned cap, unsigned *n, char c)
{
    if (*n + 1u < cap) {
        dst[*n] = c;
        (*n)++;
        dst[*n] = '\0';
    }
}

static void qj_str(char *dst, unsigned cap, unsigned *n, const char *s)
{
    unsigned i = 0;
    if (!s)
        return;
    while (s[i])
        qj_putc(dst, cap, n, s[i++]);
    if (*n < cap)
        dst[*n] = '\0';
}

static void qj_escape_str(char *dst, unsigned cap, const char *s)
{
    unsigned n = 0;
    unsigned i = 0;
    if (!s)
        return;
    dst[0] = '\0';
    while (s[i]) {
        char c = s[i++];
        switch (c) {
        case '"':  qj_str(dst, cap, &n, "\\\""); break;
        case '\\': qj_str(dst, cap, &n, "\\\\"); break;
        case '\n': qj_str(dst, cap, &n, "\\n"); break;
        case '\r': qj_str(dst, cap, &n, "\\r"); break;
        case '\t': qj_str(dst, cap, &n, "\\t"); break;
        case '\b': qj_str(dst, cap, &n, "\\b"); break;
        case '\f': qj_str(dst, cap, &n, "\\f"); break;
        default:   qj_putc(dst, cap, &n, c); break;
        }
        if (n + 1u >= cap)
            break;
    }
    if (n < cap)
        dst[n] = '\0';
}

static int qj_ieq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb)
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* --- минимальный JSON-парсер (для плоских объектов + вложенный arguments) --- */

typedef enum {
    QV_NULL,
    QV_BOOL,
    QV_NUMBER,
    QV_STRING,
    QV_OBJECT
} qj_val_type_t;

typedef struct {
    char key[64];
    qj_val_type_t type;
    union {
        long number;
        int boolean;
        char string[256]; /* для QV_OBJECT — содержит сырые байты вложенного объекта */
    } u;
} qj_pair_t;

#define QJ_MAX_PAIRS 32u

typedef struct {
    const char *src;
    unsigned len;
    unsigned pos;
} qj_parser_t;

static void qj_skip_ws(qj_parser_t *p)
{
    for (;;) {
        if (p->pos >= p->len)
            return;
        char c = p->src[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            p->pos++;
            continue;
        }
        return;
    }
}

static int qj_parse_string(qj_parser_t *p, char *out, unsigned cap)
{
    unsigned n = 0;
    qj_skip_ws(p);
    if (p->pos >= p->len || p->src[p->pos] != '"')
        return -1;
    p->pos++;
    for (;;) {
        unsigned char c;
        if (p->pos >= p->len)
            return -1;
        c = (unsigned char)p->src[p->pos++];
        if (c == '"') {
            if (n < cap)
                out[n] = '\0';
            return 0;
        }
        if (c == '\\') {
            unsigned char esc;
            if (p->pos >= p->len)
                return -1;
            esc = (unsigned char)p->src[p->pos++];
            switch (esc) {
            case '"':  c = '"';  break;
            case '\\': c = '\\'; break;
            case '/':  c = '/';  break;
            case 'n':  c = '\n'; break;
            case 'r':  c = '\r'; break;
            case 't':  c = '\t'; break;
            case 'b':  c = '\b'; break;
            case 'f':  c = '\f'; break;
            case 'u':
                /* unicode: дропим (требует полного парсера) */
                if (p->pos + 4 > p->len)
                    return -1;
                p->pos += 4;
                c = '?';
                break;
            default:
                return -1;
            }
        }
        if (n + 1u < cap)
            out[n++] = (char)c;
    }
}

static int qj_parse_number(qj_parser_t *p, long *out)
{
    int neg = 0;
    long v = 0;
    qj_skip_ws(p);
    if (p->pos < p->len && (p->src[p->pos] == '-' || p->src[p->pos] == '+')) {
        neg = (p->src[p->pos] == '-');
        p->pos++;
    }
    int any = 0;
    while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9') {
        v = v * 10L + (long)(p->src[p->pos] - '0');
        any = 1;
        p->pos++;
    }
    if (!any)
        return -1;
    *out = neg ? -v : v;
    return 0;
}

static int qj_parse_bool(qj_parser_t *p, int *out)
{
    qj_skip_ws(p);
    if (p->pos + 4 <= p->len && p->src[p->pos] == 't' && p->src[p->pos + 1] == 'r' &&
        p->src[p->pos + 2] == 'u' && p->src[p->pos + 3] == 'e') {
        p->pos += 4;
        *out = 1;
        return 0;
    }
    if (p->pos + 5 <= p->len && p->src[p->pos] == 'f' && p->src[p->pos + 1] == 'a' &&
        p->src[p->pos + 2] == 'l' && p->src[p->pos + 3] == 's' && p->src[p->pos + 4] == 'e') {
        p->pos += 5;
        *out = 0;
        return 0;
    }
    return -1;
}

static int qj_parse_null(qj_parser_t *p)
{
    qj_skip_ws(p);
    if (p->pos + 4 <= p->len && p->src[p->pos] == 'n' && p->src[p->pos + 1] == 'u' &&
        p->src[p->pos + 2] == 'l' && p->src[p->pos + 3] == 'l') {
        p->pos += 4;
        return 0;
    }
    return -1;
}

/* Пропускает до закрывающей скобки вложенного объекта/массива с балансом. */
static int qj_skip_to_close(qj_parser_t *p)
{
    unsigned depth = 0;
    for (;;) {
        if (p->pos >= p->len)
            return -1;
        char c = p->src[p->pos++];
        if (c == '{' || c == '[')
            depth++;
        else if (c == '}' || c == ']') {
            depth--;
            if (depth == 0)
                return 0;
        } else if (c == '"') {
            /* пропустить строку целиком */
            for (;;) {
                if (p->pos >= p->len)
                    return -1;
                char q = p->src[p->pos++];
                if (q == '\\') {
                    if (p->pos >= p->len)
                        return -1;
                    p->pos++;
                    continue;
                }
                if (q == '"')
                    break;
            }
        }
    }
}

/* Парсит плоский объект: {"k": v, "k": v, ...}.
 * Для вложенных объектов (например, "arguments") значение сохраняется
 * в виде сырых байтов в pair->u.string (type == QV_OBJECT). */
static int qj_parse_pairs(qj_parser_t *p, qj_pair_t *out, unsigned cap, unsigned *count)
{
    unsigned n = 0;
    qj_skip_ws(p);
    if (p->pos >= p->len || p->src[p->pos] != '{')
        return -1;
    p->pos++;
    for (;;) {
        qj_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == '}') {
            p->pos++;
            *count = n;
            return 0;
        }
        if (p->pos >= p->len)
            return -1;
        if (n >= cap)
            return -1;
        qj_pair_t *pair = &out[n++];
        char key[64];
        if (qj_parse_string(p, key, sizeof(key)) != 0)
            return -1;
        {
            unsigned i = 0;
            while (key[i] && i + 1u < sizeof(pair->key)) {
                pair->key[i] = key[i];
                i++;
            }
            pair->key[i] = '\0';
        }
        qj_skip_ws(p);
        if (p->pos >= p->len || p->src[p->pos] != ':')
            return -1;
        p->pos++;
        qj_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == '"') {
            char val[256];
            if (qj_parse_string(p, val, sizeof(val)) != 0)
                return -1;
            pair->type = QV_STRING;
            {
                unsigned i = 0;
                while (val[i] && i + 1u < sizeof(pair->u.string)) {
                    pair->u.string[i] = val[i];
                    i++;
                }
                pair->u.string[i] = '\0';
            }
        } else if (p->pos < p->len && p->src[p->pos] == '{') {
            /* Вложенный объект: сохраняем сырые байты для разбора позже. */
            pair->type = QV_OBJECT;
            {
                unsigned start = p->pos;
                if (qj_skip_to_close(p) != 0)
                    return -1;
                unsigned span = p->pos - start;
                unsigned cap_str = (unsigned)sizeof(pair->u.string) - 1u;
                if (span > cap_str)
                    span = cap_str;
                unsigned i = 0;
                while (i < span) {
                    pair->u.string[i] = p->src[start + i];
                    i++;
                }
                pair->u.string[i] = '\0';
            }
        } else if (p->pos < p->len && (p->src[p->pos] == '-' || p->src[p->pos] == '+' ||
                                       (p->src[p->pos] >= '0' && p->src[p->pos] <= '9'))) {
            long v = 0;
            if (qj_parse_number(p, &v) != 0)
                return -1;
            pair->type = QV_NUMBER;
            pair->u.number = v;
        } else if (p->pos < p->len && (p->src[p->pos] == 't' || p->src[p->pos] == 'f')) {
            int b = 0;
            if (qj_parse_bool(p, &b) != 0)
                return -1;
            pair->type = QV_BOOL;
            pair->u.boolean = b;
        } else if (p->pos < p->len && p->src[p->pos] == 'n') {
            if (qj_parse_null(p) != 0)
                return -1;
            pair->type = QV_NULL;
        } else {
            return -1;
        }
        qj_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->src[p->pos] == '}') {
            p->pos++;
            *count = n;
            return 0;
        }
        return -1;
    }
}

/* Поиск пары по ключу (регистронезависимо). */
static const qj_pair_t *qj_find(const qj_pair_t *pairs, unsigned count, const char *key)
{
    unsigned i;
    for (i = 0; i < count; i++) {
        if (qj_ieq(pairs[i].key, key))
            return &pairs[i];
    }
    return 0;
}

/* --- построение JSON-ответов --- */

static void qj_build_result(char *out, unsigned cap, const char *resp_text,
                            int is_error)
{
    unsigned n = 0;
    if (is_error) {
        qj_str(out, cap, &n, "{\"error\":{\"class\":\"CommandError\",\"desc\":\"");
    } else {
        qj_str(out, cap, &n, "{\"return\":\"");
    }
    {
        char esc[2048];
        qj_escape_str(esc, sizeof(esc), resp_text ? resp_text : "");
        unsigned j = 0;
        while (esc[j] && n + 1u < cap) {
            out[n++] = esc[j++];
        }
        if (n < cap)
            out[n] = '\0';
    }
    if (is_error) {
        qj_str(out, cap, &n, "\"}}");
    } else {
        qj_str(out, cap, &n, "\"}");
    }
    if (n < cap)
        out[n] = '\0';
}

/* --- QMP-часть: цикл, транспорт, диспатчер --- */

extern int dbg_qmp_execute(const char *line);
extern const char *dbg_qmp_resp(void);
extern unsigned dbg_qmp_resp_len(void);

/* Читает одну строку (по '\n') из COM1 через delta_serial_read.
 * Возвращает длину строки или -1 при ошибке. Неблокирующее чтение:
 * собирает как можно больше байт, затем возвращает. */
static int qmp_read_line(char *out, unsigned cap)
{
    unsigned n = 0;
    unsigned spins = 0;
    for (;;) {
        uint8_t chunk[64];
        int got = delta_serial_read(chunk, sizeof(chunk));
        if (got > 0) {
            for (int i = 0; i < got; i++) {
                char c = (char)chunk[i];
                if (c == '\n' || c == '\r') {
                    if (n < cap)
                        out[n] = '\0';
                    return (int)n;
                }
                if (n + 1u < cap)
                    out[n++] = c;
            }
        }
        if (spins > 200000u) {
            if (n < cap)
                out[n] = '\0';
            return (int)n;
        }
        spins++;
    }
}

static void qmp_send_result(const char *resp, int is_error)
{
    char line[4096];
    qj_build_result(line, sizeof(line), resp, is_error);
    delta_serial_write_raw(line);
    delta_serial_write_raw("\n");
}

/* Плоские строки arguments: {"k":"v","ms":100} -> "v 100" (positional CLI).
 * Числа/булевы значения не форматируем — CLI принимает positional строки. */
static unsigned qj_format_args(const char *raw, char *out, unsigned cap)
{
    qj_parser_t p = { raw, qj_slen(raw), 0 };
    qj_pair_t pairs[QJ_MAX_PAIRS];
    unsigned pair_count = 0;
    unsigned n = 0;
    if (qj_parse_pairs(&p, pairs, QJ_MAX_PAIRS, &pair_count) != 0)
        return 0;
    for (unsigned i = 0; i < pair_count; i++) {
        char tok[128];
        unsigned m = 0;
        if (pairs[i].type == QV_STRING) {
            qj_str(tok, sizeof(tok), &m, pairs[i].u.string);
        } else if (pairs[i].type == QV_NUMBER) {
            long v = pairs[i].u.number;
            char rev[24];
            unsigned j = 0;
            int neg = (v < 0);
            if (neg)
                v = -v;
            if (v == 0) {
                rev[j++] = '0';
            }
            while (v > 0) {
                rev[j++] = (char)('0' + (v % 10L));
                v /= 10L;
            }
            if (neg)
                tok[m++] = '-';
            unsigned i2;
            for (i2 = j; i2 > 0u; i2--)
                tok[m++] = rev[i2 - 1u];
            tok[m] = '\0';
        } else if (pairs[i].type == QV_BOOL) {
            qj_str(tok, sizeof(tok), &m, pairs[i].u.boolean ? "true" : "false");
        } else {
            continue;
        }
        if (m == 0)
            continue;
        if (n > 0 && n + 1u < cap) {
            out[n++] = ' ';
            out[n] = '\0';
        }
        qj_str(out, cap, &n, tok);
    }
    if (n < cap)
        out[n] = '\0';
    return n;
}

/* Dispatch одного QMP-запроса. */
static void qmp_handle_request(const char *line, unsigned len)
{
    (void)len;
    qj_parser_t p = { line, qj_slen(line), 0 };
    qj_pair_t pairs[QJ_MAX_PAIRS];
    unsigned pair_count = 0;

    if (qj_parse_pairs(&p, pairs, QJ_MAX_PAIRS, &pair_count) != 0) {
        qmp_send_result("error: invalid JSON request", 1);
        return;
    }
    const qj_pair_t *exec = qj_find(pairs, pair_count, "execute");
    if (!exec || exec->type != QV_STRING) {
        qmp_send_result("error: missing or invalid 'execute'", 1);
        return;
    }

    /* qmp_capabilities handshake: отвечаем правильным JSON-объектом.
     * Сервер шлёт {"return":{}} — сюда отправляем пустой ответ. */
    if (qj_ieq(exec->u.string, "qmp_capabilities")) {
        delta_serial_write_raw("{\"return\":{}}\n");
        return;
    }

    const qj_pair_t *args = qj_find(pairs, pair_count, "arguments");

    /* Собираем CLI-строку: <cmd> [args...] */
    char cli[512];
    unsigned n = 0;
    qj_str(cli, sizeof(cli), &n, exec->u.string);
    if (args && args->type == QV_OBJECT) {
        char argline[512];
        unsigned m = qj_format_args(args->u.string, argline, sizeof(argline));
        if (m > 0 && n + 1u < sizeof(cli)) {
            cli[n++] = ' ';
            cli[n] = '\0';
            qj_str(cli, sizeof(cli), &n, argline);
        }
    } else if (args && args->type == QV_STRING) {
        if (n + 2u < sizeof(cli)) {
            cli[n++] = ' ';
            cli[n] = '\0';
            qj_str(cli, sizeof(cli), &n, args->u.string);
        }
    }
    if (n == 0u) {
        qmp_send_result("error: empty command", 1);
        return;
    }
    cli[n] = '\0';

    int rc = dbg_qmp_execute(cli);
    const char *resp = dbg_qmp_resp();
    unsigned resp_len = dbg_qmp_resp_len();

    if (rc == 0 && resp && resp_len > 0u) {
        /* обрезаем завершающий '\n' */
        char buf[520];
        unsigned m = 0;
        for (unsigned i = 0; i < resp_len && i < sizeof(buf) - 1u; i++) {
            if (resp[i] == '\n' || resp[i] == '\r')
                break;
            buf[m++] = resp[i];
        }
        buf[m] = '\0';
        qmp_send_result(buf, 0);
    } else if (rc == 0) {
        qmp_send_result("ok", 0);
    } else {
        char errbuf[520];
        unsigned m = 0;
        if (resp) {
            for (unsigned i = 0; i < resp_len && i < sizeof(errbuf) - 1u; i++) {
                if (resp[i] == '\n' || resp[i] == '\r')
                    break;
                errbuf[m++] = resp[i];
            }
        }
        errbuf[m] = '\0';
        qmp_send_result(errbuf[0] ? errbuf : "command failed", 1);
    }
}

void qmp_service_loop(void)
{
    /* Greeting */
    delta_serial_write_raw("{\"QMP\":{\"version\":{\"major\":1,\"minor\":0,\"micro\":0},\"capabilities\":[\"qmp_capabilities\"]}}\n");
    for (;;) {
        char line[512];
        int n = qmp_read_line(line, sizeof(line));
        if (n <= 0)
            continue;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' ||
                         line[n - 1] == ' ' || line[n - 1] == '\t'))
            line[--n] = '\0';
        if (n <= 0)
            continue;
        qmp_handle_request(line, (unsigned)n);
    }
}
