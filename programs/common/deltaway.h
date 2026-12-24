#ifndef DELTA_DELTAWAY_H
#define DELTA_DELTAWAY_H

#include <stdint.h>
#include <stddef.h>

/* Minimal Wayland protocol layer for DeltaOS (TODO 4.2.1/4.2.2).
 *
 * The wire format follows the Wayland protocol: each message is a
 * little-endian header { u32 object_id, u16 opcode, u16 size } followed by
 * arguments; strings and arrays are u32 length + bytes padded to 4 bytes.
 *
 * DeltaOS adaptation: there are no Unix domain sockets or descriptor
 * passing yet, so the one `fd` argument (wl_shm.create_pool) carries a
 * DeltaOS shared-memory segment id inline as a 32-bit value. Message
 * streams are transport-agnostic: callers move the byte buffers between a
 * wl_client_state_t and a wl_server_t (see wl_loopback_submit() for the
 * in-process loopback used by tests and embedded compositors).
 *
 * Implemented interfaces (minimal subsets):
 *   4.2.1: wl_display, wl_registry, wl_compositor, wl_surface, wl_buffer,
 *          wl_seat, wl_keyboard, wl_pointer, wl_touch, xdg_wm_base,
 *          xdg_surface, xdg_toplevel
 *   4.2.2: wl_shm, wl_shm_pool, wl_drm, zxdg_decoration_manager_v1,
 *          zxdg_toplevel_decoration_v1, gtk_shell1, gtk_surface1
 */

#define WL_WIRE_MAX_MESSAGE 4096u
#define WL_DISPLAY_ID       1u

/* Globals advertised by wl_registry. */
#define WL_GLOBAL_COMPOSITOR 1u
#define WL_GLOBAL_SHM        2u
#define WL_GLOBAL_SEAT       3u
#define WL_GLOBAL_XDG_WM_BASE 4u
#define WL_GLOBAL_DRM        5u
#define WL_GLOBAL_DECORATION 6u
#define WL_GLOBAL_GTK_SHELL  7u

#define WL_COMPOSITOR_VERSION 4u
#define WL_SHM_VERSION        1u
#define WL_SEAT_VERSION       5u
#define WL_XDG_WM_BASE_VERSION 1u
#define WL_DRM_VERSION        2u
#define WL_DECORATION_VERSION 1u
#define WL_GTK_SHELL_VERSION  1u

/* wl_display error codes. */
#define WL_DISPLAY_ERROR_INVALID_OBJECT 0u
#define WL_DISPLAY_ERROR_INVALID_METHOD 1u
#define WL_DISPLAY_ERROR_NO_MEMORY      2u
#define WL_DISPLAY_ERROR_IMPLEMENTATION 3u

/* wl_surface opcodes / events. */
#define WL_SURFACE_REQ_DESTROY               0
#define WL_SURFACE_REQ_ATTACH                1
#define WL_SURFACE_REQ_DAMAGE                2
#define WL_SURFACE_REQ_FRAME                 3
#define WL_SURFACE_REQ_SET_OPAQUE_REGION     4
#define WL_SURFACE_REQ_SET_INPUT_REGION      5
#define WL_SURFACE_REQ_COMMIT                6
#define WL_SURFACE_REQ_SET_BUFFER_TRANSFORM  7
#define WL_SURFACE_REQ_SET_BUFFER_SCALE      8
#define WL_SURFACE_REQ_DAMAGE_BUFFER         9

#define WL_SURFACE_EVT_ENTER       0
#define WL_SURFACE_EVT_LEAVE       1
#define WL_SURFACE_EVT_PREF_SCALE  2
#define WL_SURFACE_EVT_PREF_XFORM  3

/* wl_shm formats. */
#define WL_SHM_FORMAT_ARGB8888 0u
#define WL_SHM_FORMAT_XRGB8888 1u

/* wl_seat capabilities. */
#define WL_SEAT_CAPABILITY_POINTER  1u
#define WL_SEAT_CAPABILITY_KEYBOARD 2u
#define WL_SEAT_CAPABILITY_TOUCH    4u

/* wl_keyboard key states. */
#define WL_KEYBOARD_KEY_STATE_RELEASED 0u
#define WL_KEYBOARD_KEY_STATE_PRESSED  1u

/* wl_pointer button states. */
#define WL_POINTER_BUTTON_STATE_RELEASED 0u
#define WL_POINTER_BUTTON_STATE_PRESSED  1u

/* Linux input event codes used by wl_keyboard/wl_pointer. */
#define WL_KEY_ESC       1u
#define WL_KEY_1         2u
#define WL_KEY_0         11u
#define WL_KEY_BACKSPACE 14u
#define WL_KEY_TAB       15u
#define WL_KEY_ENTER     28u
#define WL_KEY_SPACE     57u
#define WL_BTN_LEFT      0x110u
#define WL_BTN_RIGHT     0x111u
#define WL_BTN_MIDDLE    0x112u

/* xdg_toplevel states. */
#define WL_XDG_TOPLEVEL_STATE_MAXIMIZED  1u
#define WL_XDG_TOPLEVEL_STATE_FULLSCREEN 2u
#define WL_XDG_TOPLEVEL_STATE_ACTIVATED  4u

/* xdg_toplevel resize edges. */
#define WL_XDG_TOPLEVEL_RESIZE_EDGE_TOP          1u
#define WL_XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM       2u
#define WL_XDG_TOPLEVEL_RESIZE_EDGE_LEFT         4u
#define WL_XDG_TOPLEVEL_RESIZE_EDGE_RIGHT        8u

/* xdg_toplevel_decoration modes. */
#define WL_DECORATION_MODE_CLIENT_SIDE 1u
#define WL_DECORATION_MODE_SERVER_SIDE 2u

/* gtk_shell1 capabilities. */
#define WL_GTK_SHELL_CAPABILITY_GLOBAL_MENU 1u

/* gtk_surface1 configure states. */
#define WL_GTK_SURFACE_STATE_MODAL 1u

/* --- Wire codec ------------------------------------------------------- */

typedef struct wl_writer {
    uint8_t *buf;
    uint32_t cap;
    uint32_t pos;
    int error;
} wl_writer_t;

typedef struct wl_reader {
    const uint8_t *buf;
    uint32_t len;
    uint32_t pos;
    int error;
} wl_reader_t;

typedef struct wl_msg {
    uint32_t object;
    uint16_t opcode;
    uint16_t size;
    const uint8_t *payload;
    uint32_t payload_len;
} wl_msg_t;

void wl_writer_init(wl_writer_t *w, uint8_t *buf, uint32_t cap);
uint32_t wl_writer_len(const wl_writer_t *w);
int wl_writer_ok(const wl_writer_t *w);
int wl_put_u32(wl_writer_t *w, uint32_t v);
int wl_put_i32(wl_writer_t *w, int32_t v);
int wl_put_fixed(wl_writer_t *w, int32_t fixed);
int wl_put_string(wl_writer_t *w, const char *s);
int wl_put_array(wl_writer_t *w, const void *data, uint32_t len);
int wl_put_fd(wl_writer_t *w, int32_t handle);
int wl_msg_begin(wl_writer_t *w, uint32_t object, uint16_t opcode,
                 uint32_t *start_out);
int wl_msg_end(wl_writer_t *w, uint32_t start);

void wl_reader_init(wl_reader_t *r, const uint8_t *buf, uint32_t len);
uint32_t wl_reader_remaining(const wl_reader_t *r);
int wl_reader_ok(const wl_reader_t *r);
int wl_get_u32(wl_reader_t *r, uint32_t *v);
int wl_get_i32(wl_reader_t *r, int32_t *v);
int wl_get_fixed(wl_reader_t *r, int32_t *fixed);
int wl_get_string(wl_reader_t *r, char *out, uint32_t cap);
int wl_get_array(wl_reader_t *r, const uint8_t **data, uint32_t *len);
int wl_get_fd(wl_reader_t *r, int32_t *handle);

int wl_decode_message(const uint8_t *data, uint32_t len, wl_msg_t *msg,
                      uint32_t *consumed);
void wl_msg_reader(const wl_msg_t *msg, wl_reader_t *r);

/* --- Server-side protocol state -------------------------------------- */

#define WL_MAX_CLIENTS         4
#define WL_OBJECTS_PER_CLIENT  64
#define WL_MAX_SURFACES        8
#define WL_MAX_BUFFERS         16
#define WL_MAX_POOLS           4
#define WL_MAX_XDG_SURFACES    8
#define WL_MAX_TOPLEVELS       8
#define WL_MAX_DECORATIONS     8
#define WL_MAX_GTK_SURFACES    8
#define WL_EVENT_BUF_SIZE      2048
#define WL_CLIENT_BUF_SIZE     2048
#define WL_SURFACE_MAX_FRAMES  4

enum wl_object_type {
    WL_OBJ_NONE = 0,
    WL_OBJ_DISPLAY,
    WL_OBJ_REGISTRY,
    WL_OBJ_COMPOSITOR,
    WL_OBJ_REGION,
    WL_OBJ_SURFACE,
    WL_OBJ_CALLBACK,
    WL_OBJ_BUFFER,
    WL_OBJ_SHM,
    WL_OBJ_SHM_POOL,
    WL_OBJ_SEAT,
    WL_OBJ_KEYBOARD,
    WL_OBJ_POINTER,
    WL_OBJ_TOUCH,
    WL_OBJ_XDG_WM_BASE,
    WL_OBJ_XDG_POSITIONER,
    WL_OBJ_XDG_SURFACE,
    WL_OBJ_XDG_TOPLEVEL,
    WL_OBJ_WL_DRM,
    WL_OBJ_DECORATION_MANAGER,
    WL_OBJ_DECORATION,
    WL_OBJ_GTK_SHELL,
    WL_OBJ_GTK_SURFACE
};

typedef struct wl_object {
    uint32_t id;
    uint8_t type;
    uint8_t used;
    uint16_t reserved;
    void *res;
} wl_object_t;

typedef struct wl_client_slot {
    uint8_t used;
    uint8_t reserved;
    uint16_t reserved2;
    uint32_t next_serial;
    uint32_t ping_serial;
    uint32_t pong_serial;
    char startup_id[64];
    wl_object_t objects[WL_OBJECTS_PER_CLIENT];
    uint8_t events[WL_EVENT_BUF_SIZE];
    uint32_t events_len;
    uint8_t events_overflow;
} wl_client_slot_t;

typedef struct wl_surface_res {
    uint8_t used;
    uint8_t mapped;
    uint8_t has_buffer;
    uint8_t pending_attach;
    uint8_t pending_buffer_null;
    uint8_t configured;
    uint8_t waiting_ack;
    uint8_t current_is_drm;
    uint8_t owns_fb;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t current_buffer_obj;
    uint32_t pending_buffer_obj;
    uint32_t fb_id;
    uint32_t win_id;
    uint32_t z_order;
    int xdg_surface_idx; /* -1 when no role */
    uint32_t configure_serial;
    uint32_t pending_frames[WL_SURFACE_MAX_FRAMES];
    uint8_t frame_count;
    int32_t damage_x;
    int32_t damage_y;
    uint32_t damage_w;
    uint32_t damage_h;
    uint32_t shm_id;
    uint32_t shm_size;
    uint32_t shm_offset;
    uint32_t shm_stride;
    uint32_t shm_format;
} wl_surface_res_t;

typedef struct wl_shm_pool_res {
    uint8_t used;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    uint32_t shmid;
    uint32_t size;
} wl_shm_pool_res_t;

typedef struct wl_buffer_res {
    uint8_t used;
    uint8_t is_drm;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
    uint32_t fb_id;
    uint32_t shmid;
    uint32_t shm_size;
    uint32_t shm_offset;
    /* 10.1.2: экспорт системного DeltaMemObject в wl_buffer. */
    uint32_t mem_id;
    uint32_t mem_generation;
    uint64_t mem_handle;
} wl_buffer_res_t;

typedef struct wl_xdg_surface_res {
    uint8_t used;
    uint8_t configured;
    uint8_t waiting_ack;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    uint32_t surface_obj;
    uint32_t configure_serial;
    int toplevel_idx; /* -1 */
    uint32_t geom_x;
    uint32_t geom_y;
    uint32_t geom_w;
    uint32_t geom_h;
} wl_xdg_surface_res_t;

typedef struct wl_toplevel_res {
    uint8_t used;
    uint8_t configured;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    uint32_t surface_obj;
    uint32_t xdg_surface_obj;
    uint8_t maximized;
    uint8_t fullscreen;
    uint8_t minimized;
    uint8_t modal;
    uint32_t min_w, min_h;
    uint32_t max_w, max_h;
    uint32_t decoration_mode; /* default SERVER_SIDE */
    int decoration_idx;
    int gtk_surface_idx;
    char title[64];
    char app_id[64];
} wl_toplevel_res_t;

typedef struct wl_decoration_res {
    uint8_t used;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    uint32_t toplevel_obj;
    uint32_t mode;
} wl_decoration_res_t;

typedef struct wl_gtk_surface_res {
    uint8_t used;
    uint8_t modal;
    uint8_t reserved;
    int client;
    uint32_t obj_id;
    uint32_t surface_obj;
    char application_id[64];
    char titlebar_fixed;
    char app_menu_set;
    char menubar_set;
} wl_gtk_surface_res_t;

typedef struct wl_win_desc {
    uint32_t fb_id;
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
    uint32_t decorated;
    uint32_t fullscreen;
    char title[64];
} wl_win_desc_t;

/* Compositor backend callbacks. All optional; NULL means unsupported. */
typedef struct wl_server_ops {
    void *ctx;
    int (*shm_validate)(void *ctx, uint32_t shmid, uint32_t size);
    int (*shm_to_fb)(void *ctx, uint32_t shmid, uint32_t size,
                     uint32_t offset, uint32_t width, uint32_t height,
                     uint32_t stride, uint32_t format, uint32_t *fb_out);
    int (*shm_refresh)(void *ctx, uint32_t fb_id, uint32_t shmid,
                       uint32_t size, uint32_t offset, uint32_t width,
                       uint32_t height, uint32_t stride, uint32_t format);
    int (*fb_destroy)(void *ctx, uint32_t fb_id);
    int (*drm_fb_check)(void *ctx, uint32_t fb_id, uint32_t *width_out,
                        uint32_t *height_out, uint32_t *format_out);
    int (*win_create)(void *ctx, const wl_win_desc_t *desc,
                      uint32_t *win_id_out);
    int (*win_set)(void *ctx, uint32_t win_id, const wl_win_desc_t *desc);
    int (*win_destroy)(void *ctx, uint32_t win_id);
    int (*win_raise)(void *ctx, uint32_t win_id);
    int (*compose)(void *ctx, uint32_t frame);
} wl_server_ops_t;

typedef struct wl_server {
    wl_server_ops_t ops;
    wl_client_slot_t clients[WL_MAX_CLIENTS];
    wl_surface_res_t surfaces[WL_MAX_SURFACES];
    wl_shm_pool_res_t pools[WL_MAX_POOLS];
    wl_buffer_res_t buffers[WL_MAX_BUFFERS];
    wl_xdg_surface_res_t xdg_surfaces[WL_MAX_XDG_SURFACES];
    wl_toplevel_res_t toplevels[WL_MAX_TOPLEVELS];
    wl_decoration_res_t decorations[WL_MAX_DECORATIONS];
    wl_gtk_surface_res_t gtk_surfaces[WL_MAX_GTK_SURFACES];
    uint32_t next_serial;
    uint32_t frame_time;
    uint32_t z_counter;
    int next_pos_x;
    int next_pos_y;
    int kb_focus_client;
    uint32_t kb_focus_surface;
    int ptr_focus_client;
    uint32_t ptr_focus_surface;
    int32_t ptr_x;
    int32_t ptr_y;
} wl_server_t;

void wl_server_init(wl_server_t *s, const wl_server_ops_t *ops);
void wl_server_reset(wl_server_t *s);
int wl_server_add_client(wl_server_t *s);
void wl_server_remove_client(wl_server_t *s, int slot);
int wl_server_handle_bytes(wl_server_t *s, int slot, const uint8_t *data,
                           uint32_t len);
uint32_t wl_server_take_events(wl_server_t *s, int slot, uint8_t *out,
                               uint32_t cap);

/* Events initiated by the compositor/WM side. */
int wl_server_send_ping(wl_server_t *s, int slot, uint32_t *serial_out);
uint32_t wl_server_last_pong(const wl_server_t *s, int slot);
int wl_server_send_close(wl_server_t *s, int slot, uint32_t toplevel_obj);
int wl_server_seat_key(wl_server_t *s, uint32_t time, uint32_t key,
                       uint32_t state);
int wl_server_seat_modifiers(wl_server_t *s, uint32_t depressed,
                             uint32_t latched, uint32_t locked,
                             uint32_t group);
int wl_server_pointer_motion(wl_server_t *s, uint32_t time, int32_t x,
                             int32_t y);
int wl_server_pointer_button(wl_server_t *s, uint32_t time, uint32_t button,
                             uint32_t state);
int wl_server_pointer_axis(wl_server_t *s, uint32_t time, uint32_t axis,
                           int32_t value_fixed);
int wl_server_surface_at(const wl_server_t *s, int32_t x, int32_t y,
                         int *slot_out, uint32_t *surface_obj_out);

/* --- Client-side helpers ---------------------------------------------- */

typedef struct wl_client_state {
    uint32_t next_id;
    uint32_t serial;
    uint32_t out_len;
    uint32_t in_len;
    uint8_t error;
    uint8_t reserved[3];
    uint8_t out[WL_CLIENT_BUF_SIZE];
    uint8_t in[WL_CLIENT_BUF_SIZE];
} wl_client_state_t;

typedef void (*wl_client_event_fn)(void *user, const wl_msg_t *msg);

void wl_client_init(wl_client_state_t *c);
int wl_client_feed_events(wl_client_state_t *c, const uint8_t *data,
                          uint32_t len);
int wl_client_dispatch(wl_client_state_t *c, wl_client_event_fn cb,
                       void *user);
int wl_loopback_submit(wl_server_t *s, wl_client_state_t *c, int slot);

uint32_t wl_client_sync(wl_client_state_t *c);
uint32_t wl_client_get_registry(wl_client_state_t *c);
uint32_t wl_client_registry_bind(wl_client_state_t *c, uint32_t registry,
                                 uint32_t name, const char *iface,
                                 uint32_t version);
uint32_t wl_client_compositor_create_surface(wl_client_state_t *c,
                                             uint32_t compositor);
uint32_t wl_client_compositor_create_region(wl_client_state_t *c,
                                            uint32_t compositor);
int wl_client_surface_destroy(wl_client_state_t *c, uint32_t surface);
int wl_client_surface_attach(wl_client_state_t *c, uint32_t surface,
                             uint32_t buffer, int32_t x, int32_t y);
int wl_client_surface_damage(wl_client_state_t *c, uint32_t surface,
                             int32_t x, int32_t y, int32_t w, int32_t h);
int wl_client_surface_damage_buffer(wl_client_state_t *c, uint32_t surface,
                                    int32_t x, int32_t y, int32_t w,
                                    int32_t h);
uint32_t wl_client_surface_frame(wl_client_state_t *c, uint32_t surface);
int wl_client_surface_set_buffer_scale(wl_client_state_t *c, uint32_t surface,
                                       int32_t scale);
int wl_client_surface_set_buffer_transform(wl_client_state_t *c,
                                           uint32_t surface, int32_t xform);
int wl_client_surface_commit(wl_client_state_t *c, uint32_t surface);
uint32_t wl_client_shm_create_pool(wl_client_state_t *c, uint32_t shm,
                                   int32_t shmid, int32_t size);
uint32_t wl_client_shm_pool_create_buffer(wl_client_state_t *c,
                                          uint32_t pool, int32_t offset,
                                          int32_t width, int32_t height,
                                          int32_t stride, uint32_t format);
int wl_client_shm_pool_destroy(wl_client_state_t *c, uint32_t pool);
int wl_client_shm_pool_resize(wl_client_state_t *c, uint32_t pool,
                              int32_t size);
int wl_client_buffer_destroy(wl_client_state_t *c, uint32_t buffer);
int wl_buffer_export_mem(wl_buffer_res_t *buf, uint32_t mem_id,
                         uint32_t mem_generation, uint64_t mem_handle);
uint32_t wl_client_seat_get_pointer(wl_client_state_t *c, uint32_t seat);
uint32_t wl_client_seat_get_keyboard(wl_client_state_t *c, uint32_t seat);
uint32_t wl_client_seat_get_touch(wl_client_state_t *c, uint32_t seat);
int wl_client_seat_release(wl_client_state_t *c, uint32_t seat);
uint32_t wl_client_xdg_wm_base_get_xdg_surface(wl_client_state_t *c,
                                               uint32_t wm_base,
                                               uint32_t surface);
uint32_t wl_client_xdg_wm_base_create_positioner(wl_client_state_t *c,
                                                  uint32_t wm_base);
int wl_client_xdg_wm_base_pong(wl_client_state_t *c, uint32_t wm_base,
                               uint32_t serial);
int wl_client_xdg_wm_base_destroy(wl_client_state_t *c, uint32_t wm_base);
uint32_t wl_client_xdg_surface_get_toplevel(wl_client_state_t *c,
                                            uint32_t xdg_surface);
int wl_client_xdg_surface_ack_configure(wl_client_state_t *c,
                                        uint32_t xdg_surface,
                                        uint32_t serial);
int wl_client_xdg_surface_set_window_geometry(wl_client_state_t *c,
                                              uint32_t xdg_surface,
                                              int32_t x, int32_t y,
                                              int32_t w, int32_t h);
int wl_client_xdg_surface_destroy(wl_client_state_t *c, uint32_t xdg_surface);
int wl_client_xdg_toplevel_set_title(wl_client_state_t *c, uint32_t toplevel,
                                     const char *title);
int wl_client_xdg_toplevel_set_app_id(wl_client_state_t *c, uint32_t toplevel,
                                      const char *app_id);
int wl_client_xdg_toplevel_set_parent(wl_client_state_t *c, uint32_t toplevel,
                                      uint32_t parent);
int wl_client_xdg_toplevel_set_maximized(wl_client_state_t *c,
                                         uint32_t toplevel);
int wl_client_xdg_toplevel_unset_maximized(wl_client_state_t *c,
                                           uint32_t toplevel);
int wl_client_xdg_toplevel_set_fullscreen(wl_client_state_t *c,
                                          uint32_t toplevel);
int wl_client_xdg_toplevel_unset_fullscreen(wl_client_state_t *c,
                                            uint32_t toplevel);
int wl_client_xdg_toplevel_set_minimized(wl_client_state_t *c,
                                         uint32_t toplevel);
int wl_client_xdg_toplevel_destroy(wl_client_state_t *c, uint32_t toplevel);
int wl_client_drm_authenticate(wl_client_state_t *c, uint32_t drm,
                               uint32_t drm_id);
uint32_t wl_client_drm_create_buffer(wl_client_state_t *c, uint32_t drm,
                                     uint32_t name, int32_t width,
                                     int32_t height, int32_t stride,
                                     uint32_t format);
uint32_t wl_client_decoration_get_toplevel_decoration(wl_client_state_t *c,
                                                      uint32_t manager,
                                                      uint32_t toplevel);
int wl_client_decoration_set_mode(wl_client_state_t *c, uint32_t decoration,
                                  uint32_t mode);
int wl_client_decoration_destroy(wl_client_state_t *c, uint32_t decoration);
uint32_t wl_client_gtk_get_gtk_surface(wl_client_state_t *c, uint32_t shell,
                                       uint32_t surface);
int wl_client_gtk_set_startup_id(wl_client_state_t *c, uint32_t shell,
                                 const char *startup_id);
int wl_client_gtk_surface_set_dbus_properties(wl_client_state_t *c,
                                              uint32_t gtk_surface,
                                              const char *application_id,
                                              const char *app_menu,
                                              const char *menubar,
                                              const char *window_path,
                                              const char *app_path,
                                              const char *bus_name);
int wl_client_gtk_surface_set_modal(wl_client_state_t *c,
                                    uint32_t gtk_surface, int modal);

/* --- DRM/input backend (deltaway_drm.c, DeltaOS runtime only) --------- */

typedef struct wl_drm_backend {
    unsigned card;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    int next_x;
    int next_y;
} wl_drm_backend_t;

typedef struct wl_input_state {
    struct {
        int32_t x;
        int32_t y;
        uint32_t buttons;
        uint32_t packets;
    } last;
    uint8_t have_last;
    uint8_t reserved[3];
} wl_input_state_t;

int wl_drm_backend_init(wl_drm_backend_t *b, wl_server_t *s);
void wl_input_state_init(wl_input_state_t *in);
void wl_server_poll_input(wl_server_t *s, wl_input_state_t *in);
uint32_t wl_evdev_key_from_delta(int key);

#endif /* DELTA_DELTAWAY_H */
