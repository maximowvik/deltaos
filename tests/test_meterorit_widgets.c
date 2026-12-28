/* Host-тест логики libmeterorit-widgets (без DGL/отрисовки). */
#include <stdio.h>
#include <string.h>
#include "meterorit_widgets.h"

static int fails;
static mw_context_t ctx;

static void check(int ok, const char *what)
{
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

static mw_widget_t *ev(int type, int x, int y, int key,
                       unsigned mods, uint32_t cp, int wheel, int dt)
{
    mw_input_t in;
    memset(&in, 0, sizeof(in));
    in.type = type;
    in.x = x;
    in.y = y;
    in.button = 1;
    in.key = key;
    in.mods = mods;
    in.codepoint = cp;
    in.wheel = wheel;
    in.dt_ms = dt;
    return mw_ctx_event(&ctx, &in);
}

static void click(int x, int y)
{
    (void)ev(MW_EV_DOWN, x, y, 0, 0, 0, 0, 0);
    (void)ev(MW_EV_UP, x, y, 0, 0, 0, 0, 0);
}

static void keyp(int key, unsigned mods)
{
    (void)ev(MW_EV_KEY, 0, 0, key, mods, 0, 0, 0);
}

static void textp(uint32_t cp)
{
    (void)ev(MW_EV_TEXT, 0, 0, 0, 0, cp, 0, 0);
}

static void test_basic_controls(void)
{
    mw_widget_t *btn, *chk, *r1, *r2, *gb;
    mw_ctx_init(&ctx, 0);
    btn = mw_add(&ctx, MW_BUTTON, 1, 10, 10, 120, 24);
    chk = mw_add(&ctx, MW_CHECKBOX, 2, 10, 40, 160, 24);
    gb = mw_add(&ctx, MW_GROUPBOX, 3, 10, 70, 200, 100);
    r1 = mw_add(&ctx, MW_RADIO, 4, 20, 90, 150, 24);
    r2 = mw_add(&ctx, MW_RADIO, 5, 20, 116, 150, 24);
    check(btn && chk && gb && r1 && r2, "create standard controls");
    mw_set_text(btn, "OK");
    mw_set_text(chk, "Check");
    mw_set_text(r1, "One");
    mw_set_text(r2, "Two");
    r1->group = 1;
    r2->group = 1;
    r1->checked = 1;

    check(btn->rect.w == 120 && (btn->flags & MW_F_VISIBLE), "button init");
    check(btn->minv == 0 && btn->maxv == 100 && btn->buddy_id == -1,
          "defaults");

    mw_clear_changed(btn);
    (void)ev(MW_EV_DOWN, 20, 20, 0, 0, 0, 0, 0);
    check(btn->pressed == 1, "button pressed");
    (void)ev(MW_EV_UP, 20, 20, 0, 0, 0, 0, 0);
    check((btn->changed & MW_CH_CLICK) != 0, "button click");

    chk->checked = 0;
    click(20, 50);
    check(chk->checked == 1, "checkbox toggled on");
    check((chk->changed & MW_CH_CHECK) != 0, "checkbox changed bit");
    click(20, 50);
    check(chk->checked == 0, "checkbox toggled off");

    check(r1->checked == 1 && r2->checked == 0, "radio initial");
    click(20, 126);
    check(r1->checked == 0 && r2->checked == 1, "radio group exclusive");
    keyp(MW_KEY_SPACE, 0);
    check(r2->checked == 1, "radio space stays checked");
    check(gb->text[0] == '\0', "groupbox text empty");
    mw_set_text(gb, "Group");
    check(strcmp(gb->text, "Group") == 0, "groupbox label");
}

static void test_edit(void)
{
    mw_widget_t *e;
    int id;
    mw_ctx_init(&ctx, 0);
    e = mw_add(&ctx, MW_EDIT, 1, 10, 10, 240, 24);
    mw_set_text(e, "abc");
    click(10 + 4 + 12 + 5, 20); /* после 'a' */
    check(ctx.focus == e, "edit focus");
    textp('X');
    check(strcmp(e->text, "aXbc") == 0, "edit text insert");
    check((e->changed & MW_CH_TEXT) != 0, "edit changed bit");
    keyp(MW_KEY_BACKSPACE, 0);
    check(strcmp(e->text, "abc") == 0, "edit backspace");
    keyp(MW_KEY_DELETE, 0);
    check(strcmp(e->text, "ac") == 0, "edit delete");
    keyp(MW_KEY_LEFT, 0);
    keyp(MW_KEY_LEFT, 0);
    textp(0x0416u); /* Ж */
    check(strcmp(e->text, "\xD0\x96" "ac") == 0, "edit utf8 insert");
    keyp(MW_KEY_HOME, 0);
    keyp(MW_KEY_END, 0);
    check(e->cursor == e->text_len, "edit home/end");
    e->password = 1;
    check((e->flags & MW_F_READONLY) == 0, "edit not readonly");
    mw_set_readonly(e, 1);
    textp('Z');
    check(strchr(e->text, 'Z') == 0, "edit readonly ignores text");
    id = 0;
    (void)id;
}

static void test_lists(void)
{
    mw_widget_t *lb, *cb, *lv, *tr, *hdr, *tab;
    mw_item_t li[5], ci[4], vi[5], ti[7], hi[2], tabi[3];
    int i, x, w;
    mw_ctx_init(&ctx, 0);
    for (i = 0; i < 5; i++) mw_item_init(&li[i], "item", "", 0);
    lb = mw_add(&ctx, MW_LISTBOX, 1, 10, 10, 160, 76); /* 3 строки */
    mw_set_items(lb, li, 5, 5);
    click(20, 10 + 2 + 24 + 5);
    check(lb->selected == 1, "listbox click row 1");
    check((lb->changed & MW_CH_SELECT) != 0, "listbox changed bit");
    keyp(MW_KEY_DOWN, 0);
    check(lb->selected == 2, "listbox key down");
    keyp(MW_KEY_END, 0);
    check(lb->selected == 4 && lb->top == 2, "listbox end scrolls");
    (void)ev(MW_EV_WHEEL, 20, 20, 0, 0, 0, 1, 0);
    check(lb->top == 0, "listbox wheel up");

    for (i = 0; i < 4; i++) mw_item_init(&ci[i], "combo", "", 0);
    mw_item_init(&ci[2], "two", "", 0);
    cb = mw_add(&ctx, MW_COMBOBOX, 2, 10, 200, 160, 24);
    mw_set_items(cb, ci, 4, 4);
    mw_set_text(cb, "one");
    click(20, 210);
    check(cb->pressed == 1 && (cb->changed & MW_CH_OPEN), "combo opens");
    click(20, 200 + 24 + 2 + 24 * 2 + 5); /* третий пункт */
    check(cb->selected == 2, "combo select item");
    check(strcmp(cb->text, "two") == 0, "combo updates text");
    check(cb->pressed == 0, "combo closes after pick");

    for (i = 0; i < 5; i++) mw_item_init(&vi[i], "row", "", 0);
    lv = mw_add(&ctx, MW_LISTVIEW, 3, 10, 300, 200, 124);
    mw_set_items(lv, vi, 5, 5);
    click(20, 300 + 2 + 24 + 5);
    check(lv->selected == 1, "listview click");
    keyp(MW_KEY_DOWN, 0);
    check(lv->selected == 2, "listview key down");

    mw_item_init(&ti[0], "root", "", 0); ti[0].expanded = 1;
    mw_item_init(&ti[1], "child", "", 1); ti[1].expanded = 0;
    mw_item_init(&ti[2], "grand", "", 2);
    mw_item_init(&ti[3], "child2", "", 1); ti[3].expanded = 0;
    mw_item_init(&ti[4], "grand2", "", 2);
    mw_item_init(&ti[5], "leaf", "", 0);
    mw_item_init(&ti[6], "leaf2", "", 0);
    tr = mw_add(&ctx, MW_TREEVIEW, 4, 220, 10, 180, 124);
    mw_set_items(tr, ti, 7, 7);
    tr->selected = 0;
    click(220 + 4 + 4, 10 + 2 + 5); /* экспандер корня */
    check(ti[0].expanded == 0, "tree collapse root");
    click(220 + 4 + 4, 10 + 2 + 5);
    check(ti[0].expanded == 1, "tree expand root");
    keyp(MW_KEY_DOWN, 0);
    check(tr->selected == 1, "tree key down to child");
    keyp(MW_KEY_RIGHT, 0);
    check(ti[1].expanded == 1, "tree right expands child");
    keyp(MW_KEY_RIGHT, 0);
    check(tr->selected == 2, "tree right moves to grandchild");
    keyp(MW_KEY_LEFT, 0);
    check(tr->selected == 1, "tree left moves to parent");

    mw_item_init(&hi[0], "Name", "", 0); hi[0].width = 100;
    mw_item_init(&hi[1], "Type", "", 0);
    hdr = mw_add(&ctx, MW_HEADER, 5, 10, 450, 200, 24);
    mw_set_items(hdr, hi, 2, 2);
    click(10 + 100 + 10, 460);
    check(hdr->selected == 1 && hdr->sort_dir == 0, "header select col");
    click(10 + 100 + 10, 460);
    check(hdr->selected == 1 && hdr->sort_dir == 1, "header toggle sort");
    keyp(MW_KEY_LEFT, 0);
    check(hdr->selected == 0, "header key left");

    mw_item_init(&tabi[0], "One", "", 0);
    mw_item_init(&tabi[1], "Two", "", 0);
    mw_item_init(&tabi[2], "Three", "", 0);
    tab = mw_add(&ctx, MW_TABCONTROL, 6, 10, 500, 300, 26);
    mw_set_items(tab, tabi, 3, 3);
    /* "One": 3 символа * 12 px + 20 = 56 (минимальная ширина вкладки) */
    x = 10 + 2 + 56 + 5;
    w = 10;
    (void)w;
    click(x, 510);
    check(tab->selected == 1 && (tab->changed & MW_CH_TAB),
          "tab click second");
    keyp(MW_KEY_RIGHT, 0);
    check(tab->selected == 2, "tab key right");
    keyp(MW_KEY_LEFT, 0);
    check(tab->selected == 1, "tab key left");
}

static void test_value_controls(void)
{
    mw_widget_t *sb, *tr, *pg, *ud, *ed, *ip, *an;
    mw_ctx_init(&ctx, 0);
    sb = mw_add(&ctx, MW_SCROLLBAR, 1, 10, 10, 18, 100);
    mw_set_range(sb, 0, 100, 50);
    sb->page = 20;
    click(20, 10 + 100 - 5); /* нижняя стрелка */
    check(sb->value == 51, "scrollbar down arrow");
    keyp(MW_KEY_HOME, 0);
    check(sb->value == 0, "scrollbar home");
    keyp(MW_KEY_END, 0);
    check(sb->value == 100, "scrollbar end");
    keyp(MW_KEY_LEFT, 0);
    check(sb->value == 99, "scrollbar key left from max");
    mw_set_range(sb, 0, 100, 0);
    /* тянем бегунок вниз (при value=0 он в начале трека) */
    (void)ev(MW_EV_DOWN, 20, 10 + 18 + 5, 0, 0, 0, 0, 0);
    check(ctx.active == sb, "scrollbar thumb drag started");
    (void)ev(MW_EV_MOVE, 20, 10 + 18 + 40, 0, 0, 0, 0, 0);
    (void)ev(MW_EV_UP, 20, 10 + 18 + 40, 0, 0, 0, 0, 0);
    check(sb->value > 0, "scrollbar drag increases value");

    tr = mw_add(&ctx, MW_TRACKBAR, 2, 100, 10, 200, 24);
    mw_set_range(tr, 0, 100, 0);
    click(100 + 190, 22);
    check(tr->value >= 90 && tr->value <= 100, "trackbar click near max");
    mw_set_range(tr, 0, 100, 0);
    (void)ev(MW_EV_DOWN, 100 + 10, 22, 0, 0, 0, 0, 0);
    (void)ev(MW_EV_MOVE, 100 + 110, 22, 0, 0, 0, 0, 0);
    check(tr->value >= 45 && tr->value <= 55, "trackbar drag middle");
    keyp(MW_KEY_END, 0);
    check(tr->value == 100, "trackbar end");
    keyp(MW_KEY_LEFT, 0);
    check(tr->value == 99, "trackbar key left");

    pg = mw_add(&ctx, MW_PROGRESS, 3, 10, 150, 200, 24);
    mw_set_range(pg, 0, 100, 30);
    check(pg->value == 30, "progress init value");

    ed = mw_add(&ctx, MW_EDIT, 4, 10, 200, 120, 24);
    mw_set_text(ed, "25");
    ud = mw_add(&ctx, MW_UPDOWN, 5, 132, 200, 20, 24);
    mw_set_range(ud, 0, 100, 25);
    ud->buddy_id = 4;
    click(140, 205); /* верхняя половина */
    check(ud->value == 26 && strcmp(ed->text, "26") == 0,
          "updown increments buddy edit");
    click(140, 205 + 18);
    click(140, 205 + 18);
    check(ud->value == 24 && strcmp(ed->text, "24") == 0,
          "updown decrements buddy edit");
    keyp(MW_KEY_UP, 0);
    check(ud->value == 25, "updown key up");

    ip = mw_add(&ctx, MW_IPADDRESS, 6, 10, 250, 220, 24);
    mw_ip_set(ip, 10, 20, 30, 40);
    click(15, 260);
    textp('1');
    textp('9');
    textp('2');
    check(ip->ip[0] == 192, "ip type 192");
    keyp(MW_KEY_TAB, 0);
    check(ip->sel_part == 1, "ip tab next segment");
    textp('1');
    textp('6');
    textp('8');
    check(ip->ip[1] == 168, "ip type 168");
    keyp(MW_KEY_BACKSPACE, 0);
    check(ip->ip[1] == 16, "ip backspace");
    keyp(MW_KEY_UP, 0);
    check(ip->ip[1] == 17, "ip up octet");

    an = mw_add(&ctx, MW_ANIMATION, 7, 10, 300, 120, 80);
    check(an->playing == 1 && mw_ctx_is_animating(&ctx),
          "animation playing initially");
    (void)ev(MW_EV_TICK, 0, 0, 0, 0, 0, 0, 360);
    check(an->frame == 3, "animation tick frames");
    click(20, 320);
    check(an->playing == 0 && !mw_ctx_is_animating(&ctx),
          "animation click pauses");
}

static void test_dates_hotkey_panels(void)
{
    mw_widget_t *dp, *mc, *hk, *rb, *pager, *mdi;
    mw_item_t ri[3], pi[3], mi[3];
    int i;
    char buf[64];

    mw_ctx_init(&ctx, 0);
    check(mw_date_days_in_month(2024, 2) == 29, "leap february");
    check(mw_date_days_in_month(2025, 2) == 28, "non-leap february");
    check(mw_date_weekday(2026, 12, 27) == 6, "2026-12-27 sunday");
    {
        int y = 2024, m = 2, d = 28;
        mw_date_add_days(&y, &m, &d, 2);
        check(y == 2024 && m == 3 && d == 1, "add days across month");
        y = 2024; m = 1; d = 31;
        mw_date_add_months(&y, &m, &d, 1);
        check(y == 2024 && m == 2 && d == 29, "add months clamp");
    }

    dp = mw_add(&ctx, MW_DATEPICKER, 1, 10, 10, 240, 24);
    mw_date_set(dp, 2024, 2, 28);
    dp->sel_part = 0;
    click(10 + 240 - 8, 12); /* верх спиннера */
    check(dp->year == 2024 && dp->month == 2 && dp->day == 29,
          "datepicker spin day +1");
    click(10 + 240 - 8, 12);
    check(dp->month == 3 && dp->day == 1, "datepicker day rollover");
    keyp(MW_KEY_DOWN, 0);
    check(dp->month == 2 && dp->day == 29, "datepicker key down");
    click(10 + 4 + 3 * 12 + 2, 20); /* клик по месяцу */
    check(dp->sel_part == 1, "datepicker select month segment");
    click(10 + 240 - 8, 12);
    check(dp->month == 3, "datepicker month +1");
    keyp(MW_KEY_RIGHT, 0);
    check(dp->sel_part == 2, "datepicker key right to year");
    keyp(MW_KEY_UP, 0);
    check(dp->year == 2025, "datepicker year +1");

    mc = mw_add(&ctx, MW_MONTHCAL, 2, 10, 50, 224, 192);
    mw_date_set(mc, 2026, 1, 15);
    click(10 + 5, 50 + 5); /* стрелка назад */
    check(mc->year == 2025 && mc->month == 12, "monthcal prev month");
    click(10 + 224 - 5, 50 + 5);
    check(mc->year == 2026 && mc->month == 1, "monthcal next month");
    {
        int off = mw_date_weekday(2026, 1, 1);
        int col = 2, row = 1;
        int dom = row * 7 + col - off + 1;
        int col_w = 224 / 7;
        int row_h = (192 - 48) / 6;
        click(10 + col * col_w + col_w / 2,
              50 + 48 + row * row_h + row_h / 2);
        check(mc->day == dom, "monthcal click day");
    }
    keyp(MW_KEY_LEFT, 0);
    check(mc->day > 0, "monthcal key left");

    hk = mw_add(&ctx, MW_HOTKEY, 3, 10, 260, 220, 24);
    click(20, 270);
    check(ctx.focus == hk, "hotkey focus");
    /* модификатор сам по себе игнорируется */
    keyp(MW_KEY_CTRL, 0);
    check(hk->key == 0, "hotkey ignores modifier");
    keyp(37, 1u | 2u); /* Ctrl+Shift+K */
    check(hk->key == 37 && hk->mods == 3u, "hotkey captured");
    check((hk->changed & MW_CH_HOTKEY) != 0, "hotkey changed bit");
    mw_hotkey_format(hk->mods, hk->key, buf, sizeof(buf));
    check(strcmp(buf, "Ctrl+Shift+K") == 0, "hotkey format");
    keyp(MW_KEY_ESC, 0);
    check(hk->key == 0 && hk->mods == 0, "hotkey esc clears");

    mw_item_init(&ri[0], "A", "", 0); ri[0].width = 80;
    mw_item_init(&ri[1], "B", "", 0); ri[1].width = 80;
    mw_item_init(&ri[2], "C", "", 0); ri[2].width = 80;
    rb = mw_add(&ctx, MW_REBAR, 4, 10, 300, 300, 26);
    mw_set_items(rb, ri, 3, 3);
    click(10 + 8, 310);
    check(rb->selected == 0, "rebar click band 0");
    (void)ev(MW_EV_DOWN, 10 + 8, 310, 0, 0, 0, 0, 0);
    (void)ev(MW_EV_MOVE, 10 + 2 + 80 + 40 + 80 + 10, 310, 0, 0, 0, 0, 0);
    (void)ev(MW_EV_UP, 10 + 2 + 80 + 40 + 80 + 10, 310, 0, 0, 0, 0, 0);
    check(strcmp(rb->items[0].label, "B") == 0 ||
          rb->selected != 0, "rebar drag reorders/selects");
    (void)i;

    mw_item_init(&pi[0], "P1", "", 0);
    mw_item_init(&pi[1], "P2", "", 0);
    mw_item_init(&pi[2], "P3", "", 0);
    pager = mw_add(&ctx, MW_PAGER, 5, 10, 340, 220, 24);
    mw_set_items(pager, pi, 3, 3);
    click(10 + 220 - 5, 350);
    check(pager->value == 1 && (pager->changed & MW_CH_PAGER),
          "pager next");
    keyp(MW_KEY_RIGHT, 0);
    check(pager->value == 2, "pager end");
    keyp(MW_KEY_LEFT, 0);
    check(pager->value == 1, "pager key left");

    mw_item_init(&mi[0], "Win1", "content1", 0);
    mi[0].x = 5; mi[0].y = 5; mi[0].w = 120; mi[0].h = 60;
    mw_item_init(&mi[1], "Win2", "content2", 0);
    mi[1].x = 40; mi[1].y = 20; mi[1].w = 120; mi[1].h = 60;
    mw_item_init(&mi[2], "Win3", "content3", 0);
    mi[2].x = 80; mi[2].y = 10; mi[2].w = 100; mi[2].h = 60;
    mdi = mw_add(&ctx, MW_MDI_CLIENT, 6, 10, 400, 260, 140);
    mw_set_items(mdi, mi, 3, 3);
    mdi->selected = 0;
    click(10 + 160, 400 + 10 + 6); /* заголовок Win3 вне перекрытия Win1 */
    check(mdi->selected == 2, "mdi activates clicked child");
    click(10 + 80 + 100 - 8, 400 + 10 + 8); /* крестик Win3 */
    check((mi[2].flags & MW_ITEM_HIDDEN) != 0, "mdi close child");
    check(mdi->selected != 2, "mdi selects other after close");
    {
        int ox = mi[1].x, oy = mi[1].y;
        (void)ev(MW_EV_DOWN, 10 + mi[1].x + 10, 400 + mi[1].y + 8,
                 0, 0, 0, 0, 0);
        (void)ev(MW_EV_MOVE, 10 + mi[1].x + 40, 400 + mi[1].y + 28,
                 0, 0, 0, 0, 0);
        (void)ev(MW_EV_UP, 10 + mi[1].x + 40, 400 + mi[1].y + 28,
                 0, 0, 0, 0, 0);
        check(mi[1].x == ox + 30 || mi[1].y == oy + 20,
              "mdi drag moves child");
    }
}

static void test_images_window_layouts(void)
{
    mw_widget_t *img, *ib, *tb, *win, *child, *vl, *hl, *s1, *s2, *lbl, *b1, *b2;
    mw_ctx_init(&ctx, 0);
    img = mw_add(&ctx, MW_IMAGE, 1, 10, 10, 100, 72);
    img->style = MW_IMAGE_FIT;
    mw_set_image(img, "/system/resources/icons/MyComputer.png");
    check(strcmp(img->image_path, "/system/resources/icons/MyComputer.png") == 0,
          "image path stored");
    click(20, 20);
    check(ctx.focus == 0, "image widget is not interactive");

    ib = mw_add(&ctx, MW_ICONBUTTON, 2, 10, 100, 48, 40);
    tb = mw_add(&ctx, MW_ICONTEXTBUTTON, 3, 70, 100, 170, 40);
    mw_set_text(tb, "Открыть");
    mw_set_image(ib, "/system/resources/icons/folder.ico");
    mw_set_image(tb, "/system/resources/icons/notepad.ico");
    click(20, 110);
    check((ib->changed & MW_CH_CLICK) != 0 && ctx.focus == ib,
          "icon button click");
    click(80, 110);
    check((tb->changed & MW_CH_CLICK) != 0, "image+text button click");
    mw_clear_changed(tb);
    keyp(MW_KEY_SPACE, 0);
    check((tb->changed & MW_CH_CLICK) != 0,
          "image+text button space activates");

    win = mw_add(&ctx, MW_WINDOW, 10, 200, 10, 300, 200);
    mw_set_text(win, "Окно");
    check(win->style == MW_WIN_ALL, "window default buttons");
    child = mw_add(&ctx, MW_BUTTON, 11, 210, 50, 80, 28);
    mw_layout_add(win, 11);
    {
        int x0 = win->rect.x, y0 = win->rect.y;
        (void)ev(MW_EV_DOWN, x0 + 40, y0 + 10, 0, 0, 0, 0, 0);
        (void)ev(MW_EV_MOVE, x0 + 70, y0 + 30, 0, 0, 0, 0, 0);
        (void)ev(MW_EV_UP, x0 + 70, y0 + 30, 0, 0, 0, 0, 0);
        check(win->rect.x == x0 + 30 && win->rect.y == y0 + 20,
              "window drag by titlebar");
        check(child->rect.x == x0 + 40 && child->rect.y == y0 + 60,
              "window drag moves child");
    }
    mw_clear_changed(win);
    click(win->rect.x + win->rect.w - 9, win->rect.y + 15);
    check((win->changed & MW_CH_CLOSE) != 0 &&
          win->selected == MW_WINDOW_BTN_CLOSE, "window close button");
    /* Кнопка закрытия видна всегда; свернуть/развернуть — по стилю. */
    win->style = MW_WIN_CLOSE;
    mw_clear_changed(win);
    win->selected = 0;
    click(win->rect.x + win->rect.w - 9 - 18, win->rect.y + 15);
    check(win->selected == 0 && !(win->changed & MW_CH_WINDOW),
          "close-only window hides max/min buttons");
    win->style = MW_WIN_MIN;
    mw_clear_changed(win);
    win->selected = 0;
    click(win->rect.x + win->rect.w - 9 - 18, win->rect.y + 15);
    check(win->selected == MW_WINDOW_BTN_MIN &&
          (win->changed & MW_CH_WINDOW), "min+close window shows minimize");
    win->style = MW_WIN_MAX;
    mw_clear_changed(win);
    win->selected = 0;
    click(win->rect.x + win->rect.w - 9 - 18, win->rect.y + 15);
    check(win->selected == MW_WINDOW_BTN_MAX &&
          (win->changed & MW_CH_WINDOW), "max+close window shows maximize");
    win->style = MW_WIN_ALL;
    mw_clear_changed(win);
    {
        mg_rect_t cr;
        mw_window_client_rect(win, &cr);
        check(cr.x == win->rect.x + 3 && cr.y == win->rect.y + 27,
              "window client rect");
    }

    vl = mw_add(&ctx, MW_VLAYOUT, 20, 10, 300, 200, 200);
    vl->pad = 5;
    vl->gap = 4;
    lbl = mw_add(&ctx, MW_STATIC, 21, 0, 0, 10, 24);
    s1 = mw_add(&ctx, MW_SPACER, 22, 0, 0, 10, 12);
    s1->value = 1;
    b1 = mw_add(&ctx, MW_BUTTON, 23, 0, 0, 10, 30);
    mw_layout_add(vl, 21);
    mw_layout_add(vl, 22);
    mw_layout_add(vl, 23);
    mw_layout_apply(&ctx, 20);
    check(lbl->rect.x == 15 && lbl->rect.y == 305 &&
          lbl->rect.w == 190 && lbl->rect.h == 24, "vlayout first child");
    check(s1->rect.y == 333 && s1->rect.h == 128,
          "vlayout flex spacer stretches");
    check(b1->rect.y == 465 && b1->rect.h == 30 &&
          b1->rect.w == 190, "vlayout last child");

    hl = mw_add(&ctx, MW_HLAYOUT, 30, 10, 520, 400, 60);
    hl->pad = 4;
    hl->gap = 6;
    b1 = mw_add(&ctx, MW_BUTTON, 31, 0, 0, 80, 24);
    s2 = mw_add(&ctx, MW_SPACER, 32, 0, 0, 10, 24);
    s2->value = 1;
    b2 = mw_add(&ctx, MW_BUTTON, 33, 0, 0, 80, 24);
    mw_layout_add(hl, 31);
    mw_layout_add(hl, 32);
    mw_layout_add(hl, 33);
    mw_layout_apply(&ctx, 30);
    check(b1->rect.x == 14 && b1->rect.y == 524 &&
          b1->rect.w == 80 && b1->rect.h == 52, "hlayout first child");
    check(s2->rect.x == 100 && s2->rect.w == 220,
          "hlayout flex spacer stretches");
    check(b2->rect.x == 326 && b2->rect.w == 80 &&
          b2->rect.y == 524, "hlayout last child");
}

static void test_layout_preferred(void)
{
    mw_widget_t *vl, *lbl, *btn, *hl, *b1, *b2;
    int pw1 = 0, ph1 = 0, pw2 = 0, ph2 = 0;
    mw_ctx_init(&ctx, 0);
    vl = mw_add(&ctx, MW_VLAYOUT, 1, 10, 10, 300, 300);
    vl->pad = 4;
    vl->gap = 6;
    lbl = mw_add(&ctx, MW_STATIC, 2, 0, 0, 10, 10);
    mw_set_text(lbl, "Длинная подпись");
    btn = mw_add(&ctx, MW_BUTTON, 3, 0, 0, 10, 10);
    mw_set_text(btn, "Кнопка");
    mw_layout_add(vl, 2);
    mw_layout_add(vl, 3);
    mw_layout_apply(&ctx, 1);
    mw_widget_preferred_size(&ctx, lbl, &pw1, &ph1);
    check(pw1 >= 15 * 12 && ph1 >= 24, "label preferred size by text");
    check(lbl->rect.x == 14 && lbl->rect.y == 14 &&
          lbl->rect.h == ph1, "vlayout label rect");
    check(btn->rect.y == lbl->rect.y + lbl->rect.h + 6,
          "vlayout next widget pushed by label height");
    check(btn->rect.w == 292, "vlayout child occupies inner width");

    hl = mw_add(&ctx, MW_HLAYOUT, 4, 10, 350, 500, 60);
    hl->pad = 4;
    hl->gap = 6;
    b1 = mw_add(&ctx, MW_BUTTON, 5, 0, 0, 10, 10);
    mw_set_text(b1, "Первая кнопка");
    b2 = mw_add(&ctx, MW_BUTTON, 6, 0, 0, 10, 10);
    mw_set_text(b2, "Вторая");
    mw_layout_add(hl, 5);
    mw_layout_add(hl, 6);
    mw_layout_apply(&ctx, 4);
    mw_widget_preferred_size(&ctx, b1, &pw1, &ph1);
    mw_widget_preferred_size(&ctx, b2, &pw2, &ph2);
    check(pw1 >= 13 * 12 + 24 && b1->rect.w == pw1,
          "hlayout button width by text");
    check(b2->rect.x == b1->rect.x + b1->rect.w + 6,
          "hlayout next button pushed by button width");
    check(b1->rect.y == 354 && b1->rect.h == 52, "hlayout cross size");
    (void)ph1;
    (void)pw2;
    (void)ph2;
}

static void test_multiedit_and_menus(void)
{
    mw_widget_t *ed, *vs, *hs, *mbw, *mn;
    mw_item_t mb[3], mi[4];
    char buf[256], out[64];
    int lo = 0, hi = 0;

    mw_ctx_init(&ctx, 0);
    buf[0] = '\0';
    ed = mw_add(&ctx, MW_MULTIEDIT, 1, 10, 10, 400, 200);
    vs = mw_add(&ctx, MW_SCROLLBAR, 2, 410, 10, 16, 200);
    hs = mw_add(&ctx, MW_SCROLLBAR, 3, 10, 210, 400, 16);
    vs->vertical = MW_SCROLL_VERT;
    hs->vertical = MW_SCROLL_HORZ;
    mw_multiedit_bind(ed, buf, (int)sizeof(buf), 0);
    ed->vscroll_id = 2;
    ed->hscroll_id = 3;
    mw_set_focus(&ctx, 1);
    textp('H');
    textp('i');
    keyp(MW_KEY_ENTER, 0);
    textp('x');
    check(ed->text_len == 4 && strcmp(buf, "Hi\nx") == 0,
          "multiedit typing and enter");
    check(mw_multiedit_line_count(ed) == 2, "multiedit line count");
    mw_multiedit_sync_scroll(&ctx, ed);
    check(vs->page == 8 && hs->page == 32, "multiedit scrollbar pages");
    keyp(MW_KEY_UP, 0);
    check(ed->cursor == 1, "multiedit up keeps column");
    keyp(MW_KEY_END, 0);
    check(ed->cursor == 2, "multiedit line end before newline");
    keyp(MW_KEY_HOME, 0);
    check(ed->cursor == 0, "multiedit line home");
    keyp(MW_KEY_RIGHT, 2u); /* Shift+Right */
    check(ed->sel_active && mw_multiedit_selection(ed, &lo, &hi) &&
          lo == 0 && hi == 1, "multiedit shift selection");
    textp('Z');
    check(strcmp(buf, "Zi\nx") == 0 && ed->cursor == 1,
          "multiedit replaces selection");
    mw_multiedit_select_all(ed);
    check(mw_multiedit_copy(ed, out, (int)sizeof(out)) == 4 &&
          strcmp(out, "Zi\nx") == 0, "multiedit select all + copy");
    check(mw_multiedit_delete_selection(ed) && ed->text_len == 0 &&
          buf[0] == '\0', "multiedit delete selection");
    check(mw_multiedit_insert(ed, "abc", 3) && ed->text_len == 3 &&
          strcmp(buf, "abc") == 0, "multiedit insert");

    mw_ctx_init(&ctx, 0);
    mw_item_init(&mb[0], "File", "", 0);
    mw_item_init(&mb[1], "Edit", "", 0);
    mw_item_init(&mb[2], "Help", "", 0);
    mbw = mw_add(&ctx, MW_MENUBAR, 10, 0, 0, 400, 28);
    mw_set_items(mbw, mb, 3, 3);
    mw_item_init(&mi[0], "New", "Ctrl+N", 1);
    mi[0].flags = 0;
    mw_item_init(&mi[1], "", "", 0);
    mi[1].flags = MW_ITEM_SEPARATOR;
    mw_item_init(&mi[2], "Exit", "", 2);
    mi[2].flags = 0;
    mw_item_init(&mi[3], "Disabled", "", 3);
    mi[3].flags = MW_ITEM_DISABLED;
    mn = mw_add(&ctx, MW_MENU, 20, 10, 28, 160, 80);
    mw_set_items(mn, mi, 4, 4);
    mw_set_focus(&ctx, 20);
    mw_clear_changed(mbw);
    click(20, 14);
    check(mbw->selected == 0 && (mbw->changed & MW_CH_CLICK) != 0,
          "menubar click selects and emits click");
    mn->selected = 0;
    mw_clear_changed(mn);
    click(30, 40);
    check(mn->selected == 0 && (mn->changed & MW_CH_CLICK) != 0,
          "menu item click");
    mn->selected = 0;
    keyp(MW_KEY_DOWN, 0);
    check(mn->selected == 2, "menu keyboard skips separator");
    keyp(MW_KEY_DOWN, 0);
    check(mn->selected == 0, "menu keyboard skips disabled item and wraps");
    mw_clear_changed(mn);
    keyp(MW_KEY_ENTER, 0);
    check((mn->changed & MW_CH_CLICK) != 0, "menu enter activates item");
}

int main(void)
{
    test_basic_controls();
    test_edit();
    test_lists();
    test_value_controls();
    test_dates_hotkey_panels();
    test_images_window_layouts();
    test_layout_preferred();
    test_multiedit_and_menus();
    if (fails) {
        printf("METERORIT WIDGETS TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("METERORIT WIDGETS TEST: PASS\n");
    return 0;
}
