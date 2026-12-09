# Development

Read [STATUS](STATUS.md), the affected contract and tests before editing.
[EDITOR_QUICKSTART](EDITOR_QUICKSTART.md) owns editor launch;
[VALIDATION](VALIDATION.md) owns executable gates. Use isolated build directories
and never rebuild assets used by an existing editor session.

## Build profiles

`cmake/Profiles.cmake` supplies shared defaults to CMake and `tools/validate.py`.
CMake 3.31.6 is the minimum for both native and inspection builds. This baseline
uses modern CMake policies while remaining available on the current Ubuntu 24.04
CI image; newer CMake releases are supported. Profiles require fresh caches.
Explicit `-D` overrides win, but disabling a prerequisite causes an error.
Configure/build is offline.

| Profile | Responsibility |
| --- | --- |
| `core` | Dependency-free C17 storage/parser/authored library |
| `editing` | Core plus Unicode-aware private source/visual planning |
| `native` | Debug generic native stack, editing, display, Liang and tests |
| `release` | Native Release stack, tests, benchmarks, parser dump and Unicode probe |
| `editor` | Native stack plus pinned LuaJIT/HarfBuzz, editor worker and `litryn compile`; `LITRYN_LUA_PROVIDER=lua51` selects portable PUC Lua, including Wasm |
| `sanitizer` | Native stack with Clang ASan/UBSan |
| `*-library` | Narrow callable layout/provider archives listed in Profiles.cmake |

`LITRYN_BUILD_EDITOR` builds the private live/application session services and
editor host; it requires `LITRYN_BUILD_PARAGRAPH_OPTIMIZER=ON` (configure refuses
otherwise) because paragraph-wide optimization is the only line breaking. `LITRYN_BUILD_NATIVE_PUBLICATION` builds the native publication stack behind `litryn compile`.

Root CMake composes options/warnings, providers, engine targets, host tools,
EditorHost, TextDisplay, native hosts, tests and benchmarks. Upstream settings stay
isolated. `Warnings.cmake` applies strict C17 warnings and warnings-as-errors to
project targets; there are no source-local Clang demotions. Upstream libraries do
not inherit project warning flags. Sanitizer instrumentation and link requirements
remain explicit, including propagation from static archives to consumers.

The native gate covers GCC Debug/Release and Clang Release. Compiler versions in
validation records are tested witnesses, not minimum supported versions; C17
support remains required. Older Clang and AppleClang need their own execution
before claiming qualification. `tools/test_validation.py` checks real core,
Release and sanitizer compile commands for strict flags, upstream isolation and
sanitizer propagation. A newly observed diagnostic requires an exact reproducer
and source review, not restoration of a blanket compatibility switch.

## Module map

| Owner | Responsibility and owning contract |
| --- | --- |
| `src/source*`, lexer, parser, syntax | Exact byte authority, lossless recovery, incremental evidence; [SOURCE](SOURCE.md), [FRONTEND](FRONTEND.md) |
| `src/authored*` | Typed authored storage, lowering and source-safe planning; [AUTHORED_SEMANTICS](AUTHORED_SEMANTICS.md), [EDITING_CONTRACT](EDITING_CONTRACT.md) |
| `src/command*`, `lua*`, `content*`, `document*` | Explicit evaluation, registration, generated Content, realization; [COMMANDS](COMMANDS.md), [LUA_RUNTIME](LUA_RUNTIME.md) |
| typography, typesetting, line/paragraph modules | Native quantities, shaping, selection/reconstruction and bounded layout; [TYPESETTING](TYPESETTING.md), [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) |
| page/display/inspection/native-edit modules | Page coordinates, paint and publication-bound native queries; [NATIVE_INSPECTION](NATIVE_INSPECTION.md) |
| `cli/editor_session.*`, `live_session.*` | One journal, staging/commit cleanup, replay, plan stores and derived-state ownership; [EDITOR_APP](EDITOR_APP.md) |
| `cli/native_presentation.*`, `native_publication.*`, `native_scene.*`, `evaluated_html.*` | Native capture, bounded whole-publication production, combined queries/paint and publication serialization |
| `cli/editor_worker.c`, `editor_response.c` | Process framing and response encoding; `protocol/editor_app.json` owns named fields |
| `cli/publication_compile.*` | The one complete-publication route: graph, flow sizing, resolution, production, preflight and proof; optional caller plan stores; called by the session and the command |
| `cli/main.c`, `compile_command.c` | The `litryn` executable. `litryn compile` is the standalone publisher, with no session, journal, lease or browser; a core build keeps `--version` and refuses compile |
| `cli/inspection_wasm.c` | Complete native inspection reader; no source mutation |
| `apps/editor/host`, `tools/editor.mjs` | Native command transport, artifact serving, writer lease |

Public headers are under `include/litryn`; other headers are private even when
functions are link-visible. Core needs no optional runtime or shaper. Native input
geometry must come from native owners, not browser approximation.

## Browser owners

`app.ts` composes existing controllers through `editor_ports.ts`.

| Controller | Owned transition |
| --- | --- |
| `transport.ts` | Request/replay and connection outcomes |
| `session.ts`, `source_queue.ts`, `session_phase.ts` | Current document, mutation queue and source barriers |
| `source_editor.ts` | CodeMirror projection, selection and source composition |
| `publication_controller.ts`, `publication.ts`, `render_schedule.ts` | Preparation, identity checks, adoption, cancellation and explicit layout scheduling |
| `visual_input.ts`, `visual_continuation.ts` | Current native input authority and bounded accepted continuations |
| `local_recovery.ts`, `recovery_store.ts` | Opt-in acknowledged-byte checkpoints, atomic storage ownership and explicit untrusted Restore |
| `heading_source.ts` | Bounded source changes for native headings; the native journal remains authoritative |
| `file_operations.ts` | Open/New, explicit trust, export snapshots and completed-save acknowledgement |
| `ui.ts`, `actions.ts` | Controls and feedback; query status cannot erase action refusals |

An edit captures its intention, passes the owning barrier, receives a single native
command identity, commits source atomically, updates the source projection, then
adopts a current publication. Rendering failure is independent of source commitment.
No controller may resurrect stale paint as interaction authority.

## Extending the system

Choose a current consumer before adding syntax or services. Parsing a future form
is not a product feature. Keep generic command registration distinct from native
built-ins. Add a positive witness through the actual consumer and explicit invalid
input/refusal tests. New user-facing behavior needs an editor route, a bundled
example and a short manual walkthrough.

Use the smallest owning validation label while editing; run the applicable final
matrix once the implementation stabilizes. Keep full/reference algorithms independent
from optimized paths. Remove an obsolete consumer through implementation, interfaces,
build options, fixtures and documentation; Git history is the archive.
