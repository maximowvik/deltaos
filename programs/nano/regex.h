#ifndef DELTA_NANO_REGEX_H
#define DELTA_NANO_REGEX_H
#include <stddef.h>
#include <sys/types.h>
typedef long regoff_t;
typedef struct {
    int re_nsub;
    void *delta_internal;
} regex_t;
typedef struct {
    regoff_t rm_so;
    regoff_t rm_eo;
} regmatch_t;
#define REG_EXTENDED 1
#define REG_ICASE 2
#define REG_NEWLINE 4
#define REG_NOSUB 8
#define REG_NOTBOL 16
#define REG_NOTEOL 32
#define REG_STARTEND 64
#define REG_ENHANCED 128
#define REG_NOMATCH 1
#define REG_BADPAT 2
#define REG_ECOLLATE 3
#define REG_ECTYPE 4
#define REG_EPAREN 5
#define REG_ESUBREG 6
#define REG_EBRACK 7
#define REG_ESPACE 8
#define REG_BADRPT 9
#define REG_EBRACE 10
#define REG_BADBR 11
#define REG_ERANGE 12
#define REG_ESUB 13
#define REG_BADCHAR 14
#define REG_EASSERT 15
#define REG_EESCAPE 16
#define REG_EXTERN 17
#define REG_NOSPEC 18
#define REG_DUP_MAX 32767
int regcomp(regex_t *preg, const char *regex, int cflags);
size_t regerror(int errcode, const regex_t *preg, char *errbuf, size_t errbuf_size);
int regexec(const regex_t *preg, const char *string, size_t nmatch,
            regmatch_t pmatch[], int eflags);
void regfree(regex_t *preg);
#endif
