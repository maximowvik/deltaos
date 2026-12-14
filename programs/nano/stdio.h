#ifndef DELTA_NANO_STDIO_H
#define DELTA_NANO_STDIO_H
#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>
typedef struct FILE FILE;
struct FILE {
    int fd;              /* >=3: descriptor from open(); 0/1/2: std streams */
    int kind;            /* 0 = fd-backed file, 1 = stdin, 2 = stdout/stderr */
    int eof_seen;
    int error_seen;
    int unread;          /* one pushed-back byte for ungetc(), -1 if none */
    char *name;          /* owned copy for fopen() streams (or NULL) */
};
extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;
#define EOF (-1)
#define BUFSIZ 8192
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define FILENAME_MAX 1024
#define L_tmpnam 1024
#define TMP_MAX 10000
#ifndef P_tmpdir
#define P_tmpdir "/tmp/"
#endif
FILE *fopen(const char *filename, const char *mode);
FILE *fdopen(int fd, const char *mode);
int fclose(FILE *stream);
int fflush(FILE *stream);
int feof(FILE *stream);
int ferror(FILE *stream);
void clearerr(FILE *stream);
int fileno(FILE *stream);
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
int fgetc(FILE *stream);
int getc(FILE *stream);
int getc_unlocked(FILE *stream);
int ungetc(int c, FILE *stream);
int fputc(int c, FILE *stream);
int putc(int c, FILE *stream);
int putc_unlocked(int c, FILE *stream);
int putchar(int c);
int puts(const char *s);
char *fgets(char *s, int size, FILE *stream);
int fseek(FILE *stream, long offset, int whence);
long ftell(FILE *stream);
void rewind(FILE *stream);
int fseeko(FILE *stream, off_t offset, int whence);
off_t ftello(FILE *stream);
int setvbuf(FILE *stream, char *buf, int mode, size_t size);
void setbuf(FILE *stream, char *buf);
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2
int fprintf(FILE *stream, const char *format, ...);
int printf(const char *format, ...);
int sprintf(char *str, const char *format, ...);
int snprintf(char *str, size_t size, const char *format, ...);
int vfprintf(FILE *stream, const char *format, va_list ap);
int vprintf(const char *format, va_list ap);
int vsprintf(char *str, const char *format, va_list ap);
int vsnprintf(char *str, size_t size, const char *format, va_list ap);
int asprintf(char **strp, const char *format, ...);
int vasprintf(char **strp, const char *format, va_list ap);
void perror(const char *s);
int remove(const char *filename);
int rename(const char *oldpath, const char *newpath);
char *tmpnam(char *s);
FILE *tmpfile(void);
#endif
