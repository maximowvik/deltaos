#!/bin/sh
# Host test for kernel GDT/TSS descriptors.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -n "${TMPDIR:-}" ]; then
    TEMP_BASE=$TMPDIR
elif [ -d /tmp/gigatool ]; then
    TEMP_BASE=/tmp/gigatool
else
    TEMP_BASE=/tmp
fi
WORK=$(mktemp -d "$TEMP_BASE/deltaos-gdt-tss.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT HUP INT TERM
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:--O2 -g} \
    -DGDT_HOST_TEST -DTSS_HOST_TEST \
    -I"$ROOT" -I"$ROOT/kernel" \
    "$ROOT/tests/gdt_tss_test.c" \
    "$ROOT/kernel/gdt.c" \
    "$ROOT/kernel/tss.c" \
    -o "$WORK/gdt_tss_test"
"$WORK/gdt_tss_test"
