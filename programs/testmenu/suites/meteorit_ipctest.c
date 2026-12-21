/* meteorit_ipctest — QEMU-проверка этапа 2: сервисный реестр,
 * control-plane org.deltaos.Display/Meteorit/Kernel, ACL, fast-path
 * сообщения, очередь коммитов и SurfaceLost при завершении клиента. */

#include "libdelta.h"
#include "meteorit_bus.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int fails;

static int str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
    return ok;
}

static void put4(uint8_t *buf, uint32_t *len, uint32_t a, uint32_t b,
                 uint32_t c, uint32_t d, int count)
{
    dip_writer_t w;
    dip_writer_init(&w, buf, 64);
    (void)dip_put_u32(&w, a);
    if (count >= 2) (void)dip_put_u32(&w, b);
    if (count >= 3) (void)dip_put_u32(&w, c);
    if (count >= 4) (void)dip_put_u32(&w, d);
    *len = dip_writer_len(&w);
}

static int test_display_and_surface(void)
{
    mbus_bus_t bus;
    mbus_reply_t rep;
    dip_reader_t r;
    dip_dbus_message_t sig;
    uint8_t args[128];
    uint8_t sargs[64];
    uint8_t payload[256];
    uint32_t alen = 0, slen = 0, plen = 0;
    uint32_t u1 = 0, u2 = 0, u3 = 0, u4 = 0;
    int32_t st = 0;
    char name[32];
    mbus_mem_attach_t ma;
    mbus_surf_commit_t sc;
    uint32_t sid = 0, sgen = 0;
    int pid = delta_getpid();

    mbus_init(&bus);
    check(mbus_service_owner(&bus, MBUS_SERVICE_DISPLAY) == 0,
          "service registry initialized");
    check(mbus_set_service_owner(&bus, MBUS_SERVICE_DISPLAY, 1) == 0 &&
          mbus_set_service_owner(&bus, MBUS_SERVICE_METEORIT, 1) == 0 &&
          mbus_set_service_owner(&bus, MBUS_SERVICE_KERNEL, 0) == 0,
          "service owners");
    check(mbus_acl_grant(&bus, MBUS_SERVICE_DISPLAY, pid,
                         MBUS_RIGHT_READ | MBUS_RIGHT_CONTROL) == 0 &&
          mbus_acl_grant(&bus, MBUS_SERVICE_METEORIT, pid,
                         MBUS_RIGHT_WRITE) == 0 &&
          mbus_acl_grant(&bus, MBUS_SERVICE_KERNEL, pid,
                         MBUS_RIGHT_WRITE) == 0, "acl grants");
    put4(args, &alen, 800, 600, 60, 0, 4);
    check(mbus_client_call(&bus, 9999, MBUS_SERVICE_DISPLAY,
                           "SetResolution", args, alen, &rep) == 0 &&
          rep.status == MBUS_ERR_DENIED, "foreign SetResolution denied");
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_DISPLAY,
                           "SetResolution", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "Display.SetResolution");
    dip_reader_init(&r, rep.args, rep.args_len);
    check(dip_get_i32(&r, &st) == 0 && st == MBUS_OK &&
          dip_get_u32(&r, &u1) == 0 && u1 == bus.mode_id,
          "SetResolution reply status/mode_id");
    check(mbus_pop_signal(&bus, &sig, sargs, sizeof(sargs), &slen) == 1 &&
          str_eq(sig.interface, MBUS_SERVICE_DISPLAY) &&
          str_eq(sig.member, "OutputChanged"),
          "OutputChanged signal");
    dip_reader_init(&r, sargs, slen);
    check(dip_get_u32(&r, &u1) == 0 && u1 == 800 &&
          dip_get_u32(&r, &u2) == 0 && u2 == 600,
          "OutputChanged args");
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_DISPLAY,
                           "GetOutputs", 0, 0, &rep) == 0 &&
          rep.status == MBUS_OK, "Display.GetOutputs");
    dip_reader_init(&r, rep.args, rep.args_len);
    check(dip_get_i32(&r, &st) == 0 &&
          dip_get_u32(&r, &u1) == 0 && u1 == 1u &&
          dip_get_str(&r, name, sizeof(name)) == 0 &&
          str_eq(name, "card0") &&
          dip_get_u32(&r, &u2) == 0 && u2 == 800 &&
          dip_get_u32(&r, &u3) == 0 && u3 == 600 &&
          dip_get_u32(&r, &u4) == 0 && u4 == 3200,
          "GetOutputs payload");
    put4(args, &alen, 0, 0, 0, 0, 1);
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_DISPLAY,
                           "Dpms", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK && bus.dpms_on == 0, "Display.Dpms");

    put4(args, &alen, 320, 200, 1, 0, 3);
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_METEORIT,
                           "CreateSurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "Meteorit.CreateSurface");
    dip_reader_init(&r, rep.args, rep.args_len);
    check(dip_get_i32(&r, &st) == 0 && dip_get_u32(&r, &sid) == 0 &&
          dip_get_u32(&r, &sgen) == 0 && sgen == bus.generation &&
          dip_get_u32(&r, &u1) == 0 && u1 == sid,
          "CreateSurface reply");
    check(sid != 0 && mbus_surface_info(&bus, sid, &(mbus_surface_t){0}) == 1,
          "surface stored");

    memset(&ma, 0, sizeof(ma));
    ma.mem_id = 5; ma.size = 320u * 200u * 4u; ma.pitch = 320u * 4u;
    ma.format = 1; ma.domain_mask = 1; ma.surface_id = sid;
    check(mbus_encode_mem_attach(&ma, payload, sizeof(payload), &plen) == 0 &&
          mbus_handle_fast(&bus, pid, MBUS_MSG_MEM_ATTACH, payload, plen,
                           &rep) == 0 && rep.status == MBUS_OK,
          "MSG_MEM_ATTACH");
    memset(&sc, 0, sizeof(sc));
    sc.surface_id = sid; sc.commit_seq = 1; sc.acquire_fence_id = 1;
    sc.damage_count = 1; sc.damage[0].w = 320; sc.damage[0].h = 200;
    check(mbus_encode_surf_commit(&sc, payload, sizeof(payload), &plen) == 0 &&
          mbus_handle_fast(&bus, pid, MBUS_MSG_SURF_COMMIT, payload, plen,
                           &rep) == 0 && rep.status == MBUS_OK &&
          mbus_commit_queue_count(&bus) == 1, "MSG_SURF_COMMIT queued");
    put4(args, &alen, sid, 0, 0, 0, 1);
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_METEORIT,
                           "RequestFocus", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK && bus.focus_surface == sid,
          "Meteorit.RequestFocus");
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_METEORIT,
                           "DestroySurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK &&
          mbus_surface_info(&bus, sid, &(mbus_surface_t){0}) == 0,
          "Meteorit.DestroySurface");

    check(mbus_acl_grant(&bus, MBUS_SERVICE_KERNEL, pid,
                         MBUS_RIGHT_WRITE) == 0, "kernel acl");
    {
        dip_writer_t w;
        dip_writer_init(&w, args, sizeof(args));
        (void)dip_put_str(&w, "qemu-vga");
        (void)dip_put_u32(&w, 1);
        (void)dip_put_u32(&w, bus.generation);
        alen = dip_writer_len(&w);
    }
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_KERNEL,
                           "DriverEvent", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "Kernel.DriverEvent");
    check(mbus_pop_signal(&bus, &sig, sargs, sizeof(sargs), &slen) == 1 &&
          str_eq(sig.interface, MBUS_SERVICE_KERNEL) &&
          str_eq(sig.member, "DriverEvent"), "DriverEvent signal");
    return 0;
}

static int test_surface_lost_and_generation(void)
{
    mbus_bus_t bus;
    mbus_reply_t rep;
    dip_reader_t r;
    dip_dbus_message_t sig;
    uint8_t args[64];
    uint8_t sargs[64];
    uint32_t alen = 0, slen = 0;
    uint32_t u1 = 0, u2 = 0, u3 = 0;
    int32_t st = 0;
    int pid = delta_getpid();
    int child = delta_fork();
    int wait_status = 0;
    uint32_t sid = 0;

    if (child == 0) {
        delta_sleep(150);
        delta_posix_exit(0);
    }
    if (child < 0)
        return check(0, "fork for SurfaceLost client");

    mbus_init(&bus);
    (void)mbus_set_service_owner(&bus, MBUS_SERVICE_METEORIT, 1);
    check(mbus_acl_grant(&bus, MBUS_SERVICE_METEORIT, child,
                         MBUS_RIGHT_WRITE) == 0,
          "grant acl to child client");
    put4(args, &alen, 640, 480, 1, 0, 3);
    check(mbus_client_call(&bus, child, MBUS_SERVICE_METEORIT,
                           "CreateSurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "child CreateSurface");
    dip_reader_init(&r, rep.args, rep.args_len);
    check(dip_get_i32(&r, &st) == 0 && dip_get_u32(&r, &sid) == 0 &&
          sid != 0, "child surface id");
    {
        mbus_surf_commit_t sc;
        memset(&sc, 0, sizeof(sc));
        sc.surface_id = sid;
        sc.commit_seq = 1;
        sc.damage_count = 1;
        sc.damage[0].w = 10; sc.damage[0].h = 10;
        check(mbus_surface_commit(&bus, child, &sc, &st) == MBUS_OK,
              "child commit");
    }
    check(delta_wait(child, &wait_status) == child, "wait killed/ended client");
    check(mbus_process_exit(&bus, child) == 1, "SurfaceLost cleanup on exit");
    check(mbus_surface_info(&bus, sid, &(mbus_surface_t){0}) == 0 &&
          mbus_commit_queue_count(&bus) == 0, "surface and commits removed");
    check(mbus_pop_signal(&bus, &sig, sargs, sizeof(sargs), &slen) == 1 &&
          str_eq(sig.interface, MBUS_SERVICE_METEORIT) &&
          str_eq(sig.member, "SurfaceLost"),
          "SurfaceLost signal emitted");
    dip_reader_init(&r, sargs, slen);
    check(dip_get_u32(&r, &u1) == 0 && u1 == sid &&
          dip_get_u32(&r, &u2) == 0 && u2 == (uint32_t)child &&
          dip_get_u32(&r, &u3) == 0 && u3 == 1u, "SurfaceLost args");

    /* generation / ERR_STALE_GEN */
    (void)mbus_set_service_owner(&bus, MBUS_SERVICE_METEORIT, 1);
    check(mbus_acl_grant(&bus, MBUS_SERVICE_METEORIT, pid,
                         MBUS_RIGHT_WRITE) == 0, "grant pid acl");
    put4(args, &alen, 320, 200, 1, 0, 3);
    check(mbus_client_call(&bus, pid, MBUS_SERVICE_METEORIT,
                           "CreateSurface", args, alen, &rep) == 0 &&
          rep.status == MBUS_OK, "create surface before generation");
    dip_reader_init(&r, rep.args, rep.args_len);
    check(dip_get_i32(&r, &st) == 0 && dip_get_u32(&r, &sid) == 0,
          "surface id before generation");
    mbus_advance_generation(&bus);
    {
        mbus_surf_commit_t sc;
        memset(&sc, 0, sizeof(sc));
        sc.surface_id = sid;
        sc.commit_seq = 1;
        sc.damage_count = 1;
        check(mbus_surface_commit(&bus, pid, &sc, &st) == MBUS_ERR_STALE_GEN,
              "commit returns ERR_STALE_GEN");
    }
    return 0;
}

int delta_main(unsigned drive)
{
    (void)drive;
    (void)test_display_and_surface();
    (void)test_surface_lost_and_generation();
    if (fails) {
        say("METEORIT-IPC TEST: FAIL\n");
        return 1;
    }
    say("METEORIT-IPC TEST: PASS services=4 control=6 fast=2 acl=1 gen=1 surface_lost=1\n");
    return 0;
}
