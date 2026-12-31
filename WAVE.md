# qpwgraph Wave Mixer

Local branch based on qpwgraph 1.1.0. Install the upstream build dependencies,
libpulse development headers and Ninja. Run PipeWire with pipewire-pulse.

```sh
cmake -S . -B build -G Ninja -DCONFIG_XUNIQUE=OFF
cmake --build build
./build/src/qpwgraph
```

## Routing matrix

Rows are playback streams. Columns are physical and virtual sinks. Click + to
add a direct PipeWire route. Click Linked to disconnect only that pair.
Complete fills in missing matching channels. A dash means no compatible
ports are available. Hover over names for their full text.

Stream gain and mute affect every destination on the row. Output gain and
mute affect every source on the column. There is no per-cell gain or automatic
bus creation. Links live in the current PipeWire graph and may disappear
when an application recreates a stream or the session manager changes routes.

Use Ctrl+Shift+M to switch between the matrix and the full graph for custom
port mappings, capture and MIDI. Settings use a separate qpwgraph-wave name.
The build retains upstream install paths. Run from the build directory
to keep the system qpwgraph installation intact.
