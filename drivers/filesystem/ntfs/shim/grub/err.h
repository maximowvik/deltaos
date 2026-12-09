#ifndef DELTA_GRUB_ERR_H
#define DELTA_GRUB_ERR_H
#include <grub/types.h>
typedef int grub_err_t;
enum {
    GRUB_ERR_NONE = 0,
    GRUB_ERR_BAD_FS,
    GRUB_ERR_BAD_FILE_TYPE,
    GRUB_ERR_BAD_FILENAME,
    GRUB_ERR_FILE_NOT_FOUND,
    GRUB_ERR_SYMLINK_LOOP,
    GRUB_ERR_OUT_OF_RANGE,
    GRUB_ERR_DISK_ERROR,
    GRUB_ERR_OUT_OF_MEMORY
};
extern grub_err_t grub_errno;
grub_err_t grub_error(grub_err_t err, const char *fmt, ...);
#ifndef N_
#define N_(x) (x)
#endif
#endif
