#ifndef DELTA_GRUB_FILE_H
#define DELTA_GRUB_FILE_H
#include <grub/types.h>
#include <grub/err.h>
#include <grub/disk.h>
#include <grub/dl.h>

struct grub_fs;
typedef struct grub_fs *grub_fs_t;

struct grub_device {
    grub_disk_t disk;
    grub_fs_t fs;
};
typedef struct grub_device *grub_device_t;

struct grub_dirhook_info {
    unsigned int dir;
    unsigned int mtimeset;
    grub_uint64_t mtime;
};
typedef grub_err_t (*grub_fs_dir_hook_t)(const char *filename,
                                         struct grub_dirhook_info *info,
                                         void *hook_data);

struct grub_file {
    char *name;
    grub_device_t device;
    grub_fs_t fs;
    grub_off_t offset;
    grub_off_t size;
    void *data;
    grub_disk_read_hook_t read_hook;
    void *read_hook_data;
};
typedef struct grub_file *grub_file_t;

extern grub_disk_read_hook_t grub_file_progress_hook;

struct grub_fs {
    const char *name;
    grub_err_t (*fs_dir)(grub_device_t device, const char *path,
                         grub_fs_dir_hook_t hook, void *hook_data);
    grub_err_t (*fs_open)(grub_file_t file, const char *name);
    grub_ssize_t (*fs_read)(grub_file_t file, char *buf, grub_size_t len);
    grub_err_t (*fs_close)(grub_file_t file);
    grub_err_t (*fs_label)(grub_device_t device, char **label);
    grub_err_t (*fs_uuid)(grub_device_t device, char **uuid);
    grub_dl_t mod;
    struct grub_fs *next;
};

void grub_fs_register(grub_fs_t fs);
void grub_fs_unregister(grub_fs_t fs);
#endif
