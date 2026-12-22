#include <string.h>
/* meteoritd_core.c — платформо-независимое ядро композитора meteoritd. */

#include "meteoritd.h"

void md_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static int32_t md_min_i32(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t md_max_i32(int32_t a, int32_t b) { return a > b ? a : b; }

static void md_copy_str(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int md_rect_empty(const md_rect_t *r)
{
    return !r || r->w == 0 || r->h == 0;
}

static int md_rect_intersect(const md_rect_t *a, const md_rect_t *b,
                             md_rect_t *out)
{
    int32_t x0, y0, x1, y1;
    if (!a || !b || !out || md_rect_empty(a) || md_rect_empty(b))
        return 0;
    x0 = md_max_i32(a->x, b->x);
    y0 = md_max_i32(a->y, b->y);
    x1 = md_min_i32(a->x + (int32_t)a->w, b->x + (int32_t)b->w);
    y1 = md_min_i32(a->y + (int32_t)a->h, b->y + (int32_t)b->h);
    if (x1 <= x0 || y1 <= y0)
        return 0;
    out->x = x0;
    out->y = y0;
    out->w = (uint32_t)(x1 - x0);
    out->h = (uint32_t)(y1 - y0);
    return 1;
}

static int md_rect_touch(const md_rect_t *a, const md_rect_t *b)
{
    if (!a || !b || md_rect_empty(a) || md_rect_empty(b))
        return 0;
    return !(a->x + (int32_t)a->w < b->x ||
             b->x + (int32_t)b->w < a->x ||
             a->y + (int32_t)a->h < b->y ||
             b->y + (int32_t)b->h < a->y);
}

static void md_rect_union(const md_rect_t *a, const md_rect_t *b,
                          md_rect_t *out)
{
    int32_t x0 = md_min_i32(a->x, b->x);
    int32_t y0 = md_min_i32(a->y, b->y);
    int32_t x1 = md_max_i32(a->x + (int32_t)a->w, b->x + (int32_t)b->w);
    int32_t y1 = md_max_i32(a->y + (int32_t)a->h, b->y + (int32_t)b->h);
    out->x = x0;
    out->y = y0;
    out->w = (uint32_t)(x1 - x0);
    out->h = (uint32_t)(y1 - y0);
}

static md_surface_t *md_surface_find(md_compositor_t *c, uint32_t id)
{
    uint32_t i;
    if (!c || id == 0u)
        return 0;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        if (c->surfaces[i].used && c->surfaces[i].id == id)
            return &c->surfaces[i];
    }
    return 0;
}

static const md_surface_t *md_surface_find_const(const md_compositor_t *c,
                                                 uint32_t id)
{
    uint32_t i;
    if (!c || id == 0u)
        return 0;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        if (c->surfaces[i].used && c->surfaces[i].id == id)
            return &c->surfaces[i];
    }
    return 0;
}

static int md_order_index(const md_compositor_t *c, uint32_t id)
{
    uint32_t i;
    if (!c)
        return -1;
    for (i = 0; i < c->order_count; i++) {
        if (c->order[i] == id)
            return (int)i;
    }
    return -1;
}

static void md_order_remove(md_compositor_t *c, uint32_t id)
{
    int idx = md_order_index(c, id);
    uint32_t i;
    if (idx < 0)
        return;
    for (i = (uint32_t)idx; i + 1u < c->order_count; i++)
        c->order[i] = c->order[i + 1u];
    c->order_count--;
}

static int md_order_insert_at(md_compositor_t *c, uint32_t id, uint32_t pos)
{
    uint32_t i;
    if (!c || c->order_count >= MD_MAX_SURFACES)
        return MD_ERR_NO_RESOURCES;
    if (pos > c->order_count)
        pos = c->order_count;
    for (i = c->order_count; i > pos; i--)
        c->order[i] = c->order[i - 1u];
    c->order[pos] = id;
    c->order_count++;
    return MD_OK;
}

static md_rect_t md_surface_rect(const md_surface_t *s)
{
    md_rect_t r;
    r.x = s->x;
    r.y = s->y;
    r.w = s->width;
    r.h = s->height;
    return r;
}

static void md_surface_clip_rect(const md_surface_t *s, md_rect_t *r)
{
    md_rect_t sr = md_surface_rect(s);
    if (!md_rect_intersect(r, &sr, r))
        r->w = r->h = 0;
}

/* --- Инициализация ----------------------------------------------------- */

void md_init(md_compositor_t *c, uint32_t width, uint32_t height,
             uint32_t pitch, uint32_t format, void *fb)
{
    if (!c)
        return;
    md_zero(c, (uint32_t)sizeof(*c));
    c->width = width;
    c->height = height;
    c->pitch = pitch ? pitch : width * 4u;
    c->format = format;
    c->fb = fb;
    c->background = 0x00101820u;
    c->generation = 1u;
    c->next_surface_id = 1u;
    c->next_fence_id = 1u;
    c->damage_full = 1;
    md_cursor_init(&c->cursor);
    c->cursor.visible = 0;
    if (width && height) {
        c->pointer_x = (int32_t)(width / 2u);
        c->pointer_y = (int32_t)(height / 2u);
        c->cursor.x = c->pointer_x;
        c->cursor.y = c->pointer_y;
    }
}

void md_set_background(md_compositor_t *c, uint32_t color)
{
    if (!c)
        return;
    c->background = color;
    c->damage_full = 1;
    c->damage_serial++;
}

void md_set_output(md_compositor_t *c, uint32_t width, uint32_t height,
                   uint32_t pitch, uint32_t format, void *fb)
{
    if (!c)
        return;
    c->width = width;
    c->height = height;
    c->pitch = pitch ? pitch : width * 4u;
    c->format = format;
    c->fb = fb;
    c->damage_full = 1;
    c->damage_serial++;
}

void md_set_target(md_compositor_t *c, void *fb, uint32_t pitch,
                   uint32_t format)
{
    if (!c)
        return;
    c->fb = fb;
    if (pitch)
        c->pitch = pitch;
    c->format = format;
}

uint32_t md_generation(const md_compositor_t *c)
{
    return c ? c->generation : 0u;
}

void md_set_generation(md_compositor_t *c, uint32_t generation)
{
    if (!c)
        return;
    c->generation = generation ? generation : 1u;
}

void md_advance_generation(md_compositor_t *c)
{
    uint32_t i;
    if (!c)
        return;
    c->generation++;
    if (c->generation == 0u)
        c->generation = 1u;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        if (!c->surfaces[i].used)
            continue;
        c->surfaces[i].used = 0;
        c->surfaces[i].generation = c->generation;
    }
    c->signaled_fence_count = 0;
    c->order_count = 0;
    c->focus_surface = 0;
    c->grab_surface = 0;
    c->buttons = 0;
    c->damage_full = 1;
    c->damage_serial++;
}

/* --- Damage ------------------------------------------------------------ */

static void md_damage_clear_internal(md_compositor_t *c)
{
    c->damage_count = 0;
    c->damage_full = 0;
}

void md_damage_reset(md_compositor_t *c)
{
    if (!c)
        return;
    md_damage_clear_internal(c);
}

int md_damage_add(md_compositor_t *c, md_rect_t r)
{
    uint32_t i;
    if (!c)
        return MD_ERR_INVALID;
    if (c->width == 0 || c->height == 0)
        return MD_OK;
    /* Клип к экрану. */
    {
        md_rect_t screen = {0, 0, c->width, c->height};
        md_rect_t clipped;
        if (!md_rect_intersect(&r, &screen, &clipped))
            return MD_OK;
        r = clipped;
    }
    c->damage_serial++;
    if (c->damage_full)
        return MD_OK;
    for (i = 0; i < c->damage_count; i++) {
        if (md_rect_touch(&c->damage[i], &r)) {
            md_rect_union(&c->damage[i], &r, &c->damage[i]);
            /* Повторное объединение с остальными прямоугольниками. */
            {
                uint32_t j = 0;
                while (j < c->damage_count) {
                    if (j != i && md_rect_touch(&c->damage[i], &c->damage[j])) {
                        md_rect_t merged;
                        md_rect_union(&c->damage[i], &c->damage[j], &merged);
                        c->damage[i] = merged;
                        c->damage[j] = c->damage[c->damage_count - 1u];
                        c->damage_count--;
                        if (j < i)
                            i--;
                        j = 0;
                        continue;
                    }
                    j++;
                }
            }
            if (c->damage[i].w >= c->width && c->damage[i].h >= c->height) {
                c->damage[0] = (md_rect_t){0, 0, c->width, c->height};
                c->damage_count = 1;
                c->damage_full = 1;
            }
            return MD_OK;
        }
    }
    if (c->damage_count >= MD_MAX_DAMAGE) {
        c->damage[0] = (md_rect_t){0, 0, c->width, c->height};
        c->damage_count = 1;
        c->damage_full = 1;
        return MD_OK;
    }
    c->damage[c->damage_count++] = r;
    return MD_OK;
}

uint32_t md_damage_count(const md_compositor_t *c)
{
    if (!c)
        return 0;
    if (c->damage_full)
        return 1u;
    return c->damage_count;
}

int md_damage_full(const md_compositor_t *c)
{
    return c ? c->damage_full : 0;
}

int md_damage_get(const md_compositor_t *c, uint32_t index, md_rect_t *out)
{
    if (!c || !out)
        return MD_ERR_INVALID;
    if (c->damage_full) {
        if (index != 0u)
            return MD_ERR_NOT_FOUND;
        *out = (md_rect_t){0, 0, c->width, c->height};
        return MD_OK;
    }
    if (index >= c->damage_count)
        return MD_ERR_NOT_FOUND;
    *out = c->damage[index];
    return MD_OK;
}

int md_damage_union(md_compositor_t *c)
{
    uint32_t i, j;
    if (!c)
        return MD_ERR_INVALID;
    if (c->damage_count <= 1u)
        return MD_OK;
    i = 0u;
    while (i < c->damage_count) {
        int merged = 0;
        for (j = i + 1u; j < c->damage_count; j++) {
            if (md_rect_touch(&c->damage[i], &c->damage[j])) {
                md_rect_t u;
                md_rect_union(&c->damage[i], &c->damage[j], &u);
                c->damage[i] = u;
                c->damage[j] = c->damage[c->damage_count - 1u];
                c->damage_count--;
                merged = 1;
                break;
            }
        }
        if (!merged && i + 1u >= c->damage_count)
            break;
        if (!merged)
            i++;
    }
    return MD_OK;
}

/* --- Курсор ------------------------------------------------------------ */

void md_cursor_init(md_cursor_t *cur)
{
    static const char *const rows[20] = {
        "X               ",
        "XX              ",
        "X.X             ",
        "X..X            ",
        "X...X           ",
        "X....X          ",
        "X.....X         ",
        "X......X        ",
        "X.......X       ",
        "X........X      ",
        "X.........X     ",
        "X..........X    ",
        "X...........X   ",
        "X............X  ",
        "X.....XXXXXXX   ",
        "X..X..X         ",
        "X.X X..X        ",
        "XX  X..X        ",
        "X    X..X       ",
        "     XXXX       "
    };
    uint32_t y, x;
    if (!cur)
        return;
    md_zero(cur, (uint32_t)sizeof(*cur));
    cur->width = 16u;
    cur->height = 20u;
    cur->color = 0x00F2F2F2u;
    cur->outline = 0x00000000u;
    for (y = 0; y < 20u; y++) {
        for (x = 0; x < 16u; x++) {
            char ch = rows[y][x];
            cur->bitmap[y][x] = (ch == 'X') ? 1u :
                                (ch == '.') ? 2u : 0u;
        }
    }
}

void md_cursor_rect(const md_cursor_t *cur, md_rect_t *out)
{
    if (!cur || !out) {
        if (out)
            *out = (md_rect_t){0, 0, 0, 0};
        return;
    }
    out->x = cur->x;
    out->y = cur->y;
    out->w = cur->width;
    out->h = cur->height;
}

void md_cursor_set_visible(md_compositor_t *c, int visible)
{
    md_rect_t r;
    if (!c)
        return;
    visible = visible ? 1 : 0;
    if (c->cursor.visible == visible)
        return;
    if (c->cursor.visible) {
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
    c->cursor.visible = visible;
    if (c->cursor.visible) {
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
}

void md_cursor_set_position(md_compositor_t *c, int32_t x, int32_t y)
{
    md_rect_t oldr, newr;
    if (!c)
        return;
    if (c->cursor.visible) {
        md_cursor_rect(&c->cursor, &oldr);
        md_damage_add(c, oldr);
    }
    c->cursor.x = x;
    c->cursor.y = y;
    c->pointer_x = x;
    c->pointer_y = y;
    if (c->cursor.visible) {
        md_cursor_rect(&c->cursor, &newr);
        md_damage_add(c, newr);
    }
}

void md_cursor_set_shape(md_compositor_t *c, uint32_t shape)
{
    if (!c)
        return;
    c->cursor.shape = shape;
    if (c->cursor.visible) {
        md_rect_t r;
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
}

/* --- Поверхности ------------------------------------------------------- */

int md_surface_create(md_compositor_t *c, int32_t owner_pid,
                      uint32_t width, uint32_t height, uint32_t flags,
                      uint32_t format, uint32_t *id_out)
{
    uint32_t i;
    int st;
    md_surface_t *s = 0;
    if (!c || !id_out || owner_pid <= 0 || width == 0u || height == 0u ||
        width > 8192u || height > 4320u || format > MD_FMT_ARGB ||
        (flags & ~(MD_SURF_FOCUSABLE | MD_SURF_FULLSCREEN |
                   MD_SURF_DECORATED)))
        return MD_ERR_INVALID;
    {
        uint32_t owned = 0;
        for (i = 0; i < MD_MAX_SURFACES; i++) {
            if (!c->surfaces[i].used && !s)
                s = &c->surfaces[i];
            if (c->surfaces[i].used && c->surfaces[i].owner_pid == owner_pid)
                owned++;
        }
        if (owned >= MD_MAX_SURFACES_PER_CLIENT)
            return MD_ERR_NO_RESOURCES;
    }
    if (!s)
        return MD_ERR_NO_RESOURCES;
    if (c->order_count >= MD_MAX_SURFACES)
        return MD_ERR_NO_RESOURCES;
    md_zero(s, (uint32_t)sizeof(*s));
    s->used = 1;
    s->id = c->next_surface_id++;
    if (s->id == 0u)
        s->id = c->next_surface_id++;
    s->owner_pid = owner_pid;
    s->generation = c->generation;
    s->width = width;
    s->height = height;
    s->flags = flags;
    s->rights = MD_RIGHT_ALL;
    s->visible = 1;
    s->minimized = 0;
    s->z = (int32_t)c->order_count;
    s->current_buffer = (uint32_t)-1;
    s->display_seq = 0;
    s->last_commit_seq = 0;
    st = md_order_insert_at(c, s->id, c->order_count);
    if (st != MD_OK) {
        md_zero(s, (uint32_t)sizeof(*s));
        return st;
    }
    if (id_out)
        *id_out = s->id;
    {
        md_rect_t r = md_surface_rect(s);
        md_damage_add(c, r);
    }
    return MD_OK;
}

int md_surface_destroy(md_compositor_t *c, uint32_t id)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t r;
    if (!s)
        return MD_ERR_NOT_FOUND;
    r = md_surface_rect(s);
    if (s->visible && !s->minimized)
        md_damage_add(c, r);
    md_order_remove(c, id);
    if (c->focus_surface == id)
        c->focus_surface = 0;
    if (c->grab_surface == id)
        c->grab_surface = 0;
    md_zero(s, (uint32_t)sizeof(*s));
    return MD_OK;
}

int md_surface_exists(const md_compositor_t *c, uint32_t id)
{
    return md_surface_find_const(c, id) ? 1 : 0;
}

md_surface_t *md_surface_get(md_compositor_t *c, uint32_t id)
{
    return md_surface_find(c, id);
}

const md_surface_t *md_surface_get_const(const md_compositor_t *c, uint32_t id)
{
    return md_surface_find_const(c, id);
}

int md_surface_move(md_compositor_t *c, uint32_t id, int32_t x, int32_t y)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t oldr, newr;
    if (!s)
        return MD_ERR_NOT_FOUND;
    if (s->x == x && s->y == y)
        return MD_OK;
    oldr = md_surface_rect(s);
    s->x = x;
    s->y = y;
    newr = md_surface_rect(s);
    if (s->visible && !s->minimized) {
        md_damage_add(c, oldr);
        md_damage_add(c, newr);
    }
    return MD_OK;
}

int md_surface_resize(md_compositor_t *c, uint32_t id, uint32_t w, uint32_t h)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t oldr, newr;
    if (!s)
        return MD_ERR_NOT_FOUND;
    if (w == 0 || h == 0 || w > 4096u || h > 2160u)
        return MD_ERR_INVALID;
    if (s->width == w && s->height == h)
        return MD_OK;
    oldr = md_surface_rect(s);
    if (s->visible && !s->minimized)
        md_damage_add(c, oldr);
    s->width = w;
    s->height = h;
    /* Старые буферы имеют прежний размер/pitch; до следующего ATTACH_MEM
     * поверхность не должна читать их по новой геометрии. */
    md_zero(s->buffers, (uint32_t)sizeof(s->buffers));
    s->buffer_count = 0u;
    s->current_buffer = (uint32_t)-1;
    s->pending_count = 0u;
    s->display_seq = 0u;
    s->acquire_fence_id = 0u;
    s->release_fence_id = 0u;
    s->release_seq = 0u;
    s->frame_callback_count = 0u;
    newr = md_surface_rect(s);
    if (s->visible && !s->minimized)
        md_damage_add(c, newr);
    return MD_OK;
}

int md_surface_minimize(md_compositor_t *c, uint32_t id, int minimized)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t r;
    if (!s)
        return MD_ERR_NOT_FOUND;
    minimized = minimized ? 1 : 0;
    if (s->minimized == minimized)
        return MD_OK;
    r = md_surface_rect(s);
    if (s->visible)
        md_damage_add(c, r);
    s->minimized = minimized;
    if (minimized) {
        if (c->focus_surface == id)
            c->focus_surface = 0;
        if (c->grab_surface == id)
            c->grab_surface = 0;
    } else if (s->visible) {
        md_damage_add(c, r);
    }
    return MD_OK;
}

int md_surface_set_visible(md_compositor_t *c, uint32_t id, int visible)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t r;
    if (!s)
        return MD_ERR_NOT_FOUND;
    visible = visible ? 1 : 0;
    if (s->visible == visible)
        return MD_OK;
    r = md_surface_rect(s);
    if (s->minimized == 0)
        md_damage_add(c, r);
    s->visible = visible;
    if (visible && !s->minimized)
        md_damage_add(c, r);
    return MD_OK;
}

int md_surface_set_flags(md_compositor_t *c, uint32_t id, uint32_t flags)
{
    md_surface_t *s = md_surface_find(c, id);
    if (!s)
        return MD_ERR_NOT_FOUND;
    s->flags = flags;
    return MD_OK;
}

int md_surface_set_title(md_compositor_t *c, uint32_t id, const char *title)
{
    md_surface_t *s = md_surface_find(c, id);
    if (!s)
        return MD_ERR_NOT_FOUND;
    md_copy_str(s->title, (uint32_t)sizeof(s->title), title);
    return MD_OK;
}

const char *md_surface_title(const md_compositor_t *c, uint32_t id)
{
    const md_surface_t *s = md_surface_find_const(c, id);
    return s ? s->title : "";
}

int md_surface_raise(md_compositor_t *c, uint32_t id)
{
    int idx = md_order_index(c, id);
    uint32_t other;
    md_surface_t *s;
    if (idx < 0)
        return MD_ERR_NOT_FOUND;
    if ((uint32_t)idx + 1u >= c->order_count)
        return MD_OK;
    other = c->order[(uint32_t)idx + 1u];
    c->order[(uint32_t)idx] = other;
    c->order[(uint32_t)idx + 1u] = id;
    s = md_surface_find(c, id);
    if (s && s->visible && !s->minimized)
        md_damage_add(c, md_surface_rect(s));
    return MD_OK;
}

int md_surface_lower(md_compositor_t *c, uint32_t id)
{
    int idx = md_order_index(c, id);
    uint32_t other;
    md_surface_t *s;
    if (idx <= 0)
        return idx < 0 ? MD_ERR_NOT_FOUND : MD_OK;
    other = c->order[(uint32_t)idx - 1u];
    c->order[(uint32_t)idx] = other;
    c->order[(uint32_t)idx - 1u] = id;
    s = md_surface_find(c, id);
    if (s && s->visible && !s->minimized)
        md_damage_add(c, md_surface_rect(s));
    {
        md_surface_t *o = md_surface_find(c, other);
        if (o && o->visible && !o->minimized)
            md_damage_add(c, md_surface_rect(o));
    }
    return MD_OK;
}

int md_surface_raise_to_top(md_compositor_t *c, uint32_t id)
{
    while (md_order_index(c, id) >= 0 &&
           (uint32_t)md_order_index(c, id) + 1u < c->order_count)
        if (md_surface_raise(c, id) != MD_OK)
            break;
    return md_surface_exists(c, id) ? MD_OK : MD_ERR_NOT_FOUND;
}

int md_surface_lower_to_bottom(md_compositor_t *c, uint32_t id)
{
    while (md_order_index(c, id) > 0)
        if (md_surface_lower(c, id) != MD_OK)
            break;
    return md_surface_exists(c, id) ? MD_OK : MD_ERR_NOT_FOUND;
}

int md_surface_place_above(md_compositor_t *c, uint32_t id, uint32_t ref)
{
    int ridx;
    md_surface_t *s;
    if (!md_surface_exists(c, id) || !md_surface_exists(c, ref) ||
        id == ref)
        return MD_ERR_NOT_FOUND;
    md_order_remove(c, id);
    ridx = md_order_index(c, ref);
    if (ridx < 0)
        return MD_ERR_NOT_FOUND;
    (void)md_order_insert_at(c, id, (uint32_t)ridx + 1u);
    s = md_surface_find(c, id);
    if (s && s->visible && !s->minimized)
        md_damage_add(c, md_surface_rect(s));
    return MD_OK;
}

int md_surface_place_below(md_compositor_t *c, uint32_t id, uint32_t ref)
{
    int ridx;
    md_surface_t *s;
    if (!md_surface_exists(c, id) || !md_surface_exists(c, ref) ||
        id == ref)
        return MD_ERR_NOT_FOUND;
    md_order_remove(c, id);
    ridx = md_order_index(c, ref);
    if (ridx < 0)
        return MD_ERR_NOT_FOUND;
    (void)md_order_insert_at(c, id, (uint32_t)ridx);
    s = md_surface_find(c, id);
    if (s && s->visible && !s->minimized)
        md_damage_add(c, md_surface_rect(s));
    return MD_OK;
}

uint32_t md_surface_z(const md_compositor_t *c, uint32_t id)
{
    int idx = md_order_index(c, id);
    return idx < 0 ? 0u : (uint32_t)idx;
}

int md_focus(md_compositor_t *c, uint32_t id)
{
    uint32_t i;
    md_surface_t *s;
    if (!c)
        return MD_ERR_INVALID;
    if (id != 0u && !(s = md_surface_find(c, id)))
        return MD_ERR_NOT_FOUND;
    for (i = 0; i < MD_MAX_SURFACES; i++)
        c->surfaces[i].focus = 0;
    c->focus_surface = id;
    s = md_surface_find(c, id);
    if (s) {
        s->focus = 1;
        if (s->visible && !s->minimized)
            md_damage_add(c, md_surface_rect(s));
    }
    return MD_OK;
}

uint32_t md_focused(const md_compositor_t *c)
{
    return c ? c->focus_surface : 0u;
}

uint32_t md_surface_at(const md_compositor_t *c, int32_t x, int32_t y)
{
    int i;
    if (!c)
        return 0u;
    for (i = (int)c->order_count - 1; i >= 0; i--) {
        const md_surface_t *s = md_surface_find_const(c, c->order[i]);
        if (!s || !s->visible || s->minimized)
            continue;
        if (x >= s->x && y >= s->y &&
            (uint32_t)(x - s->x) < s->width &&
            (uint32_t)(y - s->y) < s->height)
            return s->id;
    }
    return 0u;
}

/* --- Буферы и коммиты -------------------------------------------------- */

uint32_t md_next_fence_id(md_compositor_t *c)
{
    uint32_t id;
    if (!c)
        return 0u;
    id = c->next_fence_id++;
    if (id == 0u)
        id = c->next_fence_id++;
    return id;
}

void md_fence_signal(md_compositor_t *c, uint32_t fence_id)
{
    uint32_t i;
    if (!c || fence_id == 0u)
        return;
    for (i = 0u; i < c->signaled_fence_count; i++)
        if (c->signaled_fences[i] == fence_id)
            return;
    if (c->signaled_fence_count >= MD_MAX_FENCES) {
        for (i = 1u; i < MD_MAX_FENCES; i++)
            c->signaled_fences[i - 1u] = c->signaled_fences[i];
        c->signaled_fence_count = MD_MAX_FENCES - 1u;
    }
    c->signaled_fences[c->signaled_fence_count++] = fence_id;
}

int md_fence_signaled(const md_compositor_t *c, uint32_t fence_id)
{
    uint32_t i;
    if (!c)
        return 0;
    if (fence_id == 0u)
        return 1;
    for (i = 0u; i < c->signaled_fence_count; i++)
        if (c->signaled_fences[i] == fence_id)
            return 1;
    return 0;
}

int md_surface_request_frame(md_compositor_t *c, uint32_t id)
{
    md_surface_t *s = md_surface_find(c, id);
    if (!s)
        return MD_ERR_NOT_FOUND;
    if (s->frame_callback_count < 0x7FFFFFFFu)
        s->frame_callback_count++;
    return MD_OK;
}

uint32_t md_buffer_age(const md_compositor_t *c, uint32_t id,
                       uint32_t buffer_index)
{
    const md_surface_t *s = md_surface_find_const(c, id);
    if (!s || buffer_index >= s->buffer_count)
        return 0u;
    return s->buffers[buffer_index].age;
}

int md_surface_attach_buffer(md_compositor_t *c, uint32_t id,
                             const md_buffer_t *buf)
{
    md_surface_t *s = md_surface_find(c, id);
    uint32_t i;
    if (!s || !buf || !buf->pixels || buf->width == 0 || buf->height == 0 ||
        buf->pitch == 0)
        return MD_ERR_INVALID;
    for (i = 0; i < s->buffer_count; i++) {
        if ((buf->mem_id && s->buffers[i].mem_id == buf->mem_id) ||
            s->buffers[i].pixels == buf->pixels) {
            uint32_t keep = s->buffers[i].in_use;
            s->buffers[i] = *buf;
            s->buffers[i].in_use = keep;
            return (int)i;
        }
    }
    if (s->buffer_count >= MD_MAX_BUFFERS)
        return MD_ERR_QUEUE_FULL;
    s->buffers[s->buffer_count] = *buf;
    s->buffers[s->buffer_count].in_use = 0;
    s->buffer_count++;
    return (int)(s->buffer_count - 1u);
}

int md_surface_commit(md_compositor_t *c, uint32_t id, uint32_t commit_seq,
                      uint32_t acquire_fence_id, uint32_t buffer_index,
                      const md_rect_t *damage, uint32_t damage_count)
{
    md_surface_t *s = md_surface_find(c, id);
    uint32_t i;
    int first_frame;

    if (!c || !s)
        return MD_ERR_NOT_FOUND;
    if (commit_seq == 0u || commit_seq <= s->last_commit_seq)
        return MD_ERR_INVALID;
    if (buffer_index >= s->buffer_count ||
        !s->buffers[buffer_index].pixels)
        return MD_ERR_INVALID;
    if (damage_count > MD_MAX_DAMAGE)
        return MD_ERR_INVALID;
    if (s->generation != c->generation)
        return MD_ERR_STALE_GEN;
    if (acquire_fence_id != 0u &&
        !md_fence_signaled(c, acquire_fence_id)) {
        c->dropped_commits++;
        return MD_ERR_BUSY;
    }
    if (s->pending_count >= MD_MAX_PENDING) {
        /* Детерминированный backpressure: новый кадр не принимается,
         * пока очередь pending не освободится через compose. */
        c->dropped_commits++;
        return MD_ERR_QUEUE_FULL;
    }
    {
        uint32_t slot = s->pending_count;
        s->pending_buffer[slot] = buffer_index;
        s->pending_seq[slot] = commit_seq;
        s->pending_count++;
        s->pending_damage_count[slot] = 0u;
        s->buffers[buffer_index].commit_seq = commit_seq;
        s->buffers[buffer_index].acquire_fence_id = acquire_fence_id;
        s->buffers[buffer_index].in_use++;
        s->last_commit_seq = commit_seq;
        s->acquire_fence_id = acquire_fence_id;

        first_frame = (s->display_seq == 0u);
        {
            uint32_t n = damage_count;
            for (i = 0; i < n; i++) {
                md_rect_t sr;
                sr = damage[i];
                /* damage задаётся в локальных координатах поверхности. */
                sr.x += s->x;
                sr.y += s->y;
                if (sr.w == 0 || sr.h == 0)
                    continue;
                md_surface_clip_rect(s, &sr);
                if (md_rect_empty(&sr))
                    continue;
                if (s->pending_damage_count[slot] < MD_MAX_DAMAGE)
                    s->pending_damage[slot]
                        [s->pending_damage_count[slot]++] = sr;
            }
        }
        /* Полный кадр только для первого кадра (в т.ч. после resize) или
         * явного COMмита без damage; частичный damage сохраняется как есть
         * и попадёт в композит в md_apply_pending_commits(). */
        if (first_frame || damage_count == 0u) {
            md_rect_t full = md_surface_rect(s);
            md_surface_clip_rect(s, &full);
            if (!md_rect_empty(&full)) {
                s->pending_damage_count[slot] = 1u;
                s->pending_damage[slot][0] = full;
            }
        }
    }
    return MD_OK;
}

int md_frame_done(md_compositor_t *c, uint32_t id, uint32_t commit_seq,
                  uint32_t *release_fence_out)
{
    md_surface_t *s = md_surface_find(c, id);
    uint32_t fence;
    if (!s)
        return MD_ERR_NOT_FOUND;
    if (commit_seq == 0u)
        commit_seq = s->display_seq;
    fence = md_next_fence_id(c);
    s->release_fence_id = fence;
    s->release_seq = commit_seq;
    if (s->current_buffer < s->buffer_count &&
        s->buffers[s->current_buffer].commit_seq == commit_seq) {
        s->buffers[s->current_buffer].release_fence_id = fence;
        if (s->buffers[s->current_buffer].in_use > 0)
            s->buffers[s->current_buffer].in_use--;
    }
    if (release_fence_out)
        *release_fence_out = fence;
    return MD_OK;
}

uint32_t md_dropped_commits(const md_compositor_t *c)
{
    return c ? c->dropped_commits : 0u;
}

uint32_t md_dropped_events(const md_compositor_t *c)
{
    return c ? c->dropped_events : 0u;
}

uint32_t md_evicted_surfaces(const md_compositor_t *c)
{
    return c ? c->evicted_surfaces : 0u;
}

int md_process_exit_ex(md_compositor_t *c, int32_t pid, uint32_t *lost_ids,
                       uint32_t max_lost, uint32_t *lost_count)
{
    uint32_t i;
    int removed = 0;
    uint32_t n = 0;
    if (!c || pid <= 0) {
        if (lost_count)
            *lost_count = 0;
        return 0;
    }
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        md_surface_t *s = &c->surfaces[i];
        uint32_t sid;
        if (!s->used || s->owner_pid != pid)
            continue;
        sid = s->id;
        if (md_surface_destroy(c, sid) == MD_OK) {
            if (lost_ids && n < max_lost)
                lost_ids[n++] = sid;
            removed++;
            c->evicted_surfaces++;
        }
    }
    if (lost_count)
        *lost_count = n;
    return removed;
}

int md_process_exit(md_compositor_t *c, int32_t pid)
{
    return md_process_exit_ex(c, pid, 0, 0, 0);
}

/* --- Композитинг ------------------------------------------------------- */

static uint32_t md_fb_read(const md_buffer_t *b, uint32_t x, uint32_t y)
{
    const uint8_t *row = (const uint8_t *)b->pixels + (uint64_t)y * b->pitch;
    const uint8_t *p = row + (uint64_t)x * 4u;
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    if (b->format == MD_FMT_RGB) {
        /* Храним 0xAARRGGBB в памяти как B,G,R,A (little endian). */
        return v;
    }
    if (b->format == MD_FMT_BGR) {
        uint32_t a = (v >> 24) & 0xFFu;
        uint32_t r = v & 0xFFu;
        uint32_t g = (v >> 8) & 0xFFu;
        uint32_t bl = (v >> 16) & 0xFFu;
        return (a << 24) | (r << 16) | (g << 8) | bl;
    }
    return v;
}

static void md_fb_write(void *fb, uint32_t pitch, uint32_t format,
                        int32_t x, int32_t y, uint32_t argb)
{
    uint8_t *row;
    uint8_t *p;
    uint32_t r = (argb >> 16) & 0xFFu;
    uint32_t g = (argb >> 8) & 0xFFu;
    uint32_t b = argb & 0xFFu;
    if (!fb || x < 0 || y < 0)
        return;
    row = (uint8_t *)fb + (uint64_t)y * pitch;
    p = row + (uint64_t)x * 4u;
    if (format == MD_FMT_BGR) {
        p[0] = (uint8_t)r;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)b;
        p[3] = 0xFFu;
    } else {
        p[0] = (uint8_t)b;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)r;
        p[3] = 0xFFu;
    }
}

static uint32_t md_fb_read_out(const void *fb, uint32_t pitch, uint32_t format,
                               int32_t x, int32_t y)
{
    const uint8_t *row = (const uint8_t *)fb + (uint64_t)y * pitch;
    const uint8_t *p = row + (uint64_t)x * 4u;
    uint32_t c0 = p[0], c1 = p[1], c2 = p[2], c3 = p[3];
    if (format == MD_FMT_BGR)
        return (c3 << 24) | (c0 << 16) | (c1 << 8) | c2;
    return (c3 << 24) | (c2 << 16) | (c1 << 8) | c0;
}

static uint32_t md_blend(uint32_t dst, uint32_t src)
{
    uint32_t a = (src >> 24) & 0xFFu;
    uint32_t r, g, b, dr, dg, db;
    if (a == 0u)
        return dst;
    if (a == 255u)
        return src;
    dr = (dst >> 16) & 0xFFu;
    dg = (dst >> 8) & 0xFFu;
    db = dst & 0xFFu;
    r = ((src >> 16) & 0xFFu) * a + dr * (255u - a);
    g = ((src >> 8) & 0xFFu) * a + dg * (255u - a);
    b = (src & 0xFFu) * a + db * (255u - a);
    return 0xFF000000u | ((r / 255u) << 16) | ((g / 255u) << 8) |
           (b / 255u);
}

static void md_draw_surface(md_compositor_t *c, const md_surface_t *s,
                            md_rect_t clip)
{
    const md_buffer_t *b;
    md_rect_t sr;
    int32_t x0, y0, x1, y1;

    if (!s->visible || s->minimized || s->current_buffer >= s->buffer_count)
        return;
    b = &s->buffers[s->current_buffer];
    if (!b->pixels || b->width == 0 || b->height == 0)
        return;
    sr = md_surface_rect(s);
    if (!md_rect_intersect(&sr, &clip, &sr))
        return;
    x0 = sr.x;
    y0 = sr.y;
    x1 = sr.x + (int32_t)sr.w;
    y1 = sr.y + (int32_t)sr.h;
    if (b->width == s->width && b->height == s->height &&
        (b->format == MD_FMT_RGB || b->format == MD_FMT_BGR) &&
        ((b->format == MD_FMT_RGB && c->format != MD_FMT_BGR) ||
         (b->format == MD_FMT_BGR && c->format == MD_FMT_BGR))) {
        uint32_t lx = (uint32_t)(x0 - s->x);
        uint32_t ly = (uint32_t)(y0 - s->y);
        uint32_t count = sr.w;
        uint32_t row;
        for (row = 0; row < sr.h; row++) {
            const uint32_t *src = (const uint32_t *)
                ((const uint8_t *)b->pixels +
                 (uint64_t)(ly + row) * b->pitch) + lx;
            uint32_t *dst = (uint32_t *)
                ((uint8_t *)c->fb +
                 (uint64_t)(y0 + row) * c->pitch) + (uint32_t)x0;
            uint32_t i = 0;
            if ((((unsigned long long)src) & 7ull) == 0ull &&
                ((((unsigned long long)dst) & 7ull) == 0ull)) {
                const unsigned long long *s64 =
                    (const unsigned long long *)src;
                unsigned long long *d64 = (unsigned long long *)dst;
                for (; i + 1u < count; i += 2u)
                    d64[i >> 1] = s64[i >> 1] |
                                  0xFF000000FF000000ull;
            }
            for (; i < count; i++)
                dst[i] = src[i] | 0xFF000000u;
        }
        return;
    }
    for (int32_t y = y0; y < y1; y++) {
        for (int32_t x = x0; x < x1; x++) {
            uint32_t lx = (uint32_t)(x - s->x);
            uint32_t ly = (uint32_t)(y - s->y);
            uint32_t bx = (s->width == b->width) ? lx :
                          (uint32_t)(((uint64_t)lx * b->width) / s->width);
            uint32_t by = (s->height == b->height) ? ly :
                          (uint32_t)(((uint64_t)ly * b->height) / s->height);
            uint32_t src = md_fb_read(b, bx, by);
            uint32_t dst = md_fb_read_out(c->fb, c->pitch, c->format, x, y);
            /* RGB/BGR-буферы непрозрачные: старший байт может быть 0. */
            if (b->format != MD_FMT_ARGB || ((src >> 24) & 0xFFu) == 0u)
                src |= 0xFF000000u;
            uint32_t out = (b->format == MD_FMT_ARGB &&
                            ((src >> 24) & 0xFFu) != 0u) ?
                           md_blend(dst, src) : src;
            md_fb_write(c->fb, c->pitch, c->format, x, y, out);
        }
    }
}

static void md_draw_cursor(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t cr;
    int32_t x0, y0, x1, y1;
    if (!c->cursor.visible || !c->fb)
        return;
    md_cursor_rect(&c->cursor, &cr);
    if (!md_rect_intersect(&cr, &clip, &cr))
        return;
    x0 = cr.x;
    y0 = cr.y;
    x1 = cr.x + (int32_t)cr.w;
    y1 = cr.y + (int32_t)cr.h;
    for (int32_t y = y0; y < y1; y++) {
        for (int32_t x = x0; x < x1; x++) {
            uint32_t lx = (uint32_t)(x - c->cursor.x);
            uint32_t ly = (uint32_t)(y - c->cursor.y);
            uint8_t v;
            if (lx >= 16u || ly >= 20u)
                continue;
            v = c->cursor.bitmap[ly][lx];
            if (v == 1u)
                md_fb_write(c->fb, c->pitch, c->format, x, y,
                            c->cursor.color | 0xFF000000u);
            else if (v == 2u)
                md_fb_write(c->fb, c->pitch, c->format, x, y,
                            c->cursor.outline | 0xFF000000u);
        }
    }
}

static void md_draw_rect(md_compositor_t *c, md_rect_t r)
{
    uint32_t i, j;
    uint32_t start = 0u;
    int occluded = 0;
    md_rect_t screen = {0, 0, c->width, c->height};
    if (!c->fb || !md_rect_intersect(&r, &screen, &r))
        return;
    /* One-level occlusion: непрозрачное масштабированное 1:1 RGB/BGR-окно,
     * покрывающее весь damage rect, скрывает всё под собой. Начинаем
     * обход с него и не заливаем фон/нижние окна. */
    for (j = c->order_count; j > 0u; j--) {
        md_surface_t *s = md_surface_find(c, c->order[j - 1u]);
        if (!s || !s->visible || s->minimized ||
            s->current_buffer >= s->buffer_count)
            continue;
        if (s->buffers[s->current_buffer].width != s->width ||
            s->buffers[s->current_buffer].height != s->height)
            continue;
        if (s->buffers[s->current_buffer].format != MD_FMT_RGB &&
            s->buffers[s->current_buffer].format != MD_FMT_BGR)
            continue;
        if (s->x <= r.x && s->y <= r.y &&
            (int64_t)s->x + s->width >= (int64_t)r.x + r.w &&
            (int64_t)s->y + s->height >= (int64_t)r.y + r.h) {
            start = j - 1u;
            occluded = 1;
            break;
        }
    }
    if (!occluded) {
        uint32_t bg = c->background;
        uint32_t raw = (c->format == MD_FMT_BGR) ?
            (0xFF000000u | ((bg & 0xFFu) << 16) |
             (bg & 0xFF00u) | ((bg >> 16) & 0xFFu)) :
            (bg | 0xFF000000u);
        uint32_t count = r.w;
        uint32_t row;
        for (row = 0; row < r.h; row++) {
            uint32_t *dst = (uint32_t *)
                ((uint8_t *)c->fb +
                 (uint64_t)((uint32_t)r.y + row) * c->pitch) +
                (uint32_t)r.x;
            uint32_t i = 0;
            if ((((unsigned long long)dst) & 7ull) == 0ull) {
                unsigned long long pair =
                    (unsigned long long)raw |
                    ((unsigned long long)raw << 32);
                unsigned long long *d64 = (unsigned long long *)dst;
                for (; i + 1u < count; i += 2u)
                    d64[i >> 1] = pair;
            }
            for (; i < count; i++)
                dst[i] = raw;
        }
    }
    for (j = start; j < c->order_count; j++) {
        md_surface_t *s = md_surface_find(c, c->order[j]);
        if (s)
            md_draw_surface(c, s, r);
    }
    md_draw_cursor(c, r);
    (void)i;
}

uint32_t md_full_frame_fallbacks(const md_compositor_t *c)
{
    return c ? c->full_frame_fallbacks : 0u;
}

int md_apply_pending_commits(md_compositor_t *c)
{
    uint32_t i;
    int changed = 0;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        md_surface_t *s = &c->surfaces[i];
        if (!s->used || s->pending_count == 0u)
            continue;
        s->current_buffer = s->pending_buffer[0];
        s->display_seq = s->pending_seq[0];
        s->frames_presented++;
        {
            uint32_t b;
            for (b = 0u; b < s->buffer_count; b++) {
                if (b == s->current_buffer) {
                    s->buffers[b].age = 1u;
                } else if (s->buffers[b].age > 0u &&
                           s->buffers[b].age < 0xFFFFFFFFu) {
                    s->buffers[b].age++;
                }
            }
        }
        {
            uint32_t k;
            if (s->visible && !s->minimized) {
                for (k = 0u; k < s->pending_damage_count[0]; k++)
                    md_damage_add(c, s->pending_damage[0][k]);
            }
            for (k = 1u; k < s->pending_count; k++) {
                s->pending_buffer[k - 1u] = s->pending_buffer[k];
                s->pending_seq[k - 1u] = s->pending_seq[k];
                memcpy(s->pending_damage[k - 1u], s->pending_damage[k],
                       sizeof(s->pending_damage[k]));
                s->pending_damage_count[k - 1u] =
                    s->pending_damage_count[k];
            }
            s->pending_damage_count[s->pending_count - 1u] = 0u;
            s->pending_count--;
        }
        changed++;
    }
    return changed;
}

int md_compose_rect(md_compositor_t *c, md_rect_t rect)
{
    md_rect_t clipped;
    md_rect_t screen;
    if (!c || !c->fb)
        return MD_ERR_INVALID;
    screen = (md_rect_t){0, 0, c->width, c->height};
    if (!md_rect_intersect(&rect, &screen, &clipped))
        return MD_OK;
    md_draw_rect(c, clipped);
    c->last_compose_rects = 1u;
    c->last_compose_area = clipped.w * clipped.h;
    c->composed_rects++;
    c->composed_frames++;
    c->frame_seq++;
    return 1;
}

int md_compose(md_compositor_t *c)
{
    uint32_t i, n;
    if (!c || !c->fb)
        return MD_ERR_INVALID;
    if (c->damage_full) {
        md_rect_t full = {0, 0, c->width, c->height};
        md_draw_rect(c, full);
        c->last_compose_rects = 1u;
        c->last_compose_area = c->width * c->height;
        c->composed_rects += 1u;
        c->composed_frames++;
        c->frame_seq++;
        md_damage_clear_internal(c);
        return 1;
    }
    n = c->damage_count;
    if (n == 0u)
        return 0;
    {
        md_rect_t scr = {0, 0, c->width, c->height};
        uint32_t area = 0u;
        for (i = 0; i < n; i++) {
            md_rect_t cl;
            md_draw_rect(c, c->damage[i]);
            if (md_rect_intersect(&c->damage[i], &scr, &cl))
                area += cl.w * cl.h;
        }
        c->last_compose_area = area;
    }
    c->last_compose_rects = n;
    c->composed_rects += n;
    c->composed_frames++;
    c->frame_seq++;
    md_damage_clear_internal(c);
    return 1;
}

int md_modeset_prepare(md_compositor_t *c, uint32_t width, uint32_t height,
                       uint32_t pitch, uint32_t format, void *fb)
{
    if (!c || width == 0 || height == 0 || width > 4096u || height > 2160u ||
        !fb || format > MD_FMT_ARGB)
        return MD_ERR_INVALID;
    c->modeset_pending = 1;
    c->new_width = width;
    c->new_height = height;
    c->new_pitch = pitch ? pitch : width * 4u;
    c->new_format = format;
    c->new_fb = fb;
    return MD_OK;
}

int md_modeset_commit(md_compositor_t *c)
{
    if (!c || !c->modeset_pending || !c->new_fb)
        return MD_ERR_INVALID;
    c->width = c->new_width;
    c->height = c->new_height;
    c->pitch = c->new_pitch;
    c->format = c->new_format;
    c->fb = c->new_fb;
    c->modeset_pending = 0;
    c->new_fb = 0;
    c->damage_full = 1;
    c->damage_serial++;
    return MD_OK;
}

void md_modeset_release(md_compositor_t *c)
{
    if (!c)
        return;
    c->modeset_pending = 0;
    c->new_fb = 0;
    c->new_width = c->new_height = c->new_pitch = 0;
}

int md_modeset_pending(const md_compositor_t *c)
{
    return c ? c->modeset_pending : 0;
}

/* --- Ввод -------------------------------------------------------------- */

static uint32_t md_route_target(md_compositor_t *c)
{
    if (c->grab_surface && c->buttons)
        return c->grab_surface;
    return md_surface_at(c, c->pointer_x, c->pointer_y);
}

static void md_fill_input(md_compositor_t *c, md_input_event_t *ev,
                          uint32_t target, uint32_t type, uint32_t code,
                          int32_t value)
{
    md_surface_t *s;
    if (!ev)
        return;
    md_zero(ev, (uint32_t)sizeof(*ev));
    ev->target_surface_id = target;
    ev->type = type;
    ev->code = code;
    ev->value = value;
    ev->screen_x = c->pointer_x;
    ev->screen_y = c->pointer_y;
    ev->buttons = c->buttons;
    s = md_surface_find(c, target);
    if (s) {
        ev->local_x = c->pointer_x - s->x;
        ev->local_y = c->pointer_y - s->y;
    } else {
        ev->local_x = c->pointer_x;
        ev->local_y = c->pointer_y;
    }
    ev->ts_ns = (uint64_t)(c->frame_seq + 1u) * 16666667ull;
}

int md_pointer_move(md_compositor_t *c, int32_t x, int32_t y,
                    uint32_t buttons, md_input_event_t *ev)
{
    uint32_t target;
    int32_t dx, dy;
    if (!c)
        return MD_ERR_INVALID;
    dx = x - c->pointer_x;
    dy = y - c->pointer_y;
    c->buttons = buttons;
    /* Обновить позицию курсора (с damage старого и нового места). */
    if (c->cursor.visible)
        md_cursor_set_position(c, x, y);
    else {
        c->cursor.x = x;
        c->cursor.y = y;
        c->pointer_x = x;
        c->pointer_y = y;
    }
    (void)dy;
    target = md_route_target(c);
    md_fill_input(c, ev, target, MD_INPUT_REL, 0u, dx);
    return MD_OK;
}

int md_pointer_button(md_compositor_t *c, uint32_t button, int pressed,
                      md_input_event_t *ev)
{
    uint32_t target;
    uint32_t bit;
    if (!c)
        return MD_ERR_INVALID;
    bit = 1u << ((button > 0u ? button - 1u : 0u) & 15u);
    if (pressed) {
        target = c->grab_surface ? c->grab_surface :
                 md_surface_at(c, c->pointer_x, c->pointer_y);
        if (target && c->grab_surface == 0u)
            c->grab_surface = target;
        c->buttons |= bit;
    } else {
        target = c->grab_surface ? c->grab_surface :
                 md_surface_at(c, c->pointer_x, c->pointer_y);
        c->buttons &= ~bit;
        if (c->buttons == 0u)
            c->grab_surface = 0u;
    }
    md_fill_input(c, ev, target, MD_INPUT_REL, button,
                  pressed ? 1 : 0);
    return MD_OK;
}

int md_pointer_wheel(md_compositor_t *c, int32_t delta,
                     md_input_event_t *ev)
{
    uint32_t target;
    if (!c)
        return MD_ERR_INVALID;
    target = md_route_target(c);
    md_fill_input(c, ev, target, MD_INPUT_WHEEL, 0u, delta);
    return MD_OK;
}

int md_key_event(md_compositor_t *c, uint32_t key, uint32_t mods,
                 md_input_event_t *ev)
{
    if (!c)
        return MD_ERR_INVALID;
    md_fill_input(c, ev, c->focus_surface, MD_INPUT_KEY, key,
                  (int32_t)mods);
    return MD_OK;
}

uint32_t md_grab_surface(const md_compositor_t *c)
{
    return c ? c->grab_surface : 0u;
}

/* --- Self-test ядра ---------------------------------------------------- */

int md_selftest(void *scratch, uint32_t scratch_size)
{
    static md_compositor_t c;
    static uint32_t fb[64 * 64];
    static uint32_t px0[16 * 16];
    static uint32_t px1[16 * 16];
    md_buffer_t b0, b1;
    uint32_t a = 0, b = 0, fence = 0, i;
    md_input_event_t ev;
    md_rect_t dr;
    int st;
    (void)scratch;
    (void)scratch_size;

    md_zero(fb, (uint32_t)sizeof(fb));
    for (i = 0; i < 16u * 16u; i++) {
        px0[i] = 0xFFFF0000u;
        px1[i] = 0xFF00FF00u;
    }
    md_init(&c, 64u, 64u, 64u * 4u, MD_FMT_RGB, fb);
    st = md_surface_create(&c, 11, 16u, 16u, 0u, MD_FMT_RGB, &a);
    if (st != MD_OK || a == 0u)
        return -1;
    st = md_surface_create(&c, 12, 16u, 16u, 0u, MD_FMT_RGB, &b);
    if (st != MD_OK || b == 0u || md_surface_z(&c, b) <= md_surface_z(&c, a))
        return -2;
    md_zero(&b0, (uint32_t)sizeof(b0));
    b0.pixels = px0; b0.width = 16; b0.height = 16; b0.pitch = 64;
    b0.format = MD_FMT_RGB; b0.size = 1024;
    md_zero(&b1, (uint32_t)sizeof(b1));
    b1.pixels = px1; b1.width = 16; b1.height = 16; b1.pitch = 64;
    b1.format = MD_FMT_RGB; b1.size = 1024;
    st = md_surface_attach_buffer(&c, a, &b0);
    if (st < 0)
        return -3;
    st = md_surface_commit(&c, a, 1u, 0u, (uint32_t)st, 0, 0u);
    if (st != MD_OK)
        return -4;
    st = md_surface_attach_buffer(&c, b, &b1);
    if (st < 0)
        return -5;
    st = md_surface_commit(&c, b, 1u, 0u, (uint32_t)st, 0, 0u);
    if (st != MD_OK)
        return -6;
    md_surface_move(&c, a, 4, 4);
    md_surface_move(&c, b, 12, 12);
    (void)md_apply_pending_commits(&c);
    (void)md_compose(&c);
    if (md_surface_get(&c, a)->display_seq != 1u ||
        md_surface_get(&c, b)->display_seq != 1u)
        return -7;
    st = md_frame_done(&c, a, 1u, &fence);
    if (st != MD_OK || fence == 0u)
        return -8;
    /* Damage rects после перемещения: старый и новый прямоугольники. */
    md_surface_move(&c, a, 20, 20);
    if (md_damage_count(&c) < 1u)
        return -9;
    if (md_damage_get(&c, 0u, &dr) != MD_OK)
        return -10;
    md_damage_reset(&c);
    /* Z-order: верхняя b получает ввод в точке перекрытия. */
    md_surface_move(&c, a, 0, 0);
    md_surface_move(&c, b, 8, 8);
    (void)md_apply_pending_commits(&c);
    (void)md_compose(&c);
    if (md_surface_at(&c, 10, 10) != b)
        return -11;
    md_cursor_init(&c.cursor);
    md_cursor_set_visible(&c, 1);
    md_cursor_set_position(&c, 5, 5);
    md_pointer_move(&c, 10, 10, 0u, &ev);
    if (ev.target_surface_id != b || ev.local_x != 2 || ev.local_y != 2)
        return -12;
    md_pointer_button(&c, 1u, 1, &ev);
    if (md_grab_surface(&c) != b)
        return -13;
    md_pointer_move(&c, 30, 30, 1u, &ev);
    if (ev.target_surface_id != b)
        return -14;
    md_pointer_button(&c, 1u, 0, &ev);
    if (md_grab_surface(&c) != 0u)
        return -15;
    if (md_focus(&c, a) != MD_OK || md_focused(&c) != a)
        return -16;
    st = md_modeset_prepare(&c, 32u, 32u, 128u, MD_FMT_RGB, fb);
    if (st != MD_OK || !md_modeset_pending(&c))
        return -17;
    if (md_modeset_commit(&c) != MD_OK || c.width != 32u || c.height != 32u)
        return -18;
    return 0;
}
