#ifndef BOOT_EFI_EFI_H
#define BOOT_EFI_EFI_H

/* Minimal UEFI definitions for the DeltaOS EFI bootloader.
 * Deliberately self-contained: no gnu-efi headers, only the Boot
 * Services / protocols used by boot/efi/main.c. */

typedef unsigned char  efi_u8;
typedef unsigned short efi_u16;
typedef unsigned int   efi_u32;
typedef unsigned long long efi_u64;
typedef efi_u64 efi_status_t;
typedef void *efi_handle_t;
typedef efi_u64 efi_physical_address_t;
typedef efi_u64 efi_virtual_address_t;

#define EFI_SUCCESS 0ULL
#define EFI_ERROR(s) (((efi_status_t)(s)) != 0)
#define EFI_INVALID_PARAMETER ((efi_status_t)0x8000000000000002ULL)
#define EFI_BUFFER_TOO_SMALL  ((efi_status_t)0x8000000000000005ULL)
#define EFI_LOAD_ERROR        ((efi_status_t)0x8000000000000001ULL)

typedef struct {
    efi_u32 data1;
    efi_u16 data2;
    efi_u16 data3;
    efi_u8  data4[8];
} efi_guid_t;

static inline int efi_guid_eq(const efi_guid_t *a, const efi_guid_t *b)
{
    unsigned i;
    if (a->data1 != b->data1 || a->data2 != b->data2 || a->data3 != b->data3)
        return 0;
    for (i = 0; i < 8; i++)
        if (a->data4[i] != b->data4[i])
            return 0;
    return 1;
}

/* 964e5b21-6459-11d2-8e39-00a0c969723b (EFI_BLOCK_IO_PROTOCOL) */
static const efi_guid_t EFI_BLOCK_IO_PROTOCOL_GUID =
    {0x964e5b21u, 0x6459u, 0x11d2u, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
/* 964e5b22-6459-11d2-8e39-00a0c969723b */
static const efi_guid_t EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID =
    {0x964e5b22u, 0x6459u, 0x11d2u, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
/* 5b1b31a1-9562-11d2-8e3f-00a0c969723b */
static const efi_guid_t EFI_LOADED_IMAGE_PROTOCOL_GUID =
    {0x5b1b31a1u, 0x9562u, 0x11d2u, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
/* 9042a9de-23dc-4a38-96fb-7aded080516a */
static const efi_guid_t EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID =
    {0x9042a9deu, 0x23dcu, 0x4a38u, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
/* 8868e871-e4f1-11d3-bc22-0080c73c8881 (ACPI 2.0 RSDP) */
static const efi_guid_t EFI_ACPI_20_TABLE_GUID =
    {0x8868e871u, 0xe4f1u, 0x11d3u, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}};
/* 09576e92-6d3f-11d2-8e39-00a0c969723b (EFI_FILE_INFO) */
static const efi_guid_t EFI_FILE_INFO_GUID =
    {0x09576e92u, 0x6d3fu, 0x11d2u, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
/* 09576e91-6d3f-11d2-8e39-00a0c969723b (EFI_DEVICE_PATH_PROTOCOL) */
static const efi_guid_t EFI_DEVICE_PATH_PROTOCOL_GUID =
    {0x09576e91u, 0x6d3fu, 0x11d2u, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};

/* Общий заголовок узла EFI_DEVICE_PATH_PROTOCOL (type, sub_type, length). */
typedef struct {
    efi_u8 type;
    efi_u8 sub_type;
    efi_u16 length;
} efi_device_path_t;

typedef struct {
    efi_u64 signature;
    efi_u32 revision;
    efi_u32 header_size;
    efi_u32 crc32;
    efi_u32 reserved;
} efi_table_header_t;

typedef struct efi_system_table {
    efi_table_header_t hdr;              /* 0 */
    efi_u16 *firmware_vendor;            /* 24 */
    efi_u32 firmware_revision;           /* 32 */
    efi_handle_t console_in_handle;      /* 40 */
    void *con_in;                        /* 48 */
    efi_handle_t console_out_handle;     /* 56 */
    struct efi_simple_text_output *con_out; /* 64 */
    efi_handle_t standard_error_handle;  /* 72 */
    void *std_err;                       /* 80 */
    void *runtime_services;              /* 88 */
    struct efi_boot_services *boot_services; /* 96 */
    efi_u64 number_of_table_entries;     /* 104 */
    struct efi_config_table {
        efi_guid_t vendor_guid;
        void *vendor_table;
    } *configuration_table;              /* 112 */
} efi_system_table_t;

struct efi_simple_text_output {
    void *reset;
    efi_status_t (*output_string)(struct efi_simple_text_output *self,
                                  const efi_u16 *string);
    void *test_string;
    void *query_mode;
    void *set_mode;
    void *set_attribute;
    void *clear_screen;
    void *set_cursor_position;
    void *enable_cursor;
    void *mode;
};

enum {
    EFI_ALLOCATE_ANY_PAGES = 0,
    EFI_ALLOCATE_MAX_ADDRESS = 1,
    EFI_ALLOCATE_ADDRESS = 2
};
enum {
    EFI_RESERVED_MEMORY_TYPE = 0,
    EFI_LOADER_CODE = 1,
    EFI_LOADER_DATA = 2,
    EFI_BOOT_SERVICES_CODE = 3,
    EFI_BOOT_SERVICES_DATA = 4,
    EFI_RUNTIME_SERVICES_CODE = 5,
    EFI_RUNTIME_SERVICES_DATA = 6,
    EFI_CONVENTIONAL_MEMORY = 7,
    EFI_UNUSABLE_MEMORY = 8,
    EFI_ACPI_RECLAIM_MEMORY = 9,
    EFI_ACPI_MEMORY_NVS = 10,
    EFI_MEMORY_MAPPED_IO = 11,
    EFI_MEMORY_MAPPED_IO_PORT_SPACE = 12,
    EFI_PAL_CODE = 13,
    EFI_PERSISTENT_MEMORY = 14,
    EFI_UNACCEPTED_MEMORY_TYPE = 15,
    EFI_MAX_MEMORY_TYPE = 16
};

typedef struct {
    efi_u32 type;
    efi_physical_address_t physical_start;
    efi_virtual_address_t virtual_start;
    efi_u64 number_of_pages;
    efi_u64 attribute;
} efi_memory_descriptor_t;

typedef efi_status_t (*efi_allocate_pages_fn)(unsigned int type, unsigned int memory_type,
                                              efi_u64 pages, efi_physical_address_t *memory);
typedef efi_status_t (*efi_free_pages_fn)(efi_physical_address_t memory, efi_u64 pages);
typedef efi_status_t (*efi_get_memory_map_fn)(efi_u64 *memory_map_size,
                                              efi_memory_descriptor_t *memory_map,
                                              efi_u64 *map_key, efi_u64 *descriptor_size,
                                              efi_u32 *descriptor_version);
typedef efi_status_t (*efi_allocate_pool_fn)(unsigned int pool_type, efi_u64 size, void **buffer);
typedef efi_status_t (*efi_free_pool_fn)(void *buffer);
typedef efi_status_t (*efi_exit_boot_services_fn)(efi_handle_t image_handle, efi_u64 map_key);
typedef efi_status_t (*efi_handle_protocol_fn)(efi_handle_t handle, const efi_guid_t *protocol,
                                               void **interface);
typedef efi_status_t (*efi_locate_protocol_fn)(const efi_guid_t *protocol, void *registration,
                                               void **interface);
typedef efi_status_t (*efi_locate_handle_buffer_fn)(efi_u64 search_type,
                                                    const efi_guid_t *protocol,
                                                    void *search_key,
                                                    efi_u64 *no_handles,
                                                    efi_handle_t **buffer);

struct efi_boot_services {
    efi_table_header_t hdr;              /* 0 */
    void *raise_tpl;                     /* 24 */
    void *restore_tpl;                   /* 32 */
    efi_allocate_pages_fn allocate_pages; /* 40 */
    efi_free_pages_fn free_pages;         /* 48 */
    efi_get_memory_map_fn get_memory_map; /* 56 */
    efi_allocate_pool_fn allocate_pool;   /* 64 */
    efi_free_pool_fn free_pool;           /* 72 */
    void *create_event;
    void *set_timer;
    void *wait_for_event;
    void *signal_event;
    void *close_event;
    void *check_event;
    void *install_protocol_interface;
    void *reinstall_protocol_interface;
    void *uninstall_protocol_interface;
    efi_handle_protocol_fn handle_protocol; /* 152 */
    void *reserved;
    void *register_protocol_notify;
    void *locate_handle;
    void *locate_device_path;
    void *install_configuration_table;
    void *load_image;
    void *start_image;
    void *exit;
    void *unload_image;
    efi_exit_boot_services_fn exit_boot_services; /* 232 */
    void *get_next_monotonic_count;
    void *stall;
    void *set_watchdog_timer;
    void *connect_controller;
    void *disconnect_controller;
    void *open_protocol;
    void *close_protocol;
    void *open_protocol_information;
    void *protocols_per_handle;
    efi_locate_handle_buffer_fn locate_handle_buffer;
    efi_locate_protocol_fn locate_protocol; /* 320 */
    void *install_multiple_protocol_interfaces;
    void *uninstall_multiple_protocol_interfaces;
    void *calculate_crc32;
    void *copy_mem;
    void *set_mem;
    void *create_event_ex;
};
typedef struct efi_boot_services efi_boot_services_t;
typedef struct efi_file_protocol efi_file_protocol_t;

typedef struct efi_loaded_image {
    efi_u32 revision;
    efi_handle_t parent_handle;
    efi_system_table_t *system_table;
    efi_handle_t device_handle;
} efi_loaded_image_t;

struct efi_file_protocol;
typedef efi_status_t (*efi_file_open_fn)(struct efi_file_protocol *root,
                                         struct efi_file_protocol **new_handle,
                                         const efi_u16 *file_name, efi_u64 open_mode, efi_u64 attributes);
typedef efi_status_t (*efi_file_close_fn)(struct efi_file_protocol *file);
typedef efi_status_t (*efi_file_read_fn)(struct efi_file_protocol *file, efi_u64 *buffer_size,
                                         void *buffer);
typedef efi_status_t (*efi_file_get_info_fn)(struct efi_file_protocol *file,
                                             const efi_guid_t *info_type, efi_u64 *buffer_size,
                                             void *buffer);

struct efi_file_protocol {
    efi_u64 revision;                    /* 0 */
    efi_file_open_fn open;               /* 8 */
    efi_file_close_fn close;             /* 16 */
    void *delete;                        /* 24 */
    efi_file_read_fn read;               /* 32 */
    void *write;                         /* 40 */
    void *get_position;                  /* 48 */
    void *set_position;                  /* 56 */
    efi_file_get_info_fn get_info;       /* 64 */
    void *set_info;
    void *flush;
};

typedef efi_status_t (*efi_open_volume_fn)(void *this,
                                           struct efi_file_protocol **volume);

typedef struct {
    efi_u64 revision;
    efi_open_volume_fn open_volume;
} efi_simple_file_system_protocol_t;

typedef struct {
    efi_u32 media_id;
    efi_u8 removable_media;
    efi_u8 media_present;
    efi_u8 logical_partition;
    efi_u8 read_only;
    efi_u8 write_caching;
    efi_u8 reserved[3];
    efi_u32 block_size;
    efi_u32 io_align;
    efi_u64 last_block;
} efi_block_io_media_t;

struct efi_block_io_protocol;
typedef efi_status_t (*efi_block_read_fn)(struct efi_block_io_protocol *self,
                                          efi_u32 media_id, efi_u64 lba,
                                          efi_u64 buffer_size, void *buffer);

typedef struct efi_block_io_protocol {
    efi_u64 revision;
    efi_block_io_media_t *media;
    void *reset;
    efi_block_read_fn read_blocks;
    void *write_blocks;
    void *flush_blocks;
} efi_block_io_protocol_t;

typedef struct {
    efi_u64 size;
    efi_u64 file_size;
    efi_u64 physical_size;
} efi_file_info_t;

/* EFI_GRAPHICS_PIXEL_FORMAT (UEFI spec, Graphics Output Protocol):
 * значения именно такие — прошивка возвращает их в Mode->Info->PixelFormat.
 * Перестановка 0/1 меняет местами красный и синий каналы на экране. */
enum {
    EFI_PIXEL_RED_GREEN_BLUE_RESERVED = 0,
    EFI_PIXEL_BLUE_GREEN_RED_RESERVED = 1,
    EFI_PIXEL_BIT_MASK = 2,
    EFI_PIXEL_BLT_ONLY = 3
};

typedef struct {
    efi_u32 red_mask;
    efi_u32 green_mask;
    efi_u32 blue_mask;
    efi_u32 reserved_mask;
} efi_pixel_bitmask_t;

typedef struct {
    efi_u32 version;
    efi_u32 horizontal_resolution;
    efi_u32 vertical_resolution;
    efi_u32 pixel_format;
    efi_pixel_bitmask_t pixel_information;
    efi_u32 pixels_per_scan_line;
} efi_graphics_output_mode_information_t;

typedef struct {
    efi_u32 max_mode;
    efi_u32 mode;
    efi_graphics_output_mode_information_t *info;
    efi_u64 size_of_info;
    efi_physical_address_t frame_buffer_base;
    efi_u64 frame_buffer_size;
} efi_graphics_output_protocol_mode_t;

typedef struct efi_graphics_output_protocol {
    void *query_mode;
    void *set_mode;
    void *blt;
    efi_graphics_output_protocol_mode_t *mode;
} efi_graphics_output_protocol_t;

#define EFI_FILE_MODE_READ 0x0000000000000001ULL

/* Implemented in boot/efi/pm32.S: never returns. */
void uefi_enter_pm32(void);

#endif
