#!/bin/sh
# Установить файлы композитора в /system/services/meteorit-compositor/* и
# совместимый алиас /system/services/meteoritd/*.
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

ensure_dir system/services/meteoritd
ensure_dir system/services/meteorit-compositor
if [ ! -d "$DIR" ]; then
    exit 0
fi
for f in "$DIR"/*; do
    [ -f "$f" ] || continue
    [ "$(basename "$f")" = "package.stamp" ] && continue
    base=$(basename "$f")
    mcopy -o -i "$VOL" "$f" "::system/services/meteoritd/$base" </dev/null
    mcopy -o -i "$VOL" "$f" "::system/services/meteorit-compositor/$base" </dev/null
done
