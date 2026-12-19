#!/bin/sh
# Загрузить исходники OpenGL (Mesa) с https://archive.mesa3d.org/
# Использование: tools/fetch_mesa.sh [версия] [каталог]
# По умолчанию: mesa-24.3.4 -> third_party/mesa
set -eu
VER="${1:-mesa-24.3.4}"
DEST="${2:-third_party/mesa}"
URL="https://archive.mesa3d.org/${VER}.tar.xz"
mkdir -p "$DEST"
if [ -f "$DEST/.mesa-version" ] && [ "$(cat "$DEST/.mesa-version")" = "$VER" ]; then
    echo "Mesa $VER уже загружена в $DEST"
    exit 0
fi
TMP="${TMPDIR:-/tmp}/$$-${VER}.tar.xz"
echo "Загрузка $URL"
if command -v curl >/dev/null 2>&1; then
    curl -fL --retry 3 -o "$TMP" "$URL"
elif command -v wget >/dev/null 2>&1; then
    wget -O "$TMP" "$URL"
else
    echo "Нужен curl или wget" >&2
    exit 1
fi
tar -xJf "$TMP" -C "$DEST" --strip-components=1
rm -f "$TMP"
printf '%s\n' "$VER" > "$DEST/.mesa-version"
echo "Mesa $VER распакована в $DEST"
