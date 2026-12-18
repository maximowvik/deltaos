/* programs/common/dsys.c — строгий парсер системного дескриптора *.dsys. */

#include "dsys.h"

#include <stddef.h>

typedef struct dsys_parser {
    const char *s;
    unsigned len;
    unsigned pos;
} dsys_parser_t;

static void ds_zero(void *dst, unsigned len)
{
    uint8_t *p = (uint8_t *)dst;
    while (len--)
        *p++ = 0;
}

static unsigned ds_strlen(const char *s)
{
    unsigned n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int ds_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ds_copy(char *dst, unsigned cap, const char *src, unsigned len)
{
    unsigned i;
    if (!dst || cap == 0 || len + 1 > cap)
        return -1;
    for (i = 0; i < len; i++)
        dst[i] = src[i];
    dst[len] = '\0';
    return 0;
}

static void ds_skip_ws(dsys_parser_t *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            p->pos++;
        else
            break;
    }
}

static int ds_parse_string(dsys_parser_t *p, char *out, unsigned cap)
{
    unsigned n = 0;
    ds_skip_ws(p);
    if (p->pos >= p->len || p->s[p->pos] != '"')
        return -1;
    p->pos++;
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

static int ds_parse_uint(dsys_parser_t *p, uint32_t *out)
{
    uint32_t v = 0;
    unsigned digits = 0;
    ds_skip_ws(p);
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c < '0' || c > '9')
            break;
        if (v > 100000u)
            return -1;
        v = v * 10u + (uint32_t)(c - '0');
        digits++;
        p->pos++;
    }
    if (!digits)
        return -1;
    *out = v;
    return 0;
}

int dsys_name_valid(const char *name)
{
    unsigned i = 0;
    if (!name || !name[0])
        return 0;
    while (name[i]) {
        char c = name[i];
        if (i + 1 >= DSYS_NAME_MAX)
            return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
        i++;
    }
    return 1;
}

int dsys_file_valid(const char *name, const char *suffix, unsigned cap)
{
    unsigned n = 0, s = 0, i;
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

static int ds_version_valid(const char *s)
{
    unsigned parts = 0, digits = 0, value = 0;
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

static int ds_type_valid(const char *s)
{
    return ds_streq(s, "generic") || ds_streq(s, "input") ||
           ds_streq(s, "drm_kms") || ds_streq(s, "gpu") ||
           ds_streq(s, "alsa") || ds_streq(s, "audio") ||
           ds_streq(s, "net") || ds_streq(s, "compositor");
}

int dsys_parse(const char *json, unsigned len, dsys_manifest_t *out)
{
    dsys_parser_t p;
    uint32_t seen = 0;
    char key[32];
    char val[80];
    enum {
        SEEN_FORMAT = 1u << 0,
        SEEN_ABI = 1u << 1,
        SEEN_NAME = 1u << 2,
        SEEN_VERSION = 1u << 3,
        SEEN_BINARY = 1u << 4,
        SEEN_ELF = 1u << 5,
        SEEN_TYPE = 1u << 6,
        SEEN_RESTARTS = 1u << 7,
        SEEN_RING = 1u << 8,
        SEEN_DEPS = 1u << 9
    };

    if (!json || !out || len == 0)
        return -1;
    ds_zero(out, sizeof(*out));
    out->format = DSYS_FORMAT_VERSION;
    out->abi = DSYS_ABI_VERSION;
    out->ring = 2u;
    p.s = json;
    p.len = len;
    p.pos = 0;
    ds_skip_ws(&p);
    if (p.pos >= p.len || p.s[p.pos] != '{')
        return -1;
    p.pos++;

    for (;;) {
        char c;
        ds_skip_ws(&p);
        if (p.pos >= p.len)
            return -1;
        c = p.s[p.pos];
        if (c == '}') {
            p.pos++;
            break;
        }
        if (c != '"' || ds_parse_string(&p, key, sizeof(key)) != 0)
            return -1;
        ds_skip_ws(&p);
        if (p.pos >= p.len || p.s[p.pos] != ':')
            return -1;
        p.pos++;
        ds_skip_ws(&p);
        if (p.pos >= p.len)
            return -1;

        if (p.s[p.pos] == '"') {
            if (ds_parse_string(&p, val, sizeof(val)) != 0)
                return -1;
            if (ds_streq(key, "name")) {
                if (seen & SEEN_NAME)
                    return -1;
                if (!dsys_name_valid(val) ||
                    ds_copy(out->name, sizeof(out->name), val,
                            ds_strlen(val)) != 0)
                    return -1;
                seen |= SEEN_NAME;
            } else if (ds_streq(key, "version")) {
                if (seen & SEEN_VERSION)
                    return -1;
                if (!ds_version_valid(val) ||
                    ds_copy(out->version, sizeof(out->version), val,
                            ds_strlen(val)) != 0)
                    return -1;
                seen |= SEEN_VERSION;
            } else if (ds_streq(key, "binary")) {
                if (seen & SEEN_BINARY)
                    return -1;
                if (!dsys_file_valid(val, ".drv", sizeof(out->binary)) ||
                    ds_copy(out->binary, sizeof(out->binary), val,
                            ds_strlen(val)) != 0)
                    return -1;
                seen |= SEEN_BINARY;
            } else if (ds_streq(key, "elf")) {
                if (seen & SEEN_ELF)
                    return -1;
                if (!dsys_file_valid(val, ".elf", sizeof(out->elf)) ||
                    ds_copy(out->elf, sizeof(out->elf), val,
                            ds_strlen(val)) != 0)
                    return -1;
                seen |= SEEN_ELF;
            } else if (ds_streq(key, "type")) {
                if (seen & SEEN_TYPE)
                    return -1;
                if (!ds_type_valid(val) ||
                    ds_copy(out->type, sizeof(out->type), val,
                            ds_strlen(val)) != 0)
                    return -1;
                seen |= SEEN_TYPE;
            } else if (ds_streq(key, "description")) {
                /* необязательное человекочитаемое поле */
            } else {
                return -1;
            }
        } else if (p.s[p.pos] == '[') {
            if (!ds_streq(key, "deps") || (seen & SEEN_DEPS))
                return -1;
            p.pos++;
            ds_skip_ws(&p);
            if (p.pos >= p.len)
                return -1;
            if (p.s[p.pos] == ']') {
                p.pos++;
                seen |= SEEN_DEPS;
            } else {
                for (;;) {
                    if (out->dep_count >= 4u)
                        return -1;
                    if (ds_parse_string(&p, val, sizeof(val)) != 0 ||
                        !dsys_name_valid(val))
                        return -1;
                    if (ds_copy(out->deps[out->dep_count],
                                sizeof(out->deps[out->dep_count]), val,
                                ds_strlen(val)) != 0)
                        return -1;
                    out->dep_count++;
                    ds_skip_ws(&p);
                    if (p.pos >= p.len)
                        return -1;
                    if (p.s[p.pos] == ',') {
                        p.pos++;
                        ds_skip_ws(&p);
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
            if (ds_parse_uint(&p, &num) != 0)
                return -1;
            if (ds_streq(key, "format")) {
                if (seen & SEEN_FORMAT)
                    return -1;
                out->format = num;
                seen |= SEEN_FORMAT;
            } else if (ds_streq(key, "abi")) {
                if (seen & SEEN_ABI)
                    return -1;
                out->abi = num;
                seen |= SEEN_ABI;
            } else if (ds_streq(key, "max_restarts")) {
                if (seen & SEEN_RESTARTS)
                    return -1;
                if (num > 3u)
                    return -1;
                out->max_restarts = num;
                seen |= SEEN_RESTARTS;
            } else if (ds_streq(key, "ring")) {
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

        ds_skip_ws(&p);
        if (p.pos >= p.len)
            return -1;
        if (p.s[p.pos] == ',') {
            p.pos++;
            continue;
        }
        if (p.s[p.pos] == '}') {
            p.pos++;
            break;
        }
        return -1;
    }

    ds_skip_ws(&p);
    if (p.pos != p.len)
        return -1;
    if (!(seen & SEEN_FORMAT) || out->format != DSYS_FORMAT_VERSION)
        return -1;
    if (!(seen & SEEN_ABI) || out->abi != DSYS_ABI_VERSION)
        return -1;
    if (!(seen & SEEN_NAME) || !(seen & SEEN_VERSION))
        return -1;
    if (!(seen & SEEN_BINARY) || !(seen & SEEN_ELF))
        return -1;
    if (!(seen & SEEN_TYPE)) {
        if (ds_copy(out->type, sizeof(out->type), "generic", 7) != 0)
            return -1;
    }
    return 0;
}
