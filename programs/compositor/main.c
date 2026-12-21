/* programs/compositor/main.c — пользовательский композитор DeltaOS
 * (TODO 4.3): читает системный дескриптор /system/services/compositor/compositor.dsys,
 * поднимает Wayland-сервер с DRM/WM backend-ом, инициализирует
 * маршрутизацию ввода (dinput: keymap, IME, multi-seat) и опрашивает
 * evdev-устройства /dev/input/event*. По умолчанию выполняет
 * инициализацию и завершается (режим проверки), `serve` — бесконечный
 * цикл обслуживания, `driver` — загрузка/выгрузка compositor.drv. */

#include "libdelta.h"
#include "deltaway.h"
#include "dinput.h"
#include "dsys.h"

#define COMP_DSYS_PATH "/system/services/compositor/compositor.dsys"
#define COMP_ELF_PATH  "/system/services/compositor/compositor.elf"
#define COMP_DRV_PATH  "/system/services/compositor/compositor.drv"
#define COMP_DSYS_CAP  1024u

static char g_dsys_buf[COMP_DSYS_CAP];

static void comp_say(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}

static void comp_say_uint(unsigned v)
{
    char buf[12];
    unsigned n = 0, i;

    if (v == 0) {
        comp_say("0");
        return;
    }
    while (v && n + 1 < sizeof(buf)) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n / 2; i++) {
        char t = buf[i];
        buf[i] = buf[n - 1 - i];
        buf[n - 1 - i] = t;
    }
    buf[n] = '\0';
    comp_say(buf);
}

static unsigned comp_arg_has(const char *args, const char *needle)
{
    unsigned i, j;

    if (!args || !needle || !needle[0])
        return 0;
    for (i = 0; args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
    }
    return 0;
}

typedef struct comp_state {
    unsigned events;
    unsigned text_events;
    unsigned seat_events[DINPUT_MAX_SEATS];
} comp_state_t;

static void comp_sink(void *ctx, const dinput_routed_event_t *ev)
{
    comp_state_t *st = (comp_state_t *)ctx;

    if (!st || !ev)
        return;
    st->events++;
    if (ev->kind == DINPUT_ROUTE_TEXT)
        st->text_events++;
    if (ev->seat < DINPUT_MAX_SEATS)
        st->seat_events[ev->seat]++;
    if (ev->kind == DINPUT_ROUTE_TEXT) {
        char utf8[4];
        unsigned n = dinput_utf8_encode(ev->codepoint, utf8);
        unsigned i;
        char one[2] = { 0, 0 };
        comp_say("COMPOSITOR TEXT: ");
        for (i = 0; i < n; i++) {
            one[0] = utf8[i];
            delta_serial_print(one);
        }
        comp_say("\n");
    }
}

static int comp_load_dsys(dsys_manifest_t *out)
{
    unsigned len = 0;

    if (!fs_file_read(COMP_DSYS_PATH, g_dsys_buf, COMP_DSYS_CAP, &len) ||
        len == 0)
        return -1;
    return dsys_parse(g_dsys_buf, len, out);
}

static int comp_try_driver(void)
{
    unsigned id;
    int pid;
    struct sys_userdrv_info ui;
    unsigned i;

    id = (unsigned)delta_userdrv_register("compositor", "1.0.0",
                                          COMP_DRV_PATH, USRDRV_ABI_VERSION, 0);
    if (id == 0 || id == (unsigned)-1)
        return -1;
    pid = delta_userdrv_load("compositor", 0);
    if (pid <= 0)
        return -1;
    for (i = 0; i < 1000u; i++) {
        if (delta_userdrv_info("compositor", &ui) &&
            ui.state == USRDRV_STATE_RUNNING)
            break;
        delta_yield();
    }
    if (!delta_userdrv_info("compositor", &ui) ||
        ui.state != USRDRV_STATE_RUNNING)
        return -1;
    comp_say("COMPOSITOR DRIVER: state=RUNNING pid=");
    comp_say_uint((unsigned)ui.pid);
    comp_say("\n");
    (void)delta_userdrv_unload("compositor");
    for (i = 0; i < 1000u; i++) {
        delta_yield();
        if (delta_userdrv_info("compositor", &ui) &&
            ui.state == USRDRV_STATE_STOPPED)
            break;
    }
    comp_say("COMPOSITOR DRIVER: unload=0\n");
    return 0;
}

static void comp_poll_devices(dinput_router_t *router, comp_state_t *st)
{
    int count = delta_input_dev_count();
    int i;
    struct sys_input_event ev[8];

    for (i = 0; i < count; i++) {
        struct sys_input_dev_info di;
        int n, k;

        if (!delta_input_dev_info((unsigned)i, &di))
            continue;
        if (di.seat != 0u)
            (void)dinput_router_add_seat(router, di.seat);
        (void)dinput_router_assign(router, (unsigned)i, di.seat);
        n = delta_input_read((unsigned)i, ev, 8u);
        for (k = 0; k < n; k++)
            (void)dinput_router_event(router, (unsigned)i, &ev[k]);
    }
    (void)st;
}

int delta_main(unsigned drive)
{
    char args[128];
    dsys_manifest_t man;
    wl_server_t srv;
    wl_drm_backend_t backend;
    dinput_router_t router;
    comp_state_t st;
    int dsys_ok, drm_ok = 0, files_ok;
    uint32_t fsize = 0;
    int is_dir = 0;
    int dev_count;
    int serve;

    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    serve = (int)comp_arg_has(args, "serve");

    dsys_ok = comp_load_dsys(&man) == 0;
    files_ok = fs_stat(COMP_ELF_PATH, &fsize, &is_dir) && !is_dir &&
               fs_stat(COMP_DRV_PATH, &fsize, &is_dir) && !is_dir;
    if (dsys_ok) {
        comp_say("COMPOSITOR: dsys name=");
        comp_say(man.name);
        comp_say(" ver=");
        comp_say(man.version);
        comp_say(" elf=");
        comp_say(man.elf);
        comp_say(" drv=");
        comp_say(man.binary);
        comp_say(" abi=");
        comp_say_uint(man.abi);
        comp_say("\n");
    } else {
        comp_say("COMPOSITOR: dsys parse failed\n");
    }

    if (wl_drm_backend_init(&backend, &srv) == 0)
        drm_ok = 1;

    dinput_router_init(&router, comp_sink, &st);
    {
        unsigned z;
        for (z = 0; z < sizeof(st); z++)
            ((uint8_t *)&st)[z] = 0;
    }
    (void)dinput_router_set_focus(&router, 0u, 1);
    dev_count = delta_input_dev_count();
    comp_poll_devices(&router, &st);

    comp_say("COMPOSITOR READY dsys=");
    comp_say_uint((unsigned)dsys_ok);
    comp_say(" drm=");
    comp_say_uint((unsigned)drm_ok);
    comp_say(" files=");
    comp_say_uint((unsigned)files_ok);
    comp_say(" devices=");
    comp_say_uint((unsigned)(dev_count < 0 ? 0 : dev_count));
    comp_say(" seats=");
    comp_say_uint(router.seat_count);
    comp_say(" events=");
    comp_say_uint(st.events);
    comp_say(" text=");
    comp_say_uint(st.text_events);
    comp_say("\n");

    if (comp_arg_has(args, "driver")) {
        if (comp_try_driver() != 0)
            comp_say("COMPOSITOR DRIVER: failed\n");
    }

    if (serve) {
        for (;;) {
            comp_poll_devices(&router, &st);
            delta_sleep(20);
            delta_yield();
        }
    }
    return (dsys_ok && drm_ok && files_ok) ? 0 : 1;
}
