#!/bin/bash
set -euo pipefail
arch=$(uname -m)
version=$(awk '/^  VERSION /{print $2;exit}' CMakeLists.txt)
name=wave-mixer-$version-$arch
cmake -S . -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel 3
mkdir -p out
for type in DEB RPM; do
 cpack --config build/CPackConfig.cmake -G "$type" -B build/packages -D CPACK_PACKAGE_FILE_NAME="$name"
 cp build/packages/"$name".${type,,} out/
done
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
DESTDIR="$root" cmake --install build --strip
tar -C "$root" -czf "out/$name.tar.gz" usr
cat >"$root/.PKGINFO" <<PKG
pkgname = wave-mixer
pkgver = $version-1
pkgdesc = PipeWire audio mixer with independent send levels
url = https://github.com/EvilToasterDBU/wave-mixer
builddate = $(date +%s)
packager = EvilToasterDBU
size = $(du -sb "$root/usr"|cut -f1)
arch = $arch
license = GPL-2.0-or-later
depend = qt6-base
depend = qt6-svg
depend = libpipewire
depend = pipewire-pulse
depend = libpulse
depend = alsa-lib
PKG
tar --owner=0 --group=0 -C "$root" --zstd -cf "out/wave-mixer-$version-1-$arch.pkg.tar.zst" .PKGINFO usr
dpkg-deb -c out/*.deb
rpm -qpl out/*.rpm
