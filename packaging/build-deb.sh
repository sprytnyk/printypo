#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "=== Debian build (Debian trixie container) ==="
podman run --rm \
    -v "$root:/src:ro" \
    -v "$root/build/deb-out:/out" \
    -w /src \
    debian:trixie \
    /bin/bash -c '
set -euo pipefail
mkdir -p /out

echo "=== Installing build dependencies ==="
apt-get update -qq
apt-get install -y --no-install-recommends \
    build-essential debhelper cmake ninja-build qt6-base-dev qt6-tools-dev-tools \
    qt6-l10n-tools libxkbcommon-dev \
    liblcms2-dev libcups2-dev zlib1g-dev poppler-utils

echo "=== Copying source to writable dir ==="
rm -rf /work
mkdir -p /work
tar -C /src --exclude=./build --exclude=./Testing -cf - . | tar -C /work -xf -

echo "=== Building package ==="
cd /work
dpkg-buildpackage -us -uc -b

echo "=== Copying result back ==="
cp -v ../*.deb /out/
ls -lh /out/
'
