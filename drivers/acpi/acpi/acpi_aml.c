#include "acpi_aml.h"
#include "libdelta.h"

#define AML_MAX_OBJECTS 2048u
#define AML_PATH_MAX 96u
#define AML_ARENA_SIZE 32768u
#define AML_MAX_ARGS 7u
#define AML_MAX_LOCALS 8u
#define AML_MAX_CALL_DEPTH 12u
#define AML_MAX_LOOP 4096u
#define AML_OBJ_STORE_MAX 64u

#define AML_OBJ_SCOPE 1u
#define AML_OBJ_DEVICE 2u
#define AML_OBJ_METHOD 3u
#define AML_OBJ_NAME 4u
#define AML_OBJ_OPREGION 5u
#define AML_OBJ_FIELD 6u
#define AML_OBJ_PROCESSOR 7u
#define AML_OBJ_THERMAL 8u
#define AML_OBJ_POWER 9u
#define AML_OBJ_MUTEX 10u
#define AML_OBJ_EVENT 11u
#define AML_OBJ_ALIAS 12u

#define AML_VAL_UNINIT 0u
#define AML_VAL_INT 1u
#define AML_VAL_STRING 2u
#define AML_VAL_BUFFER 3u
#define AML_VAL_PACKAGE 4u

#define AML_STOP_NONE 0u
#define AML_STOP_RETURN 1u
#define AML_STOP_BREAK 2u
#define AML_STOP_CONTINUE 3u

#define AML_OP_NAME 0x08u
#define AML_OP_SCOPE 0x10u
#define AML_OP_BUFFER 0x11u
#define AML_OP_PACKAGE 0x12u
#define AML_OP_VARPACKAGE 0x13u
#define AML_OP_METHOD 0x14u
#define AML_OP_EXTERNAL 0x15u

typedef struct aml_obj {
    uint8_t used;
    uint8_t type;
    uint8_t arg_count;
    uint8_t space;
    uint8_t width;
    uint8_t has_stored;
    uint16_t flags;
    uint32_t bit_len;
    uint64_t offset;
    uint64_t region_len;
    const uint8_t *term;
    const uint8_t *term_end;
    char path[AML_PATH_MAX];
    char aux[AML_PATH_MAX];
    uint64_t stored;
} aml_obj_t;

typedef struct aml_val {
    uint8_t type;
    uint8_t flags;
    uint16_t aux;
    uint64_t integer;
    const uint8_t *data;
    uint32_t len;
    struct aml_val *items;
    uint32_t count;
} aml_val_t;

typedef struct aml_frame {
    struct aml_frame *parent;
    aml_val_t args[AML_MAX_ARGS];
    aml_val_t locals[AML_MAX_LOCALS];
    char scope[AML_PATH_MAX];
} aml_frame_t;

typedef struct aml_ctx {
    int error;
    int stop;
    int depth;
    int call_depth;
    int loops;
    aml_val_t ret;
    aml_frame_t *frame;
    char scope[AML_PATH_MAX];
} aml_ctx_t;

typedef struct aml_name {
    char raw[AML_PATH_MAX];
    int absolute;
    int parents;
} aml_name_t;

static aml_obj_t g_objs[AML_MAX_OBJECTS];
static unsigned g_obj_count;
static unsigned g_method_count;
static int g_load_error;
static uint8_t g_arena[AML_ARENA_SIZE];
static uint32_t g_arena_used;

/* ------------------------------------------------------------------ */
/* Basic helpers                                                      */
/* ------------------------------------------------------------------ */
static void a_zero(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static void a_copy(void *d, const void *s, uint32_t n)
{
    uint8_t *dd = (uint8_t *)d;
    const uint8_t *ss = (const uint8_t *)s;
    while (n--)
        *dd++ = *ss++;
}

static uint32_t a_len(const char *s)
{
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int a_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int a_strncmp(const char *a, const char *b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i])
            return (int)(uint8_t)a[i] - (int)(uint8_t)b[i];
        if (!a[i])
            break;
    }
    return 0;
}

static void a_strcpy(char *d, uint32_t cap, const char *s)
{
    uint32_t i = 0;
    if (!d || cap == 0)
        return;
    while (s && s[i] && i + 1 < cap) {
        d[i] = s[i];
        i++;
    }
    d[i] = '\0';
}

static void *arena_alloc(uint32_t n)
{
    void *p;
    n = (n + 7u) & ~7u;
    if (n == 0)
        n = 8;
    if (g_arena_used + n > AML_ARENA_SIZE)
        return 0;
    p = (void *)(g_arena + g_arena_used);
    g_arena_used += n;
    a_zero(p, n);
    return p;
}

static void val_init(aml_val_t *v)
{
    a_zero(v, sizeof(*v));
    v->type = AML_VAL_UNINIT;
}

static void val_set_int(aml_val_t *v, uint64_t x)
{
    a_zero(v, sizeof(*v));
    v->type = AML_VAL_INT;
    v->integer = x;
}

static uint64_t val_int(const aml_val_t *v)
{
    uint32_t i;
    uint64_t x = 0;
    if (!v)
        return 0;
    if (v->type == AML_VAL_INT)
        return v->integer;
    if (v->type == AML_VAL_STRING || v->type == AML_VAL_BUFFER) {
        uint32_t n = v->len > 8 ? 8 : v->len;
        for (i = 0; i < n; i++)
            x |= (uint64_t)v->data[i] << (8u * i);
        return x;
    }
    return 0;
}

static int val_truth(const aml_val_t *v)
{
    if (!v)
        return 0;
    if (v->type == AML_VAL_INT)
        return v->integer != 0;
    if (v->type == AML_VAL_STRING || v->type == AML_VAL_BUFFER)
        return v->len != 0;
    if (v->type == AML_VAL_PACKAGE)
        return v->count != 0;
    return 0;
}

static uint32_t val_size(const aml_val_t *v)
{
    if (!v)
        return 0;
    if (v->type == AML_VAL_PACKAGE)
        return v->count;
    if (v->type == AML_VAL_STRING || v->type == AML_VAL_BUFFER)
        return v->len;
    return 8;
}

static int val_is_string(const aml_val_t *v, const char *s)
{
    uint32_t n;
    if (!v || v->type != AML_VAL_STRING)
        return 0;
    n = a_len(s);
    if (v->len != n)
        return 0;
    return a_strncmp((const char *)v->data, s, n) == 0;
}

/* ------------------------------------------------------------------ */
/* Namespace                                                          */
/* ------------------------------------------------------------------ */
static int is_name_byte(uint8_t b)
{
    return (b >= 'A' && b <= 'Z') || b == '_' || b == '\\' ||
           b == '^' || b == 0x2E || b == 0x2F;
}

static int parse_name(const uint8_t **pp, const uint8_t *end, aml_name_t *n)
{
    const uint8_t *p = *pp;
    unsigned count = 0, i, pos = 0;

    a_zero(n, sizeof(*n));
    if (p >= end)
        return 0;
    if (*p == 0x5C) {
        n->absolute = 1;
        p++;
    }
    while (p < end && *p == 0x5E) {
        n->parents++;
        p++;
    }
    if (p >= end)
        return 0;
    if (*p == 0x2E) {
        p++;
        count = 2;
    } else if (*p == 0x2F) {
        p++;
        if (p >= end)
            return 0;
        count = *p++;
        if (count == 0 || count > 12)
            return 0;
    } else if (*p == 0x00) {
        p++;
        n->raw[0] = '\0';
        *pp = p;
        return 1;
    } else {
        count = 1;
    }
    for (i = 0; i < count; i++) {
        if ((uint32_t)(end - p) < 4)
            return 0;
        if (i)
            n->raw[pos++] = '.';
        if (pos + 4 >= AML_PATH_MAX)
            return 0;
        n->raw[pos++] = (char)p[0];
        n->raw[pos++] = (char)p[1];
        n->raw[pos++] = (char)p[2];
        n->raw[pos++] = (char)p[3];
        p += 4;
    }
    n->raw[pos] = '\0';
    *pp = p;
    return 1;
}

static void path_parent(const char *in, char *out)
{
    int i, cut = -1;
    a_strcpy(out, AML_PATH_MAX, in ? in : "\\");
    if (out[0] != '\\')
        return;
    for (i = 1; out[i]; i++) {
        if (out[i] == '.')
            cut = i;
    }
    if (cut > 0)
        out[cut] = '\0';
    else
        a_strcpy(out, AML_PATH_MAX, "\\");
}

static void path_join(const char *base, const char *rel, char *out)
{
    if (!rel || !rel[0]) {
        a_strcpy(out, AML_PATH_MAX, base);
        return;
    }
    if (a_streq(base, "\\")) {
        out[0] = '\\';
        a_strcpy(out + 1, AML_PATH_MAX - 1, rel);
    } else {
        a_strcpy(out, AML_PATH_MAX, base);
        {
            uint32_t n = a_len(out);
            if (n + 1 < AML_PATH_MAX) {
                out[n++] = '.';
                out[n] = '\0';
                a_strcpy(out + n, AML_PATH_MAX - n, rel);
            }
        }
    }
}

static const char *path_final(const char *path)
{
    const char *p = path, *last = path;
    if (!path)
        return "";
    for (p = path; *p; p++) {
        if (*p == '.' || *p == '\\')
            last = p + 1;
    }
    return last;
}

static void resolve_name(const char *scope, const aml_name_t *n, char *out)
{
    char base[AML_PATH_MAX], tmp[AML_PATH_MAX];
    int i;

    if (n->absolute) {
        a_strcpy(base, sizeof(base), "\\");
    } else {
        a_strcpy(base, sizeof(base), scope && scope[0] ? scope : "\\");
    }
    for (i = 0; i < n->parents; i++) {
        path_parent(base, tmp);
        a_strcpy(base, sizeof(base), tmp);
    }
    path_join(base, n->raw, out);
}

static int find_obj_path(const char *path)
{
    unsigned i;
    for (i = 0; i < g_obj_count; i++) {
        if (g_objs[i].used && a_streq(g_objs[i].path, path))
            return (int)i;
    }
    return -1;
}

static int lookup_name(const char *scope, const aml_name_t *n)
{
    char base[AML_PATH_MAX], tmp[AML_PATH_MAX], cand[AML_PATH_MAX];
    int i;

    if (n->absolute) {
        resolve_name(scope, n, cand);
        return find_obj_path(cand);
    }
    a_strcpy(base, sizeof(base), scope && scope[0] ? scope : "\\");
    for (i = 0; i < n->parents; i++) {
        path_parent(base, tmp);
        a_strcpy(base, sizeof(base), tmp);
    }
    for (;;) {
        path_join(base, n->raw, cand);
        i = find_obj_path(cand);
        if (i >= 0)
            return i;
        if (a_streq(base, "\\"))
            break;
        path_parent(base, tmp);
        a_strcpy(base, sizeof(base), tmp);
    }
    /* Fallback: simple-name search across the namespace. */
    if (n->raw[0] && n->raw[a_len(n->raw) - 1] &&
        n->raw[0] != '\\') {
        const char *want = n->raw;
        for (;;) {
            const char *d = want;
            while (*d && *d != '.')
                d++;
            if (*d != '.')
                break;
            want = d + 1;
        }
        for (i = 0; i < (int)g_obj_count; i++) {
            if (g_objs[i].used && a_streq(path_final(g_objs[i].path), want))
                return i;
        }
    }
    return -1;
}

static int ensure_obj(uint8_t type, const char *path)
{
    int idx = find_obj_path(path);
    if (idx >= 0) {
        if (g_objs[idx].type == AML_OBJ_SCOPE &&
            type != AML_OBJ_SCOPE && type != AML_OBJ_NAME)
            g_objs[idx].type = type;
        return idx;
    }
    if (g_obj_count >= AML_MAX_OBJECTS)
        return -1;
    idx = (int)g_obj_count++;
    a_zero(&g_objs[idx], sizeof(g_objs[idx]));
    g_objs[idx].used = 1;
    g_objs[idx].type = type;
    a_strcpy(g_objs[idx].path, sizeof(g_objs[idx].path), path);
    if (type == AML_OBJ_METHOD)
        g_method_count++;
    return idx;
}

static void ctx_scope(const aml_ctx_t *ctx, char *out)
{
    if (ctx->frame && ctx->frame->scope[0])
        a_strcpy(out, AML_PATH_MAX, ctx->frame->scope);
    else
        a_strcpy(out, AML_PATH_MAX, ctx->scope[0] ? ctx->scope : "\\");
}

/* ------------------------------------------------------------------ */
/* AML byte stream helpers                                            */
/* ------------------------------------------------------------------ */
static const uint8_t *parse_pkg_length(aml_ctx_t *ctx, const uint8_t *p,
                                       const uint8_t *end, uint32_t *out)
{
    uint8_t lead;
    unsigned bytes, i;
    uint32_t len;

    if (p >= end) {
        ctx->error = 1;
        *out = 0;
        return end;
    }
    lead = *p++;
    bytes = (unsigned)(lead >> 6);
    if (bytes == 0) {
        *out = (uint32_t)(lead & 0x3Fu);
        return p;
    }
    if ((uint32_t)(end - p) < bytes) {
        ctx->error = 1;
        *out = 0;
        return end;
    }
    len = (uint32_t)(lead & 0x0Fu);
    for (i = 0; i < bytes; i++)
        len |= (uint32_t)p[i] << (4u + 8u * i);
    *out = len;
    return p + bytes;
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

/* ------------------------------------------------------------------ */
/* Physical / I/O OperationRegion access                              */
/* ------------------------------------------------------------------ */
typedef struct aml_map_cache {
    uint64_t page;
    uint8_t *virt;
} aml_map_cache_t;
static aml_map_cache_t g_map_cache[64];
static unsigned g_map_cache_count;

static uint8_t *aml_map_page(uint64_t addr)
{
    uint64_t page = addr & ~0xFFFULL;
    unsigned i;
    uint8_t *v;

    for (i = 0; i < g_map_cache_count; i++) {
        if (g_map_cache[i].page == page && g_map_cache[i].virt)
            return g_map_cache[i].virt;
    }
    v = (uint8_t *)delta_drv_mmio_map(page, 4096u);
    if (v && g_map_cache_count < 64u) {
        g_map_cache[g_map_cache_count].page = page;
        g_map_cache[g_map_cache_count].virt = v;
        g_map_cache_count++;
    }
    return v;
}

static int phys_read(uint64_t addr, uint8_t *buf, uint32_t len)
{
    while (len) {
        uint64_t page = addr & ~0xFFFULL;
        uint32_t off = (uint32_t)(addr & 0xFFFu);
        uint32_t chunk = 4096u - off;
        uint8_t *v;
        if (chunk > len)
            chunk = len;
        v = aml_map_page(page);
        if (!v)
            return -1;
        a_copy(buf, v + off, chunk);
        addr += chunk;
        buf += chunk;
        len -= chunk;
    }
    return 0;
}

static int phys_write(uint64_t addr, const uint8_t *buf, uint32_t len)
{
    while (len) {
        uint64_t page = addr & ~0xFFFULL;
        uint32_t off = (uint32_t)(addr & 0xFFFu);
        uint32_t chunk = 4096u - off;
        uint8_t *v;
        if (chunk > len)
            chunk = len;
        v = aml_map_page(page);
        if (!v)
            return -1;
        a_copy(v + off, buf, chunk);
        addr += chunk;
        buf += chunk;
        len -= chunk;
    }
    return 0;
}

static int io_read_bytes(uint32_t port, uint8_t *buf, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++) {
        int v = delta_drv_io_read(port + i, 1u);
        if (v < 0)
            return -1;
        buf[i] = (uint8_t)(v & 0xFFu);
    }
    return 0;
}

static int io_write_bytes(uint32_t port, const uint8_t *buf, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++) {
        if (delta_drv_io_write(port + i, 1u, buf[i]) != 0)
            return -1;
    }
    return 0;
}

static int ec_wait(uint8_t mask, int want, uint32_t timeout_ms)
{
    uint32_t start = delta_uptime_ms();
    for (;;) {
        int st = delta_drv_io_read(0x66u, 1u);
        if (st >= 0 && (((uint8_t)st & mask) != 0) == (want != 0))
            return 0;
        if ((uint32_t)(delta_uptime_ms() - start) > timeout_ms)
            return -1;
        delta_yield();
    }
}

static int ec_read(uint8_t addr, uint8_t *out)
{
    if (ec_wait(0x02u, 0, 200u) != 0)
        return -1;
    if (delta_drv_io_write(0x62u, 1u, addr) != 0)
        return -1;
    if (ec_wait(0x02u, 0, 200u) != 0)
        return -1;
    if (delta_drv_io_write(0x66u, 1u, 0x80u) != 0)
        return -1;
    if (ec_wait(0x01u, 1, 200u) != 0)
        return -1;
    {
        int v = delta_drv_io_read(0x62u, 1u);
        if (v < 0)
            return -1;
        *out = (uint8_t)v;
    }
    return 0;
}

static int ec_write(uint8_t addr, uint8_t val)
{
    if (ec_wait(0x02u, 0, 200u) != 0)
        return -1;
    if (delta_drv_io_write(0x62u, 1u, addr) != 0)
        return -1;
    if (ec_wait(0x02u, 0, 200u) != 0)
        return -1;
    if (delta_drv_io_write(0x66u, 1u, 0x81u) != 0)
        return -1;
    if (ec_wait(0x02u, 0, 200u) != 0)
        return -1;
    if (delta_drv_io_write(0x62u, 1u, val) != 0)
        return -1;
    return 0;
}

static int region_read_bytes(const aml_obj_t *region, uint64_t offset,
                             uint8_t *buf, uint32_t len)
{
    if (!region || region->type != AML_OBJ_OPREGION)
        return -1;
    if (offset + len > region->region_len && region->region_len != 0)
        return -1;
    switch (region->space) {
    case 0u: /* SystemMemory */
        return phys_read(region->offset + offset, buf, len);
    case 1u: /* SystemIO */
        return io_read_bytes((uint32_t)(region->offset + offset), buf, len);
    case 3u: { /* EmbeddedControl */
        uint32_t i;
        for (i = 0; i < len; i++) {
            if (ec_read((uint8_t)(region->offset + offset + i), &buf[i]) != 0)
                return -1;
        }
        return 0;
    }
    default:
        return -1;
    }
}

static int region_write_bytes(const aml_obj_t *region, uint64_t offset,
                              const uint8_t *buf, uint32_t len)
{
    if (!region || region->type != AML_OBJ_OPREGION)
        return -1;
    if (offset + len > region->region_len && region->region_len != 0)
        return -1;
    switch (region->space) {
    case 0u:
        return phys_write(region->offset + offset, buf, len);
    case 1u:
        return io_write_bytes((uint32_t)(region->offset + offset), buf, len);
    case 3u: {
        uint32_t i;
        for (i = 0; i < len; i++) {
            if (ec_write((uint8_t)(region->offset + offset + i), buf[i]) != 0)
                return -1;
        }
        return 0;
    }
    default:
        return -1;
    }
}

/* ------------------------------------------------------------------ */
/* Fields                                                              */
/* ------------------------------------------------------------------ */
static int field_read(const aml_obj_t *field, uint64_t *out)
{
    uint8_t bytes[10];
    uint32_t n, i;
    uint64_t v = 0, mask;
    int regidx;
    aml_obj_t *region;
    uint64_t byte_off = field->offset >> 3;
    uint32_t bit_shift = (uint32_t)(field->offset & 7u);

    if (!field || field->type != AML_OBJ_FIELD)
        return -1;
    if (field->bit_len == 0 || field->bit_len > 64u)
        return -1;
    n = (bit_shift + field->bit_len + 7u) / 8u;
    if (n == 0 || n > sizeof(bytes))
        return -1;
    regidx = find_obj_path(field->aux);
    if (regidx < 0)
        return -1;
    region = &g_objs[regidx];
    if (region_read_bytes(region, byte_off, bytes, n) != 0)
        return -1;
    for (i = 0; i < n; i++)
        v |= (uint64_t)bytes[i] << (8u * i);
    v >>= bit_shift;
    mask = (field->bit_len >= 64u) ? ~0ULL :
           ((1ULL << field->bit_len) - 1ULL);
    *out = v & mask;
    return 0;
}

static int field_write(const aml_obj_t *field, uint64_t value)
{
    uint8_t bytes[10];
    uint32_t n, i;
    uint64_t v = 0, mask;
    int regidx;
    aml_obj_t *region;
    uint64_t byte_off = field->offset >> 3;
    uint32_t bit_shift = (uint32_t)(field->offset & 7u);

    if (!field || field->type != AML_OBJ_FIELD)
        return -1;
    if (field->bit_len == 0 || field->bit_len > 64u)
        return -1;
    n = (bit_shift + field->bit_len + 7u) / 8u;
    if (n == 0 || n > sizeof(bytes))
        return -1;
    regidx = find_obj_path(field->aux);
    if (regidx < 0)
        return -1;
    region = &g_objs[regidx];
    if (region_read_bytes(region, byte_off, bytes, n) != 0)
        return -1;
    for (i = 0; i < n; i++)
        v |= (uint64_t)bytes[i] << (8u * i);
    mask = (field->bit_len >= 64u) ? ~0ULL :
           ((1ULL << field->bit_len) - 1ULL);
    v &= ~(mask << bit_shift);
    v |= (value & mask) << bit_shift;
    for (i = 0; i < n; i++)
        bytes[i] = (uint8_t)(v >> (8u * i));
    return region_write_bytes(region, byte_off, bytes, n);
}

/* ------------------------------------------------------------------ */
/* Method evaluation                                                  */
/* ------------------------------------------------------------------ */
static const uint8_t *eval_term(aml_ctx_t *ctx, const uint8_t *p,
                                const uint8_t *end, aml_val_t *out);
static const uint8_t *skip_term(aml_ctx_t *ctx, const uint8_t *p,
                                const uint8_t *end);

static const uint8_t *eval_term_list(aml_ctx_t *ctx, const uint8_t *p,
                                     const uint8_t *end, int *last_if);

static const uint8_t *skip_n(aml_ctx_t *ctx, const uint8_t *p,
                             const uint8_t *end, unsigned n)
{
    unsigned i;
    for (i = 0; i < n && !ctx->error; i++) {
        if (p >= end) {
            ctx->error = 1;
            return end;
        }
        p = skip_term(ctx, p, end);
    }
    return p;
}

static const uint8_t *skip_pkg(aml_ctx_t *ctx, const uint8_t *p,
                               const uint8_t *end)
{
    const uint8_t *start = p;
    uint32_t len = 0;
    const uint8_t *after = parse_pkg_length(ctx, p, end, &len);
    const uint8_t *pkg_end;
    if (ctx->error)
        return end;
    pkg_end = start + len;
    if (pkg_end < after || pkg_end > end) {
        ctx->error = 1;
        return end;
    }
    return pkg_end;
}

static const uint8_t *skip_term(aml_ctx_t *ctx, const uint8_t *p,
                                const uint8_t *end)
{
    uint8_t op;
    const uint8_t *q;

    if (ctx->error || p >= end) {
        ctx->error = 1;
        return end;
    }
    if (is_name_byte(*p)) {
        aml_name_t nm;
        if (!parse_name(&p, end, &nm)) {
            ctx->error = 1;
            return end;
        }
        {
            char scope[AML_PATH_MAX];
            ctx_scope(ctx, scope);
            {
                int idx = lookup_name(scope, &nm);
                if (idx >= 0 && g_objs[idx].type == AML_OBJ_METHOD &&
                    g_objs[idx].arg_count > 0)
                    p = skip_n(ctx, p, end, g_objs[idx].arg_count);
            }
        }
        return p;
    }
    op = *p++;
    if (op == 0x0A)
        return p + 1 <= end ? p + 1 : (ctx->error = 1, end);
    if (op == 0x0B)
        return p + 2 <= end ? p + 2 : (ctx->error = 1, end);
    if (op == 0x0C)
        return p + 4 <= end ? p + 4 : (ctx->error = 1, end);
    if (op == 0x0E)
        return p + 8 <= end ? p + 8 : (ctx->error = 1, end);
    if (op == 0x0D) {
        while (p < end && *p)
            p++;
        if (p >= end) {
            ctx->error = 1;
            return end;
        }
        return p + 1;
    }
    if (op == 0x00 || op == 0x01 || op == 0xFF || op == 0xA3 ||
        op == 0x9F || op == 0xA5 || op == 0xCC)
        return p;
    if (op == AML_OP_BUFFER || op == AML_OP_PACKAGE ||
        op == AML_OP_VARPACKAGE)
        return skip_pkg(ctx, p, end);
    if (op == 0x60 || (op >= 0x68 && op <= 0x6E))
        return p;
    if (op == 0x70) /* Store */
        return skip_n(ctx, p, end, 2);
    if (op == 0x71) /* RefOf */
        return skip_n(ctx, p, end, 1);
    if (op == 0x72 || op == 0x73 || op == 0x74 || op == 0x77 ||
        op == 0x79 || op == 0x7A || op == 0x7B || op == 0x7C ||
        op == 0x7D || op == 0x7E || op == 0x7F || op == 0x84 ||
        op == 0x85 || op == 0x88 || op == 0x8A || op == 0x8B ||
        op == 0x8C || op == 0x8D || op == 0x8F)
        return skip_n(ctx, p, end, 3);
    if (op == 0x75 || op == 0x76 || op == 0x83 || op == 0x87 ||
        op == 0x8E || op == 0x92 || op == 0xA4)
        return skip_n(ctx, p, end, 1);
    if (op == 0x78 || op == 0x9E) /* Divide / Mid */
        return skip_n(ctx, p, end, 4);
    if (op == 0x80 || op == 0x81 || op == 0x82 || op == 0x96 ||
        op == 0x97 || op == 0x98 || op == 0x99 || op == 0x9D ||
        op == 0x90 || op == 0x91 || op == 0x93 || op == 0x94 ||
        op == 0x95 || op == 0x86)
        return skip_n(ctx, p, end, 2);
    if (op == 0x9C || op == 0x5B) {
        if (op == 0x9C)
            return skip_n(ctx, p, end, 3);
        /* extended opcode */
        if (p >= end) {
            ctx->error = 1;
            return end;
        }
        op = *p++;
        switch (op) {
        case 0x01: /* Mutex: NameString + byte */
            if (is_name_byte(*p)) {
                aml_name_t nm;
                if (!parse_name(&p, end, &nm))
                    ctx->error = 1;
            }
            return p + 1 <= end ? p + 1 : (ctx->error = 1, end);
        case 0x02: /* Event */
            if (is_name_byte(*p)) {
                aml_name_t nm;
                if (!parse_name(&p, end, &nm))
                    ctx->error = 1;
            }
            return p;
        case 0x12: /* CondRefOf */
            return skip_n(ctx, p, end, 2);
        case 0x13: /* CreateField */
            return skip_n(ctx, p, end, 4);
        case 0x21:
        case 0x22:
            return skip_n(ctx, p, end, 1);
        case 0x23:
        case 0x25:
        case 0x28:
        case 0x29:
            return skip_n(ctx, p, end, 2);
        case 0x24:
        case 0x26:
        case 0x27:
        case 0x2A:
            if (is_name_byte(*p)) {
                aml_name_t nm;
                if (!parse_name(&p, end, &nm))
                    ctx->error = 1;
            }
            return p;
        case 0x30:
        case 0x31:
        case 0x33:
            return p;
        case 0x32: /* Fatal */
            return skip_n(ctx, p + 5 <= end ? p + 5 : end, end, 1);
        case 0x80: /* OperationRegion */
            if (is_name_byte(*p)) {
                aml_name_t nm;
                if (!parse_name(&p, end, &nm))
                    ctx->error = 1;
            }
            if (p + 1 > end) {
                ctx->error = 1;
                return end;
            }
            p++;
            return skip_n(ctx, p, end, 2);
        case 0x81:
        case 0x82:
        case 0x83:
        case 0x84:
        case 0x85:
        case 0x86:
        case 0x87:
            return skip_pkg(ctx, p, end);
        case 0x88:
            return skip_n(ctx, p, end, 4);
        default:
            ctx->error = 1;
            return end;
        }
    }
    if (op == 0xA0 || op == 0xA1 || op == 0xA2)
        return skip_pkg(ctx, p, end);
    if (op == AML_OP_NAME) {
        aml_name_t nm;
        if (!parse_name(&p, end, &nm)) {
            ctx->error = 1;
            return end;
        }
        return skip_term(ctx, p, end);
    }
    if (op == AML_OP_SCOPE || op == AML_OP_METHOD) {
        const uint8_t *start = p;
        uint32_t len = 0;
        const uint8_t *after = parse_pkg_length(ctx, p, end, &len);
        const uint8_t *pkg_end = start + len;
        (void)after;
        if (ctx->error || pkg_end < start || pkg_end > end) {
            ctx->error = 1;
            return end;
        }
        return pkg_end;
    }
    if (op == AML_OP_EXTERNAL) {
        aml_name_t nm;
        if (!parse_name(&p, end, &nm)) {
            ctx->error = 1;
            return end;
        }
        return p + 2 <= end ? p + 2 : (ctx->error = 1, end);
    }
    if (op == 0x06) { /* Alias */
        aml_name_t nm;
        if (!parse_name(&p, end, &nm) || !parse_name(&p, end, &nm)) {
            ctx->error = 1;
            return end;
        }
        return p;
    }
    q = end;
    (void)q;
    ctx->error = 1;
    return end;
}

static const uint8_t *eval_named(aml_ctx_t *ctx, const aml_name_t *nm,
                                 const uint8_t *p, const uint8_t *end,
                                 aml_val_t *out);
static const uint8_t *eval_method(aml_ctx_t *ctx, const aml_obj_t *meth,
                                  aml_val_t *args, unsigned argc,
                                  aml_val_t *out);

static const uint8_t *store_target(aml_ctx_t *ctx, const uint8_t *p,
                                   const uint8_t *end, const aml_val_t *v)
{
    uint8_t op;
    if (p >= end) {
        ctx->error = 1;
        return end;
    }
    if (*p == 0x00)
        return p + 1;
    op = *p;
    if ((op >= 0x60 && op <= 0x67) && ctx->frame) {
        ctx->frame->locals[op - 0x60] = *v;
        return p + 1;
    }
    if ((op >= 0x68 && op <= 0x6E) && ctx->frame) {
        ctx->frame->args[op - 0x68] = *v;
        return p + 1;
    }
    if (is_name_byte(op)) {
        aml_name_t nm;
        char scope[AML_PATH_MAX];
        int idx;
        if (!parse_name(&p, end, &nm)) {
            ctx->error = 1;
            return end;
        }
        ctx_scope(ctx, scope);
        idx = lookup_name(scope, &nm);
        if (idx >= 0) {
            if (g_objs[idx].type == AML_OBJ_FIELD) {
                (void)field_write(&g_objs[idx], val_int(v));
            } else if (g_objs[idx].type == AML_OBJ_NAME) {
                g_objs[idx].stored = val_int(v);
                g_objs[idx].has_stored = 1;
            }
        }
        return p;
    }
    if (op == 0x88) { /* Index(...) target */
        p++;
        {
            aml_val_t src, idxv;
            p = eval_term(ctx, p, end, &src);
            p = eval_term(ctx, p, end, &idxv);
            /* Optional target operand of Index. */
            p = store_target(ctx, p, end, v);
            (void)src;
            (void)idxv;
        }
        return p;
    }
    return skip_term(ctx, p, end);
}

static const uint8_t *eval_object_index(aml_ctx_t *ctx, int idx,
                                        aml_val_t *out)
{
    aml_obj_t *obj;

    val_init(out);
    if (idx < 0 || idx >= (int)g_obj_count)
        return 0;
    obj = &g_objs[idx];
    switch (obj->type) {
    case AML_OBJ_FIELD: {
        uint64_t v = 0;
        if (field_read(obj, &v) == 0)
            val_set_int(out, v);
        else
            val_set_int(out, 0);
        return 0;
    }
    case AML_OBJ_NAME: {
        if (obj->has_stored) {
            val_set_int(out, obj->stored);
            return 0;
        }
        if (obj->term && obj->term_end) {
            aml_ctx_t sub;
            aml_frame_t frame;
            char parent[AML_PATH_MAX];
            int old_stop;
            a_zero(&sub, sizeof(sub));
            a_zero(&frame, sizeof(frame));
            path_parent(obj->path, parent);
            a_strcpy(frame.scope, sizeof(frame.scope), parent);
            frame.parent = ctx->frame;
            sub.frame = &frame;
            a_strcpy(sub.scope, sizeof(sub.scope), parent);
            sub.call_depth = ctx->call_depth;
            old_stop = ctx->stop;
            (void)eval_term(&sub, obj->term, obj->term_end, out);
            ctx->error |= sub.error;
            ctx->stop = old_stop;
        }
        return 0;
    }
    case AML_OBJ_ALIAS: {
        int target = find_obj_path(obj->aux);
        if (target >= 0)
            (void)eval_object_index(ctx, target, out);
        return 0;
    }
    case AML_OBJ_METHOD: {
        aml_val_t args[AML_MAX_ARGS];
        a_zero(args, sizeof(args));
        (void)eval_method(ctx, obj, args, 0, out);
        return 0;
    }
    default:
        return 0;
    }
}

static const uint8_t *eval_named(aml_ctx_t *ctx, const aml_name_t *nm,
                                 const uint8_t *p, const uint8_t *end,
                                 aml_val_t *out)
{
    char scope[AML_PATH_MAX];
    int idx;

    ctx_scope(ctx, scope);
    idx = lookup_name(scope, nm);
    if (idx < 0) {
        val_set_int(out, 0);
        return p;
    }
    if (g_objs[idx].type == AML_OBJ_METHOD) {
        unsigned argc = g_objs[idx].arg_count;
        aml_val_t args[AML_MAX_ARGS];
        unsigned i;
        if (argc > AML_MAX_ARGS)
            argc = AML_MAX_ARGS;
        a_zero(args, sizeof(args));
        for (i = 0; i < argc; i++) {
            p = eval_term(ctx, p, end, &args[i]);
            if (ctx->error)
                return end;
        }
        (void)eval_method(ctx, &g_objs[idx], args, argc, out);
        return p;
    }
    if (g_objs[idx].type == AML_OBJ_NAME ||
        g_objs[idx].type == AML_OBJ_FIELD ||
        g_objs[idx].type == AML_OBJ_ALIAS) {
        (void)eval_object_index(ctx, idx, out);
        return p;
    }
    val_set_int(out, 0);
    return p;
}

static const uint8_t *eval_method(aml_ctx_t *ctx, const aml_obj_t *meth,
                                  aml_val_t *args, unsigned argc,
                                  aml_val_t *out)
{
    aml_frame_t frame;
    unsigned i;
    int saved_stop;
    char parent[AML_PATH_MAX];

    val_init(out);
    if (!meth || meth->type != AML_OBJ_METHOD || !meth->term ||
        !meth->term_end ||
        (unsigned)ctx->call_depth >= AML_MAX_CALL_DEPTH) {
        return 0;
    }
    if (argc > AML_MAX_ARGS)
        argc = AML_MAX_ARGS;
    a_zero(&frame, sizeof(frame));
    for (i = 0; i < AML_MAX_ARGS; i++) {
        if (i < argc)
            frame.args[i] = args[i];
        else
            val_init(&frame.args[i]);
    }
    for (i = 0; i < AML_MAX_LOCALS; i++)
        val_init(&frame.locals[i]);
    path_parent(meth->path, parent);
    a_strcpy(frame.scope, sizeof(frame.scope), parent);
    frame.parent = ctx->frame;
    ctx->frame = &frame;
    ctx->call_depth++;
    saved_stop = ctx->stop;
    ctx->stop = AML_STOP_NONE;
    (void)eval_term_list(ctx, meth->term, meth->term_end, 0);
    if (ctx->stop == AML_STOP_RETURN)
        *out = ctx->ret;
    else
        val_set_int(out, 0);
    ctx->stop = saved_stop;
    ctx->call_depth--;
    ctx->frame = frame.parent;
    return 0;
}

static const uint8_t *eval_term_list(aml_ctx_t *ctx, const uint8_t *p,
                                     const uint8_t *end, int *last_if_io)
{
    int last_if = 0;
    while (p < end && !ctx->error) {
        uint8_t op = *p;
        aml_val_t v;
        if (op == 0xA1) { /* Else */
            uint32_t len = 0;
            const uint8_t *pkg_start = p + 1;
            const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
            const uint8_t *pkg_end = pkg_start + len;
            if (ctx->error || pkg_end < after || pkg_end > end) {
                ctx->error = 1;
                return end;
            }
            if (!last_if)
                (void)eval_term_list(ctx, after, pkg_end, 0);
            p = pkg_end;
            last_if = 0;
            continue;
        }
        if (op == 0xA0) { /* If */
            uint32_t len = 0;
            const uint8_t *pkg_start = p + 1;
            const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
            const uint8_t *pkg_end = pkg_start + len;
            int cond;
            if (ctx->error || pkg_end < after || pkg_end > end) {
                ctx->error = 1;
                return end;
            }
            p = eval_term(ctx, after, pkg_end, &v);
            cond = val_truth(&v);
            if (!ctx->error && cond)
                (void)eval_term_list(ctx, p, pkg_end, 0);
            p = pkg_end;
            last_if = cond;
            continue;
        }
        if (op == 0xA2) { /* While */
            uint32_t len = 0;
            const uint8_t *pkg_start = p + 1;
            const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
            const uint8_t *pkg_end = pkg_start + len;
            const uint8_t *body = eval_term(ctx, after, pkg_end, &v);
            unsigned loops = 0;
            if (ctx->error || pkg_end < after || pkg_end > end) {
                ctx->error = 1;
                return end;
            }
            while (val_truth(&v) && loops++ < AML_MAX_LOOP) {
                ctx->stop = AML_STOP_NONE;
                (void)eval_term_list(ctx, body, pkg_end, 0);
                if (ctx->stop == AML_STOP_BREAK) {
                    ctx->stop = AML_STOP_NONE;
                    break;
                }
                if (ctx->stop == AML_STOP_RETURN)
                    break;
                if (ctx->stop == AML_STOP_CONTINUE)
                    ctx->stop = AML_STOP_NONE;
                body = eval_term(ctx, after, pkg_end, &v);
            }
            p = pkg_end;
            last_if = 0;
            continue;
        }
        p = eval_term(ctx, p, end, &v);
        last_if = 0;
        if (ctx->stop != AML_STOP_NONE)
            break;
    }
    if (last_if_io)
        *last_if_io = last_if;
    return p;
}

static const uint8_t *eval_term(aml_ctx_t *ctx, const uint8_t *p,
                                const uint8_t *end, aml_val_t *out)
{
    uint8_t op;
    aml_val_t a, b, c;

    val_init(out);
    if (!ctx || ctx->error || p >= end) {
        if (ctx)
            ctx->error = 1;
        return end;
    }
    if (ctx->depth++ > 64) {
        ctx->error = 1;
        ctx->depth--;
        return end;
    }
    if (is_name_byte(*p)) {
        aml_name_t nm;
        if (!parse_name(&p, end, &nm)) {
            ctx->error = 1;
            ctx->depth--;
            return end;
        }
        p = eval_named(ctx, &nm, p, end, out);
        ctx->depth--;
        return p;
    }
    op = *p++;
    switch (op) {
    case 0x00:
        val_set_int(out, 0);
        break;
    case 0x01:
        val_set_int(out, 1);
        break;
    case 0xFF:
        val_set_int(out, ~0ULL);
        break;
    case 0x0A:
        if (p >= end) { ctx->error = 1; break; }
        val_set_int(out, *p++);
        break;
    case 0x0B:
        if ((uint32_t)(end - p) < 2) { ctx->error = 1; break; }
        val_set_int(out, rd16(p));
        p += 2;
        break;
    case 0x0C:
        if ((uint32_t)(end - p) < 4) { ctx->error = 1; break; }
        val_set_int(out, rd32(p));
        p += 4;
        break;
    case 0x0E:
        if ((uint32_t)(end - p) < 8) { ctx->error = 1; break; }
        val_set_int(out, rd64(p));
        p += 8;
        break;
    case 0x0D: {
        const uint8_t *s = p;
        while (p < end && *p)
            p++;
        if (p >= end) { ctx->error = 1; break; }
        out->type = AML_VAL_STRING;
        out->data = s;
        out->len = (uint32_t)(p - s);
        p++;
        break;
    }
    case 0x60: case 0x61: case 0x62: case 0x63:
    case 0x64: case 0x65: case 0x66: case 0x67:
        if (ctx->frame)
            *out = ctx->frame->locals[op - 0x60];
        break;
    case 0x68: case 0x69: case 0x6A: case 0x6B:
    case 0x6C: case 0x6D: case 0x6E:
        if (ctx->frame)
            *out = ctx->frame->args[op - 0x68];
        break;
    case AML_OP_BUFFER: {
        uint32_t len = 0;
        const uint8_t *pkg_start = p;
        const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
        const uint8_t *pkg_end = pkg_start + len;
        if (ctx->error || pkg_end < after || pkg_end > end) {
            ctx->error = 1;
            break;
        }
        p = eval_term(ctx, after, pkg_end, &a);
        if (ctx->error) break;
        {
            uint32_t want = (uint32_t)val_int(&a);
            uint32_t avail = (uint32_t)(pkg_end - p);
            uint32_t n = want < avail ? want : avail;
            out->type = AML_VAL_BUFFER;
            out->data = p;
            out->len = n;
            if (want > avail) {
                uint8_t *buf = (uint8_t *)arena_alloc(want);
                if (!buf) { ctx->error = 1; break; }
                a_copy(buf, p, n);
                out->data = buf;
                out->len = want;
            }
        }
        p = pkg_end;
        break;
    }
    case AML_OP_PACKAGE:
    case AML_OP_VARPACKAGE: {
        uint32_t len = 0;
        const uint8_t *pkg_start = p;
        const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
        const uint8_t *pkg_end = pkg_start + len;
        uint32_t count = 0, i;
        aml_val_t *items;
        if (ctx->error || pkg_end < after || pkg_end > end) {
            ctx->error = 1;
            break;
        }
        p = after;
        if (op == AML_OP_PACKAGE) {
            if (p >= pkg_end) { ctx->error = 1; break; }
            count = *p++;
        } else {
            p = eval_term(ctx, p, pkg_end, &a);
            if (ctx->error) break;
            count = (uint32_t)val_int(&a);
        }
        if (count > 64u)
            count = 64u;
        items = (aml_val_t *)arena_alloc(sizeof(aml_val_t) * count);
        if (!items && count) { ctx->error = 1; break; }
        for (i = 0; i < count && p < pkg_end; i++)
            p = eval_term(ctx, p, pkg_end, &items[i]);
        out->type = AML_VAL_PACKAGE;
        out->items = items;
        out->count = i;
        p = pkg_end;
        break;
    }
    case 0x70: /* Store */
        p = eval_term(ctx, p, end, &a);
        if (ctx->error) break;
        p = store_target(ctx, p, end, &a);
        *out = a;
        break;
    case 0x71: /* RefOf */
        p = eval_term(ctx, p, end, out);
        break;
    case 0x72: /* Add */
    case 0x73: /* Concat */
    case 0x74: /* Subtract */
    case 0x77: /* Multiply */
    case 0x79: /* ShiftLeft */
    case 0x7A: /* ShiftRight */
    case 0x7B: /* And */
    case 0x7C: /* Nand */
    case 0x7D: /* Or */
    case 0x7E: /* Nor */
    case 0x7F: /* Xor */
    case 0x84: /* ConcatRes */
    case 0x85: /* Mod */
    case 0x90: /* LAnd */
    case 0x91: /* LOr */
    case 0x93: /* LEqual */
    case 0x94: /* LGreater */
    case 0x95: /* LLess */ {
        uint64_t av, bv;
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        if (ctx->error) break;
        av = val_int(&a);
        bv = val_int(&b);
        switch (op) {
        case 0x72: val_set_int(out, av + bv); break;
        case 0x73:
            if (a.type == AML_VAL_STRING || a.type == AML_VAL_BUFFER) {
                uint8_t *buf;
                uint32_t blen = (b.type == AML_VAL_STRING ||
                                 b.type == AML_VAL_BUFFER) ? b.len : 8;
                buf = (uint8_t *)arena_alloc(a.len + blen + 1);
                if (!buf) { ctx->error = 1; break; }
                a_copy(buf, a.data, a.len);
                if (b.data)
                    a_copy(buf + a.len, b.data, blen);
                out->type = AML_VAL_BUFFER;
                out->data = buf;
                out->len = a.len + blen;
                buf[out->len] = 0;
            } else {
                val_set_int(out, av + bv);
            }
            break;
        case 0x74: val_set_int(out, av - bv); break;
        case 0x77: val_set_int(out, av * bv); break;
        case 0x79: val_set_int(out, av << (bv & 63u)); break;
        case 0x7A: val_set_int(out, av >> (bv & 63u)); break;
        case 0x7B: val_set_int(out, av & bv); break;
        case 0x7C: val_set_int(out, ~(av & bv)); break;
        case 0x7D: val_set_int(out, av | bv); break;
        case 0x7E: val_set_int(out, ~(av | bv)); break;
        case 0x7F: val_set_int(out, av ^ bv); break;
        case 0x84: val_set_int(out, 0); break;
        case 0x85: val_set_int(out, bv ? av % bv : 0); break;
        case 0x90: val_set_int(out, val_truth(&a) && val_truth(&b) ? ~0ULL : 0); break;
        case 0x91: val_set_int(out, val_truth(&a) || val_truth(&b) ? ~0ULL : 0); break;
        case 0x93: val_set_int(out, av == bv ? ~0ULL : 0); break;
        case 0x94: val_set_int(out, av > bv ? ~0ULL : 0); break;
        case 0x95: val_set_int(out, av < bv ? ~0ULL : 0); break;
        default: break;
        }
        /* Most binary ops have a Target operand. */
        if (op == 0x72 || op == 0x73 || op == 0x74 || op == 0x77 ||
            op == 0x79 || op == 0x7A || op == 0x7B || op == 0x7C ||
            op == 0x7D || op == 0x7E || op == 0x7F || op == 0x84 ||
            op == 0x85)
            p = store_target(ctx, p, end, out);
        break;
    }
    case 0x75: /* Increment */
    case 0x76: /* Decrement */ {
        aml_val_t cur;
        uint64_t v;
        p = eval_term(ctx, p, end, &cur);
        if (ctx->error) break;
        v = val_int(&cur) + (op == 0x75 ? 1u : ~0ULL);
        val_set_int(out, v);
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0x78: /* Divide */ {
        uint64_t av, bv;
        aml_val_t rem;
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        if (ctx->error) break;
        av = val_int(&a);
        bv = val_int(&b);
        val_set_int(&rem, bv ? av % bv : 0);
        val_set_int(out, bv ? av / bv : 0);
        p = store_target(ctx, p, end, &rem);
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0x80: /* Not */
        p = eval_term(ctx, p, end, &a);
        if (!ctx->error) val_set_int(out, ~val_int(&a));
        p = store_target(ctx, p, end, out);
        break;
    case 0x81: /* FindSetLeftBit */
    case 0x82: /* FindSetRightBit */ {
        uint64_t v;
        unsigned bit = 0;
        p = eval_term(ctx, p, end, &a);
        v = val_int(&a);
        if (op == 0x81) {
            for (bit = 63; bit > 0; bit--)
                if (v & (1ULL << bit))
                    break;
        } else {
            for (bit = 0; bit < 64; bit++)
                if (v & (1ULL << bit))
                    break;
        }
        val_set_int(out, bit);
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0x83: /* DerefOf */
        p = eval_term(ctx, p, end, out);
        break;
    case 0x86: /* Notify */
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        val_set_int(out, 0);
        break;
    case 0x87: /* SizeOf */
        p = eval_term(ctx, p, end, &a);
        val_set_int(out, val_size(&a));
        break;
    case 0x88: /* Index */ {
        uint64_t idxv;
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        if (ctx->error) break;
        idxv = val_int(&b);
        if (a.type == AML_VAL_PACKAGE) {
            if (idxv < a.count)
                *out = a.items[idxv];
        } else if (a.type == AML_VAL_BUFFER || a.type == AML_VAL_STRING) {
            if (idxv < a.len)
                val_set_int(out, a.data[idxv]);
        } else {
            val_set_int(out, 0);
        }
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8F:
        /* Create*Field: Buffer, BitIndex, NameString */
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        if (!ctx->error && is_name_byte(*p)) {
            aml_name_t nm;
            char scope[AML_PATH_MAX];
            char path[AML_PATH_MAX];
            int idx;
            if (parse_name(&p, end, &nm)) {
                ctx_scope(ctx, scope);
                resolve_name(scope, &nm, path);
                idx = ensure_obj(AML_OBJ_NAME, path);
                if (idx >= 0) {
                    g_objs[idx].term = 0;
                    g_objs[idx].stored = val_int(&b);
                    g_objs[idx].has_stored = 1;
                }
            }
        }
        val_set_int(out, 0);
        break;
    case 0x8E: /* ObjectType */
        p = eval_term(ctx, p, end, &a);
        val_set_int(out, a.type);
        break;
    case 0x92: /* LNot */
        p = eval_term(ctx, p, end, &a);
        if (!ctx->error)
            val_set_int(out, val_truth(&a) ? 0 : ~0ULL);
        break;
    case 0x96: /* ToBuffer */
        p = eval_term(ctx, p, end, &a);
        if (!ctx->error) {
            if (a.type == AML_VAL_INT) {
                uint8_t *buf = (uint8_t *)arena_alloc(8);
                unsigned i;
                if (!buf) { ctx->error = 1; break; }
                for (i = 0; i < 8; i++)
                    buf[i] = (uint8_t)(a.integer >> (8u * i));
                out->type = AML_VAL_BUFFER;
                out->data = buf;
                out->len = 8;
            } else {
                *out = a;
            }
        }
        p = store_target(ctx, p, end, out);
        break;
    case 0x97: /* ToDecimalString */
    case 0x98: /* ToHexString */ {
        char tmp[32];
        unsigned n = 0, i;
        uint64_t v;
        uint8_t *buf;
        p = eval_term(ctx, p, end, &a);
        v = val_int(&a);
        if (op == 0x97) {
            char rev[24];
            unsigned rn = 0;
            if (v == 0)
                rev[rn++] = '0';
            while (v && rn < sizeof(rev)) {
                rev[rn++] = (char)('0' + (v % 10u));
                v /= 10u;
            }
            while (rn && n < sizeof(tmp))
                tmp[n++] = rev[--rn];
        } else {
            static const char hex[] = "0123456789ABCDEF";
            if (v <= 0xFFULL) n = 2;
            else if (v <= 0xFFFFULL) n = 4;
            else if (v <= 0xFFFFFFFFULL) n = 8;
            else n = 16;
            for (i = 0; i < n; i++)
                tmp[n - 1 - i] = hex[(v >> (4u * i)) & 0xFu];
        }
        buf = (uint8_t *)arena_alloc(n + 1);
        if (!buf) { ctx->error = 1; break; }
        a_copy(buf, tmp, n);
        buf[n] = 0;
        out->type = AML_VAL_STRING;
        out->data = buf;
        out->len = n;
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0x99: /* ToInteger */
        p = eval_term(ctx, p, end, &a);
        if (!ctx->error)
            val_set_int(out, val_int(&a));
        p = store_target(ctx, p, end, out);
        break;
    case 0x9C: { /* ToString */
        uint32_t want;
        uint32_t n;
        uint8_t *buf;
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        if (ctx->error) break;
        want = (uint32_t)val_int(&b);
        if (a.type == AML_VAL_STRING || a.type == AML_VAL_BUFFER) {
            n = a.len < want ? a.len : want;
            buf = (uint8_t *)arena_alloc(n + 1);
            if (!buf) { ctx->error = 1; break; }
            a_copy(buf, a.data, n);
            buf[n] = 0;
            out->type = AML_VAL_STRING;
            out->data = buf;
            out->len = n;
        } else {
            val_set_int(out, 0);
        }
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0x9D: /* CopyObject */
        p = eval_term(ctx, p, end, out);
        p = store_target(ctx, p, end, out);
        break;
    case 0x9E: { /* Mid */
        uint32_t idx, len;
        uint8_t *buf;
        p = eval_term(ctx, p, end, &a);
        p = eval_term(ctx, p, end, &b);
        p = eval_term(ctx, p, end, &c);
        if (ctx->error) break;
        idx = (uint32_t)val_int(&b);
        len = (uint32_t)val_int(&c);
        if ((a.type == AML_VAL_STRING || a.type == AML_VAL_BUFFER)) {
            if (idx > a.len) idx = a.len;
            if (len > a.len - idx) len = a.len - idx;
            buf = (uint8_t *)arena_alloc(len + 1);
            if (!buf) { ctx->error = 1; break; }
            a_copy(buf, a.data + idx, len);
            buf[len] = 0;
            out->type = a.type;
            out->data = buf;
            out->len = len;
        } else {
            val_set_int(out, 0);
        }
        p = store_target(ctx, p, end, out);
        break;
    }
    case 0xA3:
        val_set_int(out, 0);
        break;
    case 0xA4: /* Return */
        p = eval_term(ctx, p, end, out);
        if (!ctx->error) {
            ctx->ret = *out;
            ctx->stop = AML_STOP_RETURN;
        }
        break;
    case 0xA5: /* Break */
        ctx->stop = AML_STOP_BREAK;
        val_set_int(out, 0);
        break;
    case 0x9F: /* Continue */
        ctx->stop = AML_STOP_CONTINUE;
        val_set_int(out, 0);
        break;
    case 0xA0: /* If (in term position) */
    case 0xA2: /* While (in term position) */
        p = eval_term_list(ctx, p - 1, end, 0);
        val_set_int(out, 0);
        break;
    case 0x5B: {
        uint8_t ext;
        if (p >= end) { ctx->error = 1; break; }
        ext = *p++;
        switch (ext) {
        case 0x01: /* Mutex */
        case 0x02: /* Event */
        case 0x23: /* Acquire */
        case 0x24: /* Signal */
        case 0x25: /* Wait */
        case 0x26: /* Reset */
        case 0x27: /* Release */ {
            aml_name_t nm;
            if (is_name_byte(*p) && parse_name(&p, end, &nm)) {
                /* name parsed */
            }
            if (ext == 0x23) p = skip_term(ctx, p, end);
            if (ext == 0x25) p = skip_term(ctx, p, end);
            val_set_int(out, 0);
            break;
        }
        case 0x12: /* CondRefOf */
            p = eval_term(ctx, p, end, out);
            p = store_target(ctx, p, end, out);
            break;
        case 0x13: /* CreateField */
            p = skip_n(ctx, p, end, 4);
            val_set_int(out, 0);
            break;
        case 0x21: /* Stall */
        case 0x22: /* Sleep */
            p = eval_term(ctx, p, end, &a);
            val_set_int(out, 0);
            break;
        case 0x28: /* FromBCD */
        case 0x29: /* ToBCD */ {
            uint64_t v, res = 0, mult = 1;
            p = eval_term(ctx, p, end, &a);
            v = val_int(&a);
            if (ext == 0x28) {
                while (v) {
                    res = (res << 4) | (v % 10u);
                    v /= 10u;
                }
            } else {
                /* BCD -> binary */
                res = 0;
                mult = 1;
                while (v) {
                    res += (v & 0xFu) * mult;
                    mult *= 10u;
                    v >>= 4;
                }
            }
            val_set_int(out, res);
            p = store_target(ctx, p, end, out);
            break;
        }
        case 0x30: /* Revision */
            val_set_int(out, 2);
            break;
        case 0x31: /* Debug */
            val_set_int(out, 0);
            break;
        case 0x32: /* Fatal */
            if ((uint32_t)(end - p) < 5) { ctx->error = 1; break; }
            p += 5;
            p = eval_term(ctx, p, end, &a);
            val_set_int(out, 0);
            break;
        case 0x33: /* Timer */
            val_set_int(out, 0);
            break;
        default:
            ctx->error = 1;
            break;
        }
        break;
    }
    default:
        ctx->error = 1;
        break;
    }
    ctx->depth--;
    return p;
}

/* ------------------------------------------------------------------ */
/* Table loader (top-level namespace build)                           */
/* ------------------------------------------------------------------ */
static const uint8_t *load_termlist(aml_ctx_t *ctx, const uint8_t *p,
                                    const uint8_t *end, const char *scope,
                                    int depth)
{
    if (depth > 8) {
        ctx->error = 1;
        return end;
    }
    while (p < end && !ctx->error) {
        uint8_t op = *p;
        if (op == 0x08 || op == AML_OP_NAME) {
            aml_name_t nm;
            char path[AML_PATH_MAX];
            const uint8_t *term;
            int idx;
            p++;
            if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
            resolve_name(scope, &nm, path);
            term = p;
            p = skip_term(ctx, p, end);
            if (ctx->error) break;
            idx = ensure_obj(AML_OBJ_NAME, path);
            if (idx < 0) { ctx->error = 1; break; }
            g_objs[idx].term = term;
            g_objs[idx].term_end = p;
            continue;
        }
        if (op == AML_OP_SCOPE || op == AML_OP_METHOD) {
            uint32_t len = 0;
            const uint8_t *pkg_start = p + 1;
            const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
            const uint8_t *pkg_end = pkg_start + len;
            aml_name_t nm;
            char path[AML_PATH_MAX];
            if (ctx->error || pkg_end < after || pkg_end > end) {
                ctx->error = 1;
                break;
            }
            p = after;
            if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
            resolve_name(scope, &nm, path);
            if (op == AML_OP_SCOPE) {
                int idx = ensure_obj(AML_OBJ_SCOPE, path);
                if (idx < 0) { ctx->error = 1; break; }
                (void)load_termlist(ctx, p, pkg_end, path, depth + 1);
            } else {
                uint8_t flags;
                int idx;
                if (p >= pkg_end) { ctx->error = 1; break; }
                flags = *p++;
                idx = ensure_obj(AML_OBJ_METHOD, path);
                if (idx < 0) { ctx->error = 1; break; }
                g_objs[idx].arg_count = (uint8_t)(flags & 7u);
                g_objs[idx].term = p;
                g_objs[idx].term_end = pkg_end;
            }
            p = pkg_end;
            continue;
        }
        if (op == 0x5B) {
            uint8_t ext;
            p++;
            if (p >= end) { ctx->error = 1; break; }
            ext = *p++;
            if (ext == 0x82 || ext == 0x83 || ext == 0x84 || ext == 0x85) {
                uint32_t len = 0;
                const uint8_t *pkg_start = p;
                const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
                const uint8_t *pkg_end = pkg_start + len;
                aml_name_t nm;
                char path[AML_PATH_MAX];
                if (ctx->error || pkg_end < after || pkg_end > end) {
                    ctx->error = 1;
                    break;
                }
                p = after;
                if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
                resolve_name(scope, &nm, path);
                if (ext == 0x83) { /* Processor: ProcID + PBlkAddr + PBlkLen */
                    if ((uint32_t)(pkg_end - p) < 6) { ctx->error = 1; break; }
                    p += 6;
                } else if (ext == 0x84) { /* PowerResource */
                    if ((uint32_t)(pkg_end - p) < 3) { ctx->error = 1; break; }
                    p += 3;
                }
                {
                    uint8_t type = AML_OBJ_SCOPE;
                    int idx;
                    if (ext == 0x82) type = AML_OBJ_DEVICE;
                    else if (ext == 0x83) type = AML_OBJ_PROCESSOR;
                    else if (ext == 0x84) type = AML_OBJ_POWER;
                    else type = AML_OBJ_THERMAL;
                    idx = ensure_obj(type, path);
                    if (idx < 0) { ctx->error = 1; break; }
                }
                (void)load_termlist(ctx, p, pkg_end, path, depth + 1);
                p = pkg_end;
                continue;
            }
            if (ext == 0x01 || ext == 0x02) { /* Mutex/Event */
                aml_name_t nm;
                char path[AML_PATH_MAX];
                if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
                resolve_name(scope, &nm, path);
                (void)ensure_obj(ext == 0x01 ? AML_OBJ_MUTEX : AML_OBJ_EVENT,
                                 path);
                if (ext == 0x01) {
                    if (p >= end) { ctx->error = 1; break; }
                    p++;
                }
                continue;
            }
            if (ext == 0x80) { /* OperationRegion */
                aml_name_t nm;
                char path[AML_PATH_MAX];
                aml_ctx_t sub;
                aml_val_t ov, lv;
                uint8_t space;
                int idx;
                if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
                if (p >= end) { ctx->error = 1; break; }
                space = *p++;
                resolve_name(scope, &nm, path);
                a_zero(&sub, sizeof(sub));
                sub.frame = ctx->frame;
                a_strcpy(sub.scope, sizeof(sub.scope), scope);
                p = eval_term(&sub, p, end, &ov);
                p = eval_term(&sub, p, end, &lv);
                ctx->error |= sub.error;
                if (ctx->error) break;
                idx = ensure_obj(AML_OBJ_OPREGION, path);
                if (idx < 0) { ctx->error = 1; break; }
                g_objs[idx].space = space;
                g_objs[idx].offset = val_int(&ov);
                g_objs[idx].region_len = val_int(&lv);
                continue;
            }
            if (ext == 0x81 || ext == 0x86 || ext == 0x87) { /* Field variants */
                uint32_t len = 0;
                const uint8_t *pkg_start = p;
                const uint8_t *after = parse_pkg_length(ctx, pkg_start, end, &len);
                const uint8_t *pkg_end = pkg_start + len;
                aml_name_t rnm;
                char region_path[AML_PATH_MAX];
                uint8_t field_flags;
                uint64_t bit_off = 0;
                if (ctx->error || pkg_end < after || pkg_end > end) {
                    ctx->error = 1;
                    break;
                }
                p = after;
                if (!parse_name(&p, end, &rnm)) { ctx->error = 1; break; }
                resolve_name(scope, &rnm, region_path);
                if (ext == 0x86 || ext == 0x87) {
                    aml_name_t nm2;
                    if (!parse_name(&p, end, &nm2)) { ctx->error = 1; break; }
                    if (ext == 0x87) {
                        aml_ctx_t sub;
                        aml_val_t bv;
                        a_zero(&sub, sizeof(sub));
                        sub.frame = ctx->frame;
                        a_strcpy(sub.scope, sizeof(sub.scope), scope);
                        p = eval_term(&sub, p, end, &bv);
                        ctx->error |= sub.error;
                        if (ctx->error) break;
                    }
                }
                if (p >= pkg_end) { ctx->error = 1; break; }
                field_flags = *p++;
                while (p < pkg_end && !ctx->error) {
                    uint8_t b = *p;
                    if (b == 0x00) { /* ReservedField */
                        uint32_t blen = 0;
                        const uint8_t *start = p + 1;
                        const uint8_t *a2 = parse_pkg_length(ctx, start, pkg_end, &blen);
                        if (ctx->error || a2 < start || a2 > pkg_end) break;
                        bit_off += blen;
                        p = a2;
                    } else if (b == 0x01) { /* AccessAs */
                        if ((uint32_t)(pkg_end - p) < 3) { ctx->error = 1; break; }
                        p += 3;
                    } else if (b == 0x02) { /* ConnectField: NameString/Buffer */
                        p++;
                        if (p < pkg_end && *p == AML_OP_BUFFER)
                            p = skip_pkg(ctx, p + 1, pkg_end);
                        else if (p < pkg_end && is_name_byte(*p)) {
                            aml_name_t cn;
                            if (!parse_name(&p, pkg_end, &cn)) { ctx->error = 1; break; }
                        }
                    } else if (b == 0x03) { /* ExtendedAccessField */
                        if ((uint32_t)(pkg_end - p) < 4) { ctx->error = 1; break; }
                        p += 4;
                    } else {
                        aml_name_t fn;
                        aml_ctx_t sub;
                        char fpath[AML_PATH_MAX];
                        uint32_t blen = 0;
                        int idx;
                        if ((uint32_t)(pkg_end - p) < 4) { ctx->error = 1; break; }
                        {
                            const uint8_t *sp = p;
                            aml_name_t raw;
                            a_zero(&raw, sizeof(raw));
                            a_copy(raw.raw, p, 4);
                            raw.raw[4] = 0;
                            p += 4;
                            a_zero(&sub, sizeof(sub));
                            a_strcpy(sub.scope, sizeof(sub.scope), scope);
                            (void)fn;
                            (void)raw;
                            /* build 4-char segment name */
                            {
                                char seg[5];
                                seg[0] = (char)sp[0]; seg[1] = (char)sp[1];
                                seg[2] = (char)sp[2]; seg[3] = (char)sp[3];
                                seg[4] = 0;
                                a_strcpy(fpath, sizeof(fpath), seg);
                                {
                                    char full[AML_PATH_MAX];
                                    path_join(scope, fpath, full);
                                    p = parse_pkg_length(ctx, p, pkg_end, &blen);
                                    if (ctx->error) break;
                                    idx = ensure_obj(AML_OBJ_FIELD, full);
                                    if (idx < 0) { ctx->error = 1; break; }
                                    g_objs[idx].offset = bit_off;
                                    g_objs[idx].bit_len = blen > 64u ? 64u : blen;
                                    g_objs[idx].width = field_flags & 0x0Fu;
                                    a_strcpy(g_objs[idx].aux, sizeof(g_objs[idx].aux), region_path);
                                    bit_off += blen;
                                }
                            }
                        }
                    }
                }
                p = pkg_end;
                continue;
            }
            if (ext == 0x88) { /* DataRegion */
                aml_name_t nm;
                if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
                p = skip_n(ctx, p, end, 3);
                continue;
            }
            ctx->error = 1;
            break;
        }
        if (op == 0x06) { /* Alias */
            aml_name_t src, dst;
            char srcp[AML_PATH_MAX], dstp[AML_PATH_MAX];
            int idx;
            p++;
            if (!parse_name(&p, end, &src) || !parse_name(&p, end, &dst)) {
                ctx->error = 1;
                break;
            }
            resolve_name(scope, &src, srcp);
            resolve_name(scope, &dst, dstp);
            idx = ensure_obj(AML_OBJ_ALIAS, dstp);
            if (idx < 0) { ctx->error = 1; break; }
            a_strcpy(g_objs[idx].aux, sizeof(g_objs[idx].aux), srcp);
            continue;
        }
        if (op == AML_OP_EXTERNAL) {
            aml_name_t nm;
            p++;
            if (!parse_name(&p, end, &nm)) { ctx->error = 1; break; }
            p = skip_n(ctx, p, end, 2);
            continue;
        }
        if (op == 0xA0 || op == 0xA1 || op == 0xA2) {
            p = skip_pkg(ctx, p + 1, end);
            continue;
        }
        if (op == 0x00 || op == 0xA3 || op == 0xFF) {
            p++;
            continue;
        }
        ctx->error = 1;
        break;
    }
    return p;
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */
void acpi_aml_reset(void)
{
    a_zero(g_objs, sizeof(g_objs));
    g_obj_count = 0;
    g_method_count = 0;
    g_load_error = 0;
    a_zero(g_arena, sizeof(g_arena));
    g_arena_used = 0;
    g_map_cache_count = 0;
    a_zero(g_map_cache, sizeof(g_map_cache));
}

int acpi_aml_load(const uint8_t *aml, uint32_t length)
{
    aml_ctx_t ctx;
    const uint8_t *end;
    if (!aml || length < 36)
        return -1;
    end = aml + length;
    a_zero(&ctx, sizeof(ctx));
    a_strcpy(ctx.scope, sizeof(ctx.scope), "\\");
    (void)load_termlist(&ctx, aml + 36, end, "\\", 0);
    if (ctx.error) {
        g_load_error = 1;
        return -1;
    }
    return 0;
}

int acpi_aml_load_error(void)
{
    return g_load_error;
}

unsigned acpi_aml_object_count(void)
{
    return g_obj_count;
}

unsigned acpi_aml_method_count(void)
{
    return g_method_count;
}

static int eval_object_index_top(int idx, aml_val_t *out)
{
    aml_ctx_t ctx;
    a_zero(&ctx, sizeof(ctx));
    a_strcpy(ctx.scope, sizeof(ctx.scope), "\\");
    val_init(out);
    if (idx < 0 || idx >= (int)g_obj_count)
        return -1;
    if (g_objs[idx].type == AML_OBJ_METHOD) {
        aml_val_t args[AML_MAX_ARGS];
        a_zero(args, sizeof(args));
        (void)eval_method(&ctx, &g_objs[idx], args, 0, out);
    } else {
        (void)eval_object_index(&ctx, idx, out);
    }
    return ctx.error ? -1 : 0;
}

static int eval_path_value(const char *path, aml_val_t *out)
{
    int idx;
    g_arena_used = 0;
    idx = find_obj_path(path);
    if (idx < 0)
        return -1;
    return eval_object_index_top(idx, out);
}

int acpi_aml_eval_sleep(int state, unsigned *typa, unsigned *typb)
{
    char path[32];
    char digit;
    aml_val_t v, a;
    int idx;
    if (!typa || !typb)
        return 0;
    if (state < 0 || state > 9)
        return 0;
    digit = (char)('0' + state);
    a_strcpy(path, sizeof(path), "\\_S");
    {
        uint32_t n = a_len(path);
        path[n++] = digit;
        path[n++] = '_';
        path[n] = 0;
    }
    g_arena_used = 0;
    idx = find_obj_path(path);
    if (idx < 0 || g_objs[idx].type == AML_OBJ_METHOD) {
        aml_ctx_t ctx;
        aml_name_t nm;
        a_zero(&ctx, sizeof(ctx));
        a_strcpy(ctx.scope, sizeof(ctx.scope), "\\");
        a_zero(&nm, sizeof(nm));
        a_strcpy(nm.raw, sizeof(nm.raw), path + 1);
        idx = lookup_name("\\", &nm);
    }
    if (idx < 0)
        return 0;
    if (eval_object_index_top(idx, &v) != 0)
        return 0;
    if (v.type != AML_VAL_PACKAGE || v.count < 2)
        return 0;
    a = v.items[0];
    *typa = (unsigned)(val_int(&a) & 7u);
    a = v.items[1];
    *typb = (unsigned)(val_int(&a) & 7u);
    return 1;
}

int acpi_aml_eval_int(const char *path, int64_t *value)
{
    aml_val_t v;
    if (!path || !value)
        return 0;
    if (eval_path_value(path, &v) != 0)
        return 0;
    *value = (int64_t)val_int(&v);
    return 1;
}

static int eisa_to_string(uint64_t id, char *out, uint32_t cap)
{
    uint32_t v = (uint32_t)id;
    uint32_t swapped = (v >> 24) | ((v >> 8) & 0x0000FF00u) |
                       ((v << 8) & 0x00FF0000u) | (v << 24);
    uint32_t vendor = swapped >> 16;
    uint32_t prod = swapped & 0xFFFFu;
    char c0 = (char)(((vendor >> 10) & 0x1F) + 0x40);
    char c1 = (char)(((vendor >> 5) & 0x1F) + 0x40);
    char c2 = (char)((vendor & 0x1F) + 0x40);
    static const char hex[] = "0123456789ABCDEF";
    if (cap < 9)
        return 0;
    out[0] = c0; out[1] = c1; out[2] = c2;
    out[3] = hex[(prod >> 12) & 0xFu];
    out[4] = hex[(prod >> 8) & 0xFu];
    out[5] = hex[(prod >> 4) & 0xFu];
    out[6] = hex[prod & 0xFu];
    out[7] = 0;
    return 1;
}

static int hid_matches(const aml_val_t *v, const char *hid)
{
    char buf[16];
    if (v->type == AML_VAL_STRING) {
        if (val_is_string(v, hid))
            return 1;
    } else if (v->type == AML_VAL_INT) {
        if (eisa_to_string(v->integer, buf, sizeof(buf)) &&
            a_streq(buf, hid))
            return 1;
    }
    return 0;
}

static int find_device_by_hid(const char *hid, char *path_out, uint32_t cap)
{
    unsigned i;
    for (i = 0; i < g_obj_count; i++) {
        char hpath[AML_PATH_MAX];
        if (!g_objs[i].used || g_objs[i].type != AML_OBJ_DEVICE)
            continue;
        if (a_len(g_objs[i].path) + 6 >= sizeof(hpath))
            continue;
        a_strcpy(hpath, sizeof(hpath), g_objs[i].path);
        {
            uint32_t n = a_len(hpath);
            hpath[n++] = '.';
            a_strcpy(hpath + n, sizeof(hpath) - n, "_HID");
        }
        {
            aml_val_t v;
            if (eval_path_value(hpath, &v) == 0 && hid_matches(&v, hid)) {
                a_strcpy(path_out, cap, g_objs[i].path);
                return 1;
            }
        }
    }
    return 0;
}

static void path_add_child(const char *base, const char *child, char *out)
{
    uint32_t n = a_len(base);
    a_strcpy(out, AML_PATH_MAX, base);
    if (n + 1 < AML_PATH_MAX) {
        out[n++] = '.';
        out[n] = 0;
        a_strcpy(out + n, AML_PATH_MAX - n, child);
    }
}

int acpi_aml_eval_lid(int *lid)
{
    char dev[AML_PATH_MAX], path[AML_PATH_MAX];
    aml_val_t v;
    if (!lid)
        return 0;
    if (!find_device_by_hid("PNP0C0D", dev, sizeof(dev)))
        return 0;
    path_add_child(dev, "_LID", path);
    if (eval_path_value(path, &v) != 0)
        return 0;
    *lid = val_truth(&v) ? 1 : 0;
    return 1;
}

int acpi_aml_eval_battery(int *present, int *state, int *percent,
                          int *remaining)
{
    char dev[AML_PATH_MAX], path[AML_PATH_MAX];
    aml_val_t v, bst, bif;
    if (present) *present = 0;
    if (state) *state = 0;
    if (percent) *percent = 0;
    if (remaining) *remaining = 0;
    if (!find_device_by_hid("PNP0C0A", dev, sizeof(dev)))
        return 0;
    if (present) *present = 1;
    path_add_child(dev, "_STA", path);
    if (eval_path_value(path, &v) == 0) {
        if (present) *present = (val_int(&v) & 1u) ? 1 : 0;
    }
    path_add_child(dev, "_BST", path);
    if (eval_path_value(path, &bst) == 0 && bst.type == AML_VAL_PACKAGE &&
        bst.count >= 4) {
        int st = (int)val_int(&bst.items[0]);
        int rem = (int)val_int(&bst.items[2]);
        int pct = 0;
        if (state) *state = st;
        if (remaining) *remaining = rem;
        path_add_child(dev, "_BIF", path);
        if (eval_path_value(path, &bif) == 0 &&
            bif.type == AML_VAL_PACKAGE && bif.count >= 3) {
            int full = (int)val_int(&bif.items[2]);
            if (full > 0)
                pct = (rem * 100) / full;
            if (pct > 100) pct = 100;
        } else {
            path_add_child(dev, "_BIX", path);
            if (eval_path_value(path, &bif) == 0 &&
                bif.type == AML_VAL_PACKAGE && bif.count >= 3) {
                int full = (int)val_int(&bif.items[2]);
                if (full > 0)
                    pct = (rem * 100) / full;
                if (pct > 100) pct = 100;
            }
        }
        if (percent) *percent = pct;
    }
    return 1;
}

int acpi_aml_eval_thermal(int *temp_c)
{
    unsigned i;
    if (!temp_c)
        return 0;
    for (i = 0; i < g_obj_count; i++) {
        char path[AML_PATH_MAX];
        aml_val_t v;
        if (!g_objs[i].used || g_objs[i].type != AML_OBJ_THERMAL)
            continue;
        path_add_child(g_objs[i].path, "_TMP", path);
        if (eval_path_value(path, &v) == 0) {
            int deci_k = (int)val_int(&v);
            if (deci_k > 0) {
                *temp_c = (deci_k - 2731) / 10;
                return 1;
            }
        }
    }
    return 0;
}
