#ifndef SHELL_H
#define SHELL_H

#include "drivers/system/power.h"

/* Command backend for the user-space command interpreter
 * (programs/deltaos_comand_line_interpretator/*.c → /system/bin/
 * deltaos_comand_line_interpretator.elf). The console UI (prompt, line
 * editor, history, scroll) lives in DeltaTerminal (cmd.elf); it forwards finished command
 * lines to the interpreter over DeltaIPC, and the
 * kernel backend prints the startup summary/banner (shell_boot) and executes
 * command lines (shell_run_command) via SYS_SHELL_INIT/SYS_SHELL_CMD. */

/* Print the startup summary and banner, initialise ACPI and set the FS
 * output writer. Called once from DeltaTerminal via SYS_SHELL_INIT. */
void shell_boot(void);

/* Execute a command line and refresh the status bar. Called via
 * SYS_SHELL_CMD. Returns 0. */
int shell_run_command(const char *cmd);

/* Diagnostics/debug commands moved out of the interactive shell into
 * testmenu.elf. Called via SYS_SHELL_INFO (cmd = "sched", "proc", ...).
 * Returns 1 when the command was handled, 0 for an unknown one. */
int shell_info_execute(const char *cmd);

/* Fallback in-kernel interactive shell, used only when the user-space
 * shell program cannot be loaded (e.g. CD-only boot without programs). */
void shell_main(void);

/* Ctrl+C: завершить процесс pid (children=0) или всех его детей
 * (children=1). Возвращает число завершённых процессов. */
int shell_interrupt(int pid, int children);

#endif /* SHELL_H */
