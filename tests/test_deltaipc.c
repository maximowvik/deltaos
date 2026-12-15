/* tests/test_deltaipc.c — host-тест DeltaIPC (1.6.2). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "deltaipc.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int test_serialization(void)
{
    uint8_t buf[128];
    dip_writer_t w;
    dip_reader_t r;
    uint32_t len;
    uint32_t u32 = 0;
    uint16_t u16 = 0;
    uint8_t u8 = 0;
    int32_t i32 = 0;
    int b = 0;
    char s[16];
    const uint8_t *slice = 0;
    uint32_t slen = 0;

    dip_writer_init(&w, buf, sizeof(buf));
    CHECK(dip_writer_ok(&w), "writer init ok");
    CHECK(dip_put_u8(&w, 0xA5) == 0, "put u8");
    CHECK(dip_put_u16(&w, 0xBEEF) == 0, "put u16");
    CHECK(dip_put_u32(&w, 0x12345678u) == 0, "put u32");
    CHECK(dip_put_i32(&w, -42) == 0, "put i32");
    CHECK(dip_put_bool(&w, 1) == 0, "put bool");
    CHECK(dip_put_str(&w, "deltaipc") == 0, "put str");
    CHECK(dip_put_bytes(&w, "AB", 2) == 0, "put bytes");
    len = dip_writer_len(&w);

    dip_reader_init(&r, buf, len);
    CHECK(dip_get_u8(&r, &u8) == 0 && u8 == 0xA5, "get u8");
    CHECK(dip_get_u16(&r, &u16) == 0 && u16 == 0xBEEF, "get u16");
    CHECK(dip_get_u32(&r, &u32) == 0 && u32 == 0x12345678u, "get u32");
    CHECK(dip_get_i32(&r, &i32) == 0 && i32 == -42, "get i32");
    CHECK(dip_get_bool(&r, &b) == 0 && b == 1, "get bool");
    CHECK(dip_get_str(&r, s, sizeof(s)) == 0 &&
          strcmp(s, "deltaipc") == 0, "get str");
    CHECK(dip_get_slice(&r, &slice, &slen) == 0 && slen == 2 &&
          memcmp(slice, "AB", 2) == 0, "get bytes");
    CHECK(dip_reader_remaining(&r) == 0, "reader consumed");
    CHECK(dip_get_u8(&r, &u8) == -1, "reader eof");

    dip_reader_init(&r, buf, 3);
    CHECK(dip_get_u32(&r, &u32) == -1, "truncated reader");
    dip_writer_init(&w, buf, 3);
    CHECK(dip_put_u32(&w, 1) == -1 && !dip_writer_ok(&w),
          "writer overflow sticky");
    CHECK(dip_put_u8(&w, 1) == -1, "writer remains failed");

    dip_writer_init(&w, buf, sizeof(buf));
    CHECK(dip_put_bool(&w, 0) == 0, "put bool false");
    dip_reader_init(&r, buf, 1);
    CHECK(dip_get_bool(&r, &b) == 0 && b == 0, "get bool false");
    buf[0] = 2;
    dip_reader_init(&r, buf, 1);
    CHECK(dip_get_bool(&r, &b) == -1, "get bool invalid");

    dip_writer_init(&w, buf, sizeof(buf));
    CHECK(dip_put_str(&w, "hello") == 0, "put str cap");
    dip_reader_init(&r, buf, dip_writer_len(&w));
    CHECK(dip_get_str(&r, s, 4) == -1, "get str small cap");
    CHECK(dip_put_str(&w, 0) == -1, "put str null");
    return 0;
}

static int test_protocol(void)
{
    uint8_t buf[64];
    uint8_t body[4] = {9, 8, 7, 6};
    uint8_t big[49];
    uint32_t out_len = 0, blen = 0;
    dip_frame_t f, g;
    dip_shm_desc_t desc, got;
    const uint8_t *bp = 0;

    memset(big, 0x5A, sizeof(big));
    CHECK(dip_frame_init(&f, DIP_MSG_CALL, 0x11223344u, 0x5566u) == 0,
          "frame init");
    CHECK(dip_frame_init(&f, 0, 1, 1) == -1, "frame init bad type");
    f.body_len = 4;
    CHECK(dip_pack_inline(&f, body, 4, buf, sizeof(buf), &out_len) == 0,
          "pack inline");
    CHECK(out_len == DIP_HEADER_SIZE + 4, "inline length");
    CHECK(dip_unpack_inline(buf, out_len, &g, &bp, &blen) == 0 &&
          g.version == DIP_VERSION && g.type == DIP_MSG_CALL &&
          g.serial == 0x11223344u && g.name == 0x5566u &&
          g.body_len == 4 && blen == 4 && memcmp(bp, body, 4) == 0,
          "unpack inline");
    CHECK(dip_unpack_inline(buf, out_len - 1, &g, &bp, &blen) == -1,
          "unpack truncated");
    CHECK(dip_pack_inline(&f, body, 4, buf, 10, &out_len) == -1,
          "pack short cap");

    buf[0] = 'X';
    CHECK(dip_decode_header(buf, DIP_HEADER_SIZE, &g) == -1, "bad magic");
    buf[0] = 'D';
    buf[4] = 2;
    CHECK(dip_decode_header(buf, DIP_HEADER_SIZE, &g) == -1, "bad version");
    buf[4] = 1;
    buf[5] = 9;
    CHECK(dip_decode_header(buf, DIP_HEADER_SIZE, &g) == -1, "bad type");
    buf[5] = DIP_MSG_CALL;
    buf[6] = 0x80;
    CHECK(dip_decode_header(buf, DIP_HEADER_SIZE, &g) == -1, "bad flags");
    buf[6] = 0;

    f.body_len = 49;
    CHECK(dip_pack_inline(&f, big, 49, buf, sizeof(buf), &out_len) == -1,
          "inline >48 rejected");
    f.body_len = 0;
    CHECK(dip_pack_inline(&f, 0, 0, buf, sizeof(buf), &out_len) == 0 &&
          out_len == DIP_HEADER_SIZE, "inline empty");
    CHECK(dip_pack_inline(&f, 0, 1, buf, sizeof(buf), &out_len) == -1,
          "inline null body rejected");

    desc.id = 12;
    desc.offset = 0;
    desc.length = 200;
    CHECK(dip_pack_shm(&f, &desc, buf, sizeof(buf), &out_len) == 0 &&
          out_len == DIP_HEADER_SIZE + 12, "pack shm");
    CHECK(dip_unpack_shm(buf, out_len, &g, &got) == 0 &&
          (g.flags & DIP_FLAG_SHM) && g.body_len == 200 &&
          got.id == 12 && got.offset == 0 && got.length == 200,
          "unpack shm");
    desc.id = 0;
    CHECK(dip_pack_shm(&f, &desc, buf, sizeof(buf), &out_len) == -1,
          "shm id 0 rejected");
    desc.id = 12;
    desc.offset = 1;
    CHECK(dip_pack_shm(&f, &desc, buf, sizeof(buf), &out_len) == -1,
          "shm offset rejected");
    desc.offset = 0;
    CHECK(dip_pack_shm(&f, &desc, buf, 20, &out_len) == -1,
          "shm short cap rejected");
    CHECK(dip_unpack_shm(buf, out_len - 1, &g, &got) == -1,
          "shm wrong length rejected");
    return 0;
}

static int test_dbus(void)
{
    dip_name_table_t nt, full;
    dip_dbus_message_t msg, out;
    dip_frame_t f;
    uint8_t args[64];
    uint8_t body[256];
    uint32_t args_len, body_len = 0;
    dip_writer_t aw;
    dip_reader_t ar;
    uint32_t val = 0;
    char s[16];
    int id, i;

    dip_names_init(&nt);
    CHECK(dip_names_register(&nt, 0) == -1, "names null");
    CHECK(dip_names_register(&nt, "") == -1, "names empty");
    id = dip_names_register(&nt, "org.deltaos.Demo");
    CHECK(id > 0, "names register");
    CHECK(dip_names_register(&nt, "org.deltaos.Demo") == id, "names duplicate");
    CHECK(dip_names_lookup(&nt, "org.deltaos.Demo") == id, "names lookup");
    CHECK(dip_names_lookup(&nt, "missing") == -1, "names lookup missing");
    CHECK(strcmp(dip_names_name(&nt, (uint16_t)id), "org.deltaos.Demo") == 0,
          "names name");
    CHECK(dip_names_name(&nt, 999) == 0, "names name missing");

    dip_names_init(&full);
    for (i = 0; i < DIP_NAME_TABLE_MAX; i++) {
        char nm[4];
        nm[0] = 'n';
        nm[1] = (char)('a' + i);
        nm[2] = 'x';
        nm[3] = '\0';
        CHECK(dip_names_register(&full, nm) > 0, "names fill");
    }
    CHECK(dip_names_register(&full, "overflow") == -1, "names overflow");

    dip_writer_init(&aw, args, sizeof(args));
    CHECK(dip_put_u32(&aw, 0xCAFEBABEu) == 0, "dbus arg u32");
    CHECK(dip_put_str(&aw, "hello") == 0, "dbus arg str");
    CHECK(dip_put_bool(&aw, 1) == 0, "dbus arg bool");
    args_len = dip_writer_len(&aw);

    CHECK(dip_dbus_message_init(&msg, DIP_MSG_CALL, (uint16_t)id, 100,
                                "/org/deltaos/Demo", "org.deltaos.Demo",
                                "Echo") == 0, "dbus init");
    CHECK(dip_dbus_message_init(&msg, 0, 0, 0, "/", "i", "m") == -1,
          "dbus init bad type");
    msg.type = DIP_MSG_CALL;
    msg.destination = (uint16_t)id;
    msg.serial = 100;
    CHECK(dip_dbus_encode(&msg, &f, body, 4, &body_len) == -1,
          "dbus encode short buffer");
    msg.args = args;
    msg.args_len = args_len;
    CHECK(dip_dbus_encode(&msg, &f, body, sizeof(body), &body_len) == 0,
          "dbus encode");
    CHECK(f.type == DIP_MSG_CALL && f.serial == 100 &&
          f.name == (uint16_t)id && body_len == f.body_len,
          "dbus frame fields");
    CHECK(dip_dbus_decode(&f, body, body_len, &out) == 0, "dbus decode");
    CHECK(out.type == DIP_MSG_CALL && out.serial == 100 &&
          out.destination == (uint16_t)id &&
          strcmp(out.path, "/org/deltaos/Demo") == 0 &&
          strcmp(out.interface, "org.deltaos.Demo") == 0 &&
          strcmp(out.member, "Echo") == 0 && out.args_len == args_len &&
          memcmp(out.args, args, args_len) == 0, "dbus decoded fields");
    dip_reader_init(&ar, out.args, out.args_len);
    CHECK(dip_get_u32(&ar, &val) == 0 && val == 0xCAFEBABEu, "dbus read u32");
    CHECK(dip_get_str(&ar, s, sizeof(s)) == 0 && strcmp(s, "hello") == 0,
          "dbus read str");
    {
        int b = 0;
        CHECK(dip_get_bool(&ar, &b) == 0 && b == 1, "dbus read bool");
    }
    CHECK(dip_reader_remaining(&ar) == 0, "dbus args consumed");

    CHECK(dip_dbus_decode(&f, body, body_len - 1, &out) == -1,
          "dbus decode body len mismatch");
    body[body_len] = 0;
    {
        dip_frame_t extra = f;
        extra.body_len = (uint16_t)(body_len + 1);
        CHECK(dip_dbus_decode(&extra, body, body_len + 1, &out) == -1,
              "dbus decode trailing data");
    }
    for (i = DIP_MSG_CALL; i <= DIP_MSG_ERROR; i++) {
        dip_dbus_message_t m2, o2;
        dip_frame_t f2;
        uint8_t b2[128];
        uint32_t l2 = 0;
        CHECK(dip_dbus_message_init(&m2, (uint8_t)i, (uint16_t)(i + 1), 200u,
                                    "/p", "i.f", "M") == 0,
              "dbus type init");
        CHECK(dip_dbus_encode(&m2, &f2, b2, sizeof(b2), &l2) == 0 &&
              f2.type == i, "dbus type encode");
        CHECK(dip_dbus_decode(&f2, b2, l2, &o2) == 0 && o2.type == i &&
              o2.serial == 200u && o2.args_len == 0,
              "dbus type decode");
    }
    return 0;
}

int main(void)
{
    if (test_serialization() != 0)
        return 1;
    if (test_protocol() != 0)
        return 1;
    if (test_dbus() != 0)
        return 1;
    printf("PASS: DeltaIPC protocol, serialization and D-Bus adapter\n");
    return 0;
}
