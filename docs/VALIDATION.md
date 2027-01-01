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

`modules` checks include dependencies and module boundaries, the editor's architecture rules, each
source's line ceiling ([DEVELOPMENT](DEVELOPMENT.md#file-sizes)) and the current state (`current-state` runs that part alone): comments, test names and contracts
cite current contracts by section, never a retired iteration document, a ROADMAP item number, a
task or slice id, or a gate name. Git history keeps those. STATUS alone may mark a capability
line with its gate marker until a gate passes it ([STATUS](STATUS.md#reading-this-file)).

`check_docs.py` also keeps LANGUAGE from drifting from the engine (`tools/spec_checks.py`, its
negative controls `tools/test_spec_checks.py`): every refusal row names catalogued problem codes,
every **not implemented** mark carries a `<!-- refused CODE: SOURCE -->` sample, a range the
Limits table states is the value matrix's and each matrix range refuses its neighbours, and a
command's form row lists every option the matrix gives it. `litryn.language_claims`
(`tests/language_claims.mjs`) compiles each sample, which must be refused with its code, and
writes each option a form row names on its command, which must be no unknown option; both fail
a control that is accepted or reads as another code. It also compiles README's examples, which must
give no problem.

`modules` also finds code nothing uses (`tools/dead_code.py`): editor sources nothing imports,
exports no other module, test or tool imports (an export its own file alone uses loses `export`),
classes the editor's stylesheets define that no source, page or test names, and response fields,
operations, records and limits of `protocol/editor_app.json` that no reader names (a field may be
read by name, in a slice or numbered run, or from a list of names at a base plus an index).
`dead` adds the C part: it builds a GCC tree with tests, benchmarks, the dump tools and the
Unicode probe and reads every object file with `nm`. A link-visible function or object of `src`,
`app`, `cli` or `benchmarks` that only its own file or only tests reference fails (make it `static`, or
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
`litryn.selection_matrix.*` (`tests/test_selection_matrix.c`) puts each ordinary construct in a
paragraph, gives every ordinary command (marks, text properties, paragraph commands, copy, edits)
every ordinary selection of it, both ways round, and holds each Shift key from each caret place. A
format must keep the shown text and the selection, then read as set; an edit must leave a caret;
Undo must give the exact bytes. What a command does not do is listed with its reason in
`tests/selection_matrix_refusals.txt`: a refusal not listed fails, and so does a listed one that is
gone. `--table` prints each, `--list` the list's lines, `--bytes` what each command wrote.
`litryn.written_source` (`tests/test_written_source.c`) gives each row's keys and commands one by
one at the caret each leaves and holds the source to the bytes a person would write
([EDITING](EDITING.md#written-source)), the publication to a cold one and Undo to the bytes before.

The CTests `litryn.random_edits_KIND` (label `fuzz`, editor profile) make random edits of random
documents (letters, breaks, joins, pastes, notes, lists, tables, Undo, Replace All, malformed text)
and hold each publication to a new session's: its facts, every editing cell, the byte that what is
typed at each caret stop goes to, the PDF and the problems at their source ranges with their
messages. At times a note, an item, a cell, a caption, a heading or a paragraph holds nothing that
is written there: a reference or nothing at all, in one document of four a number of its pages, and
in the kinds with calls one of these. In another of four, pages are written in the text and its
contents takes several: a paragraph behind each one says its name, and the page must follow the one
that holds the line before that paragraph, in the document as it is opened and in every new session.
At every second comparison a letter is typed at one of those stops too, half of them where such a body begins, as the page sends it, in both sessions: they write
it at the same byte or refuse it alike, and it stays, an edit of its own. Half of what is put in is
typed a character at
a time, faster than pages are made: one key in eight has a publication of its own, and one edit in
six has none. At times the document's end is taken away and typed again, its closers last, as one is
written from its beginning. Three edits in four are first published as while one types, two pages at
the edited end exact and the others pending, and completed then: a page exact before looks as it
did. The tests count what they compared, refuse a document that does
not open, and first check that a one-letter difference is found. An edit whose own build is refused
where a later one is taken fails too. Each seed edits a document of the test's kind: under `_seeds`,
any text; under `_noted`, one whose every paragraph has a footnote; under `_wrapped`, one whose text
goes around objects; under `_scoped`, one of lists, blocks, quotes and notes inside one another,
whose edits also split and join items and put a construct round a paragraph or take it off; under
`_problems`, one with calls in error, whose edits also put one in, make one right or a right one
wrong; under `_calls`, one with calls of its own commands, some given no words, trusted three times
in four, whose edits also put one in, change its options or body, or change a value, a style or a
helper its Lua reads; under `_pictured`, one with pictures and uses of an artwork that holds text,
in its lines and off them, whose edits also put one in, take it away or change its height, or change
the artwork's words; under `_texts`, one of several texts, in paginates and through frames on the
pages between them, whose edits also add, move and remove pages and frames, lead a text through
others, and change the headers; under `_settings`, one whose edits also put an option in a
`\document`, a `\style` or a `\block`, change it or take it out, write one twice or without its
name, and add and remove a `\document`; under `_edged`, one with objects at their columns' tops and
feet, whose edits also change an object's size and edge or put it before another paragraph; under
`_styled`, one that declares styles of paragraphs, words and elements and values they read, whose
edits also change, take out or add one's options and change a value; under `_tabled`, one of tables
with rows and cells of every kind, whose edits also put a row in, take it out, split, join or move
it, or change a count its table reads; under `_lined`, one of paragraphs with forced line breaks,
whose edits also put one in or take it out; under `_coded`, one with code of up to 220 lines in
`\verbatim`, `\verb` and literal groups, whose edits also change its lines, their indentation and
braces, take its closer away and turn it to prose and back; and, under `_ligatures`, one set in a
face that joins letters of its words. Every build of the second kind, and of the first as a
book, is verified, down to the byte each chunk of a text stands at, and of the others with every
fourth seed. The `litryn.random_edits_sequences_KIND` CTests do the same with every body stored as a sequence, however short, and the
`litryn.random_edits_book_KIND` CTests (`--book KIND`) with each document cut into the files of a
book, nested ones too, of which the main file or one with a text is edited. `LITRYN_FUZZ_ROUNDS=N`
runs N times the fixed seeds; `litryn_random_edits_tests KIND FROM COUNT EDITS` runs others, going
on past a failure (KIND `--seeds`, `--noted` and so on), `LITRYN_RANDOM_VERIFY=0` or `1` has none or
every build verified, and `LITRYN_RANDOM_KEEP=DIR` keeps a failure's text for `--replay FILE FROM TO
TEXT` (with `LITRYN_RANDOM_TRUST=1` where its Lua is trusted) and, where it takes the edits before
it too, the text of each step for `--steps FILE FILE...`, which makes them again in their order, or
as many of the last as are given; the other files of a book are kept beside them, and
`LITRYN_RANDOM_BESIDE="PATH=FILE ..."` names them there. `--cost SEED EDITS MIDDLE
plain|notes|structure` makes the same edits in documents that differ only in the text between their
ends, so that a difference in cost is the length's; for instruction counts run it under `valgrind
--tool=callgrind
--toggle-collect=measured_edit --dump-after=measured_edit`. The CTest `litryn.pdf_writer_fuzz`
(label `fuzz`, editor profile) replays every bundled example through the PDF writer under every
write mode and bound ([OUTPUT](OUTPUT.md#pdf-file-structure)), and composes each with and without
the plans its passes hand on, to the same PDF. A sanitizer editor tree whose C and C++ compilers are
both Clang and link `-fsanitize=fuzzer` also builds the same harness as the libFuzzer target
`litryn_pdf_writer_fuzzer`; `litryn_pdf_writer_fuzz_tests --corpus DIR SEED...` writes its starting
corpus, and a run is `litryn_pdf_writer_fuzzer -max_len=8192 DIR`.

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
The current toolchain witnesses use Node 24.18.0 and Emscripten 6.0.13. Native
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

Chrome uses the existing headless driver. Ordinary Firefox uses nested Xwayland and requires a
graphical session, Xwayland, Python GI and XTEST support. `LITRYN_EDITOR_HEADLESS=1` runs Firefox
through the plain driver instead, headless unless `LITRYN_FIREFOX_WINDOWED=1` gives it a window of
its own on `$DISPLAY` (an Xvfb one with a window manager, which the driver clicks until its page
has the keyboard). Headless Firefox never gives the page focus: `document.hasFocus()` stays false
and no focus event fires, so a journey that moves the keyboard (F6, Find, a paste at the caret)
fails there for that reason alone. Run native Firefox journeys windowed, except
`tests/editor_navigation_browser.mjs`: it checks the ordinary driver's own navigation diagnostics
and command observer, and under `LITRYN_EDITOR_HEADLESS=1` says so and fails before it starts a
browser. These ordinary routes do not change desktop keyboard/IBus state. Desktop IME is separate,
default-off, and requires fresh explicit operator consent. Do not set `LITRYN_ALLOW_DESKTOP_IME`
automatically. OS Save As and browser UI zoom require manual platform evidence; unavailable lanes
remain blocked or unrun.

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

The [CI mirror](#ci-mirror)'s `providers wasm` lane runs the same command.

Build `wasm/inspection` separately and pass its directory as
`-DLITRYN_INSPECTION_ASSETS=...` to the editor build to enable native/Wasm inspection
parity witnesses (`ctest -L reader`, its programs built by `litryn_reader_tests`); `editor-app` and the
CI mirror's `assets` lane run them.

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

`modules` runs `node tests/journeys.mjs check`: it fails when an entry is malformed, when a
`tests/*_browser.mjs` or `tests/*_journey.mjs` that no test imports as a module is not listed, when
any other `tests/*.mjs` is neither run from a list (this one, the unit list in
`tests/editor_acceptance.mjs`, CMake's tests or `tools/validate.py`) nor imported by a test, so
that no test fails unseen (one no lane runs is listed as a measurement or manual journey, saying
why), or when a test reads a page's activity without naming the session's publication. A page that is
merely active may be the one an edit is replacing, with no caret, so a journey waits for its page
with the driver's `awaitPublication`; a read that is no such wait says so in a comment beginning
`// Not a wait for the current page:` just before it.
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
browser's engine worker does, its maths face, catalogue faces, each hyphenation pack and each
script's word list given on first use; the release fallback's faces given to both from the font
bundle where it is, to neither where it is not) and requires byte-identical proof PDFs, or the same
problems where pages wait.
`tests/editor_language_packs_browser.mjs <worker> <browser> wasm` checks that the browser app
fetches a language's hyphenation pack only when text first needs it, warns 4042 without a reload
while a pack is unreachable, hyphenates once back online, and marks and keeps packs offline.
`tests/editor_font_catalogue_browser.mjs <worker> <browser> wasm` checks that the browser app
fetches a catalogue family's faces only when a document first names it, that Edit Style's font
lists offer the catalogue's families, and that text in a family that cannot be fetched is set in the
default one, a missing font, until it is fetched back online, without a reload.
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
existing drivers; Firefox needs a graphical session (see [Owned desktop session](#owned-desktop-session)).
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

### Owned desktop session

Ordinary Firefox needs a graphical session; a machine without one (a CI runner) runs the command
that drives the browsers inside a session it owns, never the user's:

```sh
python3 tools/editor_ci_session.py --output /absolute/new/session -- COMMAND [ARG...]
```

The wrapper installs nothing; it needs Weston, Xwayland (with `-glamor` and `-geometry`, which
Ubuntu 24.04's lacks), D-Bus, GNOME Keyring and IBus with Python GI. It starts a private D-Bus, an
encrypted login keyring unlocked with a random password that travels only through a pipe, the
[Weston headless backend with Pixman](https://wayland.pages.freedesktop.org/weston/toc/running-weston.html)
and its own IBus daemon with the US engine, then runs the command once; no retry is automatic.
Children get a fresh home and private bus addresses; of the caller's environment they keep only
the toolchain, build-cache and editor-asset locations (`PASSED` in the tool), never display, input
or test overrides. Firefox remains a real window on the driver's nested Xwayland; neither
headless Firefox nor desktop-IME test modes are enabled. Startup is bounded, and failure or a
signal stops only the session's own process groups. The output directory keeps every service's
log, the command's (`command.log`), `session.json` and hashes.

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

Build in a fresh directory with CMake 3.31.6 or newer, Clang with `llvm-ar` (Apple Clang on
macOS), Node/npm and the pinned Emscripten toolchain on PATH. Built so, the programs link with
ThinLTO ([DEVELOPMENT](DEVELOPMENT.md#build-profiles)); GCC builds them too, without it. Install the locked frontend dependencies
explicitly; native configure/build never downloads dependencies. These commands
leave existing editor sessions and build assets alone:

```sh
npm --prefix apps/editor ci --ignore-scripts
emcmake cmake -S wasm/inspection -B build-editor-local/inspection -DCMAKE_BUILD_TYPE=Release
cmake --build build-editor-local/inspection -j4
CC=clang CXX=clang++ cmake -S . -B build-editor-local/native -DLITRYN_PROFILE=editor \
  -DLITRYN_BUILD_TESTS=OFF -DLITRYN_INSPECTION_ASSETS="$PWD/build-editor-local/inspection"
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
and a file saved as Latin-1 names each run of bytes that are not text at its first byte, saying
what it reads as ("did you mean `é`?"), each run standing as U+FFFD with `--allow-problems`. `--verbose` adds what the run used, such as
`litryn compile: exit=0 family=Tinos baseline=12pt language=en-US evaluate=off page=595.276x841.89pt composer=paragraph pages=1 stories=1 blocked=0`,
and the notes naming each release fallback family it set. `--json` prints that report, digests and
located diagnostics on stdout. To see a refusal, compile a document whose text overflows its story's last frame: the story
is reported as overset (exit 7) and nothing is written.

- `--format pdf|svg|facts|html|epub` defaults from the `.pdf`, `.svg`, `.ltf` or `.epub` output
  name, and to PDF with no `-o`. Facts
  are the canonical `layout.ltf` bytes; the editor and SDK produce identical bytes for
  the same source, fonts and resources. SVG holds one page, so a longer document refuses
  and asks for PDF. HTML is a folder, `notes-html` beside `notes.litryn` or the one `-o` names
  with `--format html`, never standard output; its `index.html` is written last, so a failed run
  leaves the earlier page readable. An EPUB is one file ([OUTPUT](OUTPUT.md#html-and-epub)).
- No font option is needed: text naming no family is set in the release's default one, Tinos, and a
  [catalogue](EDITOR_GUIDE.md#font-catalogue) family a document names in that, both read from beside
  the program ([The programs' files](DEVELOPMENT.md#the-programs-files)): copy `litryn` with its
  folder `litryn-data` to use it elsewhere, or link to it. `--font-dir DIR` replaces the default
  family's directory, which must hold `Tinos-{Regular,Bold,Italic,BoldItalic}.ttf`. The faces a
  document's [`\font`](LANGUAGE.md#fonts)s declare come before the default family, the catalogue
  families it names and the release fallback families its text needs after it
  ([Selection](LANGUAGE.md#selection)). System fonts are never discovered.
- `--evaluate` authorizes the document's Lua. Without it, a document containing Lua
  refuses; nothing in a document or project can grant it.
- `--check` composes and preflights without writing.
- `--watch` composes again each time the input or a file it read (an included file, a library,
  an image) is saved, printing one line a run, such as
  `14:02:09 notes.litryn: wrote notes.pdf, 3 pages; watching 2 files`; one that is moved away is
  waited for; Ctrl+C stops it.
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
  MemAvailable and the cgroup's `memory.max` less its use, not counting file data the
  kernel can drop at once) less an eighth, so a document
  needing more, such as a shadow a hundred inches across at a fine blur, exits 6 ("composition
  exhausted its capacity") instead of being ended by the system: try
  `systemd-run --user --scope -p MemoryMax=2G build-editor-local/native/litryn compile …`. The
  editor's worker reads the same size from `LITRYN_MEMORY`, and refuses such a document as it
  refuses any other, keeping its last publication.
- Empty source has no paginate, story, page or frame: `--check` and facts report zero pages, and
  every other format exits 8. Root text, bare Content and calls with no receiver exit 3 with the location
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
| 7 | Blocking preflight: overset or unplaced story; what PDF/X-4 cannot take; a drawn face whose licence forbids embedding (PDF and SVG) |
| 8 | No pages: the document places nothing, and every format but facts needs a page |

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
4. Pass an empty folder as `--hyphenation` with a document of running text: with
   `--release 2026.1` compile refuses (exit 5) once it is composed, naming the pattern file the
   text asked for; without it the text is set unhyphenated and a warning says so.

The editor composes with its build's release, whose files it bundles; a release chooser in the
editor and project settings waits for a build carrying a second release.

### VS Code's extension

```sh
cd editors/vscode
npm ci
npm run check
npm run build
npm test -- /path/to/VSCode-linux-x64 /path/to/litryn
```

The first needs the network, and `npm run build` writes `litryn.vsix`. `npm test` runs on Linux: it
installs that in a profile of its own in a folder VS Code was unpacked to, opens a copy of
`examples/book` and asks VS Code itself for everything the extension brings it (`test/index.cjs`):
problems and a quick fix, completion, definition, hover, a call's options, outline, folds, colours,
words, comments, a text that is no file yet, and both settings. VS Code opens a window; on a machine
in use give it a display of its own, as `weston --backend=headless` is, and neither the session's bus
nor its input method.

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
(`browserEnvironment()`), so Chrome's `com.google.Chrome.*` and Firefox's `tmp-*.xpi` go with it,
and as its HOME and XDG config, cache and data folders, with Firefox's crash reporter off: a test's
browser touches nothing of the user's (no `~/.config/mozilla` crash reports or pings, no user
fonts), on a developer's machine as in CI.
`validate.py` runs every CTest selection and every Node test with a TMPDIR of the lane's own; a
`litryn-*` directory, `com.google.Chrome.*` or `tmp-*.xpi` left in it fails the lane and is named. Only a
test killed outright (SIGKILL, as a CTest timeout) can leave one, and that test has failed anyway.

## CI mirror

The release gate is the full matrix below, run on GitHub's hosted runners in a public mirror,
`github.com/dzmunk/litryn-ci`, which receives the tree under test as one fresh commit with no
history. The development repository runs no workflow. `.github/workflows/ci.yml` runs only in the
mirror (every job checks the repository), with read-only permissions and no secrets.

A gate pushes the stack's tree to `gate/main`, a fast-forward history of gated snapshots whose
messages start with the gate's name, and passes when that run succeeds: every lane passed and every
sharded lane ran its inventory exactly once. The run's summary
table, titled with the snapshot's message, is the gate's record. Gates queue one at a time; a newer
push to an agent's branch replaces its run. A test-only fix reruns only the lanes it touches:
`workflow_dispatch` on `gate/main` with those `lanes`. When the hosted runners are unavailable the same
lanes run locally as the fallback: each lane's command below, the journey list through
`tests/journeys.mjs`, with the same rerun rule.

| Trigger | Lanes |
| --- | --- |
| push to `gate/**`, or `workflow_dispatch` with scope `full` | every lane below |
| push to `agent/**`, or `workflow_dispatch` with scope `auto` | what the change from the commit's parent (the agent's base) can affect: nothing for documents alone; `editor-gcc` when no C, header or build file changed; else also `editor-clang`, `product`, `sanitizer` and `editor-sanitizer` (`tools/ci_lanes.py scope`) |
| `workflow_dispatch` with `lanes` | those, space-separated (`tools/ci_lanes.py` `LANES`), with the lanes their jobs need: `assets` for `journeys` and `windows`, `assets` and `wasm` for `browser-journeys` |

A CTest labelled `release_only` runs in the full matrix alone: an agent's push and an `auto`
dispatch leave it out, through the workflow's `LITRYN_CI_EXCLUDE`, which every `ctest` there,
`tools/validate.py` and `tools/ci_lanes.py` pass to CTest's `-LE`. They are the paragraph
optimizer's 1024-word comparisons of its interactive search against the reference search
(`paragraph_tracking_reference`, `paragraph_expansion_reference`), which composes every pair of a
paragraph's breaks afresh; every push compares the two at 256 words.

| Lane | What it runs |
| --- | --- |
| `checks` | `validate.py modules` and `format` (clang-format 23.1.5 and ruff 0.17.6 at the versions the tree is formatted with), `check_docs.py`, `npm run check`, `test_validation.py` |
| `dead` | `validate.py dead` |
| `native` | `validate.py native --lane` gcc-debug, gcc-release and clang-release, one job each |
| `portability` | the native, release and editor profiles built with the x86-64 runner's own GCC and its newer GCC snapshot, outside the container |
| `arm64` | Linux on aarch64 with the runner's GCC and Clang: `validate.py native`; the editor profile with Lua 5.1 (LuaJIT refuses aarch64) and its CTest without browsers, EPUBCheck among them (Ubuntu packages it), then its CLI alone built with Clang and ThinLTO, every bundled example typeset byte-identical to the GCC tree's CLI |
| `macos` | macOS on Apple silicon with Apple Clang, the native profile and its CTest, LuaJIT's configure refusing macOS with its message, then the editor profile with Lua 5.1 and its CTest without browsers, then its programs alone with ThinLTO, every bundled example typeset byte-identical to that tree's CLI; `phases.txt` says how each ended |
| `windows` | Windows x86-64 with the pinned llvm-mingw Clang (its archive's SHA-256 checked): the native profile and its CTest, LuaJIT's configure refusing Windows with its message, then the editor profile with Lua 5.1 and its CTest without browsers (the output tests' commands run in Git for Windows' `sh`, and read PDFs with Poppler from the runner's MSYS2), then its programs alone with ThinLTO, every bundled example typeset byte-identical to that tree's CLI, then the editor's app built for that worker with the `assets` lane's inspection reader and the native host's sessions driven over HTTP (`tests/editor_host.mjs`, `tests/editor_update_host.mjs`); `phases.txt` says how each ended |
| `sanitizer` | `validate.py sanitizer` |
| `editor-gcc` | the editor profile, GCC Release with benchmarks: every CTest but the browser, IME and `paragraph_tracking_work` ones |
| `editor-clang` | the same profile built with Clang |
| `product` | the programs alone, the CLI and the worker, built as the editor and product build is: Clang Release with ThinLTO, which configure must report; every bundled example they typeset must be byte-identical to the GCC test tree's CLI's (`tools/example_pdfs_match.py`) |
| `editor-makefiles` | Unix Makefiles build of the editor profile, Unicode grapheme and word conformance, editing and its negative control, deleted spaces and selection edits through the session |
| `editor-sanitizer` | the editor profile, Clang Debug with ASan/UBSan: CTest without the browser, IME and over-long tests, in seven shards |
| `providers` | `validate.py` `libraries`, `luajit-native`, `hyphenation_liang`, `paragraph_optimizer_fast`, `harfbuzz` and the portable `wasm` suite, one job each |
| `assets` | the inspection reader, held to the native one (`ctest -L reader`), the native worker and CLI and the app the journeys run against |
| `wasm` | the browser engine (editor profile, Lua 5.1) and its browser app; CTest's `compile_`, deepest-nesting (`stack_`, `deep_edit`), editor, publication and oracle tests under Node |
| `smoke` | `validate.py editor-app --suite smoke --browser both` |
| `journeys` | the [journey list](#journey-list)'s smoke and acceptance runs on the native route, in six shards |
| `browser-journeys` | its browser-engine lane, in three shards |

The x86-64 lanes but `portability` and `windows` run in a Fedora 45 container pinned by digest, the gate machines'
system: GCC 16, Clang 23, Chrome and Firefox, the browsers in an [owned desktop
session](#owned-desktop-session). Every compile is fresh: each lane configures new trees with Ninja
through ccache, whose directory `actions/cache` keeps per lane (Emscripten's through
`EM_COMPILER_WRAPPER`); a run reads the caches of its own branch and of the mirror's default branch,
`gate/main`, so agents' runs start from the last gate's. Shards are balanced by measured time,
longest first, using CTest's cost data from the last run and the journey list's `seconds`.
The longest tests run in parts that take about as long as each other; when only some parts of the
edit sweep have costs, their measured total is shared equally between all of them until each has its
own. A failed journey runs once more at once: a pass then is a FLAKE, reported and not a failure; a
second failure is counted. Every shard runs to its end, so a run counts every failure, and lanes
never cancel one another; the journey lanes wait only for the assets they run against. Runners fetch
only the pinned emsdk and llvm-mingw, Node 24.18.0 with the locked packages, the font bundle
(`tools/font_catalogue.py fetch`), the formatters and system packages; configure and build stay
offline.

Each job uploads its logs as the artifact `lane-JOB[-PART]`, with `result.json` (outcome, wall
time, CTest counts, each journey's outcome). The `summary` job writes the per-lane table, with each
shard's time, to the run's summary page and the `summary` artifact, and fails when a lane other
than a report-only one failed or a sharded lane did not run its inventory exactly once
(`tools/ci_lanes.py summary`). When every lane ran (macOS aside), it also fails for a CTest that a lane's tree
registers and no lane ran, and names it: each job's record lists both.

Outside the gate: desktop IME, A/B timing and performance measurement stay on the maintainer's
machines ([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md)); `-fanalyzer`, clang-tidy and the compiled
mutation controls remain the change's own [acceptance](#production-c-acceptance).

Local owning check: `python3 -B tools/test_ci_lanes.py` (lane selection, shards, journey reruns,
the summary, and the workflow's triggers, guards and pinned actions).

## Production-C acceptance

In addition to owning and full native tests, run:

- Clang ASan/UBSan/leak checks and applicable allocation-failure sweeps. Fixed test timeouts assume
  optimized builds: under Debug and ASan, run the slow tests directly or with a longer limit.
- GCC `-fanalyzer` and LLVM 22 (or later) clang-tidy on changed production translation units,
  using the actual compilation database. `tools/run-clang-tidy.sh BUILD TU...`
  verifies the analyzer generation. `tools/validate.py memory-compare` runs its
  suspicious-memory-comparison check over every src and app unit, before every release. Project compiler warnings remain errors;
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
  litryn_session_text_edits_tests`), each of which must report its named assertion:
  `python3 -B tests/check_value_recovery.py BUILD` and
  `python3 -B tests/empty_paragraph_controls.py BUILD` (which needs an editor-profile build: each
  mutant fails its named row of the session's text-edit corpus). They link mutated copies in a
  temporary directory and never touch production objects.
- Documentation links, Node/Python syntax, `git diff --check`, module boundaries
  and nonempty test inventories.

For runtime sanitizer builds use `-DLITRYN_PROFILE=editor
-DLITRYN_ENABLE_SANITIZERS=ON -DCMAKE_C_COMPILER=clang`; pinned LuaJIT C is ASan
instrumented while generated assembler is not. The runtime error/retry, unwind
and deliberate sanitizer-detection controls must remain effective. Do not suppress
runtime failures by disabling instrumentation.

### Sanitizer sizes

A sanitizer tree's CTest sets `LITRYN_TEST_SIZE=reduced` for every test; other trees leave it unset
and run every test at full size. The capacity and stress tests that read it run fewer repetitions
and a smaller corpus there, chosen to reach every line and branch of `src/`, `app/` and `cli/` that
their full size reaches (measured with gcov line and branch coverage of both sizes); every boundary and
overflow case keeps its full magnitude, and allocation-failure sweeps still fail every attempt. A
change to such a test, or to what its corpus reaches, repeats that comparison. They are
`flow_capacity` (the evaluations it names, the long article three times over), `wrap_capacity` (it
leaves out the compiles it names), `session_text_edits` (the cases of the sources it lists, and so
every relation it checks), `session_text_edits_large` (the cases it lists, in two halves that are separate tests),
`session_text_edit_histories` (the third history stops at 130 steps), the paragraph optimizer's
capacity shards over unequal measures (one round and one kind of the second) and under a hyphenate
zone (the cases it lists), `incremental` (the randomized trials it lists; block reuse over 256 KiB
in place of 2 MiB), `syntax_revision` (patterns of 256 groups grow to 101 copies in place of
1001) and `publication_burst_capacity` (100 pages in place of 400, as `publication_locality.*` has).
SHA-256 (`src/resource_digest.c`), which digests every font, image and pack a compile loads, is
compiled optimized in a sanitizer tree and stays instrumented. At these sizes the lane takes 36 minutes at `-j5`, its
longest test 5.

### Stack

Every native test program runs in the stack of the smallest supported host. Windows gives a
program's main thread 1 MiB, and the CLI and the native editor worker run there; Linux and macOS give
8 MiB and the Wasm worker has 2 MiB (`-sSTACK_SIZE`). CMake's test launcher (`tests/stack_limit.c`)
lowers the soft stack limit to `LITRYN_TEST_STACK` before each test whose command is a target:
1 MiB in an optimized tree, 4 MiB in a Debug or sanitizer tree, whose frames are larger and are not
shipped (0 runs tests in the shell's stack). A sanitizer tree inlines nothing in a test program:
each local there has a place of its own in its frame, and one running its cases in turn would hold
those of all at once. `litryn.test_stack_fits` and `litryn.test_stack_overflows` prove the limit is
in force: half of it fits and one and a half times it overflows.

A frame has a budget, enforced by the compiler in the optimized builds the engine ships as: 32 KiB
for production code (`-Wframe-larger-than`, and GCC's `-Wstack-usage`), 512 KiB for a test
program's fixtures. With link-time optimization (the Wasm engine, and native Clang programs
linked by LLD or a GNU linker) code is generated at the link, so the link reports such a frame and
its warnings are errors. A report too large for a frame lives in its owner or on the heap.
`litryn.frame_budget` compiles a 64 KiB frame with the core library's options and requires the
compiler to refuse it.

Recursion is bounded by nesting limits, each documented beside its definition. At each limit's
deepest admitted level a whole compile runs in the test stack, and one level deeper is a located
refusal (`litryn.stack_*`, in the editor profile, whose CLI has `litryn compile`). The smallest stack each compile needs, found by lowering `ulimit -s`;
for Wasm, the bytes a Release compile under Node touches of its 2 MiB (the module's own stack: the
JavaScript engine keeps call frames and plain locals on another):

| Nesting | Deepest admitted | Release (GCC) | Debug, ASan (Clang) | Wasm |
| --- | --- | --- | --- | --- |
| Inline commands (the parser's depth) | 61 | 271 KiB | 503 KiB | 565 KiB |
| Lists | 8 | 159 KiB | 455 KiB | 164 KiB |
| Groups | 15 | 135 KiB | 327 KiB | 165 KiB |
| Maths | 48 | 207 KiB | 599 KiB | 137 KiB |
| SVG elements | 64 | 167 KiB | 327 KiB | 74 KiB |

A PDF value nested 32 deep reads in about 70 KiB (`litryn.pdf`), and a Lua value is spelled at most
16 levels deep in a few KiB. Typing inside the 61st inline level prepares, edits and prepares again
in 415 KiB, 628 KiB of the Wasm stack (`litryn.native_deep_edit`), and every bundled example compiles in 176 KiB. A parser
nesting level costs about 4 KiB. A change that grows a recursive frame or a limit repeats these
measurements.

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
