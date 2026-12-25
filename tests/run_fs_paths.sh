#!/bin/sh
# Always formats brand-new images inside a private temporary directory.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -n "${TMPDIR:-}" ]; then
    TEMP_BASE=$TMPDIR
elif [ -d /tmp/opencode ]; then
    TEMP_BASE=/tmp/opencode
else
    TEMP_BASE=/tmp
fi
for tool in "${CC:-cc}" mkfs.fat truncate; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Missing required tool: $tool" >&2
        exit 2
    fi
done
WORK=$(mktemp -d "$TEMP_BASE/deltaos-fs-paths.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# CFLAGS may be set to e.g. '-O1 -g -fsanitize=address,undefined'.
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -DDELTA_NTFS_HOST -DDELTA_HOST_TEST -Wall -Wextra ${CFLAGS:--O2 -g} -I"$ROOT" -I"$ROOT/drivers" -I"$ROOT/drivers/filesystem/ntfs/shim" \
    "$ROOT/tests/fs_paths_test.c" "$ROOT/tests/fs_host_disk.c" "$ROOT/tests/fs_ext_host_stub.c" \
    "$ROOT/drivers/filesystem/fs.c" "$ROOT/drivers/filesystem/part.c" "$ROOT/drivers/filesystem/iso9660.c" "$ROOT/drivers/filesystem/fatfs/ff.c" "$ROOT/drivers/filesystem/fatfs/ffunicode.c" \
    "$ROOT/drivers/filesystem/ntfs/ntfs.c" "$ROOT/drivers/filesystem/ntfs/fshelp.c" "$ROOT/drivers/filesystem/ntfs/shim/grub_shim.c" \
    -o "$WORK/fs_paths_test"
status=0
for type in 16 32; do
    image="$WORK/fat${type}.img"
    truncate -s 64M "$image"
    mkfs.fat -F "$type" "$image" >/dev/null
    echo "FAT$type:"
    "$WORK/fs_paths_test" "$image" || status=1
done
exit "$status"
