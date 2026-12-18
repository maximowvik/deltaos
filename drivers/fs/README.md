# Файловые системы (`drivers/fs/`)

Внешние пакеты файловых систем (формат 2.3.2, RPC `kernel/fs_rpc.h`):

- `exfat/` — `exfat.drv`, exFAT на FatFs R0.16 (чтение/запись);
- `ntfs/` — `ntfs.drv`, NTFS (GRUB2 port, read-only);
- `ext/` — `ext.drv`, ext2/ext3/ext4 (read-only).

Документация: `Documents/os/2.3.7-fs-drivers.md`.
