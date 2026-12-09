#ifndef DELTA_GRUB_MISC_H
#define DELTA_GRUB_MISC_H
#include <grub/types.h>
void *grub_memcpy(void *dst, const void *src, grub_size_t n);
void *grub_memmove(void *dst, const void *src, grub_size_t n);
void *grub_memset(void *dst, int c, grub_size_t n);
int grub_memcmp(const void *a, const void *b, grub_size_t n);
int grub_strcmp(const char *a, const char *b);
int grub_strcasecmp(const char *a, const char *b);
grub_size_t grub_strlen(const char *s);
int grub_toupper(int c);
int grub_isalpha(int c);
grub_uint64_t grub_divmod64(grub_uint64_t n, grub_uint32_t d, grub_uint32_t *rem);
char *grub_xasprintf(const char *fmt, ...);
#define grub_max(a, b) ((a) > (b) ? (a) : (b))
#define grub_min(a, b) ((a) < (b) ? (a) : (b))
#define grub_dprintf(...) ((void)0)
#endif
