#!/bin/sh
# Host test for the basic HAL (TODO 2.1.1): registry, handles and devfs bridge.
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
WORK=$(mktemp -d "$TEMP_BASE/deltaos-hal.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -I"$ROOT" -I"$ROOT/drivers" -I"$ROOT/kernel" \
    "$ROOT/tests/hal_host_test.c" "$ROOT/kernel/hal.c" \
    -o "$WORK/hal_host_test"
"$WORK/hal_host_test"
