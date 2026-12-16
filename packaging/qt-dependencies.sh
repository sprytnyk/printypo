#!/usr/bin/env bash
set -euo pipefail

appdir="$1"
qt_libs="${2:-}"
export LC_ALL=C

while true; do
    needed="$(find "$appdir/usr" -type f \( -name '*.so*' -o -name printypo \) \
        -exec readelf -d {} + | awk -F '[][]' '/\(NEEDED\)/ && $2 ~ /^libQt6/ {print $2}' | sort -u)"
    copied=false
    for lib in $needed; do
        [ -f "$appdir/usr/lib/$lib" ] && continue
        if [ -z "$qt_libs" ] || [ ! -f "$qt_libs/$lib" ]; then
            echo "Missing Qt dependency: $lib" >&2
            exit 1
        fi
        cp -L "$qt_libs/$lib" "$appdir/usr/lib/$lib"
        copied=true
    done
    [ "$copied" = true ] || break
done
