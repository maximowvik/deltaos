/* Minimal libc for GNU nano on DeltaOS (programs/common string.o only
 * provides memcpy/memmove/memset/memcmp/strlen/strchr). */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <getopt.h>
#include <locale.h>
#include <libgen.h>
#include <time.h>
#include <termios.h>
#include <signal.h>
#include <pwd.h>
#include <glob.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

extern void delta_exit(void);
extern void meteorit_tui_shutdown(void);
int errno = 0;
char **environ = NULL;

/* ===== allocator: free-list over a static BSS arena ===== */
#define ARENA_SIZE (2u * 1024u * 1024u)
static unsigned char arena[ARENA_SIZE];
typedef struct block { size_t size; int free; struct block *next; } block_t;
static block_t *heap_head = NULL;

static void heap_init(void) {
    if (!heap_head) {
        heap_head = (block_t *)arena;
        heap_head->size = ARENA_SIZE - sizeof(block_t);
        heap_head->free = 1;
        heap_head->next = NULL;
    }
}
static size_t round8(size_t n) { return (n + 7u) & ~(size_t)7u; }

void *malloc(size_t size) {
    block_t *b;
    size_t need;
    if (size == 0) size = 1;
    heap_init();
    need = round8(size);
    for (b = heap_head; b; b = b->next) {
        if (b->free && b->size >= need) {
            if (b->size >= need + sizeof(block_t) + 8) {
                block_t *nb = (block_t *)((unsigned char *)(b + 1) + need);
                nb->size = b->size - need - sizeof(block_t);
                nb->free = 1;
                nb->next = b->next;
                b->size = need;
                b->next = nb;
            }
            b->free = 0;
            memset(b + 1, 0, b->size);
            return b + 1;
        }
    }
    errno = ENOMEM;
    return NULL;
}

void free(void *ptr) {
    block_t *b, *prev = NULL;
    if (!ptr) return;
    heap_init();
    b = ((block_t *)ptr) - 1;
    /* walk to find predecessor for coalescing */
    {
        block_t *cur = heap_head;
        while (cur && cur != b) { prev = cur; cur = cur->next; }
        if (!cur) return;
    }
    b->free = 1;
    if (b->next && b->next->free) {
        b->size += sizeof(block_t) + b->next->size;
        b->next = b->next->next;
    }
    if (prev && prev->free) {
        prev->size += sizeof(block_t) + b->size;
        prev->next = b->next;
    }
}

void *calloc(size_t nmemb, size_t size) {
    size_t total;
    void *p;
    if (size && nmemb > (size_t)-1 / size) { errno = ENOMEM; return NULL; }
    total = nmemb * size;
    p = malloc(total ? total : 1);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, size_t size) {
    void *np;
    block_t *b;
    size_t old;
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }
    b = ((block_t *)ptr) - 1;
    old = b->size;
    if (round8(size) <= old) return ptr;
    np = malloc(size);
    if (!np) return NULL;
    memcpy(np, ptr, old < size ? old : size);
    free(ptr);
    return np;
}

/* ===== process / env ===== */
static void (*atexit_fns[16])(void);
static int atexit_n = 0;
int atexit(void (*fn)(void)) {
    if (atexit_n < 16) { atexit_fns[atexit_n++] = fn; return 0; }
    return -1;
}
void exit(int status) {
    int i;
    (void)status;
    for (i = atexit_n - 1; i >= 0; i--) atexit_fns[i]();
    meteorit_tui_shutdown();
    delta_exit();
    for (;;) { }
}
void _exit(int status) { (void)status; meteorit_tui_shutdown(); delta_exit(); for (;;) { } }
void abort(void) { meteorit_tui_shutdown(); delta_exit(); for (;;) { } }

#define MAX_ENV 32
static char *env_items[MAX_ENV];
static int env_n = 0;
static void env_publish(void) {
    if (env_n < MAX_ENV) env_items[env_n] = NULL;
    environ = env_items;
}
char *getenv(const char *name) {
    size_t nlen; int i;
    if (!name) return NULL;
    nlen = strlen(name);
    for (i = 0; i < env_n; i++) {
        if (strncmp(env_items[i], name, nlen) == 0 && env_items[i][nlen] == '=') return env_items[i] + nlen + 1;
    }
    return NULL;
}
static int env_set(const char *entry) {
    const char *eq = strchr(entry, '=');
    size_t nlen; int i;
    if (!eq) return -1;
    nlen = (size_t)(eq - entry);
    for (i = 0; i < env_n; i++) {
        if (strncmp(env_items[i], entry, nlen) == 0 && env_items[i][nlen] == '=') {
            char *copy = strdup(entry);
            if (!copy) return -1;
            free(env_items[i]);
            env_items[i] = copy;
            env_publish();
            return 0;
        }
    }
    if (env_n >= MAX_ENV) return -1;
    env_items[env_n] = strdup(entry);
    if (!env_items[env_n]) return -1;
    env_n++;
    env_publish();
    return 0;
}
int putenv(char *string) { return string ? env_set(string) : -1; }
int setenv(const char *name, const char *value, int overwrite) {
    char buf[512];
    size_t a, b;
    if (!name || !value) return -1;
    if (!overwrite && getenv(name)) return 0;
    a = strlen(name); b = strlen(value);
    if (a + 1 + b + 1 > sizeof(buf)) return -1;
    memcpy(buf, name, a); buf[a] = '='; memcpy(buf + a + 1, value, b + 1);
    return env_set(buf);
}
int unsetenv(const char *name) {
    size_t nlen; int i;
    if (!name) return -1;
    nlen = strlen(name);
    for (i = 0; i < env_n; i++) {
        if (strncmp(env_items[i], name, nlen) == 0 && env_items[i][nlen] == '=') {
            free(env_items[i]);
            memmove(&env_items[i], &env_items[i + 1], (size_t)(env_n - i - 1) * sizeof(char *));
            env_n--;
            env_publish();
            return 0;
        }
    }
    return 0;
}
int system(const char *command) { (void)command; errno = ENOSYS; return -1; }
pid_t fork(void) { errno = ENOSYS; return -1; }
int execve(const char *p, char *const a[], char *const e[]) { (void)p;(void)a;(void)e; errno=ENOSYS; return -1; }

/* ===== numeric parsing ===== */
static int digit_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}
long long strtoll(const char *nptr, char **endptr, int base) {
    const unsigned char *p = (const unsigned char *)nptr;
    int neg = 0; unsigned long long v = 0; int any = 0, of = 0;
    if (!nptr) { errno = EINVAL; if (endptr) *endptr = (char *)nptr; return 0; }
    while (isspace(*p)) p++;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (p[0] == '0') base = 8;
        else base = 10;
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    for (;; p++) {
        int d = digit_val(*p);
        if (d < 0 || d >= base) break;
        any = 1;
        if (v > (18446744073709551615ULL - (unsigned)d) / (unsigned)base) of = 1;
        else v = v * (unsigned)base + (unsigned)d;
    }
    if (!any) { if (endptr) *endptr = (char *)nptr; return 0; }
    if (endptr) *endptr = (char *)p;
    if (of || v > 9223372036854775807ULL) {
        errno = ERANGE;
        return neg ? (-9223372036854775807LL - 1LL) : 9223372036854775807LL;
    }
    return neg ? -(long long)v : (long long)v;
}
unsigned long long strtoull(const char *nptr, char **endptr, int base) {
    const unsigned char *p = (const unsigned char *)nptr;
    int neg = 0; unsigned long long v = 0; int any = 0, of = 0;
    if (!nptr) { errno = EINVAL; if (endptr) *endptr = (char *)nptr; return 0; }
    while (isspace(*p)) p++;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (p[0] == '0') base = 8;
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    for (;; p++) {
        int d = digit_val(*p);
        if (d < 0 || d >= base) break;
        any = 1;
        if (v > (18446744073709551615ULL - (unsigned)d) / (unsigned)base) of = 1;
        else v = v * (unsigned)base + (unsigned)d;
    }
    if (!any) { if (endptr) *endptr = (char *)nptr; return 0; }
    if (endptr) *endptr = (char *)p;
    if (of) { errno = ERANGE; return 18446744073709551615ULL; }
    return neg ? (0ULL - v) : v;
}
long strtol(const char *s, char **e, int b) {
    long long v = strtoll(s, e, b);
    if (v > 2147483647LL) { errno = ERANGE; return 2147483647L; }
    if (v < -2147483648LL) { errno = ERANGE; return -2147483647L - 1L; }
    return (long)v;
}
unsigned long strtoul(const char *s, char **e, int b) { return (unsigned long)strtoull(s, e, b); }
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtoll(s, NULL, 10); }
double strtod(const char *nptr, char **endptr) {
    const unsigned char *p = (const unsigned char *)nptr;
    int neg = 0; double v = 0, scale = 1.0;
    if (!nptr) { if (endptr) *endptr = (char *)nptr; return 0; }
    while (isspace(*p)) p++;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    if (!isdigit(*p) && *p != '.') { if (endptr) *endptr = (char *)nptr; return 0; }
    while (isdigit(*p)) { v = v * 10.0 + (*p - '0'); p++; }
    if (*p == '.') {
        p++;
        while (isdigit(*p)) { scale /= 10.0; v += (*p - '0') * scale; p++; }
    }
    if (*p == 'e' || *p == 'E') {
        const unsigned char *q = p + 1; int eneg = 0, ev = 0;
        if (*q == '+' || *q == '-') { eneg = (*q == '-'); q++; }
        if (isdigit(*q)) {
            while (isdigit(*q)) { ev = ev * 10 + (*q - '0'); q++; }
            while (ev-- > 0) v = eneg ? v / 10.0 : v * 10.0;
            p = q;
        }
    }
    if (endptr) *endptr = (char *)p;
    return neg ? -v : v;
}
double atof(const char *s) { return strtod(s, NULL); }
int abs(int j) { return j < 0 ? -j : j; }
long labs(long j) { return j < 0 ? -j : j; }
static unsigned long rand_state = 22222;
int rand(void) {
    rand_state ^= rand_state << 13;
    rand_state ^= rand_state >> 17;
    rand_state ^= rand_state << 5;
    return (int)(rand_state & 0x7fffffff);
}
void srand(unsigned int seed) { rand_state = seed ? seed : 1; }

void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *)) {
    unsigned char *b = base;
    size_t i;
    /* insertion sort: good enough for nano's small lists */
    for (i = 1; i < nmemb; i++) {
        size_t j = i;
        while (j > 0 && compar(b + (j - 1) * size, b + j * size) > 0) {
            unsigned char tmp[32];
            size_t k, chunk = size < sizeof(tmp) ? size : sizeof(tmp);
            for (k = 0; k < chunk; k++) {
                unsigned char t = b[(j - 1) * size + k];
                b[(j - 1) * size + k] = b[j * size + k];
                b[j * size + k] = t;
            }
            /* elements wider than tmp: fall back byte-wise above is
             * only correct chunk-wise; redo full swap if needed */
            if (size > sizeof(tmp)) {
                size_t m;
                for (m = sizeof(tmp); m < size; m++) {
                    unsigned char t = b[(j - 1) * size + m];
                    b[(j - 1) * size + m] = b[j * size + m];
                    b[j * size + m] = t;
                }
            }
            j--;
        }
    }
}

/* ===== ctype ===== */
int isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int ispunct(int c) { return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~'); }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int isprint(int c) { return c >= 32 && c <= 126; }
int isgraph(int c) { return c > 32 && c <= 126; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isblank(int c) { return c == ' ' || c == '\t'; }
int toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
int tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* ===== string extras (fatfs string.o gives the basic six) ===== */
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) { } return r; }
char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = '\0';
    return d;
}
char *strcat(char *d, const char *s) { size_t n = strlen(d); strcpy(d + n, s); return d; }
char *strncat(char *d, const char *s, size_t n) {
    size_t len = strlen(d), i = 0;
    while (i < n && s[i]) { d[len++] = s[i++]; }
    d[len] = '\0';
    return d;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        if (a[i] == '\0') break;
    }
    return 0;
}
char *strrchr(const char *s, int c) {
    const char *last = NULL;
    if (!s) return NULL;
    for (;;) {
        if (*s == (char)c) last = s;
        if (!*s) break;
        s++;
    }
    return (char *)last;
}
char *strstr(const char *h, const char *n) {
    size_t nl, i, j;
    if (!*n) return (char *)h;
    nl = strlen(n);
    for (i = 0; h[i]; i++) {
        for (j = 0; j < nl; j++) if (h[i + j] != n[j]) break;
        if (j == nl) return (char *)(h + i);
    }
    return NULL;
}
char *strcasestr(const char *h, const char *n) {
    size_t nl, i, j;
    if (!*n) return (char *)h;
    nl = strlen(n);
    for (i = 0; h[i]; i++) {
        for (j = 0; j < nl; j++) if (tolower((unsigned char)h[i+j]) != tolower((unsigned char)n[j])) break;
        if (j == nl) return (char *)(h + i);
    }
    return NULL;
}
char *strpbrk(const char *s, const char *accept) {
    if (!s || !accept) return NULL;
    for (; *s; s++) if (strchr(accept, *s)) return (char *)s;
    return NULL;
}
size_t strspn(const char *s, const char *accept) {
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}
size_t strcspn(const char *s, const char *reject) {
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}
size_t strnlen(const char *s, size_t maxlen) {
    size_t n = 0;
    while (n < maxlen && s[n]) n++;
    return n;
}
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    size_t i;
    for (i = 0; i < n; i++) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return NULL;
}
void *memccpy(void *dst, const void *src, int c, size_t n) {
    unsigned char *d = dst; const unsigned char *s = src; size_t i;
    for (i = 0; i < n; i++) {
        d[i] = s[i];
        if (s[i] == (unsigned char)c) return d + i + 1;
    }
    return NULL;
}
char *strdup(const char *s) {
    size_t n; char *p;
    if (!s) return NULL;
    n = strlen(s) + 1;
    p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strndup(const char *s, size_t n) {
    size_t len = 0; char *p;
    if (!s) return NULL;
    while (len < n && s[len]) len++;
    p = malloc(len + 1);
    if (!p) return NULL;
    memcpy(p, s, len); p[len] = '\0';
    return p;
}
int strcasecmp(const char *a, const char *b) {
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
int strncasecmp(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]), cb = tolower((unsigned char)b[i]);
        if (ca != cb || ca == 0) return ca - cb;
    }
    return 0;
}
static char *strtok_save = NULL;
char *strtok(char *str, const char *delim) {
    char *p = str ? str : strtok_save;
    if (!p) return NULL;
    while (*p && strchr(delim, *p)) p++;
    if (!*p) { strtok_save = p; return NULL; }
    {
        char *start = p;
        while (*p && !strchr(delim, *p)) p++;
        if (*p) { *p = '\0'; strtok_save = p + 1; }
        else strtok_save = p;
        return start;
    }
}
void bcopy(const void *src, void *dst, size_t n) { memmove(dst, src, n); }
void bzero(void *s, size_t n) { memset(s, 0, n); }
char *index(const char *s, int c) { return strchr(s, c); }
char *rindex(const char *s, int c) { return strrchr(s, c); }
char *strerror(int errnum) {
    switch (errnum) {
        case EPERM: return "Operation not permitted";
        case ENOENT: return "No such file or directory";
        case ESRCH: return "No such process";
        case EINTR: return "Interrupted system call";
        case EIO: return "Input/output error";
        case ENXIO: return "No such device or address";
        case E2BIG: return "Argument list too long";
        case ENOEXEC: return "Exec format error";
        case EBADF: return "Bad file descriptor";
        case ECHILD: return "No child processes";
        case EAGAIN: return "Resource temporarily unavailable";
        case ENOMEM: return "Cannot allocate memory";
        case EACCES: return "Permission denied";
        case EFAULT: return "Bad address";
        case EBUSY: return "Device or resource busy";
        case EEXIST: return "File exists";
        case EXDEV: return "Invalid cross-device link";
        case ENODEV: return "No such device";
        case ENOTDIR: return "Not a directory";
        case EISDIR: return "Is a directory";
        case EINVAL: return "Invalid argument";
        case ENFILE: return "Too many open files in system";
        case EMFILE: return "Too many open files";
        case ENOTTY: return "Inappropriate ioctl for device";
        case ETXTBSY: return "Text file busy";
        case EFBIG: return "File too large";
        case ENOSPC: return "No space left on device";
        case ESPIPE: return "Illegal seek";
        case EROFS: return "Read-only file system";
        case EMLINK: return "Too many links";
        case EPIPE: return "Broken pipe";
        case ERANGE: return "Numerical result out of range";
        case ENAMETOOLONG: return "File name too long";
        case ENOSYS: return "Function not implemented";
        case ELOOP: return "Too many levels of symbolic links";
        case ENOTEMPTY: return "Directory not empty";
        default: return "Unknown error";
    }
}

/* ===== printf family ===== */
typedef struct { char *dst; size_t cap; size_t len; FILE *out; } sink_t;
static void sink_putc(sink_t *sk, int c) {
    if (sk->out) { fputc(c, sk->out); sk->len++; return; }
    if (sk->dst && sk->len + 1 < sk->cap) sk->dst[sk->len] = (char)c;
    sk->len++;
}
static void sink_write(sink_t *sk, const char *s, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) sink_putc(sk, (unsigned char)s[i]);
}
static void fmt_int_body(sink_t *sk, unsigned long long uv, int neg, int base,
                         int upper, int width, int prec, int left, int zero,
                         int plus, int space, char prefix0, char prefix1) {
    char tmp[32]; int tn = 0, i, pad;
    unsigned int digits = 0;
    unsigned long long v = uv;
    if (prec == 0 && v == 0) {
        tn = 0;
    } else {
        if (v == 0) tmp[tn++] = '0';
        while (v) {
            int d = (int)(v % (unsigned)base);
            tmp[tn++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + (d - 10));
            v /= (unsigned)base;
        }
        for (i = 0; i < tn / 2; i++) { char t = tmp[i]; tmp[i] = tmp[tn - 1 - i]; tmp[tn - 1 - i] = t; }
    }
    digits = (unsigned)tn;
    {
        int sign = neg ? 1 : (plus ? 1 : (space ? 1 : 0));
        int pre = (prefix0 != 0) ? 2 : 0;
        int zeros_prec = prec > (int)digits ? prec - (int)digits : 0;
        int total = sign + pre + zeros_prec + (int)digits;
        int use_zero = zero && prec < 0 && !left;
        if (!left && !use_zero) for (pad = width - total; pad > 0; pad--) sink_putc(sk, ' ');
        if (neg) sink_putc(sk, '-'); else if (plus) sink_putc(sk, '+'); else if (space) sink_putc(sk, ' ');
        if (pre) { sink_putc(sk, prefix0); sink_putc(sk, prefix1); }
        if (!left && use_zero) for (pad = width - total; pad > 0; pad--) sink_putc(sk, '0');
        for (i = 0; i < zeros_prec; i++) sink_putc(sk, '0');
        sink_write(sk, tmp, (size_t)tn);
        if (left) for (pad = width - total; pad > 0; pad--) sink_putc(sk, ' ');
    }
}
static int fmt_vcore(sink_t *sk, const char *fmt, va_list ap) {
    const char *p = fmt;
    while (*p) {
        if (*p != '%') { sink_putc(sk, (unsigned char)*p++); continue; }
        p++;
        if (*p == '%') { sink_putc(sk, '%'); p++; continue; }
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
        int width = -1, prec = -1;
        enum { LEN_INT, LEN_HH, LEN_H, LEN_L, LEN_LL, LEN_Z, LEN_J, LEN_T } lenmod = LEN_INT;
        for (;;) {
            if (*p == '-') { left = 1; p++; }
            else if (*p == '0') { zero = 1; p++; }
            else if (*p == '+') { plus = 1; p++; }
            else if (*p == ' ') { space = 1; p++; }
            else if (*p == '#') { alt = 1; p++; }
            else break;
        }
        if (*p == '*') { width = va_arg(ap, int); p++; if (width < 0) { left = 1; width = -width; } }
        else while (isdigit((unsigned char)*p)) { if (width < 0) width = 0; width = width * 10 + (*p++ - '0'); }
        if (*p == '.') {
            p++; prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; if (prec < 0) prec = -1; }
            else while (isdigit((unsigned char)*p)) { prec = prec * 10 + (*p++ - '0'); }
        }
        if (p[0] == 'h' && p[1] == 'h') { lenmod = LEN_HH; p += 2; }
        else if (*p == 'h') { lenmod = LEN_H; p++; }
        else if (p[0] == 'l' && p[1] == 'l') { lenmod = LEN_LL; p += 2; }
        else if (*p == 'l') { lenmod = LEN_L; p++; }
        else if (*p == 'z') { lenmod = LEN_Z; p++; }
        else if (*p == 'j') { lenmod = LEN_J; p++; }
        else if (*p == 't') { lenmod = LEN_T; p++; }
        else if (*p == 'L' || *p == 'q') { lenmod = LEN_LL; p++; }
        {
            char conv = *p ? *p++ : '\0';
            switch (conv) {
                case 'd': case 'i': {
                    long long sv; int neg;
                    if (lenmod == LEN_LL || lenmod == LEN_Z || lenmod == LEN_J || lenmod == LEN_T) sv = va_arg(ap, long long);
                    else if (lenmod == LEN_L) sv = va_arg(ap, long);
                    else sv = va_arg(ap, int);
                    neg = sv < 0;
                    fmt_int_body(sk, neg ? (unsigned long long)(-(sv + 1)) + 1 : (unsigned long long)sv,
                                 neg, 10, 0, width, prec, left, zero, plus, space, 0, 0);
                    break;
                }
                case 'u': case 'x': case 'X': case 'o': {
                    unsigned long long uv; int base = (conv == 'u') ? 10 : (conv == 'o' ? 8 : 16);
                    if (lenmod == LEN_LL || lenmod == LEN_Z || lenmod == LEN_J || lenmod == LEN_T) uv = va_arg(ap, unsigned long long);
                    else if (lenmod == LEN_L) uv = va_arg(ap, unsigned long);
                    else uv = va_arg(ap, unsigned int);
                    if (lenmod == LEN_HH) uv &= 0xff;
                    else if (lenmod == LEN_H) uv &= 0xffff;
                    fmt_int_body(sk, uv, 0, base, conv == 'X', width, prec, left, zero, 0, 0,
                                 (alt && base == 16 && uv) ? '0' : 0, (conv == 'X') ? 'X' : 'x');
                    break;
                }
                case 'c': {
                    int c = va_arg(ap, int);
                    int pad = width - 1;
                    if (!left) while (pad-- > 0) sink_putc(sk, ' ');
                    sink_putc(sk, c);
                    if (left) while (pad-- > 0) sink_putc(sk, ' ');
                    break;
                }
                case 's': {
                    const char *s = va_arg(ap, const char *);
                    size_t sl = 0; int pad;
                    if (!s) s = "(null)";
                    if (prec >= 0) { while (sl < (size_t)prec && s[sl]) sl++; }
                    else sl = strlen(s);
                    pad = width - (int)sl;
                    if (!left) while (pad-- > 0) sink_putc(sk, ' ');
                    sink_write(sk, s, sl);
                    if (left) while (pad-- > 0) sink_putc(sk, ' ');
                    break;
                }
                case 'p': {
                    void *ptr = va_arg(ap, void *);
                    fmt_int_body(sk, (unsigned long long)(uintptr_t)ptr, 0, 16, 0, width, prec, left, zero, 0, 0, '0', 'x');
                    break;
                }
                case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
                    double dv = va_arg(ap, double);
                    int ndig = prec < 0 ? 6 : prec;
                    long long neg = 0; unsigned long long ip; double frac; int i;
                    if (dv < 0) { neg = 1; dv = -dv; }
                    ip = (unsigned long long)dv;
                    frac = dv - (double)ip;
                    {
                        char num[64]; int nn = 0, pad;
                        if (neg) num[nn++] = '-'; else if (plus) num[nn++] = '+'; else if (space) num[nn++] = ' ';
                        if (ip == 0) num[nn++] = '0';
                        else {
                            char rev[24]; int rn = 0;
                            unsigned long long t = ip;
                            while (t) { rev[rn++] = (char)('0' + (int)(t % 10)); t /= 10; }
                            while (rn > 0) num[nn++] = rev[--rn];
                        }
                        if (conv == 'e' || conv == 'E') {
                            /* crude: fall back to fixed form */
                        }
                        if (ndig > 0 || alt) num[nn++] = '.';
                        for (i = 0; i < ndig; i++) {
                            frac *= 10.0;
                            num[nn++] = (char)('0' + (int)frac);
                            frac -= (int)frac;
                        }
                        pad = width - nn;
                        if (!left && !zero) while (pad-- > 0) sink_putc(sk, ' ');
                        if (!left && zero) while (pad-- > 0) sink_putc(sk, '0');
                        sink_write(sk, num, (size_t)nn);
                        if (left) while (pad-- > 0) sink_putc(sk, ' ');
                    }
                    break;
                }
                case '%': sink_putc(sk, '%'); break;
                default:
                    if (conv) { sink_putc(sk, '%'); sink_putc(sk, conv); }
                    break;
            }
        }
    }
    return (int)sk->len;
}
int vsnprintf(char *str, size_t size, const char *format, va_list ap) {
    sink_t sk;
    va_list aq;
    va_copy(aq, ap);
    sk.dst = str; sk.cap = size; sk.len = 0; sk.out = NULL;
    fmt_vcore(&sk, format, aq);
    va_end(aq);
    if (str && size) str[sk.len < size ? sk.len : size - 1] = '\0';
    return (int)sk.len;
}
int vsprintf(char *str, const char *format, va_list ap) { return vsnprintf(str, (size_t)-1, format, ap); }
int snprintf(char *str, size_t size, const char *format, ...) {
    va_list ap; int r;
    va_start(ap, format); r = vsnprintf(str, size, format, ap); va_end(ap);
    return r;
}
int sprintf(char *str, const char *format, ...) {
    va_list ap; int r;
    va_start(ap, format); r = vsprintf(str, format, ap); va_end(ap);
    return r;
}
int vfprintf(FILE *stream, const char *format, va_list ap) {
    sink_t sk; va_list aq;
    if (!stream || !format) return -1;
    va_copy(aq, ap);
    sk.dst = NULL; sk.cap = 0; sk.len = 0; sk.out = stream;
    fmt_vcore(&sk, format, aq);
    va_end(aq);
    return (int)sk.len;
}
int vprintf(const char *format, va_list ap) { return vfprintf(stdout, format, ap); }
int fprintf(FILE *stream, const char *format, ...) {
    va_list ap; int r;
    va_start(ap, format); r = vfprintf(stream, format, ap); va_end(ap);
    return r;
}
int printf(const char *format, ...) {
    va_list ap; int r;
    va_start(ap, format); r = vprintf(format, ap); va_end(ap);
    return r;
}
int vasprintf(char **strp, const char *format, va_list ap) {
    va_list aq; int need;
    va_copy(aq, ap);
    need = vsnprintf(NULL, 0, format, aq);
    va_end(aq);
    if (need < 0) return -1;
    *strp = malloc((size_t)need + 1);
    if (!*strp) return -1;
    return vsnprintf(*strp, (size_t)need + 1, format, ap);
}
int asprintf(char **strp, const char *format, ...) {
    va_list ap; int r;
    va_start(ap, format); r = vasprintf(strp, format, ap); va_end(ap);
    return r;
}
void perror(const char *s) {
    if (s && *s) { fprintf(stderr, "%s: %s\n", s, strerror(errno)); }
    else fprintf(stderr, "%s\n", strerror(errno));
}

/* ===== temp / rename helpers ===== */
extern int fs_file_read(const char *path, void *buffer, unsigned capacity, unsigned *out_len);
extern int fs_file_write(const char *path, const void *buffer, unsigned length);

int remove(const char *filename) {
    (void)filename;
    errno = ENOENT;
    return -1;
}
int rename(const char *oldpath, const char *newpath) {
    unsigned char *buf; unsigned len = 0;
    if (!oldpath || !newpath) { errno = EINVAL; return -1; }
    buf = malloc(1024 * 1024);
    if (!buf) { errno = ENOMEM; return -1; }
    if (!fs_file_read(oldpath, buf, 1024 * 1024, &len) ||
        !fs_file_write(newpath, buf, len)) {
        free(buf); errno = EIO; return -1;
    }
    free(buf);
    return 0;
}
char *tmpnam(char *s) {
    static char buf[64];
    char *dst = s ? s : buf;
    snprintf(dst, 64, "/tmp/nano%u", (unsigned)rand());
    return dst;
}
FILE *tmpfile(void) {
    char name[64];
    snprintf(name, sizeof(name), "/tmp/nano%u.tmp", (unsigned)rand());
    return fopen(name, "w+b");
}

static const char mk_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
int mkstemps(char *templ, int suffixlen) {
    size_t len, xpos, i;
    int attempt;
    if (!templ) { errno = EINVAL; return -1; }
    len = strlen(templ);
    if (suffixlen < 0 || (size_t)suffixlen + 6 > len) { errno = EINVAL; return -1; }
    xpos = len - (size_t)suffixlen - 6;
    for (i = 0; i < 6; i++) if (templ[xpos + i] != 'X') { errno = EINVAL; return -1; }
    for (attempt = 0; attempt < 100; attempt++) {
        int fd;
        for (i = 0; i < 6; i++) templ[xpos + i] = mk_chars[rand() % (int)(sizeof(mk_chars) - 1)];
        fd = open(templ, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) return fd;
        if (errno != EEXIST) return -1;
    }
    errno = EEXIST;
    return -1;
}
int mkstemp(char *templ) { return mkstemps(templ, 0); }
char *mktemp(char *templ) {
    int fd = mkstemps(templ, 0);
    if (fd < 0) return NULL;
    close(fd);
    return templ;
}

static char *normalize_abs(const char *path) {
    char out[512];
    size_t oi = 0;
    const char *p = path;
    out[oi++] = '/';
    out[oi] = '\0';
    while (*p) {
        const char *start; size_t tlen;
        while (*p == '/') p++;
        if (!*p) break;
        start = p;
        while (*p && *p != '/') p++;
        tlen = (size_t)(p - start);
        if (tlen == 1 && start[0] == '.') continue;
        if (tlen == 2 && start[0] == '.' && start[1] == '.') {
            if (oi > 1) {
                oi--;
                while (oi > 0 && out[oi - 1] != '/') oi--;
                if (oi > 0) oi--;
                out[oi++] = '/';
                out[oi] = '\0';
            }
            continue;
        }
        if (oi > 1) { if (oi < sizeof(out) - 1) out[oi++] = '/'; }
        if (oi + tlen >= sizeof(out)) break;
        memcpy(out + oi, start, tlen);
        oi += tlen;
        out[oi] = '\0';
    }
    return strdup(out);
}
char *realpath(const char *path, char *resolved_path) {
    char *norm;
    struct stat st;
    if (!path || !*path) { errno = ENOENT; return NULL; }
    norm = normalize_abs(path);
    if (!norm) { errno = ENOMEM; return NULL; }
    if (stat(norm, &st) < 0) {
        free(norm);
        errno = ENOENT;
        return NULL;
    }
    if (resolved_path) {
        size_t n = strlen(norm);
        if (n + 1 > 4096) { free(norm); errno = ENAMETOOLONG; return NULL; }
        memcpy(resolved_path, norm, n + 1);
        free(norm);
        return resolved_path;
    }
    return norm;
}
char *canonicalize_file_name(const char *path) {
    char *r = realpath(path, NULL);
    if (r) return r;
    return strdup(path ? path : "");
}

/* ===== libgen ===== */
char *dirname(const char *path) {
    char *copy, *slash;
    if (!path || !*path) return strdup(".");
    copy = strdup(path);
    if (!copy) return NULL;
    /* strip trailing slashes (keep root) */
    {
        size_t n = strlen(copy);
        while (n > 1 && copy[n - 1] == '/') copy[--n] = '\0';
    }
    slash = strrchr(copy, '/');
    if (!slash) { free(copy); return strdup("."); }
    if (slash == copy) slash[1] = '\0';
    else *slash = '\0';
    return copy;
}
char *basename(const char *path) {
    const char *slash;
    if (!path || !*path) return strdup(".");
    slash = strrchr(path, '/');
    return strdup(slash ? slash + 1 : path);
}

/* ===== getopt_long ===== */
int optind = 1;
int opterr = 1;
int optopt = 0;
char *optarg = NULL;
static const char *opt_next = NULL; /* inside current short-option cluster */

void optreset(void) { optind = 1; opt_next = NULL; }

static const char *find_short(const char *optstring, int c) {
    const char *p = optstring;
    if (!optstring) return NULL;
    if (p[0] == ':' || p[0] == '+' || p[0] == '-') p++;
    for (; *p; p++) if (*p == (char)c) return p;
    return NULL;
}

int getopt(int argc, char *argv[], const char *optstring) {
    return getopt_long(argc, argv, optstring, NULL, NULL);
}

int getopt_long_only(int argc, char *argv[], const char *optstring,
                     const struct option *longopts, int *longindex) {
    return getopt_long(argc, argv, optstring, longopts, longindex);
}

int getopt_long(int argc, char *argv[], const char *optstring,
                const struct option *longopts, int *longindex) {
    const char *elem;
    if (!argv || argc <= 1) return -1;
    if (optind < 1) optind = 1;

    /* Short-option cluster continuation. */
    if (opt_next && *opt_next) {
        int c = (unsigned char)*opt_next;
        const char *spec = find_short(optstring, c);
        if (!spec) { optopt = c; opt_next++; return '?'; }
        if (spec[1] == ':') {
            if (opt_next[1]) { optarg = (char *)opt_next + 1; opt_next = NULL; optind++; return c; }
            if (optind + 1 < argc) { optarg = argv[optind + 1]; optind += 2; opt_next = NULL; return c; }
            optopt = c; opt_next = NULL; optind++;
            return (optstring && optstring[0] == ':') ? ':' : '?';
        }
        optarg = NULL;
        opt_next++;
        { int r = c; if (!*opt_next) { opt_next = NULL; optind++; } (void)r; return c; }
    }

    /* GNU-style permutation: move the next option element forward. */
    while (optind < argc) {
        elem = argv[optind];
        if (elem && elem[0] == ',' ) { /* never */ }
        if (elem && elem[0] == '-' && elem[1] != '\0') break;
        if (elem && strcmp(elem, "--") == 0) break;
        /* non-option: look ahead for an option */
        {
            int j, moved = 0;
            for (j = optind + 1; j < argc; j++) {
                const char *e2 = argv[j];
                if (e2 && e2[0] == '-' && e2[1] != '\0') {
                    char *tmp = argv[optind];
                    int k;
                    for (k = optind; k < j; k++) argv[k] = argv[k + 1];
                    argv[j] = tmp;
                    moved = 1;
                    break;
                }
                if (e2 && strcmp(e2, "--") == 0) break;
            }
            if (!moved) return -1;
        }
    }
    if (optind >= argc) return -1;
    elem = argv[optind];

    if (strcmp(elem, "--") == 0) { optind++; return -1; }

    if (elem[0] == '-' && elem[1] == '-') {
        /* long option */
        const char *name = elem + 2;
        const char *eq = strchr(name, '=');
        size_t nlen = eq ? (size_t)(eq - name) : strlen(name);
        const struct option *found = NULL;
        int found_idx = -1, matches = 0, i;
        if (longopts) {
            for (i = 0; longopts[i].name; i++) {
                if (strncmp(name, longopts[i].name, nlen) == 0 &&
                    strlen(longopts[i].name) == nlen) { found = &longopts[i]; found_idx = i; matches = 1; break; }
                if (strncmp(name, longopts[i].name, nlen) == 0) { found = &longopts[i]; found_idx = i; matches++; }
            }
        }
        if (!found || matches > 1) { optopt = 0; optind++; return '?'; }
        if (longindex) *longindex = found_idx;
        if (found->has_arg == required_argument) {
            if (eq) optarg = (char *)eq + 1;
            else if (optind + 1 < argc) optarg = argv[optind + 1];
            else { optopt = found->val; optind++; return (optstring && optstring[0] == ':') ? ':' : '?'; }
            optind += eq ? 1 : 2;
        } else if (found->has_arg == optional_argument) {
            optarg = eq ? (char *)eq + 1 : NULL;
            optind++;
        } else {
            if (eq) { optopt = found->val; optind++; return '?'; }
            optarg = NULL;
            optind++;
        }
        if (found->flag) { *found->flag = found->val; return 0; }
        return found->val;
    }

    /* short option cluster start */
    {
        int c = (unsigned char)elem[1];
        const char *spec = find_short(optstring, c);
        if (!spec) { optopt = c; optind++; return '?'; }
        if (spec[1] == ':') {
            if (elem[2] != '\0') { optarg = (char *)elem + 2; optind++; return c; }
            if (optind + 1 < argc) { optarg = argv[optind + 1]; optind += 2; return c; }
            optopt = c; optind++;
            return (optstring && optstring[0] == ':') ? ':' : '?';
        }
        optarg = NULL;
        opt_next = elem + 2;
        if (!*opt_next) { opt_next = NULL; optind++; }
        return c;
    }
}

/* ===== locale ===== */
char *setlocale(int category, const char *locale) {
    (void)category; (void)locale;
    return "C";
}
struct lconv { char *decimal_point; char *thousands_sep; char *grouping; };
struct lconv *localeconv(void) {
    static struct lconv conv;
    conv.decimal_point = ".";
    conv.thousands_sep = "";
    conv.grouping = "";
    return &conv;
}

/* ===== time ===== */
static int is_leap(long y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static void fill_tm(struct tm *tm, time_t t) {
    long days = (long)(t / 86400L);
    long secs = (long)(t % 86400L);
    long z, era, doe, yoe, y, doy, mp, d, m;
    static const int mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int mon;
    if (secs < 0) { secs += 86400; days--; }
    z = days + 719468L;
    era = (z >= 0 ? z : z - 146096L) / 146097L;
    doe = z - era * 146097L;
    yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365*yoe + yoe/4 - yoe/100);
    mp = (5*doy + 2)/153;
    d = doy - (153*mp + 2)/5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    tm->tm_sec = (int)secs % 60;
    tm->tm_min = (int)(secs / 60) % 60;
    tm->tm_hour = (int)(secs / 3600);
    tm->tm_mday = (int)d;
    tm->tm_mon = (int)m - 1;
    tm->tm_year = (int)y - 1900;
    tm->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    tm->tm_yday = 0;
    for (mon = 0; mon < tm->tm_mon; mon++) {
        tm->tm_yday += mdays[mon];
        if (mon == 1 && is_leap(y)) tm->tm_yday++;
    }
    tm->tm_yday += tm->tm_mday - 1;
    tm->tm_isdst = 0;
    tm->tm_gmtoff = 0;
    tm->tm_zone = "UTC";
}
time_t time(time_t *tloc) {
    if (tloc) *tloc = 0;
    return 0;
}
clock_t clock(void) { return 0; }
double difftime(time_t t1, time_t t0) { return (double)(t1 - t0); }
struct tm *localtime(const time_t *tp) {
    static struct tm tmv;
    fill_tm(&tmv, tp ? *tp : 0);
    return &tmv;
}
struct tm *gmtime(const time_t *tp) { return localtime(tp); }
time_t mktime(struct tm *tm) { (void)tm; return 0; }
int clock_gettime(int clk_id, struct timespec *tp) {
    (void)clk_id;
    if (tp) { tp->tv_sec = 0; tp->tv_nsec = 0; }
    return 0;
}
size_t strftime(char *s, size_t maxsize, const char *format, const struct tm *tm) {
    size_t n = 0;
    const char *p = format;
    static const char *wdays[] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    static const char *mons[] = {"January","February","March","April","May","June","July","August","September","October","November","December"};
    if (!s || maxsize == 0 || !format || !tm) return 0;
    while (*p) {
        char tmp[64];
        const char *text = NULL;
        if (*p != '%') { if (n + 1 < maxsize) s[n++] = *p; p++; continue; }
        p++;
        switch (*p) {
            case 'Y': snprintf(tmp, sizeof(tmp), "%04d", tm->tm_year + 1900); text = tmp; break;
            case 'y': snprintf(tmp, sizeof(tmp), "%02d", (tm->tm_year + 1900) % 100); text = tmp; break;
            case 'm': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mon + 1); text = tmp; break;
            case 'd': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mday); text = tmp; break;
            case 'H': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_hour); text = tmp; break;
            case 'M': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_min); text = tmp; break;
            case 'S': snprintf(tmp, sizeof(tmp), "%02d", tm->tm_sec); text = tmp; break;
            case 'j': snprintf(tmp, sizeof(tmp), "%03d", tm->tm_yday + 1); text = tmp; break;
            case 'p': text = tm->tm_hour < 12 ? "AM" : "PM"; break;
            case 'a': text = wdays[tm->tm_wday]; break;
            case 'b': case 'h': text = mons[tm->tm_mon]; break;
            case 'A': text = wdays[tm->tm_wday]; break;
            case 'B': text = mons[tm->tm_mon]; break;
            case 'F': snprintf(tmp, sizeof(tmp), "%04d-%02d-%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday); text = tmp; break;
            case 'T': snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec); text = tmp; break;
            case '%': text = "%"; break;
            default: text = ""; break;
        }
        if (*p) p++;
        if (text) { size_t tl = strlen(text); size_t i; for (i = 0; i < tl && n + 1 < maxsize; i++) s[n++] = text[i]; }
    }
    s[n] = '\0';
    return n;
}

/* ===== signal stubs ===== */
static sighandler_t handlers[32];
sighandler_t signal(int signum, sighandler_t handler) {
    sighandler_t old = SIG_DFL;
    if (signum > 0 && signum < 32) { old = handlers[signum]; handlers[signum] = handler; }
    return old;
}
int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    if (oldact) memset(oldact, 0, sizeof(*oldact));
    if (act && signum > 0 && signum < 32) handlers[signum] = act->sa_handler;
    return 0;
}
int sigemptyset(sigset_t *set) { if (set) *set = 0; return 0; }
int sigfillset(sigset_t *set) { if (set) *set = ~0UL; return 0; }
int sigaddset(sigset_t *set, int signum) { if (set && signum > 0 && signum < 64) *set |= (1UL << (signum - 1)); return 0; }
int sigdelset(sigset_t *set, int signum) { if (set && signum > 0 && signum < 64) *set &= ~(1UL << (signum - 1)); return 0; }
int sigismember(const sigset_t *set, int signum) {
    if (!set || signum < 1 || signum >= 64) return 0;
    return (*set & (1UL << (signum - 1))) != 0;
}
int sigprocmask(int how, const sigset_t *set, sigset_t *oldset) {
    (void)how; (void)set;
    if (oldset) *oldset = 0;
    return 0;
}
int raise(int sig) { (void)sig; return 0; }
int kill(pid_t pid, int sig) { (void)pid; (void)sig; return 0; }
int sigpending(sigset_t *set) { if (set) *set = 0; return 0; }
int sigsuspend(const sigset_t *mask) { (void)mask; return -1; }

/* ===== termios stubs ===== */
int tcgetattr(int fd, struct termios *tp) {
    (void)fd;
    if (!tp) { errno = EINVAL; return -1; }
    memset(tp, 0, sizeof(*tp));
    tp->c_lflag = ICANON | ECHO | ISIG;
    tp->c_iflag = ICRNL;
    tp->c_oflag = OPOST;
    tp->c_cflag = CS8 | CREAD;
    tp->c_cc[VMIN] = 1;
    tp->c_cc[VTIME] = 0;
    tp->c_ispeed = B9600;
    tp->c_ospeed = B9600;
    return 0;
}
int tcsetattr(int fd, int action, const struct termios *tp) { (void)fd;(void)action;(void)tp; return 0; }
int tcsetpgrp(int fd, pid_t pgrp) { (void)fd;(void)pgrp; return 0; }
pid_t tcgetpgrp(int fd) { (void)fd; return 1; }
int tcsendbreak(int fd, int duration) { (void)fd;(void)duration; return 0; }
int tcdrain(int fd) { (void)fd; return 0; }
int tcflush(int fd, int q) { (void)fd;(void)q; return 0; }
int cfgetispeed(const struct termios *tp) { return tp ? (int)tp->c_ispeed : B0; }
int cfsetispeed(struct termios *tp, speed_t speed) { if (tp) tp->c_ispeed = speed; return 0; }
int cfgetospeed(const struct termios *tp) { return tp ? (int)tp->c_ospeed : B0; }
int cfsetospeed(struct termios *tp, speed_t speed) { if (tp) tp->c_ospeed = speed; return 0; }
void cfmakeraw(struct termios *tp) {
    if (tp) memset(tp, 0, sizeof(*tp));
}

/* ===== passwd stubs ===== */
static struct passwd pw_root = {(char *)"root", (char *)"x", 0, 0, (char *)"root", (char *)"/", (char *)"/bin/sh"};
static int pwent_done = 0;
struct passwd *getpwnam(const char *name) {
    (void)name;
    return &pw_root;
}
struct passwd *getpwuid(uid_t uid) { (void)uid; return &pw_root; }
struct passwd *getpwent(void) {
    if (pwent_done) return NULL;
    pwent_done = 1;
    return &pw_root;
}
void setpwent(void) { pwent_done = 0; }
void endpwent(void) { pwent_done = 0; }

/* ===== glob stub ===== */
int glob(const char *pattern, int flags, void *errfunc, glob_t *pglob) {
    (void)pattern; (void)flags; (void)errfunc;
    if (pglob) { pglob->gl_pathc = 0; pglob->gl_pathv = NULL; pglob->gl_offs = 0; }
    return GLOB_NOMATCH;
}
void globfree(glob_t *pglob) { (void)pglob; }
