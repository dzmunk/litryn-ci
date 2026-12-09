# Validation

Use a new build directory for configuration changes. Never replace assets used by
a running editor. Run the smallest owning gate during editing; full acceptance is
required after the final production change. An empty selected suite is an error.
Record first failures separately from retries; a local pass is not a hosted pass.

## Check prerequisites without building

```sh
python3 -B tools/validate.py prerequisites core
python3 -B tools/validate.py prerequisites native --lane clang-release
python3 -B tools/validate.py prerequisites editor-app --suite unit --json
python3 -B tools/validate.py prerequisites editor-app --suite full
python3 -B tools/validate.py prerequisites inspection-wasm
python3 -B tools/validate.py prerequisites wasm
python3 -B tools/validate.py prerequisites harfbuzz --provider system
```

Without `--json` the same result is rendered as text. Exit **0** means selected
metadata prerequisites were found; **1** means at least one is missing, mismatched
or unverified; **2** means an invalid selection/option combination. This is not a
compile, linkage, conformance, test or browser-launch pass. The compiler version
probe does not establish C17 support. Acceptance-record versions are witnesses,
not new minimums: CMake requirements come from the selected CMake files, exact
HarfBuzz from Providers.cmake, and package versions/Node engines from the lockfile
and installed npm metadata. Unknown metadata fails closed.

`core` selects the direct core build (`--compiler` or CC, default gcc), without
C++, providers, Node or browsers. `native` uses the existing full GCC/Clang matrix
or one `--lane`. `editor-app` uses the driver's GCC/vendored-provider chain and
existing suite/browser choices: default smoke/both, unit needs no browsers,
full requires both. Inspection and portable `wasm` inspect the configured SDK;
portable Wasm additionally needs CTest. `harfbuzz` describes the native profile
with its adapter: default vendored, or explicit exact system-provider discovery.
The existing focused `validate.py harfbuzz` command itself remains vendored-only;
the system build is selected explicitly with `-DLITRYN_HARFBUZZ_PROVIDER=system`.
`--provider` is not an editor-app override. Unix Makefiles and Ninja are recognized;
other generators/compiler wrappers are reported unverified, not guessed.

The report only reads bounded metadata and runs bounded version/in-memory probes
(argument arrays, five-second/8-KiB limits). It does not execute npm, SDK setup,
CMake configure/build, CTest, browser sessions or test suites. Use `python3 -B` as
shown to prevent Python's own startup caches, including a caller-configured
PYTHONPYCACHEPREFIX; the driver also disables bytecode writes for its imports.
Installed tools on PATH are trusted to honor their metadata flags. SDK configuration
is parsed as data, never executed; nonliteral configurations remain unverified.
No build, asset, evidence or temporary directory is created. `--build-root` is
ignored; `--evidence-dir` is rejected before Evidence construction. Redirect stdout
to a caller-chosen external file if a record is wanted. Existing assets are neither
required nor certified: matching worker/reader/app checks still run during packaging.
Missing locked packages report `npm --prefix apps/editor ci --ignore-scripts` as
an explicit operator action; the reporter never executes it.

Firefox selection checks its executable, Xwayland, a Wayland socket and GI/IBus
metadata plus X11/XTEST libraries without opening a display or connecting to IBus.
Because the existing ordinary driver also requires a live IBus session for info/focus,
that connection is explicitly **unverified** (exit 1), even when metadata is present.
The actual ordinary browser gate establishes readiness; do not interpret this as
permission to change the desktop engine. IME, real Save As and browser UI zoom
remain UNRUN; Actions availability is not inferred offline.

## Commands

Run from the repository root:

```sh
python3 tools/validate.py modules
python3 tools/validate.py --jobs 4 parser       # or authored, editor, integration
python3 tools/validate.py --jobs 4 --build-root build-review native
python3 tools/validate.py --jobs 4 --build-root build-review libraries
python3 tools/validate.py --jobs 4 --build-root build-review luajit-native
python3 tools/validate.py --jobs 4 --build-root build-review sanitizer
python3 tools/check_docs.py
python3 tools/test_validation.py
```

`native` runs GCC Debug/Release and Clang Release with all selected CTests and
standalone public headers. `native --lane gcc-debug` (or `gcc-release`,
`clang-release`) runs the identical single lane. `libraries` verifies supported
C-only profiles with C++ and optional discovery unavailable. `luajit-native`
checks pinned runtime behavior under GCC/Clang. `sanitizer` uses Clang ASan/UBSan
and leak checking. Caller allocator sweeps remain necessary alongside sanitizers.
Its CTest `litryn.image_fuzz` (label `fuzz`) mutates every image reader's fixtures with
edits that keep each format's framing (PNG CRCs made again, JPEG segment lengths and PDF offsets
kept), each mutant an exact heap copy read under a 64 MiB allocation cap, the readers checked
against each other; `LITRYN_FUZZ_ROUNDS=N` runs N times the fixed-seed rounds for a longer soak.

`cmake/Profiles.cmake` is the shared option source. Explicitly disabled dependencies
and invalid combinations must still fail. The `editor` profile enables pinned
LuaJIT/HarfBuzz, bounded PNG decoding and the current native hosts; run its entire CTest inventory for
changes affecting optional native layout or host services:

```sh
cmake -S . -B build-review/editor -DLITRYN_PROFILE=editor
cmake --build build-review/editor -j4
ctest --test-dir build-review/editor -j4 --output-on-failure --no-tests=error
```

## Application and Wasm

Install locked packages once and put the pinned Emscripten toolchain on PATH.
The current toolchain witnesses use Node 24.18.0 and Emscripten 6.0.9. Native
configure/build never downloads dependencies. See [EDITOR_QUICKSTART](EDITOR_QUICKSTART.md).

```sh
npm --prefix apps/editor ci --ignore-scripts
python3 tools/validate.py --jobs 4 --build-root build-app-review editor-app --suite unit
python3 tools/validate.py --jobs 4 --build-root build-app-review editor-app --suite smoke --browser both
python3 tools/validate.py --jobs 4 --build-root build-app-review editor-app --suite full
```

The driver builds matching native worker, inspection reader and app assets. Unit
acceptance includes TypeScript, formatting, protocol constants, independent wire
fixtures, settings, transport/replay, source queue, publication and sections tests.
Unit also drives the real worker through every flow publication shape, growth,
flow edits, independent flows and Undo (`editor_flow_host`). Smoke adds the source/history and
canvas authoring browser journeys. Full ordinary acceptance runs Chrome and
Firefox through publishing, workspace, file/trust/recovery, settings, formatting,
current caret, stale-reader and hyphenation journeys. These must not
be replaced by native-only tests. `tests/editor_acceptance.mjs` runs every
step of the selected suite even after one fails, then lists each failing step
and exits nonzero, so one stale assertion does not hide later failures.

Chrome uses the existing headless driver. Ordinary Firefox uses nested Xwayland
and requires a graphical session, Xwayland, Python GI and XTEST support. These
ordinary routes do not change desktop keyboard/IBus state. Desktop IME is separate,
default-off, and requires fresh explicit operator consent. Do not set
`LITRYN_ALLOW_DESKTOP_IME` automatically. OS Save As and browser UI zoom require
manual platform evidence; unavailable lanes remain blocked or unrun.

The portable C suite uses the root project and the existing `native` profile under
Emscripten (currently Debug), independently of the inspection reader or editor:

```sh
python3 -B tools/validate.py --jobs 2 --build-root /absolute/new/wasm-review \
  --evidence-dir /absolute/new/wasm-evidence wasm
```

The SDK must already be installed and configured on PATH; the driver installs and
downloads nothing. `prerequisites wasm` is reused before configuration. A previous
`BUILD_ROOT/wasm/CMakeCache.txt` is refused to avoid cached profile overrides.
The gate performs `emcmake cmake -S . -B BUILD_ROOT/wasm -DLITRYN_PROFILE=native`,
builds all configured targets, and runs the entire nonempty CTest inventory with
`--output-on-failure --no-tests=error --verbose`. Build type, features, warnings,
resource settings and native-only exclusions come from existing CMake contracts.
The bidi/linebreak conformance executables are built but their four conformance/
negative-control CTests remain native-only under the existing registrations;
this gate does not claim they execute in Wasm.

Before execution the gate verifies CMake's Emscripten/cross-compilation metadata,
the configured Node emulator, every selected test command, and compiled Wasm
module headers. Disabled tests, native substitutes, missing artifacts and failures
refuse acceptance. `wasm-toolchain.json`, `wasm-inventory.json` and
`wasm-test-artifacts.json` retain the actual runtime/version, complete test commands
and artifact hashes; evidence also retains command output and cache options.
CTest's verbose log records runtime commands and outcomes, not just discovery.
The SDK's internal Node (24.19.0 with the current pin) is distinct from application
Node 24.18.0; the runtime is taken from CMake, not inferred from PATH.

The `portable-wasm` CI job uses the same command on standard `ubuntu-26.04`, whose
[official image inventory](https://github.com/actions/runner-images/blob/main/images/ubuntu/Ubuntu2604-Readme.md)
lists Python, CMake, Git and build tools. Explicit bootstrap installs Emscripten
6.0.9 from emsdk commit `33aee63cfc6362558d3adcc68a333035e75a391f`, with no editor
npm setup or display/input session. Always-uploaded artifacts include setup logs,
validation evidence, CMake/toolchain metadata and raw CTest results even on failure.
Hosted execution remains unverified; local results are not hosted passes.

Build `wasm/inspection` separately and pass its directory as
`-DLITRYN_INSPECTION_ASSETS=...` to the editor build to enable native/Wasm inspection
parity witnesses.

### Browser-owned engine

```sh
python3 tools/validate.py --jobs 4 --build-root /absolute/new/browser-review \
  --evidence-dir /absolute/new/browser-evidence editor-browser --browser both
```

This builds matching inspection, PUC Lua 5.1.5 editor Wasm and app assets. The
configured CTest suite must execute actual Wasm modules in the configured Node
runtime; missing, disabled or native substitute tests fail. Process-only protocol
witnesses remain native. TypeScript, formatting, generated protocol, independent
wire and browser-free owner tests run before the real Chrome/Firefox journey.
`tests/editor_local_browser.mjs` checks native-pane and source input, one journal,
formatting, the absence of an Optimize control, exact lost-response replay, Open/trust, document
settings, exact download/reopen, generated Content, dialect refusal and repair.
Chrome additionally blocks network during input/history. Both browsers use the
existing drivers; Firefox requires the same isolated session described below.
`tests/editor_authoring_browser.mjs <worker> <browser> <native|wasm>` drives the
ordinary Live journey through visible tools only (New, draw, type, style, page,
thread, image crop/fit, reorder, Undo/Redo, Source view, project Save/Open, trust,
preflight, PDF) with an exact source check per step; the browser-owned route adds
recovery Restore. Full app acceptance runs it on the native route and this gate on
the browser-owned route. `LITRYN_AUTHORING_SCREENSHOTS`/`LITRYN_AUTHORING_VIEWPORT`
capture its states. `tests/editor_workspace_browser.mjs` checks the canvas budget
(at least 760×640 at 1280×800), no document-level horizontal scrolling at 1440,
1280, 900 and 640 (200%-zoom-equivalent) widths, named controls, visible keyboard
focus across menus/tools/Pages/inspector and, in Chrome, reduced motion. Tests
reach moved controls through real menu and disclosure clicks.
This complements, not replaces, full native-host application acceptance.

For native provider parity configure the editor with `-DLITRYN_LUA_PROVIDER=lua51`
and run its nonempty CTest suite, including existing allocator-failure tests.
Sanitize that profile as well as the default LuaJIT profile. The shared evaluator
suite specifies admitted/refused spellings independently; the opaque frontend
scanner still covers malformed and extended bytes without executing them.

The browser-owned gate also builds a separate native SDK oracle and runs
`tests/publishing_sdk_browser.mjs` in both browsers. This exercises the independent
client, exact resolved-project canonical facts across native LuaJIT and browser PUC,
explicit trust, draft refusal, real source/frame changes and shared Undo. Its native
worker/assets are isolated under the selected build root.

### Isolated full-browser CI session

The `editor-full` job uses the standard x86-64 `ubuntu-26.04` VM on the existing
workflow events. The [runner inventory](https://github.com/actions/runner-images/blob/main/images/ubuntu/Ubuntu2604-Readme.md)
supplies Chrome/Firefox and native tools. Explicit bootstrap installs Weston,
Xwayland, D-Bus, GNOME Keyring, IBus/GI and XTEST libraries, runs locked `npm ci --ignore-scripts`,
and installs Emscripten 6.0.9 from emsdk commit
`33aee63cfc6362558d3adcc68a333035e75a391f`. Application Node remains 24.18.0;
the SDK retains its separately pinned internal Node. Package and browser versions
are logged because the hosted image receives updates.

After that explicit bootstrap, the same local entry point is:

```sh
python3 tools/editor_ci_session.py --jobs 2 --output /absolute/new/editor-full-run
```

The wrapper installs nothing. It requires a new output directory, checks build
prerequisites with `prerequisites editor-app --suite unit`, then checks the actual
private session separately. The metadata-only full preflight still leaves live
IBus unverified; its failure is not ignored or reclassified. Ubuntu 24.04's stock
Xwayland lacks the existing driver's `-glamor` option; the wrapper rejects that
incompatibility before starting services.

Child environments exclude inherited display, bus, input and test overrides.
Temporary home/config/runtime directories, explicit private D-Bus/IBus sockets,
and an encrypted, unlocked private login keyring avoid desktop prompts. Its random
password travels only through a pipe and is discarded with the private home. The
[Weston headless backend with Pixman](https://wayland.pages.freedesktop.org/weston/toc/running-weston.html)
isolates the display. Only its newly owned IBus daemon receives an initial US engine.
Firefox remains a real window on the existing driver's nested Xwayland with real
focus/input; neither headless Firefox nor desktop-IME test modes are enabled.
Startup is bounded; failure/signals clean up only owned process groups and session
directories. No acceptance retry is automatic.

When using a disposable Podman container, enable its installed
[`--init` reaper](https://docs.podman.io/en/latest/markdown/podman-run.1.html#init)
and verify orphan cleanup before acceptance. The private-session wrapper does not
replace container PID 1: an idle `sleep` there can accumulate exited descendants.
Keep resource/security limits unchanged and retain PID-limit and zombie observations.

The wrapper invokes `validate.py --jobs 2 --build-root OUTPUT/build --evidence-dir
OUTPUT/evidence editor-app --suite full --browser both` (jobs follows the supplied
option). The existing runner owns all test selection. Output retains setup/service
logs, first failure, source/tool identities, raw validation evidence, matching app
and worker manifests when built, and hashes. CI uploads these even on failure;
build outputs stay local. Wiring is not a hosted pass: hosted execution remains
unverified.

## Documentation-only CI scheduling

Every existing workflow event still creates an explicit result; there are no
workflow-level path filters. `ci-selection` runs offline link/anchor checks,
diff-whitespace checks and `tools/test_ci_selection.py` for both modes. These
checks need only Python, Git and the shell: no CMake, npm/SDK or browser setup.

The documentation allowlist is exactly `README.md`, `AGENTS.md`, and paths matching
`docs/[A-Za-z0-9][A-Za-z0-9_-]*.md` (the dot is literal, no subdirectories).
Only regular, non-executable Git mode `100644` additions/modifications/deletions
qualify. These are prose inputs to `check_docs.py`, not build/packaging inputs.
Every other path, a mixed change, mode/type change, symlink or submodule selects
**full** validation. Dependency licenses, fixtures, examples, tools, configuration,
workflow and selector changes are deliberately outside the allowlist.

Checkout retains the normal PR merge result. Classification fetches full history
and checks checkout/event identities. Existing branch pushes compare `before` to
`after`, requiring non-forced ancestry. PRs compare the unique merge base to the
complete head, the base to the tested merge, and the head to that merge. The last
comparison conservatively includes code inherited from a newer base. Expected
merge parents must match the event. Renames are delete/add pairs; both paths count.
Git records are NUL-delimited, and filenames are JSON-escaped data, never shell code.

Missing/zero/invalid objects, shallow or divergent history, new/forced/deleted
branches, inconsistent events, dirty checkout, unknown events and empty changes
select full with a reason. Analysis limits are 8 MiB per raw diff and 20,000 parsed
change records across comparisons; exceeding either selects full and retains the
raw record, without treating a partial list as documentation-only. Manual
`workflow_dispatch` always selects full. When history is unavailable, whitespace
checking covers the available commit and the record preserves that qualification.

Only a successful `ci-selection` job with the exact `docs-only` output skips
expensive jobs. Full mode retains every existing job, command, compiler lane,
selection and failure upload; a failed classifier/lightweight check also schedules
full validation and prevents final success. The unchanged `validation-tools`
suite runs in full mode; it is not the lightweight selector suite.

`ci-result` runs with `always()` and explicitly depends on selection plus all
existing jobs. It checks outcomes against current workflow membership: selection/
documentation must succeed; full mode requires every gate (including the native
matrix) to succeed. Missing, failed, cancelled or unexpected skips fail. Docs-only
requires intentional skipped gates and reports full validation **NOT RUN**.
No repository required-check settings are changed by this implementation.

The `ci-selection-ATTEMPT` artifact retains selection JSON (event/compared/tested
SHAs, paths, modes and fallback reason), raw diffs and first-failure logs.
`ci-result-ATTEMPT` retains actual job outcomes and the decision. Provider artifacts
exist only when their jobs run. These are implemented contracts; hosted scheduling,
uploads and time savings require actual hosted evidence. See GitHub's
[job dependency semantics](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#jobsjob_idneeds)
and [PR merge checkout contract](https://docs.github.com/en/actions/reference/workflows-and-actions/events-that-trigger-workflows#pull_request).

Local owning check: `python3 -B tools/test_ci_selection.py`. The workflow-facing
`tools/ci_selection.py select/docs/result` commands consume event/needs JSON via
the workflow environment and use new caller-selected external output paths.

## Provider CI evidence

The existing `hyphenation-liang`, `harfbuzz-vendored` and `luajit` jobs keep their
`ubuntu-latest` runners, command order, compiler lanes and pinned providers.
Each uses `ROOT=$RUNNER_TEMP/litryn-JOB`, with these existing driver commands:

| Job | Commands, in order | Evidence subdirectories | Artifact name |
| --- | --- | --- | --- |
| `hyphenation-liang` | `--jobs 2 hyphenation_liang`, then `--jobs 2 paragraph_optimizer_fast` | `evidence/hyphenation_liang`, `evidence/paragraph_optimizer_fast` | `hyphenation-liang-ATTEMPT` |
| `harfbuzz-vendored` | `modules`, then `--jobs 2 harfbuzz` | `evidence/modules`, `evidence/harfbuzz` | `harfbuzz-vendored-ATTEMPT` |
| `luajit` (`isolated-luajit`) | `--jobs 2 luajit-native` (GCC Debug/Release, Clang Release) | `evidence/luajit-native` | `luajit-ATTEMPT` |

Each invocation is `python3 -B tools/validate.py` with the listed options, plus
`--build-root ROOT/build --evidence-dir ROOT/evidence/COMMAND` before the command.
Use fresh external roots locally. Existing Evidence refuses an occupied evidence
directory; no stage replaces another stage's report. Liang still audits/recompiles
its resources and runs its compiler controls; HarfBuzz still checks modules before
the vendored adapter; LuaJIT still runs every existing runtime lane.

`logs/context.log` records source/host identity, and `logs/COMMAND.log` captures
outer output even if the driver fails before creating Evidence. Bash failure
propagation preserves the failing stage; later dependent stages remain unrun.
Always-run uploads retain those logs, all available reports/command logs, CMake
cache/compiler/configure metadata, compile commands, test registrations and CTest
logs. They exclude dependency trees and binaries; an entirely missing artifact
fails upload. `ATTEMPT` is `github.run_attempt`. Hosted uploads remain unverified
until actually executed.

## Production-C acceptance

In addition to owning and full native tests, run:

- Clang ASan/UBSan/leak checks and applicable allocation-failure sweeps. Fixed test timeouts assume
  optimized builds: under Debug and ASan, run the slow tests directly or with a longer limit.
- GCC `-fanalyzer` and LLVM 22 clang-tidy on changed production translation units,
  using the actual compilation database. `tools/run-clang-tidy.sh BUILD TU...`
  verifies the analyzer generation. Project compiler warnings remain errors;
  [DEVELOPMENT](DEVELOPMENT.md) owns the target-local warning policy.
- Root clang-format on changed first-party C/H; standalone public/private headers
  under GCC/Clang when their interfaces change.
- Optional provider/runtime and native/Wasm/browser gates affected by the change.
  Preserve pinned provider conformance data and independent numerical/full oracles.
- `tools/validate.py format` (C, JavaScript/TypeScript and Python formatting; a
  missing formatter is UNRUN, not a pass).
- The compiled mutation controls against a configured GCC Release build with
  exported compile commands, each of which must report its named assertion:
  `python3 -B tests/check_value_recovery.py BUILD`,
  `python3 -B tests/empty_paragraph_controls.py BUILD`,
  `python3 -B tests/neutral_controls.py BUILD NEW_OUTPUT` and, on Linux/glibc,
  `python3 -B tests/format_allocation.py BUILD NEW_OUTPUT`. They link mutated
  copies in a temporary directory and never touch production objects.
- Documentation links, Node/Python syntax, `git diff --check`, module boundaries
  and nonempty test inventories.

For runtime sanitizer builds use `-DLITRYN_PROFILE=editor
-DLITRYN_ENABLE_SANITIZERS=ON -DCMAKE_C_COMPILER=clang`; pinned LuaJIT C is ASan
instrumented while generated assembler is not. The runtime error/retry, unwind
and deliberate sanitizer-detection controls must remain effective. Do not suppress
runtime failures by disabling instrumentation.

## Results and reproducibility

`--evidence-dir NEW_DIRECTORY` optionally records source SHA/dirty state, commands,
versions, counts and outcomes outside product documentation. Preserve actual logs
and identify worker/reader/app manifests. A hash without its artifact is only an
identifier. Do not relabel old binaries with a new SHA or replace first failures
with passing retries. This document defines gates, not a historical pass ledger.

Benchmarks answer current source, parser, authored-reuse, caret-query and layout
questions. Compare identical configurations and distinguish source
acknowledgement, publication adoption and current usable caret. Do not add
native allocation and process-memory scopes together or claim structural cleanup
alone establishes responsiveness.

The editor-app gate also runs `tests/native_proof.py` against its matching native
scene test producer. It independently checks PDF xrefs/stream lengths, native SVG
outline curves, glyph transforms, image clipping/placement, exact decoded samples
and mixed paint order. For optional independent rasterizer qualification:

```sh
python3 -B tests/native_proof.py /absolute/editor-build/litryn_native_paint_tests \
  --output /absolute/new-proof-evidence --render
```

This needs installed Poppler (`pdfinfo`, `pdftoppm`), Python GI/librsvg, Cairo and
Pillow; it installs nothing. It preserves generated proof and raster artifacts in
the new directory. Text/opaque raster screens and native-scale alpha checks are
separate from the recorded, unqualified enlarged-alpha resampling comparison.
