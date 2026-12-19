#!/usr/bin/env bash
set -euo pipefail

command -v file >/dev/null 2>&1 || {
    echo "The AppImage tools need the file(1) utility; install file-utils (Fedora) or file (Debian)." >&2
    exit 1
}

ARCH="$(uname -m)"
export ARCH
case "$ARCH" in
    x86_64)
        linuxdeploy_sha=36afdc02a991409fc418c110ecc23b1d0e89b792b437551d64a165c585efb0a1
        qt_sha=cfc1055b2b9dbc08412b579f20990b7b41a17b61beaa5847dc9477c96c9e9617
        appimagetool_sha=e8c1169c4af66c3184d7ee110713d4be04befe671fa358e2c1591ee840553b03
        ;;
    aarch64)
        linuxdeploy_sha=25703f02796c400e02126d3caa844048f6bc9701e38a723e3f2644346ecec287
        qt_sha=d5b5a9020065cefda8c7af7c9500f686b23640eac50c88201a81752c6ee2e49c
        appimagetool_sha=d6a061996de690434996c2a523eafedd0a23780aaf02d69ce364537e71607e94
        ;;
    *)
        echo "Unsupported AppImage architecture: $ARCH" >&2
        exit 1
        ;;
esac

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$script_dir/../.." && pwd)"
build_dir="${BUILD_DIR:-$root/build/release}"
tools_dir="${APPIMAGE_TOOLS:-$root/build/appimage-tools}"
out_dir="${OUT_DIR:-$root/build/release}"
appdir="$root/build/AppDir"

if [ ! -x "$build_dir/printypo" ]; then
    echo "Build the release preset first: cmake --preset release && cmake --build --preset release" >&2
    exit 1
fi
version="$("$build_dir/printypo" --version)"
version="${version#printypo }"

command -v sha256sum >/dev/null 2>&1 || {
    echo "sha256sum is required to verify the AppImage tools" >&2
    exit 1
}

mkdir -p "$tools_dir" "$out_dir"

hash_of() {
    sha256sum "$1" | awk '{print $1}'
}

check_hash() {
    local path="$1" expected="$2" name="$3" override="$4"
    local actual
    actual="$(hash_of "$path")"
    [ "$actual" = "$expected" ] && return 0
    {
        echo "$name failed its SHA-256 check; it was not used"
        echo "  expected: $expected"
        echo "  actual:   $actual"
        echo "A cached copy is discarded and fetched again automatically. If this"
        echo "was a fresh download, the upstream continuous build changed and the"
        echo "pin in this script must be updated. Alternatively set $override to"
        echo "the hash you trust."
    } >&2
    return 1
}

ensure_tool() {
    local repo="$1" expected="$2" override="$3"
    local name="${repo##*/}-$ARCH.AppImage"
    local url="https://github.com/$repo/releases/download/continuous/$name"
    local path="$tools_dir/$name"
    local partial="$path.part.$$"
    if [ -f "$path" ]; then
        if check_hash "$path" "$expected" "$name" "$override"; then
            [ -x "$path" ] || chmod +x "$path"
            return 0
        fi
        echo "Discarding the stale cached copy of $name" >&2
        rm -f "$path"
    fi
    echo "Downloading $name"
    find "$tools_dir" -maxdepth 1 -name "$name.part.*" -mmin +60 -delete 2>/dev/null || true
    rm -f "$partial"
    if ! curl -L --fail --max-time 300 -o "$partial" "$url"; then
        rm -f "$partial"
        return 1
    fi
    if ! check_hash "$partial" "$expected" "$name" "$override"; then
        rm -f "$partial"
        return 1
    fi
    chmod +x "$partial"
    mv -f "$partial" "$path"
}

ensure_tool linuxdeploy/linuxdeploy "${LINUXDEPLOY_SHA256:-$linuxdeploy_sha}" LINUXDEPLOY_SHA256
ensure_tool linuxdeploy/linuxdeploy-plugin-qt "${LINUXDEPLOY_QT_SHA256:-$qt_sha}" LINUXDEPLOY_QT_SHA256
ensure_tool AppImage/appimagetool "${APPIMAGETOOL_SHA256:-$appimagetool_sha}" APPIMAGETOOL_SHA256

export PATH="$tools_dir:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1
export NO_STRIP=1
export QMAKE="${QMAKE:-$(command -v qmake6 || command -v qmake)}"

icon_stage="$(mktemp -d)"
trap 'rm -rf -- "$icon_stage"' EXIT
launcher_svg="$icon_stage/printypo.svg"
cp "$root/resources/printypo-3d.svg" "$launcher_svg"

rm -rf "$appdir"
"$tools_dir/linuxdeploy-$ARCH.AppImage" \
    --appdir "$appdir" \
    --executable "$build_dir/printypo" \
    --desktop-file "$root/resources/printypo.desktop" \
    --icon-file "$launcher_svg" \
    --plugin qt

qt_plugins="$("$QMAKE" -query QT_INSTALL_PLUGINS)"
mkdir -p "$appdir/usr/plugins/platforms"
for plugin in "$qt_plugins"/platforms/libqwayland*.so "$qt_plugins/platforms/libqminimal.so"; do
    if [ -f "$plugin" ]; then
        cp -L "$plugin" "$appdir/usr/plugins/platforms/"
    fi
done
for dir in wayland-decoration-client wayland-graphics-integration-client wayland-shell-integration tls; do
    if [ -d "$qt_plugins/$dir" ]; then
        cp -a "$qt_plugins/$dir" "$appdir/usr/plugins/"
    fi
done
rm -rf "$appdir/usr/qml" "$appdir/usr/plugins/qmltooling" \
    "$appdir/usr/plugins/platforminputcontexts" "$appdir/usr/plugins/platformthemes" \
    "$appdir/usr/plugins/styles" "$appdir/usr/plugins/iconengines"
install -Dm644 "$qt_plugins/platformthemes/libqxdgdesktopportal.so" \
    "$appdir/usr/plugins/platformthemes/libqxdgdesktopportal.so"
find "$appdir/usr/plugins/imageformats" -type f ! -name 'libqjpeg.so' -delete
if [ -f "$qt_plugins/imageformats/libqjpeg.so" ]; then
    cp -a "$qt_plugins/imageformats/libqjpeg.so" \
        "$appdir/usr/plugins/imageformats/libqjpeg.so"
fi
for lib in libQt6Pdf libQt6Quick libQt6Qml libQt6QmlModels libQt6QmlMeta \
           libQt6QmlWorkerScript libQt6PrintSupport \
           libQt6OpenGLWidgets libQt6Svg libKF6Archive libaom librav1e \
           libSvtAv1Enc libjxl libOpenEXR libOpenEXRCore libIex libIlmThread \
           libImath libheif libavif libtiff libwebp libopenjp2 libraw; do
    rm -f "$appdir"/usr/lib/${lib}*.so*
done

bash "$script_dir/qt-dependencies.sh" "$appdir" "$("$QMAKE" -query QT_INSTALL_LIBS)"

for _ in 1 2 3; do
    missing="$(find "$appdir" -name '*.so*' -type f -exec ldd {} \; 2>/dev/null \
        | awk '/not found/{print $1}' | sort -u)"
    [ -z "$missing" ] && break
    for lib in $missing; do
        lib_path="$(ldconfig -p | awk -v name="$lib" '$1 == name && !found++ {print $NF}')"
        if [ -n "$lib_path" ]; then
            cp -L "$lib_path" "$appdir/usr/lib/$lib"
        fi
    done
done

rm -f "$appdir/AppRun"
cat > "$appdir/AppRun" <<'LAUNCHER'
#!/bin/sh
here="$(dirname "$(readlink -f "$0")")"

desktop_exec_value() {
    printf '%s' "$1" \
        | sed -e 's/[\\"`$]/\\&/g' -e 's/\\/\\\\/g' -e 's/%/%%/g'
}

configure_desktop() {
    [ -n "${APPIMAGE:-}" ] || return 0
    data="${XDG_DATA_HOME:-$HOME/.local/share}"
    mkdir -p "$data/applications" "$data/icons/hicolor" || return 0
    cp -R "$here/usr/share/icons/hicolor/." "$data/icons/hicolor/" 2>/dev/null || true
    mime="mime/packages/printypo.xml"
    if ! cmp -s "$here/usr/share/$mime" "$data/$mime" \
        && install -Dm644 "$here/usr/share/$mime" "$data/$mime"; then
        command -v update-mime-database >/dev/null 2>&1 \
            && update-mime-database "$data/mime" 2>/dev/null
    fi
    entry="$data/applications/printypo.desktop"
    if [ -f "$here/usr/share/applications/printypo.desktop" ] \
        && [ ! -f /usr/share/applications/printypo.desktop ] \
        && { [ ! -e "$entry" ] || grep -qx 'X-Printypo-AppImage=true' "$entry"; }; then
        partial="$entry.part.$$"
        failed=0
        {
            while IFS= read -r line || [ -n "$line" ]; do
                case "$line" in
                Exec=*)
                    exec_value="$(desktop_exec_value "$APPIMAGE")" \
                        || { failed=1; break; }
                    printf 'Exec="%s" %%F\nX-Printypo-AppImage=true\n' "$exec_value" \
                        || { failed=1; break; }
                    ;;
                *)
                    printf '%s\n' "$line" || { failed=1; break; }
                    ;;
                esac
            done < "$here/usr/share/applications/printypo.desktop"
        } > "$partial" || failed=1
        if [ "$failed" -eq 0 ] && ! cmp -s "$partial" "$entry" \
            && mv -f "$partial" "$entry"; then
            command -v update-desktop-database >/dev/null 2>&1 \
                && update-desktop-database -q "$data/applications" 2>/dev/null
            command -v kbuildsycoca6 >/dev/null 2>&1 \
                && kbuildsycoca6 --noincremental >/dev/null 2>&1 &
        else
            rm -f "$partial"
        fi
    fi
    command -v gtk-update-icon-cache >/dev/null 2>&1 \
        && gtk-update-icon-cache -f -t "$data/icons/hicolor" >/dev/null 2>&1
    return 0
}
if [ "$#" -ne 1 ] || [ "$1" != "--version" ]; then
    configure_desktop
    set -- -platformtheme xdgdesktopportal "$@"
fi
export LD_LIBRARY_PATH="$here/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$here/usr/bin/printypo" "$@"
LAUNCHER
chmod +x "$appdir/AppRun"

icons_dir="$appdir/usr/share/icons/hicolor"
for size in 16 22 24 32 48 64 128 256 512; do
    mkdir -p "$icons_dir/${size}x${size}/apps"
    rsvg-convert -w "$size" -h "$size" "$launcher_svg" -o \
        "$icons_dir/${size}x${size}/apps/printypo.png"
done

cp "$icons_dir/256x256/apps/printypo.png" "$appdir/printypo.png"
ln -sf printypo.png "$appdir/.DirIcon"
install -Dm644 "$root/LICENSE" "$appdir/usr/share/doc/printypo/copyright"
install -m644 "$root"/resources/qt/*.txt "$appdir/usr/share/doc/printypo/"
install -Dm644 "$root/resources/printypo.xml" "$appdir/usr/share/mime/packages/printypo.xml"

name="Printypo-$version-linux-$ARCH"
"$tools_dir/appimagetool-$ARCH.AppImage" "$appdir" "$out_dir/$name.AppImage"
tar -czf "$out_dir/$name.tar.gz" -C "$out_dir" "$name.AppImage"

echo "Built $out_dir/$name.tar.gz"
