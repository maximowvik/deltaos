#include "../include/stdio.h"
#include "../include/stdlib.h"
#include "../include/string.h"
#include "../include/ctype.h"
#include "../include/errno.h"
#include "../include/unistd.h"
#include "../include/fcntl.h"
#include "../include/sys/stat.h"
#include "../include/sys/mman.h"
#include "../include/sys/time.h"
#include "../include/time.h"
#include <stdint.h>
#include "libdelta.h"

int errno;
static char *empty_environ = 0;
char **environ = &empty_environ;

/* ===== heap / process ===== */
void *malloc(size_t size)
{
    void *p;
    if (size == 0) size = 1;
    p = delta_alloc((unsigned)size);
    if (!p) errno = ENOMEM;
    return p;
}
void free(void *ptr) { delta_free(ptr); }
void *calloc(size_t n, size_t size)
{
    size_t total;
    void *p;
    if (size && n > (size_t)-1 / size) { errno = ENOMEM; return 0; }
    total = n * size;
    p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}
void *realloc(void *ptr, size_t size)
{
    void *p;
    if (!ptr) return malloc(size);
    if (!size) { free(ptr); return 0; }
    p = delta_realloc(ptr, (unsigned)size);
    if (!p) errno = ENOMEM;
    return p;
}
void abort(void) { delta_exit(); for (;;) { } }
void exit(int status) { (void)status; delta_exit(); for (;;) { } }
void _exit(int status) { (void)status; delta_exit(); for (;;) { } }
char *getenv(const char *name) { (void)name; return 0; }
int setenv(const char *n, const char *v, int o) { (void)n; (void)v; (void)o; return -1; }
int unsetenv(const char *n) { (void)n; return 0; }
int system(const char *c) { (void)c; errno = ENOSYS; return -1; }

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

/* ===== numeric ===== */
static int digit_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}
long long strtoll(const char *s, char **end, int base)
{
    const unsigned char *p = (const unsigned char *)s;
    int neg = 0, any = 0;
    unsigned long long v = 0;
    if (!s) { if (end) *end = (char *)s; return 0; }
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
        v = v * (unsigned)base + (unsigned)d;
    }
    if (end) *end = (char *)(any ? p : (const unsigned char *)s);
    if (!any) return 0;
    return neg ? -(long long)v : (long long)v;
}
unsigned long long strtoull(const char *s, char **end, int base)
{
    long long v = strtoll(s, end, base);
    return (unsigned long long)v;
}
long strtol(const char *s, char **end, int base) { return (long)strtoll(s, end, base); }
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
long long atoll(const char *s) { return strtoll(s, 0, 10); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }
long atol(const char *s) { return strtol(s, 0, 10); }
double strtod(const char *s, char **end)
{
    const unsigned char *p = (const unsigned char *)s;
    int neg = 0;
    double v = 0.0, scale = 1.0;
    while (isspace(*p)) p++;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    while (isdigit(*p)) { v = v * 10.0 + (*p - '0'); p++; }
    if (*p == '.') {
        p++;
        while (isdigit(*p)) { scale /= 10.0; v += (*p - '0') * scale; p++; }
    }
    if (end) *end = (char *)p;
    return neg ? -v : v;
}
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
static unsigned long rng = 12345;
int rand(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (int)(rng & 0x7fffffff); }
void srand(unsigned int seed) { rng = seed ? seed : 1; }
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    unsigned char *b = (unsigned char *)base;
    for (size_t i = 1; i < n; i++) {
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0) {
            unsigned char *a = b + (j - 1) * size;
            unsigned char *c = b + j * size;
            for (size_t k = 0; k < size; k++) { unsigned char t = a[k]; a[k] = c[k]; c[k] = t; }
            j--;
        }
    }
}

/* ===== POSIX syscall wrappers ===== */
int open(const char *path, int flags, ...)
{
    int fd = delta_posix_open(path, flags);
    if (fd < 0) errno = EBADF;
    return fd;
}
int close(int fd) { return delta_posix_close(fd); }
ssize_t read(int fd, void *buf, size_t count) { return (ssize_t)delta_posix_read(fd, buf, (unsigned)count); }
ssize_t write(int fd, const void *buf, size_t count) { return (ssize_t)delta_posix_write(fd, buf, (unsigned)count); }
off_t lseek(int fd, off_t off, int whence) { return delta_posix_lseek(fd, off, whence); }
pid_t fork(void) { return delta_posix_fork(); }
int execv(const char *path, char *const argv[]) { (void)argv; return delta_posix_exec(path); }
int execve(const char *p, char *const a[], char *const e[]) { (void)a; (void)e; return delta_posix_exec(p); }
pid_t waitpid(pid_t pid, int *st, int opt) { return delta_posix_waitpid(pid, st, opt); }
pid_t wait(int *st) { return delta_posix_waitpid(-1, st, 0); }
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    return delta_mmap(addr, (unsigned)len, prot, flags, fd, (unsigned)off);
}
int munmap(void *a, size_t l) { return delta_munmap(a, (unsigned)l); }
int ioctl(int fd, int req, void *arg) { return delta_ioctl(fd, req, arg); }
pid_t getpid(void) { return delta_getpid(); }
pid_t getppid(void) { return delta_getppid(); }
int usleep(unsigned int usec) { delta_sleep(usec / 1000u ? usec / 1000u : 1u); return 0; }
unsigned int sleep(unsigned int sec) { delta_sleep(sec * 1000u); return 0; }
int access(const char *path, int mode)
{
    unsigned size = 0;
    int is_dir = 0;
    (void)mode;
    return fs_stat(path, &size, &is_dir) ? 0 : -1;
}
int isatty(int fd) { return fd >= 0 && fd <= 2; }
char *getcwd(char *buf, size_t size)
{
    if (!buf || size == 0) return 0;
    if (!delta_get_cwd(buf, (unsigned)size)) { buf[0] = 0; return 0; }
    return buf;
}
int chdir(const char *p) { (void)p; errno = ENOSYS; return -1; }
int unlink(const char *p) { return fs_unlink(p) ? 0 : -1; }
int rmdir(const char *p) { (void)p; errno = ENOSYS; return -1; }
int fsync(int fd) { (void)fd; return 0; }
time_t time(time_t *out)
{
    time_t t = (time_t)delta_time();
    if (out) *out = t;
    return t;
}
int gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    if (!tv) return -1;
    tv->tv_sec = (time_t)delta_time();
    tv->tv_usec = 0;
    return 0;
}
int stat(const char *path, struct stat *st)
{
    unsigned size = 0;
    int is_dir = 0;
    if (!st) return -1;
    if (!fs_stat(path, &size, &is_dir)) return -1;
    st->st_size = size;
    st->st_mode = is_dir ? S_IFDIR : S_IFREG;
    return 0;
}
int mkdir(const char *path, mode_t mode) { (void)mode; return fs_mkdir(path) ? 0 : -1; }

/* ===== stdio ===== */
struct delta_compat_file { int fd; int eof; int err; };
static struct delta_compat_file stdin_file = { 0, 0, 0 };
static struct delta_compat_file stdout_file = { 1, 0, 0 };
static struct delta_compat_file stderr_file = { 2, 0, 0 };
FILE *stdin = &stdin_file;
FILE *stdout = &stdout_file;
FILE *stderr = &stderr_file;

FILE *fopen(const char *path, const char *mode)
{
    int flags = O_RDONLY;
    int fd;
    struct delta_compat_file *f;
    if (!path || !mode) return 0;
    if (strchr(mode, 'w')) flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (strchr(mode, 'a')) flags = O_WRONLY | O_CREAT | O_APPEND;
    else if (strchr(mode, '+')) flags = O_RDWR;
    fd = delta_posix_open(path, flags);
    if (fd < 0) return 0;
    f = (struct delta_compat_file *)malloc(sizeof(*f));
    if (!f) { delta_posix_close(fd); return 0; }
    f->fd = fd; f->eof = 0; f->err = 0;
    return f;
}
int fclose(FILE *f)
{
    int r;
    if (!f) return EOF;
    r = delta_posix_close(f->fd);
    if (f != stdin && f != stdout && f != stderr) free(f);
    return r == 0 ? 0 : EOF;
}
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *f)
{
    size_t total, got = 0;
    unsigned char *p = (unsigned char *)ptr;
    if (!f || !ptr) return 0;
    total = size * nmemb;
    while (got < total) {
        int n = delta_posix_read(f->fd, p + got, (unsigned)(total - got));
        if (n <= 0) { f->eof = 1; break; }
        got += (size_t)n;
    }
    return size ? got / size : 0;
}
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f)
{
    size_t total, put = 0;
    const unsigned char *p = (const unsigned char *)ptr;
    if (!f || !ptr) return 0;
    total = size * nmemb;
    while (put < total) {
        int n = delta_posix_write(f->fd, p + put, (unsigned)(total - put));
        if (n <= 0) { f->err = 1; break; }
        put += (size_t)n;
    }
    return size ? put / size : 0;
}
int fseek(FILE *f, long off, int whence) { return lseek(f ? f->fd : -1, off, whence) < 0 ? -1 : 0; }
long ftell(FILE *f) { return lseek(f ? f->fd : -1, 0, SEEK_CUR); }
int fflush(FILE *f) { (void)f; return 0; }
int fgetc(FILE *f)
{
    unsigned char c;
    if (!f || delta_posix_read(f->fd, &c, 1) != 1) { if (f) f->eof = 1; return EOF; }
    return (int)c;
}
int getc(FILE *f) { return fgetc(f); }
int fputc(int c, FILE *f)
{
    unsigned char ch = (unsigned char)c;
    if (!f || delta_posix_write(f->fd, &ch, 1) != 1) return EOF;
    return ch;
}
int putc(int c, FILE *f) { return fputc(c, f); }
char *fgets(char *s, int size, FILE *f)
{
    int i = 0;
    if (!s || size <= 0) return 0;
    while (i + 1 < size) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    s[i] = 0;
    return i ? s : 0;
}
int fputs(const char *s, FILE *f) { return s && fwrite(s, 1, strlen(s), f) == strlen(s) ? 0 : EOF; }
int puts(const char *s) { return fputs(s, stdout) == 0 && fputc('\n', stdout) != EOF ? 0 : EOF; }
int putchar(int c) { return fputc(c, stdout); }
int getchar(void) { return fgetc(stdin); }
void perror(const char *s)
{
    if (s) { fputs(s, stderr); fputs(": ", stderr); }
    fputs(strerror(errno), stderr);
    fputc('\n', stderr);
}

static void out_ch(char *buf, size_t cap, size_t *pos, char c)
{
    if (*pos + 1 < cap) buf[*pos] = c;
    (*pos)++;
}
static void out_str(char *buf, size_t cap, size_t *pos, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) out_ch(buf, cap, pos, s[i]);
}
static void out_pad(char *buf, size_t cap, size_t *pos, char c, int n)
{
    while (n-- > 0) out_ch(buf, cap, pos, c);
}
static int slen(const char *s) { return s ? (int)strlen(s) : 0; }
static void fmt_uint(char *tmp, int *len, unsigned long long v, unsigned base, int upper)
{
    const char *d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[32];
    int n = 0;
    if (v == 0) rev[n++] = '0';
    while (v) { rev[n++] = d[v % base]; v /= base; }
    for (int i = 0; i < n; i++) tmp[i] = rev[n - 1 - i];
    *len = n;
}
int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap)
{
    size_t pos = 0;
    if (!fmt) { if (cap) buf[0] = 0; return 0; }
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { out_ch(buf, cap, &pos, *p); continue; }
        p++;
        if (*p == '%') { out_ch(buf, cap, &pos, '%'); continue; }
        int zero = 0, width = 0;
        if (*p == '0') { zero = 1; p++; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        int is_long = 0;
        if (*p == 'l') { is_long = 1; p++; if (*p == 'l') { is_long = 2; p++; } }
        if (*p == 'z') { is_long = 1; p++; }
        if (*p == 's') {
            const char *s = va_arg(ap, const char *);
            int n = slen(s);
            if (!s) s = "(null)";
            if (width > n) out_pad(buf, cap, &pos, ' ', width - n);
            out_str(buf, cap, &pos, s, (size_t)n);
        } else if (*p == 'c') {
            char c = (char)va_arg(ap, int);
            out_ch(buf, cap, &pos, c);
        } else if (*p == 'd' || *p == 'i') {
            long long v = is_long == 2 ? va_arg(ap, long long) :
                          is_long ? (long long)va_arg(ap, long) : (long long)va_arg(ap, int);
            char tmp[32]; int tl;
            unsigned long long uv;
            int neg = v < 0;
            if (neg) uv = (unsigned long long)(-(v + 1)) + 1ULL; else uv = (unsigned long long)v;
            fmt_uint(tmp, &tl, uv, 10, 0);
            int total = tl + neg;
            if (width > total) out_pad(buf, cap, &pos, zero ? '0' : ' ', width - total);
            if (neg) out_ch(buf, cap, &pos, '-');
            out_str(buf, cap, &pos, tmp, (size_t)tl);
        } else if (*p == 'u' || *p == 'x' || *p == 'X' || *p == 'p') {
            unsigned long long v;
            if (*p == 'p') v = (unsigned long long)(uintptr_t)va_arg(ap, void *);
            else if (is_long == 2) v = va_arg(ap, unsigned long long);
            else if (is_long) v = va_arg(ap, unsigned long);
            else v = va_arg(ap, unsigned int);
            char tmp[40]; int tl;
            fmt_uint(tmp, &tl, v, (*p == 'u' || *p == 'p') ? 10 : 16, *p == 'X');
            if (width > tl) out_pad(buf, cap, &pos, zero ? '0' : ' ', width - tl);
            if (*p == 'p') out_str(buf, cap, &pos, "0x", 2);
            out_str(buf, cap, &pos, tmp, (size_t)tl);
        } else {
            out_ch(buf, cap, &pos, '%');
            if (*p) out_ch(buf, cap, &pos, *p);
        }
    }
    if (cap) buf[pos < cap ? pos : cap - 1] = 0;
    return (int)pos;
}
int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}
int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, (size_t)0x7fffffff, fmt, ap);
    va_end(ap);
    return r;
}
int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    char buf[1024];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
    return fwrite(buf, 1, (size_t)n, f) == (size_t)n ? n : -1;
}
int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}
int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int printf(const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}
