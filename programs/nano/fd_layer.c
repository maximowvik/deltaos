/* fd + FILE layer over DeltaOS whole-file syscalls.
 *
 * open() loads the entire file into memory (fs_file_read); fwrite()
 * appends into the buffer; fclose()/fflush() of a writable descriptor
 * writes the whole buffer back (fs_file_write creates/truncates).
 * fds 0/1/2 are the console streams. stat() is emulated by probing
 * with fs_file_read (there is no stat syscall): existence + size. */
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>

extern int fs_file_read(const char *path, void *buffer, unsigned capacity,
                        unsigned *out_len);
extern int fs_file_write(const char *path, const void *buffer, unsigned length);
extern int fs_stat(const char *path, unsigned *size, int *is_dir);
extern void delta_vga_print(const char *s);
extern void delta_serial_print(const char *s);
extern int errno;

#define MAX_FDS 24
#define MAX_FILE_BYTES (1024u * 1024u * 3u)

typedef struct {
    int used;
    int can_read, can_write, append, trunc;
    char *path;
    unsigned char *data;
    unsigned size, cap, pos;
    int dirty;
} fdent_t;

static fdent_t fds[MAX_FDS];

static FILE delta_stdin_obj = {0, 1, 0, 0, -1, NULL};
static FILE delta_stdout_obj = {1, 2, 0, 0, -1, NULL};
static FILE delta_stderr_obj = {2, 2, 0, 0, -1, NULL};
FILE *stdin = &delta_stdin_obj;
FILE *stdout = &delta_stdout_obj;
FILE *stderr = &delta_stderr_obj;

static int fd_valid(int fd) { return fd >= 3 && fd < MAX_FDS && fds[fd].used; }

static int fd_grow(fdent_t *e, unsigned need) {
    unsigned ncap;
    unsigned char *nd;
    if (need <= e->cap) return 0;
    if (need > MAX_FILE_BYTES) { errno = ENOSPC; return -1; }
    ncap = e->cap ? e->cap : 512;
    while (ncap < need) ncap *= 2;
    if (ncap > MAX_FILE_BYTES) ncap = MAX_FILE_BYTES;
    nd = realloc(e->data, ncap);
    if (!nd) { errno = ENOMEM; return -1; }
    memset(nd + e->cap, 0, ncap - e->cap);
    e->data = nd;
    e->cap = ncap;
    return 0;
}

static int fd_flush(fdent_t *e) {
    if (!e->used || !e->can_write || e->path == NULL) return 0;
    if (!e->dirty && !e->trunc) return 0;
    if (!fs_file_write(e->path, e->data ? e->data : (const unsigned char *)"", e->size)) {
        errno = EIO;
        return -1;
    }
    e->dirty = 0;
    e->trunc = 0;
    return 0;
}

/* Probe a path: returns 1 and *size_out if a readable regular file
 * exists. Directories and missing paths return 0. */
static int probe_file(const char *path, unsigned *size_out) {
    static const unsigned caps[] = {4096, 65536, 262144, 1048576};
    unsigned i, len = 0;
    if (!path || !*path) return 0;
    for (i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        unsigned char *buf = malloc(caps[i]);
        if (!buf) return 0;
        int ok = fs_file_read(path, buf, caps[i], &len);
        free(buf);
        if (ok) { *size_out = len; return 1; }
    }
    return 0;
}

static int looks_like_dir(const char *path) {
    size_t n;
    if (!path) return 0;
    if (path[0] == '.' && (path[1] == '\0' || (path[1] == '/' && path[2] == '\0'))) return 1;
    if (path[0] == '/' && path[1] == '\0') return 1;
    n = strlen(path);
    return n > 0 && path[n - 1] == '/';
}

static void fill_stat(struct stat *st, unsigned size, int is_dir) {
    memset(st, 0, sizeof(*st));
    st->st_mode = is_dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    st->st_nlink = 1;
    st->st_uid = 0;
    st->st_gid = 0;
    st->st_size = (off_t)size;
    st->st_blksize = 512;
    st->st_blocks = (size + 511) / 512;
}

int stat(const char *path, struct stat *buf) {
    unsigned size = 0;
    if (!path || !buf) { errno = EINVAL; return -1; }
    if (probe_file(path, &size)) { fill_stat(buf, size, 0); return 0; }
    if (looks_like_dir(path)) { fill_stat(buf, 0, 1); return 0; }
    errno = ENOENT;
    return -1;
}

int lstat(const char *path, struct stat *buf) { return stat(path, buf); }

int fstat(int fd, struct stat *buf) {
    if (!buf) { errno = EINVAL; return -1; }
    if (fd >= 0 && fd < 3) { fill_stat(buf, 0, 0); buf->st_mode = S_IFCHR | 0666; return 0; }
    if (!fd_valid(fd)) { errno = EBADF; return -1; }
    fill_stat(buf, fds[fd].size, 0);
    return 0;
}

int access(const char *pathname, int mode) {
    unsigned size = 0;
    (void)mode;
    if (!pathname || !*pathname) { errno = ENOENT; return -1; }
    if (probe_file(pathname, &size)) return 0;
    if (looks_like_dir(pathname)) return 0;
    if (mode == F_OK) {
        struct stat st;
        if (stat(pathname, &st) == 0) return 0;
    }
    errno = ENOENT;
    return -1;
}

int open(const char *pathname, int flags, ...) {
    mode_t mode = 0;
    va_list ap;
    int acc = flags & O_ACCMODE;
    int fd = -1, i;
    fdent_t *e;
    unsigned len = 0;

    va_start(ap, flags);
    if (flags & O_CREAT) mode = va_arg(ap, mode_t);
    va_end(ap);
    (void)mode;

    if (!pathname || !*pathname) { errno = ENOENT; return -1; }
    if (strcmp(pathname, "/dev/tty") == 0 || strcmp(pathname, "/dev/stdin") == 0 ||
        strcmp(pathname, "/dev/stdout") == 0 || strcmp(pathname, "/dev/stderr") == 0) {
        /* Console device: map to std streams. */
        if (strcmp(pathname, "/dev/tty") == 0) return 0;
        if (strcmp(pathname, "/dev/stdin") == 0) return 0;
        if (pathname[5] == 's' && pathname[6] == 't' && pathname[7] == 'd') {
            /* /dev/stdout or /dev/stderr */
            return strstr(pathname, "err") ? 2 : 1;
        }
        return 0;
    }

    for (i = 3; i < MAX_FDS; i++) if (!fds[i].used) { fd = i; break; }
    if (fd < 0) { errno = EMFILE; return -1; }
    e = &fds[fd];
    memset(e, 0, sizeof(*e));
    e->used = 1;
    e->can_read = (acc != O_WRONLY);
    e->can_write = (acc != O_RDONLY);
    e->append = (flags & O_APPEND) != 0;
    e->trunc = (flags & O_TRUNC) != 0;
    e->path = strdup(pathname);
    if (!e->path) { e->used = 0; errno = ENOMEM; return -1; }

    /* Load existing contents when readable or appending. Allocate the
     * exact size reported by SYS_STAT instead of MAX_FILE_BYTES: the nano
     * arena is 2 MiB, so a 3 MiB probe allocation always failed and every
     * file opened via a command-line argument came up empty. */
    if (e->can_read || e->append) {
        unsigned fsize = 0;
        int is_dir = 0;
        if (fs_stat(pathname, &fsize, &is_dir) && !is_dir &&
            fsize > 0 && fsize <= MAX_FILE_BYTES) {
            unsigned char *buf = malloc(fsize);
            if (buf) {
                len = 0;
                if (fs_file_read(pathname, buf, fsize, &len)) {
                    if (fd_grow(e, len ? len : 1) == 0) {
                        memcpy(e->data, buf, len);
                        e->size = len;
                    }
                }
                free(buf);
            }
        }
    }
    if ((flags & O_CREAT) && (flags & O_EXCL) && !(flags & O_TRUNC)) {
        unsigned sz = 0;
        if (probe_file(pathname, &sz)) {
            /* Already exists: O_EXCL failure. But our in-memory copy may
             * be the just-created empty file if load failed ENOENT.
             * probe_file succeeds only if the file really exists. */
            free(e->path); free(e->data); memset(e, 0, sizeof(*e));
            errno = EEXIST;
            return -1;
        }
    }
    if (e->trunc) { e->size = 0; e->pos = 0; e->dirty = 1; }
    if (e->append) { e->pos = e->size; e->dirty = 1; }
    return fd;
}

int creat(const char *pathname, mode_t mode) {
    (void)mode;
    return open(pathname, O_WRONLY | O_CREAT | O_TRUNC, 0644);
}

int close(int fd) {
    fdent_t *e;
    if (fd < 3) return 0;
    if (!fd_valid(fd)) { errno = EBADF; return -1; }
    e = &fds[fd];
    int rc = fd_flush(e);
    free(e->path);
    free(e->data);
    memset(e, 0, sizeof(*e));
    return rc;
}

ssize_t read(int fd, void *buf, size_t count) {
    fdent_t *e;
    unsigned avail;
    if (!buf && count) { errno = EINVAL; return -1; }
    if (fd < 3) return 0; /* stdin: nano reads keys via curses */
    if (!fd_valid(fd)) { errno = EBADF; return -1; }
    e = &fds[fd];
    if (!e->can_read) { errno = EBADF; return -1; }
    if (e->pos >= e->size) return 0;
    avail = e->size - e->pos;
    if (count > avail) count = avail;
    memcpy(buf, e->data + e->pos, count);
    e->pos += (unsigned)count;
    return (ssize_t)count;
}

ssize_t write(int fd, const void *buf, size_t count) {
    fdent_t *e;
    if (!buf && count) { errno = EINVAL; return -1; }
    if (fd == 1 || fd == 2) {
        /* Console output: NUL-terminate into a scratch copy. */
        static char tmp[1025];
        unsigned n = count < 1024 ? (unsigned)count : 1024;
        unsigned done = 0;
        while (done < count) {
            unsigned chunk = count - done < n ? (unsigned)(count - done) : n;
            memcpy(tmp, (const char *)buf + done, chunk);
            tmp[chunk] = '\0';
            if (fd == 2) delta_serial_print(tmp); else delta_vga_print(tmp);
            done += chunk;
        }
        return (ssize_t)count;
    }
    if (!fd_valid(fd)) { errno = EBADF; return -1; }
    e = &fds[fd];
    if (!e->can_write) { errno = EBADF; return -1; }
    if (e->append) e->pos = e->size;
    if (fd_grow(e, e->pos + (unsigned)count) < 0) return -1;
    memcpy(e->data + e->pos, buf, count);
    e->pos += (unsigned)count;
    if (e->pos > e->size) e->size = e->pos;
    e->dirty = 1;
    return (ssize_t)count;
}

off_t lseek(int fd, off_t offset, int whence) {
    fdent_t *e;
    long np;
    if (!fd_valid(fd)) { errno = EBADF; return -1; }
    e = &fds[fd];
    if (whence == SEEK_SET) np = offset;
    else if (whence == SEEK_CUR) np = (long)e->pos + offset;
    else if (whence == SEEK_END) np = (long)e->size + offset;
    else { errno = EINVAL; return -1; }
    if (np < 0) { errno = EINVAL; return -1; }
    e->pos = (unsigned)np;
    return (off_t)np;
}

int fcntl(int fd, int cmd, ...) {
    va_list ap;
    (void)fd;
    va_start(ap, cmd);
    va_end(ap);
    if (cmd == F_GETFL) return O_RDWR;
    return 0;
}

int isatty(int fd) { return (fd >= 0 && fd < 3) ? 1 : 0; }

int fsync(int fd) {
    if (fd_valid(fd)) return fd_flush(&fds[fd]);
    return 0;
}

int fdatasync(int fd) { return fsync(fd); }

int dup(int oldfd) {
    (void)oldfd;
    errno = ENOSYS;
    return -1;
}

int dup2(int oldfd, int newfd) {
    (void)oldfd; (void)newfd;
    errno = ENOSYS;
    return -1;
}

int pipe(int pipefd[2]) {
    (void)pipefd;
    errno = ENOSYS;
    return -1;
}

uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }
pid_t getpid(void) { return 1; }
pid_t getppid(void) { return 0; }

int gethostname(char *name, size_t len) {
    if (!name || !len) return -1;
    const char *h = "deltaos";
    size_t i = 0;
    while (h[i] && i + 1 < len) { name[i] = h[i]; i++; }
    name[i] = '\0';
    return 0;
}

char *getcwd(char *buf, size_t size) {
    if (!buf || size < 2) { errno = ERANGE; return NULL; }
    buf[0] = '/';
    buf[1] = '\0';
    return buf;
}

int chdir(const char *path) {
    (void)path;
    errno = ENOSYS;
    return -1;
}

int unlink(const char *pathname) {
    (void)pathname;
    errno = ENOENT;
    return -1;
}

int rmdir(const char *pathname) {
    (void)pathname;
    errno = ENOSYS;
    return -1;
}

int flock(int fd, int operation) {
    (void)fd; (void)operation;
    return 0;
}

unsigned int sleep(unsigned int seconds) {
    volatile unsigned long i, n = (unsigned long)seconds * 2000000UL;
    for (i = 0; i < n; i++) { }
    return 0;
}

int usleep(useconds_t usec) {
    volatile unsigned long i, n = (unsigned long)usec * 2000UL;
    for (i = 0; i < n; i++) { }
    return 0;
}

char *ttyname(int fd) {
    (void)fd;
    return "/dev/tty";
}

long pathconf(const char *path, int name) {
    (void)path;
    if (name == _PC_PATH_MAX) return 4096;
    return -1;
}

long fpathconf(int fd, int name) {
    (void)fd;
    if (name == _PC_PATH_MAX) return 4096;
    return -1;
}

int ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    void *argp;
    (void)fd;
    va_start(ap, request);
    argp = va_arg(ap, void *);
    va_end(ap);
    if (request == 0x541Cul /* TIOCLINUX */) {
        if (argp) *(int *)argp = 0;
        return 0;
    }
    return -1; /* VT_GETSTATE etc.: not a Linux VT */
}

/* ---- FILE layer ---- */

static FILE *file_alloc(int fd) {
    FILE *f = malloc(sizeof(FILE));
    if (!f) return NULL;
    f->fd = fd;
    f->kind = 0;
    f->eof_seen = 0;
    f->error_seen = 0;
    f->unread = -1;
    f->name = NULL;
    return f;
}

FILE *fopen(const char *filename, const char *mode) {
    int flags = 0, fd;
    const char *p = mode ? mode : "r";
    int plus = strchr(p, '+') != NULL;
    if (p[0] == 'r') flags = plus ? O_RDWR : O_RDONLY;
    else if (p[0] == 'w') flags = plus ? O_RDWR : O_WRONLY;
    else if (p[0] == 'a') flags = (plus ? O_RDWR : O_WRONLY) | O_APPEND;
    else { errno = EINVAL; return NULL; }
    if (p[0] == 'w') flags |= O_CREAT | O_TRUNC;
    if (p[0] == 'a') flags |= O_CREAT;
    fd = open(filename, flags, 0644);
    if (fd < 0) return NULL;
    {
        FILE *f = file_alloc(fd);
        if (!f) { close(fd); return NULL; }
        f->name = strdup(filename);
        return f;
    }
}

FILE *fdopen(int fd, const char *mode) {
    (void)mode;
    if (fd < 0) { errno = EBADF; return NULL; }
    if (fd < 3) {
        if (fd == 0) return stdin;
        if (fd == 1) return stdout;
        return stderr;
    }
    return file_alloc(fd);
}

int fileno(FILE *stream) {
    if (!stream) { errno = EINVAL; return -1; }
    return stream->fd;
}

int fclose(FILE *stream) {
    int rc = 0;
    if (!stream) { errno = EINVAL; return EOF; }
    if (stream == stdin || stream == stdout || stream == stderr) return 0;
    if (stream->fd >= 3) {
        if (fflush(stream) == EOF) rc = EOF;
        if (close(stream->fd) < 0 && rc == 0) rc = EOF;
    }
    free(stream->name);
    free(stream);
    return rc;
}

int fflush(FILE *stream) {
    if (!stream) return 0;
    if (stream == stdin) return 0;
    if (stream == stdout || stream == stderr) return 0;
    if (stream->fd >= 3 && fd_valid(stream->fd)) {
        if (fd_flush(&fds[stream->fd]) < 0) { stream->error_seen = 1; return EOF; }
    }
    return 0;
}

int feof(FILE *stream) { return stream ? stream->eof_seen : 0; }
int ferror(FILE *stream) { return stream ? stream->error_seen : 0; }
void clearerr(FILE *stream) {
    if (stream) { stream->eof_seen = 0; stream->error_seen = 0; }
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
    size_t total, got;
    if (!ptr || !stream || size == 0 || nmemb == 0) return 0;
    total = size * nmemb;
    if (stream->fd < 3) { stream->eof_seen = 1; return 0; }
    {
        ssize_t r = read(stream->fd, ptr, total);
        if (r < 0) { stream->error_seen = 1; return 0; }
        got = (size_t)r;
        if (got < total) stream->eof_seen = 1;
        return got / size;
    }
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
    size_t total;
    ssize_t r;
    if (!ptr || !stream || size == 0 || nmemb == 0) return 0;
    total = size * nmemb;
    r = write(stream->fd, ptr, total);
    if (r < 0) { stream->error_seen = 1; return 0; }
    return (size_t)r / size;
}

int fgetc(FILE *stream) {
    unsigned char c;
    ssize_t r;
    if (!stream) return EOF;
    if (stream->unread >= 0) {
        int v = stream->unread;
        stream->unread = -1;
        stream->eof_seen = 0;
        return v;
    }
    if (stream->fd < 3) { stream->eof_seen = 1; return EOF; }
    r = read(stream->fd, &c, 1);
    if (r == 1) return c;
    if (r == 0) stream->eof_seen = 1; else stream->error_seen = 1;
    return EOF;
}

int getc(FILE *stream) { return fgetc(stream); }
int getc_unlocked(FILE *stream) { return fgetc(stream); }

int ungetc(int c, FILE *stream) {
    if (!stream || c == EOF) return EOF;
    stream->unread = c;
    stream->eof_seen = 0;
    return c;
}

int fputc(int c, FILE *stream) {
    unsigned char uc = (unsigned char)c;
    ssize_t r;
    if (!stream) return EOF;
    r = write(stream->fd, &uc, 1);
    if (r < 0) { stream->error_seen = 1; return EOF; }
    return c;
}

int putc(int c, FILE *stream) { return fputc(c, stream); }
int putc_unlocked(int c, FILE *stream) { return fputc(c, stream); }
int putchar(int c) { return fputc(c, stdout); }
int puts(const char *s) {
    if (!s) return EOF;
    if (fwrite(s, 1, strlen(s), stdout) < strlen(s)) return EOF;
    return fputc('\n', stdout);
}

char *fgets(char *s, int size, FILE *stream) {
    int i = 0;
    if (!s || !stream || size <= 0) return NULL;
    if (size == 1) { s[0] = '\0'; return s; }
    while (i < size - 1) {
        int c = fgetc(stream);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    s[i] = '\0';
    return s;
}

int fseek(FILE *stream, long offset, int whence) {
    if (!stream || stream->fd < 3) return -1;
    stream->eof_seen = 0;
    return lseek(stream->fd, offset, whence) < 0 ? -1 : 0;
}

long ftell(FILE *stream) {
    if (!stream || stream->fd < 3) return -1;
    return (long)lseek(stream->fd, 0, SEEK_CUR);
}

void rewind(FILE *stream) {
    if (stream && stream->fd >= 3) (void)lseek(stream->fd, 0, SEEK_SET);
    if (stream) { stream->eof_seen = 0; }
}

int fseeko(FILE *stream, off_t offset, int whence) { return fseek(stream, (long)offset, whence); }
off_t ftello(FILE *stream) { return (off_t)ftell(stream); }

int setvbuf(FILE *stream, char *buf, int mode, size_t size) {
    (void)stream; (void)buf; (void)mode; (void)size;
    return 0;
}

void setbuf(FILE *stream, char *buf) {
    (void)stream; (void)buf;
}

/* Internal flush helper used by libc_port rename()/remove(). */
int delta_fd_flush_path(const char *path) {
    (void)path;
    return 0;
}
