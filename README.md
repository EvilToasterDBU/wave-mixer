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

## Установка и обновления / Install and update

Выполните в терминале / Run in a terminal

```sh
curl -fsSL https://wavemixer.toshta.su/install.sh | bash
```

The [installer](docs/install.sh) detects Arch, CachyOS, EndeavourOS, Garuda,
Ubuntu 24.04+, Debian 13+ or Fedora on x86_64 and ARM64. It verifies the
[signing key](docs/packages.asc) fingerprint
`259E62A34005ACBEA792FF6CE8BAC9C6F63E8BBC`, adds the signed repository and
installs Wave Mixer. It requires an interactive terminal and administrator
access. On Arch it performs a full system upgrade with `pacman -Syu`.
Subsequent updates use the distribution's package manager.

For inspection or a detection-only check:

```sh
curl -fsSLo wave-mixer-install.sh https://wavemixer.toshta.su/install.sh
less wave-mixer-install.sh
bash wave-mixer-install.sh --dry-run
bash wave-mixer-install.sh
```

## Publishing releases

For a new release, update VERSION in CMakeLists.txt on main and push the
matching vX.Y.Z tag. Linux packages builds both architectures. Signed update
repositories verifies the release, indexes the packages and deploys docs
plus the generated indexes to GitHub Pages. Run the latter workflow manually
on main to republish the latest release after website changes.
