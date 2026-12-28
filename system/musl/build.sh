#!/bin/sh
# Сборка порта musl (kraj/musl) для DeltaOS.
# Используется из верхнего Makefile; результат: distr/musl/install/{include,lib}.
set -eu

SRC_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
OUT_DIR=${1:-"$SRC_DIR/distr/musl"}
CC=${CC:-gcc}

mkdir -p "$OUT_DIR"
rm -rf "$OUT_DIR/src" "$OUT_DIR/install"
cp -a "$SRC_DIR/third_party/musl" "$OUT_DIR/src"
cp -a "$SRC_DIR/system/musl/port/." "$OUT_DIR/src/"

cd "$OUT_DIR/src"
./configure --target=x86_64 --disable-shared \
    --prefix="$OUT_DIR/install" \
    CC="$CC" CROSS_COMPILE= AR=ar RANLIB=ranlib \
    CFLAGS="-m64 -fno-pie -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -msse -msse2" \
    >"$OUT_DIR/configure.log" 2>&1
make -j4 >"$OUT_DIR/make.log" 2>&1
make install-headers install-libs prefix="$OUT_DIR/install" \
    >>"$OUT_DIR/make.log" 2>&1
echo "musl: $OUT_DIR/install/lib/libc.a"
