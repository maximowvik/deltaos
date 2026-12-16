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
mmd -i "$VOL" ::system 2>/dev/null || true
mmd -i "$VOL" ::system/drivers 2>/dev/null || true
if [ ! -d "$PKGS" ]; then
    exit 0
fi
for pkg in "$PKGS"/*; do
    [ -d "$pkg" ] || continue
    name=$(basename "$pkg")
    mmd -i "$VOL" "::system/drivers/$name" 2>/dev/null || true
    for f in "$pkg"/*; do
        [ -f "$f" ] || continue
        [ "$(basename "$f")" = "package.stamp" ] && continue
        mcopy -i "$VOL" "$f" "::system/drivers/$name/$(basename "$f")"
    done
done
