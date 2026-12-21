/* DeltaOS entry wrapper for GNU nano.
 * crt0 calls int delta_main(unsigned drive); nano's main is nano_main().
 * delta_prog_args() (SYS_GET_ARGS) returns the shell tail after the
 * optional device argument as one space-separated string (128 bytes in
 * the kernel), NOT including argv[0]. Parse it into argv[1..]. */
#include <stdlib.h>
#include <string.h>

extern int nano_main(int argc, char **argv);
extern void meteorit_tui_shutdown(void);
extern unsigned delta_prog_args(char *buffer, unsigned capacity);

#define MAX_ARGS 32
#define ARG_BUF_SIZE 256

int delta_main(unsigned drive) {
    static char args[ARG_BUF_SIZE];
    static char *argv[MAX_ARGS];

    (void)drive;
    if (getenv("TERM") == NULL)
        putenv("TERM=vt220");

    memset(args, 0, sizeof(args));
    (void)delta_prog_args(args, sizeof(args));

    argv[0] = "nano";
    int argc = 1;
    char *p = args;
    while (*p && argc < MAX_ARGS - 1) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    argv[argc] = NULL;
    {
        int rc = nano_main(argc, argv);
        meteorit_tui_shutdown();
        return rc;
    }
}
