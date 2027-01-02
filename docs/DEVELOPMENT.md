# Development

Read [STATUS](STATUS.md), the affected contract and tests before editing.
[EDITOR_GUIDE](EDITOR_GUIDE.md#start-the-editor) owns editor launch;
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
| `sanitizer` | Native stack and the pinned PNG provider with Clang ASan/UBSan |
| `*-library` | Narrow callable layout/provider archives listed in Profiles.cmake |

`LITRYN_BUILD_EDITOR` builds the private live/application session services and
editor host; it requires `LITRYN_BUILD_PARAGRAPH_OPTIMIZER=ON` (configure refuses
otherwise) because paragraph-wide optimization is the only line breaking. `LITRYN_BUILD_NATIVE_PUBLICATION` builds the native publication stack behind `litryn compile`.

The editor and product build is Clang: a native Clang Release build of the programs alone
(`CC=clang CXX=clang++`, `LITRYN_BUILD_TESTS=OFF`, no benchmarks, `llvm-ar` installed; Apple Clang
on macOS) links with ThinLTO. Against the GCC build its CLI's cold compiles took 8 to 10 % and its
worker's typing 3 % less CPU, and against Clang without ThinLTO 4 to 6 %
([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#native-builds)). The link keeps a ThinLTO cache in the
build tree, so a change to one file relinks in seconds unless much of the engine imports it.
Configure says whether it took ThinLTO; `LITRYN_NATIVE_LTO=OFF` turns it off. GCC remains a
supported build, gated in CI, and links without link-time optimization, as does every build with
tests; the `product` CI lane builds the ThinLTO programs and requires every bundled example they
typeset to be byte-identical to the GCC test tree's. Emscripten Release builds use full link-time
optimization (`LITRYN_WASM_LTO`).

Linux, macOS and Windows build the native and editor profiles. Windows builds with MinGW-w64 Clang
on the Universal CRT ([llvm-mingw](https://github.com/mstorsjo/llvm-mingw), the `windows` CI lane's
pinned release, with its `bin` on PATH and `CC=clang CXX=clang++`): the same strict warnings, the
same offline configure, programs that need no DLL beyond Windows' own, and ThinLTO for the programs
alone. LuaJIT is admitted on Linux x86-64 only, so macOS, Windows and aarch64 select
`LITRYN_LUA_PROVIDER=lua51`; configure refuses LuaJIT there. MSVC's own compiler is not a supported
build.

### Platform layer

The engine makes no operating-system call. The programs (`litryn`, the editor's worker and their
application layer in `app/`) make theirs through one private layer, `app/platform.h`: file status
with the system's whole modification-time precision and a file's identity, reading a file whole,
replacing one through a flushed temporary beside it, directories, waiting for a change, standard
streams and arguments, the worker's input wait, the tests' shell, the optional `pdftoppm`
viewer for a page of a checked proof, the thread CPU clock and the
memory available. `app/platform_posix.c` serves Linux, macOS and Emscripten,
`app/platform_windows.c` Windows (wide paths converted from and to UTF-8 there and nowhere else;
times in 100 ns; change notifications for `--watch`), and `app/platform.c` what both share. CMake
compiles the one side for the target. A path the language names is relative, `/`-separated and
admits neither `\` nor `:`, so it reaches the same file on every system.

### The programs' files

`litryn` and the editor's worker read the release's fonts and hyphenation packs, and `litryn new`
the starters, where no option or argument names others. One function finds them
(`app/program_files.h`): each folder in `litryn-data` beside the program, a link to the program
followed, else where the build has it, in its checkout and the font bundle's folder. The build puts
`litryn-data` there (`cmake/ProgramData.cmake`), each file a link to its original or a copy: `fonts`,
`hyphenation` with the packs' sources and licences, `starters`, and `font-bundle` where
`tools/font_catalogue.py fetch` had been run. The program copied with that folder runs anywhere, with
no checkout and no build tree (`litryn.program_files`, with the build's paths in the copy made to lead
nowhere). The browser's engine is told its folders and fetches each file on its first use.

Every compiler builds every target, upstream libraries, LuaJIT and the Wasm inspection bridge
included, with `-ffp-contract=off`: a multiply and an add are rounded each on its own, never fused.
Output is then the same bytes whatever the compiler or target. Clang fuses within an expression by
default and GCC across expressions in its GNU modes, so on a target with fused multiply-add (aarch64,
Apple silicon) GCC and Clang wrote different pixels into three examples' raster effects; with it
off they and x86-64 agree. It costs nothing measurable: on aarch64 Clang's ThinLTO programs took
0.3 to 0.9 % less CPU for the cold compiles and typing of [Native builds](EDITOR_PERFORMANCE.md#native-builds)
and GCC's 0.3 to 0.6 % more, each within its rounds' noise, and on x86-64 GCC's code executes the
same instructions. The arm64 CI lane builds the CLI with both and requires every bundled example
byte-identical.

Root CMake composes options/warnings, providers, engine targets, host tools,
EditorHost, TextDisplay, native hosts, tests and benchmarks. Upstream settings stay
isolated. `Warnings.cmake` applies strict C17 warnings and warnings-as-errors to
project targets; there are no source-local Clang demotions. In optimized builds it also holds
each production frame to 32 KiB and each test program's to 512 KiB ([VALIDATION](VALIDATION.md#stack)).
Upstream libraries do not inherit project warning flags. Sanitizer instrumentation and link requirements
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
| `src/source*`, lexer, parser, syntax, `planned_revision.*` | Exact byte authority, lossless recovery, incremental evidence, what planned edits make before they commit; [EDITING](EDITING.md#source-and-journal), [FRONTEND](FRONTEND.md) |
| `src/line_index.*` | Lines of a text: the line and column of a byte that every message to a person gives, and the index a language server keeps with an open text to find them without reading it again |
| `src/authored*`, `edit_format*`, `edit_general*` | Typed authored storage and lowering, typing, formatting and the [general edit](EDITING.md#the-general-edit), including first words at an empty paragraph. [FRONTEND](FRONTEND.md#authored-model-and-storage), [EDITING](EDITING.md#the-edit-contract) |
| `src/command*`, `lua*`, `content*`, `document*` | Declared commands, explicit evaluation, generated Content, realization; [SCRIPTING](SCRIPTING.md) |
| `src/chunk_driver.*`, `blocks.*`, `edit_map.*` | The one incremental driver: a stage's output as chunks known by their authored nodes, each with its counts, prefix value, named reads and optionally a held record and its id, the bases derived; the walk that makes again only the chunks whose declared inputs changed, backdates a made chunk equal to one it replaced and, under verify, makes every taken chunk again, staged and committed whole; the sequence equality verify compares. Realization and the evaluated view run on it; the persistent sequence and the edit map serve the stages after them; [PUBLISHING](PUBLISHING.md#realization-by-chunk) |
| typography, typesetting, line/paragraph modules | Native quantities, shaping, selection/reconstruction and bounded layout; [TEXT_COMPOSITION](TEXT_COMPOSITION.md), [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md) |
| page/display/inspection/native-edit modules | Page coordinates, paint and publication-bound native queries; [OUTPUT](OUTPUT.md) |
| `app/editor_session.*`, `live_session.*`, `frame_fit.*` | One journal, staging/commit cleanup, replay and derived-state ownership; [EDITOR_APP](EDITOR_APP.md). The session's commands and answers are in its parts, sharing `editor_session_internal.h`: `editor_session_publishing.c` (the publishing record), `_objects.c` (object commands), `_styles.c` (style and composition commands), `_queries.c` (read-only answers), `_language.c` (the language service over the session's own text) and `_library.c` (library, facts and proofs). The live session's formatting and paragraph styles applied to a selection are in `live_session_format.c`, what the paragraphs it reaches are set in and what is written round them in `live_session_paragraphs.c`, the formats of text typed at a caret in `live_session_typing.c`, text trials and Undo boundaries in `live_session_inputs.c`, the nodes an edit states to the next evaluation in `live_session_local.c`, the files read and problems marked in `live_session_composed.c`, object readings and placement in `live_session_objects.c`, the graph's use of Lua answers in `live_session_results.c`, a reveal's stop found by its source position in `live_session_reveal.c`, what a key comes to past its text's edge in `live_session_keys.c`, the paragraphs it joins there in `live_session_joins.c` and the stop a deletion leaves its caret at in `live_session_landing.c`, sharing `live_session_internal.h` |
| `app/native_presentation.*`, `native_column_paint.c`, `native_publication.*`, `native_scene*`, `evaluated_html.*`, `evaluated_preview.*`, `native_*.js` | Native capture, bounded whole-publication production, combined queries/paint and publication serialization; the preview page's scripts and style. The publication's parts share `native_publication_internal.h`: `native_publication.c` (lifetime, limits, story evaluation and capture, the scene and its answers), `_geometry.c` (what a story's layout reads of its pages, in its result's key), `native_story_store.c` (what each composition leaves of its stories and the next sets out from), `native_copies.c` (which result each page shows of its repeated texts), `native_pages.c` (one part of the output for each page, taken from the last publication by its name), `page_paint.c` (each page's paint and the body they make), `page_packet.c` (each page's units of the packet), `_flow.c` (flow sizing, anchors, page marks and flow reports) and `_output.c` (retention, output reuse, serialization and its cold check) |
| `app/editor_worker.c`, `editor_response.c` | Process framing and response encoding; `protocol/editor_app.json` owns named fields, and its content hash is the wire version ([EDITOR_APP](EDITOR_APP.md#protocol)) |
| `protocol/problems.txt`, `src/problem_text.*`, `apps/editor/messages/` | The one catalogue of every text a person reads, in two sections: problems (each problem, hint and warning, by wire code) and the editor's messages (by key). `tools/catalogue.py` writes `src/problem_text.c`, `apps/editor/src/problem_text.ts` (with `problem_kept.ts`, the texts the editor says without fetching), `apps/editor/src/messages/catalogue.ts` and the options each command takes, which Edit Style reads (`apps/editor/src/edits/command_options.ts`); its `--check` (run by `tools/validate.py modules`) refuses a stale table, a code an enum declares without a text or a text no enum declares, a repeated key or text, an internal term, an unused message key and a message written outside the catalogue |
| `app/publication_compile.*`, `publication_unset.*`, `preview_policy.*`, `native_policy.*`, `font_catalogue*` | The one complete-publication route: graph, flow sizing, resolution, production, preflight and proof, and what stands in for text that layout fails at; called by the session and the command, with the evaluation and native policies and the font catalogue that both share |
| `src/command_names.*`, `src/value_matrix.*`, `src/value_matrix_rows.h` | The language's vocabulary: every built-in command, with its subject, where it may stand and what its body may hold, and every option, with what it takes and is when left out; each with the one line a reader sees. Problems' notes, the language service and the editor's tables read it. `litryn.value_matrix` tries every option against the program and writes [VALUE_MATRIX](VALUE_MATRIX.md) and [LANGUAGE](LANGUAGE.md)'s option tables from them; `litryn.language_service` tries every command in every body |
| `src/json.*` | The one writer of JSON text: the worker's JSON answers, a list of commands, `litryn compile --json`, the language server's messages; what it writes is UTF-8 whatever the bytes. Its reader, for the messages the server gets, keeps a string's bytes as they came |
| `app/document_problems.*`, `composed_problems.*` | The one list of what is wrong with a document, in the order it is told in. The first find what needs no page and no Lua: what a file's syntax and lowering located, moved and read again where an edit was made; the graph's problems and warnings, its index's, and what evaluating each text finds. The second find what setting the pages adds. The session, `litryn compile`, `litryn lsp` and a text tried before it is offered read their lists here |
| `app/story_inputs.*` | What the evaluation of one of a document's texts reads, as a key of its own and the inputs all texts share: whether an evaluation stands, and what the next one takes of it. The publication keeps its stories' evaluations by it ([PUBLISHING](PUBLISHING.md#selected-story-paint-production)), and `litryn lsp` its document's |
| `app/problems_told.*` | What an editor's replies tell of that list: what changed since the one before, among problems that the edits between have moved |
| `app/problem_words.*` | What a problem says: its note, which is what an option takes or which commands take an option, for the editor too; and to a reader with no words of its own its text with the close name or that note, and why a document has no graph or a text was not evaluated; `litryn compile` prints it, the language server sends it |
| `app/language_service.*`, `language_syntax.*`, `language_outline.c`, `language_complete.c`, `language_help.c`, `language_define.c`, `language_fix.c`, with `language_place.*`, `language_names.*`, `language_meaning.*`, `language_offers.*`, `language_find.*` | The language service: a request of the Language Server Protocol about one text, answered from the trees its owner keeps of it: its outline, what can be written at a caret, what stands there, where a name is declared, what mends a problem. It keeps no state, reads no file and has no process, so whoever holds a text can ask it. The last five are what the answers at a caret share: where it stands, what the document declares (words alone, no places, so a list made before an edit still serves), what a name there is, what can be written there, among which a name that is none has its closest looked for (`src/close_name.h`), and where a name is declared. A fix is planned by what writes the same change for the editor (`src/authored_edit.h`, `src/source_change.h`) |
| `cli/main.c`, `compile_command.c`, `new_command.c`, `watch.c`, `project_files.*`, `project_reader.*`, `host_publication.*`, `compatibility.*`, `source_excerpt.*`, `starter_catalogue.h`; `lex_dump.c`, `parse_dump.c` | The `litryn` executable and the syntax dumps, and nothing else in `cli/`: a file goes there only when the command alone uses it. `litryn compile` is the standalone publisher, with no session, journal, lease or browser, calling the application layer in `app/` for the shared route; a core build keeps `--version` and refuses compile |
| `cli/lookup.*`, `mcp.*`, `document_tools.*`, `document_review.c`, `review_pages.c`, `compile_trial.h` | [Document tools](PUBLISHING_SDK.md#document-tools) use the language service's help and outline, `source_trial` and the standalone compiler. The CLI owns the open file, proposal and temporary proof |
| `cli/language_server.*`, `language_workspace.*`, `language_project.*`, `language_evaluations.*`, `language_notes.*`, `language_files.*`, `language_document.*` | `litryn lsp` ([Language server](PUBLISHING_SDK.md#language-server)): the messages, and the work between them; which document each open file is part of; one document, its files open or on disk, and its graph, made from the last one; its texts, each evaluated from what its last evaluation left unless that stands; what a look at the places of its problems gave, kept until an edit has the syntax there read again or a name changes; the files; one open text, its trees kept by its edits. That work's allocator refuses once a message waits, so every step of it leaves a state to take it again from |
| `editors/vscode` | VS Code's extension: it starts `litryn lsp` and gives VS Code the language's brackets, words, comments and, coloured by `litryn.tmLanguage.json`, its commands, options, strings and numbers. It has a lock file of its own and no part in the offline configure and build; `npm run build` there writes `litryn.vsix` ([VALIDATION](VALIDATION.md#vs-codes-extension) tests it) |
| `app/platform.h`, `platform.c`, `platform_posix.c`, `platform_windows.c` | The programs' one view of the operating system ([Platform layer](#platform-layer)); nothing else in `app/` or `cli/` calls the system |
| `app/program_files.h`, `program_files.c` | Where the programs' fonts, packs and starters are ([The programs' files](#the-programs-files)) |
| `app/inspection_wasm.c`, `inspection_abi.h` | Complete native inspection reader; no source mutation |
| `apps/editor/host`, `tools/editor.mjs` | Native command transport, artifact serving, writer lease |

Public headers are under `include/litryn`; other headers are private even when
functions are link-visible. A private function only its own file calls is `static`; one only tests
call is an oracle or a test hook, its declaration's comment opening with `Oracle:` or `Test hook:`
([VALIDATION](VALIDATION.md#commands), `validate.py dead`). Core needs no optional runtime or shaper. Native input
geometry must come from native owners, not browser approximation.

A live session's font sets live as long as the session: none is freed before it ends. The plan
stores, the session's reuse fonts and the story result key compare a font set by its address on
that basis alone; a change that frees a font set sooner first gives them its identity
(`font_identities`) to compare instead.

## File sizes

A file is split along its responsibilities before it outgrows reading: no C, JavaScript or
TypeScript file may pass 6,000 lines, or 10,000 for a test file under `tests/`. Generated tables
are exempt. A split moves code only: no behaviour changes, the example PDFs stay byte-identical,
private interfaces stay private, a hot `static` function stays in its caller's file, and the new
files' exact include lists are `validate.py modules`'s. A file already past its ceiling is listed in
[`tools/file-size-baseline.json`](../tools/file-size-baseline.json) with the lines it may reach
until its split, about 1,000 above its length when listed. An entry only falls: `validate.py
modules` refuses a file past its ceiling with no entry or past its entry, an entry more than 2,000
lines above its file, and an entry for a file back under its ceiling, so a split file never grows
back. The editor's own modules keep their stricter rules ([EDITOR_APP](EDITOR_APP.md#enforcement)).

## Browser owners

`main.ts` creates the root (the store, the events, the command registry and its keymap, the
host elements), then the core services with their typed dependencies on one another
(`root/services.ts`), and hands the owners outside components (`ui.ts`, `publishing.ts`,
`dependencies.ts` and their panels) a live view of them (`editor_ports.ts`) ([EDITOR_APP](EDITOR_APP.md#workspace-rebuild)).

| Controller | Owned transition |
| --- | --- |
| `transport.ts`, `deadline.ts` | Requests, replay and connection outcomes. The transport and publication readers share deadline handling. |
| `core/session.ts` (with `session_state.ts`, `session_adopt.ts`, `session_queue.ts`, `session_completion.ts`, `session_command.ts`, `session_given.ts`, `session_queries.ts`, `session_publishing.ts`), `core/source_queue.ts`, `core/session_phase.ts` | The session service: current document, adoption, mutation queue, commands and their order, queries and source barriers |
| `core/source.ts` (with `source_projection.ts`, `source_state.ts`, `source_held.ts`, `source_composition.ts`, `source_problems.ts`, `source_syntax.ts`) | The source projection service: the CodeMirror view, selection and source composition |
| `core/publication.ts` (with `publication_state.ts`, `publication_frame.ts`, `publication_install.ts`), `publication.ts` (with `section_units.ts`, `section_ranges.ts`, `section_head.ts` and `sha256.ts`), `core/render_schedule.ts` | The publication service: preparation, identity checks, adoption, cancellation; explicit layout scheduling |
| `core/visual_input.ts` (with `visual_input_state.ts`, `visual_continue.ts`, `visual_pending.ts`, `visual_turns.ts`, `visual_submit.ts`, `visual_frame.ts`, `visual_formats.ts`), `core/visual_continuation.ts` | The visual input service: current native input authority, bounded accepted continuations, commands among the keys, the input the page hands over while an edit lands, the page's bridge back to the editor and the selection's format states |
| `core/recovery.ts` (with `recovery_records.ts`, `recovery_store.ts`), `ui/shell/recovery_item.ts`, `ui/dialogs/recovery_panel.ts` | The local recovery service: opt-in acknowledged-byte checkpoints, atomic storage ownership and explicit untrusted Restore; its status bar item opens its panel, which lists the kept copies and loads when first opened |
| `core/files.ts` (with `files_document.ts`, `files_save.ts`, `files_open.ts`) | The files service: Open/New, export snapshots, completed-save acknowledgement, renaming and the recovery bundle |
| `ui.ts` | Controls and feedback; query status cannot erase action refusals |

An edit captures its intention, passes the owning barrier, receives a single native
command identity, commits source atomically, updates the source projection, then
adopts a current publication. Rendering failure is independent of source commitment.
No controller may resurrect stale paint as interaction authority.

## No artificial limits

Litryn handles very large documents. A fixed ceiling on document size, pages, stories, frames,
source bytes, output bytes or memory never refuses a legitimate document; the only memory limit is
the platform's own, met by a clean refusal when an allocation really fails, with failed builds
unobservable. Budgets stay, measured and reported, as indicators of inefficiency to
fix, never as refusals. Limits that protect correctness stay: representation widths (where one
blocks a large document the representation widens) and bounds that stop malformed or hostile input
from looping or allocating without end, scaled to the input rather than fixed. Every fixed-size
table indexed by a document count is storage sized to the document. A list a record would carry
inline (a paragraph's tab stops, a line's dash, a gradient's stops) is held once in a table of its
owner's and named by a handle: records copy and compare the handle, and equal lists share one
(`src/tab_table.h`, `src/stop_table.h`). A name a record would carry inline (an id, a style's or
a kind's) is held whole, however long, in text of its owner's that never moves, and the record
points to it; a record copied into another owner holds its names again there
(`src/held_text.h`). Where records compare names, as the publishing graph's do, the owner holds
each name once, so equal names are one pointer (`litryn_held_names`). A name spelled only while
its reader reads it (a qualified name, a key being built) is spelled whole in a `litryn_spelling`,
inline while short and allocated past that.
Memory efficiency remains a goal of its own: the best footprint, not a number under a line.

Bounds that stay, so this is not reopened: nesting depth; one query's visits and candidates;
the format bounds of an untrusted image (a deflate stream makes at most 1032 bytes of each, a
PNG's rows are as many and as long as its header says), though not its pixels, sides or decode
memory, which have no fixed ceiling; the bounds on one evaluated call (instructions, VM memory, payloads),
which belong to evaluation trust; fixed-width record fields (a diagnostic, a language tag); and
the four-byte frame length of the private wire; and the 4 GiB a 32-bit WebAssembly memory can
address, a platform width rather than a target.

## Extending the system

Choose a current consumer before adding syntax or services. Parsing a future form
is not a product feature. Keep the commands a document declares distinct from native
built-ins. Add a positive witness through the actual consumer and explicit invalid
input/refusal tests. New user-facing behavior needs an editor route, a bundled
example and a short manual walkthrough.

Use the smallest owning validation label while editing; run the applicable final
matrix once the implementation stabilizes. Keep full/reference algorithms independent
from optimized paths. Remove an obsolete consumer through implementation, interfaces,
build options, fixtures and documentation; Git history is the archive.
