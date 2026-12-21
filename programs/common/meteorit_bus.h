#ifndef DELTA_METEORIT_BUS_H
#define DELTA_METEORIT_BUS_H

#include <stdint.h>
#include <stddef.h>

#include "deltaipc.h"

/* Meteorit stage 2: D-Bus/DeltaIPC control & data plane.
 * Библиотека не зависит от железа и транспорта: host- и QEMU-тесты
 * используют её как шину/эмулятор сервисов. */

#define MBUS_SERVICE_KERNEL    "org.deltaos.Kernel"
#define MBUS_SERVICE_DISPLAY   "org.deltaos.Display"
#define MBUS_SERVICE_METEORIT  "org.deltaos.Meteorit"
#define MBUS_SERVICE_COMPUTE   "org.deltaos.Compute"

#define MBUS_PATH_KERNEL       "/org/deltaos/Kernel"
#define MBUS_PATH_DISPLAY      "/org/deltaos/Display"
#define MBUS_PATH_METEORIT     "/org/deltaos/Meteorit"
#define MBUS_PATH_COMPUTE      "/org/deltaos/Compute"

#define MBUS_OK                 0
#define MBUS_ERR_DENIED        -1
#define MBUS_ERR_INVALID       -2
#define MBUS_ERR_NOT_FOUND     -3
#define MBUS_ERR_STALE_GEN     -4
#define MBUS_ERR_NO_RESOURCES  -5
#define MBUS_ERR_QUEUE_FULL    -6

#define MBUS_RIGHT_READ        1u
#define MBUS_RIGHT_WRITE       2u
#define MBUS_RIGHT_CONTROL     4u
#define MBUS_RIGHT_ALL         (MBUS_RIGHT_READ | MBUS_RIGHT_WRITE | MBUS_RIGHT_CONTROL)

#define MBUS_SURF_RIGHT_COMMIT 1u
#define MBUS_SURF_RIGHT_FOCUS  2u

/* --- Единый бинарный конверт DeltaIPC v2 ------------------------------- */

#define DIP_ENV_MAGIC          0x43495044u /* bytes "DIPC" (little-endian) */
#define DIP_ENV_VERSION        2u
#define DIP_ENV_HEADER_SIZE    24u
#define DIP_ENV_MAX_PAYLOAD    65535u
#define DIP_ENV_FLAG_NO_REPLY  0x0001u
#define DIP_ENV_FLAG_SIGNAL    0x0002u

#define DIP_ENV_TYPE_CONTROL   1u
#define DIP_ENV_TYPE_FAST      2u
#define DIP_ENV_TYPE_SIGNAL    3u

typedef struct dip_envelope {
    uint32_t magic;
    uint16_t version;
    uint16_t msg_type;
    uint32_t flags;
    int32_t sender_pid;
    uint32_t seq;
    uint32_t payload_len;
} dip_envelope_t;

int dip_envelope_init(dip_envelope_t *env, uint16_t msg_type,
                      int32_t sender_pid, uint32_t seq);
int dip_envelope_encode(const dip_envelope_t *env, const void *payload,
                        uint8_t *out, uint32_t cap, uint32_t *out_len);
int dip_envelope_decode(const uint8_t *buf, uint32_t len,
                        dip_envelope_t *env, const uint8_t **payload,
                        uint32_t *payload_len);

/* --- Fast-path сообщения ----------------------------------------------- */

#define MBUS_MSG_MEM_ATTACH    0x1001u
#define MBUS_MSG_SURF_COMMIT   0x1002u
#define MBUS_MSG_FRAME_DONE    0x1003u
#define MBUS_MSG_INPUT_EVENT   0x1004u
#define MBUS_MSG_SURFACE_LOST  0x1005u
#define MBUS_MSG_COMPUTE_SUBMIT 0x1006u
#define MBUS_MSG_COMPUTE_DONE   0x1007u

#define MBUS_COMPUTE_OP_DISPATCH 1u
#define MBUS_COMPUTE_OP_COPY     2u
#define MBUS_COMPUTE_OP_FILL     3u

#define MBUS_MAX_DAMAGE        16u
#define MBUS_INPUT_KEY         1u
#define MBUS_INPUT_REL         2u
#define MBUS_INPUT_ABS         3u
#define MBUS_INPUT_WHEEL       4u

typedef struct mbus_rect {
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
} mbus_rect_t;

typedef struct mbus_mem_attach {
    uint32_t mem_id;
    uint32_t size;
    uint32_t pitch;
    uint32_t format;
    uint32_t domain_mask;
    uint32_t surface_id;
} mbus_mem_attach_t;

typedef struct mbus_surf_commit {
    uint32_t surface_id;
    uint32_t commit_seq;
    uint32_t acquire_fence_id;
    uint32_t damage_count;
    mbus_rect_t damage[MBUS_MAX_DAMAGE];
} mbus_surf_commit_t;

typedef struct mbus_frame_done {
    uint32_t surface_id;
    uint32_t commit_seq;
    uint32_t release_fence_id;
    uint32_t reserved;
    uint64_t present_ts_ns;
} mbus_frame_done_t;

typedef struct mbus_input_event {
    uint32_t target_surface_id;
    uint32_t type;
    uint32_t code;
    int32_t value;
    int32_t local_x;
    int32_t local_y;
    uint64_t ts_ns;
} mbus_input_event_t;

typedef struct mbus_compute_submit {
    uint32_t mem_id;
    uint32_t fence_id;
    uint32_t op;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
    uint32_t seq;
} mbus_compute_submit_t;

typedef struct mbus_compute_done {
    uint32_t mem_id;
    uint32_t fence_id;
    uint32_t seq;
    uint32_t status;
} mbus_compute_done_t;

int mbus_encode_mem_attach(const mbus_mem_attach_t *m,
                           uint8_t *out, uint32_t cap, uint32_t *len_out);
int mbus_decode_mem_attach(const uint8_t *buf, uint32_t len,
                           mbus_mem_attach_t *m);
int mbus_encode_surf_commit(const mbus_surf_commit_t *c,
                            uint8_t *out, uint32_t cap, uint32_t *len_out);
int mbus_decode_surf_commit(const uint8_t *buf, uint32_t len,
                            mbus_surf_commit_t *c);
int mbus_encode_frame_done(const mbus_frame_done_t *f,
                           uint8_t *out, uint32_t cap, uint32_t *len_out);
int mbus_decode_frame_done(const uint8_t *buf, uint32_t len,
                           mbus_frame_done_t *f);
int mbus_encode_input_event(const mbus_input_event_t *e,
                            uint8_t *out, uint32_t cap, uint32_t *len_out);
int mbus_decode_input_event(const uint8_t *buf, uint32_t len,
                            mbus_input_event_t *e);
int mbus_encode_compute_submit(const mbus_compute_submit_t *c,
                               uint8_t *out, uint32_t cap,
                               uint32_t *len_out);
int mbus_decode_compute_submit(const uint8_t *buf, uint32_t len,
                               mbus_compute_submit_t *c);
int mbus_encode_compute_done(const mbus_compute_done_t *d,
                             uint8_t *out, uint32_t cap,
                             uint32_t *len_out);
int mbus_decode_compute_done(const uint8_t *buf, uint32_t len,
                             mbus_compute_done_t *d);

/* --- Реестр сервисов, ACL, поверхности и очередь коммитов -------------- */

#define MBUS_MAX_SERVICES      8u
#define MBUS_MAX_ACL           8u
#define MBUS_MAX_SURFACES      16u
#define MBUS_MAX_SIGNALS       16u
#define MBUS_COMMIT_QUEUE_MAX  8u
#define MBUS_REPLY_MAX         192u
#define MBUS_SIGNAL_ARGS_MAX   128u

typedef struct mbus_acl_entry {
    int used;
    int pid;
    uint32_t rights;
} mbus_acl_entry_t;

typedef struct mbus_service {
    int used;
    char name[DIP_NAME_MAX];
    int owner_pid;
    uint32_t generation;
    mbus_acl_entry_t acl[MBUS_MAX_ACL];
    uint32_t acl_count;
} mbus_service_t;

typedef struct mbus_surface {
    int used;
    uint32_t id;
    int owner_pid;
    uint32_t generation;
    uint32_t mem_id;
    uint32_t size;
    uint32_t pitch;
    uint32_t format;
    uint32_t domain_mask;
    uint32_t width;
    uint32_t height;
    int focus;
    uint32_t last_commit_seq;
    int lost;
    struct {
        int used;
        int pid;
        uint32_t rights;
    } acl[4];
    uint32_t acl_count;
} mbus_surface_t;

typedef struct mbus_signal {
    int used;
    char path[DIP_DBUS_PATH_MAX];
    char interface[DIP_DBUS_IFACE_MAX];
    char member[DIP_DBUS_MEMBER_MAX];
    uint8_t args[MBUS_SIGNAL_ARGS_MAX];
    uint32_t args_len;
    uint32_t serial;
} mbus_signal_t;

typedef struct mbus_commit_queue {
    mbus_surf_commit_t items[MBUS_COMMIT_QUEUE_MAX];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t dropped;
} mbus_commit_queue_t;

typedef struct mbus_bus {
    dip_name_table_t names;
    mbus_service_t services[MBUS_MAX_SERVICES];
    mbus_surface_t surfaces[MBUS_MAX_SURFACES];
    mbus_signal_t signals[MBUS_MAX_SIGNALS];
    mbus_commit_queue_t commits;
    uint32_t generation;
    uint32_t next_surface_id;
    uint32_t next_mem_id;
    uint32_t next_signal_seq;
    uint32_t output_width;
    uint32_t output_height;
    uint32_t output_pitch;
    uint32_t output_format;
    uint32_t output_refresh;
    uint32_t mode_id;
    int dpms_on;
    uint32_t damage_revision;
    uint32_t focus_surface;
    uint32_t compute_submits;
    uint32_t compute_seq;
    uint32_t last_compute_mem_id;
    uint32_t last_compute_fence_id;
} mbus_bus_t;

typedef struct mbus_reply {
    int32_t status;
    uint8_t args[MBUS_REPLY_MAX];
    uint32_t args_len;
} mbus_reply_t;

void mbus_init(mbus_bus_t *bus);
int mbus_register_service(mbus_bus_t *bus, const char *name, int owner_pid);
int mbus_set_service_owner(mbus_bus_t *bus, const char *name, int owner_pid);
int mbus_service_owner(const mbus_bus_t *bus, const char *name);
uint32_t mbus_service_generation(const mbus_bus_t *bus, const char *name);
int mbus_acl_grant(mbus_bus_t *bus, const char *service, int pid,
                   uint32_t rights);
int mbus_acl_revoke(mbus_bus_t *bus, const char *service, int pid);
int mbus_acl_check(const mbus_bus_t *bus, const char *service, int pid,
                   uint32_t rights);
uint32_t mbus_generation(const mbus_bus_t *bus);
void mbus_advance_generation(mbus_bus_t *bus);
int mbus_surface_grant(mbus_bus_t *bus, uint32_t surface_id, int pid,
                       uint32_t rights);
int mbus_surface_check(const mbus_bus_t *bus, uint32_t surface_id, int pid,
                       uint32_t rights, uint32_t *generation_out);
int mbus_surface_info(const mbus_bus_t *bus, uint32_t surface_id,
                      mbus_surface_t *out);
int mbus_surface_commit(mbus_bus_t *bus, int sender_pid,
                        const mbus_surf_commit_t *commit, int32_t *status_out);
int mbus_process_exit(mbus_bus_t *bus, int pid);
int mbus_commit_queue_count(const mbus_bus_t *bus);
uint32_t mbus_commit_queue_dropped(const mbus_bus_t *bus);
int mbus_pop_signal(mbus_bus_t *bus, dip_dbus_message_t *msg_out,
                    uint8_t *args_out, uint32_t args_cap,
                    uint32_t *args_len_out);
int mbus_handle_control(mbus_bus_t *bus, int sender_pid,
                        const dip_dbus_message_t *msg, mbus_reply_t *reply);
int mbus_handle_fast(mbus_bus_t *bus, int sender_pid, uint16_t msg_type,
                     const uint8_t *payload, uint32_t payload_len,
                     mbus_reply_t *reply);
int mbus_client_call(mbus_bus_t *bus, int sender_pid, const char *interface,
                     const char *member, const uint8_t *args,
                     uint32_t args_len, mbus_reply_t *reply);

/* --- Fast-path статус/ошибки ------------------------------------------- */

#define MBUS_FAST_ERR_LEN       -1
#define MBUS_FAST_ERR_MAGIC     -2

#endif /* DELTA_METEORIT_BUS_H */
