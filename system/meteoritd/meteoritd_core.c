#include <string.h>
/* meteoritd_core.c — платформо-независимое ядро композитора meteoritd. */

#include "meteoritd.h"
#include "meteoritd_font5x12.h"
#include "../meteorit2d/include/meteorit2d.h"
#ifndef METEORITD_HOST_TEST
#include "kernel/meteorit_perf.h"
extern uint32_t delta_perf_now_us(void);
extern void delta_perf_record(unsigned stage, uint32_t duration_us,
                              uint32_t bytes);
#define MD_PERF_DEFINED 1
#endif

static int g_default_cursor_plane;

void md_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void md_copy_str(char *dst, uint32_t cap, const char *src);
static int md_rect_contains(const md_rect_t *r, int32_t x, int32_t y);
static void md_glyph_cache_reset(void);

void md_theme_init(md_theme_t *t)
{
    if (!t)
        return;
    md_zero(t, (uint32_t)sizeof(*t));
    t->desktop_bg = 0x008080u;
    t->window_bg = 0x00C0C0C0u;
    t->window_fg = 0x00000000u;
    t->window_light = 0x00FFFFFFu;
    t->window_shadow = 0x00808080u;
    t->window_dark = 0x00000000u;
    t->title_active_bg = 0x00000080u;
    t->title_active_fg = 0x00FFFFFFu;
    t->title_inactive_bg = 0x00808080u;
    t->title_inactive_fg = 0x00C0C0C0u;
    t->button_bg = 0x00C0C0C0u;
    t->button_fg = 0x00000000u;
    t->button_light = 0x00FFFFFFu;
    t->button_shadow = 0x00808080u;
    t->button_dark = 0x00000000u;
    t->button_border = 0x00000000u;
    t->button_hover_bg = 0x00D6D6D6u;
    t->button_hover_fg = 0x00000000u;
    t->button_hover_border = 0x00000080u;
    t->button_active_bg = 0x00808080u;
    t->button_active_fg = 0x00FFFFFFu;
    t->button_active_border = 0x00000000u;
    t->taskbar_bg = 0x00C0C0C0u;
    t->taskbar_fg = 0x00000000u;
    t->taskbar_button_bg = 0x00C0C0C0u;
    t->taskbar_button_fg = 0x00000000u;
    t->taskbar_active_bg = 0x00000080u;
    t->taskbar_active_fg = 0x00FFFFFFu;
    t->titlebar_h = 22u;
    t->title_gap = 2u;
    t->border_w = 3u;
    t->taskbar_h = 30u;
    t->button_w = 16u;
    t->button_h = 14u;
    t->title_font_px = 12u;
    t->button_font_px = 11u;
    t->taskbar_font_px = 12u;
    t->title_pad = 4u;
    t->button_pad = 2u;
    t->button_gap = 2u;
    t->taskbar_pad = 6u;
    t->taskbar_gap = 3u;
    t->taskbar_start_w = 58u;
    t->start_bg = 0x00C0C0C0u;
    t->start_fg = 0x00000000u;
    t->start_hover_bg = 0x00000080u;
    t->start_hover_fg = 0x00FFFFFFu;
    t->start_border = 0x00000000u;
    t->start_item_h = 36u;
    t->start_w = 264u;
    t->clock_bg = 0x00C0C0C0u;
    t->clock_fg = 0x00000000u;
    t->clock_font_px = 11u;
    t->clock_w = 76u;
    md_copy_str(t->font_family, (uint32_t)sizeof(t->font_family),
                "OpenSans-Regular.ttf");
}

void md_set_theme(md_compositor_t *c, const md_theme_t *t)
{
    if (!c)
        return;
    if (t)
        c->theme = *t;
    else
        md_theme_init(&c->theme);
    c->damage_full = 1;
    c->damage_serial++;
}

void md_set_shell_ui(md_compositor_t *c, int enabled)
{
    if (!c)
        return;
    c->shell_ui = enabled ? 1 : 0;
    c->damage_full = 1;
    c->damage_serial++;
}

void md_set_external_shell(md_compositor_t *c, int enabled)
{
    if (!c)
        return;
    c->external_shell = enabled ? 1 : 0;
    if (c->external_shell) {
        uint32_t i;
        c->start_menu_open = 0;
        for (i = 0u; i < MD_START_SUB_MAX; i++) {
            c->start_submenu_open[i] = 0;
            c->start_submenu_parent[i] = 0;
            c->start_submenu_hover[i] = -1;
            c->start_submenu_count[i] = 0u;
        }
    }
    c->damage_full = 1;
    c->damage_serial++;
}

void md_set_taskbar_text(md_compositor_t *c, const char *text)
{
    if (!c)
        return;
    md_copy_str(c->taskbar_text, (uint32_t)sizeof(c->taskbar_text), text);
    if (c->shell_ui && !c->external_shell && c->width && c->height &&
        c->theme.taskbar_h) {
        md_rect_t r;
        r.x = 0;
        r.y = (int32_t)(c->height - c->theme.taskbar_h);
        r.w = c->width;
        r.h = c->theme.taskbar_h;
        md_damage_add(c, r);
    }
}

void md_set_taskbar_clock(md_compositor_t *c, const char *text)
{
    if (!c)
        return;
    md_copy_str(c->taskbar_clock, (uint32_t)sizeof(c->taskbar_clock),
                text ? text : "");
    if (c->shell_ui && !c->external_shell && c->width && c->height &&
        c->theme.taskbar_h) {
        md_rect_t r;
        uint32_t cw = c->theme.clock_w ? c->theme.clock_w : 132u;
        if (cw > c->width)
            cw = c->width;
        r.x = (int32_t)(c->width - cw);
        r.y = (int32_t)(c->height - c->theme.taskbar_h);
        r.w = cw;
        r.h = c->theme.taskbar_h;
        md_damage_add(c, r);
    }
}

void md_set_start_menu_items(md_compositor_t *c, const char *const *items,
                             uint32_t count)
{
    uint32_t i;
    md_rect_t oldr, newr;
    int had_old = 0;
    if (!c)
        return;
    if (c->start_menu_open && md_start_menu_rect(c, &oldr)) {
        md_damage_add(c, oldr);
        had_old = 1;
    } else if (c->start_menu_open) {
        had_old = 1;
    }
    if (count > MD_START_MENU_MAX)
        count = MD_START_MENU_MAX;
    md_zero(c->start_menu_items, (uint32_t)sizeof(c->start_menu_items));
    md_zero(c->start_menu_icons, (uint32_t)sizeof(c->start_menu_icons));
    c->start_menu_count = 0u;
    for (i = 0u; i < count; i++) {
        if (!items || !items[i] || !items[i][0])
            continue;
        md_copy_str(c->start_menu_items[c->start_menu_count],
                    MD_START_MENU_ITEM_MAX, items[i]);
        c->start_menu_count++;
    }
    if (c->start_menu_count == 0u)
        c->start_menu_open = 0;
    c->start_menu_hover = -1;
    if (c->start_menu_open && md_start_menu_rect(c, &newr))
        md_damage_add(c, newr);
    else if (had_old)
        md_damage_add(c, oldr);
    c->damage_serial++;
}

void md_set_start_menu_tips(md_compositor_t *c, const char *const *tips,
                            uint32_t count)
{
    uint32_t i;
    md_rect_t r;
    if (!c)
        return;
    md_zero(c->start_menu_tips, (uint32_t)sizeof(c->start_menu_tips));
    for (i = 0u; i < count && i < MD_START_MENU_MAX; i++) {
        if (!tips || !tips[i] || !tips[i][0])
            continue;
        md_copy_str(c->start_menu_tips[i], MD_START_MENU_TIP_MAX, tips[i]);
    }
    if (c->start_menu_open && md_start_menu_rect(c, &r))
        md_damage_add(c, r);
    c->damage_serial++;
}

void md_set_start_menu_icons(md_compositor_t *c, const char *const *icons,
                             uint32_t count)
{
    uint32_t i;
    md_rect_t r;
    if (!c)
        return;
    md_zero(c->start_menu_icons, (uint32_t)sizeof(c->start_menu_icons));
    for (i = 0u; i < count && i < MD_START_MENU_MAX; i++) {
        if (!icons || !icons[i] || !icons[i][0])
            continue;
        md_copy_str(c->start_menu_icons[i], (uint32_t)sizeof(c->start_menu_icons[i]),
                    icons[i]);
    }
    if (c->start_menu_open && md_start_menu_rect(c, &r))
        md_damage_add(c, r);
    c->damage_serial++;
}

void md_set_start_menu_open(md_compositor_t *c, int open)
{
    md_rect_t r, sr;
    uint32_t lvl;
    int had_old = 0;
    if (!c)
        return;
    if (c->external_shell)
        open = 0;
    if (c->start_menu_open) {
        if (md_start_menu_rect(c, &r)) {
            md_damage_add(c, r);
            had_old = 1;
        }
        for (lvl = 0u; lvl < MD_START_SUB_MAX; lvl++) {
            if (c->start_submenu_open[lvl] &&
                md_start_submenu_rect(c, (int)lvl, &sr))
                md_damage_add(c, sr);
        }
    }
    c->start_menu_open = open ? 1 : 0;
    c->start_menu_hover = -1;
    for (lvl = 0u; lvl < MD_START_SUB_MAX; lvl++) {
        c->start_submenu_open[lvl] = 0;
        c->start_submenu_parent[lvl] = 0;
        c->start_submenu_hover[lvl] = -1;
        c->start_submenu_count[lvl] = 0u;
    }
    if (c->start_menu_open && md_start_menu_rect(c, &r))
        md_damage_add(c, r);
    else if (had_old)
        md_damage_add(c, r);
    c->damage_serial++;
}

void md_set_start_menu_hover(md_compositor_t *c, int hover)
{
    md_rect_t r, row;
    uint32_t item_h;
    int32_t item_x;
    if (!c || c->start_menu_hover == hover)
        return;
    if (md_start_menu_rect(c, &r)) {
        md_rect_t strip;
        item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
        md_damage_add(c, r);
        strip = (md_rect_t){ r.x + (int32_t)r.w, r.y,
                             240u, r.h };
        md_damage_add(c, strip);
        item_x = r.x + 2 + 24 + 4;
        if (c->start_menu_hover >= 0 &&
            (uint32_t)c->start_menu_hover < c->start_menu_count) {
            row.x = item_x;
            row.y = r.y + 4 + (int32_t)((uint32_t)c->start_menu_hover * item_h);
            row.w = (r.x + (int32_t)r.w - 4) > item_x ?
                    (uint32_t)(r.x + (int32_t)r.w - 4 - item_x) : 1u;
            row.h = item_h;
            md_damage_add(c, row);
        }
        if (hover >= 0 && (uint32_t)hover < c->start_menu_count) {
            row.x = item_x;
            row.y = r.y + 4 + (int32_t)((uint32_t)hover * item_h);
            row.w = (r.x + (int32_t)r.w - 4) > item_x ?
                    (uint32_t)(r.x + (int32_t)r.w - 4 - item_x) : 1u;
            row.h = item_h;
            md_damage_add(c, row);
        }
    }
    c->start_menu_hover = hover;
    c->damage_serial++;
}

int md_start_menu_open(const md_compositor_t *c)
{
    return c && c->start_menu_open;
}

int md_start_menu_rect(const md_compositor_t *c, md_rect_t *out)
{
    uint32_t item_h, h, w;
    int32_t y;
    if (!c || !out || c->external_shell || !c->start_menu_open ||
        !c->start_menu_count || !c->theme.taskbar_h || !c->width || !c->height)
        return 0;
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    w = c->theme.start_w ? c->theme.start_w : 264u;
    if (w > c->width)
        w = c->width;
    h = c->start_menu_count * item_h + 8u;
    y = (int32_t)c->height - (int32_t)c->theme.taskbar_h - (int32_t)h;
    if (y < 0)
        y = 0;
    out->x = 2;
    out->y = y;
    out->w = w;
    out->h = h;
    return 1;
}

int md_start_menu_hit(const md_compositor_t *c, int32_t x, int32_t y,
                      uint32_t *index_out)
{
    md_rect_t r;
    uint32_t item_h, idx;
    int32_t rel_y;
    if (index_out)
        *index_out = 0u;
    if (!md_start_menu_rect(c, &r) || !md_rect_contains(&r, x, y))
        return 0;
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    rel_y = y - (r.y + 4);
    if (rel_y < 0)
        return 0;
    idx = (uint32_t)rel_y / item_h;
    if (idx >= c->start_menu_count)
        return 0;
    if (index_out)
        *index_out = idx;
    return 1;
}

int md_start_submenu_rect(const md_compositor_t *c, int level, md_rect_t *out)
{
    md_rect_t base;
    uint32_t item_h, w, h;
    int32_t x, y;
    if (!c || !out || level < 0 || (uint32_t)level >= MD_START_SUB_MAX)
        return 0;
    if (c->external_shell || !c->start_menu_open ||
        !c->start_submenu_open[level] || !c->start_submenu_count[level])
        return 0;
    if (level == 0) {
        if (!md_start_menu_rect(c, &base))
            return 0;
    } else if (!md_start_submenu_rect(c, level - 1, &base)) {
        return 0;
    }
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    w = c->theme.start_w ? c->theme.start_w : 264u;
    if (w < 120u)
        w = 120u;
    if (w > c->width)
        w = c->width;
    h = c->start_submenu_count[level] * item_h + 8u;
    if (h > c->height)
        h = c->height;
    x = base.x + (int32_t)base.w;
    if (x + (int32_t)w > (int32_t)c->width)
        x = (int32_t)c->width - (int32_t)w;
    if (x < 0)
        x = 0;
    y = base.y + 4 + c->start_submenu_parent[level] * (int32_t)item_h;
    {
        int32_t max_y = (int32_t)c->height -
                        (int32_t)(c->theme.taskbar_h ? c->theme.taskbar_h : 0u);
        if (max_y < 0)
            max_y = 0;
        if (y + (int32_t)h > max_y)
            y = max_y - (int32_t)h;
    }
    if (y < 0)
        y = 0;
    out->x = x;
    out->y = y;
    out->w = w;
    out->h = h;
    return 1;
}

int md_start_submenu_hit(const md_compositor_t *c, int level,
                         int32_t x, int32_t y, uint32_t *index_out)
{
    md_rect_t r;
    uint32_t item_h, idx;
    int32_t rel_y;
    if (index_out)
        *index_out = 0u;
    if (!md_start_submenu_rect(c, level, &r) ||
        !md_rect_contains(&r, x, y))
        return 0;
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    rel_y = y - (r.y + 4);
    if (rel_y < 0)
        return 0;
    idx = (uint32_t)rel_y / item_h;
    if (idx >= c->start_submenu_count[level])
        return 0;
    if (index_out)
        *index_out = idx;
    return 1;
}

void md_set_start_submenu(md_compositor_t *c, int level, int open,
                          int parent, const char *const *items, uint32_t count)
{
    md_rect_t oldr, newr;
    uint32_t i;
    int had_old = 0;
    if (!c || level < 0 || (uint32_t)level >= MD_START_SUB_MAX)
        return;
    if (level == 0 && c->start_submenu_open[1]) {
        if (md_start_submenu_rect(c, 1, &oldr))
            md_damage_add(c, oldr);
        c->start_submenu_open[1] = 0;
        c->start_submenu_parent[1] = 0;
        c->start_submenu_hover[1] = -1;
        c->start_submenu_count[1] = 0u;
    }
    if (c->start_submenu_open[level] &&
        md_start_submenu_rect(c, level, &oldr)) {
        md_damage_add(c, oldr);
        had_old = 1;
    }
    c->start_submenu_open[level] = 0;
    c->start_submenu_hover[level] = -1;
    c->start_submenu_parent[level] = parent;
    c->start_submenu_count[level] = 0u;
    md_zero(c->start_submenu_items[level],
            (uint32_t)sizeof(c->start_submenu_items[level]));
    md_zero(c->start_submenu_icons[level],
            (uint32_t)sizeof(c->start_submenu_icons[level]));
    if (open && items && count) {
        if (count > MD_START_MENU_MAX)
            count = MD_START_MENU_MAX;
        for (i = 0u; i < count; i++) {
            if (!items[i] || !items[i][0])
                continue;
            md_copy_str(c->start_submenu_items[level][c->start_submenu_count[level]],
                        MD_START_MENU_ITEM_MAX, items[i]);
            c->start_submenu_count[level]++;
        }
        if (c->start_submenu_count[level])
            c->start_submenu_open[level] = 1;
    }
    if (c->start_submenu_open[level] &&
        md_start_submenu_rect(c, level, &newr))
        md_damage_add(c, newr);
    else if (had_old)
        md_damage_add(c, oldr);
    c->damage_serial++;
}

void md_set_start_submenu_icons(md_compositor_t *c, int level,
                                 const char *const *icons, uint32_t count)
{
    uint32_t i;
    md_rect_t r;
    if (!c || level < 0 || (uint32_t)level >= MD_START_SUB_MAX)
        return;
    md_zero(c->start_submenu_icons[level],
            (uint32_t)sizeof(c->start_submenu_icons[level]));
    for (i = 0u; i < count && i < MD_START_MENU_MAX; i++) {
        if (!icons || !icons[i] || !icons[i][0])
            continue;
        md_copy_str(c->start_submenu_icons[level][i],
                    (uint32_t)sizeof(c->start_submenu_icons[level][i]), icons[i]);
    }
    if (c->start_submenu_open[level] && md_start_submenu_rect(c, level, &r))
        md_damage_add(c, r);
    c->damage_serial++;
}

void md_set_start_submenu_hover(md_compositor_t *c, int level, int hover)
{
    md_rect_t r;
    if (!c || level < 0 || (uint32_t)level >= MD_START_SUB_MAX)
        return;
    if (c->start_submenu_hover[level] == hover)
        return;
    if (md_start_submenu_rect(c, level, &r))
        md_damage_add(c, r);
    c->start_submenu_hover[level] = hover;
    c->damage_serial++;
}

int md_power_dialog_rect(const md_compositor_t *c, md_rect_t *out)
{
    uint32_t w = 560u, h = 300u;
    int32_t work_h;
    if (!c || !out || !c->power_dialog_open || c->external_shell ||
        !c->shell_ui)
        return 0;
    if (c->width > 20u) {
        if (w > c->width - 20u)
            w = c->width - 20u;
    } else {
        w = c->width;
    }
    if (c->height > 20u) {
        if (h > c->height - 20u)
            h = c->height - 20u;
    } else {
        h = c->height;
    }
    work_h = (int32_t)c->height -
             (int32_t)(c->theme.taskbar_h ? c->theme.taskbar_h : 0u);
    if (work_h < 1)
        work_h = (int32_t)c->height;
    out->x = ((int32_t)c->width - (int32_t)w) / 2;
    out->y = (work_h - (int32_t)h) / 2;
    if (out->x < 0)
        out->x = 0;
    if (out->y < 0)
        out->y = 0;
    out->w = w;
    out->h = h;
    return 1;
}

static int md_power_dialog_part_rect(const md_compositor_t *c, int part,
                                     md_rect_t *out)
{
    md_rect_t r;
    const int32_t title_h = 28;
    const int32_t bw = 112, gap = 12;
    int32_t bx, by;
    int idx;
    if (!c || !out || !md_power_dialog_rect(c, &r))
        return 0;
    switch (part) {
    case MD_POWER_DIALOG_HIT_SHUTDOWN:
        *out = (md_rect_t){ r.x + 80, r.y + title_h + 58, 340u, 26u };
        return 1;
    case MD_POWER_DIALOG_HIT_RESTART:
        *out = (md_rect_t){ r.x + 80, r.y + title_h + 88, 340u, 26u };
        return 1;
    case MD_POWER_DIALOG_HIT_OK:
    case MD_POWER_DIALOG_HIT_CANCEL:
    case MD_POWER_DIALOG_HIT_HELP:
        idx = part - MD_POWER_DIALOG_HIT_OK;
        bx = r.x + ((int32_t)r.w - (3 * bw + 2 * gap)) / 2;
        by = r.y + (int32_t)r.h - 56;
        *out = (md_rect_t){ bx + idx * (bw + gap), by,
                            (uint32_t)bw, 30u };
        return 1;
    case MD_POWER_DIALOG_HIT_CLOSE:
        *out = (md_rect_t){ r.x + (int32_t)r.w - 30, r.y + 5, 20u,
                            (uint32_t)(title_h - 10) };
        return 1;
    default:
        return 0;
    }
}

int md_power_dialog_hit(const md_compositor_t *c, int32_t x, int32_t y,
                        int *part_out)
{
    static const int parts[] = {
        MD_POWER_DIALOG_HIT_SHUTDOWN,
        MD_POWER_DIALOG_HIT_RESTART,
        MD_POWER_DIALOG_HIT_OK,
        MD_POWER_DIALOG_HIT_CANCEL,
        MD_POWER_DIALOG_HIT_HELP,
        MD_POWER_DIALOG_HIT_CLOSE
    };
    md_rect_t r, pr;
    uint32_t i;
    int part = MD_POWER_DIALOG_HIT_NONE;
    if (part_out)
        *part_out = MD_POWER_DIALOG_HIT_NONE;
    if (!md_power_dialog_rect(c, &r) || !md_rect_contains(&r, x, y))
        return MD_POWER_DIALOG_HIT_NONE;
    for (i = 0u; i < (uint32_t)(sizeof(parts) / sizeof(parts[0])); i++) {
        if (md_power_dialog_part_rect(c, parts[i], &pr) &&
            md_rect_contains(&pr, x, y)) {
            part = parts[i];
            break;
        }
    }
    if (part_out)
        *part_out = part;
    return part;
}

void md_set_power_dialog(md_compositor_t *c, int open, int choice)
{
    md_rect_t r;
    int had_old = 0;
    if (!c)
        return;
    if (c->power_dialog_open && md_power_dialog_rect(c, &r)) {
        md_damage_add(c, r);
        had_old = 1;
    }
    if (open && c->start_menu_open)
        md_set_start_menu_open(c, 0);
    c->power_dialog_open = open ? 1 : 0;
    if (choice == 0 || choice == 1)
        c->power_dialog_choice = choice;
    c->power_dialog_hover = MD_POWER_DIALOG_HIT_NONE;
    if (c->power_dialog_open && md_power_dialog_rect(c, &r))
        md_damage_add(c, r);
    else if (had_old)
        md_damage_add(c, r);
    c->damage_serial++;
}

void md_set_power_dialog_hover(md_compositor_t *c, int hover)
{
    md_rect_t r;
    if (!c || c->power_dialog_hover == hover)
        return;
    if (md_power_dialog_rect(c, &r))
        md_damage_add(c, r);
    c->power_dialog_hover = hover;
    c->damage_serial++;
}

static void md_preview_border_damage(md_compositor_t *c, int32_t x, int32_t y,
                                     uint32_t w, uint32_t h)
{
    if (!c || !w || !h)
        return;
    md_damage_add(c, (md_rect_t){x, y, w, 2});
    md_damage_add(c, (md_rect_t){x, y + (int32_t)h - 2, w, 2});
    md_damage_add(c, (md_rect_t){x, y, 2, h});
    md_damage_add(c, (md_rect_t){x + (int32_t)w - 2, y, 2, h});
}

void md_set_move_preview(md_compositor_t *c, int active,
                         int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    if (!c)
        return;
    if (c->preview_active)
        md_preview_border_damage(c, c->preview_x, c->preview_y,
                                 c->preview_w, c->preview_h);
    c->preview_active = active ? 1 : 0;
    c->preview_x = x;
    c->preview_y = y;
    c->preview_w = w;
    c->preview_h = h;
    if (c->preview_active)
        md_preview_border_damage(c, x, y, w, h);
}

void md_set_font(md_compositor_t *c, const md_font_ops_t *ops,
                 void *ctx, uint32_t px)
{
    if (!c) return;
    if (ops) c->font = *ops; else md_zero(&c->font, (uint32_t)sizeof(c->font));
    c->font_ctx = ctx;
    c->font_px = px ? px : 12u;
    md_glyph_cache_reset();
    c->damage_serial++;
}

void md_set_icon_ops(md_compositor_t *c, const md_icon_ops_t *ops, void *ctx)
{
    if (!c) return;
    if (ops) c->icon_ops = *ops; else md_zero(&c->icon_ops, (uint32_t)sizeof(c->icon_ops));
    c->icon_ctx = ctx;
    c->damage_serial++;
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



/* --- L1.1: helpers кэш-поверхностей ------------------------------------ */

typedef struct md_cache_ctx {
    void *fb;
    uint32_t pitch, width, height, bw, bh;
    int32_t ox, oy;
} md_cache_ctx_t;

static uint64_t md_hash_bytes(uint64_t h, const void *data, uint32_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    while (p && n--) {
        h ^= (uint64_t)*p++;
        h *= 1099511628211ull;
    }
    return h;
}

static uint64_t md_hash_u32(uint64_t h, uint32_t v)
{
    return md_hash_bytes(h, &v, 4u);
}

static uint64_t md_hash_str(uint64_t h, const char *s)
{
    if (!s)
        s = "";
    while (*s) {
        h ^= (uint64_t)(uint8_t)*s++;
        h *= 1099511628211ull;
    }
    return h;
}

/* Начать/завершить рендер в отдельную кэш-поверхность: меняются только
 * target/pitch/смещение/границы, layout-геометрия (c->width/height)
 * остаётся экранной. */
static void md_cache_begin(md_compositor_t *c, void *pixels, uint32_t w,
                           uint32_t h, int32_t ox, int32_t oy,
                           md_cache_ctx_t *s)
{
    s->fb = c->fb;
    s->pitch = c->pitch;
    s->width = c->width;
    s->height = c->height;
    s->bw = c->draw_bounds_w;
    s->bh = c->draw_bounds_h;
    s->ox = c->draw_off_x;
    s->oy = c->draw_off_y;
    c->fb = pixels;
    c->pitch = w * 4u;
    c->draw_off_x = ox;
    c->draw_off_y = oy;
    c->draw_bounds_w = w;
    c->draw_bounds_h = h;
}

static void md_cache_end(md_compositor_t *c, const md_cache_ctx_t *s)
{
    c->fb = s->fb;
    c->pitch = s->pitch;
    c->width = s->width;
    c->height = s->height;
    c->draw_bounds_w = s->bw;
    c->draw_bounds_h = s->bh;
    c->draw_off_x = s->ox;
    c->draw_off_y = s->oy;
}

/* Скопировать область кэш-поверхности в экранный framebuffer. */
static int md_blit_cache_rect(md_compositor_t *c, const void *pixels,
                              uint32_t cache_w, uint32_t cache_h,
                              uint32_t cache_pitch, uint32_t cache_format,
                              int32_t ox, int32_t oy,
                              md_rect_t area, md_rect_t clip)
{
    md_rect_t a, cl, scr = {0, 0, c->width, c->height};
    uint32_t row;
    if (!c || !c->fb || !pixels || !cache_w || !cache_h ||
        cache_format != c->format)
        return 0;
    a = (md_rect_t){ ox, oy, cache_w, cache_h };
    if (!md_rect_intersect(&a, &area, &a))
        return 0;
    if (!md_rect_intersect(&a, &clip, &a))
        return 0;
    if (!md_rect_intersect(&a, &scr, &cl))
        return 0;
    for (row = 0u; row < cl.h; row++) {
        const uint32_t *src = (const uint32_t *)
            ((const uint8_t *)pixels +
             (uint64_t)(uint32_t)(cl.y - oy + (int32_t)row) * cache_pitch) +
            (uint32_t)(cl.x - ox);
        uint32_t *dst = (uint32_t *)
            ((uint8_t *)c->fb +
             (uint64_t)(uint32_t)(cl.y + (int32_t)row) * c->pitch) +
            (uint32_t)cl.x;
        m2d_copy_row(dst, 0u, src, 0u, cl.w);
    }
    return 1;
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

/* Полностью непрозрачный буфер, совпадающий с геометрией поверхности:
 * при отрисовке внутреннюю область окна можно не заливать фоном. */
static int md_surface_buffer_opaque(const md_surface_t *s)
{
    const md_buffer_t *b;
    if (!s || s->current_buffer >= s->buffer_count)
        return 0;
    b = &s->buffers[s->current_buffer];
    if (!b->pixels || b->width != s->width || b->height != s->height)
        return 0;
    return b->format == DELTA_FMT_XRGB8888_LE ||
           b->format == DELTA_FMT_XBGR8888_LE;
}

void md_surface_outer_rect(const md_compositor_t *c, const md_surface_t *s,
                           md_rect_t *out)
{
    if (!out || !s)
        return;
    *out = md_surface_rect(s);
    if (!c || !s || !(s->flags & MD_SURF_DECORATED) ||
        (s->flags & (MD_SURF_FULLSCREEN | MD_SURF_POPUP |
                     MD_SURF_MENU | MD_SURF_OVERRIDE_REDIRECT)))
        return;
    out->x -= (int32_t)c->theme.border_w;
    out->y -= (int32_t)(c->theme.titlebar_h + c->theme.title_gap);
    out->w += c->theme.border_w * 2u;
    out->h += c->theme.titlebar_h + c->theme.title_gap + c->theme.border_w;
}

static void md_surface_damage_bounds(md_compositor_t *c, const md_surface_t *s)
{
    md_rect_t r;
    if (!c || !s)
        return;
    md_surface_outer_rect(c, s, &r);
    md_damage_add(c, r);
}

static void md_taskbar_damage(md_compositor_t *c)
{
    md_rect_t r;
    if (!c || !c->shell_ui || c->external_shell || !c->width || !c->height ||
        !c->theme.taskbar_h)
        return;
    r.x = 0;
    r.y = (int32_t)(c->height - c->theme.taskbar_h);
    r.w = c->width;
    r.h = c->theme.taskbar_h;
    md_damage_add(c, r);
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
    c->font_px = 12u;
    md_theme_init(&c->theme);
    md_cursor_init(&c->cursor);
    c->keyboard_layout = MD_KEY_LAYOUT_US;
    c->input_ts_ns = 0;
    c->keyboard_grab = 0;
    c->pointer_grab = 0;
    c->cursor_plane = g_default_cursor_plane;
    c->cursor_serial = 1u;
    c->cursor.visible = 0;
    md_glyph_cache_reset();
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

static void md_cache_free(md_compositor_t *c, void **ptr)
{
    if (!ptr || !*ptr)
        return;
    if (c && c->alloc_ops.free)
        c->alloc_ops.free(c->alloc_ops.ctx, *ptr);
    *ptr = 0;
}

void md_set_allocator(md_compositor_t *c, const md_alloc_ops_t *ops)
{
    uint32_t i;
    if (!c)
        return;
    if (ops)
        c->alloc_ops = *ops;
    else
        md_zero(&c->alloc_ops, (uint32_t)sizeof(c->alloc_ops));
    md_cache_free(c, &c->taskbar_pixels);
    c->taskbar_valid = 0;
    md_cache_free(c, &c->menu_pixels);
    c->menu_valid = 0;
    for (i = 0u; i < MD_MAX_SURFACES; i++) {
        c->surfaces[i].deco_valid = 0;
        md_cache_free(c, &c->surfaces[i].deco_pixels);
        c->surfaces[i].deco_w = 0u;
        c->surfaces[i].deco_h = 0u;
    }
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
        md_cache_free(c, &c->surfaces[i].deco_pixels);
        c->surfaces[i].deco_valid = 0;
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
    md_region_reset(&c->damage_region);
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
    if (r.w >= c->width && r.h >= c->height) {
        md_region_reset(&c->damage_region);
        c->damage_full = 1;
        return MD_OK;
    }
    md_region_add_rect(&c->damage_region, r);
    if ((uint64_t)md_region_area(&c->damage_region) >=
        (uint64_t)c->width * (uint64_t)c->height) {
        md_region_reset(&c->damage_region);
        c->damage_full = 1;
    }
    return MD_OK;
}

uint32_t md_damage_count(const md_compositor_t *c)
{
    if (!c)
        return 0;
    if (c->damage_full)
        return 1u;
    return c->damage_region.count;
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
    if (index >= c->damage_region.count)
        return MD_ERR_NOT_FOUND;
    *out = c->damage_region.rects[index];
    return MD_OK;
}

int md_damage_union(md_compositor_t *c)
{
    if (!c)
        return MD_ERR_INVALID;
    md_region_merge(&c->damage_region);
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
    cur->content_serial = 1u;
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

void md_set_default_cursor_plane(int enabled)
{
    g_default_cursor_plane = enabled ? 1 : 0;
}

void md_set_cursor_plane(md_compositor_t *c, int enabled)
{
    md_rect_t r;
    if (!c)
        return;
    enabled = enabled ? 1 : 0;
    if (c->cursor_plane == enabled)
        return;
    if (c->cursor.visible) {
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
    c->cursor_plane = enabled;
    c->cursor_serial++;
}

void md_cursor_set_visible(md_compositor_t *c, int visible)
{
    md_rect_t r;
    if (!c)
        return;
    visible = visible ? 1 : 0;
    c->cursor_serial++;
    if (c->cursor.visible == visible)
        return;
    if (!c->cursor_plane) {
        if (c->cursor.visible) {
            md_cursor_rect(&c->cursor, &r);
            md_damage_add(c, r);
        }
        c->cursor.visible = visible;
        if (c->cursor.visible) {
            md_cursor_rect(&c->cursor, &r);
            md_damage_add(c, r);
        }
    } else {
        c->cursor.visible = visible;
    }
}

void md_cursor_set_position(md_compositor_t *c, int32_t x, int32_t y)
{
    md_rect_t oldr, newr;
    int32_t nx, ny;
    if (!c)
        return;
    nx = x - c->cursor.hot_x;
    ny = y - c->cursor.hot_y;
    if (c->cursor.x == nx && c->cursor.y == ny &&
        c->pointer_x == x && c->pointer_y == y)
        return;
    if (c->cursor.visible && !c->cursor_plane) {
        md_cursor_rect(&c->cursor, &oldr);
        md_damage_add(c, oldr);
    }
    c->cursor.x = nx;
    c->cursor.y = ny;
    c->pointer_x = x;
    c->pointer_y = y;
    c->cursor_serial++;
    if (c->cursor.visible && !c->cursor_plane) {
        md_cursor_rect(&c->cursor, &newr);
        md_damage_add(c, newr);
    }
}

static void md_cursor_load_shape(md_cursor_t *cur, uint32_t shape)
{
    uint32_t y, x;
    if (!cur)
        return;
    cur->has_pixels = 0;
    md_zero(cur->pixels, (uint32_t)sizeof(cur->pixels));
    if (shape >= MD_CURSOR_COUNT)
        shape = MD_CURSOR_ARROW;
    cur->shape = shape;
    cur->content_serial++;
    if (shape == MD_CURSOR_ARROW) {
        cur->width = 16u;
        cur->height = 20u;
        cur->hot_x = 0;
        cur->hot_y = 0;
        md_zero(cur->bitmap, (uint32_t)sizeof(cur->bitmap));
        {
            static const char *const rows[20] = {
                "X               ", "XX              ",
                "X.X             ", "X..X            ",
                "X...X           ", "X....X          ",
                "X.....X         ", "X......X        ",
                "X.......X       ", "X........X      ",
                "X.........X     ", "X..........X    ",
                "X...........X   ", "X............X  ",
                "X.....XXXXXXX   ", "X..X..X         ",
                "X.X X..X        ", "XX  X..X        ",
                "X    X..X       ", "     XXXX       "
            };
            for (y = 0; y < 20u; y++)
                for (x = 0; x < 16u; x++)
                    cur->bitmap[y][x] = (rows[y][x] == 'X') ? 1u :
                                        (rows[y][x] == '.') ? 2u : 0u;
        }
        return;
    }
    cur->width = 16u;
    cur->height = 20u;
    cur->hot_x = 8;
    cur->hot_y = 10;
    md_zero(cur->bitmap, (uint32_t)sizeof(cur->bitmap));
    if (shape == MD_CURSOR_TEXT) {
        for (y = 3u; y < 15u; y++) {
            cur->bitmap[y][7] = 1u;
            cur->bitmap[y][8] = 1u;
        }
        for (x = 5u; x < 11u; x++) {
            cur->bitmap[2][x] = 1u;
            cur->bitmap[15][x] = 1u;
        }
        cur->hot_x = 8;
        cur->hot_y = 9;
    } else if (shape == MD_CURSOR_CROSS || shape == MD_CURSOR_MOVE) {
        for (y = 2u; y < 18u; y++) cur->bitmap[y][8] = 1u;
        for (x = 2u; x < 14u; x++) cur->bitmap[10][x] = 1u;
        cur->hot_x = 8;
        cur->hot_y = 10;
    } else if (shape == MD_CURSOR_HAND) {
        for (y = 6u; y < 17u; y++) {
            cur->bitmap[y][6] = 1u;
            cur->bitmap[y][8] = 1u;
            cur->bitmap[y][10] = 1u;
        }
        for (x = 5u; x < 12u; x++) cur->bitmap[16][x] = 1u;
        cur->hot_x = 8;
        cur->hot_y = 4;
    } else {
        for (y = 4u; y < 16u; y++)
            for (x = 5u; x < 11u; x++)
                cur->bitmap[y][x] = (((x + y) & 1u) == 0u) ? 1u : 2u;
        cur->hot_x = 8;
        cur->hot_y = 10;
    }
}

void md_cursor_set_shape(md_compositor_t *c, uint32_t shape)
{
    md_rect_t r;
    if (!c)
        return;
    if (shape >= MD_CURSOR_COUNT)
        shape = MD_CURSOR_ARROW;
    if (c->cursor.visible && !c->cursor_plane) {
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
    md_cursor_load_shape(&c->cursor, shape);
    c->cursor.x = c->pointer_x - c->cursor.hot_x;
    c->cursor.y = c->pointer_y - c->cursor.hot_y;
    c->cursor_serial++;
    if (c->cursor.visible && !c->cursor_plane) {
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
}

void md_cursor_set_bitmap(md_compositor_t *c, const uint32_t *pixels,
                          uint32_t w, uint32_t h, int32_t hot_x, int32_t hot_y)
{
    uint32_t x, y;
    md_rect_t r;
    if (!c) return;
    if (c->cursor.visible && !c->cursor_plane) {
        md_cursor_rect(&c->cursor, &r);
        md_damage_add(c, r);
    }
    if (!pixels || w == 0u || h == 0u) {
        c->cursor.has_pixels = 0;
        c->cursor.width = 16u;
        c->cursor.height = 20u;
    } else {
        uint32_t src_w = w;
        if (w > 32u) w = 32u;
        if (h > 32u) h = 32u;
        md_zero(c->cursor.pixels, (uint32_t)sizeof(c->cursor.pixels));
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++)
                c->cursor.pixels[y * w + x] =
                    pixels[y * src_w + x];
        c->cursor.has_pixels = 1;
        c->cursor.width = w;
        c->cursor.height = h;
        if (hot_x < 0) hot_x = 0;
        if (hot_y < 0) hot_y = 0;
        if ((uint32_t)hot_x >= w) hot_x = (int32_t)w - 1;
        if ((uint32_t)hot_y >= h) hot_y = (int32_t)h - 1;
        c->cursor.hot_x = hot_x;
        c->cursor.hot_y = hot_y;
        c->cursor.x = c->pointer_x - hot_x;
        c->cursor.y = c->pointer_y - hot_y;
    }
    c->cursor.content_serial++;
    c->cursor_serial++;
    if (c->cursor.visible && !c->cursor_plane) {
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
        width > 8192u || height > 4320u || format > DELTA_FMT_ARGB8888_LE ||
        (flags & ~MD_SURF_ALL_FLAGS))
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
    s->buttons = MD_BUTTON_ALL;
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
    md_surface_damage_bounds(c, s);
    md_taskbar_damage(c);
    if (flags & MD_SURF_MODAL) {
        (void)md_focus(c, s->id);
        c->damage_full = 1;
        c->damage_serial++;
    }
    return MD_OK;
}

int md_surface_destroy(md_compositor_t *c, uint32_t id)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t r;
    int was_modal, was_parent_modal, was_focused;
    uint32_t parent_id, i;
    if (!s)
        return MD_ERR_NOT_FOUND;
    was_modal = (s->flags & MD_SURF_MODAL) != 0;
    was_parent_modal = (s->flags & MD_SURF_PARENT_MODAL) != 0;
    was_focused = (c->focus_surface == id);
    parent_id = s->parent_surface;
    md_surface_outer_rect(c, s, &r);
    if (s->visible && !s->minimized)
        md_damage_add(c, r);
    md_order_remove(c, id);
    if (c->focus_surface == id) {
        int oi;
        c->focus_surface = 0;
        for (i = 0; i < MD_MAX_SURFACES; i++)
            c->surfaces[i].focus = 0;
        for (oi = (int)c->order_count - 1; oi >= 0; oi--) {
            md_surface_t *ns = md_surface_find(c, c->order[oi]);
            if (!ns || !ns->visible || ns->minimized)
                continue;
            c->focus_surface = ns->id;
            ns->focus = 1;
            if (ns->visible && !ns->minimized)
                md_surface_damage_bounds(c, ns);
            break;
        }
    }
    if (c->grab_surface == id)
        c->grab_surface = 0;
    md_cache_free(c, &s->deco_pixels);
    s->deco_valid = 0;
    md_zero(s, (uint32_t)sizeof(*s));
    /* Удалённый родитель снимает оконную модальность с его диалогов. */
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        md_surface_t *d = &c->surfaces[i];
        if (!d->used)
            continue;
        if ((d->flags & MD_SURF_PARENT_MODAL) && d->parent_surface == id) {
            d->parent_surface = 0u;
            d->flags &= ~MD_SURF_PARENT_MODAL;
            if (d->visible && !d->minimized)
                md_surface_damage_bounds(c, d);
        }
    }
    md_taskbar_damage(c);
    {
        uint32_t mid = md_modal_surface_id(c);
        if (mid && c->focus_surface != mid)
            (void)md_focus(c, mid);
    }
    if (was_parent_modal && parent_id) {
        md_surface_t *ps = md_surface_find(c, parent_id);
        if (ps) {
            md_rect_t pr;
            md_surface_outer_rect(c, ps, &pr);
            if (ps->visible && !ps->minimized)
                md_damage_add(c, pr);
            if (was_focused && !md_has_modal(c))
                (void)md_focus(c, parent_id);
        }
    }
    if (was_modal) {
        c->damage_full = 1;
        c->damage_serial++;
    }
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
    md_surface_outer_rect(c, s, &oldr);
    s->x = x;
    s->y = y;
    md_surface_outer_rect(c, s, &newr);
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
    if (s->width == w && s->height == h) {
        uint32_t bi;
        int stale = 0;
        for (bi = 0; bi < s->buffer_count; bi++) {
            if (s->buffers[bi].width != w || s->buffers[bi].height != h) {
                stale = 1;
                break;
            }
        }
        if (!stale)
            return MD_OK;
    }
    md_surface_outer_rect(c, s, &oldr);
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
    md_surface_outer_rect(c, s, &newr);
    if (s->visible && !s->minimized)
        md_damage_add(c, newr);
    md_taskbar_damage(c);
    return MD_OK;
}

int md_surface_resize_keep_buffers(md_compositor_t *c, uint32_t id,
                                   uint32_t w, uint32_t h)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t oldr, newr;
    if (!s)
        return MD_ERR_NOT_FOUND;
    if (w == 0 || h == 0 || w > 4096u || h > 2160u)
        return MD_ERR_INVALID;
    if (s->width == w && s->height == h)
        return MD_OK;
    md_surface_outer_rect(c, s, &oldr);
    if (s->visible && !s->minimized)
        md_damage_add(c, oldr);
    s->width = w;
    s->height = h;
    /* Буферы не отвязываем: md_draw_surface() временно масштабирует
     * старый кадр под новую геометрию, пока клиент не пришлёт новые
     * буферы после завершения ресайза. */
    md_surface_outer_rect(c, s, &newr);
    if (s->visible && !s->minimized)
        md_damage_add(c, newr);
    md_taskbar_damage(c);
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
    md_surface_outer_rect(c, s, &r);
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
    md_taskbar_damage(c);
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
    md_surface_outer_rect(c, s, &r);
    if (s->minimized == 0)
        md_damage_add(c, r);
    s->visible = visible;
    if (visible && !s->minimized)
        md_damage_add(c, r);
    md_taskbar_damage(c);
    return MD_OK;
}

int md_surface_set_flags(md_compositor_t *c, uint32_t id, uint32_t flags)
{
    md_surface_t *s = md_surface_find(c, id);
    md_rect_t oldr;
    if (!s)
        return MD_ERR_NOT_FOUND;
    if (s->flags == flags)
        return MD_OK;
    md_surface_outer_rect(c, s, &oldr);
    if (s->visible && !s->minimized)
        md_damage_add(c, oldr);
    s->flags = flags;
    md_surface_damage_bounds(c, s);
    return MD_OK;
}

int md_surface_set_title(md_compositor_t *c, uint32_t id, const char *title)
{
    md_surface_t *s = md_surface_find(c, id);
    if (!s)
        return MD_ERR_NOT_FOUND;
    md_copy_str(s->title, (uint32_t)sizeof(s->title), title);
    md_surface_damage_bounds(c, s);
    md_taskbar_damage(c);
    return MD_OK;
}

int md_surface_set_icon(md_compositor_t *c, uint32_t id, const char *icon)
{
    md_surface_t *s = md_surface_find(c, id);
    if (!s) return MD_ERR_NOT_FOUND;
    md_copy_str(s->icon, (uint32_t)sizeof(s->icon), icon);
    md_surface_damage_bounds(c, s);
    return MD_OK;
}

int md_surface_set_buttons(md_compositor_t *c, uint32_t id, uint32_t buttons)
{
    md_surface_t *s = md_surface_find(c, id);
    if (!s) return MD_ERR_NOT_FOUND;
    s->buttons = buttons & MD_BUTTON_ALL;
    md_surface_damage_bounds(c, s);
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
    uint32_t blocker;
    if (idx < 0)
        return MD_ERR_NOT_FOUND;
    if ((uint32_t)idx + 1u >= c->order_count)
        return MD_OK;
    other = c->order[(uint32_t)idx + 1u];
    blocker = md_parent_modal_blocker(c, id);
    if (blocker && other == blocker)
        return MD_OK; /* нельзя поднять заблокированное окно над диалогом */
    c->order[(uint32_t)idx] = other;
    c->order[(uint32_t)idx + 1u] = id;
    s = md_surface_find(c, id);
    if (s && s->visible && !s->minimized)
        md_surface_damage_bounds(c, s);
    md_taskbar_damage(c);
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
        md_surface_damage_bounds(c, s);
    {
        md_surface_t *o = md_surface_find(c, other);
        if (o && o->visible && !o->minimized)
            md_surface_damage_bounds(c, o);
    }
    md_taskbar_damage(c);
    return MD_OK;
}

int md_surface_raise_to_top(md_compositor_t *c, uint32_t id)
{
    while (md_order_index(c, id) >= 0 &&
           (uint32_t)md_order_index(c, id) + 1u < c->order_count) {
        uint32_t blocker = md_parent_modal_blocker(c, id);
        if (blocker) {
            int bidx = md_order_index(c, blocker);
            int idx = md_order_index(c, id);
            if (bidx < 0 || idx < 0 || idx + 1 >= bidx)
                break;
        }
        if (md_surface_raise(c, id) != MD_OK)
            break;
    }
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
        md_surface_damage_bounds(c, s);
    md_taskbar_damage(c);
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
        md_surface_damage_bounds(c, s);
    md_taskbar_damage(c);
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
    uint32_t old_id;
    uint32_t modal;
    md_surface_t *s;
    if (!c)
        return MD_ERR_INVALID;
    modal = md_modal_surface_id(c);
    if (modal && id != modal)
        return MD_ERR_DENIED;
    if (id != 0u && md_parent_modal_blocker(c, id))
        return MD_ERR_DENIED;
    if (id != 0u && !(s = md_surface_find(c, id)))
        return MD_ERR_NOT_FOUND;
    old_id = c->focus_surface;
    for (i = 0; i < MD_MAX_SURFACES; i++)
        c->surfaces[i].focus = 0;
    c->focus_surface = id;
    s = md_surface_find(c, id);
    if (s) {
        s->focus = 1;
        if (s->visible && !s->minimized)
            md_surface_damage_bounds(c, s);
    }
    if (old_id && old_id != id) {
        md_surface_t *o = md_surface_find(c, old_id);
        if (o && o->visible && !o->minimized)
            md_surface_damage_bounds(c, o);
    }
    md_taskbar_damage(c);
    return MD_OK;
}

uint32_t md_focused(const md_compositor_t *c)
{
    return c ? c->focus_surface : 0u;
}

uint32_t md_modal_surface_id(const md_compositor_t *c)
{
    int i;
    if (!c)
        return 0u;
    for (i = (int)c->order_count - 1; i >= 0; i--) {
        const md_surface_t *s = md_surface_find_const(c, c->order[i]);
        if (s && s->used && s->visible && !s->minimized &&
            (s->flags & MD_SURF_MODAL))
            return s->id;
    }
    return 0u;
}

int md_has_modal(const md_compositor_t *c)
{
    return md_modal_surface_id(c) != 0u;
}

/* Верхний видимый оконно-модальный диалог, который блокирует sid. */
uint32_t md_parent_modal_blocker(const md_compositor_t *c, uint32_t sid)
{
    int i;
    if (!c || !sid)
        return 0u;
    for (i = (int)c->order_count - 1; i >= 0; i--) {
        const md_surface_t *s = md_surface_find_const(c, c->order[i]);
        if (!s || !s->used || !s->visible || s->minimized)
            continue;
        if ((s->flags & MD_SURF_PARENT_MODAL) &&
            s->parent_surface == sid)
            return s->id;
    }
    return 0u;
}

int md_surface_set_parent(md_compositor_t *c, uint32_t id, uint32_t parent_id)
{
    md_surface_t *s = md_surface_find(c, id);
    md_surface_t *p;
    md_rect_t pr;
    if (!c || !s)
        return MD_ERR_NOT_FOUND;
    if (parent_id == id)
        return MD_ERR_INVALID;
    if (parent_id && !(p = md_surface_find(c, parent_id)))
        return MD_ERR_NOT_FOUND;
    s->parent_surface = parent_id;
    if (parent_id) {
        p = md_surface_find(c, parent_id);
        if (p && p->visible && !p->minimized) {
            md_surface_outer_rect(c, p, &pr);
            md_damage_add(c, pr);
        }
        if (md_order_index(c, id) < md_order_index(c, parent_id))
            (void)md_surface_place_above(c, id, parent_id);
    }
    return MD_OK;
}

uint32_t md_surface_top_by_owner(const md_compositor_t *c, int32_t owner_pid,
                                 uint32_t exclude_id)
{
    int pass, i;
    if (!c || owner_pid <= 0)
        return 0u;
    for (pass = 0; pass < 2; pass++) {
        for (i = (int)c->order_count - 1; i >= 0; i--) {
            const md_surface_t *s = md_surface_find_const(c, c->order[i]);
            if (!s || !s->used || s->id == exclude_id ||
                s->owner_pid != owner_pid || !s->visible || s->minimized)
                continue;
            if (pass == 0 && (s->flags & MD_SURF_DIALOG))
                continue;
            return s->id;
        }
    }
    return 0u;
}

static uint32_t md_filter_blocked_target(const md_compositor_t *c,
                                         uint32_t target)
{
    if (target && md_parent_modal_blocker(c, target))
        return 0u;
    return target;
}

static uint32_t md_input_target(md_compositor_t *c)
{
    uint32_t mid = md_modal_surface_id(c);
    if (mid) {
        const md_surface_t *ms;
        md_rect_t r;
        if (c->pointer_grab == mid || c->grab_surface == mid)
            return mid;
        ms = md_surface_find_const(c, mid);
        if (!ms)
            return 0u;
        md_surface_outer_rect(c, ms, &r);
        if (c->pointer_x >= r.x && c->pointer_y >= r.y &&
            (uint32_t)(c->pointer_x - r.x) < r.w &&
            (uint32_t)(c->pointer_y - r.y) < r.h)
            return mid;
        return 0u;
    }
    if (c->pointer_grab)
        return md_filter_blocked_target(c, c->pointer_grab);
    if (c->grab_surface && c->buttons)
        return md_filter_blocked_target(c, c->grab_surface);
    return md_filter_blocked_target(c,
        md_surface_at(c, c->pointer_x, c->pointer_y));
}

uint32_t md_surface_at(const md_compositor_t *c, int32_t x, int32_t y)
{
    int i;
    if (!c)
        return 0u;
    for (i = (int)c->order_count - 1; i >= 0; i--) {
        const md_surface_t *s = md_surface_find_const(c, c->order[i]);
        md_rect_t r;
        if (!s || !s->visible || s->minimized)
            continue;
        md_surface_outer_rect(c, s, &r);
        if (x >= r.x && y >= r.y &&
            (uint32_t)(x - r.x) < r.w && (uint32_t)(y - r.y) < r.h)
            return s->id;
    }
    return 0u;
}

static void md_title_button_set(md_rect_t *r, int32_t x, int32_t y,
                                int32_t bw, int32_t bh,
                                const md_rect_t *title)
{
    if (!r || !title)
        return;
    if (x < title->x) {
        bw -= title->x - x;
        x = title->x;
    }
    if (x + bw > title->x + (int32_t)title->w)
        bw = title->x + (int32_t)title->w - x;
    if (bw <= 0 || bh <= 0) {
        *r = (md_rect_t){0, 0, 0, 0};
        return;
    }
    r->x = x;
    r->y = y;
    r->w = (uint32_t)bw;
    r->h = (uint32_t)bh;
}

static void md_title_button_rects(const md_compositor_t *c,
                                  const md_surface_t *s,
                                  md_rect_t *min_r, md_rect_t *max_r,
                                  md_rect_t *close_r)
{
    md_rect_t outer, title;
    int32_t bw, bh, gap, by, right;
    if (!c || !s || !min_r || !max_r || !close_r)
        return;
    *min_r = *max_r = *close_r = (md_rect_t){0, 0, 0, 0};
    md_surface_outer_rect(c, s, &outer);
    title.x = outer.x + (int32_t)c->theme.border_w;
    title.y = outer.y + (int32_t)c->theme.border_w;
    title.w = outer.w > c->theme.border_w * 2u ?
              outer.w - c->theme.border_w * 2u : 1u;
    title.h = c->theme.titlebar_h > c->theme.border_w ?
              c->theme.titlebar_h - c->theme.border_w : 1u;
    bw = (int32_t)(c->theme.button_w ? c->theme.button_w : 16u);
    bh = (int32_t)(c->theme.button_h ? c->theme.button_h : 14u);
    gap = (int32_t)(c->theme.button_gap ? c->theme.button_gap : 2u);
    by = title.y + ((int32_t)title.h > bh ? ((int32_t)title.h - bh) / 2 : 0);
    /* Отступ кнопок от правой границы заголовка — из темы (по умолчанию 2). */
    right = title.x + (int32_t)title.w - gap;
    if (s->buttons & MD_BUTTON_CLOSE) {
        md_title_button_set(close_r, right - bw, by, bw, bh, &title);
        right = close_r->x - gap;
    }
    if (s->buttons & MD_BUTTON_MAX) {
        md_title_button_set(max_r, right - bw, by, bw, bh, &title);
        right = max_r->x - gap;
    }
    if (s->buttons & MD_BUTTON_MIN) {
        md_title_button_set(min_r, right - bw, by, bw, bh, &title);
    }
}

static int md_rect_contains(const md_rect_t *r, int32_t x, int32_t y)
{
    return r && x >= r->x && y >= r->y &&
           (uint32_t)(x - r->x) < r->w && (uint32_t)(y - r->y) < r->h;
}

int md_window_hit(const md_compositor_t *c, int32_t x, int32_t y,
                  uint32_t *surface_id, int *part)
{
    int i;
    if (surface_id)
        *surface_id = 0u;
    if (part)
        *part = MD_HIT_NONE;
    if (!c)
        return 0;
    if (c->shell_ui && !c->external_shell && c->height &&
        c->theme.taskbar_h && y >= 0 &&
        (uint32_t)y >= c->height - c->theme.taskbar_h)
        return 0;
    for (i = (int)c->order_count - 1; i >= 0; i--) {
        const md_surface_t *s = md_surface_find_const(c, c->order[i]);
        md_rect_t outer, content;
        if (!s || !s->visible || s->minimized)
            continue;
        md_surface_outer_rect(c, s, &outer);
        if (!md_rect_contains(&outer, x, y))
            continue;
        content = md_surface_rect(s);
        if (!(s->flags & MD_SURF_DECORATED) ||
            (s->flags & MD_SURF_FULLSCREEN)) {
            if (surface_id) *surface_id = s->id;
            if (part) *part = MD_HIT_CONTENT;
            return 1;
        }
        {
            int32_t x0 = outer.x, y0 = outer.y;
            int32_t x1 = outer.x + (int32_t)outer.w;
            int32_t y1 = outer.y + (int32_t)outer.h;
            int l = x - x0 < 5, r = x1 - x - 1 < 5;
            int t = y - y0 < 5, b = y1 - y - 1 < 5;
            if (!(s->flags & MD_SURF_DIALOG) && (l || r || t || b)) {
                int p = MD_HIT_NONE;
                if (b && r) p = MD_HIT_RESIZE_SE;
                else if (b && l) p = MD_HIT_RESIZE_SW;
                else if (t && r) p = MD_HIT_RESIZE_NE;
                else if (t && l) p = MD_HIT_RESIZE_NW;
                else if (r) p = MD_HIT_RESIZE_E;
                else if (l) p = MD_HIT_RESIZE_W;
                else if (b) p = MD_HIT_RESIZE_S;
                else if (t) p = MD_HIT_RESIZE_N;
                if (p != MD_HIT_NONE) {
                    if (surface_id) *surface_id = s->id;
                    if (part) *part = p;
                    return 1;
                }
            }
        }
        if (md_rect_contains(&content, x, y)) {
            if (surface_id) *surface_id = s->id;
            if (part) *part = MD_HIT_CONTENT;
            return 1;
        }
        {
            md_rect_t min_r, max_r, close_r;
            md_rect_t title = { outer.x + (int32_t)c->theme.border_w,
                                outer.y + (int32_t)c->theme.border_w,
                                s->width, c->theme.titlebar_h > c->theme.border_w ?
                                c->theme.titlebar_h - c->theme.border_w : 1u };
            md_title_button_rects(c, s, &min_r, &max_r, &close_r);
            if ((s->buttons & MD_BUTTON_CLOSE) && md_rect_contains(&close_r, x, y)) {
                if (surface_id) *surface_id = s->id;
                if (part) *part = MD_HIT_CLOSE;
                return 1;
            }
            if ((s->buttons & MD_BUTTON_MAX) && md_rect_contains(&max_r, x, y)) {
                if (surface_id) *surface_id = s->id;
                if (part) *part = MD_HIT_MAX;
                return 1;
            }
            if ((s->buttons & MD_BUTTON_MIN) && md_rect_contains(&min_r, x, y)) {
                if (surface_id) *surface_id = s->id;
                if (part) *part = MD_HIT_MIN;
                return 1;
            }
            if (md_rect_contains(&title, x, y)) {
                if (surface_id) *surface_id = s->id;
                if (part) *part = MD_HIT_TITLE;
                return 1;
            }
        }
    }
    return 0;
}

static uint32_t md_taskbar_window_count(const md_compositor_t *c)
{
    uint32_t i, n = 0;
    if (!c)
        return 0;
    for (i = 0; i < MD_MAX_SURFACES; i++)
        if (c->surfaces[i].used && c->surfaces[i].visible)
            n++;
    return n;
}

static int md_taskbar_start_rect(const md_compositor_t *c, md_rect_t *out)
{
    int32_t inset;
    if (!c || !out || !c->theme.taskbar_h)
        return 0;
    inset = (int32_t)(c->theme.taskbar_gap ? c->theme.taskbar_gap : 4u);
    out->x = 2;
    out->y = (int32_t)c->height - (int32_t)c->theme.taskbar_h + inset;
    out->w = c->theme.taskbar_start_w ? c->theme.taskbar_start_w : 76u;
    out->h = c->theme.taskbar_h > (uint32_t)(inset * 2) ?
             c->theme.taskbar_h - (uint32_t)(inset * 2) : 1u;
    return 1;
}

static int32_t md_taskbar_tray_w(const md_compositor_t *c)
{
    int32_t w = 8;
    if (!c)
        return w;
    if (c->taskbar_text[0])
        w += 170;
    if (c->taskbar_clock[0])
        w += (int32_t)(c->theme.clock_w ? c->theme.clock_w : 132u);
    return w;
}

static int md_taskbar_item_rect(const md_compositor_t *c, uint32_t id,
                                md_rect_t *out)
{
    uint32_t i, idx = 0, total;
    md_rect_t r, sr;
    int32_t start_w, gap, tray_w, avail, bw;
    if (!c || !out || !c->shell_ui || c->external_shell || !c->width ||
        !c->height || !c->theme.taskbar_h || !md_taskbar_start_rect(c, &sr))
        return 0;
    total = md_taskbar_window_count(c);
    if (!total)
        return 0;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        const md_surface_t *s = &c->surfaces[i];
        if (!s->used || !s->visible)
            continue;
        if (s->id == id)
            break;
        idx++;
    }
    if (i >= MD_MAX_SURFACES)
        return 0;
    gap = (int32_t)(c->theme.taskbar_gap ? c->theme.taskbar_gap : 4u);
    start_w = sr.x + (int32_t)sr.w + gap;
    tray_w = md_taskbar_tray_w(c);
    avail = (int32_t)c->width - start_w - tray_w;
    if (avail < 56)
        avail = 56;
    bw = avail / (int32_t)total;
    if (bw > 160) bw = 160;
    if (bw < 56) bw = 56;
    r.x = start_w + (int32_t)idx * (bw + gap);
    if (r.x + bw > (int32_t)c->width - tray_w)
        r.x = (int32_t)c->width - tray_w - bw;
    r.y = sr.y;
    r.w = (uint32_t)bw;
    r.h = sr.h;
    *out = r;
    return 1;
}

int md_taskbar_hit(const md_compositor_t *c, int32_t x, int32_t y,
                   uint32_t *surface_id, int *kind)
{
    uint32_t i;
    if (surface_id) *surface_id = 0u;
    if (kind) *kind = MD_TASKBAR_NONE;
    if (!c || !c->shell_ui || c->external_shell || !c->width || !c->height ||
        !c->theme.taskbar_h)
        return 0;
    if ((uint32_t)y < c->height - c->theme.taskbar_h || y < 0 ||
        (uint32_t)x >= c->width)
        return 0;
    {
        md_rect_t sr;
        if (md_taskbar_start_rect(c, &sr) && md_rect_contains(&sr, x, y)) {
            if (kind) *kind = MD_TASKBAR_START;
            return 1;
        }
    }
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        const md_surface_t *s = &c->surfaces[i];
        md_rect_t r;
        if (!s->used || !s->visible)
            continue;
        if (!md_taskbar_item_rect(c, s->id, &r))
            continue;
        if (md_rect_contains(&r, x, y)) {
            if (surface_id) *surface_id = s->id;
            if (kind) *kind = MD_TASKBAR_WINDOW;
            return 1;
        }
    }
    return 0;
}

int md_surface_toggle_maximize(md_compositor_t *c, uint32_t id)
{
    md_surface_t *s = md_surface_find(c, id);
    int32_t nx, ny;
    uint32_t nw, nh;
    if (!c || !s)
        return MD_ERR_NOT_FOUND;
    if (!(s->flags & MD_SURF_DECORATED) || (s->flags & MD_SURF_FULLSCREEN) ||
        (s->flags & MD_SURF_DIALOG))
        return MD_ERR_UNSUPPORTED;
    if (!s->maximized) {
        uint32_t bx = c->theme.border_w;
        uint32_t by = c->theme.titlebar_h + c->theme.title_gap;
        uint32_t bw = c->width > bx * 2u ? c->width - bx * 2u : 1u;
        uint32_t bh = c->height > by + c->theme.taskbar_h + c->theme.border_w
                          ? c->height - by - c->theme.taskbar_h - c->theme.border_w
                          : 1u;
        if (!bw) bw = 1u;
        if (!bh) bh = 1u;
        s->saved_x = s->x;
        s->saved_y = s->y;
        s->saved_w = s->width;
        s->saved_h = s->height;
        s->maximized = 1;
        s->flags |= MD_SURF_MAXIMIZED;
        nx = (int32_t)bx;
        ny = (int32_t)by;
        nw = bw;
        nh = bh;
    } else {
        s->maximized = 0;
        s->flags &= ~MD_SURF_MAXIMIZED;
        nx = s->saved_x;
        ny = s->saved_y;
        nw = s->saved_w ? s->saved_w : s->width;
        nh = s->saved_h ? s->saved_h : s->height;
    }
    (void)md_surface_move(c, id, nx, ny);
    if (nw != s->width || nh != s->height)
        (void)md_surface_resize_keep_buffers(c, id, nw, nh);
    md_taskbar_damage(c);
    return MD_OK;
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

/* Fence ещё нужен какой-либо поверхности/буферу как acquire-fence:
 * вытеснять такие записи нельзя, иначе клиентский клиентский буфер
 * навсегда застрянет в ожидании. */
static int md_fence_is_referenced(const md_compositor_t *c, uint32_t fence_id)
{
    uint32_t si, bi;
    if (!c || fence_id == 0u)
        return 0;
    for (si = 0u; si < MD_MAX_SURFACES; si++) {
        const md_surface_t *s = &c->surfaces[si];
        if (!s->used)
            continue;
        if (s->acquire_fence_id == fence_id)
            return 1;
        for (bi = 0u; bi < s->buffer_count && bi < MD_MAX_BUFFERS; bi++) {
            if (s->buffers[bi].acquire_fence_id == fence_id)
                return 1;
        }
    }
    return 0;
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
        /* Сначала освобождаем место за счёт самых старых fence, которые
         * уже никем не используются. Если таких нет — вытесняем самый
         * старый, но сохраняем последний (свежий) fence. */
        uint32_t victim = 0u;
        for (i = 0u; i < c->signaled_fence_count; i++) {
            if (!md_fence_is_referenced(c, c->signaled_fences[i])) {
                victim = i;
                break;
            }
        }
        if (victim == c->signaled_fence_count)
            victim = 0u;
        for (i = victim + 1u; i < c->signaled_fence_count; i++)
            c->signaled_fences[i - 1u] = c->signaled_fences[i];
        c->signaled_fence_count--;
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

int md_buffer_from_mem(md_buffer_t *out, const delta_mem_call_t *info,
                       void *pixels)
{
    uint32_t i;
    if (!out || !info || !pixels || info->width == 0u ||
        info->height == 0u || info->pitch == 0u)
        return MD_ERR_INVALID;
    for (i = 0u; i < (uint32_t)sizeof(*out); i++)
        ((uint8_t *)out)[i] = 0;
    out->pixels = pixels;
    out->width = info->width;
    out->height = info->height;
    out->pitch = info->pitch;
    out->format = info->format <= DELTA_FMT_ARGB8888_LE ? info->format : DELTA_FMT_XRGB8888_LE;
    out->size = info->size_bytes;
    out->mem_id = info->mem_id;
    return MD_OK;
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
    if (s->buffer_count >= MD_MAX_BUFFERS) {
        /* После resize_keep_buffers старые буферы имеют прежние размеры.
         * Новый ATTACH вытесняет устаревший слот (предпочитая не текущий
         * отображаемый), чтобы клиент мог привязать новые буферы. */
        int victim = -1;
        for (i = 0; i < s->buffer_count && i < MD_MAX_BUFFERS; i++) {
            if (!s->buffers[i].pixels ||
                s->buffers[i].width != buf->width ||
                s->buffers[i].height != buf->height) {
                if ((int)i != (int)s->current_buffer) {
                    victim = (int)i;
                    break;
                }
                victim = (int)i;
            }
        }
        if (victim < 0)
            return MD_ERR_QUEUE_FULL;
        s->buffers[victim] = *buf;
        s->buffers[victim].in_use = 0;
        return victim;
    }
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
#ifdef MD_PERF_DEFINED
    uint32_t perf_t0 = delta_perf_now_us();
#endif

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
        c->frames_dropped++;
        /* Пропущенный коммит мог оставить текущий FB без части damage —
         * следующий показ обязан перерисовать полный кадр. */
        c->damage_full = 1;
        return MD_ERR_BUSY;
    }
    if (s->pending_count >= MD_MAX_PENDING) {
        /* Детерминированный backpressure: новый кадр не принимается,
         * пока очередь pending не освободится через compose. */
        c->dropped_commits++;
        c->frames_dropped++;
        c->damage_full = 1;
        return MD_ERR_QUEUE_FULL;
    }
    {
        uint32_t slot = s->pending_count;
        s->pending_buffer[slot] = buffer_index;
        s->pending_seq[slot] = commit_seq;
        s->pending_count++;
        md_region_reset(&s->pending_damage[slot]);
        s->buffers[buffer_index].release_fence_id = 0u;
        s->buffers[buffer_index].commit_seq = commit_seq;
        s->buffers[buffer_index].acquire_fence_id = acquire_fence_id;
        s->buffers[buffer_index].in_use++;
        s->last_commit_seq = commit_seq;
        s->acquire_fence_id = acquire_fence_id;
        c->commits++;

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
                md_region_add_rect(&s->pending_damage[slot], sr);
            }
        }
        /* Полный кадр только для первого кадра (в т.ч. после resize) или
         * явного COMмита без damage; частичный damage сохраняется как есть
         * и попадёт в композит в md_apply_pending_commits(). */
        if (first_frame || damage_count == 0u ||
            md_region_empty(&s->pending_damage[slot])) {
            md_rect_t full = md_surface_rect(s);
            md_surface_clip_rect(s, &full);
            if (!md_rect_empty(&full)) {
                md_region_reset(&s->pending_damage[slot]);
                md_region_add_rect(&s->pending_damage[slot], full);
            }
        }
        c->damage_rects += s->pending_damage[slot].count;
        c->damage_area_px += md_region_area(&s->pending_damage[slot]);
    }
#ifdef MD_PERF_DEFINED
    delta_perf_record(METEORIT_PERF_SERVER_COMMIT,
                      delta_perf_now_us() - perf_t0,
                      (uint32_t)(damage_count * sizeof(md_rect_t)));
#endif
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

void md_note_frame_time(md_compositor_t *c, uint32_t us)
{
    uint32_t n, i;
    if (!c)
        return;
    c->frame_time_last_us = us;
    c->frame_times[c->frame_time_pos] = us;
    c->frame_time_pos = (c->frame_time_pos + 1u) % 32u;
    if (c->frame_time_count < 32u)
        c->frame_time_count++;
    n = c->frame_time_count;
    if (n) {
        uint32_t tmp[32];
        for (i = 0; i < n; i++)
            tmp[i] = c->frame_times[i];
        for (i = 1; i < n; i++) {
            uint32_t v = tmp[i], j = i;
            while (j > 0u && tmp[j - 1u] > v) {
                tmp[j] = tmp[j - 1u];
                j--;
            }
            tmp[j] = v;
        }
        c->frame_time_p95_us = tmp[(n * 95u + 99u) / 100u - 1u];
        if (c->frame_time_last_us)
            c->fps_x100 = (100000000u / c->frame_time_last_us);
    }
}

void md_note_flip_latency(md_compositor_t *c, uint32_t us)
{
    if (c)
        c->flip_latency_us = us;
}

void md_note_present(md_compositor_t *c)
{
    if (c)
        c->frames_presented++;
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
    if (b->format == DELTA_FMT_XRGB8888_LE) {
        /* Храним 0xAARRGGBB в памяти как B,G,R,A (little endian). */
        return v;
    }
    if (b->format == DELTA_FMT_XBGR8888_LE) {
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
    if (format == DELTA_FMT_XBGR8888_LE) {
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
    if (format == DELTA_FMT_XBGR8888_LE)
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
    return 0xFF000000u |
           (m2d_div255(r) << 16) |
           (m2d_div255(g) << 8) |
           m2d_div255(b);
}

static void md_draw_surface(md_compositor_t *c, const md_surface_t *s,
                            md_rect_t clip);

static void md_fill_clip(md_compositor_t *c, md_rect_t r, uint32_t color,
                        md_rect_t clip)
{
    md_rect_t out;
    uint32_t raw, bw, bh;
    int32_t y;
    if (!c || !c->fb)
        return;
    /* L1.1: при рендере в кэш-поверхность координаты сдвигаются к её
     * началу и ограничиваются её размерами. */
    if (c->draw_off_x || c->draw_off_y) {
        r.x -= c->draw_off_x;
        r.y -= c->draw_off_y;
        clip.x -= c->draw_off_x;
        clip.y -= c->draw_off_y;
    }
    bw = c->draw_bounds_w ? c->draw_bounds_w : c->width;
    bh = c->draw_bounds_h ? c->draw_bounds_h : c->height;
    if (!md_rect_intersect(&r, &clip, &out))
        return;
    if (out.x < 0) {
        out.w += (uint32_t)out.x;
        out.x = 0;
    }
    if (out.y < 0) {
        out.h += (uint32_t)out.y;
        out.y = 0;
    }
    if ((uint32_t)out.x >= bw || (uint32_t)out.y >= bh ||
        out.w == 0u || out.h == 0u)
        return;
    if ((uint32_t)out.x + out.w > bw)
        out.w = bw - (uint32_t)out.x;
    if ((uint32_t)out.y + out.h > bh)
        out.h = bh - (uint32_t)out.y;
    raw = m2d_pack(color, c->format == DELTA_FMT_XBGR8888_LE ? 1u : 0u);
    c->pixels_cleared += out.w * out.h;
    for (y = out.y; y < out.y + (int32_t)out.h; y++) {
        uint32_t *dst = (uint32_t *)
            ((uint8_t *)c->fb + (uint64_t)(uint32_t)y * c->pitch) + out.x;
        m2d_fill_row(dst, 0u, out.w, raw);
    }
}

static void md_bevel_clip(md_compositor_t *c, md_rect_t r, uint32_t bg,
                          uint32_t light, uint32_t shadow, uint32_t dark,
                          int sunken, md_rect_t clip)
{
    md_rect_t t;
    if (!c || r.w < 2u || r.h < 2u)
        return;
    md_fill_clip(c, r, bg, clip);
    if (!sunken) {
        md_fill_clip(c, (md_rect_t){r.x, r.y, r.w, 1}, light, clip);
        md_fill_clip(c, (md_rect_t){r.x, r.y, 1, r.h}, light, clip);
        md_fill_clip(c, (md_rect_t){r.x, r.y + (int32_t)r.h - 2,
                                     r.w, 2}, shadow, clip);
        md_fill_clip(c, (md_rect_t){r.x + (int32_t)r.w - 2, r.y,
                                     2, r.h}, dark, clip);
    } else {
        md_fill_clip(c, (md_rect_t){r.x, r.y, r.w, 1}, shadow, clip);
        md_fill_clip(c, (md_rect_t){r.x, r.y, 1, r.h}, shadow, clip);
        md_fill_clip(c, (md_rect_t){r.x, r.y + (int32_t)r.h - 1,
                                     r.w, 1}, light, clip);
        md_fill_clip(c, (md_rect_t){r.x + (int32_t)r.w - 1, r.y,
                                     1, r.h}, light, clip);
    }
    (void)t;
}

static uint32_t md_utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t cp;
    if (!p || !*p) return 0;
    if (p[0] < 0x80u) { cp = p[0]; *pp += 1; return cp; }
    if ((p[0] & 0xE0u) == 0xC0u && p[1]) {
        cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        *pp += 2; return cp;
    }
    if ((p[0] & 0xF0u) == 0xE0u && p[1] && p[2]) {
        cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
             ((uint32_t)(p[1] & 0x3Fu) << 6) | (uint32_t)(p[2] & 0x3Fu);
        *pp += 3; return cp;
    }
    if ((p[0] & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) {
        cp = ((uint32_t)(p[0] & 0x07u) << 18) |
             ((uint32_t)(p[1] & 0x3Fu) << 12) |
             ((uint32_t)(p[2] & 0x3Fu) << 6) | (uint32_t)(p[3] & 0x3Fu);
        *pp += 4; return cp;
    }
    *pp += 1; return '?';
}

static unsigned char md_glyph_rgb[128 * 128 * 3];

/* L1.3: A8-кэш растров глифов (ключ: codepoint + размер px). Растр
 * font.glyph() хранится как одноканальная маска; блендинг — построчно
 * через m2d_blend_mask_row (SSE2, (fg*a+dst*(255-a))>>8). */
#define MD_GLYPH_CACHE 256u
#define MD_GLYPH_HASH 512u
#define MD_GLYPH_MAX_PX 48u
typedef struct md_glyph_entry {
    uint32_t cp;
    uint32_t px;
    int32_t w, h, adv, bx, by;
    uint8_t mask[MD_GLYPH_MAX_PX * MD_GLYPH_MAX_PX];
} md_glyph_entry_t;
static md_glyph_entry_t md_glyph_cache[MD_GLYPH_CACHE];
static int32_t md_glyph_hash[MD_GLYPH_HASH]; /* slot + 1, 0 = пусто */
static uint32_t md_glyph_count;

static void md_glyph_cache_reset(void)
{
    md_glyph_count = 0u;
    md_zero(md_glyph_hash, (uint32_t)sizeof(md_glyph_hash));
}

static uint32_t md_glyph_slot(uint32_t cp, uint32_t px)
{
    return ((cp * 2654435761u) ^ (px * 40503u)) & (MD_GLYPH_HASH - 1u);
}

static md_glyph_entry_t *md_glyph_find(uint32_t cp, uint32_t px)
{
    uint32_t s = md_glyph_slot(cp, px);
    uint32_t probes = 0u;
    while (probes < MD_GLYPH_HASH) {
        int32_t slot = md_glyph_hash[s];
        md_glyph_entry_t *e;
        if (!slot)
            return 0;
        e = &md_glyph_cache[slot - 1];
        if (e->cp == cp && e->px == px)
            return e;
        s = (s + 1u) & (MD_GLYPH_HASH - 1u);
        probes++;
    }
    return 0;
}

static md_glyph_entry_t *md_glyph_lookup(md_compositor_t *c, uint32_t cp,
                                         int32_t px)
{
    int w = 0, h = 0, adv = 0, bx = 0, by = 0;
    uint32_t s, probes = 0u, slot = 0u;
    md_glyph_entry_t *e;
    if (!c || !c->font.glyph || !c->font_ctx)
        return 0;
    e = md_glyph_find(cp, (uint32_t)px);
    if (e)
        return e;
    if (md_glyph_count >= MD_GLYPH_CACHE)
        return 0;
    if (!c->font.glyph(c->font_ctx, cp, px, md_glyph_rgb,
                       &w, &h, &adv, &bx, &by) || w <= 0 || h <= 0 ||
        w > (int32_t)MD_GLYPH_MAX_PX || h > (int32_t)MD_GLYPH_MAX_PX)
        return 0;
    s = md_glyph_slot(cp, (uint32_t)px);
    while (probes < MD_GLYPH_HASH && md_glyph_hash[s] != 0) {
        e = &md_glyph_cache[md_glyph_hash[s] - 1];
        if (e->cp == cp && e->px == (uint32_t)px)
            return e;
        s = (s + 1u) & (MD_GLYPH_HASH - 1u);
        probes++;
    }
    if (probes >= MD_GLYPH_HASH)
        return 0;
    slot = md_glyph_count++;
    e = &md_glyph_cache[slot];
    e->cp = cp;
    e->px = (uint32_t)px;
    e->w = w;
    e->h = h;
    e->adv = adv;
    e->bx = bx;
    e->by = by;
    {
        int32_t y, x;
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                const unsigned char *p = md_glyph_rgb +
                    ((size_t)(uint32_t)y * (size_t)(uint32_t)w +
                     (size_t)(uint32_t)x) * 3u;
                e->mask[(uint32_t)y * MD_GLYPH_MAX_PX + (uint32_t)x] =
                    (uint8_t)((p[0] + p[1] + p[2]) / 3u);
            }
        }
    }
    md_glyph_hash[s] = (int32_t)(slot + 1u);
    return e;
}

static int32_t md_font_h_px(const md_compositor_t *c, uint32_t fpx)
{
    if (!fpx) fpx = 12u;
    if (c && c->font.ascent && c->font.descent) {
        int32_t a = c->font.ascent(c->font_ctx, (int)fpx);
        int32_t d = c->font.descent(c->font_ctx, (int)fpx);
        if (d < 0) d = -d;
        if (a > 0 && a + d > 0)
            return a + d;
    }
    /* Без TrueType-бэкенда используется встроенный битмап 5x12. */
    if (!c || (!c->font.glyph && !c->font.metrics))
        return 12;
    return (int32_t)fpx;
}

static int32_t md_text_width_px(md_compositor_t *c, const char *str,
                                uint32_t fpx)
{
    int32_t total = 0;
    const char *p = str;
    if (!str) return 0;
    if (c && c->font.metrics && c->font_ctx) {
        int px = (int)(fpx ? fpx : 12u);
        while (*p) {
            uint32_t cp = md_utf8_next(&p);
            int w = 0, h = 0, adv = 0, bx = 0, by = 0;
            if (cp == ' ') { total += px / 3 + 1; continue; }
            if (c->font.metrics(c->font_ctx, cp, px, &w, &h, &adv,
                                &bx, &by)) {
                total += adv > 0 ? adv : px / 2;
            } else {
                total += px / 2;
            }
        }
        return total ? total - 1 : 0;
    }
    if (c && c->font.glyph && c->font_ctx) {
        int px = (int)(fpx ? fpx : 12u);
        while (*p) {
            uint32_t cp = md_utf8_next(&p);
            int w = 0, h = 0, adv = 0, bx = 0, by = 0;
            if (cp == ' ') { total += px / 3 + 1; continue; }
            if (c->font.glyph(c->font_ctx, cp, px, md_glyph_rgb,
                              &w, &h, &adv, &bx, &by)) {
                total += adv > 0 ? adv : px / 2;
            } else {
                total += px / 2;
            }
        }
        return total ? total - 1 : 0;
    }
    {
        uint32_t n = 0;
        while (str[n]) n++;
        return (int32_t)(n ? n * 6u - 1u : 0u);
    }
}

static void md_draw_text_clip_px(md_compositor_t *c, int32_t x, int32_t y,
                                 const char *str, uint32_t fg, md_rect_t clip,
                                 int32_t max_w, uint32_t fpx)
{
    int32_t cx;
    uint32_t bw, bh;
    if (!c || !c->fb || !str)
        return;
    if (c->draw_off_x || c->draw_off_y) {
        x -= c->draw_off_x;
        y -= c->draw_off_y;
        clip.x -= c->draw_off_x;
        clip.y -= c->draw_off_y;
    }
    cx = x;
    bw = c->draw_bounds_w ? c->draw_bounds_w : c->width;
    bh = c->draw_bounds_h ? c->draw_bounds_h : c->height;
    /* 9.6.1: не растрировать глифы вне damage/clip (полоса taskbar/заголовок
     * окна вне прокручиваемых строк). */
    {
        int32_t w = max_w > 0 ? max_w : (int32_t)(bw ? bw : 1u);
        md_rect_t tb = { x, y, (uint32_t)w,
                         (uint32_t)md_font_h_px(c, fpx) };
        if (max_w <= 0 && bw)
            tb.w = bw;
        if (!md_rect_touch(&tb, &clip))
            return;
    }
    if (c->font.glyph && c->font_ctx) {
        int px = (int)(fpx ? fpx : 12u);
        uint32_t fr = (fg >> 16) & 255u;
        uint32_t fgg = (fg >> 8) & 255u;
        uint32_t fb = fg & 255u;
        int xbgr = (c->format == DELTA_FMT_XBGR8888_LE);
        uint32_t fg_packed = xbgr ?
            (0xFF000000u | (fb << 16) | (fgg << 8) | fr) :
            (0xFF000000u | (fr << 16) | (fgg << 8) | fb);
        int32_t x_limit = max_w > 0 ? x + max_w : (int32_t)bw;
        const char *p = str;
        if (clip.w == 0u || clip.h == 0u)
            return;
        while (*p && (max_w <= 0 || cx < x_limit)) {
            uint32_t cp = md_utf8_next(&p);
            md_glyph_entry_t *g;
            int gx, gy, gx1, gy1, x0, y0, x1, y1, yy;
            if (cp == ' ') { cx += px / 3 + 1; continue; }
            g = md_glyph_lookup(c, cp, px);
            if (!g) {
                int w = 0, h = 0, adv = 0, bx = 0, by = 0;
                if (c->font.metrics)
                    (void)c->font.metrics(c->font_ctx, cp, px,
                                          &w, &h, &adv, &bx, &by);
                cx += adv > 0 ? adv : px / 2;
                continue;
            }
            gx = cx + g->bx;
            gy = y + g->by;
            gx1 = gx + g->w;
            gy1 = gy + g->h;
            x0 = gx < clip.x ? clip.x : gx;
            y0 = gy < clip.y ? clip.y : gy;
            x1 = gx1 > clip.x + (int32_t)clip.w ?
                 clip.x + (int32_t)clip.w : gx1;
            y1 = gy1 > clip.y + (int32_t)clip.h ?
                 clip.y + (int32_t)clip.h : gy1;
            if (x1 > x_limit) x1 = x_limit;
            if ((int32_t)x1 > (int32_t)bw) x1 = (int32_t)bw;
            if (y1 > (int32_t)bh) y1 = (int32_t)bh;
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > x0 && y1 > y0) {
                for (yy = y0; yy < y1; yy++) {
                    const uint8_t *mrow = g->mask +
                        (uint32_t)(yy - gy) * MD_GLYPH_MAX_PX +
                        (uint32_t)(x0 - gx);
                    uint32_t *drow = (uint32_t *)
                        ((uint8_t *)c->fb +
                         (uint64_t)(uint32_t)yy * c->pitch) + (uint32_t)x0;
                    (void)m2d_blend_mask_row(
                        drow, mrow, (unsigned)(x1 - x0), fg_packed);
                }
            }
            cx += g->adv > 0 ? g->adv : px / 2;
        }
        return;
    }
    {
        int32_t x_limit = max_w > 0 ? x + max_w : (int32_t)bw;
        while (*str && cx < x_limit) {
            unsigned char ch = (unsigned char)*str++;
            uint32_t idx;
            int row, bit;
            if (ch < 0x20u || ch > 0x7Eu)
                ch = '?';
            idx = (uint32_t)(ch - 0x20u);
            if (ch == ' ') { cx += 6; continue; }
            for (row = 0; row < 12; row++) {
                uint8_t bits = wm_font5x12[idx][row];
                for (bit = 0; bit < 5; bit++) {
                    int32_t px = cx + bit;
                    int32_t py = y + row;
                    if ((bits & (1u << bit)) &&
                        px < x_limit &&
                        px >= clip.x && py >= clip.y &&
                        px < clip.x + (int32_t)clip.w &&
                        py < clip.y + (int32_t)clip.h &&
                        px >= 0 && py >= 0 &&
                        (uint32_t)px < bw && (uint32_t)py < bh)
                        md_fb_write(c->fb, c->pitch, c->format, px, py,
                                    fg | 0xFF000000u);
                }
            }
            cx += 6;
        }
    }
}

static void md_draw_icon_clip(md_compositor_t *c, const char *name,
                              int32_t x, int32_t y, int32_t size,
                              md_rect_t clip)
{
    const uint32_t *px = 0;
    int w = 0, h = 0, ix, iy;
    md_rect_t ir;
    uint32_t bw, bh;
    if (!c || !c->fb || !c->icon_ops.resolve ||
        !name || !name[0] || size <= 0)
        return;
    if (c->draw_off_x || c->draw_off_y) {
        x -= c->draw_off_x;
        y -= c->draw_off_y;
        clip.x -= c->draw_off_x;
        clip.y -= c->draw_off_y;
    }
    bw = c->draw_bounds_w ? c->draw_bounds_w : c->width;
    bh = c->draw_bounds_h ? c->draw_bounds_h : c->height;
    ir = (md_rect_t){ x, y, (uint32_t)size, (uint32_t)size };
    if (!md_rect_touch(&ir, &clip))
        return;
    if (!c->icon_ops.resolve(c->icon_ctx, name, &px, &w, &h) ||
        !px || w <= 0 || h <= 0)
        return;
    for (iy = 0; iy < size; iy++) {
        for (ix = 0; ix < size; ix++) {
            int32_t dx = x + ix, dy = y + iy;
            int sx = ix * w / size, sy = iy * h / size;
            uint32_t src = px[sy * w + sx];
            uint32_t a = (src >> 24) & 255u;
            uint32_t dst, out;
            if (!a) continue;
            if (dx < clip.x || dy < clip.y ||
                dx >= clip.x + (int32_t)clip.w ||
                dy >= clip.y + (int32_t)clip.h ||
                dx < 0 || dy < 0 ||
                (uint32_t)dx >= bw || (uint32_t)dy >= bh)
                continue;
            dst = md_fb_read_out(c->fb, c->pitch, c->format, dx, dy);
            out = md_blend(dst, src);
            md_fb_write(c->fb, c->pitch, c->format, dx, dy, out);
        }
    }
}

static void md_draw_button_ex(md_compositor_t *c, md_rect_t r, uint32_t face,
                              uint32_t fg, uint32_t light, uint32_t shadow,
                              uint32_t dark, const char *label, int sunken,
                              int centered, md_rect_t clip,
                              const char *icon, uint32_t font_px,
                              int32_t pad_override)
{
    uint32_t border = c->theme.button_border;
    int hovered = 0, pressed = 0;
    md_rect_t inner = r;
    uint32_t fpx = font_px ? font_px :
                   (c->theme.button_font_px ? c->theme.button_font_px : 12u);
    int32_t pad = pad_override >= 0 ? pad_override :
                  (int32_t)(c->theme.button_pad ? c->theme.button_pad : 4u);
    if (!md_rect_touch(&r, &clip))
        return;
    if (c->pointer_x >= r.x && c->pointer_y >= r.y &&
        (uint32_t)(c->pointer_x - r.x) < r.w &&
        (uint32_t)(c->pointer_y - r.y) < r.h) {
        hovered = 1;
        if (c->buttons & 1u)
            pressed = 1;
    }
    if (pressed) {
        face = c->theme.button_active_bg;
        fg = c->theme.button_active_fg;
        border = c->theme.button_active_border;
        sunken = 1;
    } else if (hovered) {
        face = c->theme.button_hover_bg;
        fg = c->theme.button_hover_fg;
        border = c->theme.button_hover_border;
    }
    if (inner.w > 2u && inner.h > 2u) {
        md_fill_clip(c, inner, border, clip);
        inner.x += 1;
        inner.y += 1;
        inner.w -= 2u;
        inner.h -= 2u;
        md_bevel_clip(c, inner, face, light, shadow, dark, sunken, clip);
    } else {
        md_bevel_clip(c, inner, face, light, shadow, dark, sunken, clip);
    }
    {
        int32_t content_x = r.x + pad;
        int32_t content_w = (int32_t)r.w - 2 * pad - 2;
        if (icon && icon[0]) {
            md_draw_icon_clip(c, icon, content_x,
                              r.y + ((int32_t)r.h - 16) / 2, 16, clip);
            content_x += 20;
            content_w -= 20;
        }
        if (label && label[0] && content_w > 0) {
            int32_t tw = md_text_width_px(c, label, fpx);
            int32_t tx = centered && !icon ?
                         r.x + ((int32_t)r.w - tw) / 2 : content_x;
            int32_t ty = r.y + ((int32_t)r.h - md_font_h_px(c, fpx)) / 2;
            int32_t label_max_w = content_w;
            md_rect_t tclip;
            if (pressed) tx++;
            /* Для центрированной подписи content_w задан от левого края
             * кнопки; у центрированного текста запас справа должен считаться
             * от tx, иначе последняя буква обрезается раньше края кнопки. */
            if (centered && !icon) {
                int32_t avail = r.x + (int32_t)r.w - tx;
                if (avail > 0)
                    label_max_w = avail;
            }
            if (md_rect_intersect(&r, &clip, &tclip))
                md_draw_text_clip_px(c, tx, ty, label, fg, tclip,
                                     label_max_w, fpx);
        }
    }
}

static void md_draw_button(md_compositor_t *c, md_rect_t r, uint32_t face,
                           uint32_t fg, uint32_t light, uint32_t shadow,
                           uint32_t dark, const char *label, int sunken,
                           int centered, md_rect_t clip)
{
    md_draw_button_ex(c, r, face, fg, light, shadow, dark, label, sunken,
                      centered, clip, 0, 0u, -1);
}

static void md_draw_max_restore_glyph(md_compositor_t *c, md_rect_t r,
                                      int restore, uint32_t fg,
                                      md_rect_t clip)
{
    int32_t cx = r.x + (int32_t)r.w / 2;
    int32_t cy = r.y + (int32_t)r.h / 2;
    if (!restore) {
        md_fill_clip(c, (md_rect_t){cx - 4, cy - 4, 9, 1}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 4, cy + 4, 9, 1}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 4, cy - 4, 1, 9}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx + 4, cy - 4, 1, 9}, fg, clip);
    } else {
        /* Restore: два перекрывающихся квадрата. */
        md_fill_clip(c, (md_rect_t){cx - 5, cy - 4, 7, 1}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 5, cy - 4, 1, 6}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 5, cy + 1, 3, 1}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 2, cy - 1, 7, 1}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 2, cy - 1, 1, 7}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx + 4, cy - 1, 1, 7}, fg, clip);
        md_fill_clip(c, (md_rect_t){cx - 2, cy + 5, 7, 1}, fg, clip);
    }
}

static void md_draw_window_deco(md_compositor_t *c, const md_surface_t *s,
                                md_rect_t clip)
{
    md_rect_t outer, title, btn;
    md_rect_t min_r, max_r, close_r;
    uint32_t title_bg, title_fg;
    int active;
    const char *label;
    char fallback[24];
    if (!c || !s || !s->visible || s->minimized)
        return;
    md_surface_outer_rect(c, s, &outer);
    if (!md_rect_touch(&outer, &clip))
        return;
    /* Рисуем рамку/заголовок отдельно от внутренней области: если буфер
     * содержимого непрозрачен, фон под ним не заливается (меньше записи
     * в VRAM примерно в 2 раза). */
    {
        int32_t top_h = s->y - outer.y;
        int32_t left_w = s->x - outer.x;
        int32_t right_x = s->x + (int32_t)s->width;
        int32_t right_w = outer.x + (int32_t)outer.w - right_x;
        int32_t bottom_y = s->y + (int32_t)s->height;
        int32_t bottom_h = outer.y + (int32_t)outer.h - bottom_y;
        if (top_h > 0)
            md_fill_clip(c, (md_rect_t){outer.x, outer.y, outer.w,
                                        (uint32_t)top_h},
                         c->theme.window_bg, clip);
        if (bottom_h > 0)
            md_fill_clip(c, (md_rect_t){outer.x, bottom_y, outer.w,
                                        (uint32_t)bottom_h},
                         c->theme.window_bg, clip);
        if (left_w > 0)
            md_fill_clip(c, (md_rect_t){outer.x, outer.y,
                                        (uint32_t)left_w, outer.h},
                         c->theme.window_bg, clip);
        if (right_w > 0)
            md_fill_clip(c, (md_rect_t){right_x, outer.y,
                                        (uint32_t)right_w, outer.h},
                         c->theme.window_bg, clip);
        /* Объёмная рамка Win98: светлая сверху/слева, тёмная снизу/справа. */
        md_fill_clip(c, (md_rect_t){outer.x, outer.y, outer.w, 1},
                     c->theme.window_light, clip);
        md_fill_clip(c, (md_rect_t){outer.x, outer.y, 1, outer.h},
                     c->theme.window_light, clip);
        md_fill_clip(c, (md_rect_t){outer.x, outer.y + (int32_t)outer.h - 2,
                                    outer.w, 2},
                     c->theme.window_shadow, clip);
        md_fill_clip(c, (md_rect_t){outer.x + (int32_t)outer.w - 2, outer.y,
                                    2, outer.h},
                     c->theme.window_dark, clip);
        if (s->overlay || !md_surface_buffer_opaque(s))
            md_fill_clip(c, (md_rect_t){s->x, s->y, s->width, s->height},
                         c->theme.window_bg, clip);
    }
    title.x = outer.x + (int32_t)c->theme.border_w;
    title.y = outer.y + (int32_t)c->theme.border_w;
    title.w = outer.w > c->theme.border_w * 2u ?
              outer.w - c->theme.border_w * 2u : 1u;
    title.h = c->theme.titlebar_h > c->theme.border_w ?
              c->theme.titlebar_h - c->theme.border_w : 1u;
    active = (c->focus_surface == s->id);
    title_bg = active ? c->theme.title_active_bg : c->theme.title_inactive_bg;
    title_fg = active ? c->theme.title_active_fg : c->theme.title_inactive_fg;
    md_fill_clip(c, title, title_bg, clip);
    md_title_button_rects(c, s, &min_r, &max_r, &close_r);
    {
        const uint32_t *ipx = 0;
        int iw = 0, ih = 0;
        int has_icon = 0;
        if (s->icon[0] && c->icon_ops.resolve &&
            c->icon_ops.resolve(c->icon_ctx, s->icon, &ipx, &iw, &ih) &&
            ipx && iw > 0 && ih > 0)
            has_icon = 1;
        if (has_icon) {
            int32_t isz = 16;
            md_draw_icon_clip(c, s->icon, title.x + 3,
                              title.y + ((int32_t)title.h - isz) / 2,
                              isz, clip);
        }
        if (s->buttons & MD_BUTTON_MIN)
            md_draw_button(c, min_r, c->theme.button_bg,
                           c->theme.button_fg, c->theme.button_light,
                           c->theme.button_shadow, c->theme.button_dark,
                           "_", 0, 1, clip);
        if (s->buttons & MD_BUTTON_MAX) {
            md_draw_button(c, max_r, c->theme.button_bg,
                           c->theme.button_fg, c->theme.button_light,
                           c->theme.button_shadow, c->theme.button_dark,
                           "", 0, 1, clip);
            md_draw_max_restore_glyph(c, max_r,
                                      (s->flags & MD_SURF_MAXIMIZED) != 0,
                                      c->theme.button_fg, clip);
        }
        if (s->buttons & MD_BUTTON_CLOSE)
            md_draw_button(c, close_r, c->theme.button_bg,
                           c->theme.button_fg, c->theme.button_light,
                           c->theme.button_shadow, c->theme.button_dark,
                           "X", 0, 1, clip);
    }
    label = s->title;
    if (!label || !label[0]) {
        md_copy_str(fallback, sizeof(fallback), "window ");
        md_zero(fallback + sizeof(fallback) - 2u, 1u);
        {
            uint32_t id = s->id;
            char num[8];
            uint32_t n = 0;
            if (!id) num[n++] = '0';
            while (id && n < sizeof(num)) {
                num[n++] = (char)('0' + (id % 10u));
                id /= 10u;
            }
            {
                uint32_t pos = 0;
                char tmp[24];
                while (fallback[pos]) { tmp[pos] = fallback[pos]; pos++; }
                while (n && pos + 1u < sizeof(tmp)) tmp[pos++] = num[--n];
                tmp[pos] = '\0';
                md_copy_str(fallback, sizeof(fallback), tmp);
            }
        }
        label = fallback;
    }
    {
        uint32_t fpx = c->theme.title_font_px ? c->theme.title_font_px : 12u;
        int32_t pad = (int32_t)(c->theme.title_pad ? c->theme.title_pad : 4u);
        int32_t gap = (int32_t)(c->theme.button_gap ? c->theme.button_gap : 2u);
        int32_t text_x = title.x + pad;
        int32_t right_limit = title.x + (int32_t)title.w - pad;
        int32_t max_w;
        int has_icon = 0;
        {
            const uint32_t *ipx = 0;
            int iw = 0, ih = 0;
            if (s->icon[0] && c->icon_ops.resolve &&
                c->icon_ops.resolve(c->icon_ctx, s->icon, &ipx, &iw, &ih) &&
                ipx && iw > 0 && ih > 0)
                has_icon = 1;
        }
        if (has_icon) {
            int32_t icon_size = 16;
            text_x = title.x + 3 + icon_size + 4;
        }
        if (s->buttons & MD_BUTTON_MIN) {
            int32_t lx = min_r.x > 0 ? min_r.x : title.x;
            if (lx - gap < right_limit)
                right_limit = lx - gap;
        }
        if (s->buttons & MD_BUTTON_MAX) {
            int32_t lx = max_r.x > 0 ? max_r.x : title.x;
            if (lx - gap < right_limit)
                right_limit = lx - gap;
        }
        if (s->buttons & MD_BUTTON_CLOSE) {
            int32_t lx = close_r.x > 0 ? close_r.x : title.x;
            if (lx - gap < right_limit)
                right_limit = lx - gap;
        }
        max_w = right_limit - text_x;
        if (max_w > 0 && md_rect_touch(&title, &clip)) {
            md_rect_t tclip;
            if (md_rect_intersect(&title, &clip, &tclip))
                md_draw_text_clip_px(c, text_x,
                                     title.y + ((int32_t)title.h -
                                                md_font_h_px(c, fpx)) / 2,
                                     label, title_fg, tclip, max_w, fpx);
        }
    }
    (void)btn;
}

/* L1.1: retained-поверхность декораций окна. Рамка/заголовок/кнопки
 * рисуются один раз в отдельный буфер и перерисовываются только при смене
 * заголовка/фокуса/темы/геометрии/иконки/состояния кнопок. */
static uint64_t md_deco_stamp(const md_compositor_t *c, const md_surface_t *s,
                              md_rect_t outer)
{
    uint64_t h = 1469598103934665603ull;
    int inside = c->pointer_x >= outer.x && c->pointer_y >= outer.y &&
                 c->pointer_x < outer.x + (int32_t)outer.w &&
                 c->pointer_y < outer.y + (int32_t)outer.h;
    h = md_hash_u32(h, s->id);
    h = md_hash_u32(h, s->width);
    h = md_hash_u32(h, s->height);
    h = md_hash_u32(h, s->flags);
    h = md_hash_u32(h, s->buttons);
    h = md_hash_u32(h, c->focus_surface == s->id ? 1u : 0u);
    h = md_hash_u32(h, c->format);
    h = md_hash_u32(h, outer.w);
    h = md_hash_u32(h, outer.h);
    h = md_hash_u32(h, s->overlay ? 1u : 0u);
    h = md_hash_u32(h, md_surface_buffer_opaque(s) ? 1u : 0u);
    h = md_hash_u32(h, c->shell_ui ? 1u : 0u);
    h = md_hash_str(h, s->title);
    h = md_hash_str(h, s->icon);
    h = md_hash_bytes(h, &c->theme, (uint32_t)sizeof(c->theme));
    if (inside) {
        h = md_hash_u32(h, (uint32_t)c->pointer_x);
        h = md_hash_u32(h, (uint32_t)c->pointer_y);
        h = md_hash_u32(h, c->buttons);
    }
    return h;
}

static void md_draw_window(md_compositor_t *c, md_surface_t *s,
                           md_rect_t clip)
{
    md_rect_t outer;
    if (!c || !s || !s->visible || s->minimized)
        return;
    md_surface_outer_rect(c, s, &outer);
    if (!md_rect_touch(&outer, &clip))
        return;
    if (c->alloc_ops.alloc && c->alloc_ops.free && outer.w && outer.h) {
        uint64_t stamp = md_deco_stamp(c, s, outer);
        if (!s->deco_valid || s->deco_w != outer.w ||
            s->deco_h != outer.h || s->deco_format != c->format ||
            s->deco_stamp != stamp) {
            uint32_t bytes = outer.w * outer.h * 4u;
            void *mem = c->alloc_ops.alloc(c->alloc_ops.ctx, bytes);
            if (mem) {
                md_cache_ctx_t ctx;
                if (s->deco_pixels)
                    c->alloc_ops.free(c->alloc_ops.ctx, s->deco_pixels);
                s->deco_pixels = mem;
                s->deco_w = outer.w;
                s->deco_h = outer.h;
                s->deco_pitch = outer.w * 4u;
                s->deco_format = c->format;
                md_zero(mem, bytes);
                md_cache_begin(c, mem, outer.w, outer.h,
                               outer.x, outer.y, &ctx);
                md_draw_window_deco(c, s, outer);
                md_cache_end(c, &ctx);
                s->deco_valid = 1;
                s->deco_stamp = stamp;
            } else {
                s->deco_valid = 0;
            }
        }
        if (s->deco_valid && s->deco_pixels) {
            if (md_surface_buffer_opaque(s) && !s->overlay) {
                int32_t top_h = s->y - outer.y;
                int32_t left_w = s->x - outer.x;
                int32_t right_x = s->x + (int32_t)s->width;
                int32_t right_w = outer.x + (int32_t)outer.w - right_x;
                int32_t bottom_y = s->y + (int32_t)s->height;
                int32_t bottom_h = outer.y + (int32_t)outer.h - bottom_y;
                if (top_h > 0)
                    (void)md_blit_cache_rect(c, s->deco_pixels, s->deco_w,
                        s->deco_h, s->deco_pitch, s->deco_format,
                        outer.x, outer.y,
                        (md_rect_t){outer.x, outer.y, outer.w,
                                    (uint32_t)top_h}, clip);
                if (bottom_h > 0)
                    (void)md_blit_cache_rect(c, s->deco_pixels, s->deco_w,
                        s->deco_h, s->deco_pitch, s->deco_format,
                        outer.x, outer.y,
                        (md_rect_t){outer.x, bottom_y, outer.w,
                                    (uint32_t)bottom_h}, clip);
                if (left_w > 0)
                    (void)md_blit_cache_rect(c, s->deco_pixels, s->deco_w,
                        s->deco_h, s->deco_pitch, s->deco_format,
                        outer.x, outer.y,
                        (md_rect_t){outer.x, outer.y, (uint32_t)left_w,
                                    outer.h}, clip);
                if (right_w > 0)
                    (void)md_blit_cache_rect(c, s->deco_pixels, s->deco_w,
                        s->deco_h, s->deco_pitch, s->deco_format,
                        outer.x, outer.y,
                        (md_rect_t){right_x, outer.y, (uint32_t)right_w,
                                    outer.h}, clip);
            } else {
                (void)md_blit_cache_rect(c, s->deco_pixels, s->deco_w,
                    s->deco_h, s->deco_pitch, s->deco_format,
                    outer.x, outer.y, outer, clip);
            }
            if (!s->overlay)
                md_draw_surface(c, s, clip);
            return;
        }
    }
    md_draw_window_deco(c, s, clip);
    if (!s->overlay)
        md_draw_surface(c, s, clip);
}

static void md_draw_taskbar_direct(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t bar, start, item;
    uint32_t i;
    int32_t tray_w = md_taskbar_tray_w(c);
    if (!c || !c->shell_ui || c->external_shell || !c->width || !c->height ||
        !c->theme.taskbar_h || !md_taskbar_start_rect(c, &start))
        return;
    bar.x = 0;
    bar.y = (int32_t)(c->height - c->theme.taskbar_h);
    bar.w = c->width;
    bar.h = c->theme.taskbar_h;
    if (!md_rect_touch(&bar, &clip))
        return;
    md_fill_clip(c, bar, c->theme.taskbar_bg, clip);
    md_fill_clip(c, (md_rect_t){0, bar.y, c->width, 2},
                 c->theme.window_light, clip);
    md_fill_clip(c, (md_rect_t){0, bar.y + 2, c->width, 1},
                 c->theme.window_shadow, clip);
    md_draw_button_ex(c, start, c->theme.taskbar_button_bg,
                      c->theme.taskbar_button_fg, c->theme.button_light,
                      c->theme.button_shadow, c->theme.button_dark,
                      "Start", 0, 1, clip, 0,
                      c->theme.taskbar_font_px, c->theme.taskbar_pad);
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        const md_surface_t *s = &c->surfaces[i];
        uint32_t fg, bg;
        if (!s->used || !s->visible)
            continue;
        if (!md_taskbar_item_rect(c, s->id, &item))
            continue;
        if (item.x + (int32_t)item.w > (int32_t)c->width - tray_w &&
            (int32_t)c->width > tray_w)
            continue;
        bg = (c->focus_surface == s->id) ? c->theme.taskbar_active_bg
                                         : c->theme.taskbar_button_bg;
        fg = (c->focus_surface == s->id) ? c->theme.taskbar_active_fg
                                         : c->theme.taskbar_button_fg;
        md_draw_button_ex(c, item, bg, fg, c->theme.button_light,
                          c->theme.button_shadow, c->theme.button_dark,
                          s->title[0] ? s->title : "window",
                          c->focus_surface == s->id, 0, clip,
                          s->icon, c->theme.taskbar_font_px,
                          c->theme.taskbar_pad);
    }
    {
        int32_t clock_w = c->taskbar_clock[0] ?
            (int32_t)(c->theme.clock_w ? c->theme.clock_w : 132u) : 0;
        int32_t tray_right = (int32_t)c->width - clock_w;
        if (c->taskbar_text[0]) {
            uint32_t fpx = c->theme.taskbar_font_px ?
                           c->theme.taskbar_font_px : 12u;
            int32_t text_w = 170;
            int32_t tw = md_text_width_px(c, c->taskbar_text, fpx);
            int32_t x = tray_right - text_w + (text_w - tw) / 2;
            int32_t y = bar.y + ((int32_t)c->theme.taskbar_h -
                                 md_font_h_px(c, fpx)) / 2;
            int32_t max_w;
            md_rect_t tclip;
            /* Длинная подпись не должна центрироваться за правый край
             * области панели задач: при нехватке места прижимаем её к
             * правой границе, сохраняя отступ 4 px. */
            if (x + tw > tray_right - 4)
                x = tray_right - 4 - tw;
            if (x < 66) x = 66;
            max_w = tray_right - x - 4;
            if (max_w > 0 &&
                md_rect_intersect(&bar, &clip, &tclip))
                md_draw_text_clip_px(c, x, y, c->taskbar_text,
                                     c->theme.taskbar_fg, tclip,
                                     max_w, fpx);
        }
        if (c->taskbar_clock[0] && clock_w > 0) {
            md_rect_t cr;
            uint32_t fpx = c->theme.clock_font_px ?
                           c->theme.clock_font_px : 12u;
            int32_t tw = md_text_width_px(c, c->taskbar_clock, fpx);
            int32_t x, y;
            cr.x = tray_right;
            cr.y = bar.y;
            cr.w = (uint32_t)clock_w;
            cr.h = c->theme.taskbar_h;
            md_fill_clip(c, cr, c->theme.clock_bg, clip);
            md_fill_clip(c, (md_rect_t){cr.x, cr.y, 1, cr.h},
                         c->theme.window_shadow, clip);
            x = cr.x + ((int32_t)cr.w - tw) / 2;
            if (x < cr.x + 2) x = cr.x + 2;
            y = bar.y + ((int32_t)c->theme.taskbar_h -
                         md_font_h_px(c, fpx)) / 2;
            {
                md_rect_t cclip;
                if (md_rect_intersect(&cr, &clip, &cclip))
                    md_draw_text_clip_px(c, x, y, c->taskbar_clock,
                                         c->theme.clock_fg, cclip,
                                         (int32_t)cr.w - 4, fpx);
            }
        }
    }
}

/* L1.1: кэш панели задач — отдельная retained-поверхность. */
static uint64_t md_taskbar_stamp(const md_compositor_t *c, md_rect_t bar)
{
    uint64_t h = 1469598103934665603ull;
    uint32_t i;
    int inside = c->pointer_x >= bar.x && c->pointer_y >= bar.y &&
                 c->pointer_x < bar.x + (int32_t)bar.w &&
                 c->pointer_y < bar.y + (int32_t)bar.h;
    h = md_hash_u32(h, c->width);
    h = md_hash_u32(h, c->height);
    h = md_hash_u32(h, c->theme.taskbar_h);
    h = md_hash_u32(h, c->format);
    h = md_hash_u32(h, c->focus_surface);
    h = md_hash_u32(h, c->shell_ui ? 1u : 0u);
    h = md_hash_str(h, c->taskbar_text);
    h = md_hash_str(h, c->taskbar_clock);
    h = md_hash_bytes(h, &c->theme, (uint32_t)sizeof(c->theme));
    for (i = 0u; i < MD_MAX_SURFACES; i++) {
        const md_surface_t *s = &c->surfaces[i];
        if (!s->used || !s->visible)
            continue;
        h = md_hash_u32(h, s->id);
        h = md_hash_str(h, s->title);
        h = md_hash_str(h, s->icon);
        h = md_hash_u32(h, c->focus_surface == s->id ? 1u : 0u);
    }
    if (inside) {
        h = md_hash_u32(h, (uint32_t)c->pointer_x);
        h = md_hash_u32(h, (uint32_t)c->pointer_y);
        h = md_hash_u32(h, c->buttons);
    }
    return h;
}

static void md_draw_taskbar(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t bar;
    if (!c || !c->shell_ui || c->external_shell || !c->width || !c->height ||
        !c->theme.taskbar_h)
        return;
    bar.x = 0;
    bar.y = (int32_t)(c->height - c->theme.taskbar_h);
    bar.w = c->width;
    bar.h = c->theme.taskbar_h;
    if (!md_rect_touch(&bar, &clip))
        return;
    if (c->alloc_ops.alloc && c->alloc_ops.free && bar.w && bar.h) {
        uint64_t stamp = md_taskbar_stamp(c, bar);
        if (!c->taskbar_valid || c->taskbar_w != bar.w ||
            c->taskbar_h != bar.h || c->taskbar_format != c->format ||
            c->taskbar_stamp != stamp) {
            uint32_t bytes = bar.w * bar.h * 4u;
            void *mem = c->alloc_ops.alloc(c->alloc_ops.ctx, bytes);
            if (mem) {
                md_cache_ctx_t ctx;
                if (c->taskbar_pixels)
                    c->alloc_ops.free(c->alloc_ops.ctx, c->taskbar_pixels);
                c->taskbar_pixels = mem;
                c->taskbar_w = bar.w;
                c->taskbar_h = bar.h;
                c->taskbar_pitch = bar.w * 4u;
                c->taskbar_format = c->format;
                md_zero(mem, bytes);
                md_cache_begin(c, mem, bar.w, bar.h,
                               bar.x, bar.y, &ctx);
                md_draw_taskbar_direct(c, bar);
                md_cache_end(c, &ctx);
                c->taskbar_valid = 1;
                c->taskbar_stamp = stamp;
            } else {
                c->taskbar_valid = 0;
            }
        }
        if (c->taskbar_valid && c->taskbar_pixels &&
            md_blit_cache_rect(c, c->taskbar_pixels, c->taskbar_w,
                c->taskbar_h, c->taskbar_pitch, c->taskbar_format,
                bar.x, bar.y, bar, clip))
            return;
    }
    md_draw_taskbar_direct(c, clip);
}

static int md_format_fast_compatible(uint32_t src_fmt, uint32_t dst_fmt)
{
    return (src_fmt == DELTA_FMT_XRGB8888_LE && dst_fmt != DELTA_FMT_XBGR8888_LE) ||
           (src_fmt == DELTA_FMT_XBGR8888_LE && dst_fmt == DELTA_FMT_XBGR8888_LE);
}

/* 9.2.2: специализированный blit масштабированной поверхности с
 * nearest-neighbor через фиксированную точку 16.16 (без делений в цикле). */
static void md_draw_surface_scale(md_compositor_t *c, const md_surface_t *s,
                                  const md_buffer_t *b, md_rect_t sr)
{
    int32_t x0 = sr.x, y0 = sr.y;
    int32_t x1 = sr.x + (int32_t)sr.w;
    int32_t y1 = sr.y + (int32_t)sr.h;
    uint32_t lx0 = (uint32_t)(x0 - s->x);
    uint32_t ly0 = (uint32_t)(y0 - s->y);
    uint64_t step_x = ((uint64_t)b->width << 16) / s->width;
    uint64_t step_y = ((uint64_t)b->height << 16) / s->height;
    uint64_t acc_y = (uint64_t)ly0 * step_y;
    int32_t y;
    if (!step_x) step_x = 1u;
    if (!step_y) step_y = 1u;
    /* 9.6.3: SSE2 nearest-neighbor для совместимых RGB/BGR без alpha. */
    if (md_format_fast_compatible(b->format, c->format) &&
        step_x <= 0xFFFFFFFFull) {
        for (y = y0; y < y1; y++, acc_y += step_y) {
            uint32_t sy = (uint32_t)(acc_y >> 16);
            const uint32_t *srow;
            uint32_t *drow;
            uint32_t sx_acc;
            if (sy >= b->height)
                sy = b->height - 1u;
            srow = (const uint32_t *)((const uint8_t *)b->pixels +
                                      (uint64_t)sy * b->pitch);
            drow = (uint32_t *)((uint8_t *)c->fb +
                                (uint64_t)(uint32_t)y * c->pitch) + x0;
            sx_acc = (uint32_t)((uint64_t)lx0 * step_x);
            m2d_scale_nn_row_mask(drow, 0u, srow, sr.w,
                                             (uint32_t)step_x, &sx_acc,
                                             0xFF000000u);
        }
        return;
    }
    for (y = y0; y < y1; y++, acc_y += step_y) {
        uint32_t sy = (uint32_t)(acc_y >> 16);
        uint64_t acc_x = (uint64_t)lx0 * step_x;
        int32_t x;
        if (sy >= b->height) sy = b->height - 1u;
        for (x = x0; x < x1; x++, acc_x += step_x) {
            uint32_t sx = (uint32_t)(acc_x >> 16);
            uint32_t src, dst, out;
            if (sx >= b->width) sx = b->width - 1u;
            src = md_fb_read(b, sx, sy);
            if (b->format != DELTA_FMT_ARGB8888_LE || ((src >> 24) & 0xFFu) == 0u)
                src |= 0xFF000000u;
            if (b->format == DELTA_FMT_ARGB8888_LE && ((src >> 24) & 0xFFu) != 255u) {
                dst = md_fb_read_out(c->fb, c->pitch, c->format, x, y);
                c->pixels_blended++;
                out = md_blend(dst, src);
            } else {
                out = src;
            }
            md_fb_write(c->fb, c->pitch, c->format, x, y, out);
        }
    }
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
    c->pixels_copied += sr.w * sr.h;
    /* 9.2.2: быстрый путь 1:1 без масштаба/альфы — SSE2 copy с alpha-маской. */
    if (b->width == s->width && b->height == s->height &&
        md_format_fast_compatible(b->format, c->format)) {
        uint32_t lx = (uint32_t)(x0 - s->x);
        uint32_t ly = (uint32_t)(y0 - s->y);
        uint32_t count = sr.w;
        uint32_t row;
        uint32_t mask = (b->format == DELTA_FMT_XRGB8888_LE ||
                         b->format == DELTA_FMT_XBGR8888_LE) ? 0xFF000000u : 0u;
        for (row = 0; row < sr.h; row++) {
            const uint32_t *src = (const uint32_t *)
                ((const uint8_t *)b->pixels +
                 (uint64_t)(ly + row) * b->pitch) + lx;
            uint32_t *dst = (uint32_t *)
                ((uint8_t *)c->fb +
                 (uint64_t)(y0 + row) * c->pitch) + (uint32_t)x0;
            if (mask)
                m2d_copy_row_or(dst, 0u, src, 0u, count, mask);
            else
                m2d_copy_row(dst, 0u, src, 0u, count);
        }
        return;
    }
    /* 9.2.2: ARGB overlay 1:1 для совместимого порядка байт — построчный
     * fast-path alpha=0/255 + formula (src*a+dst*(255-a)+127)/255. */
    if (b->width == s->width && b->height == s->height &&
        b->format == DELTA_FMT_ARGB8888_LE &&
        (c->format == DELTA_FMT_XRGB8888_LE || c->format == DELTA_FMT_ARGB8888_LE)) {
        uint32_t lx = (uint32_t)(x0 - s->x);
        uint32_t ly = (uint32_t)(y0 - s->y);
        uint32_t row;
        for (row = 0; row < sr.h; row++) {
            const uint32_t *src = (const uint32_t *)
                ((const uint8_t *)b->pixels +
                 (uint64_t)(ly + row) * b->pitch) + lx;
            uint32_t *dst = (uint32_t *)
                ((uint8_t *)c->fb +
                 (uint64_t)(y0 + row) * c->pitch) + (uint32_t)x0;
            c->pixels_blended +=
                m2d_blend_argb_row(dst, src, sr.w);
        }
        return;
    }
    /* 9.2.2: 1:1 смена порядка R/B через SSE2 swap (RGB<->BGR). */
    if (b->width == s->width && b->height == s->height &&
        ((b->format == DELTA_FMT_XRGB8888_LE && c->format == DELTA_FMT_XBGR8888_LE) ||
         (b->format == DELTA_FMT_XBGR8888_LE && c->format == DELTA_FMT_XRGB8888_LE)) &&
        (b->format == DELTA_FMT_XRGB8888_LE || b->format == DELTA_FMT_XBGR8888_LE)) {
        uint32_t lx = (uint32_t)(x0 - s->x);
        uint32_t ly = (uint32_t)(y0 - s->y);
        uint32_t row;
        for (row = 0; row < sr.h; row++) {
            const uint32_t *src = (const uint32_t *)
                ((const uint8_t *)b->pixels +
                 (uint64_t)(ly + row) * b->pitch) + lx;
            uint32_t *dst = (uint32_t *)
                ((uint8_t *)c->fb +
                 (uint64_t)(y0 + row) * c->pitch) + (uint32_t)x0;
            m2d_swap_rb_or_row(dst, 0u, src, 0u, sr.w,
                                          0xFF000000u);
        }
        return;
    }
    if (b->width != s->width || b->height != s->height) {
        md_draw_surface_scale(c, s, b, sr);
        return;
    }
    /* Универсальный (редкий) путь: ARGB/BGR/масштабирование/каналы. */
    for (int32_t y = y0; y < y1; y++) {
        for (int32_t x = x0; x < x1; x++) {
            uint32_t lx = (uint32_t)(x - s->x);
            uint32_t ly = (uint32_t)(y - s->y);
            uint32_t src = md_fb_read(b, lx, ly);
            uint32_t dst = md_fb_read_out(c->fb, c->pitch, c->format, x, y);
            if (b->format != DELTA_FMT_ARGB8888_LE || ((src >> 24) & 0xFFu) == 0u)
                src |= 0xFF000000u;
            if (b->format == DELTA_FMT_ARGB8888_LE && ((src >> 24) & 0xFFu) != 0xFFu)
                c->pixels_blended++;
            md_fb_write(c->fb, c->pitch, c->format, x, y,
                        (b->format == DELTA_FMT_ARGB8888_LE &&
                         ((src >> 24) & 0xFFu) != 0u) ?
                        md_blend(dst, src) : src);
        }
    }
}

static void md_draw_cursor(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t cr;
    int32_t x0, y0, x1, y1;
    if (c->cursor_plane)
        return;
    if (!c->cursor.visible || !c->fb)
        return;
    md_cursor_rect(&c->cursor, &cr);
    if (!md_rect_intersect(&cr, &clip, &cr))
        return;
    x0 = cr.x;
    y0 = cr.y;
    x1 = cr.x + (int32_t)cr.w;
    y1 = cr.y + (int32_t)cr.h;
    if (c->cursor.has_pixels) {
        if (c->format == DELTA_FMT_XRGB8888_LE || c->format == DELTA_FMT_ARGB8888_LE) {
            for (int32_t y = y0; y < y1; y++) {
                uint32_t ly = (uint32_t)(y - c->cursor.y);
                uint32_t *drow = (uint32_t *)
                    ((uint8_t *)c->fb + (uint64_t)(uint32_t)y * c->pitch);
                for (int32_t x = x0; x < x1; x++) {
                    uint32_t lx = (uint32_t)(x - c->cursor.x);
                    uint32_t src, dst, out;
                    if (lx >= c->cursor.width || ly >= c->cursor.height)
                        continue;
                    src = c->cursor.pixels[ly * c->cursor.width + lx];
                    if (((src >> 24) & 255u) == 0u)
                        continue;
                    if (((src >> 24) & 255u) == 255u) {
                        drow[(uint32_t)x] = src;
                        continue;
                    }
                    dst = drow[(uint32_t)x] | 0xFF000000u;
                    out = md_blend(dst, src);
                    drow[(uint32_t)x] = out;
                }
            }
            return;
        }
        for (int32_t y = y0; y < y1; y++) {
            for (int32_t x = x0; x < x1; x++) {
                uint32_t lx = (uint32_t)(x - c->cursor.x);
                uint32_t ly = (uint32_t)(y - c->cursor.y);
                uint32_t src, dst, out;
                if (lx >= c->cursor.width || ly >= c->cursor.height)
                    continue;
                src = c->cursor.pixels[ly * c->cursor.width + lx];
                if (((src >> 24) & 255u) == 0u)
                    continue;
                if (((src >> 24) & 255u) == 255u) {
                    /* Полностью непрозрачный пиксель курсора:
                     * пишем его напрямую, без read-modify-write. */
                    md_fb_write(c->fb, c->pitch, c->format, x, y, src);
                    continue;
                }
                dst = md_fb_read_out(c->fb, c->pitch, c->format, x, y);
                out = md_blend(dst, src);
                md_fb_write(c->fb, c->pitch, c->format, x, y, out);
            }
        }
        return;
    }
    if (c->format == DELTA_FMT_XRGB8888_LE ||
        c->format == DELTA_FMT_ARGB8888_LE) {
        uint32_t fg = c->cursor.color | 0xFF000000u;
        uint32_t bg = c->cursor.outline | 0xFF000000u;
        for (int32_t y = y0; y < y1; y++) {
            uint32_t ly = (uint32_t)(y - c->cursor.y);
            uint32_t *drow = (uint32_t *)
                ((uint8_t *)c->fb + (uint64_t)(uint32_t)y * c->pitch);
            for (int32_t x = x0; x < x1; x++) {
                uint32_t lx = (uint32_t)(x - c->cursor.x);
                uint8_t v;
                if (lx >= 16u || ly >= 20u)
                    continue;
                v = c->cursor.bitmap[ly][lx];
                if (v == 1u)
                    drow[(uint32_t)x] = fg;
                else if (v == 2u)
                    drow[(uint32_t)x] = bg;
            }
        }
        return;
    }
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

/* L1.2: если поверхность полностью непрозрачна на весь свой outer-rect,
 * возвращает этот прямоугольник для region-вычитания. */
static int md_surface_opaque_rect(const md_compositor_t *c,
                                  const md_surface_t *s, md_rect_t *out)
{
    const md_buffer_t *b;
    if (!c || !s || !out || !s->visible || s->minimized)
        return 0;
    if (s->current_buffer >= s->buffer_count)
        return 0;
    b = &s->buffers[s->current_buffer];
    if (!b->pixels || b->width == 0u || b->height == 0u)
        return 0;
    if (b->width != s->width || b->height != s->height)
        return 0;
    if (b->format != DELTA_FMT_XRGB8888_LE &&
        b->format != DELTA_FMT_XBGR8888_LE)
        return 0;
    /* Декорированное окно тоже полностью непрозрачно: рамка/заголовок
     * заливаются window_bg, содержимое рисуется поверх. */
    md_surface_outer_rect(c, s, out);
    return 1;
}

int md_can_direct_scanout(const md_compositor_t *c, uint32_t *surface_id_out)
{
    const md_surface_t *s = 0;
    const md_buffer_t *b;
    uint32_t i, visible = 0;
    if (!c || !c->fb || c->width == 0u || c->height == 0u)
        return 0;
    if (c->cursor.visible && !c->cursor_plane)
        return 0;
    if (c->shell_ui && !c->external_shell && c->theme.taskbar_h != 0u)
        return 0;
    for (i = 0; i < c->order_count; i++) {
        md_surface_t *cs = md_surface_find((md_compositor_t *)c, c->order[i]);
        if (!cs || !cs->visible || cs->minimized)
            continue;
        visible++;
        s = cs;
        if (visible > 1u)
            return 0;
    }
    if (!s || visible != 1u)
        return 0;
    if ((s->flags & MD_SURF_DECORATED) && !(s->flags & MD_SURF_FULLSCREEN))
        return 0;
    if (s->overlay)
        return 0;
    if (s->x != 0 || s->y != 0 || s->width != c->width ||
        s->height != c->height)
        return 0;
    if (s->current_buffer >= s->buffer_count)
        return 0;
    b = &s->buffers[s->current_buffer];
    if (!b->pixels || b->width != s->width || b->height != s->height)
        return 0;
    if (!md_format_fast_compatible(b->format, c->format))
        return 0;
    if (surface_id_out)
        *surface_id_out = s->id;
    return 1;
}

int md_compose_direct(md_compositor_t *c)
{
    uint32_t sid = 0;
    md_surface_t *s;
    const md_buffer_t *b;
    uint32_t row;
    if (!c || !md_can_direct_scanout(c, &sid))
        return 0;
    s = md_surface_find(c, sid);
    if (!s || s->current_buffer >= s->buffer_count)
        return 0;
    b = &s->buffers[s->current_buffer];
    for (row = 0; row < c->height; row++) {
        const uint32_t *src = (const uint32_t *)
            ((const uint8_t *)b->pixels + (uint64_t)row * b->pitch);
        uint32_t *dst = (uint32_t *)
            ((uint8_t *)c->fb + (uint64_t)row * c->pitch);
        m2d_copy_row_or(dst, 0u, src, 0u, c->width,
                                   0xFF000000u);
    }
    c->pixels_copied += c->width * c->height;
    c->direct_scanouts++;
    c->frames_presented++;
    c->frame_seq++;
    md_damage_reset(c);
    return 1;
}

static void md_draw_start_menu_direct(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t r, in, sb;
    uint32_t i, item_h, fpx;
    int32_t pad, item_x, stripe_w = 24;
    if (!c || !c->start_menu_open || !md_start_menu_rect(c, &r))
        return;
    /* DeltaOS: объёмная рамка меню, левая синяя полоса с названием
     * системы и серые пункты с синей подсветкой наведения. */
    md_fill_clip(c, r, c->theme.start_border, clip);
    in = r;
    in.x += 1;
    in.y += 1;
    if (in.w > 2u) in.w -= 2u;
    if (in.h > 2u) in.h -= 2u;
    md_fill_clip(c, in, c->theme.start_bg, clip);
    if (in.w > 2u && in.h > 2u) {
        md_fill_clip(c, (md_rect_t){in.x, in.y, in.w, 2},
                     c->theme.button_light, clip);
        md_fill_clip(c, (md_rect_t){in.x, in.y, 2, in.h},
                     c->theme.button_light, clip);
        md_fill_clip(c, (md_rect_t){in.x, in.y + (int32_t)in.h - 2,
                                    in.w, 2},
                     c->theme.button_shadow, clip);
        md_fill_clip(c, (md_rect_t){in.x + (int32_t)in.w - 2, in.y,
                                    2, in.h},
                     c->theme.button_shadow, clip);
    }
    sb.x = r.x + 2;
    sb.y = r.y + 2;
    sb.w = r.w > (uint32_t)(stripe_w + 4) ? (uint32_t)stripe_w : r.w;
    sb.h = r.h > 4u ? r.h - 4u : 1u;
    md_fill_clip(c, sb, 0x000080u, clip);
    {
        static const char *brand = "DeltaOS";
        int32_t fpx_v = c->theme.taskbar_font_px ?
                        (int32_t)c->theme.taskbar_font_px : 12;
        int32_t step = md_font_h_px(c, (uint32_t)fpx_v);
        int32_t by;
        uint32_t k;
        int32_t avail = (int32_t)sb.h - 4;
        if (step < 6) step = 6;
        if (avail > 0) {
            int32_t fit = avail / 7; /* «DeltaOS» — 7 символов */
            if (fit < 6) fit = 6;
            if (step > fit) step = fit;
        }
        by = sb.y + (int32_t)sb.h - step - 2;
        for (k = 0; brand[k] && by + step > sb.y + 2; k++) {
            char ch[2];
            ch[0] = brand[k];
            ch[1] = '\0';
            md_draw_text_clip_px(c, sb.x + 7, by, ch, 0xffffffu,
                                 clip, (int32_t)sb.w - 8, (uint32_t)fpx_v);
            by -= step;
        }
    }
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    fpx = c->theme.taskbar_font_px ? c->theme.taskbar_font_px : 12u;
    pad = 6;
    item_x = r.x + 2 + stripe_w + 4;
    for (i = 0u; i < c->start_menu_count; i++) {
        md_rect_t row;
        int hovered = (c->start_menu_hover == (int)i);
        int32_t ty;
        row.x = item_x;
        row.y = r.y + 4 + (int32_t)(i * item_h);
        row.w = (r.x + (int32_t)r.w - 4) > item_x ?
                (uint32_t)(r.x + (int32_t)r.w - 4 - item_x) : 1u;
        row.h = item_h;
        if (hovered)
            md_fill_clip(c, row, c->theme.start_hover_bg, clip);
        {
            int32_t isz = item_h >= 32u ? 24 : 16;
            int32_t text_x = row.x + pad;
            if (c->start_menu_icons[i][0]) {
                md_draw_icon_clip(c, c->start_menu_icons[i], row.x + 4,
                                  row.y + ((int32_t)item_h - isz) / 2,
                                  (uint32_t)isz, clip);
                text_x = row.x + 4 + isz + 8;
            }
            ty = row.y + ((int32_t)item_h - md_font_h_px(c, fpx)) / 2;
            md_draw_text_clip_px(c, text_x, ty, c->start_menu_items[i],
                                 hovered ? c->theme.start_hover_fg :
                                           c->theme.start_fg,
                                 clip, row.x + (int32_t)row.w - text_x - 4, fpx);
        }
    }
}

static void md_draw_start_menu_tip(md_compositor_t *c, md_rect_t r,
                                   md_rect_t clip)
{
    uint32_t item_h, fpx;
    if (!c || !c->start_menu_open || c->start_submenu_open[0] ||
        c->start_submenu_open[1] || c->start_menu_hover < 0 ||
        (uint32_t)c->start_menu_hover >= c->start_menu_count)
        return;
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    fpx = c->theme.taskbar_font_px ? c->theme.taskbar_font_px : 12u;
    {
        const char *tip = c->start_menu_tips[c->start_menu_hover];
        if (tip && tip[0]) {
            md_rect_t box, tclip;
            int32_t tw = 8, th = 24, tx, ty;
            uint32_t k = 0u;
            while (tip[k]) { k++; tw += 7; }
            if (tw > (int32_t)c->width - 8)
                tw = (int32_t)c->width - 8;
            if (tw < 24) tw = 24;
            tx = r.x + (int32_t)r.w + 4;
            if (tx + tw > (int32_t)c->width - 2)
                tx = (int32_t)c->width - tw - 2;
            if (tx < 0) tx = 0;
            ty = r.y + 4 + (int32_t)((uint32_t)c->start_menu_hover * item_h);
            if (ty + th > (int32_t)c->height - 2)
                ty = (int32_t)c->height - th - 2;
            if (ty < 0) ty = 0;
            box = (md_rect_t){ tx, ty, (uint32_t)tw, (uint32_t)th };
            md_fill_clip(c, box, c->theme.start_border, clip);
            md_fill_clip(c, (md_rect_t){ tx + 1, ty + 1,
                                         (uint32_t)(tw - 2),
                                         (uint32_t)(th - 2) },
                         c->theme.start_bg, clip);
            if (md_rect_intersect(&box, &clip, &tclip))
                md_draw_text_clip_px(c, tx + 4,
                                     ty + ((int32_t)th -
                                           md_font_h_px(c, fpx)) / 2,
                                     tip, c->theme.start_fg, tclip,
                                     tw - 8, fpx);
        }
    }
}

static uint64_t md_menu_stamp(const md_compositor_t *c, md_rect_t r)
{
    uint64_t h = 1469598103934665603ull;
    uint32_t i;
    h = md_hash_u32(h, r.w);
    h = md_hash_u32(h, r.h);
    h = md_hash_u32(h, c->width);
    h = md_hash_u32(h, c->height);
    h = md_hash_u32(h, c->start_menu_open ? 1u : 0u);
    h = md_hash_u32(h, (uint32_t)(c->start_menu_hover + 1));
    h = md_hash_u32(h, c->start_menu_count);
    h = md_hash_u32(h, c->format);
    h = md_hash_bytes(h, &c->theme, (uint32_t)sizeof(c->theme));
    h = md_hash_u32(h, (uint32_t)(uintptr_t)c->font_ctx);
    for (i = 0u; i < c->start_menu_count && i < MD_START_MENU_MAX; i++) {
        h = md_hash_str(h, c->start_menu_items[i]);
        h = md_hash_str(h, c->start_menu_tips[i]);
        h = md_hash_str(h, c->start_menu_icons[i]);
    }
    return h;
}

/* L1.1: меню Пуск — отдельная retained-поверхность (кэшируется тело
 * меню; tooltip рисуется поверх отдельно, т.к. выходит за его рамку). */
static void md_draw_start_menu(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t r;
    if (!c || !c->start_menu_open || !md_start_menu_rect(c, &r))
        return;
    if (c->alloc_ops.alloc && c->alloc_ops.free && r.w && r.h) {
        uint64_t stamp = md_menu_stamp(c, r);
        if (!c->menu_valid || c->menu_w != r.w || c->menu_h != r.h ||
            c->menu_format != c->format || c->menu_stamp != stamp) {
            uint32_t bytes = r.w * r.h * 4u;
            void *mem = c->alloc_ops.alloc(c->alloc_ops.ctx, bytes);
            if (mem) {
                md_cache_ctx_t ctx;
                if (c->menu_pixels)
                    c->alloc_ops.free(c->alloc_ops.ctx, c->menu_pixels);
                c->menu_pixels = mem;
                c->menu_w = r.w;
                c->menu_h = r.h;
                c->menu_pitch = r.w * 4u;
                c->menu_format = c->format;
                md_zero(mem, bytes);
                md_cache_begin(c, mem, r.w, r.h, r.x, r.y, &ctx);
                md_draw_start_menu_direct(c, r);
                md_cache_end(c, &ctx);
                c->menu_valid = 1;
                c->menu_stamp = stamp;
            } else {
                c->menu_valid = 0;
            }
        }
        if (c->menu_valid && c->menu_pixels) {
            (void)md_blit_cache_rect(c, c->menu_pixels, c->menu_w,
                c->menu_h, c->menu_pitch, c->menu_format,
                r.x, r.y, r, clip);
            md_draw_start_menu_tip(c, r, clip);
            return;
        }
    }
    md_draw_start_menu_direct(c, clip);
    md_draw_start_menu_tip(c, r, clip);
}

static void md_draw_start_submenu_direct(md_compositor_t *c, int level,
                                         md_rect_t clip)
{
    md_rect_t r, in;
    uint32_t i, item_h, fpx;
    int32_t pad, item_x;
    if (!c || level < 0 || (uint32_t)level >= MD_START_SUB_MAX ||
        !md_start_submenu_rect(c, level, &r))
        return;
    md_fill_clip(c, r, c->theme.start_border, clip);
    in = r;
    in.x += 1;
    in.y += 1;
    if (in.w > 2u) in.w -= 2u;
    if (in.h > 2u) in.h -= 2u;
    md_fill_clip(c, in, c->theme.start_bg, clip);
    if (in.w > 2u && in.h > 2u) {
        md_fill_clip(c, (md_rect_t){in.x, in.y, in.w, 2},
                     c->theme.button_light, clip);
        md_fill_clip(c, (md_rect_t){in.x, in.y, 2, in.h},
                     c->theme.button_light, clip);
        md_fill_clip(c, (md_rect_t){in.x, in.y + (int32_t)in.h - 2,
                                    in.w, 2},
                     c->theme.button_shadow, clip);
        md_fill_clip(c, (md_rect_t){in.x + (int32_t)in.w - 2, in.y,
                                    2, in.h},
                     c->theme.button_shadow, clip);
    }
    item_h = c->theme.start_item_h ? c->theme.start_item_h : 36u;
    fpx = c->theme.taskbar_font_px ? c->theme.taskbar_font_px : 12u;
    pad = 8;
    item_x = r.x + 6;
    for (i = 0u; i < c->start_submenu_count[level]; i++) {
        md_rect_t row;
        int hovered = (c->start_submenu_hover[level] == (int)i);
        int32_t ty;
        row.x = item_x;
        row.y = r.y + 4 + (int32_t)(i * item_h);
        row.w = (r.x + (int32_t)r.w - 4) > item_x ?
                (uint32_t)(r.x + (int32_t)r.w - 4 - item_x) : 1u;
        row.h = item_h;
        if (hovered)
            md_fill_clip(c, row, c->theme.start_hover_bg, clip);
        {
            int32_t isz = item_h >= 32u ? 24 : 16;
            int32_t text_x = row.x + pad;
            if (c->start_submenu_icons[level][i][0]) {
                md_draw_icon_clip(c, c->start_submenu_icons[level][i], row.x + 4,
                                  row.y + ((int32_t)item_h - isz) / 2,
                                  (uint32_t)isz, clip);
                text_x = row.x + 4 + isz + 8;
            }
            ty = row.y + ((int32_t)item_h - md_font_h_px(c, fpx)) / 2;
            md_draw_text_clip_px(c, text_x, ty,
                                 c->start_submenu_items[level][i],
                                 hovered ? c->theme.start_hover_fg :
                                           c->theme.start_fg,
                                 clip, row.x + (int32_t)row.w - text_x - 4, fpx);
        }
    }
}

static void md_power_dialog_circle(md_compositor_t *c, int32_t cx, int32_t cy,
                                   int32_t radius, uint32_t color,
                                   md_rect_t clip)
{
    int32_t dy;
    for (dy = -radius; dy <= radius; dy++) {
        int32_t dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= radius * radius)
            dx++;
        md_fill_clip(c, (md_rect_t){ cx - dx, cy + dy,
                                     (uint32_t)(2 * dx + 1), 1u },
                     color, clip);
    }
}

static void md_power_dialog_button(md_compositor_t *c, md_rect_t b,
                                   const char *label, int hovered,
                                   md_rect_t clip)
{
    uint32_t fpx = c->theme.button_font_px ? c->theme.button_font_px : 12u;
    int32_t tw = md_text_width_px(c, label, fpx);
    int32_t th = md_font_h_px(c, fpx);
    int32_t tx = b.x + ((int32_t)b.w - tw) / 2;
    int32_t ty = b.y + ((int32_t)b.h - th) / 2;
    md_fill_clip(c, b, hovered ? c->theme.button_hover_bg :
                                 c->theme.button_bg, clip);
    md_fill_clip(c, (md_rect_t){b.x, b.y, b.w, 2},
                 c->theme.button_light, clip);
    md_fill_clip(c, (md_rect_t){b.x, b.y, 2, b.h},
                 c->theme.button_light, clip);
    md_fill_clip(c, (md_rect_t){b.x, b.y + (int32_t)b.h - 2, b.w, 2},
                 c->theme.button_shadow, clip);
    md_fill_clip(c, (md_rect_t){b.x + (int32_t)b.w - 2, b.y, 2, b.h},
                 c->theme.button_shadow, clip);
    if (b.w > 4u && b.h > 4u)
        md_fill_clip(c, (md_rect_t){b.x + 2, b.y + 2, b.w - 4u,
                                    b.h - 4u},
                     hovered ? c->theme.button_hover_bg :
                               c->theme.button_bg, clip);
    md_draw_text_clip_px(c, tx, ty, label, c->theme.button_fg, clip,
                         (int32_t)b.w - 4, fpx);
}

static void md_draw_power_dialog(md_compositor_t *c, md_rect_t clip)
{
    md_rect_t r, title, part;
    const int32_t title_h = 28;
    uint32_t fpx = c->theme.taskbar_font_px ? c->theme.taskbar_font_px : 12u;
    if (!c || !md_power_dialog_rect(c, &r))
        return;
    md_fill_clip(c, r, c->theme.window_bg, clip);
    md_fill_clip(c, (md_rect_t){r.x, r.y, r.w, 2},
                 c->theme.window_light, clip);
    md_fill_clip(c, (md_rect_t){r.x, r.y, 2, r.h},
                 c->theme.window_light, clip);
    md_fill_clip(c, (md_rect_t){r.x, r.y + (int32_t)r.h - 2, r.w, 2},
                 c->theme.window_dark, clip);
    md_fill_clip(c, (md_rect_t){r.x + (int32_t)r.w - 2, r.y, 2, r.h},
                 c->theme.window_dark, clip);
    title = (md_rect_t){ r.x + 2, r.y + 2,
                         r.w > 4u ? r.w - 4u : 1u, (uint32_t)title_h };
    md_fill_clip(c, title, c->theme.title_active_bg, clip);
    md_draw_text_clip_px(c, title.x + 8,
                         title.y + ((int32_t)title_h -
                                    md_font_h_px(c, fpx)) / 2,
                         "Shut Down DeltaOS", c->theme.title_active_fg,
                         clip, (int32_t)title.w - 44, fpx);
    if (md_power_dialog_part_rect(c, MD_POWER_DIALOG_HIT_CLOSE, &part))
        md_power_dialog_button(c, part, "X",
                               c->power_dialog_hover ==
                                   MD_POWER_DIALOG_HIT_CLOSE, clip);
    {
        int32_t ix = r.x + 36, iy = r.y + 2 + title_h + 28;
        md_fill_clip(c, (md_rect_t){ix, iy, 52u, 40u},
                     c->theme.window_dark, clip);
        md_fill_clip(c, (md_rect_t){ix + 2, iy + 2, 48u, 36u},
                     c->theme.button_bg, clip);
        md_fill_clip(c, (md_rect_t){ix + 5, iy + 5, 42u, 26u},
                     c->theme.title_active_bg, clip);
        md_fill_clip(c, (md_rect_t){ix + 9, iy + 9, 34u, 16u},
                     0x000080u, clip);
        md_fill_clip(c, (md_rect_t){ix + 9, iy + 13, 10u, 2u},
                     0x00FFFFFFu, clip);
        md_fill_clip(c, (md_rect_t){ix + 9, iy + 18, 20u, 2u},
                     0x00FFFFFFu, clip);
        md_fill_clip(c, (md_rect_t){ix + 16, iy + 40, 20u, 5u},
                     c->theme.button_shadow, clip);
        md_fill_clip(c, (md_rect_t){ix + 10, iy + 45, 32u, 4u},
                     c->theme.button_dark, clip);
        md_fill_clip(c, (md_rect_t){ix + 7, iy + 33, 4u, 4u},
                     0x0000A000u, clip);
    }
    md_draw_text_clip_px(c, r.x + 104, r.y + 2 + title_h + 30,
                         "What do you want the computer to do?",
                         c->theme.window_fg, clip, (int32_t)r.w - 124,
                         fpx);
    if (md_power_dialog_part_rect(c, MD_POWER_DIALOG_HIT_SHUTDOWN, &part)) {
        int selected = c->power_dialog_choice == 0;
        int hovered = c->power_dialog_hover ==
                      MD_POWER_DIALOG_HIT_SHUTDOWN;
        int32_t cx = part.x + 14, cy = part.y + (int32_t)part.h / 2;
        if (hovered)
            md_fill_clip(c, part, c->theme.button_hover_bg, clip);
        md_power_dialog_circle(c, cx, cy, 9, c->theme.window_fg, clip);
        md_power_dialog_circle(c, cx, cy, 7, 0x00FFFFFFu, clip);
        if (selected)
            md_power_dialog_circle(c, cx, cy, 4, c->theme.window_fg,
                                   clip);
        md_draw_text_clip_px(c, part.x + 28,
                             part.y + ((int32_t)part.h -
                                       md_font_h_px(c, fpx)) / 2,
                             "Shut down", c->theme.window_fg, clip,
                             (int32_t)part.w - 32, fpx);
    }
    if (md_power_dialog_part_rect(c, MD_POWER_DIALOG_HIT_RESTART, &part)) {
        int selected = c->power_dialog_choice == 1;
        int hovered = c->power_dialog_hover ==
                      MD_POWER_DIALOG_HIT_RESTART;
        int32_t cx = part.x + 14, cy = part.y + (int32_t)part.h / 2;
        if (hovered)
            md_fill_clip(c, part, c->theme.button_hover_bg, clip);
        md_power_dialog_circle(c, cx, cy, 9, c->theme.window_fg, clip);
        md_power_dialog_circle(c, cx, cy, 7, 0x00FFFFFFu, clip);
        if (selected)
            md_power_dialog_circle(c, cx, cy, 4, c->theme.window_fg,
                                   clip);
        md_draw_text_clip_px(c, part.x + 28,
                             part.y + ((int32_t)part.h -
                                       md_font_h_px(c, fpx)) / 2,
                             "Restart", c->theme.window_fg, clip,
                             (int32_t)part.w - 32, fpx);
    }
    {
        static const char *labels[3] = { "OK", "Cancel", "Help" };
        const int parts[3] = { MD_POWER_DIALOG_HIT_OK,
                               MD_POWER_DIALOG_HIT_CANCEL,
                               MD_POWER_DIALOG_HIT_HELP };
        int i;
        for (i = 0; i < 3; i++) {
            if (md_power_dialog_part_rect(c, parts[i], &part))
                md_power_dialog_button(c, part, labels[i],
                                       c->power_dialog_hover == parts[i],
                                       clip);
        }
    }
}

static void md_dim_grayscale_rect(md_compositor_t *c, md_rect_t r)
{
    uint32_t row, x;
    if (!c || !c->fb || r.w == 0u || r.h == 0u)
        return;
    if (r.x < 0) {
        if ((uint32_t)(-r.x) >= r.w)
            return;
        r.w -= (uint32_t)(-r.x);
        r.x = 0;
    }
    if (r.y < 0) {
        if ((uint32_t)(-r.y) >= r.h)
            return;
        r.h -= (uint32_t)(-r.y);
        r.y = 0;
    }
    if (c->width && (uint32_t)r.x + r.w > c->width)
        r.w = c->width - (uint32_t)r.x;
    if (c->height && (uint32_t)r.y + r.h > c->height)
        r.h = c->height - (uint32_t)r.y;
    for (row = 0u; row < r.h; row++) {
        uint32_t *dst = (uint32_t *)((uint8_t *)c->fb +
            (uint64_t)((uint32_t)r.y + row) * c->pitch) +
            (uint32_t)r.x;
        for (x = 0u; x < r.w; x++) {
            uint32_t p = dst[x];
            uint32_t rr, gg, bb, gray;
            if (c->format == DELTA_FMT_XBGR8888_LE) {
                rr = p & 0xFFu;
                gg = (p >> 8) & 0xFFu;
                bb = (p >> 16) & 0xFFu;
            } else {
                rr = (p >> 16) & 0xFFu;
                gg = (p >> 8) & 0xFFu;
                bb = p & 0xFFu;
            }
            gray = (rr * 77u + gg * 150u + bb * 29u) >> 8;
            gray = (gray * 72u) / 100u;
            dst[x] = 0xFF000000u | (gray << 16) | (gray << 8) | gray;
        }
    }
}

static void md_draw_modal_overlay(md_compositor_t *c, md_rect_t clip)
{
    uint32_t mid = md_modal_surface_id(c);
    md_surface_t *s;
    md_rect_t outer, vis;
    if (!mid)
        return;
    s = md_surface_find(c, mid);
    if (!s || !s->visible || s->minimized)
        return;
    md_surface_outer_rect(c, s, &outer);
    if (!md_rect_intersect(&outer, &clip, &vis))
        return;
    if (c->shell_ui && (s->flags & MD_SURF_DECORATED) &&
        !(s->flags & MD_SURF_FULLSCREEN))
        md_draw_window(c, s, vis);
    else if (s->overlay)
        md_fill_clip(c, (md_rect_t){s->x, s->y, s->width, s->height},
                     c->theme.window_bg, vis);
    else
        md_draw_surface(c, s, vis);
}

static void md_draw_rect(md_compositor_t *c, md_rect_t r)
{
    uint32_t j;
    md_rect_t screen = {0, 0, c->width, c->height};
    md_region_t bg;
    if (!c->fb || !md_rect_intersect(&r, &screen, &r))
        return;
#ifdef MD_PERF_DEFINED
    uint32_t perf_t0 = delta_perf_now_us();
#endif
    /* L1.2: region-level occlusion culling: фон заливаем только в
     * областях, не покрытых непрозрачными поверхностями. */
    md_region_reset(&bg);
    md_region_add_rect(&bg, r);
    for (j = 0u; j < c->order_count; j++) {
        md_surface_t *s = md_surface_find(c, c->order[j]);
        md_rect_t orect;
        if (s && md_surface_opaque_rect(c, s, &orect))
            md_region_subtract_rect(&bg, orect);
    }
    if (!md_region_empty(&bg)) {
        uint32_t bgc = c->background;
        uint32_t raw = (c->format == DELTA_FMT_XBGR8888_LE) ?
            (0xFF000000u | ((bgc & 0xFFu) << 16) |
             (bgc & 0xFF00u) | ((bgc >> 16) & 0xFFu)) :
            (bgc | 0xFF000000u);
        uint32_t bi;
        for (bi = 0u; bi < bg.count; bi++) {
            md_rect_t br = bg.rects[bi];
            uint32_t row;
            for (row = 0u; row < br.h; row++) {
                uint32_t *dst = (uint32_t *)
                    ((uint8_t *)c->fb +
                     (uint64_t)((uint32_t)br.y + row) * c->pitch) +
                    (uint32_t)br.x;
                m2d_fill_row(dst, 0u, br.w, raw);
            }
            c->pixels_cleared += br.w * br.h;
        }
    }
#ifdef MD_PERF_DEFINED
    uint32_t perf_draw_start = delta_perf_now_us();
    delta_perf_record(METEORIT_PERF_CLEAR,
                      perf_draw_start - perf_t0, r.w * r.h);
#endif
    for (j = 0u; j < c->order_count; j++) {
        md_surface_t *s = md_surface_find(c, c->order[j]);
        md_region_t vis;
        uint32_t k, vi;
        if (!s)
            continue;
        md_region_reset(&vis);
        md_region_add_rect(&vis, r);
        for (k = j + 1u; k < c->order_count; k++) {
            md_surface_t *top = md_surface_find(c, c->order[k]);
            md_rect_t orect;
            if (top && md_surface_opaque_rect(c, top, &orect))
                md_region_subtract_rect(&vis, orect);
        }
        if (md_region_empty(&vis)) {
            c->occlusion_culled++;
            continue;
        }
        for (vi = 0u; vi < vis.count; vi++) {
            md_rect_t vr = vis.rects[vi];
            if (c->shell_ui && (s->flags & MD_SURF_DECORATED) &&
                !(s->flags & MD_SURF_FULLSCREEN))
                md_draw_window(c, s, vr);
            else if (s->overlay)
                md_fill_clip(c, (md_rect_t){s->x, s->y, s->width, s->height},
                             c->theme.window_bg, vr);
            else
                md_draw_surface(c, s, vr);
            if (md_parent_modal_blocker(c, s->id)) {
                md_rect_t sr, dr;
                md_surface_outer_rect(c, s, &sr);
                if (md_rect_intersect(&vr, &sr, &dr))
                    md_dim_grayscale_rect(c, dr);
            }
        }
    }
    if (c->preview_active && c->preview_w && c->preview_h) {
        md_rect_t pr = { c->preview_x, c->preview_y,
                         c->preview_w, c->preview_h };
        md_fill_clip(c, (md_rect_t){pr.x, pr.y, pr.w, 2}, 0xFFFFFFu, r);
        md_fill_clip(c, (md_rect_t){pr.x, pr.y + (int32_t)pr.h - 2,
                                    pr.w, 2}, 0xFFFFFFu, r);
        md_fill_clip(c, (md_rect_t){pr.x, pr.y, 2, pr.h}, 0xFFFFFFu, r);
        md_fill_clip(c, (md_rect_t){pr.x + (int32_t)pr.w - 2, pr.y,
                                    2, pr.h}, 0xFFFFFFu, r);
        md_fill_clip(c, (md_rect_t){pr.x + 2, pr.y + 2,
                                    pr.w > 4u ? pr.w - 4u : 1u, 1},
                     0x000000u, r);
        md_fill_clip(c, (md_rect_t){pr.x + 2,
                                    pr.y + (int32_t)pr.h - 3,
                                    pr.w > 4u ? pr.w - 4u : 1u, 1},
                     0x000000u, r);
        md_fill_clip(c, (md_rect_t){pr.x + 2, pr.y + 2, 1,
                                    pr.h > 4u ? pr.h - 4u : 1u},
                     0x000000u, r);
        md_fill_clip(c, (md_rect_t){pr.x + (int32_t)pr.w - 3, pr.y + 2, 1,
                                    pr.h > 4u ? pr.h - 4u : 1u},
                     0x000000u, r);
    }
    if (c->shell_ui && !c->external_shell) {
        md_draw_taskbar(c, r);
        md_draw_start_menu(c, r);
        md_draw_start_submenu_direct(c, 0, r);
        md_draw_start_submenu_direct(c, 1, r);
        md_draw_power_dialog(c, r);
    }
    if (md_has_modal(c)) {
        md_dim_grayscale_rect(c, r);
        md_draw_modal_overlay(c, r);
    }
#ifdef MD_PERF_DEFINED
    uint32_t perf_cur = delta_perf_now_us();
    delta_perf_record(METEORIT_PERF_DRAW_SURFACES,
                      perf_cur - perf_draw_start, r.w * r.h);
#endif
    md_draw_cursor(c, r);
#ifdef MD_PERF_DEFINED
    delta_perf_record(METEORIT_PERF_CURSOR,
                      delta_perf_now_us() - perf_cur, 0);
#endif
}

uint32_t md_full_frame_fallbacks(const md_compositor_t *c)
{
    return c ? c->full_frame_fallbacks : 0u;
}

int md_apply_pending_commits(md_compositor_t *c)
{
    uint32_t i;
    int changed = 0;
#ifdef MD_PERF_DEFINED
    uint32_t perf_t0 = delta_perf_now_us();
#endif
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
                for (k = 0u; k < s->pending_damage[0].count; k++)
                    md_damage_add(c, s->pending_damage[0].rects[k]);
            }
            for (k = 1u; k < s->pending_count; k++) {
                s->pending_buffer[k - 1u] = s->pending_buffer[k];
                s->pending_seq[k - 1u] = s->pending_seq[k];
                s->pending_damage[k - 1u] = s->pending_damage[k];
            }
            md_region_reset(&s->pending_damage[s->pending_count - 1u]);
            s->pending_count--;
        }
        changed++;
    }
#ifdef MD_PERF_DEFINED
    delta_perf_record(METEORIT_PERF_APPLY_PENDING,
                      delta_perf_now_us() - perf_t0, 0);
#endif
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
    c->frames_presented++;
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
        c->frames_presented++;
        c->frame_seq++;
        md_damage_clear_internal(c);
        return 1;
    }
    n = c->damage_region.count;
    if (n == 0u)
        return 0;
    {
        md_rect_t scr = {0, 0, c->width, c->height};
        uint32_t area = 0u;
        for (i = 0; i < n; i++) {
            md_rect_t dr = c->damage_region.rects[i];
            md_rect_t cl;
            md_draw_rect(c, dr);
            if (md_rect_intersect(&dr, &scr, &cl))
                area += cl.w * cl.h;
        }
        c->last_compose_area = area;
    }
    c->last_compose_rects = n;
    c->composed_rects += n;
    c->composed_frames++;
    c->frames_presented++;
    c->frame_seq++;
    md_damage_clear_internal(c);
    return 1;
}

int md_modeset_prepare(md_compositor_t *c, uint32_t width, uint32_t height,
                       uint32_t pitch, uint32_t format, void *fb)
{
    if (!c || width == 0 || height == 0 || width > 4096u || height > 2160u ||
        !fb || format > DELTA_FMT_ARGB8888_LE)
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
    return md_input_target(c);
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
    ev->ts_ns = c->input_ts_ns ? c->input_ts_ns :
                (uint64_t)(c->frame_seq + 1u) * 16666667ull;
}

int md_button_damage_at(md_compositor_t *c, int32_t x, int32_t y)
{
    uint32_t sid = 0;
    int part = 0, kind = 0;
    if (!c || !c->shell_ui)
        return 0;
    if (md_window_hit(c, x, y, &sid, &part)) {
        if (part == MD_HIT_MIN || part == MD_HIT_MAX ||
            part == MD_HIT_CLOSE) {
            md_surface_t *s = md_surface_find(c, sid);
            if (s) {
                md_rect_t min_r, max_r, close_r, *r;
                md_title_button_rects(c, s, &min_r, &max_r, &close_r);
                r = part == MD_HIT_MIN ? &min_r :
                    (part == MD_HIT_MAX ? &max_r : &close_r);
                md_damage_add(c, *r);
                return 1;
            }
        }
        return 0;
    }
    if (md_taskbar_hit(c, x, y, &sid, &kind)) {
        md_rect_t r;
        if (kind == MD_TASKBAR_START && md_taskbar_start_rect(c, &r)) {
            md_damage_add(c, r);
            return 1;
        }
        if (kind == MD_TASKBAR_WINDOW && sid &&
            md_taskbar_item_rect(c, sid, &r)) {
            md_damage_add(c, r);
            return 1;
        }
    }
    return 0;
}

int md_pointer_move2(md_compositor_t *c, int32_t x, int32_t y,
                     uint32_t buttons, md_input_event_t *ev_x,
                     md_input_event_t *ev_y)
{
    uint32_t target;
    int32_t dx, dy, oldx, oldy;
    if (!c)
        return MD_ERR_INVALID;
    oldx = c->pointer_x;
    oldy = c->pointer_y;
    dx = x - oldx;
    dy = y - oldy;
    c->buttons = buttons;
    if (c->cursor.visible)
        md_cursor_set_position(c, x, y);
    else {
        c->cursor.x = x - c->cursor.hot_x;
        c->cursor.y = y - c->cursor.hot_y;
        c->pointer_x = x;
        c->pointer_y = y;
    }
    (void)md_button_damage_at(c, oldx, oldy);
    (void)md_button_damage_at(c, x, y);
    target = md_route_target(c);
    if (ev_x) {
        md_fill_input(c, ev_x, target, MD_INPUT_REL, 0u, dx);
        ev_x->rel_dx = dx;
        ev_x->rel_dy = dy;
    }
    if (ev_y) {
        md_fill_input(c, ev_y, target, MD_INPUT_REL, 1u, dy);
        ev_y->rel_dx = dx;
        ev_y->rel_dy = dy;
    }
    return MD_OK;
}

int md_pointer_move(md_compositor_t *c, int32_t x, int32_t y,
                    uint32_t buttons, md_input_event_t *ev)
{
    return md_pointer_move2(c, x, y, buttons, ev, 0);
}

int md_pointer_move_abs(md_compositor_t *c, int32_t x, int32_t y,
                        uint32_t buttons, md_input_event_t *ev)
{
    int rc;
    if (!c)
        return MD_ERR_INVALID;
    if (c->width && (x < 0 || (uint32_t)x >= c->width))
        return MD_ERR_INVALID;
    if (c->height && (y < 0 || (uint32_t)y >= c->height))
        return MD_ERR_INVALID;
    rc = md_pointer_move2(c, x, y, buttons, ev, 0);
    if (rc == MD_OK && ev) {
        ev->type = MD_INPUT_ABS;
        ev->code = 0u;
        ev->value = x;
        ev->abs_x = x;
        ev->abs_y = y;
    }
    return rc;
}

int md_pointer_button(md_compositor_t *c, uint32_t button, int pressed,
                      md_input_event_t *ev)
{
    uint32_t target;
    uint32_t bit;
    if (!c)
        return MD_ERR_INVALID;
    (void)md_button_damage_at(c, c->pointer_x, c->pointer_y);
    bit = 1u << ((button > 0u ? button - 1u : 0u) & 15u);
    if (pressed) {
        target = md_input_target(c);
        if (target && c->grab_surface == 0u)
            c->grab_surface = target;
        c->buttons |= bit;
    } else {
        target = md_input_target(c);
        c->buttons &= ~bit;
        if (c->buttons == 0u && c->pointer_grab == 0u)
            c->grab_surface = 0u;
    }
    md_fill_input(c, ev, target, MD_INPUT_BUTTON, button,
                  pressed ? 1 : 0);
    if (ev) {
        ev->pressed = pressed ? 1 : 0;
        ev->mods = c->buttons;
    }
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

static uint32_t md_ru_letter(uint32_t code)
{
    switch (code) {
    case 16u: return 0x0439u; case 17u: return 0x0446u;
    case 18u: return 0x0443u; case 19u: return 0x043Au;
    case 20u: return 0x0435u; case 21u: return 0x043Du;
    case 22u: return 0x0433u; case 23u: return 0x0448u;
    case 24u: return 0x0449u; case 25u: return 0x0437u;
    case 30u: return 0x0444u; case 31u: return 0x044Bu;
    case 32u: return 0x0432u; case 33u: return 0x0430u;
    case 34u: return 0x043Fu; case 35u: return 0x0440u;
    case 36u: return 0x043Eu; case 37u: return 0x043Bu;
    case 38u: return 0x0434u;
    case 44u: return 0x044Fu; case 45u: return 0x0447u;
    case 46u: return 0x0441u; case 47u: return 0x043Cu;
    case 48u: return 0x0438u; case 49u: return 0x0442u;
    case 50u: return 0x044Cu;
    default: return 0u;
    }
}

int md_keymap_translate(uint32_t key, uint32_t mods, uint32_t layout,
                        uint32_t *codepoint_out, uint32_t *mods_out)
{
    uint32_t cp = 0;
    int shift = (mods & MD_MOD_SHIFT) != 0u;
    int caps = (mods & MD_MOD_CAPS) != 0u;
    if (!codepoint_out)
        return 0;
    if (layout >= MD_KEY_LAYOUT_COUNT)
        layout = MD_KEY_LAYOUT_US;
    if (key >= 2u && key <= 11u) {
        static const char digits[] = "1234567890";
        static const char shifted[] = "!@#$%^&*()";
        cp = (uint32_t)(shift ? shifted[key - 2u] : digits[key - 2u]);
    } else if ((key >= 16u && key <= 25u) ||
               (key >= 30u && key <= 38u) ||
               (key >= 44u && key <= 50u)) {
        int upper = (shift != caps);
        if (layout == MD_KEY_LAYOUT_RU) {
            cp = md_ru_letter(key);
            if (cp && upper)
                cp -= 0x20u; /* Cyrillic uppercase */
        } else {
            static const char row1[] = "qwertyuiop";
            static const char row2[] = "asdfghjkl";
            static const char row3[] = "zxcvbnm";
            if (key <= 25u) cp = (uint32_t)row1[key - 16u];
            else if (key <= 38u) cp = (uint32_t)row2[key - 30u];
            else cp = (uint32_t)row3[key - 44u];
            if (upper) cp -= 0x20u;
        }
    } else if (key == 57u) cp = ' ';
    else if (key == 28u) cp = '\n';
    else if (key == 15u) cp = '\t';
    else if (key == 14u) cp = 0x08u;
    else if (key == 1u) cp = 0x1Bu;
    else {
        static const char base[] = "-=[];'`\\,./";
        static const char shifted[] = "_+{}:\"~|<>?";
        static const uint8_t map_key[] = {12u, 13u, 26u, 27u, 39u, 40u,
                                          41u, 43u, 51u, 52u, 53u};
        uint32_t i;
        for (i = 0u; i < sizeof(map_key); i++) {
            if (key == map_key[i]) {
                cp = (uint32_t)(shift ? shifted[i] : base[i]);
                break;
            }
        }
    }
    if (!cp)
        return 0;
    *codepoint_out = cp;
    if (mods_out)
        *mods_out = mods;
    return 1;
}

static uint32_t md_dead_combine(uint32_t dead, uint32_t cp)
{
    if (!dead || !cp)
        return 0u;
    if (dead == 0x300u) { /* grave */
        switch (cp) {
        case 'a': return 0xE0u; case 'e': return 0xE8u;
        case 'i': return 0xECu; case 'o': return 0xF2u;
        case 'u': return 0xF9u;
        case 'A': return 0xC0u; case 'E': return 0xC8u;
        case 'I': return 0xCCu; case 'O': return 0xD2u;
        case 'U': return 0xD9u;
        default: return 0u;
        }
    }
    if (dead == 0x301u) { /* acute */
        switch (cp) {
        case 'a': return 0xE1u; case 'e': return 0xE9u;
        case 'i': return 0xEDu; case 'o': return 0xF3u;
        case 'u': return 0xFAu; case 'y': return 0xFDu;
        case 'c': return 0x107u; case 'n': return 0x144u;
        case 'A': return 0xC1u; case 'E': return 0xC9u;
        case 'I': return 0xCDu; case 'O': return 0xD3u;
        case 'U': return 0xDAu; case 'Y': return 0xDDu;
        case 'C': return 0x106u; case 'N': return 0x143u;
        default: return 0u;
        }
    }
    if (dead == 0x302u) { /* circumflex */
        switch (cp) {
        case 'a': return 0xE2u; case 'e': return 0xEAu;
        case 'i': return 0xEEu; case 'o': return 0xF4u;
        case 'u': return 0xFBu;
        case 'A': return 0xC2u; case 'E': return 0xCAu;
        case 'I': return 0xCEu; case 'O': return 0xD4u;
        case 'U': return 0xDBu;
        default: return 0u;
        }
    }
    if (dead == 0x303u) { /* tilde */
        switch (cp) {
        case 'a': return 0xE3u; case 'e': return 0x1EBDu;
        case 'i': return 0x129u; case 'o': return 0xF5u;
        case 'u': return 0x169u; case 'n': return 0xF1u;
        case 'A': return 0xC3u; case 'E': return 0x1EBCu;
        case 'I': return 0x128u; case 'O': return 0xD5u;
        case 'U': return 0x168u; case 'N': return 0xD1u;
        default: return 0u;
        }
    }
    return 0u;
}

int md_key_event_ex(md_compositor_t *c, uint32_t key, uint32_t mods,
                    int pressed, int repeat, md_input_event_t *ev_key,
                    md_input_event_t *ev_text)
{
    uint32_t target;
    uint32_t modal;
    if (!c)
        return MD_ERR_INVALID;
    modal = md_modal_surface_id(c);
    target = modal ? modal :
             (c->keyboard_grab ? c->keyboard_grab : c->focus_surface);
    if (!modal && target) {
        uint32_t blk = md_parent_modal_blocker(c, target);
        if (blk)
            target = blk;
    }
    if (ev_key) {
        uint32_t v = (mods & 0xFFu) |
                     (pressed ? MD_KEY_PRESSED : 0u) |
                     (repeat ? MD_KEY_REPEAT : 0u);
        md_fill_input(c, ev_key, target, MD_INPUT_KEY, key, (int32_t)v);
        ev_key->mods = mods;
        ev_key->pressed = pressed ? 1 : 0;
        ev_key->repeat = repeat ? 1u : 0u;
    }
    if (ev_text) {
        md_zero(ev_text, (uint32_t)sizeof(*ev_text));
        if (pressed) {
            uint32_t cp = 0, om = mods;
            if ((mods & MD_MOD_ALTGR) && !(mods & (MD_MOD_CTRL | MD_MOD_ALT))) {
                /* Базовые US-international мёртвые клавиши через AltGr. */
                if (key == 41u || key == 40u || key == 7u) {
                    if (key == 41u)
                        c->dead_key = (mods & MD_MOD_SHIFT) ? 0x303u : 0x300u;
                    else if (key == 40u)
                        c->dead_key = 0x301u;
                    else
                        c->dead_key = 0x302u;
                    return MD_OK;
                }
            }
            if (!(mods & (MD_MOD_CTRL | MD_MOD_ALT)) &&
                md_keymap_translate(key, mods, c->keyboard_layout, &cp,
                                    &om)) {
                uint8_t tmp[4];
                uint32_t len = 0, combined;
                if (c->dead_key) {
                    combined = md_dead_combine(c->dead_key, cp);
                    c->dead_key = 0u;
                    if (combined)
                        cp = combined;
                }
                if (cp < 0x80u) {
                    tmp[0] = (uint8_t)cp;
                    len = 1u;
                } else if (cp < 0x800u) {
                    tmp[0] = (uint8_t)(0xC0u | (cp >> 6));
                    tmp[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
                    len = 2u;
                } else {
                    tmp[0] = (uint8_t)(0xE0u | (cp >> 12));
                    tmp[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                    tmp[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
                    len = 3u;
                }
                md_fill_input(c, ev_text, target, MD_INPUT_TEXT, cp,
                              (int32_t)om);
                ev_text->codepoint = cp;
                ev_text->mods = om;
                ev_text->text_len = len;
                for (uint32_t i = 0; i < len; i++)
                    ev_text->text[i] = tmp[i];
            }
        }
    }
    return MD_OK;
}

int md_key_event(md_compositor_t *c, uint32_t key, uint32_t mods,
                 md_input_event_t *ev)
{
    return md_key_event_ex(c, key, mods, 1, 0, ev, 0);
}

void md_set_keyboard_layout(md_compositor_t *c, uint32_t layout)
{
    if (c && layout < MD_KEY_LAYOUT_COUNT)
        c->keyboard_layout = layout;
}

void md_set_input_time(md_compositor_t *c, uint64_t ts_ns)
{
    if (c)
        c->input_ts_ns = ts_ns;
}

int md_grab_keyboard(md_compositor_t *c, uint32_t id)
{
    if (!c)
        return MD_ERR_INVALID;
    if (id != 0u && !md_surface_exists(c, id))
        return MD_ERR_NOT_FOUND;
    c->keyboard_grab = id;
    return MD_OK;
}

void md_ungrab_keyboard(md_compositor_t *c)
{
    if (c)
        c->keyboard_grab = 0u;
}

uint32_t md_keyboard_grab(const md_compositor_t *c)
{
    return c ? c->keyboard_grab : 0u;
}

int md_grab_pointer(md_compositor_t *c, uint32_t id)
{
    if (!c)
        return MD_ERR_INVALID;
    if (id != 0u && !md_surface_exists(c, id))
        return MD_ERR_NOT_FOUND;
    c->pointer_grab = id;
    return MD_OK;
}

void md_ungrab_pointer(md_compositor_t *c)
{
    if (c)
        c->pointer_grab = 0u;
}

uint32_t md_pointer_grab(const md_compositor_t *c)
{
    return c ? c->pointer_grab : 0u;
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
    md_init(&c, 64u, 64u, 64u * 4u, DELTA_FMT_XRGB8888_LE, fb);
    st = md_surface_create(&c, 11, 16u, 16u, 0u, DELTA_FMT_XRGB8888_LE, &a);
    if (st != MD_OK || a == 0u)
        return -1;
    st = md_surface_create(&c, 12, 16u, 16u, 0u, DELTA_FMT_XRGB8888_LE, &b);
    if (st != MD_OK || b == 0u || md_surface_z(&c, b) <= md_surface_z(&c, a))
        return -2;
    md_zero(&b0, (uint32_t)sizeof(b0));
    b0.pixels = px0; b0.width = 16; b0.height = 16; b0.pitch = 64;
    b0.format = DELTA_FMT_XRGB8888_LE; b0.size = 1024;
    md_zero(&b1, (uint32_t)sizeof(b1));
    b1.pixels = px1; b1.width = 16; b1.height = 16; b1.pitch = 64;
    b1.format = DELTA_FMT_XRGB8888_LE; b1.size = 1024;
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
    st = md_modeset_prepare(&c, 32u, 32u, 128u, DELTA_FMT_XRGB8888_LE, fb);
    if (st != MD_OK || !md_modeset_pending(&c))
        return -17;
    if (md_modeset_commit(&c) != MD_OK || c.width != 32u || c.height != 32u)
        return -18;
    return 0;
}
