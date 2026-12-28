# Compile-only SDL/AL stubs

These headers exist ONLY for `-fsyntax-only` static checks of
`android/platform/mkxp_engine_entry.cpp` and for the host-side
`mkxp_pause_state_test`, which links `src/eventthread.cpp` against
`android/tests/host_sdl_stub.cpp` (pthread-backed SDL/AL subset).
They are not product headers, are never used in the Android build, and the
host stub implementation is never linked into the engine. The real build uses
the vendored SDL2/OpenAL headers from the M0 cross build.
