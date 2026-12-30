#!/bin/sh
# Host test for devices/block devices (TODO 1.7.5): devfs + VFS + mocked
# block layer, no disk tools needed.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -n "${TMPDIR:-}" ]; then
    TEMP_BASE=$TMPDIR
elif [ -d /tmp/opencode ]; then
    TEMP_BASE=/tmp/opencode
elif [ -d /tmp/gigatool ]; then
    TEMP_BASE=/tmp/gigatool
else
    TEMP_BASE=/tmp
fi
WORK=$(mktemp -d "$TEMP_BASE/deltaos-devfs.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -DDELTA_HOST_TEST -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -I"$ROOT" -I"$ROOT/drivers" -I"$ROOT/kernel" \
    "$ROOT/tests/devfs_host_test.c" \
    "$ROOT/drivers/filesystem/devfs.c" \
    "$ROOT/drivers/filesystem/vfs.c" \
    -o "$WORK/devfs_host_test"
"$WORK/devfs_host_test"
