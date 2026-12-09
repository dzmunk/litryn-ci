# WebAssembly

The editor uses `wasm/inspection`: the native geometry and permission reader,
compiled with the pinned Emscripten toolchain. It does not shape text in the browser
or execute Lua. Build and launch through [the editor guide](../docs/EDITOR_GUIDE.md#start-the-editor).

The portable C engine and its tests also compile directly from the root CMake
project with Emscripten. [Validation](../docs/VALIDATION.md) defines that gate.
The former browser-shaped editing demo is not a supported application; use the
native editor and its shared source/history journal.
