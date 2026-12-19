#!/bin/sh
# Установить графическую библиотеку (/system/meteorit) в образ.
# Использование: tools/install_meteorit.sh <volume-spec> <meteorit-dir>
set -eu
if [ "$#" -ne 2 ]; then
    echo "usage: $0 <volume-spec> <meteorit-dir>" >&2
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
if [ ! -d "$DIR" ]; then
    exit 0
fi
(cd "$DIR" && find . -type f -print) | while IFS= read -r rel; do
    rel=${rel#./}
    [ -n "$rel" ] || continue
    dest="system/meteorit/$rel"
    ensure_dir "${dest%/*}"
    mcopy -o -i "$VOL" "$DIR/$rel" "::/$dest" </dev/null
done
