#!/bin/sh
# Host test for the driver entry template and DELTA_DRIVER_REGISTER macro.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -n "${TMPDIR:-}" ]; then
    TEMP_BASE=$TMPDIR
elif [ -d /tmp/gigatool ]; then
    TEMP_BASE=/tmp/gigatool
else
    TEMP_BASE=/tmp
fi
WORK=$(mktemp -d "$TEMP_BASE/deltaos-driver-entry.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -I"$ROOT" -I"$ROOT/kernel" -I"$ROOT/drivers/common" \
    "$ROOT/tests/driver_entry_test.c" \
    "$ROOT/drivers/common/driver_entry.c" \
    -o "$WORK/driver_entry_test"
"$WORK/driver_entry_test"
