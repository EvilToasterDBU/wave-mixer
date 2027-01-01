#!/bin/bash
set -euo pipefail
arch=$(uname -m)
version=$(awk '/^  VERSION /{print $2;exit}' CMakeLists.txt)
name=wave-mixer-$version-$arch
id=su.toshta.wave-mixer
root=$PWD/build/AppDir
mkdir -p "$root"
tar xf "out/$name.tar.gz" -C "$root"
lib=/usr/lib/$(gcc -dumpmachine)
plugins=$lib/qt6/plugins
mkdir -p "$root/usr/lib" "$root/usr/plugins"
for type in platforms imageformats iconengines platformthemes xcbglintegrations wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
  if [[ -d $plugins/$type ]]; then cp -r "$plugins/$type" "$root/usr/plugins/"; fi
done
# Include Qt plugins and the native PipeWire client stack. The host supplies
# the graphics drivers, glibc and the session's running PipeWire server.
cp -r "$lib/pipewire-0.3" "$lib/spa-0.2" "$lib/pulseaudio" "$root/usr/lib/"
cp -r /usr/share/pipewire "$root/usr/share/"
find "$root/usr/plugins" "$root/usr/lib" "$root/usr/bin" -type f \( -name '*.so*' -o -name wave-mixer \) -exec ldd {} \; |
  awk '$2=="=>" && $3~/^\// {print $3}' | sort -u >build/libs
while read -r dep; do
  case ${dep##*/} in
    libc.so.*|libdl.so.*|libm.so.*|libpthread.so.*|librt.so.*|libresolv.so.*|libGL*.so.*|libEGL*.so.*|libdrm*.so.*|libgbm.so.*|libwayland-*.so.*|libX*.so.*) continue ;;
  esac
  cp -L "$dep" "$root/usr/lib/"
done < build/libs
cat > "$root/usr/bin/qt.conf" <<'CONF'
[Paths]
Prefix=..
Plugins=plugins
CONF
cat > "$root/AppRun" <<'RUN'
#!/bin/sh
base=$(dirname "$(readlink -f "$0")")/usr
export LD_LIBRARY_PATH="$base/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$base/plugins"
export PIPEWIRE_MODULE_DIR="$base/lib/pipewire-0.3"
export SPA_PLUGIN_DIR="$base/lib/spa-0.2"
export PIPEWIRE_CONFIG_DIR="$base/share/pipewire"
exec "$base/bin/wave-mixer" "$@"
RUN
chmod +x "$root/AppRun"
cp src/images/wave-mixer.svg "$root/$id.svg"
cp src/appdata/$id.desktop "$root/"
case $arch in
  x86_64) asset=657374641; hash=617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46 ;;
  aarch64) asset=657373827; hash=9a72a744d221576c9347ec074243acc5c3c7568896b12714e0e82e9f0bf47900 ;;
esac
auth=()
if [[ -n ${GH_TOKEN:-} ]]; then auth=(-H "Authorization: Bearer $GH_TOKEN"); fi
curl -fsSL --retry 3 "${auth[@]}" -H 'Accept: application/octet-stream' "https://api.github.com/repos/AppImage/type2-runtime/releases/assets/$asset" -o build/runtime
echo "$hash  build/runtime" | sha256sum -c -
image=out/$name.AppImage
mksquashfs "$root" build/appimage.squashfs -noappend -comp zstd -processors 2 -no-progress
cat build/runtime build/appimage.squashfs > "$image"
chmod +x "$image"
# The upstream command-line parser returns 1 for --version.
APPIMAGE_EXTRACT_AND_RUN=1 QT_QPA_PLATFORM=offscreen "$image" --version >build/appimage-version.log 2>&1 || test "$?" -eq 1
cat build/appimage-version.log
grep -F "wave-mixer $version" build/appimage-version.log

branch=25.08
flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak install --user --noninteractive --no-related flathub org.freedesktop.Platform//$branch org.freedesktop.Sdk//$branch
flatpak build-init build/sandbox "$id" org.freedesktop.Sdk org.freedesktop.Platform "$branch" --type=app
cp -r "$root/usr/." build/sandbox/files/
# Flatpak validates exported icons through the host image loaders.
rm "build/sandbox/files/share/icons/hicolor/scalable/apps/$id.svg"
mkdir -p build/sandbox/files/share/icons/hicolor/256x256/apps
rsvg-convert -w 256 -h 256 src/images/wave-mixer.svg -o "build/sandbox/files/share/icons/hicolor/256x256/apps/$id.png"
cp "$root/AppRun" build/sandbox/files/bin/start-wave
sed -i 's|)/usr|)/..|' build/sandbox/files/bin/start-wave
sed -i 's/^Exec=.*/Exec=start-wave/' "build/sandbox/files/share/applications/$id.desktop"
flatpak build-finish build/sandbox --command=start-wave --share=ipc --socket=wayland --socket=fallback-x11 --socket=pulseaudio --filesystem=xdg-run/pipewire-0 --filesystem=xdg-data/applications:ro --filesystem=xdg-data/icons:ro --filesystem=xdg-data/flatpak/exports/share:ro --filesystem=/var/lib/flatpak/exports/share:ro --device=dri --talk-name=org.kde.StatusNotifierWatcher
flatpak build-export build/flatpak-repo build/sandbox
flatpak build-bundle build/flatpak-repo "out/$name.flatpak" "$id" --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo
flatpak install --user --noninteractive --bundle "out/$name.flatpak"
flatpak run --user --env=QT_QPA_PLATFORM=offscreen "$id" --version >build/flatpak-version.log 2>&1 || test "$?" -eq 1
cat build/flatpak-version.log
grep -F "wave-mixer $version" build/flatpak-version.log
