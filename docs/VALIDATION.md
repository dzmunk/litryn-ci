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
The focused `validate.py harfbuzz` command itself is vendored-only;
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
python3 tools/validate.py --jobs 4 --build-root build-review dead
python3 tools/validate.py --jobs 4 parser       # or authored, editor, integration
python3 tools/validate.py --jobs 4 --build-root build-review native
python3 tools/validate.py --jobs 4 --build-root build-review libraries
python3 tools/validate.py --jobs 4 --build-root build-review luajit-native
python3 tools/validate.py --jobs 4 --build-root build-review sanitizer
python3 tools/check_docs.py
python3 tools/test_validation.py
```

`modules` checks include dependencies and module boundaries, the editor's architecture rules,
and the current state (`current-state` runs that part alone): comments, test names and contracts
cite current contracts by section, never a retired iteration document, a ROADMAP item number, a
task or slice id, or a gate name. Git history keeps those. STATUS alone may mark a capability
line with its gate marker until a gate passes it ([STATUS](STATUS.md#reading-this-file)).

`modules` also finds code nothing uses (`tools/dead_code.py`): editor sources nothing imports,
exports no other module, test or tool imports (an export its own file alone uses loses `export`),
classes the editor's stylesheets define that no source, page or test names, and response fields,
operations, records and limits of `protocol/editor_app.json` that no reader names (a field may be
read by name, in a slice or numbered run, or from a list of names at a base plus an index).
`dead` adds the C part: it builds a GCC tree with tests, benchmarks, the dump tools and the
Unicode probe and reads every object file with `nm`. A link-visible function or object of `src`,
`cli` or `benchmarks` that only its own file or only tests reference fails (make it `static`, or
remove it); what `include/litryn` declares is the public ABI and may go unreferenced, and a name a
source this tree does not compile writes (another profile's, a Wasm host's) counts as a use. A
function its own file also calls is production code its tests call directly. One only tests call
stays only when the comment before its private declaration opens with `Oracle:` (a reference or
full-recomputation check the tests compare production with) or `Test hook:` (a probe or fault
injection a required test needs, which no test-side code can reach).
Findings are compared with `tools/dead_code_baseline.txt`, which may only shrink: a new finding
fails, and so does a recorded one that is gone.

`native` runs GCC Debug/Release and Clang Release with all selected CTests and
standalone public headers. `native --lane gcc-debug` (or `gcc-release`,
`clang-release`) runs the identical single lane. `libraries` verifies supported
C-only profiles with C++ and optional discovery unavailable. `luajit-native`
checks pinned runtime behavior under GCC/Clang. `sanitizer` uses Clang ASan/UBSan
and leak checking. Caller allocator sweeps remain necessary alongside sanitizers.
The `sanitizer` profile builds the pinned PNG provider instrumented too, and the lane refuses an
inventory without `litryn.image_fuzz` and `litryn.raster_png`.
The CTest `litryn.image_fuzz` (label `fuzz`) mutates every image reader's fixtures with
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
configure/build never downloads dependencies. The editor's own build is
[Native editor](#native-editor).

```sh
npm --prefix apps/editor ci --ignore-scripts
python3 tools/validate.py --jobs 4 --build-root build-app-review editor-app --suite unit
python3 tools/validate.py --jobs 4 --build-root build-app-review editor-app --suite smoke --browser both
python3 tools/validate.py --jobs 4 --build-root build-app-review editor-app --suite full
```

The driver builds matching native worker, inspection reader and app assets. Unit
acceptance includes TypeScript, formatting, protocol constants, the catalogue, independent wire
fixtures, settings, transport/replay, source queue, publication and sections tests.
Unit also drives the real worker through every flow publication shape, growth,
flow edits, independent flows and Undo (`editor_flow_host`). Smoke adds the [journey
list](#journey-list)'s smoke lane (source/history, canvas authoring, pages, vocabulary). Full adds
its acceptance lane on the native route, in the browsers the list gives each: publishing,
workspace, file/trust/recovery, settings, formatting, caret, stale-reader, hyphenation, typography,
page-layout, image, note, table, maths, script and input journeys, and the host tests run against
the built app. These must not be replaced by native-only tests. `tests/editor_acceptance.mjs` runs every
step of the selected suite even after one fails, then lists each failing step
and exits nonzero, so one stale assertion does not hide later failures.

Both drivers record every error a page reports in one form, Firefox's WebDriver BiDi
`log.entryAdded` entry at level `error`: `console.error`, a failed `console.assert`, an uncaught
exception or rejection, from the page, its frames (out-of-process ones included) and their
dedicated workers. Firefox records them through its one log subscription; the Chrome driver
converts its DevTools console, exception and browser log events (`chromeLogEntry` in
`tests/editor_browser_diagnostics.mjs`) and also records the errors Chrome's own log adds, such as
a failed load. A journey requires that list to be empty at its end. It may remove only an error
it provokes on purpose, by its exact text, with the reason beside the filter; it never lengthens
a wait or retries an action to get past one. `tests/editor_console_browser.mjs` is the negative
control: deliberate errors from each of those sources reach the list in both browsers, warnings
and ordinary messages do not, and the journey rule fails on them.

Chrome uses the existing headless driver. Ordinary Firefox uses nested Xwayland
and requires a graphical session, Xwayland, Python GI and XTEST support. These
ordinary routes do not change desktop keyboard/IBus state. Desktop IME is separate,
default-off, and requires fresh explicit operator consent. Do not set
`LITRYN_ALLOW_DESKTOP_IME` automatically. OS Save As and browser UI zoom require
manual platform evidence; unavailable lanes remain blocked or unrun.

The portable C suite uses the root project and the existing `native` profile under
Emscripten (Debug), independently of the inspection reader or editor:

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

### Journey list

`tests/journeys.json` is the one list of the browser journeys and of the host tests run against the
built editor. Every lane takes its runs and each run's arguments from it, through
`tests/journeys.mjs`, and so do the scripts that shard journeys across machines. An entry names
`tests/<name>.mjs` and gives its lane, its browsers (both, unless a reason restricts them to one;
none for a host test, which runs once), its routes (`native` unless listed), its arguments and its
typical seconds per run on the second machine.

| Lane | Run by |
| --- | --- |
| `smoke` | `editor-app --suite smoke` and `--suite full` |
| `acceptance` | `editor-app --suite full`, native route |
| `browser-engine` | `editor-browser`: every journey's browser-owned (`wasm`) route, and the journeys that need the browser app (capacity on both routes, language packs, catalogue and fallback faces, word lists, release pruning, the SDK hosts) |
| `measurement` | its measuring script, named in the entry's reason (`editor_responsiveness_browser` is `remote-ab.sh`'s and [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md)'s runner) |
| `manual` | an operator, for the reason the entry gives (desktop IME, interface screenshots) |

```sh
node tests/journeys.mjs runs --lane acceptance --browser firefox   # NAME BROWSER ROUTE LANE SECONDS
LITRYN_EDITOR_ASSETS=... node tests/journeys.mjs argv editor_editorial_browser firefox native --worker W
```

`modules` runs `node tests/journeys.mjs check`: it fails when an entry is malformed or when a
`tests/*_browser.mjs` or `tests/*_journey.mjs` that no test imports as a module is not listed.
Full acceptance prints each measurement and manual journey as UNRUN with its reason.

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
`tests/browser_engine_examples.mjs <native worker> <litryn_editor_worker.mjs>` opens every
bundled example with trust in the native worker and in the Wasm module (instantiated as the
browser's engine worker does, its maths face, catalogue faces and each hyphenation pack given on
first use) and
requires byte-identical proof PDFs, or the same problems where pages wait.
`tests/editor_language_packs_browser.mjs <worker> <browser> wasm` checks that the browser app
fetches a language's hyphenation pack only when text first needs it, warns 4042 without a reload
while a pack is unreachable, hyphenates once back online, and marks and keeps packs offline.
`tests/editor_font_catalogue_browser.mjs <worker> <browser> wasm` checks that the browser app
fetches a catalogue family's faces only when a document first names it, that Edit Style's font
lists offer the catalogue's families, and that a family that cannot be fetched leaves its text a
missing font without a reload until it is fetched back online.
`tests/editor_multilingual_browser.mjs <worker> <browser> wasm` checks that the browser app
fetches the release fallback families a document's text needs and no other, that Dependencies
lists each with the characters it sets, that Edit Style's Font family writes a list, and that Han
text whose language names no region is warned of (4067).
`tests/editor_thai_browser.mjs <worker> <browser> wasm` checks that the browser app fetches each
script's word list (Thai, Lao, Khmer, Burmese) only when its text is first composed, that a list
it cannot fetch leaves its script's text breaking only at spaces with one warning (4066) without a
reload, and that the warning goes once the list is fetched back online.
`tests/editor_release_gone_browser.mjs <worker> <browser> wasm` checks that a page of one release,
after the next is deployed and the host has pruned the first's packs, sets the language it then
asks for unhyphenated (4042), shows the one Save and Reload message (4068) without reloading, and
keeps the source.
`tests/editor_local_browser.mjs` checks native-pane and source input, one journal,
formatting, exact lost-response replay, Open/trust, document
settings, exact download/reopen, generated Content, dialect refusal and repair, and the maths
face fetched when a document first holds maths.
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

## Editor development builds

### Native editor

Before bootstrap/build, inspect all selected prerequisites without creating outputs:

```sh
python3 -B tools/validate.py prerequisites editor-app --suite unit
# Include both ordinary browser lanes (no browser or IBus connection is started):
python3 -B tools/validate.py prerequisites editor-app --suite full --json
```

Exit 1 lists missing, mismatched or unverified requirements; exit 2 rejects invalid
options. Missing packages/SDK PATH entries are setup work, not missing build
artifacts. Firefox's live IBus connection is deliberately unverified by this
read-only check. See [above](#check-prerequisites-without-building) for selection, metadata and
no-write boundaries. This does not replace acceptance.

Build in a fresh directory with CMake 3.31.6 or newer, GCC/C++, Node/npm and the
pinned Emscripten toolchain on PATH. Install the locked frontend dependencies
explicitly; native configure/build never downloads dependencies. These commands
leave existing editor sessions and build assets alone:

```sh
npm --prefix apps/editor ci --ignore-scripts
emcmake cmake -S wasm/inspection -B build-editor-local/inspection -DCMAKE_BUILD_TYPE=Release
cmake --build build-editor-local/inspection -j4
cmake -S . -B build-editor-local/native -DLITRYN_PROFILE=editor \
  -DCMAKE_C_COMPILER=gcc -DLITRYN_INSPECTION_ASSETS="$PWD/build-editor-local/inspection"
cmake --build build-editor-local/native -j4 --target litryn_editor_worker litryn
node apps/editor/build.mjs build-editor-local/app \
  build-editor-local/native/litryn_editor_worker build-editor-local/inspection
```

Build native/inspection assets before bundling the app; its manifest binds those exact files.
After rebuilding native code, rebuild app assets. For nondefault build paths use
`node apps/editor/build.mjs APP_OUT WORKER INSPECTION_DIR`. Launch the matching build as
[EDITOR_GUIDE](EDITOR_GUIDE.md#start-the-editor) shows. Startup prints the native binary and
inspection hashes, linked build profile/compiler/provider selections, and Node packaging/runtime
versions. A worker without its `.build.json` sidecar reports its native configuration as unknown;
a sidecar for a different binary is rejected during packaging. The shell's About dialog identifies
its exact asset-build commit, dirty state and native worker hash. The
[responsiveness recipe and baseline](EDITOR_PERFORMANCE.md) compare local native and
browser-owned editing with separate acknowledgement, adoption and caret endpoints.

### Standalone compile

Each `\use` resolves inside the input's directory, or `--library-root DIR`, one path component
at a time, refusing `..` and every symbolic link. A `.litryn-project` INPUT carries its own
closure and needs no `--font-dir`. See [libraries](LANGUAGE.md#project-local-libraries).

`litryn compile` composes one document and writes its final output with the same
native route as the editor. It needs no browser, session, assets or Node:

```sh
cmake --build build-editor-local/native -j4 --target litryn
build-editor-local/native/litryn compile examples/continuation.litryn --evaluate
build-editor-local/native/litryn compile examples/field-notes.litryn \
  -o /tmp/field-notes.ltf --evaluate
```

The first writes `continuation.pdf` in `examples`: with no `-o`, the output is the input's name with
the format's extension in place of `.litryn`, beside it. `-o FILE` names it, `-o -` writes it to
standard output (with `--format`), and `--check` writes nothing.

A run that succeeds prints nothing; problems and warnings print on stderr, each at
`file:line:column` (the column in bytes) with its line and a caret under it, and a name that names
nothing suggests the closest one in scope: compile a document with `\strng{x}` in its text to see
"did you mean `\strong`?", the name the Problems list offers as a quick fix; `\paginate(font-weight:
700){x}` names the commands that take `font-weight` instead, a value its option refuses says what
the option takes (`\style(s, space-before: -1pt)`: "`space-before` takes a nonnegative Length, …"),
and a file saved as Latin-1 is refused at
its first byte that is not UTF-8, saying what that byte reads as ("did you mean `é`?"). `--verbose` adds what the run used, such as
`litryn compile: exit=0 family=Tinos baseline=12pt language=en-US evaluate=off page=595.276x841.89pt composer=paragraph pages=1 stories=1 blocked=0`,
and the notes naming each release fallback family it set. `--json` prints that report, digests and
located diagnostics on stdout. To see a refusal, compile a document whose text overflows its story's last frame: the story
is reported as overset (exit 7) and nothing is written.

- `--format pdf|svg|facts` defaults from the `.pdf`, `.svg` or `.ltf` output name, and to PDF
  with no `-o`. Facts
  are the canonical `layout.ltf` bytes; the editor and SDK produce identical bytes for
  the same source, fonts and resources. SVG holds one page, so a longer document refuses
  and asks for PDF.
- No font option is needed: a document declaring no [`\font`](LANGUAGE.md#fonts) is set in the
  release's default family, Tinos, read from the build's `dependencies/fonts/tinos`, and a
  [catalogue](EDITOR_GUIDE.md#font-catalogue) family it names is read from the build's catalogue.
  `--font-dir DIR` replaces the default family's directory, which must hold
  `Tinos-{Regular,Bold,Italic,BoldItalic}.ttf`. A document declaring any `\font` composes with
  those faces in place of Tinos; the catalogue families it names and the release fallback families
  its text needs follow either way ([Selection](LANGUAGE.md#selection)). System fonts are never
  discovered.
- `--evaluate` authorizes the document's Lua. Without it, a document containing Lua
  refuses; nothing in a document or project can grant it.
- `--check` composes and preflights without writing.
- `--watch` composes again each time the input or a file it read (an included file, a library,
  an image) is saved, printing one line a run, such as
  `14:02:09 notes.litryn: wrote notes.pdf, 3 pages; watching 2 files`; Ctrl+C stops it.
- `litryn new notes.litryn --starter report` starts a document from one of File > New's starters
  (`blank` when none is named), with any image it shows beside it; `litryn new` lists them. It
  never replaces a file.
- `litryn compile --help` lists every option, grouped as Output, Fonts, Trust, Reproducibility
  and proof, and Diagnostics, and the exit statuses.
- An image's file is read from the project, the input's directory or `--library-root DIR`:
  `field-notes.litryn` names `resources/river.png` beside it. A `.litryn-project` INPUT carries
  its own closure and takes no `--font-dir` or `--library-root`.
- `--memory SIZE` (bytes, or `64M`, `2G`) is the most memory composing and writing may take.
  The default is the memory available when the command starts (on Linux the less of
  MemAvailable and the cgroup's `memory.max` less its use) less an eighth, so a document
  needing more, such as a shadow a hundred inches across at a fine blur, exits 6 ("composition
  exhausted its capacity") instead of being ended by the system: try
  `systemd-run --user --scope -p MemoryMax=2G build-editor-local/native/litryn compile …`. The
  editor's worker reads the same size from `LITRYN_MEMORY`, and refuses such a document as it
  refuses any other, keeping its last publication.
- Empty source has no paginate, story, page or frame: `--check` and facts report zero pages, and
  PDF or SVG exit 8. Root text, bare Content and calls with no receiver exit 3 with the location
  and a hint to put it in `\paginate{...}`. Output never replaces the input, a font or a
  resource, and the input is never changed.

| Exit | Meaning |
| --- | --- |
| 0 | Success |
| 1 | Operational failure: input or output I/O, out of memory |
| 2 | Usage or invalid configuration, including Lua without `--evaluate`, output naming an input, a malformed project, and SVG of several pages |
| 3 | Language or type refusal: syntax, lowering, evaluation, typography |
| 4 | Geometry or publication graph refusal |
| 5 | Missing dependency: font, image file, library; bytes differing from their pin; an exact-proof identity differs |
| 6 | Work or capacity exhausted: memory, page-number width, evaluation limits |
| 7 | Blocking preflight: overset, unplaced or overfull story; what PDF/X-4 cannot take; a drawn face whose licence forbids embedding (PDF and SVG) |
| 8 | No pages: the document places nothing, and PDF and SVG need a page |

Source Download remains a separate byte-preserving action in the editor. For batch
edits through the checked planners, use
[the SDK automation host](PUBLISHING_SDK.md#headless-checked-automation).

`--explain` adds why paragraphs moved, broke or oversetted and which records supplied
composition values. `--json` reports four identities: source language, layout profile, pinned
resources and exact build (and the release, below). Pass `--expect-language`, `--expect-layout`, `--expect-resources` or
`--expect-build` to compare: an unsupported language refuses with the source untouched, and any
other difference warns unless `--require-exact-proof` asks to refuse (exit 5).

The release is a tool setting, chosen as a LaTeX user chooses a compiler and never written in
the document (LANGUAGE §7): `--release 2026.1` composes with that release's bundled data,
and `--json` reports it under `identities.release` (its default family's and maths face's
digests, its hyphenation patterns, shaping, line-breaking and Unicode data). This build carries
release 2026.1 only, its default when none is chosen, so choosing it changes no byte. Try:

1. `litryn compile examples/maths.litryn --release 2026.1 -o
   maths.pdf` writes the same bytes as without `--release`; the maths is set in the build's own
   STIX Two Math, as with `--math-font dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf`.
2. `--release 2025.4` refuses (exit 2), naming the release this build carries.
3. Pass another family's files as `--font-dir`, or another face as `--math-font`: with
   `--release 2026.1` compile refuses (exit 5) naming the file whose bytes are not the release's;
   without it they compose. A document's declared `\font` faces are its own, never the release's.

The editor composes with its build's release, whose files it bundles; a release chooser in the
editor and project settings waits for a build carrying a second release.

### Browser-owned engine

Use the same installed Node packages and Emscripten SDK as above. This build runs
Lua, source/history, shaping and layout locally in a dedicated Web Worker. It needs
no native process or editing server. Use a new output directory:

```sh
emcmake cmake -S wasm/inspection -B build-browser/inspection -DCMAKE_BUILD_TYPE=Release
cmake --build build-browser/inspection -j4
emcmake cmake -S . -B build-browser/engine -DCMAKE_BUILD_TYPE=Release \
  -DLITRYN_PROFILE=editor -DLITRYN_LUA_PROVIDER=lua51
cmake --build build-browser/engine -j4 --target litryn_editor_worker
node apps/editor/build.mjs build-browser/app \
  build-browser/engine/litryn_editor_worker.mjs build-browser/inspection --browser
node tools/editor_browser.mjs build-browser/app
```

Open the printed URL. Type on the canvas or in Source, Undo/Redo, and apply Strong,
Emphasis or Strike. Open `examples/editor-authority.litryn`, grant **Trust and run
this document**, and inspect generated/read-only versus forwarded text. Open
`examples/editor-hyphenation.litryn` to exercise typography settings. Save/download and reopen to check exact source. These are the same examples
and controller interactions as the native app; imported files require fresh trust.

The launcher serves only allowlisted static assets on loopback. It binds the
worker/reader/app hashes before serving and has no source or edit endpoint. Static
HTTPS hosting must serve the packaged files at `/` and `/<session UUID>/`, with
`index.html` at the session root, correct JS/Wasm MIME types, and no HTML fallback
for missing assets. `/browser-service.js` must have root scope. Serve the content-hashed
copies as immutable, `index.html`, `manifest.json` and `browser-service.js` as `no-cache`, and
the `.br`/`.gz` copies to browsers that accept them, as the launcher does
([Serving the browser app](EDITOR_APP.md#serving-the-browser-app)). Use an isolated
origin with the launcher's CSP; do not mix unrelated applications under that scope.
Deploy the complete matching package atomically. This command does not deploy it.

The browser session lives in memory for this tab, not in the static server.
Closing/reloading loses the live journal and any unpersisted edits. Opt-in
[local recovery](EDITOR_GUIDE.md#recover-a-browser-owned-document) restores the last completed source checkpoint,
without history or trust. A loaded session can continue editing offline, and once a visit has
let the service worker fetch the whole release (from when the page is editable), the app also
starts with no network. Use the native
host when a persistent process session or `litryn compile` is required.
The browser owns native geometry compiled to Wasm; DOM text shaping is not an
editing substitute. Native LuaJIT extensions are rejected under the shared Lua 5.1
contract rather than changing output silently between the two runtimes.

## Temporary directories

A test makes its scratch directories with `temporaryDirectory(prefix)`
(`tests/temporary_directory.mjs`), named `litryn-…` under `os.tmpdir()` and removed when the
process exits however it ends: success, a thrown error, `process.exit`, or SIGINT, SIGTERM or
SIGHUP (what `timeout` sends). A browser a test launches gets one of these as its TMPDIR
(`browserEnvironment()`), so Chrome's `com.google.Chrome.*` and Firefox's `tmp-*.xpi` go with it.
`validate.py` runs every CTest selection and every Node test with a TMPDIR of the lane's own; a
`litryn-*` directory, `com.google.Chrome.*` or `tmp-*.xpi` left in it fails the lane and is named. Only a
test killed outright (SIGKILL, as a CTest timeout) can leave one, and that test has failed anyway.

## Documentation-only CI scheduling

Every existing workflow event still creates an explicit result; there are no
workflow-level path filters. `ci-selection` runs `check_docs.py` (offline links,
anchors, the public surface, the Limits table against the problems that state bounds and STATUS's size), `validate.py current-state` (contracts and code cite
only current contracts), diff-whitespace checks and `tools/test_ci_selection.py` for
both modes. These checks need only Python, Git and the shell: no CMake, npm/SDK or
browser setup. The selector test's documentation fixture copies every tracked file, since
`current-state` checks that each path and name a contract gives is in the tree.

The documentation allowlist is exactly `README.md`, `AGENTS.md`, and paths matching
`docs/[A-Za-z0-9][A-Za-z0-9_-]*.md` (the dot is literal, no subdirectories).
Only regular, non-executable Git mode `100644` additions/modifications/deletions
qualify. These are prose inputs to the documentation checks, not build/packaging inputs.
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
The workflow changes no repository required-check setting.

The `ci-selection-ATTEMPT` artifact retains selection JSON (event/compared/tested
SHAs, paths, modes and fallback reason), raw diffs and first-failure logs.
`ci-result-ATTEMPT` retains actual job outcomes and the decision. Provider artifacts
exist only when their jobs run. Hosted scheduling, uploads and time savings require actual
hosted evidence. See GitHub's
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
- GCC `-fanalyzer` and LLVM 22 (or later) clang-tidy on changed production translation units,
  using the actual compilation database. `tools/run-clang-tidy.sh BUILD TU...`
  verifies the analyzer generation. Project compiler warnings remain errors;
  [DEVELOPMENT](DEVELOPMENT.md) owns the target-local warning policy.
- Root clang-format on changed first-party C/H; standalone public/private headers
  under GCC/Clang when their interfaces change.
- Optional provider/runtime and native/Wasm/browser gates affected by the change.
  Preserve pinned provider conformance data and independent numerical/full oracles.
- `tools/validate.py format` (C, JavaScript/TypeScript and Python formatting; a
  missing formatter is UNRUN, not a pass).
- The compiled mutation controls against a GCC Release editor-profile build
  (`cmake -S . -B BUILD -DLITRYN_PROFILE=editor -DCMAKE_C_COMPILER=gcc`, which exports compile
  commands, then `cmake --build BUILD --target litryn_syntax_revision_tests
  litryn_neutral_parser_tests litryn_session_text_edits_tests`), each of which must report its
  named assertion:
  `python3 -B tests/check_value_recovery.py BUILD`,
  `python3 -B tests/empty_paragraph_controls.py BUILD`,
  `python3 -B tests/neutral_controls.py BUILD NEW_OUTPUT` and, on Linux/glibc,
  `python3 -B tests/format_allocation.py BUILD NEW_OUTPUT` (`empty_paragraph_controls.py`
  needs an editor-profile build: each mutant fails its named row of the session's text-edit
  corpus). They link mutated copies in a temporary directory and never touch production
  objects.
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
