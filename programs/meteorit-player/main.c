/* programs/meteorit-player/main.c — полноценный аудиоплеер DeltaOS.
 *
 * Возможности:
 *   - воспроизведение MP3 (minimp3), WAV, AIFF/AIFC, AU через DeltaAudio
 *     Server (meteorit-audio, APP_SOURCE -> микшер -> устройство);
 *   - плейлист: добавление файлов, удаление, очистка, выбор и запуск;
 *   - встроенный обзор файлов и папок (delta_read_dir), переход по пути,
 *     переход вверх, загрузка плейлистов .m3u/.m3u8/.pls;
 *   - пауза/продолжение, стоп, следующий/предыдущий трек, перемотка,
 *     громкость, повтор и случайный порядок;
 *   - автопереход к следующему треку по окончании;
 *   - горячие клавиши: Space, Left/Right, Up/Down, Home/End.
 *
 * Интерфейс построен на системной библиотеке виджетов meterorit-widgets. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "system/audio/delta_audio_client.h"
#include "meteorit_audio.h"
#include "meteorit_audio_decoder.h"
#include "meteorit_lang.h"

#include <string.h>

#define PL_TITLE    "Meteorit Player"
#define PL_ICON     "player.ico"
#define PL_MIN_W    760
#define PL_MIN_H    540
#define PL_MAX_W    900
#define PL_MAX_H    640

#define PL_MAX_TRACKS   64
#define PL_PATH_MAX     200
#define PL_BROWSE_MAX   96
#define PL_NAME_MAX     72
#define PL_PERIOD_MAX   1024

enum {
    ID_TITLE = 1,
    ID_NOW,
    ID_META,
    ID_SEEK,
    ID_TIME,
    ID_PREV,
    ID_PLAY,
    ID_STOP,
    ID_NEXT,
    ID_VOLLBL,
    ID_VOL,
    ID_VOLVAL,
    ID_PLLBL,
    ID_PLIST,
    ID_PLAY_SEL,
    ID_PL_REMOVE,
    ID_PL_CLEAR,
    ID_REPEAT,
    ID_SHUFFLE,
    ID_FLDLBL,
    ID_DIREDIT,
    ID_DIRGO,
    ID_FILELIST,
    ID_DIRUP,
    ID_FILE_ADD,
    ID_FILE_PLAY,
    ID_STATUS,
    ID_MENU_FILE,
    ID_MENU_VIEW,
    ID_MENU_PLAY,
    ID_MENU_NAV,
    ID_MENU_FAV,
    ID_MENU_HELP,
    ID_MENU_OPEN_FILE,
    ID_MENU_BROWSE_FILES,
    ID_DISPLAY,
    ID_VIDEO,
    ID_BACK,
    ID_DRIVES,
    ID_MAX
};

#define PL_MAX_VOLUMES 16
#define PL_PANEL_DISPLAY 0
#define PL_PANEL_PLAYLIST 1
#define PL_PANEL_FILES 2
#define PL_STATIC_DISPLAY 6 /* MW_STATIC_DISPLAY */

static MeteoritWindow *g_win;
static MeteoritDisplay *g_dpy;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_canvas_t g_cv;
static mg_theme_t g_theme;
static mw_context_t g_ctx;
static mw_widget_t *g_w[ID_MAX];

static int g_win_w;
static int g_win_h;
static int g_running = 1;
static unsigned g_frame;
static int g_redraw = 1;

/* --- Плейлист ----------------------------------------------------------- */
static char g_pl_paths[PL_MAX_TRACKS][PL_PATH_MAX];
static mw_item_t g_pl_items[PL_MAX_TRACKS];
static int g_pl_count;
static int g_cur_idx = -1;
static int g_sel_pl = -1;

/* --- Обзор файлов ------------------------------------------------------- */
static struct sys_dirent g_ents[PL_BROWSE_MAX];
static char g_dir_names[PL_BROWSE_MAX][PL_NAME_MAX];
static uint8_t g_dir_kind[PL_BROWSE_MAX];
static uint32_t g_dir_sizes[PL_BROWSE_MAX];
static mw_item_t g_dir_items[PL_BROWSE_MAX];
static int g_dir_count;
static int g_sel_file = -1;
static char g_dir_path[PL_PATH_MAX];
static char g_m3u_buf[65536];

/* --- Воспроизведение ---------------------------------------------------- */
static meteorit_audio_sound_t g_sound;
static delta_audio_stream_t *g_stream;
static int g_loaded;
static int16_t g_pcm[PL_PERIOD_MAX * 2u];
static volatile uint32_t g_pos_frames;
static volatile uint32_t g_total_frames;
static volatile int32_t g_seek_req = -1;
static volatile int g_paused;
static volatile int g_finished;
static volatile int g_volume_pct = 80;
static volatile int g_cb_busy;
static volatile int g_sound_valid;
static int g_panel = PL_PANEL_DISPLAY;
static int g_files_menu_open;
static char g_vol_names[PL_MAX_VOLUMES][32];
static char g_vol_locs[PL_MAX_VOLUMES][64];
static int g_vol_count;
static int g_repeat;
static int g_shuffle;
static uint32_t g_rng = 0x12345u;
static uint32_t g_last_poll_ms;
static uint32_t g_seek_hold_ms;
static int g_video_handle;
static mad_media_info_t g_video_info;
static int g_video_active;
static int g_video_eos;
static uint32_t g_video_next_ms;
static volatile int g_silent_audio;

/* --- Строковые помощники ------------------------------------------------ */
static int pl_len(const char *s)
{
    int n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static void pl_copy(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void pl_app(char *dst, int cap, int *pos, const char *src)
{
    if (!dst || !pos || !src)
        return;
    while (*src && *pos + 1 < cap)
        dst[(*pos)++] = *src++;
    if (*pos < cap)
        dst[*pos] = '\0';
}

static void pl_app_uint(char *dst, int cap, int *pos, unsigned v)
{
    char tmp[16];
    unsigned n = 0u;
    if (!dst || !pos)
        return;
    if (v == 0u) {
        tmp[n++] = '0';
    } else {
        while (v && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0u) {
        if (*pos + 1 >= cap)
            break;
        dst[(*pos)++] = tmp[--n];
    }
    if (*pos < cap)
        dst[*pos] = '\0';
}

static int pl_same(const char *a, const char *b)
{
    int i = 0;
    if (!a)
        a = "";
    if (!b)
        b = "";
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        i++;
    }
    return a[i] == b[i];
}

static int pl_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void pl_trim(char *s)
{
    int a = 0, b, i;
    if (!s)
        return;
    b = pl_len(s);
    while (a < b && pl_space(s[a]))
        a++;
    while (b > a && pl_space(s[b - 1]))
        b--;
    for (i = 0; i < b - a; i++)
        s[i] = s[a + i];
    s[b - a] = '\0';
}

static char pl_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

static int pl_starts(const char *s, const char *pref)
{
    int i = 0;
    if (!s || !pref)
        return 0;
    while (pref[i]) {
        if (s[i] != pref[i])
            return 0;
        i++;
    }
    return 1;
}

static int pl_ends_ci(const char *s, const char *suf)
{
    int a = pl_len(s), b = pl_len(suf), i;
    if (b > a)
        return 0;
    for (i = 0; i < b; i++)
        if (pl_lower(s[a - b + i]) != pl_lower(suf[i]))
            return 0;
    return 1;
}

static void pl_basename(const char *path, char *out, int cap)
{
    int i, last = -1;
    if (!out || cap <= 0)
        return;
    if (!path) {
        out[0] = '\0';
        return;
    }
    for (i = 0; path[i]; i++)
        if (path[i] == '/')
            last = i;
    pl_copy(out, cap, path + last + 1);
    if (!out[0])
        pl_copy(out, cap, path);
}

static int pl_is_abs(const char *p)
{
    int i;
    if (!p)
        return 0;
    if (p[0] == '/')
        return 1;
    for (i = 0; p[i]; i++)
        if (p[i] == ':' && p[i + 1] == '/')
            return 1;
    return 0;
}

static int pl_is_vol_root(const char *p)
{
    int n, i;
    if (!p)
        return 0;
    n = pl_len(p);
    if (n <= 0)
        return 0;
    for (i = 0; i + 1 < n; i++)
        if (p[i] == ':' && p[i + 1] == '/')
            return 1;
    return 0;
}

static void pl_dirname(const char *path, char *out, int cap)
{
    int n, i, root = -1;
    if (!out || cap <= 0)
        return;
    if (!path || !path[0]) {
        pl_copy(out, cap, "/");
        return;
    }
    n = pl_len(path);
    for (i = 0; i + 1 < n; i++)
        if (path[i] == ':' && path[i + 1] == '/') {
            root = i;
            break;
        }
    if (root >= 0) {
        int root_len = root + 2;
        int slash = -1;
        for (i = root_len; i < n; i++)
            if (path[i] == '/') {
                slash = i;
                break;
            }
        if (slash < 0) {
            if (root_len >= cap)
                root_len = cap - 1;
            for (i = 0; i < root_len; i++)
                out[i] = path[i];
            out[root_len] = '\0';
            return;
        }
        if (slash >= cap)
            slash = cap - 1;
        for (i = 0; i < slash; i++)
            out[i] = path[i];
        out[slash] = '\0';
        return;
    }
    while (n > 1 && path[n - 1] == '/')
        n--;
    if (n == 1 && path[0] == '/') {
        pl_copy(out, cap, "/");
        return;
    }
    i = n - 1;
    while (i >= 0 && path[i] != '/')
        i--;
    if (i < 0) {
        pl_copy(out, cap, ".");
        return;
    }
    if (i == 0) {
        pl_copy(out, cap, "/");
        return;
    }
    if (i >= cap)
        i = cap - 1;
    for (n = 0; n < i; n++)
        out[n] = path[n];
    out[n] = '\0';
}

static void pl_join(const char *dir, const char *name, char *out, int cap)
{
    int pos = 0;
    if (!out || cap <= 0)
        return;
    if (!name || !name[0]) {
        pl_copy(out, cap, dir ? dir : "/");
        return;
    }
    if (pl_is_abs(name)) {
        pl_copy(out, cap, name);
        return;
    }
    if (!dir || !dir[0])
        dir = "/";
    pl_copy(out, cap, dir);
    pos = pl_len(out);
    if (pos > 0 && out[pos - 1] != '/' && pos + 1 < cap) {
        out[pos++] = '/';
        out[pos] = '\0';
    }
    pl_app(out, cap, &pos, name);
}

static void pl_format_time(uint32_t ms, char *out, int cap)
{
    unsigned sec = (unsigned)(ms / 1000u);
    unsigned min = sec / 60u;
    unsigned s = sec % 60u;
    int pos = 0;
    if (!out || cap <= 0)
        return;
    out[0] = '\0';
    pl_app_uint(out, cap, &pos, min);
    pl_app(out, cap, &pos, ":");
    if (s < 10u)
        pl_app(out, cap, &pos, "0");
    pl_app_uint(out, cap, &pos, s);
}

static void pl_format_size(uint32_t size, char *out, int cap)
{
    int pos = 0;
    if (!out || cap <= 0)
        return;
    out[0] = '\0';
    if (size >= 1024u * 1024u) {
        pl_app_uint(out, cap, &pos, size / (1024u * 1024u));
        pl_app(out, cap, &pos, " ");
        pl_app(out, cap, &pos, ml_get("pl_mb", "MB"));
    } else if (size >= 1024u) {
        pl_app_uint(out, cap, &pos, size / 1024u);
        pl_app(out, cap, &pos, " ");
        pl_app(out, cap, &pos, ml_get("pl_kb", "KB"));
    } else {
        pl_app_uint(out, cap, &pos, size);
        pl_app(out, cap, &pos, " ");
        pl_app(out, cap, &pos, ml_get("pl_b", "B"));
    }
}

/* --- Интерфейс ---------------------------------------------------------- */
static mw_widget_t *pl_add(mw_type_t type, int id, int x, int y, int w, int h)
{
    mw_widget_t *p = mw_add(&g_ctx, type, id, x, y, w, h);
    if (id > 0 && id < ID_MAX)
        g_w[id] = p;
    return p;
}

static void pl_set_text_widget(int id, const char *text)
{
    mw_widget_t *w = (id > 0 && id < ID_MAX) ? g_w[id] : 0;
    if (!w)
        return;
    if (pl_same(w->text, text))
        return;
    mw_set_text(w, text ? text : "");
    g_redraw = 1;
}

static void pl_status(const char *text)
{
    pl_set_text_widget(ID_STATUS, text ? text : "");
}

static void pl_status_track(const char *prefix, int idx)
{
    char msg[128], base[56];
    int pos = 0;
    if (idx < 0 || idx >= g_pl_count)
        return;
    msg[0] = '\0';
    pl_basename(g_pl_paths[idx], base, (int)sizeof(base));
    pl_app(msg, (int)sizeof(msg), &pos, prefix);
    pl_app(msg, (int)sizeof(msg), &pos, base);
    pl_status(msg);
}

static void pl_close_files_menu(void)
{
    if (g_w[ID_MENU_OPEN_FILE])
        mw_set_visible(g_w[ID_MENU_OPEN_FILE], 0);
    if (g_w[ID_MENU_BROWSE_FILES])
        mw_set_visible(g_w[ID_MENU_BROWSE_FILES], 0);
    g_files_menu_open = 0;
    g_redraw = 1;
}

static void pl_toggle_files_menu(void)
{
    int show = !g_files_menu_open;
    pl_close_files_menu();
    if (show) {
        if (g_w[ID_MENU_OPEN_FILE])
            mw_set_visible(g_w[ID_MENU_OPEN_FILE], 1);
        if (g_w[ID_MENU_BROWSE_FILES])
            mw_set_visible(g_w[ID_MENU_BROWSE_FILES], 1);
        g_files_menu_open = 1;
        g_redraw = 1;
    }
}

static void pl_reap_children(void)
{
    int status = 0;
    int guard = 0;
    while (guard++ < 16) {
        int pid = delta_try_wait(0, &status);
        if (pid <= 0)
            break;
    }
}

static void pl_open_file_picker(void)
{
    char saved[192];
    char args[32];
    unsigned n;
    int pid;
    saved[0] = '\0';
    n = delta_prog_args(saved, (unsigned)sizeof(saved) - 1u);
    if (n >= sizeof(saved))
        n = (unsigned)sizeof(saved) - 1u;
    saved[n] = '\0';
    pl_copy(args, (int)sizeof(args), "--pick=audio");
    (void)delta_set_prog_args(args);
    pid = delta_spawn("/system/bin/apps/filemanager.elf", 0u);
    (void)delta_set_prog_args(saved);
    if (pid <= 0)
        pl_status(ml_get("pl_picker_failed", "Cannot open file manager"));
    else
        pl_status(ml_get("pl_picker_opened",
                         "Select an audio file in File Manager"));
}

static void pl_playlist_sync(void)
{
    int i;
    for (i = 0; i < g_pl_count; i++) {
        char base[56], detail[40];
        const char *dot = 0;
        int pos, k;
        pl_basename(g_pl_paths[i], base, (int)sizeof(base));
        if (pl_len(base) > 54)
            base[54] = '\0';
        for (k = 0; g_pl_paths[i][k]; k++)
            if (g_pl_paths[i][k] == '.')
                dot = g_pl_paths[i] + k + 1;
        pos = 0;
        detail[0] = '\0';
        if (dot && dot[0]) {
            while (*dot && pos + 1 < (int)sizeof(detail)) {
                char c = *dot++;
                if (c >= 'a' && c <= 'z')
                    c = (char)(c - 'a' + 'A');
                detail[pos++] = c;
            }
            detail[pos] = '\0';
        }
        mw_item_init(&g_pl_items[i], base, detail, 0);
    }
    if (g_w[ID_PLIST]) {
        int sel = g_sel_pl >= 0 ? g_sel_pl : g_cur_idx;
        mw_set_items(g_w[ID_PLIST], g_pl_items, g_pl_count, PL_MAX_TRACKS);
        if (sel >= g_pl_count)
            sel = g_pl_count - 1;
        if (sel < 0)
            sel = -1;
        g_w[ID_PLIST]->selected = sel;
        mw_clear_changed(g_w[ID_PLIST]);
    }
    g_redraw = 1;
}

static void pl_dir_items_sync(void)
{
    int i;
    for (i = 0; i < g_dir_count; i++) {
        char label[56], detail[40];
        int pos = 0;
        pl_copy(label, (int)sizeof(label), g_dir_names[i]);
        if (g_dir_kind[i] == 1u && pl_len(label) < 53)
            pl_app(label, (int)sizeof(label), &pos, "/");
        if (g_dir_kind[i] == 2u)
            pl_copy(detail, (int)sizeof(detail), ml_get("pl_drive", "drive"));
        else if (g_dir_kind[i])
            pl_copy(detail, (int)sizeof(detail), ml_get("pl_folder", "folder"));
        else
            pl_format_size(g_dir_sizes[i], detail, (int)sizeof(detail));
        mw_item_init(&g_dir_items[i], label, detail, 0);
    }
    if (g_w[ID_FILELIST]) {
        mw_set_items(g_w[ID_FILELIST], g_dir_items, g_dir_count, PL_BROWSE_MAX);
        g_w[ID_FILELIST]->selected = g_sel_file;
        mw_clear_changed(g_w[ID_FILELIST]);
    }
    g_redraw = 1;
}

static int pl_name_cmp(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && b[i]) {
        char ca = pl_lower(a[i]), cb = pl_lower(b[i]);
        if (ca != cb)
            return (unsigned char)ca < (unsigned char)cb ? -1 : 1;
        i++;
    }
    if (a[i] == b[i])
        return 0;
    return a[i] ? 1 : -1;
}

static int pl_is_media_name(const char *name)
{
    return pl_ends_ci(name, ".mp3") || pl_ends_ci(name, ".wav") ||
           pl_ends_ci(name, ".aiff") || pl_ends_ci(name, ".aif") ||
           pl_ends_ci(name, ".au") || pl_ends_ci(name, ".flac") ||
           pl_ends_ci(name, ".ogg") || pl_ends_ci(name, ".oga") ||
           pl_ends_ci(name, ".mpg") || pl_ends_ci(name, ".mpeg") ||
           pl_ends_ci(name, ".mpe") ||
           pl_ends_ci(name, ".m3u") || pl_ends_ci(name, ".m3u8") ||
           pl_ends_ci(name, ".pls");
}

static void pl_scan_volumes(void)
{
    static struct sys_dirent probe[1];
    int i;
    g_vol_count = 0;
    for (i = 0; i < 16 && g_vol_count < PL_MAX_VOLUMES; i++) {
        struct sys_disk_info di;
        char nm[24];
        if (!delta_disk_stats((unsigned)i, &di) || !di.present)
            continue;
        block_name(di.drive, nm, (unsigned)sizeof(nm));
        if (di.kind == BLOCK_KIND_FLOPPY || di.kind == BLOCK_KIND_ATAPI ||
            di.part_count == 0u) {
            char loc[64];
            int pos = 0;
            pl_copy(loc, (int)sizeof(loc), nm);
            pos = pl_len(loc);
            pl_app(loc, (int)sizeof(loc), &pos, ":/");
            if (delta_read_dir(loc, probe, 1) >= 0) {
                pl_copy(g_vol_names[g_vol_count], 32, nm);
                pl_copy(g_vol_locs[g_vol_count], 64, loc);
                g_vol_count++;
            }
        } else {
            unsigned p;
            int added = 0;
            for (p = 1u; p <= 16u && g_vol_count < PL_MAX_VOLUMES; p++) {
                char pn[24], loc[64];
                int pos;
                block_part_name(di.drive, p, pn, (unsigned)sizeof(pn));
                pl_copy(loc, (int)sizeof(loc), pn);
                pos = pl_len(loc);
                pl_app(loc, (int)sizeof(loc), &pos, ":/");
                if (delta_read_dir(loc, probe, 1) >= 0) {
                    pl_copy(g_vol_names[g_vol_count], 32, pn);
                    pl_copy(g_vol_locs[g_vol_count], 64, loc);
                    g_vol_count++;
                    added = 1;
                }
            }
            if (!added) {
                char loc[64];
                int pos;
                pl_copy(loc, (int)sizeof(loc), nm);
                pos = pl_len(loc);
                pl_app(loc, (int)sizeof(loc), &pos, ":/");
                if (delta_read_dir(loc, probe, 1) >= 0) {
                    pl_copy(g_vol_names[g_vol_count], 32, nm);
                    pl_copy(g_vol_locs[g_vol_count], 64, loc);
                    g_vol_count++;
                }
            }
        }
    }
}

static void pl_load_volumes(void)
{
    int i;
    pl_scan_volumes();
    for (i = 0; i < g_vol_count; i++) {
        pl_copy(g_dir_names[i], PL_NAME_MAX, g_vol_locs[i]);
        g_dir_kind[i] = 2u;
        g_dir_sizes[i] = 0;
    }
    g_dir_count = g_vol_count;
    g_sel_file = -1;
    g_dir_path[0] = '\0';
    if (g_w[ID_DIREDIT]) {
        mw_set_text(g_w[ID_DIREDIT], "");
        mw_clear_changed(g_w[ID_DIREDIT]);
    }
    pl_dir_items_sync();
    pl_status(ml_get("pl_drives", "Drives"));
}

static void pl_load_dir(const char *path)
{
    char cand[PL_PATH_MAX], alt[PL_PATH_MAX];
    unsigned size = 0;
    int is_dir = 0, n, i, j, count = 0;
    char msg[160];
    int pos = 0;

    pl_copy(cand, (int)sizeof(cand), path ? path : "");
    pl_trim(cand);
    if (!cand[0] || pl_same(cand, "::") || pl_same(cand, "volumes:")) {
        pl_load_volumes();
        return;
    }
    if (!fs_stat(cand, &size, &is_dir)) {
        if (!pl_is_abs(cand)) {
            pl_join(g_dir_path[0] ? g_dir_path : "/", cand, alt,
                    (int)sizeof(alt));
            if (fs_stat(alt, &size, &is_dir))
                pl_copy(cand, (int)sizeof(cand), alt);
            else {
                pl_status(ml_get("pl_folder_not_found", "Folder not found"));
                return;
            }
        } else if (pl_is_vol_root(cand)) {
            is_dir = 1;
        } else {
            pl_status(ml_get("pl_folder_not_found", "Folder not found"));
            return;
        }
    }
    if (!is_dir) {
        pl_dirname(cand, alt, (int)sizeof(alt));
        pl_copy(cand, (int)sizeof(cand), alt);
    }
    n = delta_read_dir(cand, g_ents, PL_BROWSE_MAX);
    if (n < 0) {
        pl_status(ml_get("pl_open_failed", "Cannot open folder"));
        return;
    }
    if (n > PL_BROWSE_MAX)
        n = PL_BROWSE_MAX;
    for (i = 0; i < n && count < PL_BROWSE_MAX; i++) {
        const char *nm = g_ents[i].name;
        if (!nm[0] || nm[0] == '.')
            continue;
        if (!g_ents[i].is_dir && !pl_is_media_name(nm))
            continue;
        pl_copy(g_dir_names[count], PL_NAME_MAX, nm);
        g_dir_kind[count] = g_ents[i].is_dir ? 1u : 0u;
        g_dir_sizes[count] = g_ents[i].size;
        count++;
    }
    for (i = 1; i < count; i++) {
        char key[PL_NAME_MAX];
        uint8_t key_dir = g_dir_kind[i];
        uint32_t key_size = g_dir_sizes[i];
        int cmp;
        pl_copy(key, (int)sizeof(key), g_dir_names[i]);
        j = i - 1;
        while (j >= 0) {
            if (g_dir_kind[j] > key_dir)
                cmp = -1;
            else if (g_dir_kind[j] < key_dir)
                cmp = 1;
            else
                cmp = pl_name_cmp(g_dir_names[j], key);
            if (cmp <= 0)
                break;
            pl_copy(g_dir_names[j + 1], PL_NAME_MAX, g_dir_names[j]);
            g_dir_kind[j + 1] = g_dir_kind[j];
            g_dir_sizes[j + 1] = g_dir_sizes[j];
            j--;
        }
        pl_copy(g_dir_names[j + 1], PL_NAME_MAX, key);
        g_dir_kind[j + 1] = key_dir;
        g_dir_sizes[j + 1] = key_size;
    }
    g_dir_count = count;
    g_sel_file = -1;
    pl_copy(g_dir_path, (int)sizeof(g_dir_path), cand);
    if (g_w[ID_DIREDIT]) {
        mw_set_text(g_w[ID_DIREDIT], g_dir_path);
        mw_clear_changed(g_w[ID_DIREDIT]);
    }
    pl_dir_items_sync();
    msg[0] = '\0';
    pl_app(msg, (int)sizeof(msg), &pos, ml_get("pl_folder_prefix", "Folder: "));
    pl_app(msg, (int)sizeof(msg), &pos, g_dir_path);
    pl_status(msg);
}

static void pl_dir_up(void)
{
    char up[PL_PATH_MAX];
    if (!g_dir_path[0] || pl_same(g_dir_path, "/") ||
        pl_is_vol_root(g_dir_path)) {
        pl_load_dir("");
        return;
    }
    pl_dirname(g_dir_path, up, (int)sizeof(up));
    if (!up[0])
        pl_copy(up, (int)sizeof(up), "/");
    pl_load_dir(up);
}

static int pl_find_track(const char *path)
{
    int i;
    for (i = 0; i < g_pl_count; i++)
        if (pl_same(g_pl_paths[i], path))
            return i;
    return -1;
}

static int pl_add_track(const char *path)
{
    int idx;
    if (!path || !path[0])
        return -1;
    idx = pl_find_track(path);
    if (idx >= 0) {
        g_sel_pl = idx;
        return idx;
    }
    if (g_pl_count >= PL_MAX_TRACKS) {
        pl_status(ml_get("pl_playlist_full", "Playlist is full"));
        return -1;
    }
    if (pl_len(path) >= PL_PATH_MAX) {
        pl_status(ml_get("pl_too_long", "Path is too long"));
        return -1;
    }
    pl_copy(g_pl_paths[g_pl_count], PL_PATH_MAX, path);
    idx = g_pl_count++;
    g_sel_pl = idx;
    return idx;
}

static int pl_is_playlist_path(const char *path)
{
    return pl_ends_ci(path, ".m3u") || pl_ends_ci(path, ".m3u8") ||
           pl_ends_ci(path, ".pls");
}

static int pl_import_playlist(const char *path)
{
    unsigned len = 0u;
    char base[PL_PATH_MAX];
    char line[PL_PATH_MAX];
    char *p;
    int added = 0, first = -1;

    if (!fs_file_read(path, g_m3u_buf, (unsigned)sizeof(g_m3u_buf) - 1u,
                      &len))
        return -1;
    if (len >= sizeof(g_m3u_buf))
        len = (unsigned)sizeof(g_m3u_buf) - 1u;
    g_m3u_buf[len] = '\0';
    pl_dirname(path, base, (int)sizeof(base));
    p = g_m3u_buf;
    while (*p) {
        char *nl = p;
        int ln, i;
        char *val;
        while (*nl && *nl != '\n' && *nl != '\r')
            nl++;
        ln = (int)(nl - p);
        if (ln > PL_PATH_MAX - 1)
            ln = PL_PATH_MAX - 1;
        for (i = 0; i < ln; i++)
            line[i] = p[i];
        line[ln] = '\0';
        pl_trim(line);
        if (line[0] && line[0] != '#' && line[0] != '[') {
            val = line;
            if (pl_ends_ci(path, ".pls")) {
                char *eq = line;
                while (*eq && *eq != '=')
                    eq++;
                if (*eq == '=')
                    val = eq + 1;
            }
            pl_trim(val);
            if ((val[0] == '"' || val[0] == '\'') && pl_len(val) >= 2) {
                int vl = pl_len(val);
                if (val[vl - 1] == val[0]) {
                    val[vl - 1] = '\0';
                    val++;
                }
            }
            if (val[0]) {
                char full[PL_PATH_MAX];
                unsigned sz = 0;
                int isd = 0;
                pl_join(base, val, full, (int)sizeof(full));
                if (fs_stat(full, &sz, &isd) && !isd) {
                    int idx = pl_add_track(full);
                    if (idx >= 0) {
                        added++;
                        if (first < 0)
                            first = idx;
                    }
                }
            }
        }
        p = nl;
        while (*p == '\r' || *p == '\n')
            p++;
    }
    if (added > 0) {
        pl_playlist_sync();
        pl_status(ml_get("pl_playlist_loaded", "Playlist loaded"));
    } else {
        pl_status(ml_get("pl_playlist_unavail",
                         "Playlist is empty or unavailable"));
    }
    return first;
}

/* --- Аудио-callback и управление воспроизведением ---------------------- */
static void pl_audio_cb(float *buf, uint32_t frames, void *user);
static void pl_video_teardown(void);
static void pl_video_update(int force);

static void pl_refresh_labels(void);
static void pl_update_time_and_seek(void);
static void pl_play_index(int idx);
static void pl_toggle_play(void);
static void pl_stop(void);
static void pl_next(void);
static void pl_prev(void);
static void pl_seek_ms(uint32_t ms);
static void pl_seek_relative(int32_t delta_ms);
static void pl_set_volume(int v);
static void pl_handle_track_end(void);
static void pl_poll_progress(void);
static void pl_show_panel(int panel);

static void pl_audio_quiesce(void)
{
    __atomic_store_n(&g_loaded, 0, __ATOMIC_RELEASE);
    while (__atomic_load_n(&g_cb_busy, __ATOMIC_ACQUIRE))
        delta_sleep(1);
}

static void pl_audio_teardown(void)
{
    pl_audio_quiesce();
    pl_video_teardown();
    if (g_stream) {
        delta_audio_stream_t *s = g_stream;
        g_stream = 0;
        delta_audio_stream_destroy(s);
    }
    if (g_sound_valid) {
        meteorit_audio_free(&g_sound);
        g_sound_valid = 0;
    }
    __atomic_store_n(&g_seek_req, -1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_total_frames, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_paused, 0, __ATOMIC_RELAXED);
}

static void pl_video_teardown(void)
{
    if (g_video_handle > 0)
        mad_close(g_video_handle);
    g_video_handle = 0;
    g_video_active = 0;
    g_video_eos = 0;
    g_video_next_ms = 0u;
    __atomic_store_n(&g_silent_audio, 0, __ATOMIC_RELAXED);
    if (g_w[ID_VIDEO]) {
        mw_set_image_pixels(g_w[ID_VIDEO], 0, 0, 0);
        mw_set_visible(g_w[ID_VIDEO], 0);
    }
}

static void pl_video_update(int force)
{
    uint32_t pos_ms, interval_ms, decoded = 0u;
    mad_frame_t best;
    int have_best = 0;

    if (!g_video_active || g_video_handle <= 0)
        return;
    if (!force && (__atomic_load_n(&g_paused, __ATOMIC_RELAXED) ||
                   __atomic_load_n(&g_finished, __ATOMIC_RELAXED)))
        return;
    pos_ms = (uint32_t)(((uint64_t)__atomic_load_n(&g_pos_frames,
                                                   __ATOMIC_RELAXED) * 1000u) /
                        48000u);
    interval_ms = 40u;
    if (g_video_info.fps_milli > 0u)
        interval_ms = (1000u + g_video_info.fps_milli / 2u) /
                      g_video_info.fps_milli;
    if (interval_ms == 0u)
        interval_ms = 40u;
    memset(&best, 0, sizeof(best));
    while (decoded < 8u) {
        mad_frame_t f;
        int eos = 0;
        if (!mad_next_frame(g_video_handle, &f, &eos)) {
            if (eos)
                g_video_eos = 1;
            break;
        }
        decoded++;
        if (have_best && best.pixels)
            delta_free(best.pixels);
        best = f;
        have_best = 1;
        g_video_next_ms = f.time_ms + interval_ms;
        if (force)
            break;
        if (f.time_ms + interval_ms >= pos_ms)
            break;
    }
    if (have_best) {
        if (g_w[ID_VIDEO]) {
            if (g_panel == PL_PANEL_DISPLAY)
                mw_set_visible(g_w[ID_VIDEO], 1);
            mw_set_image_pixels(g_w[ID_VIDEO], best.width, best.height,
                                best.pixels);
        } else if (best.pixels) {
            delta_free(best.pixels);
        }
        g_redraw = 1;
    }
}

static void pl_audio_cb(float *buf, uint32_t frames, void *user)
{
    uint32_t i, total_samples = frames * 2u;
    int32_t sk;
    uint32_t start, total, want, got;
    float vol;
    int loaded;

    (void)user;
    if (!buf)
        return;
    __atomic_fetch_add(&g_cb_busy, 1, __ATOMIC_ACQ_REL);
    loaded = __atomic_load_n(&g_loaded, __ATOMIC_ACQUIRE);
    sk = __atomic_exchange_n(&g_seek_req, -1, __ATOMIC_ACQ_REL);
    if (sk >= 0) {
        uint32_t np = (uint32_t)sk;
        total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
        if (total && np >= total)
            np = total - 1u;
        __atomic_store_n(&g_pos_frames, np, __ATOMIC_RELAXED);
        __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    }
    if (!loaded || __atomic_load_n(&g_paused, __ATOMIC_RELAXED) ||
        __atomic_load_n(&g_finished, __ATOMIC_RELAXED)) {
        for (i = 0u; i < total_samples; i++)
            buf[i] = 0.0f;
        __atomic_fetch_sub(&g_cb_busy, 1, __ATOMIC_ACQ_REL);
        return;
    }
    if (__atomic_load_n(&g_silent_audio, __ATOMIC_RELAXED)) {
        uint32_t want = frames;
        if (want > PL_PERIOD_MAX)
            want = PL_PERIOD_MAX;
        start = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
        total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
        for (i = 0u; i < total_samples; i++)
            buf[i] = 0.0f;
        if (start < total) {
            uint32_t newpos = start + want;
            if (newpos > total)
                newpos = total;
            __atomic_store_n(&g_pos_frames, newpos, __ATOMIC_RELAXED);
            if (newpos >= total)
                __atomic_store_n(&g_finished, 1, __ATOMIC_RELAXED);
        } else {
            __atomic_store_n(&g_finished, 1, __ATOMIC_RELAXED);
        }
        __atomic_fetch_sub(&g_cb_busy, 1, __ATOMIC_ACQ_REL);
        return;
    }
    start = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
    total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
    if (total == 0u || start >= total) {
        for (i = 0u; i < total_samples; i++)
            buf[i] = 0.0f;
        __atomic_store_n(&g_finished, 1, __ATOMIC_RELAXED);
        __atomic_fetch_sub(&g_cb_busy, 1, __ATOMIC_ACQ_REL);
        return;
    }
    want = frames;
    if (want > PL_PERIOD_MAX)
        want = PL_PERIOD_MAX;
    got = meteorit_audio_render_s16_range(&g_sound, 48000u, start, g_pcm, want);
    vol = (float)__atomic_load_n(&g_volume_pct, __ATOMIC_RELAXED) / 100.0f;
    if (vol < 0.0f)
        vol = 0.0f;
    if (vol > 1.0f)
        vol = 1.0f;
    for (i = 0u; i < got * 2u; i++) {
        float v = (float)g_pcm[i] * (1.0f / 32768.0f) * vol;
        if (v > 1.0f)
            v = 1.0f;
        if (v < -1.0f)
            v = -1.0f;
        buf[i] = v;
    }
    for (; i < total_samples; i++)
        buf[i] = 0.0f;
    {
        uint32_t newpos = start + got;
        if (newpos > total)
            newpos = total;
        __atomic_store_n(&g_pos_frames, newpos, __ATOMIC_RELAXED);
        if (got < want || newpos >= total)
            __atomic_store_n(&g_finished, 1, __ATOMIC_RELAXED);
    }
    __atomic_fetch_sub(&g_cb_busy, 1, __ATOMIC_ACQ_REL);
}

static int pl_ensure_stream(void)
{
    if (g_stream)
        return 1;
    g_stream = delta_audio_stream_create(48000u, 2u, pl_audio_cb, 0);
    return g_stream != 0;
}

static void pl_play_index(int idx)
{
    uint32_t total;
    meteorit_audio_sound_t ns;

    if (idx < 0 || idx >= g_pl_count) {
        pl_status(ml_get("pl_choose_track", "Select a track from the playlist"));
        return;
    }
    pl_audio_quiesce();
    pl_video_teardown();
    __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_seek_req, -1, __ATOMIC_RELAXED);
    memset(&ns, 0, sizeof(ns));

    if (mad_is_video_path(g_pl_paths[idx])) {
        mad_media_info_t info;
        int handle;
        int16_t *pcm = 0;
        uint32_t aframes = 0u, arate = 0u, ach = 0u;
        int silent = 0;
        memset(&info, 0, sizeof(info));
        handle = mad_open(g_pl_paths[idx], &info);
        if (handle > 0 && info.has_video) {
            if (info.has_audio) {
                if (!mad_fetch_audio(handle, &pcm, &aframes, &arate, &ach) ||
                    !pcm || aframes == 0u) {
                    if (pcm)
                        delta_free(pcm);
                    pcm = 0;
                    info.has_audio = 0;
                }
            }
            if (g_sound_valid) {
                meteorit_audio_free(&g_sound);
                g_sound_valid = 0;
            }
            if (info.has_audio && pcm) {
                ns.format = METEORIT_AUDIO_FORMAT_PCM_S16;
                ns.rate = arate ? arate : 48000u;
                ns.channels = ach ? ach : 2u;
                ns.bits = 16u;
                ns.frames = aframes;
                ns.data = (const uint8_t *)pcm;
                ns.data_bytes = aframes * ns.channels * 2u;
                ns.file_data = (uint8_t *)pcm;
                ns.file_size = ns.data_bytes;
                total = (uint32_t)(((uint64_t)ns.frames * 48000u +
                                    ns.rate - 1u) / ns.rate);
                g_sound = ns;
                g_sound_valid = 1;
            } else {
                uint32_t dm = info.duration_ms;
                if (dm == 0u)
                    dm = 1000u;
                total = (uint32_t)((uint64_t)dm * 48u);
                silent = 1;
            }
            if (total == 0u)
                total = 1u;
            __atomic_store_n(&g_silent_audio, silent, __ATOMIC_RELAXED);
            g_video_handle = handle;
            g_video_info = info;
            g_video_active = 1;
            g_video_eos = 0;
            g_video_next_ms = 0u;
            __atomic_store_n(&g_total_frames, total, __ATOMIC_RELAXED);
            __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
            __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&g_paused, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&g_seek_req, -1, __ATOMIC_RELAXED);
            if (!pl_ensure_stream()) {
                pl_video_teardown();
                if (g_sound_valid) {
                    meteorit_audio_free(&g_sound);
                    g_sound_valid = 0;
                }
                __atomic_store_n(&g_total_frames, 0u, __ATOMIC_RELAXED);
                pl_status(ml_get("pl_audio_unavail",
                                 "Audio server unavailable"));
                pl_refresh_labels();
                return;
            }
            __atomic_store_n(&g_loaded, 1, __ATOMIC_RELEASE);
            g_cur_idx = idx;
            g_sel_pl = idx;
            g_seek_hold_ms = 0u;
            pl_show_panel(g_panel);
            pl_video_update(1);
            pl_playlist_sync();
            pl_refresh_labels();
            pl_status_track(ml_get("pl_playing", "Playing: "), idx);
            g_redraw = 1;
            return;
        }
        if (handle > 0)
            mad_close(handle);
        if (g_sound_valid) {
            meteorit_audio_free(&g_sound);
            g_sound_valid = 0;
        }
        __atomic_store_n(&g_total_frames, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
        pl_set_text_widget(ID_NOW, ml_get("pl_decode_error", "Decode error"));
        pl_set_text_widget(ID_META, "");
        pl_set_text_widget(ID_TIME, "0:00 / 0:00");
        pl_status(ml_get("pl_decode_failed", "Failed to decode file"));
        g_redraw = 1;
        return;
    }

    if (!meteorit_audio_decode_file(g_pl_paths[idx], &ns)) {
        if (g_sound_valid) {
            meteorit_audio_free(&g_sound);
            g_sound_valid = 0;
        }
        __atomic_store_n(&g_total_frames, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
        pl_set_text_widget(ID_NOW, ml_get("pl_decode_error", "Decode error"));
        pl_set_text_widget(ID_META, "");
        pl_set_text_widget(ID_TIME, "0:00 / 0:00");
        pl_status(ml_get("pl_decode_failed", "Failed to decode file"));
        g_redraw = 1;
        return;
    }
    if (g_sound_valid) {
        meteorit_audio_free(&g_sound);
        g_sound_valid = 0;
    }
    g_sound = ns;
    g_sound_valid = 1;
    total = (uint32_t)(((uint64_t)g_sound.frames * 48000u +
                        g_sound.rate - 1u) / g_sound.rate);
    if (total == 0u)
        total = 1u;
    __atomic_store_n(&g_total_frames, total, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_paused, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_seek_req, -1, __ATOMIC_RELAXED);
    if (!pl_ensure_stream()) {
        meteorit_audio_free(&g_sound);
        g_sound_valid = 0;
        __atomic_store_n(&g_total_frames, 0u, __ATOMIC_RELAXED);
        pl_status(ml_get("pl_audio_unavail", "Audio server unavailable"));
        pl_refresh_labels();
        return;
    }
    __atomic_store_n(&g_loaded, 1, __ATOMIC_RELEASE);
    g_cur_idx = idx;
    g_sel_pl = idx;
    g_seek_hold_ms = 0u;
    pl_playlist_sync();
    pl_refresh_labels();
    pl_status_track(ml_get("pl_playing", "Playing: "), idx);
    g_redraw = 1;
}

static void pl_toggle_play(void)
{
    if (g_stream && g_loaded) {
        int paused = __atomic_load_n(&g_paused, __ATOMIC_RELAXED);
        if (!paused) {
            __atomic_store_n(&g_paused, 1, __ATOMIC_RELAXED);
            pl_status(ml_get("pl_paused", "Paused"));
        } else {
            uint32_t pos = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
            uint32_t total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
            if (total && pos >= total) {
                __atomic_store_n(&g_seek_req, 0, __ATOMIC_RELAXED);
                __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
                __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
                if (g_video_active && g_video_handle > 0) {
                    (void)mad_seek(g_video_handle, 0u);
                    g_video_eos = 0;
                    pl_video_update(1);
                }
            }
            __atomic_store_n(&g_paused, 0, __ATOMIC_RELAXED);
            pl_status(ml_get("pl_playing_status", "Playing"));
        }
        pl_refresh_labels();
        return;
    }
    if (g_pl_count <= 0) {
        pl_status(ml_get("pl_playlist_empty", "Playlist is empty"));
        return;
    }
    {
        int idx = g_sel_pl >= 0 ? g_sel_pl :
                  (g_cur_idx >= 0 ? g_cur_idx : 0);
        if (idx >= g_pl_count)
            idx = 0;
        pl_play_index(idx);
    }
}

static void pl_stop(void)
{
    int cur = g_cur_idx;
    pl_audio_teardown();
    g_cur_idx = cur;
    pl_status(ml_get("pl_stopped", "Stopped"));
    pl_refresh_labels();
    g_redraw = 1;
}

static int pl_pick_random(void)
{
    int idx;
    if (g_pl_count <= 0)
        return -1;
    if (g_pl_count == 1)
        return g_cur_idx >= 0 ? g_cur_idx : 0;
    g_rng = g_rng * 1103515245u + 12345u;
    idx = (int)((g_rng >> 8) % (uint32_t)g_pl_count);
    if (idx == g_cur_idx)
        idx = (idx + 1) % g_pl_count;
    return idx;
}

static void pl_handle_track_end(void)
{
    int played = g_cur_idx;
    if (g_pl_count <= 0) {
        pl_audio_teardown();
        pl_refresh_labels();
        return;
    }
    if (g_shuffle && g_pl_count > 1) {
        int idx = pl_pick_random();
        if (idx >= 0) {
            pl_play_index(idx);
            return;
        }
    }
    if (played + 1 < g_pl_count) {
        pl_play_index(played + 1);
        return;
    }
    if (g_repeat) {
        pl_play_index(0);
        return;
    }
    __atomic_store_n(&g_paused, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    pl_status(ml_get("pl_finished", "Playback finished"));
    pl_refresh_labels();
}

static void pl_next(void)
{
    int idx;
    if (g_pl_count <= 0) {
        pl_status(ml_get("pl_playlist_empty", "Playlist is empty"));
        return;
    }
    if (g_shuffle && g_pl_count > 1) {
        idx = pl_pick_random();
        if (idx >= 0) {
            pl_play_index(idx);
            return;
        }
    }
    idx = (g_cur_idx >= 0 ? g_cur_idx : (g_sel_pl >= 0 ? g_sel_pl : -1)) + 1;
    if (idx < 0)
        idx = 0;
    if (idx >= g_pl_count) {
        if (g_repeat)
            idx = 0;
        else {
            pl_status(ml_get("pl_end_playlist", "End of playlist"));
            return;
        }
    }
    pl_play_index(idx);
}

static void pl_prev(void)
{
    int idx;
    if (g_pl_count <= 0) {
        pl_status(ml_get("pl_playlist_empty", "Playlist is empty"));
        return;
    }
    if (g_loaded && g_stream) {
        uint32_t pos = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
        if (pos > 48000u * 3u) {
            pl_seek_ms(0u);
            return;
        }
    }
    if (g_shuffle && g_pl_count > 1) {
        idx = pl_pick_random();
        if (idx >= 0) {
            pl_play_index(idx);
            return;
        }
    }
    idx = (g_cur_idx >= 0 ? g_cur_idx : (g_sel_pl >= 0 ? g_sel_pl : 0)) - 1;
    if (idx < 0)
        idx = g_repeat ? g_pl_count - 1 : 0;
    pl_play_index(idx);
}

static void pl_seek_ms(uint32_t ms)
{
    uint32_t total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
    uint32_t target;
    if (!g_loaded || !g_stream || total == 0u)
        return;
    target = (uint32_t)(((uint64_t)ms * 48000u) / 1000u);
    if (target >= total)
        target = total > 1u ? total - 1u : 0u;
    __atomic_store_n(&g_seek_req, (int32_t)target, __ATOMIC_RELEASE);
    __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    if (g_video_active && g_video_handle > 0) {
        uint32_t actual_ms =
            (uint32_t)(((uint64_t)target * 1000u) / 48000u);
        if (mad_seek(g_video_handle, actual_ms)) {
            g_video_eos = 0;
            g_video_next_ms = actual_ms;
            pl_video_update(1);
        }
    }
    g_seek_hold_ms = delta_uptime_ms() + 300u;
    g_redraw = 1;
}

static void pl_seek_relative(int32_t delta_ms)
{
    uint32_t pos = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
    uint32_t total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
    int64_t cur_ms = total ? (int64_t)pos * 1000 / 48000 : 0;
    int64_t tot_ms = total ? (int64_t)total * 1000 / 48000 : 0;
    int64_t t = cur_ms + delta_ms;
    if (t < 0)
        t = 0;
    if (tot_ms > 0 && t >= tot_ms)
        t = tot_ms - 1;
    if (t < 0)
        t = 0;
    pl_seek_ms((uint32_t)t);
}

static void pl_set_volume(int v)
{
    char b[16];
    int pos = 0;
    if (v < 0)
        v = 0;
    if (v > 100)
        v = 100;
    __atomic_store_n(&g_volume_pct, v, __ATOMIC_RELAXED);
    b[0] = '\0';
    pl_app_uint(b, (int)sizeof(b), &pos, (unsigned)v);
    pl_app(b, (int)sizeof(b), &pos, "%");
    pl_set_text_widget(ID_VOLVAL, b);
    if (g_w[ID_VOL] && g_w[ID_VOL]->value != v) {
        mw_set_range(g_w[ID_VOL], 0, 100, v);
        mw_clear_changed(g_w[ID_VOL]);
    }
    g_redraw = 1;
}

static void pl_update_time_and_seek(void)
{
    uint32_t total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
    uint32_t pos = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
    uint32_t total_ms = total ? (uint32_t)((uint64_t)total * 1000u / 48000u) : 0u;
    uint32_t pos_ms = total ? (uint32_t)((uint64_t)pos * 1000u / 48000u) : 0u;
    char tbuf[48], part[24];
    int tp = 0;
    if (pos_ms > total_ms)
        pos_ms = total_ms;
    tbuf[0] = '\0';
    pl_format_time(pos_ms, part, (int)sizeof(part));
    pl_app(tbuf, (int)sizeof(tbuf), &tp, part);
    pl_app(tbuf, (int)sizeof(tbuf), &tp, " / ");
    pl_format_time(total_ms, part, (int)sizeof(part));
    pl_app(tbuf, (int)sizeof(tbuf), &tp, part);
    pl_set_text_widget(ID_TIME, tbuf);
    if (g_w[ID_SEEK]) {
        uint32_t now = delta_uptime_ms();
        int maxv = total_ms ? (int)total_ms : 1000;
        int val = total_ms ? (int)pos_ms : 0;
        if (maxv < 1)
            maxv = 1;
        if (now >= g_seek_hold_ms && !g_w[ID_SEEK]->drag_active) {
            if (g_w[ID_SEEK]->minv != 0 || g_w[ID_SEEK]->maxv != maxv ||
                g_w[ID_SEEK]->value != val) {
                mw_set_range(g_w[ID_SEEK], 0, maxv, val);
                mw_clear_changed(g_w[ID_SEEK]);
                g_redraw = 1;
            }
        }
    }
}

static void pl_refresh_labels(void)
{
    char now[64] = "";
    char meta[128] = "";

    if (g_cur_idx >= 0 && g_cur_idx < g_pl_count) {
        pl_basename(g_pl_paths[g_cur_idx], now, (int)sizeof(now));
    } else if (g_sel_pl >= 0 && g_sel_pl < g_pl_count) {
        pl_basename(g_pl_paths[g_sel_pl], now, (int)sizeof(now));
    } else {
        pl_copy(now, (int)sizeof(now),
                ml_get("pl_nothing", "Nothing is playing"));
    }
    pl_set_text_widget(ID_NOW, now);
    if (g_loaded && g_sound_valid) {
        int pos = 0;
        char tbuf[24];
        pl_app(meta, (int)sizeof(meta), &pos,
               meteorit_audio_format_name(g_sound.format));
        pl_app(meta, (int)sizeof(meta), &pos, "  ");
        pl_app_uint(meta, (int)sizeof(meta), &pos, g_sound.rate);
        pl_app(meta, (int)sizeof(meta), &pos, ml_get("pl_hz", " Hz"));
        pl_app(meta, (int)sizeof(meta), &pos, "  ");
        pl_app(meta, (int)sizeof(meta), &pos,
               g_sound.channels == 1u ? ml_get("pl_mono", "mono") :
                                        ml_get("pl_stereo", "stereo"));
        pl_app(meta, (int)sizeof(meta), &pos, "  ");
        pl_format_time(meteorit_audio_duration_ms(&g_sound), tbuf,
                       (int)sizeof(tbuf));
        pl_app(meta, (int)sizeof(meta), &pos, tbuf);
    } else if (g_loaded && g_video_active) {
        int pos = 0;
        char tbuf[24];
        pl_app_uint(meta, (int)sizeof(meta), &pos,
                    (unsigned)g_video_info.width);
        pl_app(meta, (int)sizeof(meta), &pos, "x");
        pl_app_uint(meta, (int)sizeof(meta), &pos,
                    (unsigned)g_video_info.height);
        pl_app(meta, (int)sizeof(meta), &pos, "  mpeg1  ");
        pl_format_time(g_video_info.duration_ms, tbuf, (int)sizeof(tbuf));
        pl_app(meta, (int)sizeof(meta), &pos, tbuf);
    }
    pl_set_text_widget(ID_META, meta);
    pl_set_text_widget(ID_PLAY,
                       (g_stream && g_loaded &&
                        !__atomic_load_n(&g_paused, __ATOMIC_RELAXED)) ?
                       ml_get("pl_pause", "Pause") :
                       ml_get("pl_play", "Play"));
    pl_update_time_and_seek();
    pl_set_volume(__atomic_load_n(&g_volume_pct, __ATOMIC_RELAXED));
    g_redraw = 1;
}

static void pl_poll_progress(void)
{
    uint32_t now = delta_uptime_ms();
    if ((int32_t)(now - g_last_poll_ms) < (g_video_active ? 20 : 50))
        return;
    g_last_poll_ms = now;
    if (g_video_active)
        pl_video_update(0);
    if (g_stream && g_loaded) {
        int fin = __atomic_exchange_n(&g_finished, 0, __ATOMIC_ACQ_REL);
        uint32_t pos = __atomic_load_n(&g_pos_frames, __ATOMIC_RELAXED);
        uint32_t total = __atomic_load_n(&g_total_frames, __ATOMIC_RELAXED);
        if (fin || (total && pos >= total)) {
            pl_handle_track_end();
            return;
        }
    }
    pl_update_time_and_seek();
}

/* --- Обзор и работа с путями ------------------------------------------- */
static int pl_handle_path(const char *input, int play_now)
{
    char p[PL_PATH_MAX], cand[PL_PATH_MAX], alt[PL_PATH_MAX];
    unsigned size = 0;
    int is_dir = 0, idx;

    pl_copy(p, (int)sizeof(p), input ? input : "");
    pl_trim(p);
    if (pl_starts(p, "file://"))
        pl_copy(p, (int)sizeof(p), p + 7);
    if (!p[0]) {
        pl_status(ml_get("pl_enter_path", "Enter a path"));
        return -1;
    }
    pl_copy(cand, (int)sizeof(cand), p);
    if (!fs_stat(cand, &size, &is_dir)) {
        if (!pl_is_abs(cand)) {
            pl_join(g_dir_path[0] ? g_dir_path : "/", cand, alt,
                    (int)sizeof(alt));
            if (fs_stat(alt, &size, &is_dir))
                pl_copy(cand, (int)sizeof(cand), alt);
            else {
                pl_status(ml_get("pl_not_found", "File or folder not found"));
                return -1;
            }
        } else {
            pl_status(ml_get("pl_not_found", "File or folder not found"));
            return -1;
        }
    }
    if (is_dir) {
        pl_load_dir(cand);
        return -1;
    }
    if (pl_is_playlist_path(cand)) {
        idx = pl_import_playlist(cand);
        if (idx >= 0 && play_now)
            pl_play_index(idx);
        return idx;
    }
    idx = pl_add_track(cand);
    if (idx < 0)
        return -1;
    pl_playlist_sync();
    if (play_now)
        pl_play_index(idx);
    else
        g_redraw = 1;
    return idx;
}

static void pl_dir_go(void)
{
    char path[PL_PATH_MAX];
    int idx;
    if (!g_w[ID_DIREDIT])
        return;
    pl_copy(path, (int)sizeof(path), g_w[ID_DIREDIT]->text);
    pl_trim(path);
    if (!path[0]) {
        pl_status(ml_get("pl_enter_path", "Enter a path"));
        return;
    }
    idx = pl_handle_path(path, 0);
    if (idx >= 0)
        pl_status_track(ml_get("pl_file_added", "File added: "), idx);
}

static void pl_browser_action(int play_now)
{
    char path[PL_PATH_MAX];
    if (g_sel_file < 0 || g_sel_file >= g_dir_count) {
        pl_status(ml_get("pl_select_file", "Select a file or folder"));
        return;
    }
    if (g_dir_kind[g_sel_file] == 2u) {
        pl_load_dir(g_dir_names[g_sel_file]);
        return;
    }
    pl_join(g_dir_path, g_dir_names[g_sel_file], path, (int)sizeof(path));
    if (g_dir_kind[g_sel_file]) {
        pl_load_dir(path);
        return;
    }
    {
        int idx = pl_handle_path(path, play_now ? 1 : 0);
        if (idx >= 0 && !play_now) {
            g_sel_pl = idx;
            pl_playlist_sync();
            pl_status_track(ml_get("pl_added", "Added: "), idx);
        }
    }
}

static void pl_remove_selected(void)
{
    int idx = g_sel_pl;
    int i;
    if (idx < 0 || idx >= g_pl_count)
        idx = g_cur_idx;
    if (idx < 0 || idx >= g_pl_count) {
        pl_status(ml_get("pl_no_track", "No track selected"));
        return;
    }
    if (idx == g_cur_idx) {
        pl_audio_teardown();
        g_cur_idx = -1;
    } else if (idx < g_cur_idx) {
        g_cur_idx--;
    }
    for (i = idx; i + 1 < g_pl_count; i++)
        pl_copy(g_pl_paths[i], PL_PATH_MAX, g_pl_paths[i + 1]);
    g_pl_count--;
    if (g_sel_pl >= g_pl_count)
        g_sel_pl = g_pl_count - 1;
    __atomic_store_n(&g_total_frames, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pos_frames, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_finished, 0, __ATOMIC_RELAXED);
    pl_playlist_sync();
    pl_refresh_labels();
    pl_status(ml_get("pl_track_removed", "Track removed"));
}

static void pl_clear_playlist(void)
{
    pl_audio_teardown();
    g_pl_count = 0;
    g_cur_idx = -1;
    g_sel_pl = -1;
    pl_playlist_sync();
    pl_refresh_labels();
    pl_status(ml_get("pl_cleared", "Playlist cleared"));
}

static int pl_arg_token(char **pp, char *out, int cap)
{
    char *p = *pp;
    int n = 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (!*p) {
        *pp = p;
        return 0;
    }
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (*p && *p != q) {
                if (n < cap - 1)
                    out[n++] = *p;
                p++;
            }
            if (*p == q)
                p++;
        } else {
            if (n < cap - 1)
                out[n++] = *p;
            p++;
        }
    }
    out[n] = '\0';
    *pp = p;
    return 1;
}

static void pl_open_args(void)
{
    char args[512], tok[PL_PATH_MAX], opt[PL_PATH_MAX];
    unsigned n;
    char *p;
    int first = -1;
    int direct = 0;
    int cleared = 0;

    args[0] = '\0';
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    p = args;
    while (pl_arg_token(&p, tok, (int)sizeof(tok))) {
        char *val = 0;
        int this_direct = 0;

        if (pl_same(tok, "--open") || pl_same(tok, "--file") ||
            pl_same(tok, "--play") || pl_same(tok, "--exec")) {
            if (!pl_arg_token(&p, opt, (int)sizeof(opt)))
                break;
            val = opt;
            if (pl_same(tok, "--play"))
                this_direct = 1;
        } else if (pl_starts(tok, "--open=")) {
            val = tok + 7;
        } else if (pl_starts(tok, "--file=")) {
            val = tok + 7;
        } else if (pl_starts(tok, "--play=")) {
            val = tok + 7;
            this_direct = 1;
        } else if (pl_starts(tok, "--exec=")) {
            val = tok + 7;
        } else if (tok[0] == '-') {
            continue;
        } else {
            val = tok;
        }
        if (!val || !val[0])
            continue;
        if (pl_starts(val, "file://"))
            val += 7;
        if (this_direct)
            direct = 1;
        if (direct && !cleared) {
            pl_clear_playlist();
            cleared = 1;
        }
        {
            char path[PL_PATH_MAX], alt[PL_PATH_MAX];
            unsigned sz = 0;
            int isd = 0;
            int idx;
            pl_copy(path, (int)sizeof(path), val);
            pl_trim(path);
            if (!fs_stat(path, &sz, &isd) && !pl_is_abs(path)) {
                pl_join("/system/resources/audio/default", path, alt,
                        (int)sizeof(alt));
                if (fs_stat(alt, &sz, &isd))
                    pl_copy(path, (int)sizeof(path), alt);
            }
            if (!fs_stat(path, &sz, &isd)) {
                pl_status(ml_get("pl_arg_not_found", "Argument not found"));
                continue;
            }
            if (isd) {
                pl_load_dir(path);
            } else if (pl_is_playlist_path(path)) {
                idx = pl_import_playlist(path);
                if (idx >= 0 && first < 0)
                    first = idx;
            } else {
                idx = pl_handle_path(path, 0);
                if (idx >= 0 && first < 0)
                    first = idx;
            }
        }
    }
    if (g_pl_count > 0)
        pl_playlist_sync();
    if (first >= 0) {
        g_sel_pl = first;
        pl_play_index(first);
    }
}

/* --- Создание интерфейса ------------------------------------------------- */
static void pl_show_panel(int panel)
{
    static const int disp_ids[] = { ID_DISPLAY, ID_NOW, ID_META, -1 };
    static const int pl_ids[] = {
        ID_PLLBL, ID_PLIST, ID_PLAY_SEL, ID_PL_REMOVE,
        ID_PL_CLEAR, ID_REPEAT, ID_SHUFFLE, -1
    };
    static const int file_ids[] = {
        ID_FLDLBL, ID_DIREDIT, ID_DIRGO, ID_DRIVES, ID_FILELIST,
        ID_DIRUP, ID_FILE_ADD, ID_FILE_PLAY, -1
    };
    int i;

    g_panel = panel;
    for (i = 0; disp_ids[i] >= 0; i++)
        if (g_w[disp_ids[i]])
            mw_set_visible(g_w[disp_ids[i]], panel == PL_PANEL_DISPLAY);
    if (g_w[ID_VIDEO])
        mw_set_visible(g_w[ID_VIDEO],
                       panel == PL_PANEL_DISPLAY && g_video_active);
    for (i = 0; pl_ids[i] >= 0; i++)
        if (g_w[pl_ids[i]])
            mw_set_visible(g_w[pl_ids[i]], panel == PL_PANEL_PLAYLIST);
    for (i = 0; file_ids[i] >= 0; i++)
        if (g_w[file_ids[i]])
            mw_set_visible(g_w[file_ids[i]], panel == PL_PANEL_FILES);
    pl_close_files_menu();
    if (g_w[ID_BACK]) {
        mw_set_visible(g_w[ID_BACK], panel != PL_PANEL_DISPLAY);
        if (panel == PL_PANEL_PLAYLIST) {
            g_w[ID_BACK]->rect.x = 528;
            g_w[ID_BACK]->rect.y = 240;
            g_w[ID_BACK]->rect.w = 200;
            g_w[ID_BACK]->rect.h = 28;
        } else if (panel == PL_PANEL_FILES) {
            g_w[ID_BACK]->rect.x = 600;
            g_w[ID_BACK]->rect.y = 298;
            g_w[ID_BACK]->rect.w = 144;
            g_w[ID_BACK]->rect.h = 28;
        }
    }
    mw_set_focus(&g_ctx, -1);
    g_redraw = 1;
}

static void pl_create_ui(void)
{
    mw_widget_t *p;
    int i;

    /* Верхняя строка меню в стиле Windows Media Player. */
    p = pl_add(MW_BUTTON, ID_MENU_FILE, 8, 4, 52, 22);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_menu_file", "Files"));
    p = pl_add(MW_BUTTON, ID_MENU_VIEW, 64, 4, 52, 22);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_menu_view", "View"));
    p = pl_add(MW_BUTTON, ID_MENU_PLAY, 120, 4, 52, 22);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_menu_play", "Play"));
    p = pl_add(MW_BUTTON, ID_MENU_NAV, 176, 4, 86, 22);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_menu_navigate", "Navigate"));
    p = pl_add(MW_BUTTON, ID_MENU_FAV, 266, 4, 86, 22);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_menu_favorites", "Favorites"));
    p = pl_add(MW_BUTTON, ID_MENU_HELP, 356, 4, 60, 22);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_menu_help", "Help"));

    /* Тёмный дисплей как в WMP: чёрный фон и белый текст. */
    p = pl_add(MW_STATIC, ID_DISPLAY, 12, 32, 736, 296);
    p->style = MW_STATIC_DISPLAY;
    mw_set_text(p, "");
    p = pl_add(MW_STATIC, ID_NOW, 24, 150, 712, 30);
    p->style = MW_STATIC_DISPLAY;
    mw_set_text(p, ml_get("pl_nothing", "Nothing is playing"));
    p = pl_add(MW_STATIC, ID_META, 24, 184, 712, 24);
    p->style = MW_STATIC_DISPLAY;
    mw_set_text(p, "");
    p = pl_add(MW_IMAGE, ID_VIDEO, 12, 32, 736, 296);
    p->style = MW_IMAGE_FIT;
    mw_set_visible(p, 0);

    /* Панель плейлиста (открывается через View). */
    p = pl_add(MW_STATIC, ID_PLLBL, 16, 36, 300, 22);
    mw_set_text(p, ml_get("pl_playlist", "Playlist"));
    p = pl_add(MW_LISTBOX, ID_PLIST, 16, 62, 500, 246);
    mw_set_items(p, g_pl_items, 0, PL_MAX_TRACKS);
    mw_clear_changed(p);
    p = pl_add(MW_BUTTON, ID_PLAY_SEL, 528, 62, 200, 28);
    mw_set_text(p, ml_get("pl_play_selected", "Play selected"));
    p = pl_add(MW_BUTTON, ID_PL_REMOVE, 528, 96, 200, 28);
    mw_set_text(p, ml_get("pl_remove", "Remove"));
    p = pl_add(MW_BUTTON, ID_PL_CLEAR, 528, 130, 200, 28);
    mw_set_text(p, ml_get("pl_clear", "Clear"));
    p = pl_add(MW_CHECKBOX, ID_REPEAT, 528, 174, 200, 24);
    mw_set_text(p, ml_get("pl_repeat", "Repeat"));
    mw_clear_changed(p);
    p = pl_add(MW_CHECKBOX, ID_SHUFFLE, 528, 204, 200, 24);
    mw_set_text(p, ml_get("pl_shuffle", "Shuffle"));
    mw_clear_changed(p);

    /* Панель файлов (открывается через File / Navigate). */
    p = pl_add(MW_STATIC, ID_FLDLBL, 16, 36, 300, 22);
    mw_set_text(p, ml_get("pl_files", "Files"));
    p = pl_add(MW_EDIT, ID_DIREDIT, 16, 62, 560, 26);
    mw_set_text(p, "");
    mw_clear_changed(p);
    p = pl_add(MW_BUTTON, ID_DIRGO, 584, 62, 72, 26);
    mw_set_text(p, ml_get("pl_go", "Go"));
    p = pl_add(MW_BUTTON, ID_DRIVES, 664, 62, 80, 26);
    mw_set_text(p, ml_get("pl_drives", "Drives"));
    p = pl_add(MW_LISTBOX, ID_FILELIST, 16, 96, 728, 196);
    mw_set_items(p, g_dir_items, 0, PL_BROWSE_MAX);
    mw_clear_changed(p);
    p = pl_add(MW_BUTTON, ID_DIRUP, 16, 298, 90, 28);
    mw_set_text(p, ml_get("pl_up", "Up"));
    p = pl_add(MW_BUTTON, ID_FILE_ADD, 114, 298, 150, 28);
    mw_set_text(p, ml_get("pl_add", "Add"));
    p = pl_add(MW_BUTTON, ID_FILE_PLAY, 272, 298, 180, 28);
    mw_set_text(p, ml_get("pl_add_play", "Add and play"));
    p = pl_add(MW_BUTTON, ID_BACK, 600, 298, 144, 28);
    mw_set_text(p, ml_get("pl_back", "Back"));

    /* Транспорт и громкость. */
    p = pl_add(MW_TRACKBAR, ID_SEEK, 16, 334, 728, 24);
    mw_set_range(p, 0, 1000, 0);
    mw_clear_changed(p);
    p = pl_add(MW_STATIC, ID_TIME, 16, 362, 110, 22);
    mw_set_text(p, "0:00 / 0:00");
    p = pl_add(MW_BUTTON, ID_PREV, 16, 390, 90, 40);
    mw_set_text(p, ml_get("pl_prev", "Prev"));
    p = pl_add(MW_BUTTON, ID_PLAY, 114, 390, 140, 40);
    mw_set_text(p, ml_get("pl_play", "Play"));
    p = pl_add(MW_BUTTON, ID_STOP, 262, 390, 90, 40);
    mw_set_text(p, ml_get("pl_stop", "Stop"));
    p = pl_add(MW_BUTTON, ID_NEXT, 360, 390, 90, 40);
    mw_set_text(p, ml_get("pl_next", "Next"));
    p = pl_add(MW_STATIC, ID_VOLLBL, 468, 388, 80, 20);
    mw_set_text(p, ml_get("pl_volume", "Volume:"));
    p = pl_add(MW_TRACKBAR, ID_VOL, 468, 412, 200, 24);
    mw_set_range(p, 0, 100, 80);
    mw_clear_changed(p);
    p = pl_add(MW_STATIC, ID_VOLVAL, 676, 412, 68, 24);
    mw_set_text(p, "80%");

    p = pl_add(MW_STATIC, ID_STATUS, 12, 492, 736, 28);
    p->style = MW_STATIC_DISPLAY;
    mw_set_text(p, ml_get("pl_ready", "Ready"));

    /* Выпадающее меню Files -> Open file... / Browse files. */
    p = pl_add(MW_BUTTON, ID_MENU_OPEN_FILE, 8, 28, 200, 28);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_open_file", "Open file..."));
    p = pl_add(MW_BUTTON, ID_MENU_BROWSE_FILES, 8, 58, 200, 28);
    p->style = MW_BUTTON_MENU;
    mw_set_text(p, ml_get("pl_browse_files", "Browse files"));

    for (i = 0; i < g_ctx.count && i < MW_MAX_WIDGETS; i++)
        mw_clear_changed(&g_ctx.widgets[i]);
    pl_show_panel(PL_PANEL_DISPLAY);
}

/* --- Синхронизация событий ---------------------------------------------- */
static void pl_sync_widget(mw_widget_t *w)
{
    if (!w)
        return;
    switch (w->id) {
    case ID_SEEK:
        if (w->changed & MW_CH_VALUE) {
            g_seek_hold_ms = delta_uptime_ms() + 400u;
            pl_seek_ms((uint32_t)w->value);
        }
        break;
    case ID_VOL:
        if (w->changed & MW_CH_VALUE)
            pl_set_volume(w->value);
        break;
    case ID_PREV:
        if (w->changed & MW_CH_CLICK)
            pl_prev();
        break;
    case ID_PLAY:
        if (w->changed & MW_CH_CLICK)
            pl_toggle_play();
        break;
    case ID_STOP:
        if (w->changed & MW_CH_CLICK)
            pl_stop();
        break;
    case ID_NEXT:
        if (w->changed & MW_CH_CLICK)
            pl_next();
        break;
    case ID_PLAY_SEL:
        if (w->changed & MW_CH_CLICK) {
            if (g_sel_pl >= 0 && g_sel_pl < g_pl_count)
                pl_play_index(g_sel_pl);
            else if (g_pl_count > 0)
                pl_play_index(0);
            else
                pl_status(ml_get("pl_playlist_empty", "Playlist is empty"));
        }
        break;
    case ID_PL_REMOVE:
        if (w->changed & MW_CH_CLICK)
            pl_remove_selected();
        break;
    case ID_PL_CLEAR:
        if (w->changed & MW_CH_CLICK)
            pl_clear_playlist();
        break;
    case ID_REPEAT:
        if (w->changed & MW_CH_CHECK) {
            g_repeat = w->checked ? 1 : 0;
            g_redraw = 1;
        }
        break;
    case ID_SHUFFLE:
        if (w->changed & MW_CH_CHECK) {
            g_shuffle = w->checked ? 1 : 0;
            g_redraw = 1;
        }
        break;
    case ID_PLIST:
        if (w->changed & MW_CH_SELECT) {
            g_sel_pl = w->selected;
            if (g_sel_pl >= 0 && g_sel_pl < g_pl_count)
                pl_status_track(ml_get("pl_selected", "Selected: "), g_sel_pl);
        }
        break;
    case ID_DIRGO:
        if (w->changed & MW_CH_CLICK)
            pl_dir_go();
        break;
    case ID_DIRUP:
        if (w->changed & MW_CH_CLICK)
            pl_dir_up();
        break;
    case ID_FILELIST:
        if (w->changed & MW_CH_SELECT)
            g_sel_file = w->selected;
        break;
    case ID_FILE_ADD:
        if (w->changed & MW_CH_CLICK)
            pl_browser_action(0);
        break;
    case ID_FILE_PLAY:
        if (w->changed & MW_CH_CLICK)
            pl_browser_action(1);
        break;
    case ID_MENU_FILE:
        if (w->changed & MW_CH_CLICK)
            pl_toggle_files_menu();
        break;
    case ID_MENU_OPEN_FILE:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_open_file_picker();
        }
        break;
    case ID_MENU_BROWSE_FILES:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_load_dir("");
            pl_show_panel(PL_PANEL_FILES);
        }
        break;
    case ID_MENU_VIEW:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_show_panel(g_panel == PL_PANEL_PLAYLIST ?
                          PL_PANEL_DISPLAY : PL_PANEL_PLAYLIST);
        }
        break;
    case ID_MENU_PLAY:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_toggle_play();
        }
        break;
    case ID_MENU_NAV:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_load_dir("");
            pl_show_panel(PL_PANEL_FILES);
        }
        break;
    case ID_MENU_FAV:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_load_dir("/system/resources/audio/default");
            pl_show_panel(PL_PANEL_FILES);
        }
        break;
    case ID_MENU_HELP:
        if (w->changed & MW_CH_CLICK) {
            pl_close_files_menu();
            pl_status(ml_get("pl_help_text",
                "Use Files -> Open file to pick audio, View for playlist, Space to play/pause"));
        }
        break;
    case ID_BACK:
        if (w->changed & MW_CH_CLICK)
            pl_show_panel(PL_PANEL_DISPLAY);
        break;
    case ID_DRIVES:
        if (w->changed & MW_CH_CLICK)
            pl_load_dir("");
        break;
    default:
        break;
    }
    mw_clear_changed(w);
    g_redraw = 1;
}

static void pl_process_input(const mw_input_t *in)
{
    mw_widget_t *ch;
    if (!in)
        return;
    if (in->type == MW_EV_KEY) {
        int focus_edit = (g_ctx.focus && g_ctx.focus->type == MW_EDIT);
        int focus_list = (g_ctx.focus &&
                          (g_ctx.focus->type == MW_LISTBOX ||
                           g_ctx.focus->type == MW_LISTVIEW ||
                           g_ctx.focus->type == MW_TREEVIEW));
        if (focus_edit && g_ctx.focus->id == ID_DIREDIT &&
            in->key == MW_KEY_ENTER) {
            pl_dir_go();
            return;
        }
        if (!focus_edit) {
            if (in->key == MW_KEY_SPACE) {
                pl_toggle_play();
                return;
            }
            if (in->key == MW_KEY_LEFT) {
                pl_seek_relative(-5000);
                return;
            }
            if (in->key == MW_KEY_RIGHT) {
                pl_seek_relative(5000);
                return;
            }
            if (in->key == MW_KEY_HOME && !focus_list) {
                pl_seek_ms(0u);
                return;
            }
            if (in->key == MW_KEY_END && !focus_list) {
                uint32_t total = __atomic_load_n(&g_total_frames,
                                                 __ATOMIC_RELAXED);
                if (total)
                    pl_seek_ms((uint32_t)((uint64_t)total * 1000u / 48000u));
                return;
            }
            if (!focus_list) {
                if (in->key == MW_KEY_UP) {
                    pl_set_volume(__atomic_load_n(&g_volume_pct,
                                                  __ATOMIC_RELAXED) + 5);
                    return;
                }
                if (in->key == MW_KEY_DOWN) {
                    pl_set_volume(__atomic_load_n(&g_volume_pct,
                                                  __ATOMIC_RELAXED) - 5);
                    return;
                }
            }
            if (in->key == MW_KEY_ENTER && g_ctx.focus &&
                g_ctx.focus->type == MW_LISTBOX) {
                if (g_ctx.focus->id == ID_PLIST && g_sel_pl >= 0) {
                    pl_play_index(g_sel_pl);
                    return;
                }
                if (g_ctx.focus->id == ID_FILELIST) {
                    pl_browser_action(1);
                    return;
                }
            }
        }
    }
    ch = mw_ctx_event(&g_ctx, in);
    if (ch)
        pl_sync_widget(ch);
    g_redraw = 1;
}

static void pl_event(const MeteoritEvent *ev)
{
    mw_input_t in;
    if (!ev)
        return;
    memset(&in, 0, sizeof(in));
    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        in.type = MW_EV_MOVE;
        in.x = ev->x;
        in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        if (ev->button != 0 && ev->button != 1)
            return;
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x;
        in.y = ev->y;
        in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_MOUSE_WHEEL) {
        in.type = MW_EV_WHEEL;
        in.x = ev->x;
        in.y = ev->y;
        in.wheel = ev->wheel > 0 ? 1 : -1;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed)
            return;
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint ? ev->codepoint
                                     : (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return;
    }
    pl_process_input(&in);
}

/* --- Поверхность окна ---------------------------------------------------- */
static int pl_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!g_win || !g_dgl)
        return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    if (g_cv.pixels == s->pixels && g_cv.width == s->width &&
        g_cv.height == s->height && g_cv.pitch == s->pitch &&
        g_cv.format == s->format)
        return 0;
    memset(&ds, 0, sizeof(ds));
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    (void)dglAttachSurface(g_dgl, &ds, 0);
    dglMakeCurrent(g_dgl);
    mg_canvas_set_context(&g_cv, g_dgl, g_font, s->pixels,
                          s->width, s->height, s->pitch, s->format);
    g_win_w = s->width;
    g_win_h = s->height;
    mg_prepare_2d(g_dgl, s->width, s->height);
    return 0;
}

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    int want_w, want_h;

    (void)drive;
    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        delta_serial_print("METEORIT-PLAYER: FAIL no Meteorit display\n");
        if (g_dpy)
            meteorit_shutdown(g_dpy);
        return 1;
    }

    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    want_w = (int)di.width - 120;
    want_h = (int)di.height - 140;
    if (want_w > PL_MAX_W)
        want_w = PL_MAX_W;
    if (want_h > PL_MAX_H)
        want_h = PL_MAX_H;
    if (want_w < PL_MIN_W)
        want_w = PL_MIN_W;
    if (want_h < PL_MIN_H)
        want_h = PL_MIN_H;
    if ((unsigned)want_w > di.width)
        want_w = (int)di.width;
    if ((unsigned)want_h > di.height)
        want_h = (int)di.height;
    if (want_w < 320)
        want_w = 320;
    if (want_h < 240)
        want_h = 240;
    wd.x = ((int)di.width - want_w) / 2;
    wd.y = ((int)di.height - want_h) / 2;
    if (wd.x < 0)
        wd.x = 0;
    if (wd.y < 0)
        wd.y = 0;
    wd.width = (unsigned)want_w;
    wd.height = (unsigned)want_h;
    pl_copy(wd.title, (int)sizeof(wd.title), PL_TITLE);
    pl_copy(wd.icon, (int)sizeof(wd.icon), PL_ICON);
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("METEORIT-PLAYER: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, PL_TITLE);
    (void)meteorit_window_set_icon(g_win, PL_ICON);
    (void)meteorit_window_set_buttons(g_win, wd.buttons);

    ws = meteorit_window_surface(g_win);
    if (!ws || !ws->pixels || ws->width <= 0 || ws->height <= 0) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    g_dgl = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!g_dgl) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_prepare_2d(g_dgl, ws->width, ws->height);
    g_font = mg_font_create_default();
    if (!g_font) {
        delta_serial_print("METEORIT-PLAYER: FAIL font\n");
        dglDestroyContext(g_dgl);
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_theme_init_default(&g_theme);
    mg_canvas_init(&g_cv, g_dgl, g_font, ws->pixels, ws->width, ws->height,
                   ws->pitch, ws->format);
    g_win_w = ws->width;
    g_win_h = ws->height;
    ml_init();
    mw_ctx_init(&g_ctx, &g_theme);
    pl_create_ui();

    g_last_poll_ms = delta_uptime_ms();
    g_seek_hold_ms = 0u;
    pl_set_volume(80);
    pl_playlist_sync();
    pl_refresh_labels();
    {
        unsigned sz = 0;
        int isd = 0;
        if (fs_stat("/system/resources/audio/default", &sz, &isd) && isd)
            pl_load_dir("/system/resources/audio/default");
        else
            pl_load_dir("/");
    }
    pl_open_args();
    g_redraw = 1;
    delta_serial_print("METEORIT-PLAYER READY\n");

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                g_running = 0;
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                unsigned nw = ev.width, nh = ev.height;
                if (nw < (unsigned)PL_MIN_W)
                    nw = (unsigned)PL_MIN_W;
                if (nh < (unsigned)PL_MIN_H)
                    nh = (unsigned)PL_MIN_H;
                if (ev.width > 0u && ev.height > 0u)
                    (void)meteorit_window_set_rect(g_win, ev.x, ev.y, nw, nh);
                (void)pl_sync_surface();
                g_redraw = 1;
            } else {
                pl_event(&ev);
            }
        }
        pl_reap_children();
        pl_poll_progress();
        if (g_redraw) {
            (void)pl_sync_surface();
            mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
            mw_ctx_draw(&g_ctx, &g_cv);
            (void)meteorit_window_present(g_win, g_frame++);
            g_redraw = 0;
        }
        if (!got)
            delta_sleep_idle(16);
    }

    pl_audio_teardown();
    delta_serial_print("METEORIT-PLAYER: QUIT\n");
    mw_ctx_free_images(&g_ctx);
    if (g_font)
        dglFontFree(g_font);
    if (g_dgl)
        dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
