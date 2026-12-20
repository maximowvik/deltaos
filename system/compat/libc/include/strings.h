#ifndef DELTA_COMPAT_STRINGS_H
#define DELTA_COMPAT_STRINGS_H
#include <string.h>
int bcmp(const void *a, const void *b, size_t n);
void bcopy(const void *src, void *dst, size_t n);
void bzero(void *s, size_t n);
char *index(const char *s, int c);
char *rindex(const char *s, int c);
#endif
