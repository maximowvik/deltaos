#include "../include/string.h"
#include "../include/strings.h"
#include "../include/ctype.h"
#include "../include/stdlib.h"

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}
void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;
    if (d < s) { while (n--) *d++ = *s++; }
    else { d += n; s += n; while (n--) *--d = *--s; }
    return dst;
}
void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    while (n--) *d++ = (unsigned char)c;
    return dst;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    while (n--) { if (*x != *y) return (int)*x - (int)*y; x++; y++; }
    return 0;
}
void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s && s[n]) n++; return n; }
size_t strnlen(const char *s, size_t maxlen)
{
    size_t n = 0;
    while (n < maxlen && s[n]) n++;
    return n;
}
char *strchr(const char *s, int c)
{
    if (!s) return 0;
    do { if (*s == (char)c) return (char *)s; } while (*s++);
    return 0;
}
char *strrchr(const char *s, int c)
{
    const char *last = 0;
    if (!s) return 0;
    for (;;) {
        if (*s == (char)c) last = s;
        if (!*s) break;
        s++;
    }
    return (char *)last;
}
char *strcpy(char *d, const char *s)
{
    char *r = d;
    while ((*d++ = *s++)) { }
    return r;
}
char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s)
{
    size_t n = strlen(d);
    strcpy(d + n, s);
    return d;
}
char *strncat(char *d, const char *s, size_t n)
{
    size_t len = strlen(d), i = 0;
    while (i < n && s[i]) d[len++] = s[i++];
    d[len] = 0;
    return d;
}
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        if (!a[i]) break;
    }
    return 0;
}
char *strstr(const char *h, const char *n)
{
    size_t nl;
    if (!h || !n) return 0;
    if (!*n) return (char *)h;
    nl = strlen(n);
    for (size_t i = 0; h[i]; i++) {
        size_t j = 0;
        while (j < nl && h[i + j] == n[j]) j++;
        if (j == nl) return (char *)(h + i);
    }
    return 0;
}
char *strdup(const char *s)
{
    size_t n;
    char *p;
    if (!s) return 0;
    n = strlen(s) + 1;
    p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strndup(const char *s, size_t n)
{
    size_t len = 0;
    char *p;
    if (!s) return 0;
    while (len < n && s[len]) len++;
    p = (char *)malloc(len + 1);
    if (!p) return 0;
    memcpy(p, s, len);
    p[len] = 0;
    return p;
}
static char *strtok_save;
char *strtok(char *s, const char *delim)
{
    char *p = s ? s : strtok_save;
    if (!p) return 0;
    while (*p && strchr(delim, *p)) p++;
    if (!*p) { strtok_save = p; return 0; }
    {
        char *start = p;
        while (*p && !strchr(delim, *p)) p++;
        if (*p) { *p = 0; strtok_save = p + 1; }
        else strtok_save = p;
        return start;
    }
}
char *strerror(int e)
{
    switch (e) {
    case 0: return "Success";
    case 2: return "No such file or directory";
    case 9: return "Bad file descriptor";
    case 12: return "Out of memory";
    case 13: return "Permission denied";
    case 22: return "Invalid argument";
    case 38: return "Function not implemented";
    default: return "Error";
    }
}
size_t strspn(const char *s, const char *a)
{
    size_t n = 0;
    while (s[n] && strchr(a, s[n])) n++;
    return n;
}
size_t strcspn(const char *s, const char *r)
{
    size_t n = 0;
    while (s[n] && !strchr(r, s[n])) n++;
    return n;
}
char *strpbrk(const char *s, const char *a)
{
    if (!s || !a) return 0;
    for (; *s; s++) if (strchr(a, *s)) return (char *)s;
    return 0;
}
int strcasecmp(const char *a, const char *b)
{
    unsigned char ca, cb;
    do {
        ca = (unsigned char)tolower((unsigned char)*a++);
        cb = (unsigned char)tolower((unsigned char)*b++);
    } while (ca && ca == cb);
    return (int)ca - (int)cb;
}
int strncasecmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (ca != cb || !ca) return (int)ca - (int)cb;
    }
    return 0;
}
int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
void bcopy(const void *src, void *dst, size_t n) { memmove(dst, src, n); }
void bzero(void *s, size_t n) { memset(s, 0, n); }
char *index(const char *s, int c) { return strchr(s, c); }
char *rindex(const char *s, int c) { return strrchr(s, c); }
