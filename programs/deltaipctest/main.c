/* deltaipctest — проверка DeltaIPC (1.6.2): протокол, сериализация,
 * D-Bus адаптер и транспорт поверх message queues/shared memory. */

#include "libdelta.h"
#include "deltaipc.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int fails;

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
}

static int bytes_eq(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void fill_pattern(uint8_t *buf, uint32_t n, uint32_t seed)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        buf[i] = (uint8_t)(seed + i * 7u + (i >> 3));
}

static void test_serialization(void)
{
    uint8_t buf[128];
    dip_writer_t w;
    dip_reader_t r;
    uint32_t u32 = 0, blen = 0, rem = 0;
    int32_t i32 = 0;
    int b = 0;
    char s[16];
    uint8_t tmp8 = 0;
    const uint8_t *slice = 0;
    uint32_t slen = 0;

    dip_writer_init(&w, buf, sizeof(buf));
    check(dip_put_u8(&w, 0x7Au) == 0, "serial u8");
    check(dip_put_u16(&w, 0x1234u) == 0, "serial u16");
    check(dip_put_u32(&w, 0x11223344u) == 0, "serial u32");
    check(dip_put_i32(&w, -12345) == 0, "serial i32");
    check(dip_put_bool(&w, 1) == 0, "serial bool");
    check(dip_put_str(&w, "delta") == 0, "serial str");
    check(dip_put_bytes(&w, "xy", 2) == 0, "serial bytes");
    blen = dip_writer_len(&w);
    check(dip_writer_ok(&w), "serial writer ok");

    dip_reader_init(&r, buf, blen);
    {
        uint8_t u8 = 0;
        uint16_t u16 = 0;
        check(dip_get_u8(&r, &u8) == 0 && u8 == 0x7Au, "deserial u8");
        check(dip_get_u16(&r, &u16) == 0 && u16 == 0x1234u, "deserial u16");
    }
    check(dip_get_u32(&r, &u32) == 0 && u32 == 0x11223344u, "deserial u32");
    check(dip_get_i32(&r, &i32) == 0 && i32 == -12345, "deserial i32");
    check(dip_get_bool(&r, &b) == 0 && b == 1, "deserial bool");
    check(dip_get_str(&r, s, sizeof(s)) == 0 && str_eq(s, "delta"),
          "deserial str");
    check(dip_get_slice(&r, &slice, &slen) == 0 && slen == 2 &&
          bytes_eq(slice, (const uint8_t *)"xy", 2), "deserial bytes");
    rem = dip_reader_remaining(&r);
    check(rem == 0, "deserial consumed");
    check(dip_get_u8(&r, &tmp8) == -1, "deserial eof");

    dip_reader_init(&r, buf, 3);
    check(dip_get_u32(&r, &u32) == -1, "deserial truncated");
    dip_writer_init(&w, buf, 3);
    check(dip_put_u32(&w, 1) == -1 && !dip_writer_ok(&w), "serial overflow");
}

static void test_protocol(void)
{
    uint8_t buf[64];
    uint8_t body[4] = {1, 2, 3, 4};
    uint8_t big[49];
    uint32_t out_len = 0, blen = 0;
    dip_frame_t f, g;
    dip_shm_desc_t desc, got;
    const uint8_t *bp = 0;

    fill_pattern(big, sizeof(big), 9);
    check(dip_frame_init(&f, DIP_MSG_CALL, 5, 9) == 0, "frame init");
    f.body_len = 4;
    check(dip_pack_inline(&f, body, 4, buf, sizeof(buf), &out_len) == 0 &&
          out_len == DIP_HEADER_SIZE + 4, "pack inline");
    check(dip_unpack_inline(buf, out_len, &g, &bp, &blen) == 0 &&
          g.type == DIP_MSG_CALL && g.serial == 5 && g.name == 9 &&
          blen == 4 && bytes_eq(bp, body, 4), "unpack inline");

    buf[0] = 'X';
    check(dip_decode_header(buf, out_len, &g) == -1, "bad magic");
    buf[0] = 'D';
    buf[4] = 2;
    check(dip_decode_header(buf, out_len, &g) == -1, "bad version");
    buf[4] = 1;

    f.body_len = 49;
    check(dip_pack_inline(&f, big, 49, buf, sizeof(buf), &out_len) == -1,
          "inline >48 rejected");
    check(dip_pack_inline(&f, big, 49, buf, DIP_INLINE_MAX + DIP_HEADER_SIZE,
                          &out_len) == -1, "inline >48 rejected 2");

    desc.id = 7;
    desc.offset = 0;
    desc.length = 123;
    check(dip_pack_shm(&f, &desc, buf, sizeof(buf), &out_len) == 0 &&
          out_len == DIP_HEADER_SIZE + 12, "pack shm");
    check(dip_unpack_shm(buf, out_len, &g, &got) == 0 &&
          (g.flags & DIP_FLAG_SHM) && g.body_len == 123 &&
          got.id == 7 && got.length == 123, "unpack shm");
    desc.offset = 4;
    check(dip_pack_shm(&f, &desc, buf, sizeof(buf), &out_len) == -1,
          "shm offset rejected");
}

static void test_inline_mq(void)
{
    int mq = delta_mq_create(0x162);
    uint8_t body[64];
    uint8_t rbody[64];
    uint32_t blen, rlen = 0;
    dip_writer_t w;
    dip_reader_t r;
    dip_frame_t f, rf;
    uint32_t u32 = 0;
    char s[16];

    check(mq > 0, "inline mq create");
    if (mq <= 0)
        return;
    dip_writer_init(&w, body, sizeof(body));
    check(dip_put_u32(&w, 0xDEADBEEFu) == 0, "inline put u32");
    check(dip_put_str(&w, "ping") == 0, "inline put str");
    blen = dip_writer_len(&w);
    check(dip_frame_init(&f, DIP_MSG_CALL, 7, 9) == 0, "inline frame init");
    check(dip_send(mq, &f, body, blen) == 0, "inline send");

    check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == 0, "inline recv");
    check(rf.type == DIP_MSG_CALL && rf.serial == 7 && rf.name == 9 &&
          !(rf.flags & DIP_FLAG_SHM) && rlen == blen &&
          bytes_eq(rbody, body, blen), "inline header/body");
    dip_reader_init(&r, rbody, rlen);
    check(dip_get_u32(&r, &u32) == 0 && u32 == 0xDEADBEEFu, "inline decode u32");
    check(dip_get_str(&r, s, sizeof(s)) == 0 && str_eq(s, "ping"),
          "inline decode str");
    check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == -1, "inline empty");

    f.version = 2;
    check(dip_send(mq, &f, body, blen) == -1, "inline bad version");
    (void)delta_mq_destroy(mq);
}

static void test_shm_mq(void)
{
    int mq = delta_mq_create(0x163);
    uint8_t body[256];
    uint8_t rbody[256];
    uint8_t small[8];
    uint32_t rlen = 0;
    dip_frame_t f, rf;

    check(mq > 0, "shm mq create");
    if (mq <= 0)
        return;
    fill_pattern(body, sizeof(body), 3);
    check(dip_frame_init(&f, DIP_MSG_SIGNAL, 33, 5) == 0, "shm frame init");
    check(dip_send(mq, &f, body, sizeof(body)) == 0, "shm send");
    check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == 0, "shm recv");
    check((rf.flags & DIP_FLAG_SHM) && rf.body_len == sizeof(body) &&
          rf.serial == 33 && rlen == sizeof(body) &&
          bytes_eq(rbody, body, rlen), "shm body/header");
    check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == -1, "shm empty");

    fill_pattern(small, sizeof(small), 7);
    check(dip_send(mq, &f, small, sizeof(small)) == 0, "small after shm");
    check(dip_recv(mq, &rf, rbody, 4, &rlen) == -1, "small cap rejected");
    check(dip_send(mq, &f, small, sizeof(small)) == 0, "small again");
    check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == 0 &&
          rlen == sizeof(small) && bytes_eq(rbody, small, rlen),
          "small recv after cap error");

    check(dip_send(mq, &f, body, 65536u) == -1, "oversize body rejected");
    (void)delta_mq_destroy(mq);
}

static void test_names_dbus(void)
{
    dip_name_table_t nt;
    dip_name_table_t full;
    int id, i;
    dip_dbus_message_t msg, out;
    dip_frame_t f, rf;
    uint8_t args[64];
    uint8_t body[256];
    uint8_t rbody[256];
    uint32_t args_len, body_len = 0, rlen = 0;
    dip_writer_t aw;
    dip_reader_t ar;
    int mq;
    uint8_t types[4] = {DIP_MSG_CALL, DIP_MSG_RETURN,
                        DIP_MSG_SIGNAL, DIP_MSG_ERROR};
    uint32_t t;

    dip_names_init(&nt);
    id = dip_names_register(&nt, "org.deltaos.Demo");
    check(id > 0, "names register");
    check(dip_names_register(&nt, "org.deltaos.Demo") == id, "names duplicate");
    check(dip_names_lookup(&nt, "org.deltaos.Demo") == id, "names lookup");
    check(dip_names_lookup(&nt, "org.deltaos.Missing") == -1,
          "names lookup missing");
    check(str_eq(dip_names_name(&nt, (uint16_t)id), "org.deltaos.Demo"),
          "names name");
    check(dip_names_register(&nt, "") == -1, "names empty rejected");

    dip_names_init(&full);
    for (i = 0; i < DIP_NAME_TABLE_MAX; i++) {
        char nm[3];
        nm[0] = 'n';
        nm[1] = (char)('a' + i);
        nm[2] = '\0';
        check(dip_names_register(&full, nm) > 0, "names fill");
    }
    check(dip_names_register(&full, "overflow") == -1, "names overflow");

    dip_writer_init(&aw, args, sizeof(args));
    check(dip_put_u32(&aw, 0xCAFEBABEu) == 0 &&
          dip_put_str(&aw, "hello") == 0, "dbus args");
    args_len = dip_writer_len(&aw);

    check(dip_dbus_message_init(&msg, DIP_MSG_CALL, (uint16_t)id, 100,
                                "/org/deltaos/Demo", "org.deltaos.Demo",
                                "Echo") == 0, "dbus msg init");
    msg.args = args;
    msg.args_len = args_len;
    check(dip_dbus_encode(&msg, &f, body, sizeof(body), &body_len) == 0,
          "dbus encode call");
    check(f.type == DIP_MSG_CALL && f.serial == 100 &&
          f.name == (uint16_t)id && body_len == f.body_len,
          "dbus frame fields");

    mq = delta_mq_create(0x165);
    check(mq > 0, "dbus mq create");
    if (mq > 0) {
        check(dip_send(mq, &f, body, body_len) == 0, "dbus send call");
        check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == 0,
              "dbus recv call");
        check(dip_dbus_decode(&rf, rbody, rlen, &out) == 0, "dbus decode call");
        check(out.type == DIP_MSG_CALL && out.serial == 100 &&
              out.destination == (uint16_t)id &&
              str_eq(out.path, "/org/deltaos/Demo") &&
              str_eq(out.interface, "org.deltaos.Demo") &&
              str_eq(out.member, "Echo") && out.args_len == args_len &&
              bytes_eq(out.args, args, args_len), "dbus fields/args");
        dip_reader_init(&ar, out.args, out.args_len);
        {
            uint32_t val = 0;
            char s[16];
            check(dip_get_u32(&ar, &val) == 0 && val == 0xCAFEBABEu,
                  "dbus arg u32");
            check(dip_get_str(&ar, s, sizeof(s)) == 0 && str_eq(s, "hello"),
                  "dbus arg str");
        }
        (void)delta_mq_destroy(mq);
    }

    for (t = 0; t < 4; t++) {
        dip_dbus_message_t m2, o2;
        dip_frame_t f2;
        uint8_t b2[256];
        uint32_t bl2 = 0;
        check(dip_dbus_message_init(&m2, types[t], (uint16_t)(t + 1u),
                                    200u + t,
                                    "/p", "i.f", "M") == 0,
              "dbus loop init");
        m2.args = 0;
        m2.args_len = 0;
        check(dip_dbus_encode(&m2, &f2, b2, sizeof(b2), &bl2) == 0,
              "dbus loop encode");
        check(dip_dbus_decode(&f2, b2, bl2, &o2) == 0, "dbus loop decode");
        check(o2.type == types[t] && o2.serial == 200u + t &&
              o2.destination == (uint16_t)(t + 1u) &&
              str_eq(o2.path, "/p") && str_eq(o2.interface, "i.f") &&
              str_eq(o2.member, "M") && o2.args_len == 0,
              "dbus loop fields");
    }
    check(dip_dbus_encode(&msg, &f, body, 4, &body_len) == -1,
          "dbus encode short buffer");
    check(dip_dbus_decode(&f, body, (uint32_t)f.body_len - 1u, &out) == -1,
          "dbus decode truncated");
}

static int test_cross_process(void)
{
    int mq = delta_mq_create(0x164);
    int pid, st = 0, r;
    uint8_t bigargs[180];
    uint8_t body[512];
    uint8_t rbody[512];
    uint32_t body_len = 0, rlen = 0;
    dip_frame_t f, rf;
    dip_dbus_message_t msg, out, ret;
    dip_name_table_t nt;
    int id;

    check(mq > 0, "cross mq create");
    if (mq <= 0)
        return 0;
    fill_pattern(bigargs, sizeof(bigargs), 11);
    dip_names_init(&nt);
    id = dip_names_register(&nt, "org.deltaos.Remote");
    check(id > 0, "cross name");
    check(dip_dbus_message_init(&msg, DIP_MSG_CALL, (uint16_t)id, 555,
                                "/org/deltaos/Remote", "org.deltaos.Remote",
                                "Send") == 0, "cross msg init");
    msg.args = bigargs;
    msg.args_len = sizeof(bigargs);
    check(dip_dbus_encode(&msg, &f, body, sizeof(body), &body_len) == 0 &&
          body_len > DIP_INLINE_MAX, "cross encode large");

    pid = delta_fork();
    if (pid == 0) {
        if (dip_send(mq, &f, body, body_len) != 0)
            delta_posix_exit(2);
        delta_posix_exit(0);
    }
    check(pid > 0, "cross fork");
    r = delta_wait(pid, &st);
    check(r == pid && st == 0, "cross child status");
    check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == 0, "cross recv");
    check(rlen == body_len && bytes_eq(rbody, body, body_len), "cross body");
    check(dip_dbus_decode(&rf, rbody, rlen, &out) == 0, "cross dbus decode");
    check(out.type == DIP_MSG_CALL && out.serial == 555 &&
          out.destination == (uint16_t)id &&
          str_eq(out.member, "Send") && out.args_len == sizeof(bigargs) &&
          bytes_eq(out.args, bigargs, sizeof(bigargs)), "cross dbus fields");

    check(dip_dbus_message_init(&ret, DIP_MSG_RETURN, 0, 555,
                                "/org/deltaos/Remote", "org.deltaos.Remote",
                                "Send") == 0, "cross return init");
    {
        uint8_t ra[4];
        dip_writer_t rw;
        dip_writer_init(&rw, ra, sizeof(ra));
        check(dip_put_u32(&rw, 99) == 0, "cross return arg");
        ret.args = ra;
        ret.args_len = dip_writer_len(&rw);
        body_len = 0;
        check(dip_dbus_encode(&ret, &f, body, sizeof(body), &body_len) == 0,
              "cross return encode");
        check(dip_send(mq, &f, body, body_len) == 0, "cross return send");
        check(dip_recv(mq, &rf, rbody, sizeof(rbody), &rlen) == 0,
              "cross return recv");
        check(dip_dbus_decode(&rf, rbody, rlen, &out) == 0 &&
              out.type == DIP_MSG_RETURN && out.serial == 555 &&
              out.args_len == 4, "cross return decode");
    }
    (void)delta_mq_destroy(mq);
    return 0;
}

int delta_main(unsigned drive)
{
    (void)drive;
    test_serialization();
    test_protocol();
    test_inline_mq();
    test_shm_mq();
    test_names_dbus();
    if (test_cross_process() != 0)
        fails++;
    if (fails) {
        say("DELTAIPC TEST: FAIL\n");
        return 1;
    }
    say("DELTAIPC TEST: PASS serial=1 protocol=1 inline=1 shm=1 dbus=4 cross=1\n");
    return 0;
}
