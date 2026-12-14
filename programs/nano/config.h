#ifndef DELTA_NANO_CONFIG_H
#define DELTA_NANO_CONFIG_H
/* Handcrafted configure output for the DeltaOS port of GNU nano 9.3.
 * Equivalent upstream build: ./configure --enable-tiny --disable-utf8
 * --disable-nls (see vendor/nano/configure.ac).  Tiny disables the
 * file browser, colours/nanorc, spell/justify/execute tools, mouse and
 * histories, which keeps the bare-metal port within DeltaOS limits. */
#define NANO_TINY 1
#define NDEBUG 1
#define PACKAGE_NAME "GNU nano"
#define PACKAGE_STRING "GNU nano 9.3"
#define PACKAGE_VERSION "9.3"
#define VERSION "9.3"
#define LOCALEDIR "/share/locale"
#define SYSCONFDIR "/etc"
#define HAVE_LIMITS_H 1
#define HAVE_PWD_H 1
#define HAVE_TERMIOS_H 1
#define HAVE_NCURSES_H 1
#include <regex.h>
#define NANO_REG_EXTENDED REG_EXTENDED
#endif
