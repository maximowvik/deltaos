/* meteorit_lang.c — локализация UI DeltaOS (english.lang + theme.conf). */
#include "meteorit_lang.h"
#include "libdelta.h"

#define ML_MAX_ENTRIES 64
#define ML_KEY_MAX     32
#define ML_VAL_MAX     128
#define ML_LANG_MAX    24

static char g_keys[ML_MAX_ENTRIES][ML_KEY_MAX];
static char g_vals[ML_MAX_ENTRIES][ML_VAL_MAX];
static int g_count;
static int g_loaded;
static char g_language[ML_LANG_MAX] = "english";

static unsigned ml_len(const char *s)
{
    unsigned n = 0u;
    if (!s)
        return 0u;
    while (s[n])
        n++;
    return n;
}

static int ml_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static void ml_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap)
        return;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void ml_trim(char *s)
{
    unsigned n = 0u, i = 0u;
    char *p = s;
    if (!s)
        return;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    while (p[n])
        n++;
    while (n > 0u && (p[n - 1u] == ' ' || p[n - 1u] == '\t' ||
                      p[n - 1u] == '\r' || p[n - 1u] == '\n'))
        n--;
    for (i = 0u; i < n; i++)
        s[i] = p[i];
    s[n] = '\0';
}

static void ml_unquote(char *s)
{
    unsigned n;
    if (!s)
        return;
    ml_trim(s);
    n = ml_len(s);
    if (n >= 2u && ((s[0] == '"' && s[n - 1u] == '"') ||
                    (s[0] == '\'' && s[n - 1u] == '\''))) {
        unsigned i;
        for (i = 1u; i + 1u < n; i++)
            s[i - 1u] = s[i];
        s[n - 2u] = '\0';
    }
}

int ml_conf_get(const char *key, char *out, unsigned cap)
{
    char buf[2048];
    unsigned len = 0u, i = 0u;
    if (!key || !out || cap == 0u)
        return 0;
    out[0] = '\0';
    if (!fs_file_read("/etc/theme.conf", buf, (unsigned)sizeof(buf) - 1u, &len) ||
        len == 0u)
        return 0;
    if (len >= sizeof(buf))
        len = (unsigned)sizeof(buf) - 1u;
    buf[len] = '\0';
    while (i < len) {
        char line[192];
        unsigned p = 0u, k, e;
        while (i < len && buf[i] != '\n' && p + 1u < sizeof(line))
            line[p++] = buf[i++];
        if (i < len && buf[i] == '\n')
            i++;
        line[p] = '\0';
        ml_trim(line);
        if (!line[0] || line[0] == '#')
            continue;
        k = 0u;
        while (line[k] && line[k] != '=')
            k++;
        if (!line[k])
            continue;
        line[k] = '\0';
        ml_trim(line);
        if (!ml_eq(line, key))
            continue;
        e = k + 1u;
        while (line[e] == ' ' || line[e] == '\t')
            e++;
        {
            char val[160];
            ml_copy(val, sizeof(val), line + e);
            ml_unquote(val);
            ml_copy(out, cap, val);
        }
        return 1;
    }
    return 0;
}

static void ml_add(const char *key, const char *val)
{
    int i;
    if (!key || !key[0] || !val)
        return;
    ml_unquote((char *)val);
    for (i = 0; i < g_count; i++) {
        if (ml_eq(g_keys[i], key)) {
            ml_copy(g_vals[i], sizeof(g_vals[i]), val);
            return;
        }
    }
    if (g_count >= ML_MAX_ENTRIES)
        return;
    ml_copy(g_keys[g_count], sizeof(g_keys[g_count]), key);
    ml_copy(g_vals[g_count], sizeof(g_vals[g_count]), val);
    g_count++;
}

static void ml_parse(const char *data, unsigned len)
{
    unsigned i = 0u;
    while (i < len) {
        char line[192];
        unsigned p = 0u, e;
        while (i < len && data[i] != '\n' && p + 1u < sizeof(line))
            line[p++] = data[i++];
        if (i < len && data[i] == '\n')
            i++;
        line[p] = '\0';
        ml_trim(line);
        if (!line[0] || line[0] == '#')
            continue;
        e = 0u;
        while (line[e] && line[e] != '=')
            e++;
        if (!line[e])
            continue;
        line[e] = '\0';
        ml_trim(line);
        if (!line[0])
            continue;
        {
            char val[160];
            ml_copy(val, sizeof(val), line + e + 1u);
            ml_unquote(val);
            ml_add(line, val);
        }
    }
}

static int ml_load_file(const char *lang)
{
    char path[128];
    char buf[4096];
    unsigned len = 0u;
    unsigned pos = 0u;
    ml_copy(path, sizeof(path), "/system/resources/language/");
    pos = ml_len(path);
    ml_copy(path + pos, (unsigned)sizeof(path) - pos, lang);
    pos = ml_len(path);
    ml_copy(path + pos, (unsigned)sizeof(path) - pos, ".lang");
    if (!fs_file_read(path, buf, (unsigned)sizeof(buf) - 1u, &len) || len == 0u)
        return 0;
    if (len >= sizeof(buf))
        len = (unsigned)sizeof(buf) - 1u;
    buf[len] = '\0';
    ml_parse(buf, len);
    return 1;
}

void ml_init(void)
{
    char lang[ML_LANG_MAX];
    g_count = 0;
    g_loaded = 1;
    lang[0] = '\0';
    if (ml_conf_get("language", lang, sizeof(lang)) && lang[0]) {
        unsigned i;
        for (i = 0u; i + 1u < sizeof(g_language) && lang[i]; i++) {
            char c = lang[i];
            if (c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            g_language[i] = c;
        }
        g_language[i] = '\0';
    } else {
        ml_copy(g_language, sizeof(g_language), "english");
    }
    if (!ml_load_file(g_language) && !ml_eq(g_language, "english")) {
        ml_copy(g_language, sizeof(g_language), "english");
        (void)ml_load_file("english");
    }
}

const char *ml_get(const char *id, const char *fallback)
{
    int i;
    if (!g_loaded)
        ml_init();
    if (id) {
        for (i = 0; i < g_count; i++) {
            if (ml_eq(g_keys[i], id))
                return g_vals[i];
        }
    }
    if (fallback)
        return fallback;
    return id ? id : "";
}

const char *ml_language(void)
{
    if (!g_loaded)
        ml_init();
    return g_language;
}
