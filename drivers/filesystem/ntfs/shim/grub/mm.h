#ifndef DELTA_GRUB_MM_H
#define DELTA_GRUB_MM_H
#include <grub/types.h>
void *grub_malloc(grub_size_t size);
void *grub_zalloc(grub_size_t size);
void *grub_calloc(grub_size_t count, grub_size_t size);
void grub_free(void *ptr);
char *grub_strdup(const char *s);
#endif
