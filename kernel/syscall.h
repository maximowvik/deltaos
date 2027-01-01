#ifndef DELTA_SYSCALL_H
#define DELTA_SYSCALL_H

#include "kernel/acpi_bridge.h"

/* System-call interface between the kernel and user ELF programs
 * (the ELF programs in programs/, loaded by kernel/elf.c). Invocation:
 * syscall with the call number in RAX and arguments in RDI, RSI, RDX,
 * R10, R8; the result comes back in RAX (RCX/R11 are clobbered by the
 * instruction). Return path is SYSRETQ with IRETQ fallback.
 *
 * This header is shared: the kernel implements the calls in
 * kernel/syscall.c and user programs include it via the libdelta shim.
 * Keep the numbers in sync here only. */

#define SYS_EXIT                1  /* terminate the program, return to shell */
#define SYS_PUT_CELL            2  /* (x, y, char, fg, bg) */
#define SYS_SCREEN_COLS         3  /* -> visible console columns */
#define SYS_SCREEN_ROWS         4  /* -> visible console rows */
#define SYS_POLL_KEY            5  /* -> key code (ps2.h) or 0 */
#define SYS_CLEAR_SCREEN        6
#define SYS_CURSOR_VISIBILITY   7  /* (visible) */
#define SYS_WRITE_STRING        8  /* (const char *) VGA console output */
#define SYS_WRITE_SERIAL        9  /* (const char *) COM1 output */
#define SYS_BLOCK_READ          10 /* (drive, lba, buffer) -> 1 ok */
#define SYS_BLOCK_WRITE         11 /* (drive, lba, buffer) -> 1 ok */
#define SYS_BLOCK_PRESENT       12 /* (drive) -> 1 present */
#define SYS_BLOCK_SECTOR_COUNT  13 /* (drive) -> sectors, 0 absent */
#define SYS_BLOCK_MODEL         14 /* (drive, buffer, capacity) */
#define SYS_FS_INVALIDATE       15 /* (drive) drop cached FS state */
#define SYS_GET_CUR_DRIVE       16 /* -> shell's current physical drive */
#define SYS_DRIVE_FOR_LETTER    17 /* (letter) -> slot or -1 */
#define SYS_BLOCK_LETTER        18 /* (drive) -> 'A'..'Z' or 0 */
#define SYS_FILE_READ           19 /* (path, buffer, capacity, *out_len) -> 1 ok */
#define SYS_FILE_WRITE          20 /* (path, buffer, length) -> 1 ok */
#define SYS_GET_MODS            21 /* -> keyboard modifier flags (MOD_*) */
#define SYS_GET_ARGS            22 /* (buffer, capacity) -> copies arg string */

/* Standard services for general program use (TODO 1.2.4). Numbers are
 * append-only: never renumber the calls above. */

#define SYS_GET_TIME            23 /* -> Unix time in seconds (local RTC), 0 on error */
#define SYS_GET_DATETIME        24 /* (struct sys_datetime *) -> 1 ok */
#define SYS_GETPID              25 /* -> current process id (kernel/process.c) */
#define SYS_SLEEP               26 /* (milliseconds) busy-wait on PIT channel 2 */
#define SYS_YIELD               27 /* cooperative yield; -> 0 after reschedule */
#define SYS_MEM_ALLOC           28 /* (size) -> kernel heap pointer or 0 */
#define SYS_MEM_FREE            29 /* (ptr) */
#define SYS_MEM_REALLOC         30 /* (ptr, size) -> pointer or 0 */
#define SYS_OPEN                31 /* (path, flags) -> fd >= 3 or -1 */
#define SYS_READ                32 /* (fd, buffer, count) -> bytes or -1; fd 0 = keyboard */
#define SYS_WRITE               33 /* (fd, buffer, count) -> bytes or -1 */
#define SYS_CLOSE               34 /* (fd) -> 0 or -1 */
#define SYS_LSEEK               35 /* (fd, offset, whence) -> new offset or -1 */
#define SYS_STAT                36 /* (path, *size, *is_dir) -> 1 ok */
#define SYS_UNLINK              37 /* (path) -> 1 ok (files and empty dirs) */
#define SYS_MKDIR               38 /* (path) -> 1 ok */
#define SYS_RENAME              39 /* (old, new) -> 1 ok, same volume */
#define SYS_SET_CURSOR          40 /* (x, y) -> place console cursor */
#define SYS_SCREEN_SAVE         41 /* save console contents + cursor */
#define SYS_SCREEN_RESTORE      42 /* restore saved console contents + cursor */
#define SYS_WAIT_KEY            43 /* blocking: -> key code (ps2.h), mods via SYS_GET_MODS */
#define SYS_READ_DIR            44 /* (path, dirents, max) -> entries or -1 */
#define SYS_MOUSE_STATE         45 /* (struct sys_mouse_info *) -> 1 */
#define SYS_GET_CWD             46 /* (buffer, capacity) -> length */

/* Process management (TODO 1.5.1, user-space fork/exec isolation). */
#define SYS_GETPPID             47 /* — -> parent pid (0 for init) */
#define SYS_SETPGID             48 /* (pid, pgid) -> 0/-1; pid 0 = current, pgid 0 = pid */
#define SYS_GETPGID             49 /* (pid) -> pgid/-1; pid 0 = current */
#define SYS_FORK                50 /* — -> child pid in parent, 0 in child, -1 error */
#define SYS_EXEC                51 /* (path) -> replaces image; only returns -1 on error */
#define SYS_WAIT                52 /* (pid, *status) -> reaped pid, -1 no child */

/* Threads, TLS and synchronization (TODO 1.5.2). */
#define SYS_THREAD_CREATE       65 /* (start, arg, trampoline) -> tid/-1 */
#define SYS_THREAD_EXIT         66 /* (status) -> terminates current thread */
#define SYS_THREAD_JOIN         67 /* (tid, *status) -> 0/-1 */
#define SYS_THREAD_SELF         68 /* — -> current tid */
#define SYS_THREAD_DETACH       69 /* (tid) -> 0/-1 */
#define SYS_TLS_GET             70 /* (key) -> value (keys 0..15) */
#define SYS_TLS_SET             71 /* (key, value) -> 0/-1 */
#define SYS_MUTEX_CREATE        72 /* — -> handle/-1 */
#define SYS_MUTEX_LOCK          73 /* (handle) -> 0/-1 (blocking) */
#define SYS_MUTEX_TRYLOCK       74 /* (handle) -> 0/-1 */
#define SYS_MUTEX_UNLOCK        75 /* (handle) -> 0/-1 */
#define SYS_MUTEX_DESTROY       76 /* (handle) -> 0/-1 */
#define SYS_SEM_CREATE          77 /* (initial) -> handle/-1 */
#define SYS_SEM_WAIT            78 /* (handle) -> 0/-1 (blocking) */
#define SYS_SEM_TRYWAIT         79 /* (handle) -> 0/-1 */
#define SYS_SEM_POST            80 /* (handle) -> 0/-1 */
#define SYS_SEM_DESTROY         81 /* (handle) -> 0/-1 */

/* IPC (TODO 1.6.1): pipes, signals, shared memory, message queues. */
#define SYS_PIPE                82 /* (int fds[2]) -> 0/-1 */
#define SYS_SIGNAL              83 /* (sig, handler) -> 0/-1 */
#define SYS_KILL                84 /* (pid, sig) -> 0/-1; pid 0 = current */
#define SYS_SHM_CREATE          85 /* (key, size) -> shmid/-1 */
#define SYS_SHM_ATTACH          86 /* (shmid) -> user virtual addr/0 */
#define SYS_SHM_DETACH          87 /* (addr) -> 0/-1 */
#define SYS_SHM_DESTROY         88 /* (shmid) -> 0/-1 */
#define SYS_MQ_CREATE           89 /* (key) -> mqid/-1 */
#define SYS_MQ_SEND             90 /* (mqid, type, buf, len) -> 0/-1 */
#define SYS_MQ_RECV             91 /* (mqid, type, buf, cap) -> len/-1 */
#define SYS_MQ_DESTROY          92 /* (mqid) -> 0/-1 */

/* Interactive shell front-end support
 * (programs/deltaos_comand_line_interpretator). */
#define SYS_GET_CURSOR          93 /* -> packed cursor (x | y<<16) */
#define SYS_SHELL_INIT          94 /* — -> print shell banner/summary, init ACPI */
#define SYS_SHELL_CMD           95 /* (const char *line) -> execute a shell command */
#define SYS_UI_POLL             96 /* — -> drain mouse/status, return wheel delta */
#define SYS_SCROLL              97 /* (lines) -> scroll console history; 0 = live */

/* VFS / typed objects (TODO 1.7.1). */
#define SYS_DELTA_STAT          98 /* (path, object_info_t *) -> 1/0 */
#define SYS_DELTA_GET_TYPE      99 /* (path) -> object_type_t (0 = unknown) */

/* Devices / block devices (TODO 1.7.5). Numbers are append-only. */
#define SYS_DELTA_DEVICE_OPEN        100 /* (path, flags) -> fd/-1 */
#define SYS_DELTA_DEVICE_READ        101 /* (fd, buf, count) -> bytes/-1 */
#define SYS_DELTA_DEVICE_WRITE       102 /* (fd, buf, count) -> bytes/-1 */
#define SYS_DELTA_DEVICE_IOCTL       103 /* (fd, request, arg) -> 0/-1 */
#define SYS_DELTA_DEVICE_CLOSE       104 /* (fd) -> 0/-1 */
#define SYS_DELTA_BLOCKDEV_OPEN      105 /* (path) -> fd/-1 */
#define SYS_DELTA_BLOCKDEV_READ      106 /* (fd, buf, blocks, off_lo, off_hi) -> blocks/-1 */
#define SYS_DELTA_BLOCKDEV_WRITE     107 /* (fd, buf, blocks, off_lo, off_hi) -> blocks/-1 */
#define SYS_DELTA_BLOCKDEV_FLUSH     108 /* (fd) -> 0/-1 */
#define SYS_DELTA_BLOCKDEV_CLOSE     109 /* (fd) -> 0/-1 */
#define SYS_DELTA_BLOCKDEV_INFO      110 /* (fd, blockdev_info_t *) -> 1/0 */
#define SYS_BLOCK_KIND               111 /* (drive) -> enum block_kind */
#define SYS_BLOCK_NAME               112 /* (drive, buffer, capacity) -> writes name */
#define SYS_BLOCK_PART_NAME          113 /* (drive, part, buffer, cap) -> writes part name */
#define SYS_GET_CWD_LOCATOR          114 /* (buffer, capacity) -> length; "sda1:/path" */

/* POSIX compatibility layer (TODO 1.8.1). Numbers are append-only. */
#define SYS_MMAP                     115 /* (const struct sys_mmap_args *) -> addr / 0 */
#define SYS_MUNMAP                   116 /* (addr, length) -> 0 / -1 */
#define SYS_IOCTL                    117 /* (fd, request, arg) -> 0 / -1 */

/* DeltaOS-specific calls (TODO 1.8.2). Numbers are append-only. */
#define SYS_DELTA_SPAWN              118 /* (path, drive) -> pid / -1 */
#define SYS_DELTA_IPC_SEND           119 /* (pid, type, data, len) -> 0 / -1 */
#define SYS_DELTA_IPC_RECV           120 /* (type, data, capacity) -> len / -1 */
#define SYS_DELTA_CREATE_FILE        121 /* (path, mode) -> 0 / -1 */
#define SYS_DELTA_CREATE_DIRECTORY   122 /* (path, mode) -> 0 / -1 */
#define SYS_DELTA_CREATE_DEVICE      123 /* (path, dev, mode) -> 0 / -1 */
#define SYS_DELTA_CREATE_BLOCKDEV    124 /* (path, dev, mode) -> 0 / -1 */
#define SYS_DELTA_DRIVER_LOAD        125 /* (path_or_name) -> driver id / -1 */
#define SYS_DELTA_DRIVER_UNLOAD      126 /* (id) -> 0 / -1 */
#define SYS_BSOD                     127 /* (uint32_t code) -> does not return */
#define SYS_SELFTEST                 128 /* (selftest id) -> 0 pass, 1 fail, 2 skip, -1 unknown */
#define SYS_SET_PROG_ARGS            129 /* (const char *args) -> 0/-1; args for self-spawn/exec */

/* User-space drivers (TODO 2.1.2). Numbers are append-only. */
#define SYS_USERDRV_REGISTER         130 /* (name, version, path, api_ver, max_restarts) -> id/-1 */
#define SYS_USERDRV_LOAD             131 /* (name, arg) -> pid/-1 */
#define SYS_USERDRV_UNLOAD           132 /* (name) -> 0/-1 */
#define SYS_USERDRV_INFO             133 /* (name, struct sys_userdrv_info *) -> 1/0 */

#define USRDRV_ABI_VERSION           1u
#define USRDRV_NAME_MAX              32u
#define USRDRV_VERSION_MAX           16u
#define USRDRV_PATH_MAX              64u
#define USRDRV_RESTART_LIMIT         8u
#define USRDRV_STATE_STOPPED         0
#define USRDRV_STATE_RUNNING         1
#define USRDRV_STATE_CRASHED         2
#define USRDRV_STATE_FAILED          3
#define USRDRV_MSG_UNLOAD            0x55AAu

/* Linux Driver Compatibility Layer (TODO 2.2.1). Numbers are append-only. */
#define SYS_LXMOD_REGISTER           134 /* (const struct sys_lxmod_desc *) -> id/-1 */
#define SYS_LXMOD_LOAD               135 /* (name) -> 0/-1 (с зависимостями) */
#define SYS_LXMOD_UNLOAD             136 /* (name) -> 0/-1 */
#define SYS_LXMOD_INFO               137 /* (name, struct sys_lxmod_info *) -> 1/0 */

/* Hardware access for user-space driver processes (driver_id > 0).
 * Ordinary processes receive -1 from these calls. */
#define SYS_DRV_PCI_FIND             138 /* (vendor, device) -> packed bus/dev/fn or -1 */
#define SYS_DRV_PCI_READ             139 /* (packed, offset) -> 32-bit config value */
#define SYS_DRV_PCI_WRITE            140 /* (packed, offset, value) -> 0/-1 */
#define SYS_DRV_IO_READ              141 /* (port, width 1/2/4) -> value or -1 */
#define SYS_DRV_IO_WRITE             142 /* (port, width, value) -> 0/-1 */
#define SYS_DRV_MMIO_MAP             143 /* (phys_lo, phys_hi, length) -> user virt or 0 */
#define SYS_DRV_DMA_ALLOC            144 /* (length, uint32_t *phys_out) -> user virt or 0 */
#define SYS_DRV_FB_GET               145 /* (struct sys_drv_fb_info *) -> 1 active / 0 none */
#define SYS_DRV_FB_SET               146 /* (const struct sys_drv_fb_info *) -> 0/-1 */
#define SYS_DRV_PCI_FIND_CLASS       147 /* (class_code=(base<<16)|(sub<<8)|progif, index) -> packed or -1 */
#define SYS_DRV_PKG_COUNT            148 /* () -> number of /system/drivers packages */
#define SYS_DRV_PKG_INFO             149 /* (index, struct sys_drv_pkg_info *) -> 1/0 */
#define SYS_DRV_PKG_LOAD             150 /* (name, fatal) -> 0/-1 */
#define SYS_DRV_PKG_UNLOAD           151 /* (name) -> 0/-1 */
#define SYS_HW_MATCH                 152 /* (spec) -> 1 present / 0 absent / -1 bad spec */
#define SYS_DRV_PKG_DEPS_MAX         4u
#define SYS_DRV_PKG_DEP_NAME_MAX     20u
/* Аргумент spawn (drive) для фонового hot-plug наблюдателя delta-driver. */
#define DRV_PKG_HOTPLUG_ARG          0x48504C47u
#define SYS_PUT_CELL_CP              153 /* (x, y, unicode cp, fg, bg) */
#define SYS_SHELL_INFO               154 /* (const char *cmd) -> 1 handled / 0 unknown */

/* DRM/KMS (TODO 4.1.1). Numbers are append-only. */
#define SYS_DRM_INFO                 155 /* (card, struct sys_drm_info *) -> 1/0 */
#define SYS_DRM_MODE_GET             156 /* (card, index, struct sys_drm_mode *) -> 1/0 */
#define SYS_DRM_SET_MODE             157 /* (card, const struct sys_drm_mode_req *) -> 0/-1 */
#define SYS_DRM_FB_CREATE            158 /* (card, const struct sys_drm_fb_req *) -> id/-1 */
#define SYS_DRM_FB_DESTROY           159 /* (card, id) -> 0/-1 */
#define SYS_DRM_FB_INFO              160 /* (card, id, struct sys_drm_fb_info *) -> 1/0 */
#define SYS_DRM_FB_MAP               161 /* (card, id) -> user virtual addr / 0 */
#define SYS_DRM_FB_UNMAP             162 /* (card, id, addr) -> 0/-1 */
#define SYS_DRM_FLIP                 163 /* (card, id, flags) -> 0/-1 */

/* External USB host-controller bridge (TODO 2.3.6). The UHCI + HID
 * driver moves out of the kernel into a user-space package; these calls
 * let it claim the controller and feed devices/keys back. */
#define SYS_DRV_USB_CLAIM            164 /* () -> 0/-1; stops built-in UHCI polling */
#define SYS_DRV_USB_DEVICE_ADD       165 /* (addr, vend<<16|prod, iface<<16|kind<<8|lowspeed) -> 1/0 */
#define SYS_DRV_USB_KEY_EVENT        166 /* (key, mods) -> 0/-1; queue decoded key event */
#define SYS_DRV_USB_REPORT           167 /* () -> 0; note one HID report processed */
#define SYS_GET_UPTIME_MS            168 /* () -> milliseconds since boot (1000 Hz tick) */

/* DRM/KMS compositor and window manager (TODO 4.1.2/4.1.3).
 * Numbers append-only; pointers are user-virtual (<4 GiB). */
#define SYS_DRM_WIN_CREATE           169 /* (card, const sys_drm_win_req *) -> win_id/-1 */
#define SYS_DRM_WIN_DESTROY          170 /* (win_id) -> 0/-1 */
#define SYS_DRM_WIN_SET_ATTR         171 /* (win_id, const sys_drm_win_req *) -> 0/-1 */
#define SYS_DRM_WIN_ZORDER           172 /* (win_id, op, ref_win_id) -> 0/-1 */
#define SYS_DRM_WIN_COMPOSE          173 /* (card, frame, flags) -> 0/-1 */
#define SYS_DRM_WIN_LIST             174 /* (card, sys_drm_win_info *, max) -> count/-1 */
#define SYS_DRM_WIN_COMPOSE_RECT     175 /* (card, frame, const sys_drm_rect *) -> 0/-1 */
#define SYS_GET_REFRESH_HZ           176 /* () -> display refresh rate, Hz */
#define SYS_DRM_SET_MODE_AUTO        196 /* (card, width, height, bpp) -> 0/-1; host/auto mode */
#define SYS_DRM_LEASE_ACQUIRE        197 /* (const char *owner, flags) -> generation/-1 */
#define SYS_DRM_LEASE_RELEASE        198 /* () -> 0/-1 */
#define SYS_DRM_LEASE_INFO           199 /* (struct sys_drm_lease_info *) -> 1/0 */
#define SYS_DRM_FLIP_FENCE           200 /* (struct sys_drm_flip_req *) -> 0/-1 */
#define SYS_DRM_FENCE_INFO           201 /* (id, struct sys_drm_fence_info *) -> 1/0 */
#define SYS_DRV_EVENT_POLL           202 /* (struct sys_driver_event *) -> 1/0 */
#define SYS_DRV_PKG_RESTART          203 /* (name) -> 0/-1; hot restart package driver */
#define SYS_FIND_PROCESS             204 /* (const char *name) -> pid / 0; find live user process by basename */
#define SYS_DELTA_IPC_RECV_FROM      205 /* (type, data, capacity, int32_t *sender) -> len / -1 */
#define SYS_DELTA_IPC_WATCH_EXIT     206 /* (enable) -> 0 / -1; receive IPC_MAIL_TYPE_PROC_EXIT */
#define SYS_SYSINFO                  207 /* (struct sys_system_info *) -> 1/0; OS/CPU/RAM/disk summary */

/* Системный монитор (btop). Номера добавляются только в конец. */
#define SYS_CPU_STATS                208 /* (index, struct sys_cpu_stat *) -> 1/0 */
#define SYS_LOADAVG                  209 /* (struct sys_load_avg *) -> 1/0 */
#define SYS_PROC_INFO                210 /* (index, struct sys_proc_info *) -> 1/0 (index = слот 0..SYS_PROC_MAX-1) */
#define SYS_MEM_STATS                211 /* (struct sys_mem_stats *) -> 1/0 */
#define SYS_DISK_STATS               212 /* (index, struct sys_disk_info *) -> 1/0 (index = номер присутствующего диска) */
#define SYS_NET_STATS                213 /* (index, struct sys_net_info *) -> 1/0 (index = номер сетевого интерфейса) */
#define SYS_SLEEP_IDLE               214 /* (milliseconds) -> 0; блокирующий сон без сжигания CPU */
#define SYS_DELTA_IPC_WAIT           215 /* (type, timeout_ms) -> 1/0; блокирующее ожидание сообщения (0 = без таймаута) */
#define SYS_KEY_INJECT               216 /* (key, mods) -> 0/-1; инъекция декодированной клавиши в консольную очередь (DeltaTerminal для legacy-приложений) */

/* Внешний сетевой драйвер (HAL netdev <-> процесс delta-driver.elf). */
#define SYS_DRV_NET_REGISTER         217 /* (name, mac, mtu) -> slot/-1 */
#define SYS_DRV_NET_UNREGISTER       218 /* (slot) -> 0/-1 */
#define SYS_DRV_NET_TX_POP           219 /* (slot, buf, capacity) -> len/0/-1 */
#define SYS_DRV_NET_RX_PUSH          220 /* (slot, data, len) -> 0/-1 */

/* Сетевой API для программ (netdev-интерфейсы). */
#define SYS_NET_OPEN                 221 /* (name) -> 0/-1 */
#define SYS_NET_STOP                 222 /* (name) -> 0/-1 */
#define SYS_NET_SEND                 223 /* (name, data, len) -> 0/-1 */
#define SYS_NET_RECV                 224 /* (name, buf, capacity) -> len/-1 */

/* Событие изменения размеров экрана от display-драйвера (vboxvideo/vmsvga). */
#define SYS_DRV_DISPLAY_EVENT        225 /* (width, height, bpp) -> 0/-1 */
#define SYS_METEORIT_PERF_RECORD     226 /* (stage, duration_us, bytes) -> 0/-1 */
#define SYS_METEORIT_PERF_NOW        227 /* () -> monotonic perf us */
#define SYS_METEORIT_PERF_FRAME      228 /* (start_us) -> record frame */
/* 9.5.4: аппаратные плоскости (primary/cursor/overlay) и vblank. */
#define SYS_DRM_PLANE_SET            229 /* (card, const struct sys_drm_plane_req *) -> 0/-1 */
#define SYS_DRM_PLANE_GET            230 /* (card, plane, struct sys_drm_plane_info *) -> 1/0 */
#define SYS_DRM_VBLANK_WAIT          231 /* (card, timeout_ms) -> 0/-1 */
#define SYS_METEORIT_ABI             232 /* (const struct meteorit_abi_call *) -> status (10.1.1) */
#define SYS_DELTA_MEM                233 /* (const struct delta_mem_call *) -> status (10.1.2) */
#define SYS_GPU_STATS                234 /* (struct sys_gpu_stats *) -> 1/0 */
#define SYS_POWER                    235 /* (action: 0=poweroff, 1=reboot) -> 0 */
/* WB-маппинг VRAM/FB для драйверов (driver_id > 0): обычная кэшируемая
 * память, в отличие от SYS_DRV_MMIO_MAP (PCD|PWT) для MMIO-регистров. */
#define SYS_DRV_MAP_WB               236 /* (phys_lo, phys_hi, length) -> user virt or 0 */
/* L0.6: регистрация процесса-наблюдателя ввода: SYS_DELTA_IPC_WAIT будит
 * его при появлении событий ввода (без 1-мс поллинга композитора). */
#define SYS_INPUT_WATCH              237 /* (enable) -> 0 */
#define SYS_SET_PROC_NAME            238 /* (const char *name) -> 0/-1 */
#define SYS_SHELL_INTERRUPT          239 /* (pid, children) -> count/>0; Ctrl+C */
#define SYS_VT_CREATE                240 /* (cols, rows) -> vt id/-1; независимый буфер терминала */
#define SYS_VT_ATTACH                241 /* (vt id) -> 0/-1; привязать текущий процесс к VT (0 = консоль) */
#define SYS_VT_RESIZE                242 /* (cols, rows) -> 0/-1; изменить сетку текущего VT */
#define SYS_VT_SNAPSHOT              243 /* (out, capacity) -> bytes/0; снимок буфера текущего VT */
#define SYS_VT_SCROLL                244 /* (lines) -> 0/1; прокрутка истории текущего VT */
#define SYS_VT_DESTROY               245 /* (vt id) -> 0/-1; освободить VT */
/* POSIX-поддержка пользовательской оболочки
 * (bash-совместимый deltaos_comand_line_interpretator.elf). */
#define SYS_DUP2                     246 /* (oldfd, newfd) -> newfd/-1; перенаправление fd 0/1/2 */
#define SYS_CHDIR                    247 /* (path) -> 0/-1; сменить текущий каталог */
/* L0.7: реальное завершение flip (fence) и ожидание fence в userspace. */
#define SYS_DRM_FENCE_WAIT           248 /* (id, timeout_ms) -> 0/-1 */
#define SYS_DRV_DRM_FLIP_DONE        249 /* (fence_id, generation) -> 0/-1 */
/* 1.6.3: zero-copy IPC-сообщения и асинхронные SQ/CQ-кольца (io_uring). */
#define SYS_IPC_SEND_ZC              250 /* (const struct sys_ipc_zc_msg *) -> 0/-1 */
#define SYS_IPC_RECV_ZC              251 /* (type, struct sys_ipc_zc_msg *) -> 1/0/-1 */
#define SYS_IPC_RING_SETUP           252 /* (entries, flags, uint32_t *virt_out) -> ring_id/-1 */
#define SYS_IPC_RING_ENTER           253 /* (ring_id, to_submit, min_complete, timeout_ms) -> ready/-1 */
#define SYS_IPC_RING_DESTROY        254 /* (ring_id) -> 0/-1 */
#define SYS_DRV_USB_MOUSE_ABS_EVENT  255 /* (x, y, buttons, wheel) -> 0/-1; абсолютные X/Y 0..32767 */

/* L2.4: DRM render-node API. Не требует DRM-lease; разрешает только
 * offscreen/render BO (без scanout/modeset/plane/flip). Числа append-only. */
#define SYS_DRM_RENDER_OPEN          256 /* (flags) -> 0/-1 */
#define SYS_DRM_RENDER_CLOSE         257 /* () -> 0 */
#define SYS_DRM_RENDER_INFO          258 /* (struct sys_drm_render_info *) -> 1/0 */
#define SYS_DRM_RENDER_FB_CREATE     259 /* (const struct sys_drm_fb_req *) -> id/-1 */
#define SYS_DRM_RENDER_FB_DESTROY    260 /* (id) -> 0/-1 */
#define SYS_DRM_RENDER_FB_INFO       261 /* (id, struct sys_drm_fb_info *) -> 1/0 */
#define SYS_DRM_RENDER_FB_MAP        262 /* (id) -> user va / 0 */
#define SYS_DRM_RENDER_FB_UNMAP      263 /* (id, addr) -> 0/-1 */
#define SYS_WAIT_NOHANG              264 /* (pid, *status) -> reaped pid / 0 if none ready / -1 no child */
#define SYS_BLOCK_RESCAN             265 /* () -> 1 если состав/медиа носителей изменился */
#define SYS_BLOCK_EJECT              266 /* (drive) -> 0/-1; извлечь диск или размонтировать съёмный носитель */
#define SYS_DRV_BLOCK_MEDIA          267 /* (slot, sectors) -> 0/-1; внешний драйвер сообщает наличие/размер медиа */
/* L2.5: zero-copy GPU — драйвер (virtio-gpu) получает физические страницы
 * shm-сегмента клиента для прямого ATTACH_BACKING ресурсов.
 * (shm_id, uint32_t *size, uint32_t *pages, uint32_t *phys, uint32_t max_pages)
 * -> число страниц / -1. При max_pages=0 phys не заполняется (только size). */
#define SYS_DRV_SHM_PHYS             268
/* Минимальный fstat по fd: (fd, *size, *is_dir, *kind) -> 1 ok / 0 error.
 * kind: 0 = обычный файл, 1 = каталог, 2 = pipe/FIFO, 3 = консоль/char. */
#define SYS_FSTAT                    269
/* Read one (or more) byte(s) from COM1 (serial input).
 * (buf, capacity) -> number of bytes read (0 if none ready) / -1 on error.
 * Reads are non-blocking: returns immediately with whatever is available. */
#define SYS_SERIAL_READ              270
/* Write raw bytes to COM1 without the kernel timestamp prefix.
 * (const char *) -> 0 on success / -1 on error. Used by QMP-over-serial
 * clients which need exact JSON on the wire, not "[ts] <bytes>". */
#define SYS_SERIAL_WRITE_RAW         271

/* Zero-copy дескриптор сообщения (SYS_IPC_SEND_ZC / SYS_IPC_RECV_ZC).
 * Payload лежит в shm_id[offset..offset+length); для RECV_ZC ядро
 * маппит сегмент в вызывающий процесс: payload = virt + offset, а
 * detach выполняется по адресу virt (SYS_SHM_DETACH). */
struct sys_ipc_zc_msg {
    uint32_t size;
    uint32_t flags;
    int32_t dst_pid;
    uint32_t type;
    uint32_t shm_id;
    uint32_t offset;
    uint32_t length;
    uint32_t virt;
    uint32_t pages;
    int32_t sender_pid;
    uint32_t reserved[2];
};

#define SYS_PROC_MAX                 32u  /* совпадает с PROC_MAX */
#define SYS_THREAD_MAX               64u  /* совпадает с THREAD_MAX */

/* Input / evdev (TODO 4.3.1). Numbers are append-only.
 * Devices are queried as an index table (event0..eventN), events are
 * struct sys_input_event records. Virtual devices (touch, test seats)
 * accept injected events; hardware devices are polled on read. */
#define SYS_INPUT_DEV_COUNT          177 /* () -> number of input devices */
#define SYS_INPUT_DEV_INFO           178 /* (index, struct sys_input_dev_info *) -> 1/0 */
#define SYS_INPUT_READ               179 /* (index, struct sys_input_event *, max) -> count/-1 */
#define SYS_INPUT_INJECT             180 /* (index, type, code, value) -> 0/-1 (virtual only) */
#define SYS_INPUT_DEV_CREATE         181 /* (const char *name, type, seat) -> index/-1 */
#define SYS_INPUT_DEV_DESTROY        182 /* (index) -> 0/-1 (virtual only) */

/* External block and USB class driver bridges (TODO 2.3.6). */
#define SYS_DRV_BLOCK_REGISTER       183 /* (kind, sectors, model, writable) -> slot/-1 */
#define SYS_DRV_BLOCK_UNREGISTER     184 /* (slot) -> 0/-1 */
#define SYS_DRV_USB_DEV_COUNT        185 /* () -> number of USB devices */
#define SYS_DRV_USB_DEV_INFO         186 /* (index, struct sys_usb_dev_info *) -> 1/0 */
#define SYS_DRV_USB_DEVICE_ADD2      187 /* (const struct sys_usb_dev_info *) -> 1/0 */
#define SYS_DRV_USB_XFER             188 /* (const struct sys_usb_xfer *) -> actual/-1 */
#define SYS_DRV_USB_MOUSE_EVENT      189 /* (dx, dy, buttons, wheel) -> 0/-1 */
#define SYS_DRV_BLOCK_READ           190 /* (drive, lba, buffer) -> 1/0 */
#define SYS_DRV_BLOCK_WRITE          191 /* (drive, lba, buffer) -> 1/0 */
#define SYS_DRV_ACPI_CLAIM           192 /* (const struct sys_acpi_state *) -> 0/-1 */
#define SYS_DRV_ACPI_NOTIFY          193 /* (event, value0, value1) -> 0/-1 */
#define SYS_SCREEN_SNAPSHOT          194 /* (out, capacity) -> required bytes / 0 if no gfx */
#define SYS_VGA_SHADOW_MODE          195 /* (enable) -> 0: only update text grid while GL shell is visible */

/* Снимок текстовой консоли для OpenGL-интерфейса shell.ell: заголовок,
 * затем stream_rows * cols ячеек (история + живая консоль), затем cols
 * ячеек статусной строки. */
#define SCREEN_SNAPSHOT_MAGIC        0x534E4150u
#define SCREEN_SNAPSHOT_VERSION      1u
struct sys_screen_cell {
    uint16_t ch;
    uint8_t fg;
    uint8_t bg;
};
struct sys_screen_snapshot {
    uint32_t magic;
    uint32_t version;
    uint32_t cols;
    uint32_t rows;          /* полная сетка, включая статусную строку */
    uint32_t history_rows;  /* строки scrollback */
    uint32_t stream_rows;   /* history_rows + rows - 1 */
    uint32_t cursor_x;
    uint32_t cursor_y;
    uint32_t sb_view;
    uint32_t cell_count;    /* (stream_rows + 1) * cols */
};

#define SYS_USB_KIND_UNKNOWN         0u
#define SYS_USB_KIND_KEYBOARD        1u
#define SYS_USB_KIND_HUB             2u
#define SYS_USB_KIND_MOUSE           3u
#define SYS_USB_KIND_STORAGE         4u
#define SYS_USB_KIND_AUDIO           5u
#define SYS_USB_KIND_DEVICE          6u /* перечислено, но драйвер не подобран */

#define SYS_USB_XFER_CONTROL         0u
#define SYS_USB_XFER_BULK            1u
#define SYS_USB_XFER_INTR            2u
#define SYS_USB_XFER_ISO             3u

#define INPUT_DEV_KEYBOARD           1u
#define INPUT_DEV_POINTER            2u
#define INPUT_DEV_TOUCH              3u

#define INPUT_CAP_KEY                1u
#define INPUT_CAP_REL                2u
#define INPUT_CAP_ABS                4u

/* Linux evdev event types. */
#define INPUT_EV_SYN                 0u
#define INPUT_EV_KEY                 1u
#define INPUT_EV_REL                 2u
#define INPUT_EV_ABS                 3u

#define INPUT_SYN_REPORT             0u

/* Linux evdev key/button codes implemented by DeltaOS. */
#define INPUT_KEY_ESC                1u
#define INPUT_KEY_1                  2u
#define INPUT_KEY_0                  11u
#define INPUT_KEY_MINUS              12u
#define INPUT_KEY_EQUAL              13u
#define INPUT_KEY_BACKSPACE          14u
#define INPUT_KEY_TAB                15u
#define INPUT_KEY_Q                  16u
#define INPUT_KEY_W                  17u
#define INPUT_KEY_E                  18u
#define INPUT_KEY_R                  19u
#define INPUT_KEY_T                  20u
#define INPUT_KEY_Y                  21u
#define INPUT_KEY_U                  22u
#define INPUT_KEY_I                  23u
#define INPUT_KEY_O                  24u
#define INPUT_KEY_P                  25u
#define INPUT_KEY_LEFTBRACE          26u
#define INPUT_KEY_RIGHTBRACE         27u
#define INPUT_KEY_ENTER              28u
#define INPUT_KEY_LEFTCTRL           29u
#define INPUT_KEY_A                  30u
#define INPUT_KEY_S                  31u
#define INPUT_KEY_D                  32u
#define INPUT_KEY_F                  33u
#define INPUT_KEY_G                  34u
#define INPUT_KEY_H                  35u
#define INPUT_KEY_J                  36u
#define INPUT_KEY_K                  37u
#define INPUT_KEY_L                  38u
#define INPUT_KEY_SEMICOLON          39u
#define INPUT_KEY_APOSTROPHE         40u
#define INPUT_KEY_GRAVE              41u
#define INPUT_KEY_LEFTSHIFT          42u
#define INPUT_KEY_BACKSLASH          43u
#define INPUT_KEY_Z                  44u
#define INPUT_KEY_X                  45u
#define INPUT_KEY_C                  46u
#define INPUT_KEY_V                  47u
#define INPUT_KEY_B                  48u
#define INPUT_KEY_N                  49u
#define INPUT_KEY_M                  50u
#define INPUT_KEY_COMMA              51u
#define INPUT_KEY_DOT                52u
#define INPUT_KEY_SLASH              53u
#define INPUT_KEY_RIGHTSHIFT         54u
#define INPUT_KEY_KPASTERISK         55u
#define INPUT_KEY_LEFTALT            56u
#define INPUT_KEY_SPACE              57u
#define INPUT_KEY_CAPSLOCK           58u
#define INPUT_KEY_F1                 59u
#define INPUT_KEY_F10                68u
#define INPUT_KEY_NUMLOCK            69u
#define INPUT_KEY_SCROLLLOCK         70u
#define INPUT_KEY_F11                87u
#define INPUT_KEY_F12                88u
#define INPUT_KEY_RIGHTCTRL          97u
#define INPUT_KEY_RIGHTALT           100u
#define INPUT_KEY_HOME               102u
#define INPUT_KEY_UP                 103u
#define INPUT_KEY_PGUP               104u
#define INPUT_KEY_LEFT               105u
#define INPUT_KEY_RIGHT              106u
#define INPUT_KEY_END                107u
#define INPUT_KEY_DOWN               108u
#define INPUT_KEY_PGDN               109u
#define INPUT_KEY_INSERT             110u
#define INPUT_KEY_DELETE             111u
#define INPUT_KEY_COMPOSE            127u

#define INPUT_BTN_LEFT               0x110u
#define INPUT_BTN_RIGHT              0x111u
#define INPUT_BTN_MIDDLE             0x112u
#define INPUT_BTN_TOUCH              0x14Au

#define INPUT_REL_X                  0u
#define INPUT_REL_Y                  1u
#define INPUT_REL_WHEEL              8u

#define INPUT_ABS_X                  0u
#define INPUT_ABS_Y                  1u

#define INPUT_DEV_NAME_MAX           24u
#define INPUT_DEV_PATH_MAX           28u

/* Canonical pixel formats (8.3.2/10.1.3): единый источник — drivers/gpu/delta_fmt.h. */
#include "drivers/gpu/delta_fmt.h"

#define DRM_MAX_FBS                  16u
#define DRM_WIN_MAX                  (DRM_MAX_FBS - 1u)
#define DRM_WIN_TITLE_MAX            32u
#define DRM_WIN_F_DECORATED          1u
#define DRM_WIN_F_FULLSCREEN         2u
#define DRM_WIN_DECOR_BORDER         2u
#define DRM_WIN_DECOR_TITLE_H        16u
#define DRM_WIN_BLEND_NONE           0u /* opaque overwrite */
#define DRM_WIN_BLEND_ALPHA          1u /* src-over with alpha 0..255 */
#define DRM_WIN_BLEND_ADD            2u /* saturating additive with alpha */
#define DRM_WIN_SCALE_STRETCH        0u /* nearest-neighbour to dst rect */
#define DRM_WIN_SCALE_FIT            1u /* nearest, preserve source aspect */
#define DRM_WIN_SHADER_NONE          0u
#define DRM_WIN_SHADER_FADE          1u /* alpha *= frame/frames */
#define DRM_WIN_SHADER_SLIDE         2u /* slide-in from the right */
#define DRM_WIN_SHADER_WIPE          3u /* left-to-right reveal */
#define DRM_ZOP_RAISE                1u /* toward front by one */
#define DRM_ZOP_LOWER                2u /* toward back by one */
#define DRM_ZOP_TOP                  3u
#define DRM_ZOP_BOTTOM               4u
#define DRM_ZOP_ABOVE                5u /* immediately in front of ref */
#define DRM_ZOP_BELOW                6u /* immediately behind ref */
#define DRM_MODE_PREFERRED           1u
#define DRM_CAP_MODESET              1u
#define DRM_CAP_PAGE_FLIP            2u
#define DRM_CAP_MAP_FB               4u
#define DRM_CAP_LEASE                8u
#define DRM_CAP_FENCE                16u
#define DRM_CAP_CURSOR_PLANE         32u
#define DRM_CAP_OVERLAY_PLANE        64u
#define DRM_CAP_HW_CURSOR            128u
#define DRM_CAP_VBLANK               256u
#define DRM_CAP_RENDER_NODE          512u
#define DRM_FB_SCANOUT               1u
#define DRM_FB_ACTIVE                2u
#define DRM_FB_CURSOR                4u
#define DRM_FB_OFFSCREEN             8u
#define DRM_FB_OVERLAY               16u
#define DRM_FB_RENDER                32u

/* L2.4: render-node BO не может быть scanout/cursor/overlay. */
static inline int drm_render_flags_valid(uint32_t flags)
{
    return (flags & ~(DRM_FB_OFFSCREEN | DRM_FB_RENDER)) == 0u;
}

/* 9.5.4: DRM-плоскости. Primary — scanout FB (page flip), cursor — BO
 * 64x64 ARGB8888 + hotspot, overlay — опциональная видеоплоскость. */
#define DRM_PLANE_PRIMARY            0u
#define DRM_PLANE_CURSOR             1u
#define DRM_PLANE_OVERLAY            2u
#define DRM_PLANE_OVERLAY_MAX        8u
#define DRM_PLANE_COUNT              (DRM_PLANE_OVERLAY + DRM_PLANE_OVERLAY_MAX)
#define DRM_PLANE_F_ENABLE           1u

#define DRM_LEASE_OWNER_MAX          32u
#define DRM_LEASE_FLAG_STRICT        1u
#define DRIVER_EVENT_NAME_MAX        32u
#define DRIVER_EVENT_LOAD            1u
#define DRIVER_EVENT_CRASH           2u
#define DRIVER_EVENT_RESTART         3u
#define DRIVER_EVENT_FAILED          4u
#define DRIVER_EVENT_UNLOAD          5u
#define DRIVER_EVENT_LEASE           6u
#define DRIVER_EVENT_LEASE_REVOKE    7u
#define DRIVER_EVENT_FRAME_DONE      8u
#define DRIVER_EVENT_FALLBACK        9u
#define DRIVER_EVENT_DISPLAY_CHANGE  10u /* state=(w<<16)|h, status=bpp */

#define LCOMPAT_MODULE_MAX           64u
#define LCOMPAT_NAME_MAX             32u
#define LCOMPAT_VERSION_MAX          16u
#define LCOMPAT_PATH_MAX             64u
#define LCOMPAT_DEPS_MAX             4u
#define LCOMPAT_SYMBOLS_MAX          8u
#define LCOMPAT_SYMBOL_NAME_MAX      32u
#define LCOMPAT_SYMBOL_TABLE_MAX     64u
#define LCOMPAT_STATE_STOPPED        0
#define LCOMPAT_STATE_RUNNING        1
#define LCOMPAT_STATE_CRASHED        2
#define LCOMPAT_STATE_FAILED         3
#define LCOMPAT_SYMBOL_MODULE        1u

/* Типы драйверов (TODO 2.2.2). */
#define LCOMPAT_DRV_GENERIC          0u
#define LCOMPAT_DRV_INPUT            1u
#define LCOMPAT_DRV_DRM_KMS          2u
#define LCOMPAT_DRV_ALSA             3u
#define LCOMPAT_DRV_NET              4u
#define LCOMPAT_DRV_TYPE_MAX         LCOMPAT_DRV_NET

#define SYS_DIRENT_NAME         64

/* SYS_OPEN flags. */
#define SYS_O_RDONLY   0x0
#define SYS_O_WRONLY   0x1
#define SYS_O_RDWR     0x2
#define SYS_O_CREAT    0x4
#define SYS_O_TRUNC    0x8
#define SYS_O_APPEND   0x10

/* SYS_LSEEK whence. */
#define SYS_SEEK_SET   0
#define SYS_SEEK_CUR   1
#define SYS_SEEK_END   2

/* POSIX open(2) flags accepted by the user-space compatibility wrappers
 * (programs/common/posix.h); translated to SYS_O_* before SYS_OPEN. */
#define DELTA_O_RDONLY    0x0000
#define DELTA_O_WRONLY    0x0001
#define DELTA_O_RDWR      0x0002
#define DELTA_O_CREAT     0x0040
#define DELTA_O_EXCL      0x0080
#define DELTA_O_TRUNC     0x0200
#define DELTA_O_APPEND    0x0400
#define DELTA_O_NONBLOCK  0x0800
#define DELTA_O_CLOEXEC   0x80000

/* mmap(2) protection and mapping flags (TODO 1.8.1). */
#define DELTA_PROT_NONE   0x0
#define DELTA_PROT_READ   0x1
#define DELTA_PROT_WRITE  0x2
#define DELTA_PROT_EXEC   0x4
#define DELTA_MAP_SHARED     0x01
#define DELTA_MAP_PRIVATE    0x02
#define DELTA_MAP_FIXED      0x10
#define DELTA_MAP_ANONYMOUS  0x20
#define DELTA_MAP_ANON       DELTA_MAP_ANONYMOUS
#define DELTA_MAP_FAILED     ((void *)-1)

/* Unified ioctl(2) requests (TODO 1.8.1). Device-specific requests
 * (DELTA_DEV_IOCTL_*) are also accepted for device descriptors. */
#define DELTA_IOCTL_FIONREAD   0x541B
#define DELTA_IOCTL_TIOCGWINSZ 0x5413


/* File descriptors 0/1/2 are the console streams; opening files starts
 * at fd 3. The kernel keeps at most SYS_MAX_FDS entries. */
#define SYS_MAX_FDS    16

#define MOD_CTRL   1
#define MOD_SHIFT  2
#define MOD_CAPS   4

#ifndef __ASSEMBLER__
#include <stdint.h>

/* Calendar snapshot returned by SYS_GET_DATETIME. Time is the local RTC
 * wall clock (the firmware has no timezone); weekday is 0=Sunday. */
struct sys_datetime {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t weekday;
};

struct sys_dirent {
    char name[SYS_DIRENT_NAME];
    uint32_t size;
    uint8_t is_dir;
    uint8_t reserved[3];
};

/* System summary for user-space system monitors (fastfetch). */
struct sys_system_info {
    uint64_t memory_total;
    uint64_t memory_used;
    uint64_t disk_total;
    uint64_t disk_used;
    uint64_t uptime_ms;
    uint32_t cpu_count;
    uint32_t disk_present;
    uint32_t terminal_cols;
    uint32_t terminal_rows;
    uint32_t display_width;
    uint32_t display_height;
    uint32_t display_refresh;
    uint32_t vram_size;
    char os_name[32];
    char os_version[32];
    char kernel_version[32];
    char arch[16];
    char cpu_name[64];
    char disk_name[16];
    char display_driver[16];
};

struct sys_mmap_args {
    uint32_t addr;
    uint32_t length;
    uint32_t prot;
    uint32_t flags;
    int32_t fd;
    uint32_t offset;
};

struct sys_winsize {
    uint16_t ws_row;
    uint16_t ws_col;
    uint16_t ws_xpixel;
    uint16_t ws_ypixel;
};

struct sys_mouse_info {
    int32_t x;
    int32_t y;
    uint32_t buttons;
    uint32_t packets;
};

/* Evdev event record shared by kernel input core, /dev/input/eventN and
 * user-space input libraries (TODO 4.3.1). Fixed-width fields only: the
 * layout is identical in ring0 and ring3 (16 bytes). */
struct sys_input_event {
    uint32_t time_ms;
    uint32_t type;
    uint32_t code;
    int32_t value;
};

struct sys_input_dev_info {
    uint32_t index;
    uint32_t type;        /* INPUT_DEV_* */
    uint32_t seat;        /* seat number (0 = seat0, ...) */
    uint32_t capabilities; /* INPUT_CAP_* bitmask */
    uint32_t event_count; /* pending events in the device queue */
    uint32_t dropped_events; /* 9.6.4: events lost on ring overflow */
    char name[INPUT_DEV_NAME_MAX];
    char path[INPUT_DEV_PATH_MAX];
};

struct sys_userdrv_info {
    uint32_t id;
    int32_t state;
    int32_t pid;
    uint32_t api_version;
    uint32_t max_restarts;
    uint32_t restarts;
    uint32_t crashes;
    uint32_t sandbox_denials;
    int32_t last_status;
    uint32_t reserved;
    char name[USRDRV_NAME_MAX];
    char version[USRDRV_VERSION_MAX];
    char path[USRDRV_PATH_MAX];
};

struct sys_lxmod_desc {
    char name[LCOMPAT_NAME_MAX];
    char version[LCOMPAT_VERSION_MAX];
    char path[LCOMPAT_PATH_MAX];
    uint32_t arg;
    uint32_t max_restarts;
    uint32_t dep_count;
    uint32_t import_count;
    uint32_t export_count;
    uint32_t driver_type;
    char deps[LCOMPAT_DEPS_MAX][LCOMPAT_NAME_MAX];
    char imports[LCOMPAT_SYMBOLS_MAX][LCOMPAT_SYMBOL_NAME_MAX];
    char exports[LCOMPAT_SYMBOLS_MAX][LCOMPAT_SYMBOL_NAME_MAX];
};

struct sys_drv_pkg_info {
    char name[20];
    char version[16];
    char path[64];
    char binary[32];
    uint32_t driver_type;
    uint32_t max_restarts;
    uint32_t has_conf;
    int32_t state;
    int32_t pid;
    uint32_t dep_count;
    char deps[SYS_DRV_PKG_DEPS_MAX][SYS_DRV_PKG_DEP_NAME_MAX];
};

struct sys_drv_fb_info {
    uint32_t addr_lo;
    uint32_t addr_hi;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t format;
};

/* Description of a USB interface published by the HCD (usb-uhci) and
 * consumed by class drivers (usb-hub, usb-storage, usb-audio, usb-mouse).
 * The HCD also includes the endpoints class drivers normally need so they
 * do not have to parse the configuration descriptor themselves. */
struct sys_usb_dev_info {
    uint32_t addr;
    uint32_t vendor;
    uint32_t product;
    uint32_t interface_class;
    uint32_t interface_subclass;
    uint32_t interface_protocol;
    uint32_t kind;              /* SYS_USB_KIND_* */
    uint32_t low_speed;
    uint32_t maxp0;
    uint32_t interface_num;
    uint32_t ep_bulk_in;
    uint32_t ep_bulk_out;
    uint32_t bulk_in_maxp;
    uint32_t bulk_out_maxp;
    uint32_t ep_intr_in;
    uint32_t intr_in_maxp;
    uint32_t ep_iso_out;
    uint32_t iso_out_maxp;
    uint32_t reserved[2];
    uint32_t device_class;      /* bDeviceClass */
    uint32_t bcd_device;        /* bcdDevice */
    uint32_t root_hub;          /* 1: синтетический root hub контроллера */
};

/* One synchronous USB transfer submitted by a class driver. `data_phys`
 * is the physical address of the caller's DMA buffer (allocated with
 * SYS_DRV_DMA_ALLOC), so the HCD programs UHCI TDs directly on it. */
struct sys_usb_xfer {
    uint32_t addr;
    uint32_t ep;                /* endpoint address (bit 7 = IN) */
    uint32_t type;              /* SYS_USB_XFER_* */
    uint32_t maxp;
    uint32_t low_speed;
    uint32_t data_phys;
    uint32_t data_len;
    int32_t  data_in;
    uint8_t  setup[8];
    uint32_t timeout_ms;
    uint32_t reserved;
};

struct sys_lxmod_info {
    uint32_t id;
    int32_t state;
    int32_t usrdrv_id;
    int32_t pid;
    uint32_t dep_count;
    uint32_t deps_loaded;
    uint32_t import_count;
    uint32_t export_count;
    uint32_t load_seq;
    uint32_t max_restarts;
    uint32_t arg;
    uint32_t driver_type;
    char name[LCOMPAT_NAME_MAX];
    char version[LCOMPAT_VERSION_MAX];
    char path[LCOMPAT_PATH_MAX];
};

struct sys_drm_info {
    uint32_t card;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t vram_size;
    uint32_t vram_used;
    uint32_t fb_count;
    uint32_t current_fb;
    uint32_t mode_count;
    uint32_t mode_sets;
    uint32_t page_flips;
    uint32_t caps;
    char name[16];
    char driver[16];
};

struct sys_drm_mode {
    uint32_t index;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t refresh;
    uint32_t flags;
};

struct sys_drm_mode_req {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
};

struct sys_drm_fb_req {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t format;
    uint32_t flags;
};

struct sys_drm_fb_info {
    uint32_t id;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t size;
    uint32_t offset;
    uint32_t phys_lo;
    uint32_t phys_hi;
    uint32_t owner;
    uint32_t flags;
};

/* L2.4: информация о render-node (/dev/dri/renderD128 аналог).
 * Доступен без DRM-lease; разрешены только offscreen BO и map/unmap. */
#define DRM_RENDER_ABI_VERSION       1u
#define DRM_RENDER_CAP_OFFSCREEN_BO  1u
#define DRM_RENDER_CAP_MAP           2u
#define DRM_RENDER_CAP_FENCE         4u
struct sys_drm_render_info {
    uint32_t abi_version;
    uint32_t card;
    uint32_t vram_size;
    uint32_t vram_used;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t max_bo_size;
    uint32_t caps;
    uint32_t flags;
    char driver[16];
    char name[16];
};

/* 9.5.4: запрос настройки плоскости (primary/cursor/overlay).
 * Для cursor fb_id — BO, созданный SYS_DRM_FB_CREATE с DRM_FB_CURSOR
 * (64x64 ARGB8888); x,y — левый верхний угол плоскости, hotspot
 * передаётся композитору/драйверу для позиционирования указателя. */
struct sys_drm_plane_req {
    uint32_t card;
    uint32_t plane;
    uint32_t fb_id;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    int32_t hot_x;
    int32_t hot_y;
    uint32_t flags;
    uint32_t reserved[2];
};

struct sys_drm_plane_info {
    uint32_t plane;
    uint32_t supported;
    uint32_t fb_id;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    int32_t hot_x;
    int32_t hot_y;
    uint32_t flags;
    uint32_t hw_cursor;
};

/* Window/compositor request: content source is a sub-rect of fb_id
 * (src_x/src_y/src_w/src_h; src_w==0 || src_h==0 means whole fb).
 * Destination rect is (x, y, w, h) in screen pixels; w/h==0 means
 * source w/h. alpha is 0..255, decor_color is 0x00RRGGBB. */
struct sys_drm_lease_info {
    uint32_t held;
    uint32_t generation;
    int32_t owner_pid;
    uint32_t flags;
    char owner[DRM_LEASE_OWNER_MAX];
};

struct sys_drm_flip_req {
    uint32_t card;
    uint32_t fb_id;
    uint32_t flags;
    uint32_t fence_id;
    uint32_t timeout_ms;
    uint32_t generation;
    uint32_t reserved;
    int32_t status;
};

struct sys_drm_fence_info {
    uint32_t id;
    uint32_t signaled;
    uint32_t generation;
    uint32_t seq;
    int32_t owner_pid;
    uint32_t reserved;
};

struct sys_driver_event {
    uint32_t type;
    uint32_t state;
    uint32_t generation;
    int32_t status;
    uint32_t ts_ms;
    char driver[DRIVER_EVENT_NAME_MAX];
};

/* Системный монитор (btop): CPU, load average, процессы, память, диски, сеть. */
struct sys_cpu_stat {
    uint32_t cpu;
    uint32_t total_ticks;   /* все тики таймера на этом CPU */
    uint32_t idle_ticks;    /* простой (нет задачи/фоновая петля ядра) */
    uint32_t busy_ticks;    /* total_ticks - idle_ticks */
    uint32_t switches;
    uint32_t preempts;
    uint32_t current_task;  /* 1-based id задачи или 0 */
    uint32_t ready;         /* задач в очереди READY на CPU */
};

/* Нагрузка графической подсистемы Meteorit для btop. */
struct sys_gpu_stats {
    uint32_t active;           /* 1 если композитор/графика работает */
    uint32_t frames;           /* всего отрисованных кадров */
    uint32_t fps_x100;         /* FPS * 100 */
    uint32_t frame_us_last;    /* длительность последнего кадра, мкс */
    uint32_t frame_us_avg;     /* средняя длительность кадра, мкс */
    uint32_t compose_us_avg;   /* среднее время композитинга, мкс */
    uint32_t compose_us_p95;   /* p95 композитинга, мкс */
    uint32_t copy_back_us_avg; /* среднее время copy-back, мкс */
    uint32_t draw_us_avg;      /* среднее время отрисовки поверхностей, мкс */
    uint32_t cursor_us_avg;    /* среднее время курсора, мкс */
    uint32_t load_pm;          /* загрузка GPU-конвейера в промилле (0..1000) */
};

struct sys_load_avg {
    uint32_t load1;    /* средние загрузки в сотых (100 = 1.00) */
    uint32_t load5;
    uint32_t load15;
    uint32_t running;  /* ready + running (без фоновой задачи ядра) */
};

struct sys_proc_info {
    int32_t pid;
    int32_t ppid;
    int32_t pgid;
    int32_t task_id;
    uint32_t state;       /* proc_state_t (0 free, 1 ready, 2 running, 3 zombie) */
    int32_t priority;
    uint32_t ring;
    uint32_t is_user;
    uint32_t driver_id;
    uint32_t threads;
    uint32_t reserved;
    uint64_t cpu_ticks;
    uint64_t mem_bytes;
    char name[64];   /* PROC_NAME_MAX: длинное имя deltaos_comand_line_interpretator.elf */
};

struct sys_mem_stats {
    uint64_t total_bytes;
    uint64_t used_bytes;
    uint64_t free_bytes;
    uint64_t available_bytes;
    uint64_t cached_bytes;
    uint64_t heap_total_bytes;
    uint64_t heap_used_bytes;
    uint64_t swap_total_bytes;
    uint64_t swap_used_bytes;
    uint32_t page_size;
    uint32_t total_pages;
    uint32_t used_pages;
    uint32_t free_pages;
    uint32_t processes;
    uint32_t threads;
};

struct sys_disk_info {
    uint32_t drive;
    uint32_t kind;
    uint32_t present;
    uint32_t volume;       /* 1 если найден том ФС */
    uint32_t fs_kind;
    uint32_t readonly;
    uint32_t sector_size;
    uint32_t part_count;
    uint64_t sectors;
    uint64_t size_bytes;
    uint64_t used_bytes;
    uint64_t free_bytes;
    uint64_t read_ops;
    uint64_t write_ops;
    uint64_t read_bytes;
    uint64_t write_bytes;
    char name[16];
    char model[48];
    char label[32];
    char fs_name[16];
    uint32_t removable;    /* съёмный носитель (USB, карта, floppy, CD/DVD) */
    uint32_t ejectable;    /* извлекаемый носитель (CD/DVD) */
};

struct sys_net_info {
    uint32_t index;
    uint32_t up;
    uint32_t mtu;
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t tx_errors;
    uint32_t rx_errors;
    uint32_t reserved;
    uint64_t tx_bytes;
    uint64_t rx_bytes;
    uint8_t mac[6];
    uint8_t pad[2];
    char name[32];
};

struct sys_drm_win_req {
    uint32_t fb_id;
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
    uint32_t src_x;
    uint32_t src_y;
    uint32_t src_w;
    uint32_t src_h;
    uint32_t alpha;
    uint32_t blend;
    uint32_t scale_mode;
    uint32_t shader;
    uint32_t shader_frames;
    uint32_t flags;
    uint32_t decor_color;
    char title[DRM_WIN_TITLE_MAX];
};

struct sys_drm_win_info {
    uint32_t id;
    uint32_t fb_id;
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
    uint32_t src_x;
    uint32_t src_y;
    uint32_t src_w;
    uint32_t src_h;
    uint32_t alpha;
    uint32_t blend;
    uint32_t scale_mode;
    uint32_t shader;
    uint32_t shader_frames;
    uint32_t flags;
    uint32_t decor_color;
    uint32_t z_index; /* 0 = back, count-1 = front */
    uint32_t reserved;
    char title[DRM_WIN_TITLE_MAX];
};

/* Saved registers at the syscall entry, in stack order (built by
 * kernel/syscall_asm.S). syscall_dispatch() reads arguments from
 * edi/esi/edx/raw[10]/raw[8] and writes the result into eax; raw[16..20]
 * hold RIP, CS, RFLAGS, RSP, SS of the interrupted ring3 context. */
struct sys_drm_rect {
    int32_t x;
    int32_t y;
    uint32_t w;
    uint32_t h;
};

struct syscall_regs {
    uint64_t edi;
    uint64_t esi;
    uint64_t ebp;
    uint64_t esp; /* dummy saved RSP (unused) */
    uint64_t ebx;
    uint64_t edx;
    uint64_t ecx;
    uint64_t eax;
};

/* Program IA32_EFER.SCE, IA32_STAR/LSTAR/FMASK for syscall/sysret.
 * Called once from main() before user programs start. */
void syscall_init(void);

/* Verify EFER.SCE/STAR/LSTAR/FMASK are configured for syscall/sysret.
 * Returns 0 when the MSR entry is usable. */
int syscall_selftest(void);

/* Common handler invoked by the asm stub in kernel/syscall_asm.S. */
void syscall_dispatch(struct syscall_regs *regs);

#endif /* !__ASSEMBLER__ */

#endif /* DELTA_SYSCALL_H */
