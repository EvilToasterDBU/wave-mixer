# Wave Mixer

PipeWire mixer for Linux by EvilToasterDBU aka toshtaru. Based on [qpwgraph](https://gitlab.freedesktop.org/rncbc/qpwgraph) by rncbc aka Rui Nuno Capela. GPL-2.0-or-later.

[Download for Linux](https://github.com/EvilToasterDBU/wave-mixer/releases/latest) · [Upstream documentation](UPSTREAM.md)

Local branch based on qpwgraph 1.1.0. Install the upstream build dependencies,
libpulse development headers and Ninja. Run PipeWire with pipewire-pulse.

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/src/wave-mixer
```

## Routing matrix

Rows are playback streams. Columns are physical and virtual sinks. Click + to
add a direct PipeWire route. Click Linked to disconnect only that pair.
Complete fills in missing matching channels. A dash means no compatible
ports are available. Hover over names for their full text.

Stream gain and mute affect every destination on the row. Output gain and
mute affect every source on the column. The green slider in each linked cell
scales just that route. 50% means half the signal amplitude (about -6 dB).
0% silences the route without disconnecting it. Use Linked to remove the route.

Wave Mixer saves routes, levels and mute settings and reapplies them when
matching streams and outputs return. Device and stream changes are detected
automatically, including while the window is hidden. Enable **Mixer → Start at
login** for native installations to restore the mix after reboot. For Flatpak,
configure startup in your desktop settings. Independent send levels require
Wave Mixer to remain running in the tray. On exit, nonzero sends become direct
links at 100% and zero-level sends are disconnected until the next start.

Streams are matched by application identity, name and media role. Multiple
identical streams may be matched in discovery order.

Use Ctrl+Shift+M to switch between the matrix and the full graph for custom
port mappings, capture and MIDI. Settings use a separate qpwgraph-wave name.

## Language / Язык

Wave Mixer uses the system language by default. Choose **Mixer → Language**
or **Микшер → Язык** to select English, Russian or the system default.
Restart the application to apply the choice.

Translation sources are in `src/translations/`. After editing the TS files,
regenerate the embedded QM files with Qt Linguist:

```sh
lrelease6 src/translations/wave_mixer_ru.ts -qm src/translations/wave_mixer_ru.qm
lrelease6 src/translations/widgets_ru.ts -qm src/translations/widgets_ru.qm
```

## Channel names and virtual outputs

Right-click a channel and choose **Rename channel** to set a display name in
Wave Mixer. Clear the name to restore the original label. Labels fit the fixed width of
the channel and show the full name on hover.

Use **Mixer → Create virtual output** or the channel context menu to create
a stereo virtual sink such as StreamMix or StreamMediaMix. Its monitor is
available to recording applications as a source. Wave Mixer recreates its
virtual outputs when it starts if they are missing. Right-click a virtual
output to remove it and its active connections. Creation requires
pipewire-pulse with support for module-null-sink. Renaming a channel changes
its Wave Mixer label, while the virtual device retains its original system
name.

## Установка и обновления / Package updates

Для x86_64 и ARM64 выберите свой дистрибутив и выполните команды один раз.
Если репозиторий уже подключён, перейдите к [обновлению](#upgrade).

Choose your distribution and follow the setup steps once. If already configured,
skip to [upgrading](#upgrade).

Сверьте отпечаток ключа перед импортом. Verify the [signing key](docs/packages.asc)
before importing it.

```sh
curl -fsSLo wave-mixer.asc https://wavemixer.toshta.su/packages.asc
gpg --show-keys --fingerprint wave-mixer.asc
```

`259E 62A3 4005 ACBE A792  FF6C E8BA C9C6 F63E 8BBC`

### Arch Linux · CachyOS · EndeavourOS

```sh
curl -fsSLo wave-mixer.asc https://wavemixer.toshta.su/packages.asc &&
gpg --show-keys --with-colons wave-mixer.asc | grep -q '^fpr:::::::::259E62A34005ACBEA792FF6CE8BAC9C6F63E8BBC:' &&
sudo pacman-key --add wave-mixer.asc &&
sudo pacman-key --lsign-key 259E62A34005ACBEA792FF6CE8BAC9C6F63E8BBC &&
sudo sh -ec '
  if ! grep -Fxq "[wave-mixer]" /etc/pacman.conf; then
    echo "
[wave-mixer]
SigLevel = Required DatabaseRequired
Server = https://wavemixer.toshta.su/arch/\$arch" >> /etc/pacman.conf
  fi
' &&
sudo pacman -Syu wave-mixer
```

### Ubuntu · Debian

```sh
sudo install -d -m 755 /etc/apt/keyrings
sudo install -m 644 wave-mixer.asc /etc/apt/keyrings/wave-mixer.asc
echo 'deb [signed-by=/etc/apt/keyrings/wave-mixer.asc] https://wavemixer.toshta.su/apt/ ./' | sudo tee /etc/apt/sources.list.d/wave-mixer.list
sudo apt update
sudo apt install wave-mixer
```

### Fedora · DNF

```sh
sudo install -m 644 wave-mixer.asc /etc/pki/rpm-gpg/wave-mixer.asc
printf '%s\n' '[wave-mixer]' 'name=Wave Mixer' 'baseurl=https://wavemixer.toshta.su/rpm/' 'enabled=1' 'gpgcheck=1' 'repo_gpgcheck=1' 'gpgkey=file:///etc/pki/rpm-gpg/wave-mixer.asc' | sudo tee /etc/yum.repos.d/wave-mixer.repo
sudo dnf install wave-mixer
```

<a id="upgrade"></a>

### Обновление / Upgrade

| Дистрибутив / Distribution | Команда / Command |
| --- | --- |
| Arch Linux, CachyOS, EndeavourOS | `sudo pacman -Syu` |
| Debian, Ubuntu | `sudo apt update && sudo apt install --only-upgrade wave-mixer` |
| Fedora | `sudo dnf upgrade --refresh wave-mixer` |

## Publishing releases

For a new release, update VERSION in CMakeLists.txt on main and push the
matching vX.Y.Z tag. Linux packages builds both architectures. Signed update
repositories verifies the release, indexes the packages and deploys docs
plus the generated indexes to GitHub Pages. Run the latter workflow manually
on main to republish the latest release after website changes.
