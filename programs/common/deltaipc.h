#ifndef DELTA_DELTAIPC_H
#define DELTA_DELTAIPC_H

#include <stdint.h>
#include <stddef.h>

/* DeltaIPC (TODO 1.6.2): компактный бинарный протокол поверх
 * message queues/shared memory 1.6.1, сериализация и D-Bus-адаптер. */

#define DIP_VERSION          1
#define DIP_HEADER_SIZE      16
#define DIP_INLINE_MAX       48
#define DIP_MQ_PAYLOAD_MAX   64
#define DIP_MAX_BODY         65535u
#define DIP_MQ_TYPE          1u

#define DIP_MSG_CALL         1
#define DIP_MSG_RETURN       2
#define DIP_MSG_SIGNAL       3
#define DIP_MSG_ERROR        4

#define DIP_FLAG_SHM         0x0001u
#define DIP_FLAG_NO_REPLY    0x0002u

typedef struct dip_frame {
    uint8_t version;
    uint8_t type;
    uint16_t flags;
    uint32_t serial;
    uint16_t name;
    uint16_t body_len;
} dip_frame_t;

typedef struct dip_shm_desc {
    uint32_t id;
    uint32_t offset;
    uint32_t length;
} dip_shm_desc_t;

int dip_frame_init(dip_frame_t *frame, uint8_t type, uint32_t serial,
                   uint16_t name);
int dip_encode_header(const dip_frame_t *frame, uint8_t *out, uint32_t cap);
int dip_decode_header(const uint8_t *buf, uint32_t len, dip_frame_t *out);
int dip_pack_inline(const dip_frame_t *frame, const void *body,
                    uint32_t body_len, uint8_t *out, uint32_t cap,
                    uint32_t *out_len);
int dip_unpack_inline(const uint8_t *buf, uint32_t len, dip_frame_t *frame,
                      const uint8_t **body, uint32_t *body_len);
int dip_pack_shm(const dip_frame_t *frame, const dip_shm_desc_t *desc,
                 uint8_t *out, uint32_t cap, uint32_t *out_len);
int dip_unpack_shm(const uint8_t *buf, uint32_t len, dip_frame_t *frame,
                   dip_shm_desc_t *desc);

/* --- Сериализация ------------------------------------------------------ */

typedef struct dip_writer {
    uint8_t *buf;
    uint32_t cap;
    uint32_t pos;
    int error;
} dip_writer_t;

typedef struct dip_reader {
    const uint8_t *buf;
    uint32_t len;
    uint32_t pos;
    int error;
} dip_reader_t;

void dip_writer_init(dip_writer_t *w, uint8_t *buf, uint32_t cap);
uint32_t dip_writer_len(const dip_writer_t *w);
int dip_writer_ok(const dip_writer_t *w);
int dip_put_u8(dip_writer_t *w, uint8_t v);
int dip_put_u16(dip_writer_t *w, uint16_t v);
int dip_put_u32(dip_writer_t *w, uint32_t v);
int dip_put_i32(dip_writer_t *w, int32_t v);
int dip_put_bool(dip_writer_t *w, int v);
int dip_put_str(dip_writer_t *w, const char *s);
int dip_put_bytes(dip_writer_t *w, const void *data, uint32_t len);

void dip_reader_init(dip_reader_t *r, const uint8_t *buf, uint32_t len);
uint32_t dip_reader_remaining(const dip_reader_t *r);
int dip_get_u8(dip_reader_t *r, uint8_t *v);
int dip_get_u16(dip_reader_t *r, uint16_t *v);
int dip_get_u32(dip_reader_t *r, uint32_t *v);
int dip_get_i32(dip_reader_t *r, int32_t *v);
int dip_get_bool(dip_reader_t *r, int *v);
int dip_get_str(dip_reader_t *r, char *out, uint32_t cap);
int dip_get_slice(dip_reader_t *r, const uint8_t **data, uint32_t *len);

/* --- D-Bus адаптер ----------------------------------------------------- */

#define DIP_NAME_MAX         32
#define DIP_NAME_TABLE_MAX   16
#define DIP_DBUS_PATH_MAX    64
#define DIP_DBUS_IFACE_MAX   48
#define DIP_DBUS_MEMBER_MAX  48

typedef struct dip_name_entry {
    uint16_t id;
    char name[DIP_NAME_MAX];
} dip_name_entry_t;

typedef struct dip_name_table {
    dip_name_entry_t entries[DIP_NAME_TABLE_MAX];
    uint32_t count;
    uint16_t next_id;
} dip_name_table_t;

void dip_names_init(dip_name_table_t *table);
int dip_names_register(dip_name_table_t *table, const char *name);
int dip_names_lookup(const dip_name_table_t *table, const char *name);
const char *dip_names_name(const dip_name_table_t *table, uint16_t id);

typedef struct dip_dbus_message {
    uint8_t type;
    uint16_t flags;
    uint32_t serial;
    uint16_t destination;
    char path[DIP_DBUS_PATH_MAX];
    char interface[DIP_DBUS_IFACE_MAX];
    char member[DIP_DBUS_MEMBER_MAX];
    const uint8_t *args;
    uint32_t args_len;
} dip_dbus_message_t;

int dip_dbus_message_init(dip_dbus_message_t *msg, uint8_t type,
                          uint16_t destination, uint32_t serial,
                          const char *path, const char *iface,
                          const char *member);
int dip_dbus_encode(const dip_dbus_message_t *msg, dip_frame_t *frame,
                    uint8_t *body, uint32_t body_cap,
                    uint32_t *body_len_out);
int dip_dbus_decode(const dip_frame_t *frame, const uint8_t *body,
                    uint32_t body_len, dip_dbus_message_t *out);

/* --- Транспорт поверх 1.6.1 (только не-host) --------------------------- */

#ifndef DELTAIPC_HOST_TEST
int dip_send(int mqid, const dip_frame_t *frame, const void *body,
             uint32_t body_len);
int dip_recv(int mqid, dip_frame_t *frame, void *body, uint32_t body_cap,
             uint32_t *body_len_out);
#endif

#endif /* DELTA_DELTAIPC_H */
