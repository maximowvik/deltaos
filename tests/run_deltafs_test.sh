#!/bin/sh
# Host test for DeltaFS (TODO 1.7.2): memory image, no disk tools needed.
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
WORK=$(mktemp -d "$TEMP_BASE/deltaos-deltafs.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -I"$ROOT" -I"$ROOT/drivers" -I"$ROOT/kernel" \
    "$ROOT/tests/deltafs_host_test.c" \
    "$ROOT/tests/block_resolve_host_stub.c" \
    "$ROOT/drivers/filesystem/deltafs.c" \
    "$ROOT/drivers/filesystem/deltafs_crypt.c" \
    "$ROOT/drivers/filesystem/deltafs_vfs.c" \
    "$ROOT/drivers/filesystem/vfs.c" \
    -o "$WORK/deltafs_host_test"
"$WORK/deltafs_host_test"
