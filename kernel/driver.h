#ifndef DELTA_DRIVER_H
#define DELTA_DRIVER_H

#include <stdint.h>

/* Lightweight in-kernel driver registry for DeltaOS delta_driver_load/unload
 * (TODO 1.8.2). Drivers are built into the kernel image; load() activates a
 * built-in driver by name/path and creates its device nodes, unload() removes
 * them when no descriptor is open. */

#define DELTA_DRIVER_MAX 8
#define DELTA_DRIVER_NAME_MAX 32

void driver_init(void);
int driver_load(const char *path_or_name);
int driver_unload(int id);
int driver_active(int id);
int driver_count(void);
int driver_shutdown_all(void);

#endif /* DELTA_DRIVER_H */
