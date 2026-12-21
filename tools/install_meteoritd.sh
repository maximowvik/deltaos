#!/bin/sh
# Установить файлы демона-композитора (/system/services/meteoritd/*) в образ.
# Использование: tools/install_meteoritd.sh <volume-spec> <meteoritd-dir>
set -eu
if [ "$#" -ne 2 ]; then
    echo "usage: $0 <volume-spec> <meteoritd-dir>" >&2
    exit 2
fi
VOL="$1"
DIR="$2"

ensure_dir() {
    mdir -i "$VOL" "::/$1" >/dev/null 2>&1 && return 0
    parent=${1%/*}
    if [ "$parent" != "$1" ]; then
        ensure_dir "$parent"
    fi
    mmd -i "$VOL" "::/$1" </dev/null
}

ensure_dir system
ensure_dir system
ensure_dir system/services
ensure_dir system/services/meteoritd
if [ ! -d "$DIR" ]; then
    exit 0
fi
for f in "$DIR"/*; do
    [ -f "$f" ] || continue
    [ "$(basename "$f")" = "package.stamp" ] && continue
    mcopy -o -i "$VOL" "$f" "::system/services/meteoritd/$(basename "$f")" </dev/null
done
