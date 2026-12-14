#ifndef DELTA_NANO_SYS_IOCTL_H
#define DELTA_NANO_SYS_IOCTL_H
#include <sys/types.h>
struct winsize {
    unsigned short ws_row;
    unsigned short ws_col;
    unsigned short ws_xpixel;
    unsigned short ws_ypixel;
};
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#define TIOCGWINSZ_OLD 0x5401
/* Linux console keyboard modifier query used by nano's winio.c. */
#define TIOCLINUX 0x541C
#define KDGKBMODE 0x4B44
#define KDSKBMODE 0x4B45
/* Implemented by programs/nano/fd_layer.c; declared here because winio.c
 * includes only <sys/ioctl.h> for the Linux modifier query. */
int ioctl(int fd, unsigned long request, ...);
#endif
