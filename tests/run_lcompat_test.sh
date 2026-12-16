#!/bin/sh
# Host test for Linux Driver Compatibility Layer (TODO 2.2.1).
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
WORK=$(mktemp -d "$TEMP_BASE/deltaos-lcompat.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -DLCOMPAT_HOST_TEST -I"$ROOT" -I"$ROOT/drivers" -I"$ROOT/kernel" \
    "$ROOT/tests/lcompat_host_test.c" "$ROOT/kernel/lcompat.c" \
    "$ROOT/kernel/hal.c" -o "$WORK/lcompat_host_test"
"$WORK/lcompat_host_test"
