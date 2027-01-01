# Wave Mixer

[Русская версия](README.ru.md)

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

## Language

Wave Mixer uses the system language by default. Choose **Mixer → Language**
to select English, Russian or the system default. Restart to apply the choice.

Translation sources are in `src/translations/`. After editing the TS files,
regenerate the embedded QM files with Qt Linguist:

```sh
lrelease6 src/translations/wave_mixer_ru.ts -qm src/translations/wave_mixer_ru.qm
lrelease6 src/translations/widgets_ru.ts -qm src/translations/widgets_ru.qm
```

## Source groups and mute

Choose **Mixer → Create group**, then right-click a source and move it into
the group. Groups can be expanded, renamed or removed from their context menu.
Membership and expansion are saved across restarts. Moving a source also
moves other streams from the same application. New streams from that application
automatically join its group. Expanded sources and their routes are marked
with a colored border.

Sources use their application icons when available. Group icons show up to
four distinct applications automatically. Right-click a group and choose
**Group icon** to select an application icon, browse for an image, or return
to automatic icons. The selected image is saved locally.

The group volume slider scales all member source volumes proportionally.
Individual source sliders retain their relative levels. The group level meter
shows combined activity estimated from the member peak meters.

Group controls apply to all currently available members, including their
routes to each output.

Use the speaker button on a source to mute it on every output, or the speaker
in a matrix cell to mute only that route. The speaker at the top mutes all
outputs. Muting preserves the previous route level, and group and master mute
restore the previous mute states when switched off.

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

## Install and update

For automatic installation on Arch, CachyOS, EndeavourOS, Garuda, Ubuntu
24.04+, Debian 13+ and Fedora (x86_64 or ARM64), run

```sh
curl -fsSL https://wavemixer.toshta.su/install.sh | bash
```

The [installer](docs/install.sh) needs an interactive terminal and administrator
access. It verifies the repository signing key and configures package updates.
Inspect it first with `curl -fsSLo wave-mixer-install.sh https://wavemixer.toshta.su/install.sh`
and run `bash wave-mixer-install.sh --dry-run` for detection only.

### Manual repository installation

Download the key and verify its fingerprint before installing it

```sh
curl -fsSLo wave-mixer.asc https://wavemixer.toshta.su/packages.asc
gpg --show-keys --with-fingerprint wave-mixer.asc
```

The primary fingerprint must be `259E 62A3 4005 ACBE A792 FF6C E8BA C9C6 F63E 8BBC`.
Stop if it differs.

**Arch / CachyOS / EndeavourOS / Garuda**

```bash
sudo pacman-key --add wave-mixer.asc
sudo pacman-key --lsign-key 259E62A34005ACBEA792FF6CE8BAC9C6F63E8BBC
printf '\n[wave-mixer]\nSigLevel = Required DatabaseRequired\nServer = https://wavemixer.toshta.su/arch/$arch\n' | sudo tee -a /etc/pacman.conf
sudo pacman -Syu wave-mixer
```

Add the repository stanza only once. The commands use Bash syntax.

**Ubuntu 24.04+ / Debian 13+**

```sh
sudo install -d -m 755 /etc/apt/keyrings
sudo install -m 644 wave-mixer.asc /etc/apt/keyrings/wave-mixer.asc
echo 'deb [signed-by=/etc/apt/keyrings/wave-mixer.asc] https://wavemixer.toshta.su/apt/ ./' | sudo tee /etc/apt/sources.list.d/wave-mixer.list
sudo apt-get update
sudo apt-get install wave-mixer
```

**Fedora**

```sh
sudo install -d -m 755 /etc/pki/rpm-gpg /etc/yum.repos.d
sudo install -m 644 wave-mixer.asc /etc/pki/rpm-gpg/wave-mixer.asc
sudo rpm --import /etc/pki/rpm-gpg/wave-mixer.asc
printf '[wave-mixer]\nname=Wave Mixer\nbaseurl=https://wavemixer.toshta.su/rpm/\nenabled=1\ngpgcheck=1\nrepo_gpgcheck=1\ngpgkey=file:///etc/pki/rpm-gpg/wave-mixer.asc\n' | sudo tee /etc/yum.repos.d/wave-mixer.repo
sudo dnf install wave-mixer
```

Update using your system package manager. Alternatively, download the matching
architecture from [GitHub Releases](https://github.com/EvilToasterDBU/wave-mixer/releases/latest).
For automatic Flatpak updates, add the signed remote

```sh
flatpak remote-add --user --if-not-exists wave-mixer https://wavemixer.toshta.su/wave-mixer.flatpakrepo
flatpak install --user wave-mixer su.toshta.wave-mixer
flatpak run su.toshta.wave-mixer
flatpak update --user su.toshta.wave-mixer
```

Alternatively, install a Flatpak bundle with `flatpak install --user FILE.flatpak`, or mark
an AppImage executable with `chmod +x FILE.AppImage` and run it. DEB and RPM
packages can be installed with `sudo apt install ./FILE.deb` and
`sudo dnf install ./FILE.rpm` respectively. AppImage and standalone bundles
do not receive updates from the system repository.

## Publishing releases

For a new release, update VERSION in CMakeLists.txt on main and push the
matching vX.Y.Z tag. Linux packages builds both architectures. Signed update
repositories verifies the release, indexes the packages and deploys docs
plus the generated indexes to GitHub Pages. Run the latter workflow manually
on main to republish the latest release after website changes.
