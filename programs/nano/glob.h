#ifndef DELTA_NANO_GLOB_H
#define DELTA_NANO_GLOB_H
#include <stddef.h>
typedef struct {
    size_t gl_pathc;
    char **gl_pathv;
    size_t gl_offs;
    int gl_flags;
} glob_t;
#define GLOB_ERR 0x01
#define GLOB_MARK 0x02
#define GLOB_NOSORT 0x04
#define GLOB_DOOFFS 0x08
#define GLOB_NOCHECK 0x10
#define GLOB_APPEND 0x20
#define GLOB_NOESCAPE 0x40
#define GLOB_BRACE 0x80
#define GLOB_MAGICS 0x100
#define GLOB_TILDE 0x200
#define GLOB_NOMATCH 3
#define GLOB_NOSPACE 1
#define GLOB_ABORTED 2
int glob(const char *pattern, int flags, void *errfunc, glob_t *pglob);
void globfree(glob_t *pglob);
#endif
