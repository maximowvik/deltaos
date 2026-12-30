/* kernel/driverpkg_parse.c — строгий парсер driver_manifest.json драйвера. */

#include "driverpkg_parse.h"

#include <stddef.h>
#include <string.h>

#include "syscall.h"

typedef struct parser_state {
    const char *s;
    unsigned len;
    unsigned pos;
} parser_state_t;

static void dp_zero(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;
    while (len--)
        *p++ = 0;
}

static int dp_copy(char *dst, unsigned cap, const char *src, unsigned len)
{
    unsigned i;

    if (!dst || cap == 0 || len + 1 > cap)
        return -1;
    for (i = 0; i < len; i++)
        dst[i] = src[i];
    dst[len] = '\0';
    return 0;
}

static int dp_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void dp_skip_ws(parser_state_t *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            p->pos++;
        else
            break;
    }
}

static int dp_parse_string(parser_state_t *p, char *out, unsigned cap)
{
    unsigned start;
    unsigned n = 0;

    dp_skip_ws(p);
    if (p->pos >= p->len || p->s[p->pos] != '"')
        return -1;
    p->pos++;
    start = p->pos;
    (void)start;
    if (cap)
        out[0] = '\0';
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];

        if (c == '"') {
            if (n < cap)
                out[n] = '\0';
            return 0;
        }
        if (c < 0x20)
            return -1;
        if (c == '\\') {
            if (p->pos >= p->len)
                return -1;
            c = (unsigned char)p->s[p->pos++];
            switch (c) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            default: return -1;
            }
        }
        if (n + 1 >= cap)
            return -1;
        out[n++] = (char)c;
    }
    return -1;
}

static int dp_parse_uint(parser_state_t *p, uint32_t *out)
{
    uint32_t value = 0;
    unsigned digits = 0;

    dp_skip_ws(p);
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c < '0' || c > '9')
            break;
        if (value > 100000u)
            return -1;
        value = value * 10u + (uint32_t)(c - '0');
        digits++;
        p->pos++;
    }
    if (!digits)
        return -1;
    *out = value;
    return 0;
}

int driverpkg_name_valid(const char *name)
{
    unsigned i = 0;

    if (!name || !name[0])
        return 0;
    while (name[i]) {
        char c = name[i];

        if (i + 1 >= DRIVERPKG_NAME_MAX)
            return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
        i++;
    }
    return 1;
}

int driverpkg_file_valid(const char *name, const char *suffix, unsigned cap)
{
    unsigned i = 0;
    unsigned n = 0;
    unsigned s = 0;

    if (!name || !name[0] || !suffix || cap == 0)
        return 0;
    while (name[n]) {
        char c = name[n];
        if (n + 1 >= cap)
            return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.'))
            return 0;
        n++;
    }
    if (name[0] == '.' || name[n - 1] == '.')
        return 0;
    for (i = 0; i + 1 < n; i++) {
        if (name[i] == '.' && name[i + 1] == '.')
            return 0;
    }
    while (suffix[s])
        s++;
    if (n <= s)
        return 0;
    for (i = 0; i < s; i++) {
        if (name[n - s + i] != suffix[i])
            return 0;
    }
    return 1;
}

static int dp_version_valid(const char *s)
{
    unsigned parts = 0;
    unsigned digits = 0;
    unsigned value = 0;

    if (!s || !s[0])
        return 0;
    for (; *s; s++) {
        char c = *s;
        if (c == '.') {
            if (!digits || parts >= 2)
                return 0;
            parts++;
            digits = 0;
            value = 0;
            continue;
        }
        if (c < '0' || c > '9')
            return 0;
        if (value > 100u)
            return 0;
        value = value * 10u + (unsigned)(c - '0');
        if (value > 999u)
            return 0;
        digits++;
    }
    return digits && parts >= 1;
}

static int dp_type_parse(const char *s, uint32_t *out)
{
    if (dp_streq(s, "generic"))
        *out = LCOMPAT_DRV_GENERIC;
    else if (dp_streq(s, "input"))
        *out = LCOMPAT_DRV_INPUT;
    else if (dp_streq(s, "drm_kms") || dp_streq(s, "gpu"))
        *out = LCOMPAT_DRV_DRM_KMS;
    else if (dp_streq(s, "alsa") || dp_streq(s, "audio"))
        *out = LCOMPAT_DRV_ALSA;
    else if (dp_streq(s, "net"))
        *out = LCOMPAT_DRV_NET;
    else
        return -1;
    return 0;
}

int driverpkg_parse_manifest(const char *json, unsigned len,
                             driverpkg_manifest_t *out)
{
    parser_state_t p;
    uint32_t seen = 0;
    uint32_t max_restarts = 0;
    char key[32];
    char val[64];
    int done = 0;

    enum {
        SEEN_FORMAT = 1u << 0,
        SEEN_NAME = 1u << 1,
        SEEN_VERSION = 1u << 2,
        SEEN_BINARY = 1u << 3,
        SEEN_CONF = 1u << 4,
        SEEN_TYPE = 1u << 5,
        SEEN_RESTARTS = 1u << 6,
        SEEN_DEPS = 1u << 7,
        SEEN_RING = 1u << 8,
        SEEN_DESCRIPTION = 1u << 9
    };

    if (!json || !out || len == 0)
        return -1;
    dp_zero(out, sizeof(*out));
    out->format = DRIVERPKG_FORMAT_VERSION;
    out->driver_type = LCOMPAT_DRV_GENERIC;
    out->ring = 2u; /* по умолчанию service-ring */
    p.s = json;
    p.len = len;
    p.pos = 0;

    dp_skip_ws(&p);
    if (p.pos >= p.len || p.s[p.pos] != '{')
        return -1;
    p.pos++;

    for (;;) {
        char c;

        dp_skip_ws(&p);
        if (p.pos >= p.len)
            return -1;
        c = p.s[p.pos];
        if (c == '}') {
            p.pos++;
            done = 1;
            break;
        }
        if (c != '"' || dp_parse_string(&p, key, sizeof(key)) != 0)
            return -1;
        dp_skip_ws(&p);
        if (p.pos >= p.len || p.s[p.pos] != ':')
            return -1;
        p.pos++;
        dp_skip_ws(&p);
        if (p.pos >= p.len)
            return -1;

        if (p.s[p.pos] == '"') {
            if (dp_streq(key, "description")) {
                if (seen & SEEN_DESCRIPTION)
                    return -1;
                if (dp_parse_string(&p, out->description,
                                    sizeof(out->description)) != 0)
                    return -1;
                seen |= SEEN_DESCRIPTION;
            } else {
                if (dp_parse_string(&p, val, sizeof(val)) != 0)
                    return -1;
                if (dp_streq(key, "name")) {
                    if (seen & SEEN_NAME)
                        return -1;
                    if (!driverpkg_name_valid(val) ||
                        dp_copy(out->name, sizeof(out->name), val,
                                (unsigned)strlen(val)) != 0)
                        return -1;
                    seen |= SEEN_NAME;
                } else if (dp_streq(key, "version")) {
                    if (seen & SEEN_VERSION)
                        return -1;
                    if (!dp_version_valid(val) ||
                        dp_copy(out->version, sizeof(out->version), val,
                                (unsigned)strlen(val)) != 0)
                        return -1;
                    seen |= SEEN_VERSION;
                } else if (dp_streq(key, "binary")) {
                    if (seen & SEEN_BINARY)
                        return -1;
                    if (!driverpkg_file_valid(val, ".drv",
                                              sizeof(out->binary)) ||
                        dp_copy(out->binary, sizeof(out->binary), val,
                                (unsigned)strlen(val)) != 0)
                        return -1;
                    seen |= SEEN_BINARY;
                } else if (dp_streq(key, "conf")) {
                    if (seen & SEEN_CONF)
                        return -1;
                    if (!driverpkg_file_valid(val, ".conf",
                                              sizeof(out->conf)) ||
                        dp_copy(out->conf, sizeof(out->conf), val,
                                (unsigned)strlen(val)) != 0)
                        return -1;
                    out->has_conf = 1;
                    seen |= SEEN_CONF;
                } else if (dp_streq(key, "type")) {
                    if (seen & SEEN_TYPE)
                        return -1;
                    if (dp_type_parse(val, &out->driver_type) != 0)
                        return -1;
                    seen |= SEEN_TYPE;
                } else {
                    return -1;
                }
            }
        } else if (p.s[p.pos] == '[') {
            uint32_t d;
            if (!dp_streq(key, "deps") || (seen & SEEN_DEPS))
                return -1;
            p.pos++;
            dp_skip_ws(&p);
            if (p.pos >= p.len)
                return -1;
            if (p.s[p.pos] == ']') {
                p.pos++;
                seen |= SEEN_DEPS;
            } else {
                for (;;) {
                    if (out->dep_count >= DRIVERPKG_DEPS_MAX)
                        return -1;
                    if (dp_parse_string(&p, val, sizeof(val)) != 0 ||
                        !driverpkg_name_valid(val))
                        return -1;
                    for (d = 0; d < out->dep_count; d++) {
                        if (dp_streq(out->deps[d], val))
                            return -1;
                    }
                    if (dp_copy(out->deps[out->dep_count],
                                sizeof(out->deps[out->dep_count]), val,
                                (unsigned)strlen(val)) != 0)
                        return -1;
                    out->dep_count++;
                    dp_skip_ws(&p);
                    if (p.pos >= p.len)
                        return -1;
                    if (p.s[p.pos] == ',') {
                        p.pos++;
                        dp_skip_ws(&p);
                        if (p.pos >= p.len || p.s[p.pos] == ']')
                            return -1;
                        continue;
                    }
                    if (p.s[p.pos] == ']') {
                        p.pos++;
                        break;
                    }
                    return -1;
                }
                seen |= SEEN_DEPS;
            }
        } else if (p.s[p.pos] >= '0' && p.s[p.pos] <= '9') {
            uint32_t num = 0;
            if (dp_parse_uint(&p, &num) != 0)
                return -1;
            if (dp_streq(key, "format")) {
                if (seen & SEEN_FORMAT)
                    return -1;
                out->format = num;
                seen |= SEEN_FORMAT;
            } else if (dp_streq(key, "max_restarts")) {
                if (seen & SEEN_RESTARTS)
                    return -1;
                max_restarts = num;
                seen |= SEEN_RESTARTS;
            } else if (dp_streq(key, "ring")) {
                if (seen & SEEN_RING)
                    return -1;
                if (num != 1u && num != 2u)
                    return -1;
                out->ring = num;
                seen |= SEEN_RING;
            } else {
                return -1;
            }
        } else {
            return -1;
        }

        dp_skip_ws(&p);
        if (p.pos >= p.len)
            return -1;
        if (p.s[p.pos] == ',') {
            p.pos++;
            dp_skip_ws(&p);
            if (p.pos >= p.len || p.s[p.pos] == '}')
                return -1;
            continue;
        }
        if (p.s[p.pos] == '}') {
            p.pos++;
            done = 1;
            break;
        }
        return -1;
    }
    if (!done)
        return -1;
    dp_skip_ws(&p);
    if (p.pos != p.len)
        return -1;
    if (!(seen & SEEN_FORMAT) || out->format != DRIVERPKG_FORMAT_VERSION)
        return -1;
    if (!(seen & SEEN_NAME) || !out->name[0])
        return -1;
    if (!(seen & SEEN_VERSION) || !out->version[0])
        return -1;
    if (!(seen & SEEN_BINARY)) {
        unsigned n = 0;
        while (out->name[n] && n + 1 < sizeof(out->binary))
            n++;
        if (n + 5 > sizeof(out->binary))
            return -1;
        for (unsigned i = 0; i < n; i++)
            out->binary[i] = out->name[i];
        out->binary[n] = '.';
        out->binary[n + 1] = 'd';
        out->binary[n + 2] = 'r';
        out->binary[n + 3] = 'v';
        out->binary[n + 4] = '\0';
    }
    if (!driverpkg_file_valid(out->binary, ".drv", sizeof(out->binary)))
        return -1;
    if (out->has_conf &&
        !driverpkg_file_valid(out->conf, ".conf", sizeof(out->conf)))
        return -1;
    for (unsigned d = 0; d < out->dep_count; d++) {
        if (dp_streq(out->deps[d], out->name))
            return -1;
    }
    if (max_restarts > USRDRV_RESTART_LIMIT)
        return -1;
    out->max_restarts = max_restarts;
    return 0;
}
