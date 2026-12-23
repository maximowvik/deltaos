/* meteoritd_theme.c — минимальный CSS-парсер темы WM (Windows 98 и др.). */

#include "meteoritd_theme.h"

static uint32_t th_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int th_ncmp(const char *a, const char *b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i])
            return (unsigned char)a[i] < (unsigned char)b[i] ? -1 : 1;
        if (!a[i])
            return 0;
    }
    return 0;
}

static int th_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '\f' || c == '\v';
}

static int th_is_name(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_';
}

static int th_hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int th_starts(const char *s, uint32_t len, uint32_t i, const char *lit)
{
    uint32_t k = 0;
    while (lit[k]) {
        if (i + k >= len || s[i + k] != lit[k])
            return 0;
        k++;
    }
    return 1;
}

static uint32_t th_color(const char *v, uint32_t len, int *ok)
{
    uint32_t i = 0;
    *ok = 0;
    while (i < len && th_is_space(v[i])) i++;
    if (i >= len)
        return 0u;
    if (v[i] == '#') {
        int d[6], n = 0;
        i++;
        while (i < len && th_hex(v[i]) >= 0 && n < 6) {
            d[n++] = th_hex(v[i]);
            i++;
        }
        if (n == 3) {
            uint32_t r = (uint32_t)(d[0] * 17);
            uint32_t g = (uint32_t)(d[1] * 17);
            uint32_t b = (uint32_t)(d[2] * 17);
            *ok = 1;
            return (r << 16) | (g << 8) | b;
        }
        if (n == 6) {
            uint32_t r = (uint32_t)(d[0] * 16 + d[1]);
            uint32_t g = (uint32_t)(d[2] * 16 + d[3]);
            uint32_t b = (uint32_t)(d[4] * 16 + d[5]);
            *ok = 1;
            return (r << 16) | (g << 8) | b;
        }
        return 0u;
    }
    if (th_starts(v, len, i, "rgb") || th_starts(v, len, i, "RGB")) {
        uint32_t vals[3] = {0u, 0u, 0u};
        int n = 0;
        while (i < len && v[i] != '(') i++;
        if (i < len) i++;
        while (i < len && n < 3) {
            uint32_t x = 0;
            int any = 0;
            while (i < len && th_is_space(v[i])) i++;
            while (i < len && v[i] >= '0' && v[i] <= '9') {
                x = x * 10u + (uint32_t)(v[i] - '0');
                i++;
                any = 1;
            }
            if (any) {
                if (x > 255u) x = 255u;
                vals[n++] = x;
            }
            while (i < len && v[i] != ',' && v[i] != ')') i++;
            if (i < len && v[i] == ',') i++;
        }
        if (n == 3) {
            *ok = 1;
            return (vals[0] << 16) | (vals[1] << 8) | vals[2];
        }
        return 0u;
    }
    {
        struct { const char *name; uint32_t rgb; } names[] = {
            {"white", 0xFFFFFFu}, {"black", 0x000000u},
            {"silver", 0xC0C0C0u}, {"gray", 0x808080u},
            {"grey", 0x808080u}, {"navy", 0x000080u},
            {"teal", 0x008080u}, {"red", 0xFF0000u},
            {"green", 0x008000u}, {"blue", 0x0000FFu},
            {"yellow", 0xFFFF00u}, {"transparent", 0x000000u}
        };
        uint32_t k;
        for (k = 0u; k < sizeof(names) / sizeof(names[0]); k++) {
            uint32_t nl = th_strlen(names[k].name);
            if (len - i >= nl && th_ncmp(v + i, names[k].name, nl) == 0) {
                *ok = 1;
                return names[k].rgb;
            }
        }
    }
    return 0u;
}

static int th_uint(const char *v, uint32_t len, uint32_t *out)
{
    uint32_t i = 0, x = 0;
    int any = 0;
    while (i < len && th_is_space(v[i])) i++;
    while (i < len && v[i] >= '0' && v[i] <= '9') {
        if (x < 100000u)
            x = x * 10u + (uint32_t)(v[i] - '0');
        i++;
        any = 1;
    }
    if (!any)
        return 0;
    *out = x;
    return 1;
}

static int th_eq(const char *a, uint32_t nlen, const char *lit)
{
    uint32_t i = 0;
    while (lit[i]) {
        if (i >= nlen || a[i] != lit[i])
            return 0;
        i++;
    }
    return i == nlen;
}

static int th_string(const char *v, uint32_t len, char *out, uint32_t cap)
{
    uint32_t i = 0, j = 0, n = len;
    while (i < n && th_is_space(v[i])) i++;
    while (n > i && th_is_space(v[n - 1])) n--;
    if (n >= i + 2u &&
        ((v[i] == '"' && v[n - 1] == '"') ||
         (v[i] == '\'' && v[n - 1] == '\''))) {
        i++;
        n--;
    }
    if (!out || cap < 2u)
        return 0;
    while (i < n && j + 1u < cap)
        out[j++] = v[i++];
    out[j] = 0;
    return j > 0u;
}

static void th_apply_color(const char *name, uint32_t nlen, const char *v,
                           uint32_t vlen, md_theme_t *t, int *applied)
{
    int ok = 0;
    uint32_t rgb = th_color(v, vlen, &ok);
    uint32_t *dst = 0;
    if (!ok)
        return;
    if (nlen == 12 && th_ncmp(name, "--desktop-bg", 12) == 0)
        dst = &t->desktop_bg;
    else if (nlen == 11 && th_ncmp(name + 2, "window-bg", 9) == 0)
        dst = &t->window_bg;
    else if (nlen == 11 && th_ncmp(name + 2, "window-fg", 9) == 0)
        dst = &t->window_fg;
    else if (nlen == 14 && th_ncmp(name + 2, "window-light", 12) == 0)
        dst = &t->window_light;
    else if (nlen == 15 && th_ncmp(name + 2, "window-shadow", 13) == 0)
        dst = &t->window_shadow;
    else if (nlen == 13 && th_ncmp(name + 2, "window-dark", 11) == 0)
        dst = &t->window_dark;
    else if (nlen == 17 && th_ncmp(name + 2, "title-active-bg", 15) == 0)
        dst = &t->title_active_bg;
    else if (nlen == 17 && th_ncmp(name + 2, "title-active-fg", 15) == 0)
        dst = &t->title_active_fg;
    else if (nlen == 19 && th_ncmp(name + 2, "title-inactive-bg", 17) == 0)
        dst = &t->title_inactive_bg;
    else if (nlen == 19 && th_ncmp(name + 2, "title-inactive-fg", 17) == 0)
        dst = &t->title_inactive_fg;
    else if (nlen == 11 && th_ncmp(name + 2, "button-bg", 9) == 0)
        dst = &t->button_bg;
    else if (nlen == 11 && th_ncmp(name + 2, "button-fg", 9) == 0)
        dst = &t->button_fg;
    else if (nlen == 14 && th_ncmp(name + 2, "button-light", 12) == 0)
        dst = &t->button_light;
    else if (nlen == 15 && th_ncmp(name + 2, "button-shadow", 13) == 0)
        dst = &t->button_shadow;
    else if (nlen == 13 && th_ncmp(name + 2, "button-dark", 11) == 0)
        dst = &t->button_dark;
    else if (th_eq(name, nlen, "--button-border"))
        dst = &t->button_border;
    else if (th_eq(name, nlen, "--button-hover-bg"))
        dst = &t->button_hover_bg;
    else if (th_eq(name, nlen, "--button-hover-fg"))
        dst = &t->button_hover_fg;
    else if (th_eq(name, nlen, "--button-hover-border"))
        dst = &t->button_hover_border;
    else if (th_eq(name, nlen, "--button-active-bg"))
        dst = &t->button_active_bg;
    else if (th_eq(name, nlen, "--button-active-fg"))
        dst = &t->button_active_fg;
    else if (th_eq(name, nlen, "--button-active-border"))
        dst = &t->button_active_border;
    else if (nlen == 12 && th_ncmp(name + 2, "taskbar-bg", 10) == 0)
        dst = &t->taskbar_bg;
    else if (nlen == 12 && th_ncmp(name + 2, "taskbar-fg", 10) == 0)
        dst = &t->taskbar_fg;
    else if (nlen == 19 && th_ncmp(name + 2, "taskbar-button-bg", 17) == 0)
        dst = &t->taskbar_button_bg;
    else if (nlen == 19 && th_ncmp(name + 2, "taskbar-button-fg", 17) == 0)
        dst = &t->taskbar_button_fg;
    else if (nlen == 19 && th_ncmp(name + 2, "taskbar-active-bg", 17) == 0)
        dst = &t->taskbar_active_bg;
    else if (nlen == 19 && th_ncmp(name + 2, "taskbar-active-fg", 17) == 0)
        dst = &t->taskbar_active_fg;
    else if (th_eq(name, nlen, "--start-bg"))
        dst = &t->start_bg;
    else if (th_eq(name, nlen, "--start-fg"))
        dst = &t->start_fg;
    else if (th_eq(name, nlen, "--start-hover-bg"))
        dst = &t->start_hover_bg;
    else if (th_eq(name, nlen, "--start-hover-fg"))
        dst = &t->start_hover_fg;
    else if (th_eq(name, nlen, "--start-border"))
        dst = &t->start_border;
    else if (th_eq(name, nlen, "--clock-bg"))
        dst = &t->clock_bg;
    else if (th_eq(name, nlen, "--clock-fg"))
        dst = &t->clock_fg;
    if (dst) {
        *dst = rgb;
        (*applied)++;
    }
    (void)name;
}

static int th_apply_prop(const char *name, uint32_t nlen, const char *v,
                         uint32_t vlen, md_theme_t *t)
{
    uint32_t n = 0;
    uint32_t *num = 0;
    int applied = 0;
    if (nlen < 3 || name[0] != '-' || name[1] != '-')
        return 0;
    if (th_eq(name, nlen, "--font-family")) {
        if (th_string(v, vlen, t->font_family,
                      (uint32_t)sizeof(t->font_family)))
            return 1;
        return 0;
    }
    th_apply_color(name, nlen, v, vlen, t, &applied);
    if (applied)
        return 1;
    if (nlen == 12 && th_ncmp(name + 2, "titlebar-h", 10) == 0)
        num = &t->titlebar_h;
    else if (nlen == 10 && th_ncmp(name + 2, "border-w", 8) == 0)
        num = &t->border_w;
    else if (nlen == 11 && th_ncmp(name + 2, "taskbar-h", 9) == 0)
        num = &t->taskbar_h;
    else if (nlen == 10 && th_ncmp(name + 2, "button-w", 8) == 0)
        num = &t->button_w;
    else if (nlen == 10 && th_ncmp(name + 2, "button-h", 8) == 0)
        num = &t->button_h;
    else if (th_eq(name, nlen, "--title-font-size"))
        num = &t->title_font_px;
    else if (th_eq(name, nlen, "--button-font-size"))
        num = &t->button_font_px;
    else if (th_eq(name, nlen, "--taskbar-font-size"))
        num = &t->taskbar_font_px;
    else if (th_eq(name, nlen, "--title-pad"))
        num = &t->title_pad;
    else if (th_eq(name, nlen, "--button-pad"))
        num = &t->button_pad;
    else if (th_eq(name, nlen, "--button-gap"))
        num = &t->button_gap;
    else if (th_eq(name, nlen, "--taskbar-pad"))
        num = &t->taskbar_pad;
    else if (th_eq(name, nlen, "--taskbar-gap"))
        num = &t->taskbar_gap;
    else if (th_eq(name, nlen, "--taskbar-start-w"))
        num = &t->taskbar_start_w;
    else if (th_eq(name, nlen, "--start-item-h"))
        num = &t->start_item_h;
    else if (th_eq(name, nlen, "--start-w"))
        num = &t->start_w;
    else if (th_eq(name, nlen, "--clock-font-size"))
        num = &t->clock_font_px;
    else if (th_eq(name, nlen, "--clock-w"))
        num = &t->clock_w;
    if (!num || !th_uint(v, vlen, &n))
        return 0;
    if (n < 1u) n = 1u;
    if (n > 128u) n = 128u;
    *num = n;
    return 1;
}

int md_theme_parse_css(md_theme_t *t, const char *css, uint32_t len)
{
    uint32_t i = 0;
    int applied = 0;
    if (!t || !css)
        return 0;
    while (i < len) {
        if (css[i] == '/' && i + 1u < len && css[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len && !(css[i] == '*' && css[i + 1u] == '/'))
                i++;
            if (i + 1u < len) i += 2u;
            continue;
        }
        if (css[i] == '-' && i + 1u < len && css[i + 1u] == '-') {
            uint32_t ns = i;
            uint32_t ne, vs, ve;
            i += 2u;
            while (i < len && th_is_name(css[i])) i++;
            ne = i;
            while (i < len && th_is_space(css[i])) i++;
            if (i >= len || css[i] != ':') {
                i = ns + 2u;
                continue;
            }
            i++;
            while (i < len && th_is_space(css[i])) i++;
            vs = i;
            while (i < len && css[i] != ';' && css[i] != '}') i++;
            ve = i;
            while (ve > vs && th_is_space(css[ve - 1u])) ve--;
            if (th_apply_prop(css + ns, ne - ns, css + vs, ve - vs, t))
                applied++;
            if (i < len && css[i] == ';') i++;
            continue;
        }
        i++;
    }
    return applied;
}
