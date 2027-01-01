#include "syscall_internal.h"

#include <string.h>
#include "cpu.h"
#include "physmem.h"
#include "smp.h"
#include "version.h"

int syscall_fs_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_PUT_CELL:
        vga_put_cell((int)a1, (int)a2, (char)a3,
                     (unsigned short)a4, (unsigned short)a5);
        ret = 0;
        break;
    case SYS_PUT_CELL_CP:
        vga_put_cell_cp((int)a1, (int)a2, (unsigned)a3,
                        (unsigned short)a4, (unsigned short)a5);
        ret = 0;
        break;
    case SYS_SCREEN_COLS:
        ret = vga_screen_cols();
        break;
    case SYS_SCREEN_ROWS:
        ret = vga_screen_rows();
        break;
    case SYS_POLL_KEY:
        ret = (uint32_t)keyboard_poll_key();
        break;
    case SYS_CLEAR_SCREEN:
        clear_screen();
        ret = 0;
        break;
    case SYS_CURSOR_VISIBILITY:
        vga_cursor_set_visibility((int)a1);
        ret = 0;
        break;
    case SYS_WRITE_STRING:
        ret = user_write_string((uintptr_t)a1, 0) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_WRITE_SERIAL:
        ret = user_write_string((uintptr_t)a1, 1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SERIAL_WRITE_RAW: {
        /* (const char *) — write bytes to COM1 without timestamp prefix */
        const char *s = (const char *)(uintptr_t)a1;
        sys_serial_write_raw(s);
        ret = 0u;
        break;
    }
    case SYS_SERIAL_READ: {
        /* (buf, capacity) -> number of bytes read (0 if none) / -1 on error */
        uint32_t cap = (uint32_t)a2;
        uint8_t tmp[1024];
        int n;
        if (cap > sizeof(tmp))
            cap = sizeof(tmp);
        if (cap == 0) {
            ret = 0;
            break;
        }
        n = sys_serial_read(tmp, cap);
        if (n < 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (n > 0) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a1, (uint32_t)n) ||
                copy_to_user((uintptr_t)a1, tmp, (uint32_t)n) != 0) {
                ret = (uint32_t)-1;
                break;
            }
        }
        ret = (uint32_t)n;
        break;
    }
    case SYS_BLOCK_READ: {
        uint8_t tmp[512];
        if (!block_read(a1, a2, tmp)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, tmp, sizeof(tmp)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_BLOCK_WRITE: {
        uint8_t tmp[512];
        if (copy_from_user(tmp, (uintptr_t)a3, sizeof(tmp)) != 0) {
            ret = 0;
            break;
        }
        ret = block_write(a1, a2, tmp) ? 1 : 0;
        break;
    }
    case SYS_BLOCK_PRESENT:
        ret = block_present(a1) ? 1 : 0;
        break;
    case SYS_BLOCK_SECTOR_COUNT:
        ret = block_sector_count(a1);
        break;
    case SYS_BLOCK_MODEL: {
        char tmp[128];
        uint32_t cap = a3 > sizeof(tmp) ? (uint32_t)sizeof(tmp) : (uint32_t)a3;
        uint32_t n;
        block_model(a1, tmp, cap);
        n = (uint32_t)strlen(tmp) + 1u;
        if (n > cap) n = cap;
        if (cap && copy_to_user((uintptr_t)a2, tmp, n) != 0)
            ret = (uint32_t)-1;
        else
            ret = 0;
        break;
    }
    case SYS_BLOCK_KIND:
        ret = (uint32_t)block_kind(a1);
        break;
    case SYS_BLOCK_RESCAN: {
        uint32_t mask = block_rescan_media();
        unsigned d;
        for (d = 0; d < BLOCK_DRIVE_COUNT; ++d) {
            if (mask & (1u << d))
                fs_invalidate_drive(d);
        }
        ret = mask ? 1u : 0u;
        break;
    }
    case SYS_BLOCK_EJECT:
        if (block_eject((unsigned)a1) != 0) {
            ret = (uint32_t)-1;
        } else {
            fs_invalidate_drive((unsigned)a1);
            ret = 0u;
        }
        break;
    case SYS_BLOCK_NAME: {
        char tmp[128];
        uint32_t cap = a3 > sizeof(tmp) ? (uint32_t)sizeof(tmp) : (uint32_t)a3;
        uint32_t n;
        block_name(a1, tmp, cap);
        n = (uint32_t)strlen(tmp) + 1u;
        if (n > cap) n = cap;
        if (cap && copy_to_user((uintptr_t)a2, tmp, n) != 0)
            ret = (uint32_t)-1;
        else
            ret = 0;
        break;
    }
    case SYS_BLOCK_PART_NAME: {
        char tmp[128];
        uint32_t cap = a4 > sizeof(tmp) ? (uint32_t)sizeof(tmp) : (uint32_t)a4;
        uint32_t n;
        block_part_name(a1, a2, tmp, cap);
        n = (uint32_t)strlen(tmp) + 1u;
        if (n > cap) n = cap;
        if (cap && copy_to_user((uintptr_t)a3, tmp, n) != 0)
            ret = (uint32_t)-1;
        else
            ret = 0;
        break;
    }
    case SYS_FS_INVALIDATE:
        fs_invalidate_drive(a1);
        ret = 0;
        break;
    case SYS_GET_CUR_DRIVE:
        ret = fs_get_cur_drive();
        break;
    case SYS_DRIVE_FOR_LETTER:
        ret = (uint32_t)block_drive_for_letter((char)a1);
        break;
    case SYS_BLOCK_LETTER:
        ret = (uint32_t)(uint8_t)block_letter(a1);
        break;
    case SYS_FILE_READ: {
        unsigned len = 0;
        uint32_t cap = (uint32_t)a3;
        uint32_t size = 0;
        int is_dir = 0;
        char path[FS_PATH_CAP];
        void *kbuf;
        unsigned zero = 0;
        if (a4 && !is_user_ptr_writable((void *)(uintptr_t)a4, sizeof(unsigned))) {
            ret = 0;
            break;
        }
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            a3 > 0xFFFFFFFFu || !a2 || cap == 0 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, cap)) {
            if (a4)
                (void)copy_to_user((uintptr_t)a4, &zero, sizeof(zero));
            ret = 0;
            break;
        }
        if (!fs_stat_path(path, &size, &is_dir) || is_dir ||
            size > cap || size > SYS_FILE_MAX) {
            if (a4)
                (void)copy_to_user((uintptr_t)a4, &zero, sizeof(zero));
            ret = 0;
            break;
        }
        kbuf = kmalloc(size ? size : 1u);
        if (!kbuf) {
            if (a4)
                (void)copy_to_user((uintptr_t)a4, &zero, sizeof(zero));
            ret = 0;
            break;
        }
        if (!fs_read_file_full(path, kbuf, size ? size : 1u, &len)) {
            kfree(kbuf);
            if (a4)
                (void)copy_to_user((uintptr_t)a4, &zero, sizeof(zero));
            ret = 0;
            break;
        }
        if (len > size)
            len = size;
        ret = 1;
        if (len && copy_to_user((uintptr_t)a2, kbuf, len) != 0)
            ret = 0;
        kfree(kbuf);
        if (ret) {
            if (a4 && copy_to_user((uintptr_t)a4, &len, sizeof(len)) != 0)
                ret = 0;
        } else if (a4) {
            (void)copy_to_user((uintptr_t)a4, &zero, sizeof(zero));
        }
        break;
    }
    case SYS_FILE_WRITE: {
        char path[FS_PATH_CAP];
        uint32_t count = (uint32_t)a3;
        char dummy = 0;
        void *kbuf;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            a3 > 0xFFFFFFFFu || (!count && !a2) ||
            (count && !is_user_ptr_valid((const void *)(uintptr_t)a2, count))) {
            ret = 0;
            break;
        }
        if (count == 0) {
            ret = fs_write_file_full(path, &dummy, 0) ? 1u : 0u;
            break;
        }
        if (count > SYS_FILE_MAX) {
            ret = 0;
            break;
        }
        kbuf = kmalloc(count);
        if (!kbuf) {
            ret = 0;
            break;
        }
        if (copy_from_user(kbuf, (uintptr_t)a2, count) != 0) {
            kfree(kbuf);
            ret = 0;
            break;
        }
        ret = fs_write_file_full(path, kbuf, count) ? 1u : 0u;
        kfree(kbuf);
        break;
    }
    case SYS_GET_MODS:
        /* Modifiers latched with the last SYS_POLL_KEY result, not the
         * live state: the key may already be released by now. */
        ret = keyboard_key_mods();
        break;
    case SYS_GET_TIME: {
        uint32_t epoch = 0;
        ret = sys_rtc_epoch(&epoch) ? epoch : 0;
        break;
    }
    case SYS_GET_DATETIME: {
        struct sys_datetime out;
        rtc_datetime_t dt;
        if (!a1 || !rtc_read_datetime(&dt) ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = 0;
        } else {
            int32_t days = sys_days_from_civil((int)dt.year, dt.month, dt.day);
            out.year = dt.year;
            out.month = dt.month;
            out.day = dt.day;
            out.hour = dt.hour;
            out.minute = dt.minute;
            out.second = dt.second;
            out.weekday = (uint8_t)(((days + 4) % 7 + 7) % 7);
            ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        }
        break;
    }
    case SYS_OPEN: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_fd_open(path, a2);
        break;
    }
    case SYS_READ: {
        uint32_t count = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_writable((void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        if (a1 == 0 && !sys_fd_is_used(0)) {
            char tmp[8];
            uint32_t want = count < sizeof(tmp) ? count : (uint32_t)sizeof(tmp);
            int n = sys_stdin_read(tmp, want);
            if (n > 0 && copy_to_user((uintptr_t)a2, tmp, (uint32_t)n) != 0)
                n = -1;
            ret = (uint32_t)n;
        } else {
            ret = (uint32_t)sys_fd_read((int)a1, (void *)(uintptr_t)a2, count);
        }
        break;
    }
    case SYS_WRITE: {
        uint32_t count = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_valid((const void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        if ((a1 == 1 || a1 == 2) && !sys_fd_is_used((int)a1)) {
            uint8_t tmp[128];
            uint32_t off = 0;
            int bad = 0;
            while (off < count) {
                uint32_t chunk = count - off;
                if (chunk > sizeof(tmp)) chunk = (uint32_t)sizeof(tmp);
                if (copy_from_user(tmp, (uintptr_t)a2 + off, chunk) != 0) {
                    bad = 1;
                    break;
                }
                for (uint32_t i = 0; i < chunk; ++i) {
                    if (a1 == 1)
                        print_char((char)tmp[i], COLOR_DEFAULT, COLOR_DEFAULT);
                    else
                        sys_serial_putc((char)tmp[i]);
                }
                off += chunk;
            }
            ret = bad ? (uint32_t)-1 : count;
        } else {
            ret = (uint32_t)sys_fd_write((int)a1, (const void *)(uintptr_t)a2, count);
        }
        break;
    }
    case SYS_CLOSE:
        ret = (uint32_t)sys_fd_close((int)a1);
        break;
    case SYS_DUP2: {
        int r = sys_fd_dup2((int)a1, (int)a2);
        ret = r >= 0 ? (uint32_t)r : (uint32_t)-1;
        break;
    }
    case SYS_CHDIR: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_change_dir(path) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_LSEEK:
        ret = (uint32_t)sys_fd_seek((int)a1, (int32_t)a2, a3);
        break;
    case SYS_STAT: {
        uint32_t size = 0;
        int is_dir = 0;
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = fs_stat_path(path, &size, &is_dir) ? 1 : 0;
        if (ret && a2) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(size)) ||
                copy_to_user((uintptr_t)a2, &size, sizeof(size)) != 0) {
                ret = 0;
                break;
            }
        }
        if (ret && a3) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a3, sizeof(is_dir)) ||
                copy_to_user((uintptr_t)a3, &is_dir, sizeof(is_dir)) != 0)
                ret = 0;
        }
        break;
    }
    case SYS_FSTAT: {
        uint32_t size = 0;
        int is_dir = 0;
        uint32_t kind = 0;
        ret = sys_fd_stat((int)a1, &size, &is_dir, &kind) ? 1u : 0u;
        if (ret && a2) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(size)) ||
                copy_to_user((uintptr_t)a2, &size, sizeof(size)) != 0) {
                ret = 0;
                break;
            }
        }
        if (ret && a3) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a3, sizeof(is_dir)) ||
                copy_to_user((uintptr_t)a3, &is_dir, sizeof(is_dir)) != 0) {
                ret = 0;
                break;
            }
        }
        if (ret && a4) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a4, sizeof(kind)) ||
                copy_to_user((uintptr_t)a4, &kind, sizeof(kind)) != 0)
                ret = 0;
        }
        break;
    }
    case SYS_UNLINK: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = fs_unlink_path(path) ? 1 : 0;
        break;
    }
    case SYS_MKDIR: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = fs_mkdir_path(path) ? 1 : 0;
        break;
    }
    case SYS_RENAME: {
        char oldp[FS_PATH_CAP], newp[FS_PATH_CAP];
        if (copy_user_string(oldp, sizeof(oldp), (uintptr_t)a1) < 0 ||
            copy_user_string(newp, sizeof(newp), (uintptr_t)a2) < 0) {
            ret = 0;
            break;
        }
        ret = fs_rename_path(oldp, newp) ? 1 : 0;
        break;
    }
    case SYS_SET_CURSOR:
        vga_update_cursor((int)a1, (int)a2);
        ret = 0;
        break;
    case SYS_SCREEN_SAVE:
        vga_screen_save();
        ret = 0;
        break;
    case SYS_SCREEN_RESTORE:
        vga_screen_restore();
        ret = 0;
        break;
    case SYS_WAIT_KEY: {
        int k;
        do {
            k = keyboard_poll_key();
        } while (k == 0);
        ret = (uint32_t)k;
        break;
    }
    case SYS_READ_DIR: {
        sys_dir_ctx_t ctx;
        char path[FS_PATH_CAP];
        uint64_t bytes;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            !a2 || a3 == 0 || a3 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        bytes = (uint64_t)a3 * sizeof(struct sys_dirent);
        if (bytes > 0xFFFFFFFFu ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, (uint32_t)bytes)) {
            ret = (uint32_t)-1;
            break;
        }
        ctx.entries = (uintptr_t)a2;
        ctx.max_entries = (uint32_t)a3;
        ctx.count = 0;
        ctx.error = 0;
        ret = (fs_list_dir(path, sys_read_dir_cb, &ctx) && !ctx.error)
                  ? (uint32_t)ctx.count : (uint32_t)-1;
        break;
    }
    case SYS_MOUSE_STATE: {
        struct sys_mouse_info out;
        int mx = 0, my = 0;
        unsigned buttons = 0;
        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = (uint32_t)-1;
            break;
        }
        mouse_get_state(&mx, &my, &buttons);
        out.x = mx;
        out.y = my;
        out.buttons = buttons;
        out.packets = mouse_packet_count();
        ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_GET_CWD: {
        const char *cwd = fs_get_cur_dir();
        char empty = '\0';
        uint32_t n, cap;
        if (!cwd) cwd = &empty;
        if (!a1 || a2 == 0 || a2 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        cap = (uint32_t)a2;
        n = (uint32_t)strlen(cwd);
        if (n + 1u > cap)
            n = cap - 1u;
        if (!is_user_ptr_writable((void *)(uintptr_t)a1, n + 1u) ||
            copy_to_user((uintptr_t)a1, cwd, n) != 0 ||
            copy_to_user((uintptr_t)a1 + n, "\0", 1) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = n;
        break;
    }
    case SYS_GET_CWD_LOCATOR: {
        char tmp[FS_PATH_CAP];
        uint32_t cap, n;
        if (!a1 || a2 == 0 || a2 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        cap = (uint32_t)a2;
        if (cap > sizeof(tmp))
            cap = (uint32_t)sizeof(tmp);
        fs_format_cur_locator(tmp, cap);
        n = (uint32_t)strlen(tmp);
        if (n + 1u > cap)
            n = cap - 1u;
        tmp[n] = '\0';
        if (!is_user_ptr_writable((void *)(uintptr_t)a1, n + 1u) ||
            copy_to_user((uintptr_t)a1, tmp, n + 1u) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = n;
        break;
    }
    case SYS_GET_CURSOR: {
        int cx = 0, cy = 0;
        vga_get_cursor(&cx, &cy);
        ret = ((uint32_t)(uint16_t)cx) |
              ((uint32_t)(uint16_t)cy << 16);
        break;
    }
    case SYS_SHELL_INIT:
        shell_boot();
        ret = 0;
        break;
    case SYS_SHELL_CMD: {
        char cmd[512];
        if (copy_user_string(cmd, sizeof(cmd), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        shell_run_command(cmd);
        ret = 0;
        break;
    }
    case SYS_SHELL_INFO: {
        char cmd[512];
        if (copy_user_string(cmd, sizeof(cmd), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = shell_info_execute(cmd) ? 1u : 0u;
        break;
    }
    case SYS_UI_POLL:
        mouse_poll();
        status_poll();
        ret = (uint32_t)mouse_take_wheel();
        break;
    case SYS_VGA_SHADOW_MODE:
        vga_set_shadow_mode((int)a1);
        ret = 0;
        break;
    case SYS_SCREEN_SNAPSHOT: {
        uint32_t cap = (uint32_t)a2;
        uint32_t need;
        void *kbuf = NULL;
        if (cap > SYS_SCREEN_SNAPSHOT_MAX)
            cap = SYS_SCREEN_SNAPSHOT_MAX;
        if (a1 && cap > 0) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a1, cap)) {
                ret = 0;
                break;
            }
            kbuf = kmalloc(cap);
            if (!kbuf) {
                ret = 0;
                break;
            }
        }
        need = vga_screen_snapshot(kbuf, cap);
        if (a1 && kbuf && need > 0 && need <= cap &&
            copy_to_user((uintptr_t)a1, kbuf, need) != 0)
            need = 0;
        if (kbuf)
            kfree(kbuf);
        ret = need;
        break;
    }
    case SYS_SCROLL:
        ret = (uint32_t)vga_scrollback((int)a1);
        break;
    case SYS_VT_CREATE:
        ret = (a1 == 0 && a2 == 0)
                  ? (uint32_t)vt_create(120u, 40u, cur_pid)
                  : (uint32_t)vt_create((unsigned)a1, (unsigned)a2, cur_pid);
        break;
    case SYS_VT_ATTACH:
        ret = (a1 == 0 || vt_exists((int)a1))
                  ? (uint32_t)proc_set_vt(cur_pid, (int)a1)
                  : (uint32_t)-1;
        break;
    case SYS_VT_RESIZE: {
        int v = proc_current_vt();
        ret = (v > 0 && vt_resize(v, (unsigned)a1, (unsigned)a2) == 0)
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_VT_SNAPSHOT: {
        int v = proc_current_vt();
        uint32_t cap = (uint32_t)a2;
        uint32_t need;
        void *kbuf = NULL;
        if (v <= 0) {
            ret = 0;
            break;
        }
        if (cap > SYS_SCREEN_SNAPSHOT_MAX)
            cap = SYS_SCREEN_SNAPSHOT_MAX;
        if (a1 && cap > 0) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a1, cap)) {
                ret = 0;
                break;
            }
            kbuf = kmalloc(cap);
            if (!kbuf) {
                ret = 0;
                break;
            }
        }
        need = vt_snapshot(v, kbuf, cap);
        if (a1 && kbuf && need > 0 && need <= cap &&
            copy_to_user((uintptr_t)a1, kbuf, need) != 0)
            need = 0;
        if (kbuf)
            kfree(kbuf);
        ret = need;
        break;
    }
    case SYS_VT_SCROLL: {
        int v = proc_current_vt();
        ret = (v > 0) ? (uint32_t)vt_scrollback(v, (int)a1) : 0u;
        break;
    }
    case SYS_VT_DESTROY:
        vt_destroy((int)a1);
        ret = 0;
        break;
    case SYS_DELTA_STAT: {
        char path[FS_PATH_CAP];
        object_info_t out;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            !a2 || !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(out))) {
            ret = (uint32_t)-1;
            break;
        }
        if (!vfs_stat(path, &out)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DELTA_GET_TYPE: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)vfs_get_type(path);
        break;
    }
    case SYS_DELTA_DEVICE_OPEN: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_device_open(name, (int)a2);
        break;
    }
    case SYS_DELTA_DEVICE_READ: {
        uint32_t count = (uint32_t)a3;
        uint32_t done = 0;
        uint8_t tmp[SYS_IO_CHUNK];
        int failed = 0;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_writable((void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        if (count == 0) {
            uint8_t dummy = 0;
            ret = devfs_device_read((int)a1, &dummy, 0) == 0
                      ? 0u : (uint32_t)-1;
            break;
        }
        while (done < count) {
            uint32_t chunk = count - done;
            int n;
            if (chunk > sizeof(tmp))
                chunk = (uint32_t)sizeof(tmp);
            n = devfs_device_read((int)a1, tmp, chunk);
            if (n < 0) {
                if (!done)
                    failed = 1;
                break;
            }
            if (n == 0)
                break;
            if ((uint32_t)n > chunk)
                n = (int)chunk;
            if (copy_to_user((uintptr_t)a2 + done, tmp, (uint32_t)n) != 0) {
                failed = 1;
                break;
            }
            done += (uint32_t)n;
        }
        ret = failed ? (uint32_t)-1 : done;
        break;
    }
    case SYS_DELTA_DEVICE_WRITE: {
        uint32_t count = (uint32_t)a3;
        uint32_t done = 0;
        uint8_t tmp[SYS_IO_CHUNK];
        int failed = 0;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_valid((const void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        if (count == 0) {
            uint8_t dummy = 0;
            ret = devfs_device_write((int)a1, &dummy, 0) == 0
                      ? 0u : (uint32_t)-1;
            break;
        }
        while (done < count) {
            uint32_t chunk = count - done;
            int r;
            if (chunk > sizeof(tmp))
                chunk = (uint32_t)sizeof(tmp);
            if (copy_from_user(tmp, (uintptr_t)a2 + done, chunk) != 0) {
                failed = 1;
                break;
            }
            r = devfs_device_write((int)a1, tmp, chunk);
            if (r < 0) {
                if (!done)
                    failed = 1;
                break;
            }
            if ((uint32_t)r == 0)
                break;
            done += (uint32_t)r;
            if ((uint32_t)r < chunk)
                break;
        }
        ret = failed ? (uint32_t)-1 : done;
        break;
    }
    case SYS_DELTA_DEVICE_IOCTL: {
        if (a2 == DELTA_DEV_IOCTL_GET_INFO) {
            blockdev_info_t info;
            if (!a3 ||
                !is_user_ptr_writable((void *)(uintptr_t)a3, sizeof(info))) {
                ret = (uint32_t)-1;
                break;
            }
            if (devfs_device_ioctl((int)a1, (int)a2, &info) != 0) {
                ret = (uint32_t)-1;
                break;
            }
            ret = copy_to_user((uintptr_t)a3, &info,
                               (uint32_t)sizeof(info)) == 0
                      ? 0u : (uint32_t)-1;
        } else {
            if (a3 && !is_user_ptr_valid((const void *)(uintptr_t)a3, 1)) {
                ret = (uint32_t)-1;
                break;
            }
            ret = (uint32_t)devfs_device_ioctl((int)a1, (int)a2, NULL);
        }
        break;
    }
    case SYS_DELTA_DEVICE_CLOSE:
        ret = (uint32_t)devfs_device_close((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_OPEN: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_blockdev_open(name);
        break;
    }
    case SYS_DELTA_BLOCKDEV_READ: {
        uint64_t off = (uint64_t)a4 | ((uint64_t)a5 << 32);
        uint64_t bytes = (uint64_t)a3 * 512u;
        uint32_t blocks = (uint32_t)a3;
        uint32_t done = 0;
        uint8_t tmp[8u * 512u];
        int failed = 0;
        if (a3 > 0xFFFFFFFFu || bytes > 0xFFFFFFFFu ||
            (bytes && !is_user_ptr_writable((void *)(uintptr_t)a2,
                                            (uint32_t)bytes))) {
            ret = (uint32_t)-1;
            break;
        }
        while (done < blocks) {
            uint32_t chunk = blocks - done;
            int r;
            if (chunk > 8u)
                chunk = 8u;
            r = devfs_blockdev_read((int)a1, tmp, chunk,
                                    off + (uint64_t)done * 512u);
            if (r != (int)chunk) {
                failed = 1;
                break;
            }
            if (copy_to_user((uintptr_t)a2 + (uint64_t)done * 512u, tmp,
                             chunk * 512u) != 0) {
                failed = 1;
                break;
            }
            done += chunk;
        }
        ret = failed ? (uint32_t)-1 : blocks;
        break;
    }
    case SYS_DELTA_BLOCKDEV_WRITE: {
        uint64_t off = (uint64_t)a4 | ((uint64_t)a5 << 32);
        uint64_t bytes = (uint64_t)a3 * 512u;
        uint32_t blocks = (uint32_t)a3;
        uint32_t done = 0;
        uint8_t tmp[8u * 512u];
        int failed = 0;
        if (a3 > 0xFFFFFFFFu || bytes > 0xFFFFFFFFu ||
            (bytes && !is_user_ptr_valid((const void *)(uintptr_t)a2,
                                         (uint32_t)bytes))) {
            ret = (uint32_t)-1;
            break;
        }
        while (done < blocks) {
            uint32_t chunk = blocks - done;
            int r;
            if (chunk > 8u)
                chunk = 8u;
            if (copy_from_user(tmp, (uintptr_t)a2 + (uint64_t)done * 512u,
                               chunk * 512u) != 0) {
                failed = 1;
                break;
            }
            r = devfs_blockdev_write((int)a1, tmp, chunk,
                                     off + (uint64_t)done * 512u);
            if (r != (int)chunk) {
                failed = 1;
                break;
            }
            done += chunk;
        }
        ret = failed ? (uint32_t)-1 : blocks;
        break;
    }
    case SYS_DELTA_BLOCKDEV_FLUSH:
        ret = (uint32_t)devfs_blockdev_flush((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_CLOSE:
        ret = (uint32_t)devfs_blockdev_close((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_INFO: {
        blockdev_info_t info;
        if (!a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(info))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_blockdev_info((int)a1, &info);
        if (ret &&
            copy_to_user((uintptr_t)a2, &info, sizeof(info)) != 0)
            ret = (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_FILE: {
        char path[FS_PATH_CAP];
        uint32_t size = 0;
        int is_dir = 0;
        char dummy = 0;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            fs_stat_path(path, &size, &is_dir)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_write_file_full(path, &dummy, 0) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_DIRECTORY: {
        char path[FS_PATH_CAP];
        uint32_t size = 0;
        int is_dir = 0;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            fs_stat_path(path, &size, &is_dir)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_mkdir_path(path) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_DEVICE: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = devfs_create_device(name, a2, a3, 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_BLOCKDEV: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = devfs_create_blockdev(name, a2, a3, 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_BSOD:
        bsod_fatal(a1, 0, 0, 0);
        ret = 0;
        break;
    case SYS_SELFTEST:
        ret = (uint32_t)selftest_run(a1);
        break;
    case SYS_GET_UPTIME_MS:
        ret = (uint64_t)timer_get_ticks();
        break;
    case SYS_GET_REFRESH_HZ:
        ret = (uint32_t)status_refresh_hz();
        break;
    case SYS_SYSINFO: {
        struct sys_system_info out;
        struct sys_drm_info di;
        unsigned drive = 0;
        uint64_t used_bytes = 0, total_bytes = 0;
        unsigned i;

        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = 0;
            break;
        }
        for (i = 0; i < sizeof(out); ++i)
            ((unsigned char *)&out)[i] = 0;
        out.memory_total = physmem_installed_bytes();
        if (out.memory_total == 0)
            out.memory_total = (uint64_t)physmem_total_pages() * 4096u;
        out.memory_used = (uint64_t)physmem_used_pages() * 4096u;
        if (fs_usage(&drive, &used_bytes, &total_bytes)) {
            out.disk_present = 1;
            out.disk_total = total_bytes;
            out.disk_used = used_bytes;
            block_name(drive, out.disk_name, sizeof(out.disk_name));
        }
        out.uptime_ms = (uint64_t)timer_get_ticks();
        out.cpu_count = (uint32_t)smp_cpu_count();
        if (out.cpu_count == 0)
            out.cpu_count = 1;
        out.terminal_cols = vga_screen_cols();
        out.terminal_rows = vga_screen_rows();
        if (drm_kms_info(0, &di)) {
            out.display_width = di.width;
            out.display_height = di.height;
            out.display_refresh = status_refresh_hz();
            out.vram_size = di.vram_size;
            for (i = 0; i < sizeof(out.display_driver) - 1 && di.driver[i]; ++i)
                out.display_driver[i] = di.driver[i];
        }
        {
            const char *s = "DeltaOS";
            for (i = 0; s[i] && i < sizeof(out.os_name) - 1; ++i)
                out.os_name[i] = s[i];
            s = DELTA_OS_VERSION;
            for (i = 0; s[i] && i < sizeof(out.os_version) - 1; ++i)
                out.os_version[i] = s[i];
            s = DELTA_KERNEL_VERSION;
            for (i = 0; s[i] && i < sizeof(out.kernel_version) - 1; ++i)
                out.kernel_version[i] = s[i];
            s = "x86_64";
            for (i = 0; s[i] && i < sizeof(out.arch) - 1; ++i)
                out.arch[i] = s[i];
        }
        cpu_name(out.cpu_name, sizeof(out.cpu_name));
        ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_CPU_STATS: {
        struct sys_cpu_stat out;
        uint32_t idx = (uint32_t)a1;
        uint32_t i;
        int ncpu = sched_cpu_count();

        if (!a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(out)) ||
            ncpu < 1) {
            ret = 0;
            break;
        }
        if (idx >= (uint32_t)ncpu) {
            ret = 0;
            break;
        }
        for (i = 0; i < sizeof(out); ++i)
            ((unsigned char *)&out)[i] = 0;
        out.cpu = idx;
        out.total_ticks = sched_cpu_total_ticks((int)idx);
        out.idle_ticks = sched_cpu_idle_ticks((int)idx);
        if (out.idle_ticks > out.total_ticks)
            out.idle_ticks = out.total_ticks;
        out.busy_ticks = out.total_ticks - out.idle_ticks;
        out.switches = sched_cpu_switch_count((int)idx);
        out.preempts = sched_cpu_preempt_count((int)idx);
        out.current_task = (uint32_t)sched_cpu_current_id((int)idx);
        out.ready = (uint32_t)sched_cpu_ready_count((int)idx);
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_LOADAVG: {
        struct sys_load_avg out;
        uint32_t i;

        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = 0;
            break;
        }
        for (i = 0; i < sizeof(out); ++i)
            ((unsigned char *)&out)[i] = 0;
        sched_loadavg(&out.load1, &out.load5, &out.load15, &out.running);
        ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_PROC_INFO: {
        struct sys_proc_info out;
        const process_t *p;
        uint32_t idx = (uint32_t)a1;
        uint32_t i;
        uint32_t threads = 0;
        uint64_t ticks = 0;

        if (!a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(out))) {
            ret = 0;
            break;
        }
        p = idx < SYS_PROC_MAX ? proc_at((int)idx) : 0;
        if (!p || p->state == PROC_STATE_FREE) {
            ret = 0;
            break;
        }
        for (i = 0; i < sizeof(out); ++i)
            ((unsigned char *)&out)[i] = 0;
        out.pid = p->pid;
        out.ppid = p->ppid;
        out.pgid = p->pgid;
        out.task_id = p->task_id;
        out.state = (uint32_t)p->state;
        out.priority = p->priority;
        out.ring = (uint32_t)p->ring;
        out.is_user = p->is_user ? 1u : 0u;
        out.driver_id = (uint32_t)p->driver_id;
        for (i = 0; i < sizeof(out.name) - 1 && p->name[i]; ++i)
            out.name[i] = p->name[i];
        {
            int t;
            for (t = 1; t <= (int)SYS_THREAD_MAX; ++t) {
                thread_t *th = thread_find(t);
                const sched_task_t *st;
                if (!th || th->pid != p->pid ||
                    th->state == THREAD_STATE_FREE)
                    continue;
                threads++;
                if (th->task_id > 0) {
                    st = sched_task_at(th->task_id - 1);
                    if (st)
                        ticks += st->ticks;
                }
            }
        }
        if (threads == 0 && p->task_id > 0) {
            const sched_task_t *st = sched_task_at(p->task_id - 1);
            if (st) {
                ticks += st->ticks;
                threads = 1u;
            }
        }
        out.threads = threads;
        out.cpu_ticks = ticks;
        if (p->is_user && p->vm)
            out.mem_bytes = (uint64_t)vm_user_pages(
                                (const vm_space_t *)p->vm) * 4096u;
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_MEM_STATS: {
        struct sys_mem_stats out;
        heap_stats_t hs;
        uint32_t i;
        uint32_t procs = 0, threads = 0;

        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = 0;
            break;
        }
        for (i = 0; i < sizeof(out); ++i)
            ((unsigned char *)&out)[i] = 0;
        heap_get_stats(&hs);
        out.total_bytes = physmem_installed_bytes();
        if (out.total_bytes == 0)
            out.total_bytes = (uint64_t)physmem_total_pages() * 4096u;
        out.used_pages = physmem_used_pages();
        out.free_pages = physmem_free_pages();
        out.total_pages = physmem_total_pages();
        out.used_bytes = (uint64_t)out.used_pages * 4096u;
        out.free_bytes = (uint64_t)out.free_pages * 4096u;
        out.available_bytes = out.free_bytes;
        out.heap_total_bytes = (uint64_t)hs.bytes_total;
        out.heap_used_bytes = (uint64_t)hs.bytes_used;
        out.cached_bytes = (uint64_t)hs.bytes_used;
        out.page_size = 4096u;
        for (i = 0; i < SYS_PROC_MAX; ++i) {
            const process_t *p = proc_at((int)i);
            if (p && p->state != PROC_STATE_FREE)
                procs++;
        }
        for (i = 0; i < SYS_THREAD_MAX; ++i) {
            int t = (int)i + 1;
            thread_t *th = thread_find(t);
            if (th && th->state != THREAD_STATE_FREE)
                threads++;
        }
        out.processes = procs;
        out.threads = threads;
        ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DISK_STATS: {
        struct sys_disk_info out;
        unsigned want = (unsigned)a1;
        unsigned seen = 0, d;
        uint32_t i;
        int found = 0;

        if (!a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(out))) {
            ret = 0;
            break;
        }
        for (d = 0; d < BLOCK_DRIVE_COUNT; ++d) {
            fs_volume_stat_t vs;
            part_table_t pt;
            uint64_t used = 0, total = 0;
            uint64_t rops = 0, wops = 0, rbytes = 0, wbytes = 0;

            if (!block_present(d))
                continue;
            if (seen++ != want)
                continue;
            for (i = 0; i < sizeof(out); ++i)
                ((unsigned char *)&out)[i] = 0;
            out.drive = d;
            out.present = 1;
            out.sector_size = 512u;
            out.kind = (uint32_t)block_kind(d);
            out.removable = (uint32_t)block_removable(d);
            out.ejectable = (uint32_t)block_ejectable(d);
            out.sectors = block_sector_count(d);
            out.size_bytes = out.sectors * 512u;
            block_name(d, out.name, sizeof(out.name));
            block_model(d, out.model, sizeof(out.model));
            block_io_stats(d, &rops, &wops, &rbytes, &wbytes);
            out.read_ops = rops;
            out.write_ops = wops;
            out.read_bytes = rbytes;
            out.write_bytes = wbytes;
            if (part_read_table(d, &pt) && pt.present)
                out.part_count = pt.count;
            if (fs_volume_stat(d, 0, &vs)) {
                out.volume = 1;
                out.fs_kind = vs.kind;
                out.readonly = vs.readonly ? 1u : 0u;
                for (i = 0; i < sizeof(out.label) - 1 && vs.label[i]; ++i)
                    out.label[i] = vs.label[i];
                {
                    const char *fname = part_fs_name((int)vs.kind);
                    for (i = 0; i < sizeof(out.fs_name) - 1 && fname[i]; ++i)
                        out.fs_name[i] = fname[i];
                }
            }
            if (fs_drive_usage(d, &used, &total)) {
                out.used_bytes = used;
                out.free_bytes = total >= used ? total - used : 0;
                if (out.size_bytes == 0 || total > out.size_bytes)
                    out.size_bytes = total;
            }
            found = 1;
            break;
        }
        if (!found) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_NET_STATS: {
        struct sys_net_info out;
        linuxk_netdev_info_t ni;
        linuxk_netdev_stats_t ns;
        uint32_t i;

        if (!a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(out))) {
            ret = 0;
            break;
        }
        if (!linuxk_netdev_get((uint32_t)a1, &ni, &ns)) {
            ret = 0;
            break;
        }
        for (i = 0; i < sizeof(out); ++i)
            ((unsigned char *)&out)[i] = 0;
        out.index = (uint32_t)a1;
        out.up = ni.up ? 1u : 0u;
        out.mtu = ni.mtu;
        for (i = 0; i < 6u; ++i)
            out.mac[i] = ni.mac[i];
        for (i = 0; i < sizeof(out.name) - 1 && ni.name[i]; ++i)
            out.name[i] = ni.name[i];
        out.tx_packets = ns.tx_packets;
        out.rx_packets = ns.rx_packets;
        out.tx_bytes = ns.tx_bytes;
        out.rx_bytes = ns.rx_bytes;
        out.tx_errors = ns.tx_errors;
        out.rx_errors = ns.rx_errors;
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_NET_OPEN: {
        char name[LINUXK_TYPE_NAME_MAX];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = linuxk_netdev_open(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_NET_STOP: {
        char name[LINUXK_TYPE_NAME_MAX];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = linuxk_netdev_stop(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_NET_SEND: {
        char name[LINUXK_TYPE_NAME_MAX];
        uint8_t tmp[LINUXK_NET_MAX_PACKET];
        if (!a2 || a3 == 0 || a3 > LINUXK_NET_MAX_PACKET ||
            !is_user_ptr_valid((const void *)(uintptr_t)a2, (uint32_t)a3) ||
            copy_from_user(tmp, (uintptr_t)a2, (uint32_t)a3) != 0 ||
            copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = linuxk_netdev_send(name, tmp, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_NET_RECV: {
        char name[LINUXK_TYPE_NAME_MAX];
        uint8_t tmp[LINUXK_NET_MAX_PACKET];
        uint32_t cap = (uint32_t)a3;
        int n;
        if (!a2 || cap == 0 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, cap) ||
            copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (cap > LINUXK_NET_MAX_PACKET)
            cap = LINUXK_NET_MAX_PACKET;
        n = linuxk_netdev_receive(name, tmp, cap);
        if (n > 0 &&
            copy_to_user((uintptr_t)a2, tmp, (uint32_t)n) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)n;
        break;
    }
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
