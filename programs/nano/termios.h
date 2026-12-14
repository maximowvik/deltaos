#ifndef DELTA_NANO_TERMIOS_H
#define DELTA_NANO_TERMIOS_H
#include <sys/types.h>
typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int speed_t;
struct termios {
    tcflag_t c_iflag;
    tcflag_t c_oflag;
    tcflag_t c_cflag;
    tcflag_t c_lflag;
    cc_t c_cc[32];
    speed_t c_ispeed;
    speed_t c_ospeed;
};
#define VINTR 0
#define VQUIT 1
#define VERASE 2
#define VKILL 3
#define VEOF 4
#define VTIME 5
#define VMIN 6
#define VSWTC 7
#define VSTART 8
#define VSTOP 9
#define VSUSP 10
#define VEOL 11
#define VREPRINT 12
#define VDISCARD 13
#define VWERASE 14
#define VLNEXT 15
#define VEOL2 16
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define TCSANOW_OLD 0
#define ISIG 00001u
#define ICANON 00002u
#define ECHO 00010u
#define ECHOE 00020u
#define ECHOK 00040u
#define ECHONL 00100u
#define NOFLSH 00200u
#define TOSTOP 00400u
#define IEXTEN 0100000u
#define IXON 02000u
#define IXOFF 010000u
#define ICRNL 00400u
#define INLCR 00100u
#define IGNCR 00200u
#define OPOST 00001u
#define ONLCR 00004u
#define CSIZE 00060u
#define CS8 00060u
#define PARENB 00400u
#define CREAD 00200u
#define HUPCL 01000u
#define CLOCAL 04000u
#define B0 0u
#define B9600 015u
int tcgetattr(int fd, struct termios *termios_p);
int tcsetattr(int fd, int optional_actions, const struct termios *termios_p);
int tcsetpgrp(int fd, pid_t pgrp);
pid_t tcgetpgrp(int fd);
int tcsendbreak(int fd, int duration);
int tcdrain(int fd);
int tcflush(int fd, int queue_selector);
int cfgetispeed(const struct termios *termios_p);
int cfsetispeed(struct termios *termios_p, speed_t speed);
int cfgetospeed(const struct termios *termios_p);
int cfsetospeed(struct termios *termios_p, speed_t speed);
void cfmakeraw(struct termios *termios_p);
#define TCIFLUSH 0
#define TCOFLUSH 1
#define TCIOFLUSH 2
#endif
