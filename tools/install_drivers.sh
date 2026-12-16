#!/bin/sh
# Установить собранные пакеты драйверов в /system/drivers/<name>/ образа.
# Использование: tools/install_drivers.sh <volume-spec> <packages-dir>
set -eu
if [ "$#" -ne 2 ]; then
    echo "usage: $0 <volume-spec> <packages-dir>" >&2
    exit 2
fi
VOL="$1"
PKGS="$2"

ensure_dir() {
    mdir -i "$VOL" "::/$1" >/dev/null 2>&1 && return 0
    parent=${1%/*}
    if [ "$parent" != "$1" ]; then
        ensure_dir "$parent"
    fi
    mmd -i "$VOL" "::/$1" </dev/null
}

ensure_dir system
ensure_dir system/drivers
if [ ! -d "$PKGS" ]; then
    exit 0
fi
for pkg in "$PKGS"/*; do
    [ -d "$pkg" ] || continue
    name=$(basename "$pkg")
    ensure_dir "system/drivers/$name"
    for f in "$pkg"/*; do
        [ -f "$f" ] || continue
        [ "$(basename "$f")" = "package.stamp" ] && continue
        mcopy -o -i "$VOL" "$f" "::system/drivers/$name/$(basename "$f")" </dev/null
    done
done
