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

The first adjustment inserts a session-local PipeWire DSP node for the route.
It stays active in the graph and tray. **Quitting the application restores
nonzero sends to direct links at 100% and removes zero-level sends.** Keep
the application running to retain the mix. Links live in the current PipeWire graph and may disappear
when an application recreates a stream or the session manager changes routes.

Use Ctrl+Shift+M to switch between the matrix and the full graph for custom
port mappings, capture and MIDI. Settings use a separate qpwgraph-wave name.
