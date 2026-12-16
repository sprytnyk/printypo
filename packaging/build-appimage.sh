#!/usr/bin/env bash
set -euo pipefail

command -v file >/dev/null 2>&1 || {
    echo "The AppImage tools need the file(1) utility; install file-utils (Fedora) or file (Debian)." >&2
    exit 1
}

LINUXDEPLOY_SHA256="${LINUXDEPLOY_SHA256:-df908b19f1ed1cdafa79508d415aa12d6c56ce4d56d4149aa8c09286718706e5}"
LINUXDEPLOY_QT_SHA256="${LINUXDEPLOY_QT_SHA256:-cfc1055b2b9dbc08412b579f20990b7b41a17b61beaa5847dc9477c96c9e9617}"
APPIMAGETOOL_SHA256="${APPIMAGETOOL_SHA256:-62aebc77c2149e96b593b94da9bbd1881e0984a56399ff6d7a03b7ddd7c9ce68}"

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${BUILD_DIR:-$root/build/release}"
tools_dir="${APPIMAGE_TOOLS:-$root/build/appimage-tools}"
out_dir="${OUT_DIR:-$root/build/release}"
appdir="$root/build/AppDir"
version="$(sed -n 's/^project(Printypo VERSION \([0-9][0-9.]*\).*/\1/p' "$root/CMakeLists.txt")"
version="${version:-0.0.0}"

if [ ! -x "$build_dir/printypo" ]; then
    echo "Build the release preset first: cmake --preset release && cmake --build --preset release" >&2
    exit 1
fi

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
    local name="$1" expected="$2" url="$3" override="$4"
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

ensure_tool linuxdeploy-x86_64.AppImage "$LINUXDEPLOY_SHA256" \
    https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage \
    LINUXDEPLOY_SHA256
ensure_tool linuxdeploy-plugin-qt-x86_64.AppImage "$LINUXDEPLOY_QT_SHA256" \
    https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage \
    LINUXDEPLOY_QT_SHA256
ensure_tool appimagetool-x86_64.AppImage "$APPIMAGETOOL_SHA256" \
    https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage \
    APPIMAGETOOL_SHA256

export PATH="$tools_dir:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1
export NO_STRIP=1
export QMAKE="${QMAKE:-$(command -v qmake6 || command -v qmake)}"
export ARCH=x86_64

icon_stage="$(mktemp -d)"
trap 'rm -rf -- "$icon_stage"' EXIT
launcher_svg="$icon_stage/printypo.svg"
cp "$root/resources/printypo-3d.svg" "$launcher_svg"

rm -rf "$appdir"
"$tools_dir/linuxdeploy-x86_64.AppImage" \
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
for lib in libQt6WaylandClient.so.6 libQt6WaylandEglClientHwIntegration.so.6; do
    wayland_lib="$(ldconfig -p | awk -v name="$lib" '$1 == name !found++ {print $NF}')"
    if [ -n "$wayland_lib" ]; then
        cp -L "$wayland_lib" "$appdir/usr/lib/$lib"
    fi
done
rm -rf "$appdir/usr/qml" "$appdir/usr/plugins/qmltooling" \
    "$appdir/usr/plugins/platforminputcontexts" "$appdir/usr/plugins/platformthemes" \
    "$appdir/usr/plugins/styles" "$appdir/usr/plugins/iconengines"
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

for _ in 1 2 3; do
    missing="$(find "$appdir" -name '*.so*' -type f -exec ldd {} \; 2>/dev/null \
        | awk '/not found/{print $1}' | sort -u)"
    [ -z "$missing" ] && break
    for lib in $missing; do
        lib_path="$(ldconfig -p | awk -v name="$lib" '$1 == name !found++ {print $NF}')"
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
    if [ -f "$here/usr/share/applications/printypo.desktop" ] \
        && [ ! -f "$data/applications/printypo.desktop" ] \
        && [ ! -f /usr/share/applications/printypo.desktop ]; then
        partial="$data/applications/printypo.desktop.part.$$"
        failed=0
        {
            while IFS= read -r line || [ -n "$line" ]; do
                case "$line" in
                Exec=*)
                    exec_value="$(desktop_exec_value "$APPIMAGE")" \
                        || { failed=1; break; }
                    printf 'Exec="%s" %%F\n' "$exec_value" \
                        || { failed=1; break; }
                    ;;
                *)
                    printf '%s\n' "$line" || { failed=1; break; }
                    ;;
                esac
            done < "$here/usr/share/applications/printypo.desktop"
        } > "$partial" || failed=1
        if [ "$failed" -eq 0 ] \
            && mv -f "$partial" "$data/applications/printypo.desktop"; then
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
configure_desktop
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

"$tools_dir/appimagetool-x86_64.AppImage" "$appdir" \
    "$out_dir/Printypo-$version-x86_64.AppImage"

echo "Built $out_dir/Printypo-$version-x86_64.AppImage"
