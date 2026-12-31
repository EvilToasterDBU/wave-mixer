# qpwgraph Wave Mixer

Local branch based on qpwgraph 1.1.0. Install the upstream build dependencies,
libpulse development headers and Ninja. Run PipeWire with pipewire-pulse.

```sh
cmake -S . -B build -G Ninja -DCONFIG_XUNIQUE=OFF
cmake --build build
./build/src/qpwgraph
```

Each playback stream has a destination selector, peak meter, volume and mute.
Outputs control the actual system sinks, including virtual devices. The scale
shows volume in percent. Moving a stream replaces its current destination.
Native PipeWire routing, capture and MIDI remain in PipeWire Graph. Use
Ctrl+Shift+M to return to the mixer. Settings use a separate qpwgraph-wave name.

This version does not create virtual buses or independent stream and monitor
sends. The build retains upstream install paths. Run from the build directory
to keep the system qpwgraph installation intact.
