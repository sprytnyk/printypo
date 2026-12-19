#!/bin/bash
set -euo pipefail

app=build/mac/Printypo.app
archive="build/mac/${NAME:?}.tar.gz"
resources="$app/Contents/Resources"
iconset=build/mac/Printypo.iconset
mkdir -p "$resources" "$iconset"
cp resources/printypo-32.png "$iconset/icon_32x32.png"
cp resources/printypo-256.png "$iconset/icon_256x256.png"
iconutil -c icns -o "$resources/Printypo.icns" "$iconset"
cp LICENSE "$resources/Printypo-LICENSE.txt"
cp resources/menu-icons/LICENSE.txt "$resources/Phosphor-LICENSE.txt"
cp resources/qt/*.txt "$resources/"
lcms="$RUNNER_TEMP/lcms2-2.17"
for notice in "$lcms"/LICENSE* "$lcms"/COPYING*; do
    if [[ -s "$notice" && -f "$notice" ]]; then
        cp "$notice" "$resources/LittleCMS-LICENSE.txt"
        break
    fi
done
if [[ ! -s "$resources/LittleCMS-LICENSE.txt" ]]; then
    echo "Missing LittleCMS licence in $lcms" >&2
    exit 1
fi
macdeployqt "$app" -no-codesign

while IFS= read -r -d '' binary; do
    if [[ "$(file -b "$binary")" != *Mach-O* ]]; then
        continue
    fi
    if [[ "$(lipo -archs "$binary")" != "$ARCH" ]]; then
        lipo "$binary" -thin "$ARCH" -output "$binary"
    fi
    test "$(lipo -archs "$binary")" = "$ARCH"
    otool -L "$binary" | awk '
        NR > 1 && $1 !~ /^(@|\/System\/Library\/|\/usr\/lib\/)/ {
            print "External dependency:", $1
            failed = 1
        }
        END { exit failed }
    '
    codesign --force --sign - "$binary"
done < <(find "$app/Contents" -type f -print0)

for framework in "$app"/Contents/Frameworks/*.framework; do
    codesign --force --sign - "$framework"
done
codesign --force --sign - "$app"
COPYFILE_DISABLE=1 tar -C build/mac -czf "$archive" Printypo.app

extracted=$(mktemp -d "$RUNNER_TEMP/printypo.XXXXXX")
tar -xzf "$archive" -C "$extracted"
app="$extracted/Printypo.app"
binary="$app/Contents/MacOS/Printypo"
plutil -lint "$app/Contents/Info.plist"
test "$(lipo -archs "$binary")" = "$ARCH"
test -s "$app/Contents/Resources/LittleCMS-LICENSE.txt"
for file in Qt-NOTICE.txt LGPL-3.0.txt GPL-3.0.txt; do
    cmp "resources/qt/$file" "$app/Contents/Resources/$file"
done
codesign --verify --deep --strict "$app"
test -f "$app/Contents/PlugIns/platforms/libqcocoa.dylib"
test -f "$app/Contents/PlugIns/imageformats/libqjpeg.dylib"
test "$("$binary" --version)" = "printypo $VERSION"
export PRINTYPO_NO_CUPS=1 PRINTYPO_NO_SETTINGS=1 PRINTYPO_NO_RECOVERY=1 PRINTYPO_NO_UPDATE_CHECK=1
"$binary" --startup-probe | grep -F '"ready":true'
"$binary" --benchmark resources/printypo-256.png | grep -F '"sourcePixels":65536'
