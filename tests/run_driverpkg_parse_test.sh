#!/bin/sh
# Host test for the external driver manifest parser.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -n "${TMPDIR:-}" ]; then
    TEMP_BASE=$TMPDIR
elif [ -d /tmp/gigatool ]; then
    TEMP_BASE=/tmp/gigatool
else
    TEMP_BASE=/tmp
fi
WORK=$(mktemp -d "$TEMP_BASE/deltaos-driverpkg.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -I"$ROOT" -I"$ROOT/kernel" \
    "$ROOT/tests/driverpkg_parse_test.c" \
    "$ROOT/kernel/driverpkg_parse.c" \
    -o "$WORK/driverpkg_parse_test"
"$WORK/driverpkg_parse_test"
