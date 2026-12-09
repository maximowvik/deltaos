#ifndef DELTA_GRUB_CHARSET_H
#define DELTA_GRUB_CHARSET_H
#include <grub/types.h>
#define GRUB_MAX_UTF8_PER_UTF16 4
grub_uint8_t *grub_utf16_to_utf8(grub_uint8_t *dest, const grub_uint16_t *src,
                                 grub_size_t size);
#endif
