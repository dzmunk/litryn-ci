# Retained LuaJIT source

Origin: <https://github.com/LuaJIT/LuaJIT>, maintained v2.1 branch.
Exact commit: `c6ffc141a8762b41703f9287d63d93622a13dd8f`.
Commit timestamp: 2026-09-08T08:43:01Z (1788856981).
Upstream generated identity: **LuaJIT 2.1.1788856981**.
License: [COPYRIGHT](COPYRIGHT), MIT, including the bundled Lua attribution.

This is the complete upstream `git archive` export. `.relver` uses upstream's
export-subst timestamp, so the generated version never comes from Litryn's Git
history or the local build clock. [LITRYN_MANIFEST.json](LITRYN_MANIFEST.json) records
the archive and individual retained-file SHA-256 checksums. `tools/validate.py
modules` checks those bytes. There are no local upstream patches. This file and
the manifest are Litryn metadata. Generated VM code, objects and libraries exist
only in isolated binary directories and are not committed.

[`cmake/LuaJIT.cmake`](../../cmake/LuaJIT.cmake) invokes upstream make/DynASM in a
per-configuration copy; it does not enumerate upstream C files into the core.
Initial supported configuration is native Linux x86-64 GCC/Clang, default GC64,
static linkage, `LUAJIT_DISABLE_FFI`, `LUAJIT_USE_SYSMALLOC`, `LUAJIT_NO_UNWIND`, Lua52 compatibility
OFF, JIT compiled in but disabled through the C API for every request. The custom
allocator requires GC64-compatible addresses. Other targets, cross builds and
multi-configuration directories are explicitly rejected. Upstream supports other
targets, but this adapter has not admitted/tested them. Browser execution is pending.

The audit inspected `src/lj_lex.c`, `lj_load.c`, `lj_state.c`, `lj_api.c`, `lj_def.h`,
`lj_dispatch.c`, `lj_arch.h`, Makefiles and bundled C API/installation/extensions
documentation. It covers boundary ownership, chunk preambles, protected APIs,
allocator/address constraints and the selected capability flags; it is not an
approval or security audit. The snapshot contains no bundled upstream test suite.
Litryn's actual source-backed adapter tests use this library as their compiler
oracle. See [runtime contract](../../docs/SCRIPTING.md#runtime) and
[validation](../../docs/VALIDATION.md#isolated-luajit-witnesses).

Primary upstream references: [status](https://luajit.org/status.html),
[installation](https://luajit.org/install.html),
[extensions](https://luajit.org/extensions.html),
[C API](https://luajit.org/ext_c_api.html),
[exact commit](https://github.com/LuaJIT/LuaJIT/commit/c6ffc141a8762b41703f9287d63d93622a13dd8f).
The [Lua 5.1 C API](https://www.lua.org/manual/5.1/manual.html) is a baseline;
the pinned source and selected flags govern extensions and actual behavior.

The selected NO_UNWIND mode is necessary for this pin's x64 initial-state OOM
path: `lj_err_mem` directly calls `lj_vm_unwind_c`, bypassing external C frame
unwinding. The default VM frame does not save r12/r13; a Clang failure/retry test
observed its caller request register become zero. NO_UNWIND uses upstream's full
callee-save frame layout and internal protected-call unwinding. Both compiler and
sanitizer failure sweeps cover the selected configuration. Foreign exceptions
cannot cross the private C boundary. Upstream's `-fomit-frame-pointer` option is
retained with the chosen optimization level. Sanitizer builds pass
`-fsanitize=address` through upstream `TARGET_CFLAGS`; project code retains
ASan/UBSan. Host generators remain unsanitized and the final project executable
supplies sanitizer linkage. Target C instrumentation does not instrument VM assembly.
The compiler's normal no-return handling covers `lj_err_throw`'s two unwind entries
and `lj_err_mem`'s direct initialization-OOM entry before either restores the stack.
No custom shadow writes, callback annotations or upstream source changes are used.

Upstream make does not track command-line flag changes. The CMake configuration
stamp includes compiler identity/version, build configuration, profile flags and
target sanitizer flags; changing it recopies, cleans and rebuilds the archive.
Sanitizer-OFF archives have no sanitizer runtime dependency. The pinned-runtime
boundary regression and diagnostic children are described in
[validation](../../docs/VALIDATION.md#runtime-sanitizer-closeout).
