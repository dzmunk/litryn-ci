# Litryn Editor development launch

For optional server-owned native sessions, see the [hosting scripts README](../tools/hosting/README.md).

The editor starts with one empty paginate on its first page, ready to type;
**File → New…** opens another one (`examples/starters/blank.litryn`) or copies another
[starter file](#starter-files-fit-and-extend). Text
continues onto generated pages, and the document's authored
composer is used during editing and proof output; there is no separate
final-layout step. The [canvas walkthrough](#canvas-walkthrough) and the
[continuous pages walkthrough](#continuous-pages-walkthrough) are the ordinary
journeys; [AUTHORING](AUTHORING.md) is the language contract. The
[responsiveness recipe and baseline](EDITOR_PERFORMANCE.md) compare local native
and browser-owned editing with separate acknowledgement, adoption and caret endpoints.

Before bootstrap/build, inspect all selected prerequisites without creating outputs:

```sh
python3 -B tools/validate.py prerequisites editor-app --suite unit
# Include both ordinary browser lanes (no browser or IBus connection is started):
python3 -B tools/validate.py prerequisites editor-app --suite full --json
```

Exit 1 lists missing, mismatched or unverified requirements; exit 2 rejects invalid
options. Missing packages/SDK PATH entries are setup work, not missing build
artifacts. Firefox's live IBus connection is deliberately unverified by this
read-only check. See [VALIDATION](VALIDATION.md#check-prerequisites-without-building)
for selection, metadata and no-write boundaries. This does not replace acceptance.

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

Launch the matching build. Startup prints the native binary and inspection hashes,
linked build profile/compiler/provider selections, and Node packaging/runtime versions.
Older binaries without a build sidecar report native configuration as unknown; a
sidecar for a different binary is rejected during packaging:

```sh
node tools/editor.mjs --evaluate \
  --worker ./build-editor-local/native/litryn_editor_worker \
  --editor-assets ./build-editor-local/app \
  --inspection-assets ./build-editor-local/inspection \
   \
  --font-regular tests/fonts/tinos/Tinos-Regular.ttf \
  --font-bold tests/fonts/tinos/Tinos-Bold.ttf \
  --font-italic tests/fonts/tinos/Tinos-Italic.ttf \
  --font-bold-italic tests/fonts/tinos/Tinos-BoldItalic.ttf
```

The page canvas shows the starter document. Type on the page; the Source view shows
the exact bytes. **Examples…** lists the bundled documents; choosing one from the
gallery enables evaluation of its visible registrations, while a file opened with
**Open…** starts untrusted.

## Standalone compile

Each `\use` resolves inside the input's directory, or `--library-root DIR`, one path component
at a time, refusing `..` and every symbolic link. A `.litryn-project` INPUT carries its own
closure and needs no `--font-dir`. See [libraries](LANGUAGE.md#project-local-libraries).

`litryn compile` composes one document and writes its final output with the same
native route as the editor. It needs no browser, session, assets or Node:

```sh
cmake --build build-editor-local/native -j4 --target litryn
build-editor-local/native/litryn compile examples/continuation.litryn \
  -o /tmp/continuation.pdf --font-dir tests/fonts/tinos --evaluate
build-editor-local/native/litryn compile examples/field-notes.litryn \
  -o /tmp/field-notes.ltf --font-dir tests/fonts/tinos --evaluate
```

Stderr reports the effective profile, such as
`family=Tinos baseline=12pt language=en-US evaluate=on page=432x648pt composer=paragraph pages=5`.
`--json` prints the same report, digests and located diagnostics on stdout. To see a
refusal, compile any document that fills a frame: its story is reported at
`file:line:column` as overset and nothing is written.

- `--format pdf|svg|facts` defaults from the `.pdf`, `.svg` or `.ltf` output name. Facts
  are the canonical `layout.ltf` bytes; the editor and SDK produce identical bytes for
  the same source, fonts and resources. SVG holds one page, so a longer document refuses
  and asks for PDF.
- `--font-dir DIR` is required unless INPUT is a project, and names `Tinos-{Regular,Bold,Italic,BoldItalic}.ttf`.
  A document declaring any [`\font`](LANGUAGE.md#fonts) uses those faces alone and needs no
  `--font-dir`. System fonts are never discovered.
- `--evaluate` authorizes the document's Lua. Without it, a document containing Lua
  refuses; nothing in a document or project can grant it.
- `--check` composes and preflights without writing. `-o` may be omitted with it.
- An image's file is read from the project, the input's directory or `--library-root DIR`:
  `field-notes.litryn` names `resources/river.png` beside it. A `.litryn-project` INPUT carries
  its own closure and takes no `--font-dir` or `--library-root`.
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
| 6 | Work or capacity exhausted: search budget, page-number width, evaluation limits |
| 7 | Blocking preflight: overset, unplaced or overfull story |
| 8 | No pages: the document places nothing, and PDF and SVG need a page |

Source Download remains a separate byte-preserving action in the editor. For batch
edits through the checked planners, use
[the SDK automation host](PUBLISHING_SDK.md#headless-checked-automation).

`--explain` adds why paragraphs moved, broke or oversetted and which records supplied
composition values. `--json` reports four identities: source language, layout profile, pinned
resources and exact build. Pass `--expect-language`, `--expect-layout`, `--expect-resources` or
`--expect-build` to compare: an unsupported language refuses with the source untouched, and any
other difference warns unless `--require-exact-proof` asks to refuse (exit 5).

The release is a tool setting, chosen as a LaTeX user chooses a compiler and never written in
the document (LANGUAGE_12 §7): `--release 2026.1` composes with that release's bundled data,
and `--json` reports it under `identities.release` (its default family's and maths face's
digests, its hyphenation patterns, shaping, line-breaking and Unicode data). This build carries
release 2026.1 only, its default when none is chosen, so choosing it changes no byte. Try:

1. `litryn compile examples/maths.litryn --font-dir tests/fonts/tinos --math-font
   tests/fonts/stix-two-math/STIXTwoMath-Regular.otf --release 2026.1 -o maths.pdf` writes the
   same bytes as without `--release`.
2. `--release 2025.4` refuses (exit 2), naming the release this build carries.
3. Pass another family's files as `--font-dir`, or another face as `--math-font`: with
   `--release 2026.1` compile refuses (exit 5) naming the file whose bytes are not the release's;
   without it they compose. A document's declared `\font` faces are its own, never the release's.

The editor composes with its build's release, whose files it bundles; a release chooser in the
editor and project settings waits for a build carrying a second release.

## Browser-owned engine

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
for missing assets. `/browser-service.js` must have root scope. Use an isolated
origin with the launcher's CSP; do not mix unrelated applications under that scope.
Deploy the complete matching package atomically. This command does not deploy it.

The browser session lives in memory for this tab, not in the static server.
Closing/reloading loses the live journal and any unpersisted edits. Opt-in
[local recovery](#recover-a-browser-owned-document) restores the last completed source checkpoint,
without history or trust. Cold offline launch is not implemented. A loaded session
can continue editing offline. Use the native
host when a persistent process session or `litryn compile` is required.
The browser owns native geometry compiled to Wasm; DOM text shaping is not an
editing substitute. Native LuaJIT extensions are rejected under the shared Lua 5.1
contract rather than changing output silently between the two runtimes.

## Session and files

For the native local host, open its printed private loopback URL in Chrome or
Firefox. Ctrl-C closes that in-memory session. For browser-owned execution, the
session lifetime is the tab as described above. Neither route watches or
automatically overwrites an input file.
The shell's About dialog identifies its exact asset-build commit, dirty state and
native worker hash. Build native/inspection assets before bundling the app; its
manifest binds those exact files. After rebuilding native code, rebuild app assets.
For nondefault build paths use `node apps/editor/build.mjs APP_OUT WORKER INSPECTION_DIR`.
Imported files start without evaluation consent; **Trust and run this document**
is explicit consent to the native evaluator for this open document only.

The source pane preserves unedited BOM and mixed line endings. Its status shows
the insertion line-ending policy. Save As writes the exact acknowledged source
through a user-selected browser handle; Firefox offers **Download source**, which
requests an exported copy and never claims a durable linked save.

Click **Untitled.litryn** in the header to name the document. Enter applies the
name, Escape cancels; `.litryn` is added if omitted. This changes the suggested
Save As/download filename and survives reconnecting to the running host. It does
not rename an existing file or add an Undo step.

**Find in source** (Ctrl/Cmd+F) keeps Split view open. Enter/Shift+Enter move through
matches; Match case and Whole word refine the search. Expand **Replace in source**
for replacement controls; Replace all is one shared Undo step. Escape closes Find.


## Typing, focus and empty frames

Use **File → New…** (the bundled `examples/starters/blank.litryn`), click anywhere
inside the page body and type `Hej med dig! Hvordan går det. Hej med alle dine ord?`.
In Source view, internal word separators should be ordinary spaces. A final space
is temporarily `\space{}` so it remains visible; typing the next word simplifies
that separator. Repeated and paragraph-edge spaces remain explicit.

Return to Document view and click to the right of or below the text: the nearest
admitted native position receives the caret. Type and check that Text properties
stays open. Click the document name: the caret stops advertising text focus, and a
publication finishing in the background must not steal focus back.
Delete the final character, press Backspace/Delete again and type: the empty
paragraph remains editable, and deleting past its boundary adds no Undo entry.

Draw an empty text frame with the frame tool, click into the main text, then click
inside the empty frame with the text tool and type. Authored text-frame outlines
remain visible in text mode, including empty frames; they are editor guides and do
not appear in export. With **Select objects**, select the frame and press Enter or
double-click it to enter text. Move it with the arrow
keys or drag its outline; the inspector and handles should remain visible while
the new publication loads. Read-only and ambiguous content still refuses editing.

**View → Generated source** offers Readable (the default) and Compact. With
Readable selected and `blank.litryn` open, draw a text frame or rectangle,
open Source and inspect the new indented record. Switch to Compact and draw another:
only the new declaration uses compact spelling. Undo/Redo restores each exact source
change. The choice is remembered in this browser when browser storage is available.
Opening or saving a document never reformats its existing source.

Document typography dropdowns and the story composer apply when selected. Grouped numeric/object edits keep a single Apply action. Selecting a shape shows its geometry and color; text typography appears for
text or a text frame. File/Edit/View menus dismiss when you click the canvas or
another control, choose an action, switch menus or press Escape.

## Manual walkthrough

1. Launch the matching build above and open its printed loopback URL in Chrome or Firefox.
2. Choose **Examples → Archive prose**. Type in Source, switch to Document and edit
   an admitted native text location. Undo and Redo operate on the shared source journal.
3. Open Typography, change an available setting and inspect the corresponding source.
   A refused action must leave a visible explanation and must not change history.
4. Download the source, then Open it. Imported documents require **Trust and run this
   document** before evaluation. Compare exported bytes, including untouched comments,
   BOM and line endings. New starts a new document and retires old feedback/authority.
5. Open the generated-command example. Generated material remains read-only unless
   the native engine proves a unique forwarded caller input; reveal its generating
   source when editing is refused.
6. Choose **Examples → Formatting** (`examples/editor-formatting.litryn`). Select a
   word in either pane and press **Strikethrough** or Ctrl/Cmd+Shift+X: the source
   gains `\strike{…}` and the native page draws a line through the word without
   moving any glyph. The wrapping struck sentence shows one stroke per line. Press the
   button again or Undo to remove it; Bold and Italic combine with it. The next paragraph
   shows the short forms `\underline{…}` and `\color((r: 160, g: 40, b: 20)){…}`: type
   inside either, and in Source change the colour's numbers to recolour it. The paragraph after
   keeps `\nobreak{10 mm}` on one line: narrow the page or type before it and the two stay
   together, while `6\nobreak{ }p.m.` is a non-breaking space. `12\space(thin)500` holds a
   thin space; change `thin` to `em`, `en`, `hair` or `figure` for another fixed width, or to
   `wide` and Problems says which kinds exist.

The bundled editor examples cover prose, typography, composition, hyphenation,
optical/spacing controls, native headings and generated-content authority, plus
continuous pages, threaded frames, styles and decorations. See
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md) for admitted settings and
[VALIDATION](VALIDATION.md) for automated journeys and manual platform qualifications.

### Recover a browser-owned document

In a browser-owned editor, expand **Local recovery** and select **Keep local recovery copies for this tab**. Edit and wait for **Recovery checkpoint
persisted locally**. This is not a file save. Reload, accept the unsaved-document
warning, open Local recovery, and choose **Restore** on the desired copy. Confirm
replacement if prompted and explicitly grant evaluation trust again. The restored
source has exact original bytes and a new empty Undo journal; subsequent edits and
Undo work normally. **Download recovery copy** exports the stored bytes without
claiming Saved; **Discard** removes only the selected observed checkpoint.

Copies belong to this browser profile and site origin, not your account. A new
loopback launcher port is a different origin; use downloaded copies across launches. Private
browsing, denied storage, eviction or clearing site data can remove them. Save a
file for durable ownership. Recovery does not restore drafts, full history or consent.

### Native headings

Choose **Examples → Native headings** (also bundled as `examples/headings.litryn`).
It has no Lua: `\heading(level: N){...}` is native. To make a heading, put the
source caret on an empty line (or at the end) and use **H1**, **H2** or **H3**, or
select one whole plain-text line first to wrap it. Lines containing commands,
braces or a leading comment are refused; edit those in source. To change a level,
put the source caret in its `\heading(level: N` header and press the desired H
button. Each change is one Undo step in the shared native journal. Edit the heading
body as source, or click its native text and type. Text on the heading's own line,
a blank body, a nested heading or multiple body paragraphs is refused; source
editing remains available to repair it. Wrapped headings may split at ordinary page
boundaries.

The example styles its headings with `for:` styles. `\style(for: \heading, italic: true)`
makes every heading italic and `\style(for: \heading(level: 2), font-size: 16pt)` sets the
size of level 2 alone; what they leave unset keeps the native look, so the headings stay
bold. Open **Styles**: the list shows them as **for \heading** and **for \heading(level: 2)**.
Choose the second, set its size to 20pt and apply: both level-2 headings change, the level-1
heading does not, and Undo restores the exact source. Change the H2 heading to H3 with the H
buttons and it leaves that style. Write `\style(for: \heading(level: 7), …)` and Problems
says a level is a whole number from 1 to 6.

A heading's own `style:` comes before both: `\heading(level: 3, style: aside){…}` greys the
last heading, which stays bold, italic and level-3 sized. To give the first heading that
style, put the source caret in its `\heading(intro, level: 1)` header, open **Styles**,
choose **aside** under Named style and press **Apply to heading or list at source caret**: the header
gains `style: aside`, one Undo step. Choose **Document defaults** and apply again to remove
it. `style: nosuch` is located in Problems as a name no style has.

With browser recovery enabled, wait for a completed checkpoint before reloading.
Restore keeps the exact heading source.

### Declared commands and source completion

Open **Declared commands** from Examples without trusting it. In Source, type a backslash on
a new line: `note`, `marked` and `inset` are offered, because a `\command` signature is read as data and no Lua has
run (`Ctrl+Space` reopens the list). Inside `\note(` the input names complete, and after
`kind: ` its choices do. Arrow keys choose, Enter or Tab accept, Escape dismisses. Trust the
document to render it: the second note writes its kind first, as the subject, and names its
size. The declaration is the only signature: add a value to its `\choice([...])` and that value
completes and binds, with no change to the Lua. Change `size: 11pt` to `size: length` and the
first note refuses, located at the call, because the size is now required. Each label shows its
note's size through `doc.show(size)`, a value as text. The third note's size names the shared value
`small`: change `\let(small: 9pt)` to `12pt` and that note's label and text follow, with no change
to the call or the Lua.

The last two paragraphs call `marked`, whose inputs are a colour and a list: `tone: color` is
required and `marks: [1pt, 3pt]` is a list default. `\marked(rust){…}` prints in the document's
CMYK `rust`: change its record in `\let` and both paragraphs follow. The first lists the default
marks, `1pt, 3pt`; the second names the document's list, `marks: rules`, so changing `rules: [0.5pt,
2pt]` changes its label. Write `\marked((r: 0, g: 90, b: 160)){…}` and that paragraph prints in the
RGB colour written out; write a CMYK record there instead and the call refuses, located, because a
colour other than RGB reaches Lua by its `\let` name. A command declared `returns: length` is
refused where it stands in text, before any Lua runs.

The page margin is `\paginate(note, margin: \inset(2))`: `inset` is declared `returns: length`,
so its call stands in an option, and its Lua (`12 * mm + steps * 3 * mm`) runs before the page is
laid out. Change the `2` to `4` and the margin widens to 24mm; change the Lua's `3` and it follows
too. Before you trust the document nothing runs: the page shows the margin as an inch, with warning
4010 ("needs trust") at the call, and Export waits; Trust runs the Lua and the margin becomes 18mm. Give the call `\inset(cols)` with `\let(cols: 2)` and
it reads the value; name a value that itself calls `inset` and the argument is refused, problem
3197, since Lua computes the margin before any layout exists (so does a length input given `2em`,
which needs a font size; `\inset(2em)` is a signature mismatch, `steps` being a number). Make
the Lua `return 'wide'` and the call refuses as the wrong kind (3037); `error('x')` stops it with
3199. The same document compiled with `litryn compile --evaluate` prints the same margin.

### Generated report: structure from data

**File → Examples… → Generated report** is one Lua table of findings and three calls. To see it before
trust, save its source and **File → Open…** that file: the page shows each call as a **Needs
trust** block holding its source, the Outline lists only the two authored headings, and in Source a backslash offers
`section`, then `key:` and its three values, with nothing run.

1. Trust it. The Outline now lists 1, 1.1, Figure 1, 1.2 and so on, Table 1, then 2, in logical
   order, generated entries beside the authored ones. Reveal on a generated one goes to its call;
   it offers no rename.
2. The sentence under the first heading reads "section 1.1, with Figure 1": authored references to
   generated labels. Each section's closing line refers forward to the next.
3. Click into the comment under a generated heading and type: it lands in the call's own braces, and
   Undo restores the bytes. The generated heading, list items, source line and caption take no caret.
4. In Source, swap two `\section` calls. Every number, reference and outline line follows. Undo.
5. Change `key:reach` to `key:"reach"`, or to `key:pier`: the signature refuses before the callback.
6. `\section` declares `returns: blocks`, because it makes headings and figures. Move a call into the
   middle of a sentence: Problems says it stands on its own lines, before any Lua runs. Delete
   `returns: blocks` from its declaration instead: the call is refused once it runs, because an inline
   command's result may hold no heading, list, figure or `\block`. Undo restores both.
7. After the third section, Table 1, "The findings, one row each.", is `\summary`: `doc.table`,
   `doc.row` and `doc.cell` build it from the same Lua data, its widths `18 * mm, doc.fr(2),
   doc.fr(1)` and its header row in the `summary-head` style. The Outline lists it beside the
   figures, and the first sentence's `\ref(summary)` names it. Its cells take no caret; its first
   column holds `\ref`s to the generated sections, so swapping two `\section` calls (step 4) renumbers
   that column too. Undo.
8. Each section's closing line starts with a bold "Source", `doc.strong{'Source'}`, a list
   taken as its body, its letters spaced by `doc.format{caps = 'small', tracking = 0.05 * em, …}`
   as `\format(caps: small, tracking: 0.05em)` spaces them (change `0.05` to `0.2` and they spread;
   Undo), then a thin space, `doc.space('thin')`, and the finding's key set as `\verb` sets code,
   `doc.verb(key)`, in the document's CMYK `river` colour named by `doc.color{color = 'river', …}`
   (Export PDF prints it as that ink), and its link text is `doc.underline{doc.nobreak{'the survey'}}`, kept on one
   line. The notes, lettered (a), (b) by `doc.list`'s `numbering = '({n:a})'` as `\list` letters
   them, come from `for i, note in ipairs(found.notes)`; change it to `'roman'` and they read i.,
   ii. Undo. In `\summary`, replace `for i = 1, #order do` and
   the `key`/`found` lines with `local i = 0` and `for key, found in pairs(findings) do i = i +
   1`: Table 1's rows come in sorted key order, bars, quay, reach, on every run and machine. The
   exact maths functions (`math.floor`, `math.max`, ...) are there too; `math.sin` is not, since
   its last digit differs between machines. Undo.
9. The third section's closing line ends "Mean depth d̄ = 2.4", inline maths made by
   `doc.math('\\bar{d} = ' .. found.depth)` as `\(\bar{d} = 2.4\)` would be. Under Table 1,
   equation (1) is `doc.equation{…, id = 'mean-depth', numbering = 'arabic'}`, and the first
   sentence's `\ref(mean-depth)` reads (1). Add `\equation(first, numbering: arabic){a = b}`
   above `\section(key:reach)`: it becomes (1), the generated one (2), and the reference follows.
   In the findings, change quay's `depth = '2.4'` to `depth = '2.4 {'`: `\section(key:quay)` is
   refused, its maths having an unclosed group, as the same notation in `\( … \)` is. Undo both.

```sh
litryn compile examples/generated-report.litryn --font-dir tests/fonts/tinos --evaluate \
    --math-font tests/fonts/stix-two-math/STIXTwoMath-Regular.otf -o report.pdf
```

`tests/acceptance_documents.mjs` compares that PDF byte for byte with the same page written out by
hand with no Lua.

### House style: a shared library

`examples/house-style` holds two documents using one library file.

1. **File → Examples… → House style: report**. The article takes its body style and a
   labelled note from `styles/house.litryn` through the qualifier `house`.
2. **File → Dependencies…** lists `house`, its path, status **Ready**, **Writable project
   source**, the file's sha256, styles and commands, and that it contains Lua.
3. **Edit**, change `font-size: 11pt` in `body` to `13pt`, **Apply to this library**. The page
   recomposes. **Source** and **Edit → Undo** are untouched: library edits have their own scope,
   with **Undo library change** in this panel, and live in this tab until you choose **Download**
   or **File → Download project**. Bytes the text box cannot keep exactly (CR, NUL, BOM,
   malformed UTF-8) refuse to open in it: edit such a file elsewhere and use **Replace from
   file…**. **File → Open…** also opens a library file as its own document for full source
   editing and exact export; that session does not feed dependents until you supply the result.
4. The library declares values as well as styles: `rust`, a CMYK colour, `rule`, a line in it,
   `edition`, a string, and `masthead`, a record. The report reads them qualified: the kicker
   line is `\house.edition` in `house.kicker` (small capitals, tracked, coloured and underlined
   by the rule, all from the library), and the heading's colour and space after are
   `house.masthead.ink` and `house.masthead.gap`. **Edit** the library again, change
   `"Autumn edition"` to `"Winter issue"` and `m: 60%` in `rust` to `m: 30%`, **Apply to this
   library**: the kicker's text and every rust colour change in both documents, the document's
   source untouched; **Undo library change** restores them. The library's command `tally` adds
   up a list; the report's last line passes it the library's list, `\house.tally(counts:
   house.circulation)`, read in the report as any argument is, and reads *160 copies*. Change `[120, 40]` in the library to `[120, 60]` and apply: the line
   reads *180 copies*.
   "From sea to rust:" is the library's style `banner`, `color: tide`, where `tide` is the
   library's own `\linear-gradient([sea, rust], angle: 0deg)`: the words take their part of it
   across the frame, exactly as the same style written in the report would. "flag" is the
   library's Lua command `\house.flag`, `doc.color({color = 'tide', body = …})`: Lua names the
   gradient as it names a colour. **Edit** the library, change `angle: 0deg` to `angle: 90deg` and
   **Apply to this library**: both run from sea at the top to rust at the bottom. A Lua
   `doc.format` takes `overprint = 'fill'` as source's word too, and `text_stroke` as source's
   `text-stroke:`: "outline" is `\house.outline`, `doc.format({text_stroke = 'pen', body = …})`,
   its glyphs stroked by the library's line `pen`. **Edit** the library, change `width: 0.4pt` in
   `pen` to `width: 1.5pt` and **Apply to this library**: the word's outline thickens.
5. In **Source**, type `\house.` to complete the declared commands, with nothing executed and
   no trust needed. Change `\house.note` to `\note`: Problems reports an unknown command, since
   nothing is reached unqualified.
6. **File → Download project**, then **File → Open…** it. The library's exact bytes and identity
   return under the same path, and **Trust and run this document** is asked again. A document
   opened from a bare `.litryn` file shows the library **Missing file** and a located problem
   until **Supply file…**.

The checks are `tests/editor_library_browser.mjs` (this journey), `tests/editor_library_host.mjs`
and `tests/library_hosts.mjs`. At the command line:

```sh
litryn compile examples/house-style/report.litryn --font-dir tests/fonts/tinos --evaluate \
  -o report.pdf
litryn compile report.litryn-project --evaluate -o report.pdf
```

Limits: dependencies have depth one, at most 16 per document; the browser's local recovery keeps
the document without its library files, which then show as missing; another tab's session of the
same library is not linked; styles from a library apply by name but are edited in the library,
and they do not yet set the paragraph box or serve as object styles. The report's top corner
draws the library's outline `seal` as `\house.seal`, a decoration on every page: change its
`\ellipse` in styles/house.litryn and the mark follows.

### Editorial publication: fixed and intrinsic pages together

`examples/editorial-publication` is a fixed cover, two paginates, `feature` and `dispatch`, that
each grow on pages of their own, a sidebar page written inside the feature's text, figures
that follow their text, and a fixed back page. Its styles come from `styles/press.litryn` through the qualifier `press`, and
there is no Lua anywhere in it.

1. **File → Examples… → Editorial publication**. Seven pages: `cover`, `@feature/1`,
   `sidebar-page`, `@feature/2` and `3`, `@dispatch/1`, `back`. The sidebar page is written in
   the feature's text after its map, so it follows the page the map falls on. The contents on the cover and every number are generated.
2. Type in the dispatch until it takes another page, or paste several paragraphs into it in
   Source. Only `dispatch` grows. **Edit → Undo** restores the exact bytes and the page
   count, and no generated page was ever written to the source.
3. Select `sidebar-page` in **Pages**. **Layers** lists, front first, the sidebar frame, the
   art and panel, and at the bottom the feature's decorations, which the page takes because it
   names none of its own: the folio and the wash. Select
   `margin-panel` and **Forward**: one source move and one Undo step. **Hide** on `sidebar-frame`
   removes exactly that frame's text from this view and changes no source or export.
4. In Source, add a few paragraphs before the map. The map moves to a later page and the
   sidebar page follows it. Undo.
5. In Source, change `reading-order` to list `dispatch` before `feature`. The dispatch becomes
   section 1 and its figure Figure 1, while the page order and paint stay as they were. Undo.
6. **Rename id** on `fig-channel` changes its declaration and its references in both stories,
   and nothing on the page moves.
7. **Export** a PDF, or **File → Download project** and **File → Open…** it: the library and both
   images return with their exact bytes.

At the command line, with no editor:

```sh
litryn compile examples/editorial-publication/publication.litryn --font-dir tests/fonts/tinos \
  -o publication.pdf
```

Its images name `images/river.png` and `images/gradient.png` beside it.

The checks are `tests/acceptance_documents.mjs` and `tests/editor_editorial_browser.mjs`.

### Extension authority

`examples/extension-authority.litryn` shows what a registered command may do and what it can
never claim. `examples/editor-authority.litryn` remains the smallest form of the same contract:
direct, forwarded, generated and repeated text and nothing else.

1. **File → Examples… → Extension authority** runs it after the gallery's grant. To see the
   untrusted state, save its source and **File → Open…** that file: the page renders, each call of
   a Lua command a block marked **Needs trust** holding its source, the status says export waits
   for trust and **Export…** stays disabled, while typing `\aside` in Source still completes from
   the declared schema. Nothing has run. **Trust and run this document** replaces each block with
   what its call makes.
2. Click into each paragraph. The direct text, the forwarded `\keep` input, the words after the
   generated label in `\aside` and the shown `\only-if` input all take a caret, and what you
   type lands in the caller's own source. Undo restores the bytes.
3. The generated stamp, the repeated `\twice` output, the two `\calls` and the withheld
   paragraph take no caret. `\calls` reads 1 both times: each call has a fresh VM.
4. In Source, add `(shown: true)` to the first `\only-if`. Its input calls a command nobody
   declared, and evaluation now refuses at that call. Omitted, it was never evaluated. Undo.
5. Change `kind: Warning` to `kind: Danger` or to the quoted `kind: "Warning"`, or the size to
   `2`: the signature refuses before the body runs, located at the call.
6. Trust is bound to the Lua itself. Type in a paragraph's prose or change an option: the page
   keeps running. Change one letter inside a `\command`'s Lua body, `{ … }` after its
   signature: **Trust and run this document** returns and the calls show as **Needs trust** blocks
   again, since this is Lua you have not trusted. Undo: the Lua is the bytes you trusted, and the
   page runs again.

```sh
litryn compile examples/extension-authority.litryn --font-dir tests/fonts/tinos --evaluate \
  -o extension-authority.pdf
```

Without `--evaluate` that command refuses and nothing runs. The checks compare this page against
the same text written out with no Lua: `tests/acceptance_documents.mjs`.

### Where a command ends

`examples/command-attachment.litryn` shows the attachment rules one paragraph at a time, with
native vocabulary only. Open it from **File → Examples… → Command attachment**.

1. Read each paragraph against its source in **Split**: a command takes one body and braces no
   command takes are written `\{` and `\}`, parentheses after Content are prose, and a space ends
   a spacing command.
2. In Source, change `\strong{bold again}` to `\strong {bold again}`. Problems locates the
   missing input and the group no command takes, and the bytes stay exact. Undo.

```sh
litryn compile examples/command-attachment.litryn --font-dir tests/fonts/tinos \
  -o command-attachment.pdf
```

`examples/exact-decimals.litryn` is its companion for exact Lua numbers: it needs `--evaluate`,
and it paints exactly what the same text and sizes written as source quantities paint.

### Lists, links, references and figures

Open **Technical article** in the gallery. It needs no Lua and no setup.

1. In Document, click in a list item and type, then Undo: the source returns byte for
   byte. Markers and numbers are generated and cannot be selected as text. Select a word of an
   item and press **Bold**: Source writes `\strong{…}` inside the item, as it does in a figure's
   caption; Undo. In Source, delete the text before the nested list in its item, so that the item
   opens with the list: both markers stand on the nested item's line, each at its own item's
   indent; type in that line, then Undo both.
2. Under **Using**, a paragraph holds a list and a listing (LANGUAGE "Blocks inside a
   paragraph"): its text goes on after each, flush with the column and with no space before; in
   the exported PDF's tags the list and the listing are siblings of the paragraph's text and the
   text after each is a paragraph marked continuing. Click after `report as` and type: the
   letters land before `\list`, and typing at the start of `in that order` lands after the
   list's closing brace. Left from `in that order` carries the caret into the list's last item. In Source, put a blank line after the list: the
   text after it becomes a paragraph of its own; Undo returns the continuation.
3. In Source, select two plain lines and press **List** or **1. List**. Select a word and
   press **Link**. Put the caret in text and press **Ref**, then give a heading's id. Or press
   **Ref** beside an entry in the **Outline**: `\ref(usage)` stands at the caret. Beside a
   heading with no id, such as **Callouts**' `\heading{Harbour notes}`, it first writes one made
   from its title, `\heading(harbour-notes){Harbour notes}`, in the same Undo step.
4. Change an id: `\ref` shows `[missing: name]` in the page, Problems locates it, and
   Export refuses. Restore it, and the number returns.
5. The article numbers its headings with one style, `\style(for: \heading, numbering: arabic)`:
   counters follow logical order, restarting per level. Put the caret in **Installing** (a
   level-2 heading): **Outline** offers **Numbering of level 2 headings**. Choose **i, ii, iii**
   and **Apply numbering**: Source declares `\style(for: \heading(level: 2), numbering: roman)`
   and the heading reads 1.i, in the page, the outline and every `\ref`. Choose **Format…** with
   `Step {n}` for a label of your own; Undo. Restyle level-1 headings with
   `\style(for: \heading(level: 1), …)`: level, id and references do not change.
6. Place a PNG with the image tool, then press **Figure** in Source: it writes
   `\figure(id){\group(width: 3in, height: 2in, fit: contain, alt: ""){\image("images/….png")}\caption{Caption}}`,
   naming the file the placed image names: the group's box is the picture's, and the image fits it.
   Type above the figure in Document: it moves with its story, unlike a placed
   image, which stays on its page. In Source, move `\caption{Caption}` before the `\group(…)`:
   the caption is set above the picture; Undo puts it back below. Delete the figure's line: the
   story's text remains.
7. The article opens with generated contents (`\contents(depth:2)`; **Insert contents** in the
   Outline adds one at an empty Source line). Its last heading says `contents: false`, so the
   contents leave it out: delete that option and it is listed; `depth:1` keeps only level 1.
   Click **Installing** in the Outline: it reveals the heading's source. In the
   inspector, change its id and press **Rename id**: the declaration and every
   reference change, and one Undo restores the exact bytes.
8. Put the caret in the `how to run` link in Source: the inspector names its target and
   offers **Go to target**. Press **Why here?** with any paragraph selected: it states what
   moved it and which records supplied its settings, with source links.
9. Select the figure in the Outline: the inspector says it follows text in its story and
   offers its width, height and alternative text, which it writes into the figure's `\image`. The article's own pages hold only its text:
   **Pages → Add page** adds a designed page after them, and an image placed there says which
   page it is placed on. Neither converts into the other.

### Code and literal text

Choose **Examples → Code and literal text** (also `examples/literal-text.litryn`).
It has no Lua. `\verb[[...]]` shows inline text exactly, spaces included;
`\verbatim[[...]]` stands on lines of its own or inside a paragraph's text, which goes on
after it (Technical article, step 2), and keeps indentation, line breaks and
blank lines, is never justified or hyphenated, and its `--` line is shown, not
treated as a comment. Its lines may be indented as the source around them is: the
indentation they all share, and the closing brace's own line, are not shown. In Source
select the listing's lines from `-- This line` to its closing brace and press Tab: every
line moves right in Source and the page does not change; Undo. Nothing inside `[[...]]` is markup; `[=[...]=]` holds text
containing `]]`. To make code, select text within one source line and press
**Code**; select whole lines and press **Code** for a listing. The control picks
the bracket level, never escapes the text, and is one Undo step. A paragraph that
contains code, and every listing's own text, is edited in Source; clicking it in the
document does not start visual typing. Text before and after a listing in its paragraph is
typed into in the document. Declare `\style(verb, for: \verb,...)` or
`\style(verbatim, for: \verbatim,...)` to give them a font or size. No monospaced font is
bundled, so code uses the document font unless such a style names one.

## Empty, unplaced and unowned sources

Open an empty file (or one holding only whitespace, comments, a BOM or `\document(...)`). Its
bytes do not change and nothing is created: the canvas says there are no pages and offers
**New…** and **Show source**, Preflight reports no pages, and PDF and SVG refuse. Open a
file holding only `\story(quiet, through: []){Words.}`: the story has no region, so there is no caret and
no invented frame; edit it in Source and the status reports it unplaced. Open one with text at
the root: Problems locates it with a hint to put it in `\paginate{...}`,
the bytes stay exact, and you can repair them in Source or save them unchanged. Nothing
wraps them for you.

## Warnings walkthrough

Warnings never block (LANGUAGE_12 §12): the page stays current and exports. Open **Shapes** from
the Examples list and, in Source, add `\style(spare, font-size: 14pt)` on a line of its own at the
top. The page stays current, and **Problems** reads `Problems · 1 warning`; its list shows
"Warning: No text uses this style…", apart from errors and underlined dotted in Source; choose it
to select the declaration. Add `\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)` inside a
page: a second warning says the shape paints nothing. PDF and SVG export still write the
document. Undo removes both. `litryn compile` prints the same warnings on stderr, `FILE:LINE:COL:
warning: …`, and exits 0; with `hyphenate: true` in a language that has no hyphenation patterns
it also says that text is not hyphenated. A frame whose story holds no text and a frame placed
on its page past the bleed warn too.

## Canvas walkthrough

This is the ordinary journey checked by `tests/editor_authoring_browser.mjs` on
the native and browser-owned routes. No source typing or internal names are needed.

1. Launch the editor. It shows the blank starter (one empty paginate) in
   Document view, status **Publication**. **File → New… → Create document** opens
   another empty paginate with no history.
2. **File → Open…** `examples/authoring-blank.litryn` (a fixed 8in by 10in page) and
   choose **Trust and run this document**. Pick **Draw text frame** (T▢) in the
   tool palette and drag a rectangle on the page. One Undo step adds a `storyN`
   and `frameN` declaration; the caret is ready in the new frame. Type, for example
   `Hello, world. A-b: (c)`; **Source** shows that punctuation unescaped (only `\`,
   `{`, `}` and a `-` that would start a line with `--` are escaped). The caret blinks (steady with
   reduced motion); each Left/Right press moves one character, including into and
   out of bold or styled runs, and Up/Down follow the visual lines.
3. Select some typed text (Shift+arrows or drag). Click **Styles**, choose a named
   style and **Apply to native selection**; only a `\format(…){…}` wrapper is
   inserted. **Edit style — all references** is a separate, explicit action.
4. In **Pages**, click **Add page**. Choose **Select objects** (↖), click the new
   frame, then **Draw next frame →** and drag on page 2: the story threads across
   pages, and its `through:` list names the new frame. The inspector shows the thread order
   with ↑/↓ controls.
5. Pick **Place PNG image** (▧), choose `examples/resources/gradient.png`, and drag its width
   (a click places it at its natural size). Source writes `\image("images/….png", x: …, y: …,
   width: …)` with no id and no height: the height follows the picture's proportions, the editor
   gives the PNG a project path, and its identity is derived natively. With the image selected,
   set Fit to *Cover* and **Apply fit**: a `\group(x: …, y: …, width: …, height: …, fit: cover){…}`
   now holds the image, its box the rectangle the image filled, so nothing moves.
6. Click page 2 in **Pages**, then **Move earlier** in Page properties. Undo/Redo
   operate on the same journal as source edits. Switch to **Source** to review the
   exact declarations; switching views never edits source.
7. **File → Download project**, then **File → Open…** the `.litryn-project`. The
   reopened publication is untrusted until **Trust and run this document**.
   **Export… → Preflight**, then **Download PDF proof**.

Each step changes only its owned declaration or value; integral inches read as
`1in`, terminating fractions as decimals such as `0.75in`, and other ratios as
exact quotients such as `1in / 3`. See [AUTHORING](AUTHORING.md) for syntax,
defaults and remaining limits.

## Continuous pages walkthrough

`examples/continuation.litryn` has a fixed cover, a `guide` paginate whose pages grow and
shrink with its text, `\page-number` furniture on every body page, and a
fixed back page. Every page's text area has the same 4.5in measure.

1. Choose **Examples → Continuous pages**, or **File → Open…** the file and choose
   **Trust and run this document**. **Pages** lists the cover first, then the generated body pages marked
   `guide · 1`, `guide · 2`, … (derived identities `@guide/1`, `@guide/2`), then the back
   page. Generated pages derive from their paginate; they are never
   written to source.
2. Click into the guide text and keep typing, pressing Enter between short
   paragraphs. When the last body page fills, a new body page with its own number
   appears before the back page. The only source change is the typed text. Press
   **Undo** until the text is gone: the exact source returns and the extra page
   disappears.
3. Click a `guide` page in **Pages**, or its **Edit pages** button. Under **Edit pages**,
   choose *Top margin*, enter `4` and **Apply to every page of this paginate**: every body page moves its
   text down and another body page is generated. The source gains only
   `margin:(top:4in)`; Undo restores it and the original page count.
4. Open a file holding only `\story(note,through:[]){Text.}` and `\page(extra,width:6in,height:9in)`:
   the story has no place, so the status reports *1 unplaced story* and export is blocked.
   The text is kept. Draw a frame for it, or in Source make it `\paginate(note){Text.}`, whose
   text grows onto pages of its own. A story set in frames never continues onto generated
   pages, and a frame that names a paginate's text is refused, located at the frame.

Text that cannot be placed is shown as overset or as a continuation failure in the
status bar and inspector, never discarded. The bounded paragraph search limits
document length: about 20 KB of ordinary prose (about 8 pages at 6 by 9 in)
composes, about 30 KB stops with *Continuation stopped*, and so does one paragraph
of more than about 30 lines. Threaded frames of differing measure also exceed
it; see [AUTHORING](AUTHORING.md#limits). The host
journey is pinned by `tests/editor_flow_host.mjs`.

## Shared values walkthrough

Open **Shared values** from the Examples list. The inspector lists each value a `\let` declares, with its
exact result and how many places read it.

1. Select the left frame on the canvas. The inspector says which of its fields read a value, such as
   `x reads margin = 0.75in`.
2. Drag the frame. It does not move: its `x` is an authored relationship, and the inspector says so
   and asks. **Keep the relationship** leaves the source alone.
3. Change `margin` to `1in` under Shared values and choose **Change for all readers**. Both frames, the
   rule and both column widths follow, in one Undo step, and an unrelated story keeps its composed
   result. Type a definition that cannot resolve, such as `margin + 1`: it is refused and nothing changes.
4. Drag again and choose **Use fixed values and apply**. The field becomes an exact literal in one
   Undo step and the move a second; every other reader keeps the shared value. Undo twice restores the
   relationship.
5. Each frame's height is `\lines(13)`, a call to the value function `\command(lines, ...,
   value: count * leading)`: thirteen lines of 22pt. The inspector lists it as `height reads a value
   function`, and a drag that would resize it asks first, as for a shared value. In Source, change one
   call to `\lines(16)`: that frame grows by three lines and only its story recomposes. Change the
   declaration's `leading: 22pt` and both follow. The document runs no Lua, so nothing asks for trust.
   Writing `\lines(13)` in text instead is refused at the call: a value function stands in an option
   value.
6. A value may be a string, a record or a list too. Shared values lists `edition = "Second
   printing"`, `rule = (weight: 2pt, inset: 0.375in)` and `steps = [1, 2, 3]`. The right story ends
   "This is the Second printing of 2026.": `\edition{}` and `\printed{}` show a string and a number
   as text, generated and read-only on the page. Change `edition` to `"Third printing"` and choose
   **Change for all readers**: the sentence follows in one Undo step. Change `rule` to
   `(weight: 4pt, inset: 0.375in)`: the rule above the columns, whose height reads `rule.weight`,
   thickens. A field naming no part, such as `rule.depth`, is refused where it is written, and so is
   `\gutter{}` in text: only a string or a number is shown as text.

## Project files and fonts walkthrough

`examples/mixed-publication` is one publication with its whole closure beside it. From a fresh copy
of that directory, `litryn compile publication.litryn -o out.pdf` needs no other option.

1. Open **Mixed publication and its closure** from the Examples list and choose **File → Dependencies**: each
   file has its path and identity. Opening `publication.litryn` by itself instead has none of them: the problem
   list locates the first missing file at the image or declaration needing it, and Dependencies offers **Supply file…**.
2. Replace `images/river.png` from a file. The cover and figure repaint and no story is recomposed.
3. Add `sha256: "..."` of some other bytes to `\image("images/river.png", ...)`. It is refused at that
   image until the digest is right or removed.
4. Under **Add font file…** name a family, choose a face and pick a `.ttf` or `.otf`. This writes one `\font` and
   the family joins the font-family suggestions in Styles. A family without a face the text needs is
   refused, located, rather than synthesized.
5. **Download project**, then compile the `.litryn-project`: byte-identical PDF to the directory.

## Layers walkthrough

Open `examples/layers.litryn` from the file picker and select Page 1 in **Pages**. Layers lists
its tree with the front at the top: `rule`, the two frames and a group holding `corner` and
`panel` (its row reads **Group**: a group has no id), and at the bottom, painted first, the page's
decoration `folios` with its read-only `folio` text.

1. Select `rule` and **Backward** twice: it passes under the text and the source order changes
   by one moved line. Undo restores the exact bytes.
2. Select `panel` and Ctrl-click `headline-frame`, then **Group**: it refuses, since they are not
   direct siblings. Select `headline-frame` and Ctrl-click `note-frame`, then **Group**: a
   `\group{...}` appears around them and nothing repaints differently. Its row reads **Group**:
   a group has no id, so **Rename** is unavailable for it. **Ungroup** restores the bytes.
3. Select the group holding the shapes, set ΔX to `1/4` and **Move**: both shapes move once, sizes
   unchanged. Set ΔX to `-5` and **Move**: it refuses and nothing moves.
4. Select `note-frame`, type a new name and **Rename**. Paint order is unchanged. Then **Delete**:
   the frame goes, and the `note` story keeps its text, reported unplaced. Undo.
5. **Hide** that group, then **Isolate** a selection. The page changes, and the source, the
   status and Undo do not. Export a proof: everything is in it. **Lock** a row: it takes no canvas
   handle and **Delete** refuses with a locked member. In Source, give the `folio` frame of the
   artwork `folios` a `fill: (r: 230, g: 230, b: 230)`: its box paints among the artwork's leaves.
   **Hide** its `folio (repeated text)` row: the grey box goes with the page number, and the rest
   of the page stays; **Show** brings both back. Undo the fill.
6. Select Page 3, `plate`, a page written inside the text of `field-notes`: it follows the page
   its place in the text falls on. `mark` paints over the `wash` decoration the page names.
   `wash` is an artwork named in `decorations:`, so editing it changes every page that names it.
   On Page 2, `Body text` only reveals its paginate.

## Composition walkthrough

Open `examples/composition.litryn`, which uses `examples/resources/river.png` and `fade.png`.
Everything below is ordinary source: compile the saved file and the result is the same.

1. On page 1, select the top picture of the river and choose the **Crop** tool. The window is the
   box of the group holding the image, `\group(…, clip: bounds)`. Drag inside the window to move
   the image behind it: only the image's `x` and `y` change. Drag the window's edge: the group's
   `x`, `y`, `width` and `height` change, and the image's `x` and `y` so that it stays put. Drag a
   corner: the image and its window scale together. Undo restores the exact bytes. Cropping an
   image no group holds wraps it in a new `\group(x:, y:, width:, height:, clip: bounds){…}`
   first, in the same edit.
2. Select the right picture of the middle row, the river covering its square. Its group's
   `fit: cover` is a continuing rule, so resizing the group's box refits the image. **Fit once**
   writes that fit as the image's own `x`, `y` and `width` and removes the group's `fit`; the
   group keeps its box and clip, and nothing moves. Undo, then drag the picture on the canvas:
   the group that fits it is what moves, by its own `x` and `y`, and the image's bytes stay (one
   Undo step; resizing it still means the group's box, in Layers). Fit and Content align in the image inspector,
   with **Apply fit**, edit the same group's `fit` and `content-align`; on an image no group
   holds, the image's rectangle becomes the box of a new group, so nothing moves.
   Below it, the group at the bottom right does the same with a group's box: select it in Layers
   and its inspector shows Width, Height, Fit *Cover*, Content align *Left* and Clip *bounds*. Set
   Content align to *Right* and the picture slides to the box's other edge; set Fit to *Contain*
   and the whole picture shows, letterboxed. Each is one source edit and one Undo step. A width
   without a height is not written, and a fit on a group without a box is refused. An image and a
   group have no id: Layers lists each image as **Image river.png** and each group as **Group**,
   the canvas and inspector select them all the same, and **Rename** is unavailable for them.
3. The round picture at the bottom left is a group clipped by the outline `lens`, `clip: lens`, the
   same mechanism as a rectangle. **Hide** that group in Layers: the page changes and the source
   does not. It is still in every export.
4. On page 2, a group (**Group** in Layers) holds two overlapping shapes at
   `opacity: 50%`. Where they overlap only the top one shows, because opacity belongs to the
   composed group. Select `scaled-note`: it is scaled by
   its parent, so it keeps its line breaks. Change its frame's width and it recomposes.
5. The green wash, a group with `mask: fade`, paints through the alpha of the artwork `fade`, and
   the river at the bottom right clips by the boolean outline `notch`. Edit the operands of `notch`
   in source: the painted `joined` (Layers lists it as **joined**) and the clip both follow.
   **Convert to path** replaces a boolean with plain rings, a `\path` value. Below `joined`, an
   orange bar's group writes `skew: 15deg`: its verticals lean right, as italic does (the
   horizontal shear; `skew: (x:, y:)` gives the other axis too). Select that group in Layers and
   type `-10` in **Skew (degrees)**: Source writes `skew: -10deg`, one Undo step, and the bar
   leans left; empty the field and the option goes. Type `90`: refused, since a skew stays below
   90 degrees. Undo.
6. On page 3, the right picture is a new image, `river-brighter.png`, holding the adjusted samples;
   the left one's file, `river.png`, is unchanged. An image has no adjustment field.
7. The small red rectangle at the foot of page 1 is on the `notes` layer, which `\document` lists
   in `non-printing:`. The page shows it and its Layers row, `Rectangle`, is marked
   "non-printing"; every export, and `litryn compile`, leaves it out.
8. Page 4 is a paginate, `essay`, with its geometry written out. `band` is an artwork it names in
   `decorations:`: change its color in Source and every page of `essay` follows. The figure on
   page 4 is masked artwork, and its caption and alternative text stay.
9. Page 5, `arranged`, holds two arranged groups: a row of three shapes `gap: 4mm` apart, each
   centred down the row, and a grid three columns wide, `content-align: top-left`. Their children
   write no `x` or `y`. Select the row's group in Layers: **Arrange** shows **Row** and **Gap
   (mm)** `4`. Choose **Column**: Source writes `arrange: column` and the shapes stand one above
   another. Choose **Grid**: Source writes `arrange: grid, columns: 2`; set **Rows** to `1`:
   `rows: 1` replaces the columns. Set Gap to `0`: `gap:` goes. Each is one Undo step; undo them.
   Drag one of the arranged shapes: refused, Source unchanged, since its place is the
   arrangement's; move the group instead. In Source write `arrange: stack`, `columns: 2` on the
   row, or `arrange: grid` alone: problem 3185, located at what is wrong.
10. Below them on page 5 a circle and a rounded box, each with a thick dark stroke, and three
    rust lines crossing both sit in a group with `clip: outline`: the lines show only inside the
    two shapes and each stroke only on its inner half, since the clip is the shapes' combined
    outline and a line has none. Select that group in Layers: **Clip** shows `outline`. Choose
    **None**: the lines run their whole length and the strokes are whole; Undo. Delete the circle
    and the rectangle in Source, leaving the lines: problem 3186, a clip with no outline.

```sh
litryn compile examples/composition.litryn -o composition.pdf --font-dir tests/fonts/tinos
```

Limits are in [AUTHORING](AUTHORING.md#limits): there are no luminance masks or other blend modes,
and a group has no adjustment of its own.

## Starter files, Fit and Extend

Checked by `tests/editor_starters_browser.mjs`. **File → New…** lists **Report**,
**Fixed page** and **Editorial** beside the empty document. Each copies an ordinary file
from `examples/starters/` into a new document with no link back; Editorial also brings its
declared image into the project. Each opens with no problem or warning: the Editorial cover's
640 by 400 pixel picture is placed at 2 by 1.25 inches, 320 pixels per inch, above the low-resolution
warning's 150. Edit the starter file afterwards and only later documents change. Then:

1. **File → Examples… → Fixed capacity**. The toolbar shows `brief-text: overset`; export
   is blocked, and `litryn compile examples/fixed-capacity.litryn --check --font-dir
   tests/fonts/tinos` exits 7.
2. Pick the select tool, click the frame on the first page and choose **Fit frame to
   text**. One numerical `height` changes in source and the overset clears. **Undo**
   restores the exact bytes and the overset.
3. Choose **Extend to fit**. Explicit `\page` and `\frame` declarations appear directly
   after the first page, and the story's `through:` list names the new frames; each new frame
   copies the first one's fill and corner as written. The empty page and the rule are
   untouched. A
   thread that would need more than 16 pages refuses and adds nothing. **Undo** removes
   the result in one step.
4. Download the source and compile it with `litryn compile`: it needs no editor state.
5. **Writing** and **Design** in the toolbar change the workspace only. Output stays
   identical, as it does for zoom, panels and the generated source format.

## Publishing development

The sections below exercise exact-record routes kept under **View → Properties →
Advanced publication** for development and regression checks; the ordinary
journey above does not need them.

Start with **Examples → Blank publication** to enter text in a native empty frame
after granting trust and pressing **Show story** in Publication. Undo restores the
exact authored blank-paragraph marker. An empty story's caret line is
transient; `\blankline` is an explicit persistent blank.

Open **Examples → Publication stories**, then explicitly **Trust and run this
document**. Open **Publication**, select `article`, and press **Show story**.
Its article threads through frames of unequal width and composes paragraph-wide, with
line breaks chosen for each frame's real measure. Select **Line-oriented** under Story composer
to make an explicit, undoable authored policy change. Close the panel and type
in the native article; Undo restores the exact preceding source. The selected
composer remains active during subsequent edits.

Reopen Publication and show `caption`, then `note`. The generated note remains
read-only; story selection itself adds no history. Downloaded source retains the
composer choice. Press **Show all pages** to compose all stories together on the
shared authored pages. Type in the caption and Undo to verify its independent
native text owner and shared history. The refusal fixture is not evidence that
paragraph composition has been made faster or that limits rose.

In Publication, select a text frame and edit its exact inch values (decimals or
fractions), then **Apply geometry**. Native validation checks the combined frame;
Undo restores all changed fields together. To duplicate, keep those properties,
enter a new frame ID, choose its page/thread position and **Create from these
properties**. Its text is still owned once by the story. **Delete frame, keep
story** reconnects the remaining thread; deleting the last frame leaves unplaced
Content. **Apply thread order** takes every frame of the selected story exactly
once, in reading order. These operations work without evaluation trust, while
composing their result still requires trust. They are numeric source operations,
available independently of the canvas tool.

In the Publication panel, select the **caption** story in the bundled publishing
example. Type on either side of its authored hard break, or drag from the end of
the first line into the next and press Backspace. Undo restores the exact source,
including the `\newline{}` spelling. This is a native range; generated story text
remains read-only. Drag-select native caption text and use **Ctrl+C** (**Command+C**
on macOS) to copy its plain text. Use **Ctrl+X** to cut; permit clipboard access if
prompted. Undo restores the exact source. Paste in the source pane to inspect the
copied Unicode text without formatting wrappers. Copy requires a current nonempty
editable selection; generated text does not gain editing permission. Clipboard
permission denial or a superseded selection refuses Cut without deleting source.
For plain multiline paste, select a current native caret or range and use **Ctrl+V**
(**Cmd+V** on macOS). Clipboard CR/CRLF becomes LF; native source planning writes
explicit hard breaks and escapes command-looking text. Empty input, unsupported
controls and unproved cross-owner boundaries refuse without changing history.

To try it in a story frame, Open `examples/publishing-blank.litryn`, explicitly trust
it, click the native blank frame and type a word. Paste two lines ending in a
newline, then type at the native empty-line caret. Undo typing, then Undo paste:
each restores its exact prior source. This is plain text, not styled HTML import.

In **Show all pages**, choose **Select objects**. Drag inside a frame to move it or
its lower-right square to resize it, then Undo. Movement snaps to 1/64-inch
increments relative to the original exact geometry. Focus a frame and use arrows
to move, Alt+arrows to resize, or Shift for 1/8-inch steps. Escape cancels a drag.
Choose **Edit text** to resume native text input. Frame selection also populates
the Publication panel for exact numeric edits and creation/deletion/thread order.

The Publication panel lists each story's current native capacity. To inspect
overset, shorten a threaded frame numerically, wait for current composition, and
select the reported story's controls to enlarge it or add another frame. Undo
restores the exact geometry. Deleting the final frame reports an unplaced story
while preserving its Content; Undo restores the frame. If composition is pending
or failed, the panel reports unavailable capacity rather than claiming a fit.

### Named story text styles

Open the bundled `publishing-stories.litryn`, grant evaluation trust, and use
Publication to change Article to Line-oriented. Select Caption and Show story. In Publication,
choose Caption under Named style and **Apply to story**: the native text becomes
18pt italic with a 26pt minimum leading, retaining the story’s explicit composer. Type in its current native text, Undo
that typing, then Undo the style change. The exact source reference and native
metrics return to their prior values. Document defaults resets the named reference.
Styles are authored as `\style` declarations; local `\format(caption){...}` uses
the same checked text inheritance. Named story defaults can also supply leading,
before/after spacing and composer; the story’s explicit composer overrides its style.
To try start-aligned story text, open `publishing-stories.litryn`, trust it,
select the caption story and apply its **caption** named style. In the declaration
form select **caption**, **Text alignment**, **Logical start**, then Apply. Type
in the native caption and Undo: the text edit and alignment declaration are separate
journal entries. **Use inherited value** restores the declaration's inherited
alignment. Glyph scaling and letter spacing do nothing under start alignment, so the
caption's inherited ranges stay in source and simply stop applying.

Named composition fields use the document composition schema; the caption example
also supplies word spacing from 90% to 120%. Base declarations supply
unspecified fields. Paragraph application is described below.

To apply a declared text style to a range in `publishing-stories.litryn`, select the
caption story after the explicit composer repair above. Drag across “A short” in
the native pane, open Publication, choose `caption` and **Apply to native selection**.
The selected text grows to 18pt italic using native geometry, without applying the
style’s story-level paragraph defaults. Inspect the exact
`\format(caption){A short}` source wrapper, then Undo to restore its original
bytes and metrics. Generated, collapsed, stale or unsupported ranges refuse visibly;
this control does not replace arbitrary existing Style scopes.

### Source-owned paragraph styles

Open the bundled **Paragraph styles (development)** example and grant evaluation
trust. The middle paragraph has 18pt italic text, 26pt leading and line-oriented
composition; the surrounding body uses 12pt, 16pt leading and paragraph-wide
composition. Click its native text, type, then Undo to restore exact source and
metrics. In source, inspect `\block(caption){Styled paragraph.}` and
its `\style` declaration. The wrapper establishes paragraph boundaries;
an ordinary `\format(...)` remains inline. The scope selects text and paragraph
fields; a local composition setting is the block's own option, as `\block(caption, hyphenate: false){…}`. To apply a paragraph style, drag across the complete first body paragraph,
open Publication, choose Caption, then **Apply to selected paragraph**. Close the
panel and inspect its native leading; Undo restores the exact source and metrics.
Next, select the entire middle paragraph, choose Body and **Apply to selected
paragraph**. Its existing `\block(caption)` becomes `\block(body)`; no second
wrapper is inserted. Native text and leading change to the body style. Undo restores
the original reference and metrics. Reapplying the same style makes no source or
history change. The first paragraph shares the text's starting `\block(body)` with
its siblings, so Caption gets a `\block(caption){…}` of its own inside it and the
other paragraphs stay Body. Partial selections, empty siblings and unproved/generated
structure refuse without editing. New-scope insertion also refuses interior comments.

To edit the shared declaration, open Publication → Named style declaration.
Choose `caption`, Minimum leading, enter `32` exact points and Set local value.
The middle paragraph recomposes with 32-point minimum leading; neighboring body
paragraphs retain their metrics. Repeat Set to observe a history no-op. Use inherited
value to remove that local field; Undo twice restores the original exact source.
Before/after spacing and Composer use the same checked controls. The current-value
message comes from the native graph; typed values stay separate during refresh.
Choose `body`, **Space before**, enter `12` points and Set local value: “Body again.” moves
12 points further below the caption, while “Body paragraph.” stays at the top of its frame,
because a column's, frame's or page's top drops the space before a paragraph (LANGUAGE_12 §7);
only a paragraph with **Break before paragraph** set to page, or the first one of a paginate,
keeps it there. Undo restores the
source. The bundled `field-notes` shows the same rule: on every page the heading story stands at
its frame's top with no space above it, while a paginate's first heading, as in
`running-heads`, keeps its space.
The same Property selector offers Font family, Font size, Language, Strong and
Emphasis. Change Caption’s size to 24 points and inspect the native reflow; Undo
restores its original glyph geometry and source. A missing family produces an honest
render refusal; enter the launcher's configured family (`Tinos` in these examples)
to repair it without discarding source. Literal family/language text never executes
source. Use inherited value to remove a local override. Composition declaration controls use the same form.

To edit a named story composition setting in the publishing example, open the
Publication panel, choose **body** under Named style declaration, choose
**Word spacing max (%)**, enter **120** and Set local value. The source gains only
that declaration override, `word-spacing:(max:120%)`; all references recompose under the
current native policy. Repeating the same assignment is a no-op. Use inherited value removes
that override; Undo twice restores the exact original source. Hyphenation and the
letter-spacing and glyph-scaling min and max use the same form: setting a part writes only that
part, in the declaration's own range record (added with that one part when it has none), and the
other parts keep their inherited values. **Use inherited value** on a part removes only that entry
(the last one leaves the empty record `()`).


In **Paragraph styles (development)**, open Publication → Named style declaration,
choose **caption** and **Break before paragraph**. Set **Next column**: the middle
paragraph starts in the second column of the first frame. **Next frame** moves it
to the lower frame on that page; **Next page in thread** moves it to the second
page. The following body paragraph continues after it, while the first paragraph
stays put. Close the panel, click the moved native text, type and Undo. Undo the
break assignment to restore exact original source and placement. **None** explicitly
overrides an inherited break; **Use inherited value** removes only the local field.
These controls follow the story's thread, not viewport or page-array order. A break
without a destination produces explicit overset, recoverable by source/settings
repair or Undo; it never discards the text.

### Paragraph keeps in native frames

Open **Paragraph keeps (development)** and explicitly trust it. In Publication,
show the `split` story. Select the `body` declaration and **Minimum lines before a
split**, enter `8`, and Set local value. The paragraph moves from the short narrow
frame to the wider frame and recomposes there. Close the panel, type into its
native text, then Undo twice to restore the original source and layout. Repeat
with **Minimum lines after a split**. Zero or one is unrestricted.

Show the `chain` story; enable **Keep with next paragraph** on `body`. Its two
paragraphs move together to the lower frame. Native input and Undo still share the
same journal. Use inherited value to remove a local constraint; Undo restores it.
Making all available frames too small leaves honest overset rather than clipping,
changing typography or discarding source. This is the bounded keep policy in
[LIVE_PUBLISHING](LIVE_PUBLISHING.md), not a claim of complete publishing parity.

### Reorder authored pages

Open the bundled `publishing-stories.litryn`, trust it and select the article's
Line-oriented composer as described above. Show all pages. In Publication → Page
order, choose `opening` and **Move later**. The caption and its frame move to the
second page with their native text caret; story thread order is unchanged. Type in
the caption, then Undo that text edit and Undo the page move. Inspect source to see
that only the two exact page records exchanged positions. The selected page stays
selected by its ID after a move. Earlier/later are unavailable at the corresponding
end; a pending or superseded operation refuses rather than retrying automatically.

### Decorations

Open **Decorations** from the example gallery and explicitly trust it. Both pages are decorated
with the `editorial` artwork: a header and a generated page number, read-only on the canvas. In
**Publication → Decorations**, choose `continuation` and the `band` artwork, then **Add
decoration**: the band paints under that page's header, and `decorations:[editorial, band]` is the
only change in Source. **Remove last decoration** takes it off again; Undo twice restores the exact
source. Page-order controls recompute the page numbers. Article text stays editable; to change the
header on every page, edit the `editorial` artwork once in Source. Decorations by page (`first:`,
`rest:`) are shown and edited in Source. The example is
[decorations.litryn](../examples/decorations.litryn).

### Master pages, detached decorations and the mask tool

Open **Master pages** from the example gallery. These three tools write a copy into Source once
(LANGUAGE_12 §4, §7, §9); nothing stays linked, so later edits to the original do not reach the
copy. What the language shares live is a decoration, an artwork or a style.

1. **A master page.** Page 1, `layout`, has a picture, a caption and the `column` frame of the
   `guide` story, and `decorations: [furniture]` (a rule and a folio). Select page 2 in **Pages**,
   choose **Master page: Page 1** and **Apply to this page**. Source gains the copies in
   `\page(next, …, decorations: [furniture]){…}`, each id made unique (`caption-2`, `column-2`), and
   the story's route becomes `through:[column,column-2]`: a story's frame continues its story, so
   text past page 1's column goes on into page 2's. One Undo step takes all of it back.
2. **Detach a copy.** In **Publication → Decorations** choose page 2 and the artwork `furniture`,
   then **Detach a copy**. The rule and the folio frame (`folio-2`) become page 2's own content,
   written first in its body, where the decoration painted; its list keeps the other entries as
   written, here `decorations: []`. The folio still reads *page 2*: `\page-number` is a field.
   Edit the copy's text on the canvas: page 1's folio does not change. Undo. Only the last
   decoration of a page detaches (one painted over by a later one is refused, *decoration-order*),
   and an artwork with inputs, a use with inputs or a body, an artwork's own story, a declared
   command in its text (a Lua command may read the page number, which only repeated text may) or
   decorations by page is refused as *not-copyable*: copy it in Source. A generated page of a
   paginate has no source to copy into.
3. **The mask tool.** Select the blue picture on page 1. Under the object's actions choose
   **Mask: fade** and **Apply mask**: `\group(mask: fade){…}` wraps it and it paints through the
   ellipse's alpha. On a group the group itself takes `mask:`; on an object whose group holds it
   alone, that group does. **Mask: None** and **Apply mask** take the mask off again. An object
   that writes its own `layer:` is refused (*layered*): a group around it would hide that layer.
4. Export the PDF: what the copies paint is the source as it now reads.

The example is [master-pages.litryn](../examples/master-pages.litryn).

### Reusable header

Open **Reusable header** from the example gallery. The `brand` artwork (a mark, a rule and a title
frame written `{\body}`) is used twice, on the cover and on the back page, as
`\brand(x: …, y: …){title}`; each use shows its own title. In **Pages → Layers** both rows read
`brand (use)`; selecting one shows that it is edited through its artwork. Changing the artwork's rule
in Source changes both uses, and changing one use's title changes only that use. The rule's length
is the artwork's input `rule`: the back page's use gives `rule: 2.5in`, so only its rule is shorter.
Selecting a use also lists its inputs, `rule` and `tone`, each showing what this use gives (empty,
with the default as its placeholder, where it gives nothing). Select the back page's use and type
`3.5in` into `rule`: one source edit changes `rule: 2.5in` and only that use's rule, one Undo step
back. Type `rust` into the cover's `tone` and `, tone: rust` is written after its options; empty
the field and the value goes again. Type a length into `tone` and the change is refused, with the
reason in Layers and the source unchanged. The mark and the rule are painted with the
input `tone`, whose default is the shared colour `navy`; the back page's use gives `tone: rust`. Change
`rust` in `\let` and only the back page's mark and rule follow; change it to a gradient,
`tone: \linear-gradient([navy, rust])`, and the use refuses, located, since `tone` is a colour input
(a gradient default would make it a paint input). Write `inputs: (rule: 4.5in, tone: color)` and the
cover's use refuses, located: a required input is given by every use. The paginate's decoration entry is a call,
`[\folio{Field Notes}]`: its body is the name in each generated page's folio. The generated pages carry the separate `folio` artwork
as their decoration. The example is [reusable-header.litryn](../examples/reusable-header.litryn).

### Page settings

Open **Page settings** from the example gallery. `\document(size: a5, margin: (top: 20mm, bottom:
25mm), paper: cream, slug: (bottom: 12mm), decorations: (first: [band], rest: [folio]))` is said
once and every page producer takes it: six A5 pages on cream paper, a band on the first page of
each paginate and a folio on the others.

1. The essay says nothing about its pages: pages 1 and 2 are the document's, with the band and then
   *Page 2*.
2. The notes say only what differs, `margin: (left: 30mm)`, two columns and
   `decorations: (rest: [notes-folio])`. Their first page keeps the document's band, since a nearer
   record of decorations changes only the keys it names; pages 4 and 5 read *Notes, page N*.
3. The back page names no paper: it is A5 because the document is, and its folio is the
   document's `rest:` list (an inherited `first:` does not apply to a designed page). Its fill is
   `area: bleed` and its colophon frame `area: margins`: boxes of the page, not coordinates. In
   **Pages → Layers**, Move on `back-fill` refuses, since its place is the page's. Its bleed is a
   record, five millimetres on the right and three elsewhere; the blue disc is a
   `\group(area: bleed, clip: bounds)` and stops at that bleed. The job line below the page sits
   in the document's slug: the PDF's media reaches it, its BleedBox stops at the bleed, and it is
   no warning.
4. In **Pages → Edit pages**, choose `notes`, then *Left margin*, enter `1.5` and apply. Source
   changes only the `left:` entry of the notes' margin record. Undo. Choose *Right bleed*, enter
   `0.125` and apply: the notes gain `bleed:(right:0.125in)`, and their pages' right bleed only.
   Undo. Choose *Paper size (named)*, then *A4*, and apply: the notes gain `size:a4` and only
   their pages turn A4; *None: the document's paper* and apply removes it, and they are A5 again.
   A paginate that writes `width:` or `height:` refuses a named paper: which to keep is Source's.
   Undo.
5. Still in **Edit pages**, choose *Paper colour (the document's)*, type `white` and apply:
   Source writes `paper: white` and the preview's pages turn white; empty and apply removes the
   option. The PDF is the same either way, since output never prints the paper. Undo. Choose
   *Slug (the document's)*, enter `0.5` and apply: `slug: 0.5in` replaces the record. Undo.
6. In Source, change `size: a5` to `size: a4`: every page follows, the back page's fill and
   colophon included. `size: a7` is refused at the name with the list of papers. Undo.

The example is [page-settings.litryn](../examples/page-settings.litryn).

### OpenType

Open **OpenType** from the example gallery. It sets Source Serif, whose OpenType features hold
small capitals, oldstyle and tabular figures, fractions and ligatures, and asks for them by
property.

1. The `prose` style sets `figures: oldstyle`: 1874 and 1838 sit among the lowercase letters.
   `\format(acronym){RNLI}` sets `caps: all-small`: the acronym is in small capitals, not shouting.
2. The depths at the bar are `\format(table){…}`, `figures: lining, figure-spacing: tabular`:
   tall figures of one width, which line up in a column. Each property sets only its own features,
   so the table keeps the prose style's other settings.
3. `\format(fractions: true){3/4}` is one fraction glyph; `\format(ligatures: false){office}`
   shows the f, f and i the ligature usually joins.
4. Open **Styles**, choose **prose**, then the declaration field **Figures**, type `lining` and
   apply: Source writes `figures: lining` and every date stands tall. Undo. Type `tall` instead:
   it is refused, and Source is unchanged.

The example is [opentype.litryn](../examples/opentype.litryn).

### Scripts

Open **Scripts** from the example gallery. Its two paragraphs say the same thing, the first in
Source Serif and the second in Tinos, with `m^{3}`, `H_{2}O`, `2^{nd}`, `CO_{2}` and
`x_{n+1}` written as scripts.

1. In the first paragraph the 3, the 2s and the nd are Source Serif's own superior and inferior
   glyphs, at the text's size on its baseline; its `x_{n+1}` and `x_{n}` are synthesized, since
   the face has no inferior n. Every script in the Tinos paragraph is synthesized: smaller, raised
   or lowered. Neither paragraph's lines move apart for them. The `_` of `tide_gauge.csv` is a
   character.
2. Click on the page just after the 2 of H₂O and type 4: Source shows `H_{24}O`, the 4 in the
   subscript. Backspace removes it again.
3. Select the 2 of CO₂ and choose **Edit → Subscript** (Ctrl/Cmd+,): it was a subscript, so
   Source writes `CO2`. Choose it again and Source writes `CO_{2}`. Undo steps back through both.
4. Select May and choose **Edit → Superscript** (Ctrl/Cmd+.): Source writes `^{May}`. Undo.
   Select the n of `x_{n}` and choose **Edit → Superscript**: a script holds no other, so it is
   refused and Source is unchanged.
5. Write `a^{b^{c}}` in Source: the inner script is refused where it stands, "a superscript or
   subscript holds no other one". Undo.

The example is [scripts.litryn](../examples/scripts.litryn).

### Maths

Open **Maths** from the example gallery. Its maths is written in TeX's notation: `\( … \)` in a
line and `\equation(id){…}` on lines of its own, set in STIX Two Math, the release's maths face,
while the text stays in Tinos.

1. Inline maths stands in its line like a large letter: the line holding the quadratic's
   `\(ax^2 + bx + c\)` is no taller than the rest, but one holding a fraction grows to hold it.
2. Each equation is centred, its number at the right: the style `\style(for: \equation,
   numbering: arabic)` asks for them (equations are unnumbered by default), and `\ref(gauss)` in
   the text reads (2). The rotation's equation breaks its lines with `\\` and aligns their `=`
   with `&`; its one number stands at their middle.
3. Click on the page just after the hypotenuse's square root: the caret stops at its edge. Press
   Backspace: the whole `\(c = \sqrt{a^2 + b^2}\)` is removed in one step. Undo brings it back.
   Typing beside it goes into the text; the notation itself is edited in Source.
4. In Source, change `\frac{n(n+1)}{2}` to `\frac{n^2+n}{2}`: the page follows. Write `\sqr`
   instead of `\sqrt`: a problem is reported at `\sqr` (maths has no name like this), and the
   pages wait for a fix. Undo.
5. Put the caret on an empty line in Source and choose **Edit → Insert equation**: Source writes
   `\equation{}` with the caret inside; type `a + b`. Put the caret in a sentence and choose
   **Edit → Insert inline maths**: Source writes `\(\)` around the caret.
6. Open **Export**, run the preflight and export the PDF. Open it in a PDF reader and copy the
   hypotenuse's maths: it pastes as `c = \sqrt{a^2 + b^2}`, the TeX as written, and searching for
   `\frac` finds the equations that hold one. Each maths is a `Formula` whose alternative text is
   that TeX, which a screen reader reads, and whose associated file is its MathML (a reader of
   PDF 2.0's associated files, or the PDF's own objects, shows `formula-1.mml`: `<math …>` with
   `<msqrt>` for the root and the TeX as its annotation).
7. Open **Styles**, choose the style `plain` and the property **Maths font**: it is `STIX Two
   Math`, the release's maths face, which the style names with `math-font`. Type `Tinos` and
   apply: Tinos has no OpenType MATH table, so the first maths is a problem where it stands
   (math-font names a family of a declared `\font` with a MATH table) and the pages wait. Undo.
   Any family a `\font` declares with a MATH table can be named instead.
8. The last paragraph's footnote and the table below it hold maths as any paragraph does: the
   binomial in the note at the foot of the page, the table's header `\(2^n\)`.
9. The heading holds maths too, and the contents at the top sets it again in the contents' own
   size. In Source, change the heading's `b^2` to `b^3`: the heading and its contents entry follow
   together. Undo. The quote at the end holds an equation, indented with the quote and numbered
   (4) after the others. Write `x^{\(y\)}` in a sentence: maths in a prose script is refused
   where it stands (maths is not set here yet). Undo.
10. In the paragraph before the table, `\(\hat{p}\)` wears the face's own hat, while over
    `\(\hat{xy}\)` the hat stretches to a wider variant of the face, as does the tilde over
    `abc`; in Source change `xy` to `x`: the narrow hat returns. Undo. The subscript of `\(P_x\)`
    tucks under the P's corner by the face's kern, as does `\(R_\theta\)`'s in the rotation.
11. The paragraph after it squares a sum of four terms in maths longer than a line: it breaks
    after its `=`, as TeX breaks maths (after a relation or a binary operator, never inside a
    group, a fraction or a script), the `=` ending the line and not repeated. Click on the page
    just after its last term, on the next line: the caret stops there, at its end (no stop
    stands inside it). Click near the left end of its pieces on the first line: the caret
    stands before the maths; near their right end: after it, as on maths that is not broken.
    From before it press Shift+Right: the whole maths is selected, highlighted on both lines;
    Left and Right cross it in one step, and Up and Down never stop inside it. Click after its
    last term again and press Backspace: the whole maths is removed in one step. Undo. In Source, delete `+ 2ab + 2ac + 2ad + 2bc + 2bd + 2cd` from
    it: it fits, and stands unbroken in one line. Undo. Wrap the maths in `\nobreak{…}`: kept on
    one line it cannot fit: the story is reported overfull, which blocks export. Undo. In the
    exported PDF it is one `Formula`, its TeX copied once.
12. The next paragraph is justified (`\block(align: justify)`): each line but its last fills the
    measure, and the spaces beside the maths' `+`, `-` and `=` take their share of the width as
    its word spaces do, as TeX's medium and thick spaces stretch (the third line's maths stands
    visibly looser than the same maths would unjustified). In Source change `justify` to `start`:
    the lines end ragged and every maths space returns to its natural width. Undo. Write `\;`
    between two letters of a formula there: a thick space, which stretches too; `\,` and `\quad`
    never do.

The example is [maths.litryn](../examples/maths.litryn).

### Swatches

Open **Swatches** from the example gallery. `\let(harbour: (r: 31, g: 78, b: 121), rust: …, sand:
…, pale-harbour: \tint(harbour, amount: 25%))` names the colours once; shapes take them as
`fill: rust` or `stroke: (paint: rust, …)`, text as `\color(rust){…}` or a style's `color: harbour`,
and `(gray: 60%)` is a grey.

1. **Shared values** lists each colour with a chip of it and its resolved value,
   `rust = (r: 180, g: 80, b: 40)`.
2. With the frame tool, select the rust marker. Under its colour, the swatches are the document's
   colours and black and white: press **sand**. Source writes `fill: sand` on the marker, one
   Undo step. Undo.
3. Change rust's definition to `(r: 150, g: 40, b: 30)` and press **Change for all readers**: the
   marker, the tinted rule and the rust word all follow. Undo.
4. The sky is `sky: \linear-gradient([pale-harbour, \tint(harbour, amount: 60%)], angle: 90deg)`,
   darker upward. It is a swatch too: select the marker and press **sky** to fill it with the
   gradient; Undo. In Source, change `angle: 90deg` to `0deg`: the sky runs left to right.
   `\radial-gradient([sand, harbour])` would run from the centre to the corners. Exported PDF
   and SVG draw the same gradients.
5. A stroke takes a gradient as a fill does: the sun's ring is `stroke: (paint: dusk, width:
   2pt)`, rust below and sand above, spanning the box its line paints. Select the rule under the
   sand and press **dusk**: Source writes `paint: dusk` in its stroke, one Undo step. In Source,
   change dusk's `angle: 90deg` to `0deg`: the rule runs from rust to sand along its length and
   the ring from left to right. Undo both.
6. In Source, write `fill: (r: 300, g: 0, b: 0)` on the marker: problem 3059 at the 300. Write
   `width: rust` on the page: problem 3060, a colour where a length belongs. Give the marker
   `stroke: (top: sky)`: problem 3061, a box's edge is a line of one colour (its whole stroke
   may be a gradient). Undo each.
7. Text takes a gradient as its colour: the heading's style is `lead`, `color: tide`, with
   `tide: \linear-gradient([harbour, rust], angle: 0deg)`. A gradient spans its object's box, and
   text's object is the frame it stands in, so the heading runs from harbour at the legend
   frame's left edge towards rust, as the frame's own `fill: tide` would; widen the frame in
   Source and the heading's colours spread with it, though no letter moves. Open **Styles**,
   choose `lead` and **Text color**, type `dusk` and apply: Source writes `color: dusk`, one Undo
   step, and the heading runs from rust at the frame's foot to sand at its top. Undo. Give `lead`
   `underline: true` in Source: a line has one colour, so the underline needs its own paint, a
   located refusal at `true`; `underline: (paint: rust)` draws it. Undo. Exported PDF and SVG fill
   each letter with the same span.

The example is [swatches.litryn](../examples/swatches.litryn).

### Print colour

Open **Print colour** from the example gallery. `harbour` is CMYK, `(c: 90%, m: 45%, y: 0%, k:
25%)`; `sea-ink` is a spot ink, `(spot: "Harbour Blue", fallback: (c: 100%, m: 40%, y: 0%, k:
20%))`, and the water `shallow`, a 30% tint of it, is the same ink; `clay` is Lab, `(l: 58, a: 28,
b: 36)`. The page is the sRGB preview of each; the PDF carries the inks.

1. **Shared values** lists each colour as written and its preview, `harbour = (c: 90%, m: 45%,
   y: 0%, k: 25%) #1369bf` with a chip, and the water as `(spot: "Harbour Blue") 30%` and its preview.
2. With the frame tool, select the clay disc. The swatches under its colour include
   **sea-ink** and **shallow**: press **shallow**, and Source writes `fill: shallow`. Undo.
3. Type C `0`, M `60`, Y `80`, K `10` and press **Use CMYK**: Source writes `fill: (c: 0%, m: 60%,
   y: 80%, k: 10%)`, one Undo step. Type K `120`: the edit is refused and Source is unchanged.
4. Choose **Overprint** Fill: Source writes `overprint: fill`. The screen does not change, since
   overprint shows only in print. The harbour square's black stroke overprints already
   (`overprint: stroke`), and the caption, in the built-in black, overprints the tint behind it.
   Choose None to remove the option.
5. Text takes overprint too: the style `stamp` prints its words in the spot ink with
   `overprint: fill`. Open **Styles**, choose `lead`, then **Overprint in print**, type `fill`
   and press Apply: Source writes `\style(lead, overprint: fill, …)`, one Undo step. Type `none`
   and Apply: it is replaced in place; `none` knocks out even text in the built-in black. A
   word that is no overprint, `maybe`, is refused and Source is unchanged. Undo twice.
6. Open **Export…**. **Colour profile** says Device CMYK. Press **Choose CMYK profile…** and pick
   an ICC file of colour space CMYK: it is supplied as `profiles/NAME` and Source writes
   `\document(cmyk-profile: "profiles/NAME")`; the next PDF embeds it as the output intent its CMYK is in. A
   file that is no CMYK ICC profile is problem 3076. With the profile, a page that blends (add
   `\group(blend: multiply){…}` round the clay disc) blends in CMYK in the PDF: the caption's
   black stays on the black plate alone, where without a profile the page blends in RGB and the
   black prints built from all four inks. The screen blends in RGB either way.
7. Export the PDF. A viewer converting CMYK itself (Poppler, Acrobat) shows the black text and
   K100 slightly lighter than the screen, as it prints, and converts the CMYK colours its own way;
   the screen is a preview.
8. In Source, write `fill: (c: 120%, m: 0%, y: 0%, k: 0%)`: problem 3059 at the share; so is
   `c: 12.345%`, finer than an ink keeps (a hundredth of a percent). Remove the
   spot's `fallback:`: problem 3059 at the record. Write
   `\linear-gradient([harbour, (r: 10, g: 20, b: 30)])`: problem 3061, a gradient in two colour
   spaces. Undo each.

The example is [print-colour.litryn](../examples/print-colour.litryn).

### Print-ready

Open **Print-ready** from the example gallery: an A5 page with a sky in sRGB, a CMYK band
multiplied over it, a photograph, a route map drawn in SVG and text.
`\document(cmyk-profile: "resources/litryn-cmyk.icc")` names the press the inks are for. That
file is a small profile Litryn generates for an ideal press (`tools/icc_profiles.py`); a print
shop's own profile replaces it, under **Export…** with **Choose CMYK profile…**.

1. Export the PDF. The route map's lines, dots, block and north arrow are exactly `#000`, so with
   the profile they print as black ink alone (K100), as the text does, not as a four-colour black;
   the scale bar along its foot is `#222`, a near black, and stays as drawn. The screen shows the
   same black either way.
2. The band blends in CMYK, as the output intent characterises it: the text's black stays on the
   black plate. In Source, remove `cmyk-profile:` and export again: the band blends in RGB and the
   map's black is the sRGB black. Undo.
3. Under **Export…**, press **Download PDF/X-4**: the file `Print-ready-x4.pdf` is PDF/X-4, the
   format print shops ask for ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#pdfx-4)). Its output intent is
   the document's CMYK profile; the sky, the photograph and the map's near black are sRGB tagged
   with an sRGB profile rather than left as device RGB; the band still blends in CMYK; the title,
   author and description are its metadata, dated now. A preflight tool shows it as PDF/X-4; no
   press certification is claimed, and an external preflight has not been recorded. The ordinary
   **Download PDF proof** is unchanged.
4. Clear **Title** and apply: **Download PDF/X-4** is refused, writing nothing, and lists
   *PDF/X-4 needs a title* (problem 3227); its **Show in source** selects the `\document`, where a
   title is written. Remove `cmyk-profile:` too and it also lists 3225 there; a profile that is
   not a press profile is 3226, with **Show in source** at the option. A press profile of ICC
   version 4.3 or 4.4 is not refused: the file downloads, and the dialog lists warning 4020 with
   the version and **Show in source** at the option, since the print shop's preflight should
   confirm it ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#pdfx-4)). Undo. On
   the command line, `litryn compile print-ready.litryn -o press.pdf --pdf-standard x4` writes
   the same, dated by `SOURCE_DATE_EPOCH` when set, and exits 7 with each reason where it stands
   (a placed PDF page that paints in device RGB, as the [Placed PDF pages](#placed-pdf-pages) example's do, is 3229 at its
   `\image`).

The example is [print-ready.litryn](../examples/print-ready.litryn).

### Shapes

Open **Shapes** from the example gallery: a sky that is a page-sized `\rectangle(area: page, fill:
dusk)` with a gradient, a sun that is an `\ellipse` filled with sand, a panel filled with a tint
and stroked in rust, an outlined ellipse with `stroke: (paint: rust, width: 2pt)`, a thin
`\line(x:, y:, to: (x:, y:), stroke: …)`, and two `\path`s: a star of straight segments from a
`\move` to a `\close`, and an open wave of `\to(…, via: (x:, y:))` curves, each passing through its
`via` point. At the top left, outlines: `\let(leaf: \intersect{…}, porthole: \ellipse(…))` names
two geometry values, which paint nothing by themselves; `\leaf(x:, y:, fill:)` draws the leaf
twice, a ring is `\subtract(fill: sand){…}` of a small ellipse from a large one, and a group with
`clip: porthole` shows two rectangles through a circle.

1. Choose **Select objects**, then the **Draw ellipse** tool, and drag on the page: Source writes
   `\ellipse(x: …, y: …, width: …, height: …, fill: (r: 49, g: 92, b: 199))`, filled and with no id,
   one Undo step. **Draw rectangle** writes `\rectangle(…)` the same way, and **Draw line**
   `\line(x: …, y: …, to: (x: …, y: …), stroke: …)`, its `to:` the run from its start (a line's
   own coordinates start at its `x` and `y`), black-stroked 1pt unless written.
2. Select the new ellipse: **Publication → Graphics** lists it as **Ellipse** and its `#N`. Set
   its Red to `200` and apply: the channel changes in place. Press the **rust** swatch: Source
   writes `fill: rust`, one Undo step. Undo both.
3. In Source, add `stroke: rust` to the new ellipse: it is outlined over its fill, 1pt. Change it to
   `stroke: (paint: rust, width: 3pt)`, then `fill: none`: only the outline paints. Remove both: the
   ellipse paints nothing. Undo.
4. In Source, write `\rectangle(x: 1in, y: 1in, fill: sand)`: problem 3014, a rectangle needs its
   width and height. Write `kind: line` or `id: sun` on a shape: unknown options. Undo each.
5. Click the star: the canvas selects it, and **Publication → Graphics** and **Layers** list it as
   **Path**; **Reveal** shows its `\path(x: 74mm, y: 114mm, …){…}` in Source. Press the **rust**
   swatch: Source writes `fill: rust`, one Undo step. Drag the star: only its `x:` and `y:` change,
   its segments staying as written; its corner handle refuses, since a path takes its size from its
   segments. Undo both.
6. In Source, add `\close` after the wave's last `\to`: the wave closes back to its start. Put a
   `\move(x: 0mm, y: 0mm)` alone at its end instead, or a `\to` straight after a `\close`, or a
   `\move` in the page's body outside any `\path`: problem 3066, located at that segment. Undo each.
7. Click either leaf: **Layers** and **Publication → Graphics** list it as **leaf**, and the ring
   as **Subtract**. Drag the sand leaf: only its `x:` and `y:` change. Press the **rust** swatch:
   Source writes its `fill: rust`. Group the ring with Layers' **Group**: it moves inside a
   `\group{…}` like any shape. Undo each.
8. In Layers, under the sources, give **leaf** the name `petal` and press **Rename**: the `\let`
   name and both `\petal(…)` calls change together, one Undo step. Choose **Convert to path** on
   it: its value becomes a `\path{\move(…) \to(…) … \close}` of the same rings, and both leaves look
   the same. Undo both.
9. Select the clipped group: its **Clip** choice in Layers lists `leaf`, `porthole` and, on a group
   with a box, `bounds`. Choose `leaf`: Source writes `clip: leaf`. In Source, give the porthole
   `fill: rust` inside its `\let`: problem 3016, an outline paints nothing. Write `clip: (width:
   22mm, height: 22mm)`: problem 3015, a record is no geometry. Undo each.

The example is [shapes.litryn](../examples/shapes.litryn).

### Lines

Open **Lines** from the example gallery. Every line is one kind of value: a stroke is a paint, a
`\let` line's name, or a record of the parts its shape takes, merged by part with the default
line (1pt, solid, butt caps, mitred joins, centred, no arrowheads). The rust box is stroked 3pt
`align: inside` and the ink box `align: outside`, so both keep their drawn size; the ellipse is
dotted with round caps; the zigzag `\path` ends in an arrow; `hairline` and `leader` are lines
named with `\let`; and the caption's words are underlined with a line record, struck with the
dashed rust line of the style `cut` and overlined with `hairline`.

1. Select the dotted ellipse: **Publication → Graphics** shows its **Stroke width (pt)** `1`, Dash
   **Custom** (its `[1pt, 2pt]` is no preset), Cap **Round**. Choose Dash **Dashed**: Source
   writes `dash: [3pt, 2pt]` in place, one Undo step. Choose Cap **Butt**: the part is removed,
   since butt is the default. Undo both.
2. Draw a line with **Draw line** (its stroke is written as a colour), then set its **Stroke
   width (pt)** to `0.5` and press Enter: the colour becomes the record's paint, `stroke: (paint:
   (r: …), width: 0.5pt)`. Choose End **Arrow** and Start **Circle**: each is added to the record.
   Set them back to **None** and the width to `1`: each part goes, and the record left with its
   paint alone becomes that paint again. Align is off for a line, and Start and End are off for a
   rectangle or an ellipse.
3. Select the inside-aligned box and choose Align **Outside**, then **Center**: the stroke moves
   outward, then onto the outline; each change is one Undo step. Select the zigzag and choose
   Align **Inside**: refused, since its outline is open, and Source is unchanged.
4. Select the hairline: its stroke controls are off, because `stroke: hairline` is a line's name.
   In Source change the `\let` to `hairline: (paint: rust, width: 0.5pt)`: the line follows. Write
   `fill: hairline` on a box: problem 3035, a line is no paint.
5. In Source write `stroke: (paint: ink, align: inside)` on a `\line`, `stroke: (paint: ink, end:
   arrow)` on a `\rectangle`, or `dash: [0pt]`: problem 3067 at that part. Write `align: outside`
   on the zigzag after giving it `\close`, with no fill: problem 3068; add `fill: sand` and it
   draws. Write `start: arrow` on a closed path: problem 3069. Undo each.
6. In the caption, `\format(underline: (paint: rust, width: 1pt, offset: 2pt)){…}` draws a rust
   line one point wide, its centre two points below the baseline. Change it to `underline: rust`:
   the face's own line, in rust. Wrap a word inside it in `\format(underline: (width: 0.5pt)){…}`:
   that part merges with the rust line around it. `underline: (dash: [1pt, 1pt])` dots it: a text
   line takes paint, width, offset and dash, each dash a rule of its own from the run's left edge;
   `underline: (cap: round)` is refused at its value. Undo each.
7. "A dashed strike" is the style `cut`, `strike: (paint: rust, width: 0.75pt, dash: [2pt, 1pt])`.
   Open **Styles**, choose `cut` and the property **Strike**, type `(paint: ink, width: 0.5pt)` and
   press **Apply**: Source writes that line in place of the dashed one, one Undo step, and the
   strike is solid ink. Type `(paint: ink; width: 1pt)` and Apply: refused, Source unchanged.
   Close Styles and Undo. `\strike{…}` is `strike: true`, the face's line; `strike: false` clears
   an inherited one. An overline is a line the same way: the caption's `overline: hairline` is the
   `\let` line, 0.25pt in ink at the face's ascender, and `offset:` moves it (negative is above the
   baseline).
8. "an outlined word" is the style `outlined`, `color: sand, text-stroke: (paint: rust, width:
   0.5pt, join: round)`: each glyph's outline is stroked over its sand fill, centred on the
   outline, by a pen half a point wide on the page whatever the glyph's own scale. In **Styles**
   choose `outlined` and the property **Text stroke**, type `(paint: ink, width: 1pt)` and press
   **Apply**: Source writes that line in place, one Undo step, and the strokes are a point of ink,
   mitred. Type `true` and Apply: refused (a text-stroke is a line or `none`, no Boolean), Source
   unchanged. Close Styles and Undo. A paint left out is the text's colour, `text-stroke: none`
   clears an inherited one, and `overprint: stroke` or `both` overprints the stroke in the PDF. In
   Source, `text-stroke: (dash: [1pt, 1pt])` is refused at its value: a text-stroke takes paint,
   width and join. Put the caption's frame in a `\group(shadow: (blur: 2mm))`: problem 3131, a
   shadow is not yet drawn from stroked text. Undo.
9. Go to the second page, `edges`. On a box `stroke:` may be a record of its edges, each a line,
   and the corners may be rounded too: the sand panel's 3pt rust top runs on along both rounded
   top corners and stops at each arc's middle, on the corner's diagonal, where the hairline
   bottom's arcs stop too; the bracket's three alike edges (`bracket`, inside, named with `\let`)
   are one line turning its two rounded corners whole. Select the note's frame under
   **Publication → Frames**, choose **Edge** Left and **Edge stroke** `rust`: Source writes
   `stroke: (top: hairline, bottom: hairline, left: rust)`, one Undo step, and the rust left edge
   runs from the bottom-left arc's middle up to the top-left's. Set **Corner (pt)** to `0`: every
   edge meets its neighbour at the square corners. Undo both. In Source change the panel's top
   edge to `(paint: rust, width: 40pt, align: inside)`: the line, shifted 20pt in, is past the
   6mm radius, so it meets the corners' diagonals instead of an arc. Undo.
10. The aside beside the bracket is a `\block(aside)`, a paragraph box whose style names its
    `corner: soft`, `stroke: rules` and `inset: pad`, records written once in a `\let`: a name
    reads exactly as the record written in its place. Under **Publication → Shared values**, change
    `soft` to `(top-left: 3mm, top-right: 3mm, bottom-right: 3mm)` and press **Change for all
    readers**: Source rewrites the `\let`, one Undo step, and the aside's rust top turns down into
    its new top-right arc. In Source change `rules`'s bottom to `(paint: rust, width: 1pt)`: the
    bottom edge follows. Undo each.

The example is [lines.litryn](../examples/lines.litryn).

### Boxes

Open **Boxes** from the example gallery. `corner:` rounds a rectangle or a frame: one length for
every corner, or a record of the corners it names, the others square. A radius larger than half
the box's shorter side is drawn at half of it. A frame has its own `fill:`, `stroke:` and
`corner:`, painted behind its text and never passed to it.

1. Select the sand box: **Publication → Graphics** shows **Corner (pt)** `11.3386` (its `4mm`).
   Set it to `10` and press Enter: Source writes `corner: 10pt` in place, one Undo step. Set it to
   `0`: the option goes and the corners are square. Undo both. Choose **Corners** Top right: the
   field shows that corner's radius, `11.3386`. Set it to `0`: Source writes the record of the
   corners, `corner: (top-left: 4mm, bottom-right: 4mm, bottom-left: 4mm)`, the others as written,
   one Undo step; set it back to `4` and `top-right: 4pt` is added after the others. Undo both
   and choose Corners **All**. Select the rust leaf: its corner is a record, so with All the
   field is empty, marked per corner, and writing a radius replaces the record; with Bottom right
   it shows `34.0157` (12mm) and `0` takes that corner out of the record.
   The stroked stadium is a rectangle whose `corner: 30mm` is drawn at half its height, 12mm.
2. The two-tone card is a group with `clip: card`, a rounded rectangle named with `\let`. In
   Source change the `\let`'s `corner: 6mm` to `corner: (top-left: 6mm)`: the clip follows, with
   one rounded corner. Undo.
3. Select the note's frame. Its inspector shows **Fill** `paper-tone`, **Stroke** `rust`,
   **Stroke width (pt)** `1` and **Corner (pt)** `8.5039`. Choose Fill **sand**: Source writes
   `fill: sand` over the written fill. Choose Stroke **ink**, set Stroke width to `2` and Corner to
   `6`: each is one edit of the `\frame`, one Undo step, and the text keeps its lines, since the
   paint never reaches it. Choose Stroke **None**: `stroke:` is removed and Stroke width turns off.
   Undo each. Choose **Corners** Bottom left and set `0`: the frame's corner becomes
   `(top-left: 3mm, top-right: 3mm, bottom-right: 3mm)`. Undo. In **Layers**, **Hide** on
   `note` takes its fill and stroke from the view with its text; **Show** brings them back, and
   Source never changes.
4. Draw a text frame with **Draw text frame** and give it Fill **white**: Source adds
   `fill: white` after its id. Set Stroke width first and it is refused, since the frame strokes
   nothing yet; choose a Stroke, then the width.
5. In Source write `corner: -2pt`, `corner: (top: 2pt)` or `corner: (top-left: 1pt, top-left:
   2pt)` on a rectangle: problem 3070, located at what is wrong. Write `corner: 2pt` on an
   `\ellipse`: it is an unknown option there. Write `stroke: (paint: ink, end: arrow)` on the
   frame: problem 3067, a frame's stroke takes no arrowheads. Undo each.
6. Go to the second page, `rules`. The pull quote's frame is ruled above and below by
   `stroke: (top: hairline, bottom: hairline)`, a record of its edges; the dashed rule under the
   left box is its `bottom` edge alone, and the right box's three alike edges are drawn as one
   bracket meeting at its corners, each moved half its width inside. Select the quote's frame: its
   **Stroke**, **Stroke width** and **Corner** are off, since its stroke is by edge. Choose **Edge**
   Bottom: **Edge stroke** shows the line as written and both edge controls are off, since the
   edge is the line named `hairline`, changed at its `\let`. Choose Edge **Left** and Edge stroke **rust**: Source adds `, left: rust` after the
   bottom edge, one Undo step. Choose Edge stroke **None**: the edge goes again. Undo both.
7. Select the left box under **Graphics** and choose Edge **Bottom**, then set Edge width to `3`:
   Source writes `width: 3pt` into the bottom edge's record. Choose Edge **Top** and Edge stroke
   **ink**: Source adds `, top: ink`. On the first page, select the sand box (stroked by one line,
   rust, with a rounded corner), choose Edge **Bottom** and Edge stroke **ink**: the choice writes
   `stroke: (top: (paint: rust, width: 1.5pt), right: …, bottom: (paint: ink, width: 1.5pt),
   left: …)`, the line written out for each edge, the bottom's paint changed; the ink bottom stops
   at the middles of the rounded corners beside it, where the rust edges meet it. Undo each.
8. In Source write `stroke: (top: ink, paint: rust)` or `stroke: (top: ink, top: rust)` on a
   rectangle: problem 3071, located at what is wrong.
   Write `stroke: (top: ink)` on an `\ellipse`: it is no paint there. Undo each.
9. The two boxes at the foot of `rules` take records named with `\let`: `corner: leaf` and
   `stroke: ruled`, where `\let(leaf: (top-left: 12mm, bottom-right: 12mm), ruled: (top:
   hairline, bottom: hairline))`. In Source change leaf's `top-left: 12mm` to `4mm`: the sand box
   follows. Select the ruled box and choose Edge **Left**, then Edge stroke **rust**: refused,
   Source unchanged, since its edges are the record named `ruled`, changed at its `\let`. Write
   `ruled: (top: hairline, width: 2pt)`: problem 3071 at the `width`. Undo each.
10. On the first page select the rust leaf under **Graphics**: it strokes nothing, so **Stroke**
    shows None and **Stroke width (pt)** is off. Choose Stroke **ink**: Source writes
    `stroke: ink` at the start of its `\rectangle`, one Undo step, and Stroke width turns on; set
    it to `2` and the stroke becomes `(paint: ink, width: 2pt)`. Choose Stroke **None**: the
    option goes. An ellipse takes a stroke the same way, a gradient too; the stadium's stroke,
    a record, shows as written in Source, and choosing a paint replaces its paint alone. Undo
    each.
11. Select the stadium and press **Duplicate** (or Ctrl+D): Source copies its own
    `\rectangle(…)` onto the next line, a quarter inch right and down (`x: 1287in / 508`, exact),
    with its `corner: 30mm` and its whole stroke record kept, one Undo step; a path keeps its
    segments and a boolean its shapes. A shape in a turned or
    scaled group moves in its group's coordinates, as a move does; a shape a group arranges
    refuses, since the arrangement places it. Undo.

The example is [boxes.litryn](../examples/boxes.litryn).

### Callouts

Open **Callouts** from the example gallery. A paragraph box is a style: `fill:`, `stroke:`,
`corner:` and `inset:` on a paragraph's style, or on a `\block`, draw a box behind its text, and
`box-width:` says how wide. Paragraphs side by side with the same box share one.

1. The first callout's two paragraphs share one rounded box. The long callout breaks to the next
   page: its first part is open at the page's foot (square corners, no edge) and the second at
   the next page's head, with the rounded corners where the box starts and ends.
2. Open **Publication → Edit style — all references**, choose the style `callout`: it reports
   *This style's box sets fill, stroke, corner, inset.* Set **Inset (pt)** to `6` and press Enter:
   Source writes `inset: 6pt` in place of `3mm`, one Undo step, and every callout's lines narrow
   and move in, its box growing round them. Undo.
3. Choose `ruled` and set **Rule below** to `rust`: its box gains a bottom edge, written
   `stroke: (top: (paint: rust, width: 1.5pt), bottom: rust)`. Set **Below (pt)** to `2`: the
   bottom edge becomes `(paint: rust, width: 2pt)`. Undo both.
4. Choose `tag` and set **Box width** to **Column**: `box-width: text` goes and its box spans the
   column; choose **Text** again. Choose `short-rule`, set **Box width** to **Length** with
   **Width (pt)** `144`: the rule above it is two inches long. Undo each.
5. Choose `sidebar` and set **Box fill** to `rust`, then **None**: the fill is replaced, then
   removed. Undo both.
6. In Source write `corner: 2mm` into the `ruled` style: the ruled paragraph's rule turns down
   into its two rounded top corners, each half an arc, since an edge's line runs along a rounded
   corner's arc to its middle. Undo. Write `box-width: wide`: problem 3072. Write
   `\format(fill: sand){…}` in the text: the box is a paragraph's, so the option is refused there.
   Undo each.

The example is [callouts.litryn](../examples/callouts.litryn).

### Spread

Open **Spread** from the example gallery: a `\spread` of two 6in × 9in pages and a photograph
written once in spread coordinates, `x: 0.75in` with a width of `10.5in`, so it runs across the
spine onto the second page. The document declares the layers `art`, `text` and `notes`.

1. The canvas shows the spread's two pages side by side, meeting at the spine; each keeps its own
   frame of text. **Pages** marks the first page *spread* and the second *beside*.
2. Each page's tint is written `area: bleed`, yet it stops at the spine: a spread's pages bleed
   only on their outer edges. Export PDF: the bleed boxes of both pages open outwards only.
3. The dark caption band is a child of the spread on the `notes` layer, so it paints over the
   pages' own frames although they are written before it; the tints, on `art`, paint under all.
4. The third page is the paginate `notes`. The map spread is written in its text, after the first
   paragraph: it stands after that page, as pages four and five, side by side, and the text goes
   on as though it were not there.
5. **Pages → Layers → Document layers** lists each layer with how many objects are on it and on
   which pages. **Hide** on `art` hides the tint of every page at once; **Lock** keeps every page's
   objects on it from being picked on the canvas. Both stay in this workspace:
   Source does not change. A paginate's text is its own row and is hidden by its own **Hide**.
   Show and unlock it again.
6. **Pages → Layers** on a spread page lists the spread's children read-only, one row for each
   layer they paint on, *spread children (from the spread) · text* and *… · notes*, each in its
   layer's place among the page's own rows.
7. In Source, change the image's `x` or width: both pages follow. Write `arrange: column` on the
   first spread: the second page now stands under the first, and the photograph's second part moves
   with it. Undo.
8. The map spread's pages are written `\page{…}`, with no id: nothing names them. **Pages** lists
   them by number like any page. Delete the id of `\paginate(notes, …)` in Source: Pages now
   calls its page *Page 3 · Paginate 1 · 1*, and **Edit pages** still edits it,
   writing no id. Undo.

The example is [spread.litryn](../examples/spread.litryn).

### Facing pages

Open **Facing pages** from the example gallery. `\document(binding: left)` gives every page a
side: page 1 is a right page, page 2 a left, and so on (`first-page: left` would start on the left).

1. **Pages** lists each page with its side. The margins are `(inside: 22mm, outside: 14mm)`: on a
   right page the text starts 22mm from the left edge, on a left page 14mm, so each spread is
   symmetrical about its spine.
2. The folios are decorations by side, `(left: [folio-left], right: [folio-right])`, each at its
   page's outer corner; `first:` on a paginate would still win on its first page.
3. Each `\heading(level: 1)` starts a chapter on a right page (`break-before: right` in its
   style). The first chapter fills one page, so page 2 is a blank page, marked **blank** and
   read-only in **Pages**: it paints nothing, not even a folio. Page 3 opens the second chapter
   and is marked **opens**: the paginate's `first: []` gives it no folio, as on page 1.
4. In Source, delete the line `\heading(level: 1){Spreads}`: the second chapter's text runs on
   from page 1, and the blank page is gone. Undo, and it returns.
5. In Source, change `binding: left` to `binding: none`: `inside` is refused at the margin record,
   since without a binding pages have no sides (a `left` or `right` break is problem 3175 for the
   same reason). Undo.

The example is [facing-pages.litryn](../examples/facing-pages.litryn).

### Page numbers

Open **Page numbers** from the example gallery. Every page counts in page order: the cover is page
1 and shows no number (`numbering: none`), the preface is page ii (its paginate's `numbering:
roman`), and the chapter starts again at 1 (`start: 1`).

1. The chapter's folio is `Page \page-number of \page-count`: Page 1 of 2, Page 2 of 2.
   `\page-count` prints the last page's label.
2. **Pages** marks each page whose label is not its place: page 1 · no number, page 2 · ii. Choose
   the preface page: **Page numbering** names its paginate, `front`. Set **Numbering** to
   **I, II, III** and press **Apply**: Source writes `numbering:upper-roman` there and the folio
   reads II. Undo.
3. Choose a chapter page, set **Numbering** to **Format…**, type `x-{n}` and apply: the chapter's
   folios read Page x-1 of x-2. A format has text only before the number; `{n:i}` would count it in
   roman numerals. Enter 5 in **Start at** and apply: the chapter counts from x-5. Undo both.
4. Type a few paragraphs at the end of the chapter until it needs a third page: every folio's count
   changes to 3.
5. **Export… → Download PDF proof** and open it: the reader's page box shows the same labels (the
   PDF's `/PageLabels`), so going to page ii finds the preface.

The example is [page-numbers.litryn](../examples/page-numbers.litryn).

### Running heads

Open **Running heads** from the example gallery. Each chapter is a paginate: its opening page has
only the folio (`first:`), every other page (`rest:`) a head and the folio. The heads and folios
are read-only on the page; they are read from where the headings were set, after layout.

1. Page 2's head reads The river on the left and 1.3 The ford on the right: the chapter is the
   last level-1 heading on an earlier page of its paginate, and the section the first level-2
   heading that begins on the page (`which: first`). The folio reads Page 2 of 6.
2. In Source, rename `The ford` to `The paved ford`: page 2's head follows. Rename the chapter
   `The banks` to `The two banks`: page 4's head follows. Undo both.
3. Click into a head on the page: it is no caret position, and typing there changes nothing.
4. Add two paragraphs at the end of the first chapter until it needs a third page: the sections
   move, every head shows the section now current on its page, and every folio counts seven
   pages. Undo.
5. **Publication → Decorations**: choose the artwork `head` and its text frame `section`, set
   **Heading level** to 2, **Which heading** to **Last on the page** and **Shows** to **Title**,
   and press **Insert running head**: Source writes `\ref(\heading(level: 2), which: last, show:
   title)` at the end of the frame's text, one Undo step, and each head adds the last section on
   its page. Undo. Choose the artwork `folio` and press **Insert page count**: Source writes
   `\page-count` after the folio's text. Undo.
6. In Source, write `\ref(\heading(level: 1), show: title)` in a chapter's own text: it is refused
   at `\heading(level: 1)`, since a running head there could move the text it reads. Undo.

The example is [running-heads.litryn](../examples/running-heads.litryn).

### Tabs

Open **Tabs** from the example gallery. `\tab` is a tab character: the text after it starts at its
paragraph's next stop, measured from the line's start.

1. The programme's four rows line up in three columns: the `programme` style sets
   `tab-stops: [18mm, 55mm]`, and each row is one paragraph with two `\tab`s.
2. In Source, change the first stop to `30mm`: every row's second column moves together. Undo.
3. The numbered steps set only `tab-size: 10mm`: step 2 has two tabs and starts its text at 20 mm,
   step 3 three tabs, at 30 mm.
4. Put the Source caret after `9:00 ` and choose **Edit → Insert tab**: Source writes `\tab ` and
   the text after it moves on to the next stop. Undo.
5. The costs set `tab-stops: [(at: 60mm, align: center), (at: 95mm, align: decimal)]`: the
   middle column is centred on 60 mm and every price stands on its decimal point at 95 mm, 12.00
   and 125.00 alike. Change the last stop to `(at: end, align: end)`: the prices end at the right
   edge instead. Undo.
6. Write `tab-stops: [55mm, 18mm]` in the programme style: it is refused, located at `18mm`,
   since stops increase (problem 3078). Undo.
7. The timetable's style is `tab-stops: [(at: end, align: end, leader: ". ")]`: each time ends
   at the right edge and the gap before it is filled with dots and spaces in the text's own font.
   The dots of every row stand in the same columns, whatever the length of the place's name.
8. Type more of a place name in the timetable: its dots give way, whole repetitions only, and the
   time does not move. Click into the dots: the caret stands before or after the tab, never among
   them. Undo.
9. In Source, change the timetable's leader to `"_"`: the gaps become a rule of underscores.
   Write `leader: ""` instead: it is refused, located at the empty text, since a leader is one to
   eight bytes on one line (problem 3078). Undo.

The example is [tabs.litryn](../examples/tabs.litryn).

### Drop caps

Open **Drop caps** from the example gallery. `drop-cap: 3` on a paragraph's style sets its first
letter three lines deep.

1. The opening paragraph's O stands at the left edge: its top is level with the capitals of the
   first line and its foot sits on the third line's baseline. The first line holds it; the second
   and third start after it, and the fourth runs the full width again. The cap is bold and red:
   the `opening` style also sets `drop-cap-style: capital`.
2. Click just before the O and type `W`: the W becomes the cap and the O joins the first line's
   text. Press Backspace: the O is the cap again. Click after the cap: the caret stands at its
   right edge, at the first line's height.
3. The chapter paragraph sets `drop-cap: 2, drop-cap-letters: 4`: "When" is two lines deep and
   the text starts after it. The short paragraph, "A short one.", is one line, yet the next
   paragraph starts below its three-line cap.
4. Open **Styles**, open **Edit style — all references**, choose `opening` and the property
   **Drop cap (lines, 1 to 10)**, enter `2` and choose **Set local value**: Source writes
   `drop-cap: 2` in place of `drop-cap: 3`, one Undo step, and both capped paragraphs recompose.
   Choose **Use inherited value**: the option goes and the caps with it. Undo both.
5. In Source write `drop-cap: 12` in the `opening` style: it is refused, located at `12`, since a
   cap is 1 to 10 lines deep (problem 3079). Write `drop-cap-style: missing`: refused, located at
   the name, since no style has it. Undo each.

The example is [drop-caps.litryn](../examples/drop-caps.litryn).

### Balanced columns

Open **Balanced columns** from the example gallery. `column-balance: true` on the `notes`
paginate sets the two columns of its last page to an even height; the summary page's frame sets
its three columns the same way. `column-rule:` draws a line down each gutter: the paginate's is
`hairline`, a grey `\let` line, on both pages; the frame's is dashed.

1. Page 1 is full. On page 2 the left and right columns end level with each other, instead of the
   left one filling first. The summary page's frame holds its heading and two lines in its first
   column and four lines in each of the others, at the top of the tall frame.
2. In **Pages → Edit pages** choose the `notes` paginate and the property **Balance columns**,
   clear **Balance the last page's columns** and apply: Source removes `column-balance: true`
   from the paginate, one Undo step, and page 2 fills its left column first. Check the box and
   apply again: Source writes `column-balance:true` and the columns are even again. Undo both.
3. Choose **Select objects** (↖) in the toolbar and click the summary frame on page 3, clear
   **Balance columns** in its properties and choose **Apply columns**:
   Source removes the option from that `\frame`, and its text fills the first column. Undo.
4. Balancing moves only where each column ends: the lines keep their breaks. In Source add a
   sentence to the last paragraph: page 2 balances again with the new lines. Write `orphans: 4`
   in `basic`: the columns balance at the least height that leaves no paragraph fewer than four
   lines at a column's foot. Undo each.
5. In Source write `column-balance: 1` on the paginate: it is refused, located at `1`, since the
   option is `true` or `false`. Undo.
6. With the summary frame selected, choose **Column rule** `black`: Source writes `column-rule:
   black` in place of the dashed line, one Undo step, and both gutters hold solid black rules.
   Choose **None**: the option goes and so do the rules. Undo both. In Source write `column-rule:
   (paint: black, end: arrow)` on the paginate: refused at `end`, since a column rule takes paint,
   width, dash and cap. Undo.

The example is [column-balance.litryn](../examples/column-balance.litryn).

### Styles: one cascade

Open **Styles** from the example gallery. Every element takes its properties from one cascade:
its own options, then its own `style:`, then the `for:` styles that match it, the most specific
first, then what it inherits.

1. The title is `\heading(level: 1, align: center, tracking: 0.05em){…}`: its own options centre
   and track it, and its `for: \heading` style makes it bold and sets the space after it.
2. The numbered list is `\list(kind: numbered, style: steps)`: the `steps` style numbers its
   items `(1)`, `(2)`, `(3)` and colours them, and the `for: \list(kind: numbered)` style sets the
   space after each item. The third item's own `italic: true` comes before its list's style.
3. Put the Source caret in the `\list(kind: numbered, style: steps)` header, open **Styles**,
   choose **quiet** under Named style and press **Apply to heading or list at source caret**:
   Source reads `style: quiet`, the items are small and grey and their numbers fall back to
   `1.`, `2.`, `3.`, one Undo step. With the caret in an `\item` header the item takes it.
4. The indented paragraph is `\block(start-indent: 12mm, leading: 18pt){…}`: a block's own
   paragraph properties come before its style's.
5. A style sets properties only: add `level: 2` to the `steps` style and Problems says an
   identifying option is written on the element or in `for:` (3167). Add `\let(quiet: 2mm)` and
   Problems says another declaration already has this name (3168).
6. The last paragraph writes `12\space(thin) 500`: the ordinary space beside the thin space
   merges into it, so the digits stay one thin space apart.
   The table after it takes its 10pt text and its outer rule from
   `\style(for: \table, …)`: change its `font-size` and every table follows; `for: \row` styles
   every row the same way.
7. Page 2 shows object styles: the rectangle and the note frame take `style: boxed`, its fill,
   stroke and corner, and the frame takes its inset from `\style(for: \frame, inset: 6pt)`; the
   group's `style: lifted` gives it a shadow. Choose **Select objects** (↖) and click the note
   frame: **Object style** shows **boxed**. Choose **None** and press **Apply style**: Source
   loses `style: boxed` from the frame's call and the frame turns plain, one Undo step; Undo.
   The frame inspector says **From its style: fill, stroke, corner**: those values are boxed's.
   Set **Stroke width (pt)** to `2`: Source writes boxed's line on the frame with that width,
   `stroke: (paint: (r: 40, g: 70, b: 120), width: 2pt)`, and the style and the rectangle stay
   as they were, one Undo step. Choose **Corners** Top left and set `12`: the frame gains
   `corner: (top-left: 12pt, top-right: 4pt, bottom-right: 4pt, bottom-left: 4pt)`. Choose Fill
   **None**: `fill: none` on the frame. Undo each.
8. Choose **boxed** and press **Edit style**: Styles opens on its declaration, where changing
   its fill changes the rectangle and the frame together.
9. The small square on page 2 takes its fill, `wrap: bounds` and `wrap-gap: 2mm` from
   `\style(clear, …)`, and the frame beside it sets its text round it. Click the square: Object
   style shows **clear** and the inspector's **Wrap** reads its style's wrap. Choose **None** and
   press **Apply style**: the square loses its style, its fill and its wrap, and the text runs
   straight, one Undo step; Undo. Writing `wrap: none` on the square itself would turn the wrap
   off for it alone; a style's `wrap-gap` without a `wrap` is ignored. With the square selected,
   the inspector's **Wrap** set to **None** writes the square's own `wrap: none` and keeps its
   style. An image or an artwork's use on a page takes **Object style** the same way: the orange
   disc below the square is a use of `\artwork(badge)` styled `clear`, so the text goes round it
   too, and `\style(for: \image, …)` styles every image.

The example is [styles.litryn](../examples/styles.litryn).

### Counters

Open **Counters** from the example gallery.

1. The two lists at the top are `\contents(\figure(kind: plate), page-numbers: true)` and
   `\contents(\figure, page-numbers: true)`: each lists one kind of figure with its page.
2. Figures read `Figure 1.1` and `Figure 2.1`: `for: \figure` sets `numbering: "Figure {1}.{n}"`
   and `reset-at: \heading(level: 1)`, so they restart at each chapter. Plates are
   `\figure(kind: plate)` and count apart, `Plate I`, `Plate II`, with `reset-at: none`.
3. The sections read `1.1` and `2.2`: `\style(for: \heading(level: 2), reset-at: none)` keeps
   their count across chapters. Write `reset-at: page` instead and Problems says it waits
   (3171).
4. Put the Source caret in the `\list(kind: numbered)` header, open **Pages → Outline**, choose
   **i, ii, iii** under **List numbering** and press **Number list at source caret**: Source
   writes `numbering: roman` into the list and its items read i., ii., iii., one Undo step.
5. On an empty line, **List of figures** inserts `\contents(\figure, page-numbers: true)`.
6. With the caret still in the list header, enter `4` under **Marker gap (pt)** and press
   **Set marker gap**: Source writes `marker-gap: 4pt` and the numbers stand 4 points from the
   items' text, one Undo step. A bulleted list takes **Marker** too, `marker: "–"`.

The example is [counters.litryn](../examples/counters.litryn).

### Tracking

Open **Tracking** from the example gallery. `tracking` is fixed letter spacing, an em length of
the text's own size: `tracking: 0.1em` at 18pt puts 1.8pt after each letter.

1. The title, `HARBOUR NOTES`, is centred with `tracking: 0.1em`: its letters stand apart, and the
   line is still centred, because a line's last letter takes no spacing. The label before the
   first paragraph is 8pt with `tracking: 0.15em`; the word space after it takes none, the letter
   before it does.
2. The `open` paragraph (`tracking: 0.03em`) holds fewer words on each line than it would without
   tracking, and the `tight` one (`tracking: -0.02em`) more: tracking is in the width every line
   break measures.
3. Click between the T and the E of `NOTES`: the caret stands just before the E, after the T's
   spacing. Drag across `NOTES`: the selection covers the letters and the spacing between them.
4. Open **Styles**, open **Edit style — all references**, choose `open` and the property
   **Tracking (em, -0.1em to 1em)**, type `0.06em` and choose **Set local value**: Source writes
   `tracking: 0.06em` in the `open` style, one Undo step, and the paragraph re-breaks. Type `2em`
   instead: it is refused, and Source is unchanged. Undo.
5. In Source write `tracking: 2pt` in the `label` style: it is refused, located at `2pt`, since
   tracking is an em length. Write `tracking: 1.5em`: refused, out of range. Undo each.

The example is [tracking.litryn](../examples/tracking.litryn).

### Indents

Open **Indents** from the example gallery. `start-indent` and `end-indent` narrow a paragraph at
its start and end edges; `first-indent` moves its first line alone.

1. The paragraph after the heading starts flush. The two `book` paragraphs after it start their
   first lines 6mm in (`first-indent: 6mm`); their other lines run the full width, and the
   justified first lines end at the right edge like the rest.
2. The pull quote is italic and centred between two 15mm indents (`start-indent: 15mm,
   end-indent: 15mm`).
3. Each glossary entry hangs: `start-indent: 12mm, first-indent: -12mm` puts its first line at the
   column's edge and its later lines 12mm in, so the terms stand out.
4. Click into the first `book` paragraph's first line and type a word: the caret starts 6mm in,
   and the paragraph recomposes with its first line still indented.
5. Open **Styles**, open **Edit style — all references**, choose `book` and the property
   **First-line indent (negative hangs)**, enter `12` and choose **Set local value**: Source
   writes `first-indent: 1in / 6` (12 points) in place of `6mm`, one Undo step, and both
   first lines move. Undo it. Enter `-12` instead: the style is written, but the `book`
   paragraphs have no start indent to hang into, so they are refused where they stand (a first
   line never starts before its start edge). Undo it.
6. Choose `pull` and **End indent**, enter `0` and **Set local value**: the quote widens to the
   right edge and centres again in what is left. **Use inherited value** removes the option.
   Undo both.
7. In Source write `end-indent: -2mm` in the `pull` style: it is refused, located at `-2mm`,
   since only a first-line indent may be negative (problem 3080). Undo it.

The example is [indents.litryn](../examples/indents.litryn).

### Split paragraphs

Open **Split paragraphs** from the example gallery. The `ingredients` style sets `split: 2` and
`split-gutter: 6mm`: the list stands in two lanes of one width side by side in its column. The
`glossary` style splits in three lanes.

1. The twelve ingredients stand six in each lane, the first lane holding the first six; the
   glossary's sixteen words need six lines: its lanes fill in order to that height, six, six and
   the last four. Each lane's lines start at the band's top, and the method paragraph starts below
   the taller lane.
2. Click just before “Salt and pepper”, the last line of the second lane, and type `X`: Source
   writes it before `Salt`, inside the second lane's line. Press Backspace. Click in the glossary's
   third lane below “Yard”, level with “Quay” in the second: the caret goes to “Yard”, the line of
   the lane you clicked in; type `X` and it is written before `Yard`. Press Backspace. Click at
   the start of the paragraph's last line above the list and press Down repeatedly: the caret
   steps through the first lane to “400 g tomatoes”, then to the top of the second lane, “1 pinch
   of saffron”, down it to “Salt and pepper” and on to “Soften”. Up retraces the same lines: the
   lanes read as columns do, in reading order.
3. Choose **Styles → Edit style**, pick the `ingredients` style and **Split**: it reads
   “Declared split”. Enter `3` and apply: Source writes `split: 3`, one Undo step, and the list
   stands in three lanes of four. Pick **Split gutter**, enter `36` and apply: Source writes
   `split-gutter: 0.5in` and the lanes stand further apart, each narrower. Pick **Split** again and
   **Use inherited value**: Source removes `split: 3` and the list stands in one column. Undo each.
4. In Source give `glossary` `split: 17`: it is refused, located at `17` (lanes are 2 to 16).
   Give it `drop-cap: 2` instead: the glossary is refused at its text, since a split paragraph has
   no drop cap. Undo.
5. In Source delete `\newline{}Yard`: the fifteen words stand five in each lane. Undo. A split
   paragraph that does not fit in the rest of its column fills its lanes to the column's end and
   goes on, split again, at the next column's top.
6. Click at the start of “800 g firm white fish” and press Down six times: the caret goes down the
   first lane and on to “1 pinch of saffron”, the second lane's first line, before the method
   paragraph; Up retraces it. In Source replace the glossary's words with
   `Bollard\newline{}Jetty\newline{}Quay`: each word stands alone in its lane, the three lanes one
   line tall; Down from the heading steps Bollard, Jetty, Quay in order, and Up retraces. Undo.

The example is [split-paragraphs.litryn](../examples/split-paragraphs.litryn).

### Endnotes

Open **Endnotes** from the example gallery. The essay has three endnotes, each written where its
mark belongs, `\endnote{…}`; `\endnotes` under the Notes heading sets them. The `for: \endnote`
style sets the notes' text (9pt) and `mark-style: mark` the marks' (small and red).

1. Each mark in the text is its note's number, generated: click just after a mark and the caret
   stands after it, never inside it. Under Notes each note follows the same number, hanging in an
   item's step; the second note has two paragraphs.
2. Click in the second note under Notes, after “fifty”, and type `X`: Source writes it inside that
   `\endnote{…}`, in the paragraph above, where the note was written. Press Backspace: the X goes.
   Typing in a paragraph that holds a mark works too, but deleting there is refused in Document,
   as next to a `\ref`: edit those words in Source.
3. In Source, put the caret just after “corn” and choose **Edit → Insert endnote**: Source writes
   `\endnote{}` with the caret between its braces, and the empty note is already note 1 under
   Notes, its number before an empty line. Type `Water mills are older.` there, or in Source: the
   later notes become 2, 3 and 4. Undo.
4. In the `for: \endnote` style write `numbering: symbols`: the marks and the notes read *, †
   and ‡. Write `numbering: "[{n}]"` instead and both read [1], [2] and [3]. Undo.
5. Delete the `\endnotes` line: the first note is marked, “No \endnotes after this endnote in its
   text collects it”, and export is blocked. Put the caret on an empty line at the end of the text
   and choose **Edit → Insert endnotes**: Source writes `\endnotes` there and the notes are set
   again. Change one `\endnote` to `\footnote`: it keeps its own count, and its text leaves Notes
   for the foot of the page holding its mark. Undo.

The example is [endnotes.litryn](../examples/endnotes.litryn).

### Footnotes

Open **Footnotes** from the example gallery. The essay has four footnotes, each written where its
mark belongs, `\footnote{…}`; each note's text is set at the foot of the page holding its mark,
under a short rule, and a note too long for that foot goes on at the next page's. The
`for: \footnote` style sets the notes' text (8pt), the gap above them (`space-before`) and the
rule (`stroke: (top: …)`, 30mm wide by `box-width`, 3pt over the first note by `inset`);
`mark-style: mark` sets the marks (small and red).

1. Each mark in the text is its note's number, generated: click just after a mark and the caret
   stands after it, never inside it. The first page's foot holds notes 1 and 2 and the start of
   note 3, whose mark is that page's last; note 3 is too long for what is left there, so its other
   lines are carried to the second page's foot, before note 4, under that page's own rule.
2. Click in note 2 at the first page's foot, after “fifty”, and type `X`: Source writes it inside
   that `\footnote{…}`, in the paragraph where the note was written. Press Backspace: the X goes.
3. In Source, delete note 3's text from “, when the turnpike” to just before its closing brace:
   note 3 is short enough for the first page's foot, whole, and the second page's foot holds
   note 4 alone. Undo.
4. In Source, put the caret just after “corn” and choose **Edit → Insert footnote**: Source writes
   `\footnote{}` with the caret between its braces, and the empty note is already note 1 at the
   foot, its number before an empty line. Type `Water mills are older.` there, or in Source: the
   later notes become 2 to 5. Undo.
5. In the `for: \footnote` style write `numbering: symbols`: the marks and the notes read *, †, ‡
   and §. Delete `box-width: 30mm`: the rule runs the column's width. Undo both.
6. Write `\paginate(essay, columns: 2, column-balance: true)`: the essay is set in two columns,
   each with its notes at its foot, and the second page's columns are balanced: they end at one
   height, which holds each column's text and its notes. Undo.

The example is [footnotes.litryn](../examples/footnotes.litryn).

### Desired spacing

Open **Desired spacing** from the example gallery. Each justification range has a `desired`
value that every line is set at, justified or not; a justified line then stretches or shrinks
from it toward `max` or `min`. The document style writes
`word-spacing: (min: 80%, desired: 90%, max: 133%)`.

1. The first paragraph is justified, the second ragged (`align: start`): both set their spaces at
   90% of their natural width, and only the justified one widens them to fill its lines.
2. The `airy` paragraph is ragged with `word-spacing: (desired: 130%, max: 150%)` and
   `letter-spacing: (desired: 2%, max: 3%)`: its words and letters stand further apart and its
   lines hold fewer words. The `close` paragraph is justified with letters half a percent of the
   face's space closer, `letter-spacing: (min: -1%, desired: -0.5%, max: 1%)`.
3. Click just after a space in the ragged paragraph: the caret stands after the space's desired
   width. Click between two letters of the `airy` paragraph: the caret stands after the first
   letter's desired spacing; there is none after a line's last letter.
4. Open **View → Document typography**. **Word spacing desired (%)** reads 90; set it to `100` and
   Apply: Source writes `desired: 100%` in the document style, every paragraph re-breaks, one Undo
   step. Enter `140` instead: it is past the 133% max and is refused, Source unchanged; set
   **Word spacing max (%)** to `150` first and it is admitted. Undo each.
5. In Source write `word-spacing: (desired: 140%)` in the `close` style: the document refuses it,
   located at `140%`, with `composition `word-spacing.desired` must keep min <= desired <= max;
   here min is 80%, desired 140% and max 133%`. Write `glyph-scaling: (desired: 99%)`: refused,
   since desired glyph scaling other than 100% is not available yet. Undo each.

The example is [desired-spacing.litryn](../examples/desired-spacing.litryn).

### Anchored objects

Open **Anchored objects** from the example gallery. Figures, groups, an image and a table are
written in the text. Figure 1 and the table are anchored `above`: set on their own lines where
they are written, moving with their text. The slipway mark is anchored `bottom`: it stands at the
foot of the column where the line written after it, its anchor, falls. A figure with no caption,
the green post, is anchored `outside`: a margin note in the right margin beside the last
paragraph's first line. The second page, "The outer harbour", is set in two columns: the fairway
buoy, a group with `span: all, align: center`, stands across both, and Figure 4 stands in its
column. Figure 1 and the green post show their artworks written directly, `\buoy(alt: "…")`, at
their natural size, and Figure 3, the star, is a bare `\image` with its caption written first,
above it. The second paragraph of the first page holds
objects set in their lines (no `anchor`, or `anchor: inline`): a red can, a group with no `width`
or `height`, and a green cone, its artwork's use written directly, `\cone(alt: "Green cone")`,
each its artwork's own 3mm, a star image 9pt high, and a beacon 9mm high whose line grows to hold
it.

1. Figure 1, the red can, is `align: center` in its column; the slipway mark, a `\group(width:,
   height:, anchor: bottom, align: end)` holding an artwork, stands at the column's foot, at its
   end; the tide table is centred. None of them takes a caret: the caret steps from the paragraph
   before an object to the one after it.
2. Click Figure 1 and open **Structure**: the form shows its size, alternative text, Anchor
   (Above, Top of column, Bottom of column, Outside margin and Inside margin; inline is listed as
   not yet), Align and Span.
   Set Align to End and apply: the figure moves to the column's end, one Undo step, and Source
   reads `\figure(can, align: end)`. Undo. Set Anchor to Top of column and apply: the figure goes
   with its caption to the column's top, above the heading, and the text moves down below it, one
   Undo step; Source reads `\figure(can,anchor:top, align: center)`. Undo.
3. Click before "Marks in the channel" and press Enter a few times: every object moves down with
   its paragraph, the figure with its caption; one that no longer fits at the foot of the page
   goes over whole. The slipway mark stays at the foot of the first page until its anchor line
   ("The tide table…") goes on to the next page; then it stands at that page's foot. Undo.
4. In Source change the slipway mark's `anchor: bottom` to `anchor: top`: it goes to the
   column's top, above the heading. Undo. Click the green post in the right margin and open
   **Structure**: its Anchor reads Outside margin. Set it to Inside margin and apply: it moves to
   the left margin, beside the same line, one Undo step, and the text does not move. Undo. In
   Source make the post `width: 20mm`: refused at the figure, "a margin note stands in its page's
   margin…", since it would leave the page. Undo. Write `\image("resources/gradient.png", width: 1in, anchor:
   above)` on a line of its own: the picture stands on lines of its own, an inch wide and its
   height in proportion. Add `height: 1in`: refused at the image, "an image takes width or height,
   not both…". Undo twice.
5. Click just after the red can in the second paragraph: the caret stands at the can's right edge.
   Type "x": it goes into the text after the can. Undo. Press Backspace with the caret after the
   can: the whole `\group(…){\can}` command goes, with one of the spaces around it, in one Undo
   step. Undo. Select from "keep" to "to port" across the can and press Delete: the can goes with
   the text. Undo. In Source write ` \group(width: 3mm, height: 3mm, alt: "Red can"){\can}` after
   "to hold it." at the end of that paragraph, click in its last line and press End: the caret
   stands after the can. Type "x": Source reads `{\can}x`, one Undo step. Undo twice.
6. Press Enter a few times before the heading: the beacon's tall line moves down with its
   paragraph; its box stays on the baseline. In Source change the beacon's `height: 9mm` to
   `height: 3mm`: its line is as tall as the others again.
7. On the second page click Figure 4 and open **Structure**: its Span reads Its column. Set it to
   All columns and apply: the figure and its caption stand across both columns, centred in their
   width, the text before it above them and the text after it below, one Undo step; Source reads
   `\figure(chart,span:all, align: center)`. Undo. In Source write `span: 1` instead: refused where
   written, out of range; a span is all or 2 to 16 columns. A written span is removed in Source.
8. Natural sizes. In Source change the `can` artwork's rectangle to `width: 6mm, height: 6mm`: the
   red can in the second paragraph doubles and its line grows, with nothing in the paragraph
   edited. Undo. Remove the star's `height: 9pt`: it stands at its file's own size; write
   `width: 1in` instead: it scales in proportion. Undo twice. Write `\group(width: 3mm){\can}`
   anywhere in the text: refused at `3mm`, "a group's box is its width and its height…". Undo.
   Click in the second paragraph's text in Source, between two words, and choose **Edit → Insert
   image in text**: Source writes `\image("resources/star.png")` at the caret, the first file an
   image in the document names, and the page shows it in its line at its natural size. Undo.
9. Figure pictures written directly. Click at the end of the first paragraph in Source ("…along
   the wall.") and choose Edit → **Insert artwork figure…**, answering `fig-buoy` for its label:
   Source writes `\figure(fig-buoy){\buoy(alt: "")` and a caption after the paragraph, the first
   artwork the document declares at its natural size, and the page shows a new figure, one Undo
   step. Click it and open **Structure**: write its alternative text and apply, which Source writes
   as `\buoy(alt: "…")`; a size there is refused, as an artwork's use is its natural size (hold it
   in a `\group(width:, height:)` to give it one). Undo twice. Click Figure 3, the star: its
   Height reads `18pt`. Set it to `36pt` and apply: Source writes `height: 36pt` on the image and
   the star doubles in proportion, one Undo step; a Width as well is refused (one length scales
   it). Undo. Export a PDF and read its tags (for
   example `pdfinfo -struct-text`): Figure 3's caption is read before its picture, as written, and
   the slipway mark and the fairway buoy, groups with `alt`, are figures too; an object in text
   with no `alt` is decoration.
10. Artwork uses in text. Click just after the green cone in the second paragraph and press
   Backspace: the whole `\cone(alt: "Green cone")` goes, one Undo step. Undo. Click in Source
   just before "starboard" and choose Edit → **Insert artwork in text**: Source writes `\buoy{}`
   at the caret, the first artwork the document declares, its `{}` ending the name before the
   word, and the page shows it in its line at its natural size, its line as tall as the buoy, one
   Undo step. Undo. In Source write
   `\cone(anchor: above)` on a line of its own: refused at it, "an artwork's use written in text is
   placed in its line only yet…" (hold it in a `\group` for another anchor). Undo.

An object at the top or bottom is no float: when it and its anchor line do not fit in what is left
of a column, both go on to the next column and the column they leave stays short; one taller than a
column is overset. Not yet: an object at the top or bottom beside footnotes, a table's header or
footer rows, split or spanning paragraphs, the baseline grid or balanced columns (refused at the
object), or written in a list, note, table, heading, caption or paragraph box (refused at its `anchor`); a table
anchored at the top or bottom. A margin note moves no text (text yields to it only through wrap,
which does not exist yet); with no `binding` outside is the right margin and inside the left, with
one they follow the page's side. Not yet: a margin note with a caption or `align`, one written last
in its text, and one in a list, note, table, heading, caption or paragraph box.

### Text wrap

Open **Text wrap** from the example gallery. One page holds a frame of two columns, four
shapes, a photograph, a lighthouse group and a bollard, a use of an artwork, each with a wrap. The sand-coloured harbour office (`wrap: bounds, wrap-gap: 3mm`) stands
across the columns: the first column's lines keep to its left, the second column's to its right,
3mm away; the green buoy (`wrap-side: right`) keeps the text to its right; the rust fuel jetty
(`wrap: jump`) has no line beside it, and the text goes on below it; the sand mooring post at
the top of the first column (`wrap-side: both`) stands inside the column, and each line beside it
runs from its left on to its right; the photograph of the quay in the second column is cropped by
its group (`clip: bounds`), and the lines beside it keep clear of the part that shows, not of the
whole picture, which reaches back across the gutter; the lighthouse below it, a group of a lamp
and a tower, has one wrap of its own (`\group(wrap: bounds, wrap-gap: 2mm)`), and the text goes
around both shapes together; the bollard at the foot of the first column, `\bollard(x: 20mm,
y: 172mm, wrap: bounds, wrap-side: right, wrap-gap: 1.5mm)`, wraps everything its artwork shows
there, and the text keeps to its right. The tide notes follow on pages 2 and 3, a paginate with
decorations: on its first page the compass, whose needle alone has a wrap, written inside the
artwork, so the lines beside the needle keep to its left; on its later pages the sand tide tab,
`\tide(wrap: bounds, wrap-gap: 3mm)` in its `decorations:`, whose wrap goes around what the
artwork shows on every page it decorates. The breakwater, a weed triangle at the second column's
left edge below the photograph, has `wrap: outline`: the lines beside it follow its slanted side,
each starting a little further right as the triangle widens, not at its box's edge.

1. Choose the frame tool and click the office: the shape inspector shows its Wrap, Around its
   box. Set Wrap to Jump over it: the lines beside it go below it, one Undo step, and Source reads
   `wrap: jump`. Undo.
2. Type 12 in Wrap gap and press Tab: the text stands further from the office, and Source reads
   `wrap-gap: 12pt`. Undo.
3. With the office selected, set its x to 4 (inches) and apply: it moves clear of the first
   column, whose lines take their whole width again, and the second column's lines keep to its
   left. Undo.
4. Click the post: the inspector's Wrap side shows Both sides. Set it to Largest side: the lines
   beside it keep to its wider side and none stands on its other side, one Undo step, and Source
   no longer writes `wrap-side`. Undo. Click into the text left of the post and press the Right
   arrow at that line's end: the caret crosses the post into the same line's right stretch; press
   Down: it goes to the row below, not to the stretch beside it. A selection dragged across the
   rows covers both stretches of each. Press Home and End there: the caret goes to the start and
   the end of the stretch it is in, never across the post; on a full line of the column End stops
   where the Right arrow's walk along it ends. Shift+Home and Shift+End select to them.
5. Choose the text tool and click into a line beside the photograph, then press the Right arrow
   along it: the caret stops left of the photograph. Choose the frame tool, click the photograph
   and choose Crop: drag the window's left edge a little to the right. The group's box narrows
   from the left, the photograph stays where it is, and the lines beside it run further right, one
   Undo step. Undo.
6. Open Pages, choose the page and click the first Group in Layers, the lighthouse: its Text
   wrap form shows Wrap, Around what it shows, and Wrap gap 5.67 (2mm in points). Set Wrap
   to Jump over it: no line stands beside the lighthouse, one Undo step, and Source reads
   `wrap: jump`. Undo. Wrap side and Wrap gap edit the group's `wrap-side` and `wrap-gap` the
   same way. Click the Use of artwork bollard in Layers: the same form shows its wrap, Right
   side; set Wrap side to Left: the bollard leaves no room on its left, so the lines beside it go
   below it, one Undo step, and Source reads `wrap-side: left`. Undo.
7. In Pages choose page 3 and click **tide (decoration)** in Layers: its Text wrap form shows
   Around what it shows and Wrap gap 8.5 (3mm in points). Set Wrap to Jump over it: no line of
   the page stands beside the tab, one Undo step, and Source reads `\tide(wrap: jump, wrap-gap:
   3mm)` in the paginate's decorations. Undo. A decoration written as a bare name, `[tide]`,
   becomes a call, `[\tide(wrap: bounds)]`, when its Wrap is set. The compass's needle is inside
   its artwork, which is edited in Source: write `wrap: jump` on it there and the lines beside it
   go below it. Undo.
8. Choose the text tool and click into the line just below the breakwater's tip, then press
   Home: the caret stands a little right of the column's edge, where the outline is, and the
   lines below start further right. Choose the frame tool and click the breakwater: its Wrap
   reads Around its outline (offered for every drawn shape but a line). Set Wrap to Around its
   box: Source reads `wrap: bounds`, one Undo step, and the line that also meets the
   photograph's wrap above has no room left of the box, so the text goes on below the
   breakwater. Set Wrap to Around its outline: Source reads `wrap: outline` again, one more
   Undo step, and the lines follow its outline again.
9. In Source write `wrap-ignore: true` on the frame: every wrap passes, and the text runs under
   the shapes. Undo. Write `wrap: outline` on the photograph: refused where written, since its
   group clips it, "wrap: outline follows a drawn shape's outline, a PNG's or JPEG's picture …
   under a clip or a mask …". Undo.
10. In Pages choose page 2, the tide notes' first page: the note on the tide board, number 1,
   stands at the page's foot across the whole measure, below the lines the compass's needle
   narrows; notes take no wrap. Choose the text tool, click into the note's first line, press
   Home and type `Chalked. `: Source reads `\footnote{Chalked. The board is wiped`. Undo. In
   Source move the compass's needle down to `y: 150mm`: the needle would reach into the note,
   refused where the note's text starts, "a wrap reaches into the footnotes at its column's
   foot". Undo.
11. In Pages choose page 4, the quay: the gauge's figure, `\figure(anchor: top)`, stands at the
   column's top although it is written after the first paragraph, whose lines move down below
   it; the gauge house lower down wraps the lines beside it. Click the figure and open
   **Structure**: Anchor reads Top of column. Set it to Above and apply: the figure stands
   between the first two paragraphs, one Undo step, Source reads `\figure(anchor: above)`. Undo.
   Set Anchor to Bottom of column and apply: the lines written after the figure would move up
   beside the gauge house, where they were not set, so it is refused at the figure, "an object at
   a column's top or bottom moves that column's lines…". Undo.
12. In Source add `columns: 2, column-balance: true` to the quay's frame, `\frame(quay-text, …)`:
   refused at the quay's first paragraph, "columns that balance beside a wrap are not set yet".
   Undo. A list, a drop cap or a first line's style beside a wrap is refused likewise at its
   text, each with its own sentence.
13. In Pages choose page 5, the beacon: its star is a PNG with transparent corners and
   `wrap: outline, wrap-side: both`, so the lines beside its upper arm stop short of the tip and
   start again just past it, part widely level with its side arms, and reach in between its
   lower arms. Click its Image in Layers: the Text wrap form reads Around its outline. Set Wrap to
   Around what it shows: the lines keep to its square box, one Undo step, and Source reads
   `wrap: bounds`. Set it back to Around its outline: Source reads `wrap: outline` again, one
   more Undo step. The outline is the pixels that show, row by row, traced once when the file is
   read; replace `resources/star.png` with other bytes and the lines follow the new picture's
   pixels.

A line whose room beside a shape is narrower than a quarter of its column goes down past the
shape. A rectangle, an ellipse, a line, a path, a drawn outline or an image on a page wraps text,
in groups too (the
jetty stands in a group; click it and its Wrap reads Jump over it), through the groups' transforms,
and under a group that clips only what shows of it; a masked one wraps its whole box. A group
wraps what its children show, never its own frames' text, and a use of an artwork what its artwork
shows, never its own text. Inside an artwork an object's wrap goes with the artwork onto every
page it is placed, and a decoration's own wrap onto every page it decorates. A wrap on an object
written in text (anchored) is refused at its value, and text beside a wrap with a table, split
or spanning paragraphs or the baseline grid is refused at that text; a list, a drop cap, a first
line's style and balanced columns are each refused with their own sentence. Footnotes beside a wrap are set as anywhere else, their area at the
column's foot taking no wrap; a wrap reaching into it is refused at the area's first note. An
object at a column's top or bottom beside a wrap moves only lines no wrap meets where they were set
or where they move to; any other move is refused at the object.

### Shaped frames

Open **Shaped frames** from the example gallery. Two frames take `shape:` in place of their width
and height: the oval basin, `shape: \ellipse(width: 112mm, height: 90mm)` with a 3mm inset, and the
quay below it, `shape: bay`, a curved outline declared with `\let` and set in two columns. Their
lines keep inside the outlines, short near the oval's top and the bay's curved sides, and their
fill and stroke follow the outlines.

1. Choose the frame tool and click the oval: the frame inspector's Shape reads Ellipse, and its
   width and height are its shape's (the fields are not its to change). Set Shape to Rectangle:
   Source reads `width: 112mm, height: 90mm` in place of the shape, the text takes the whole box,
   one Undo step. Undo.
2. With the oval selected, set Shape to `bay`: the frame takes the declared outline by name,
   `shape: bay`. Undo. Set Shape to `slip`, a box with a notch cut down from its top: beside the
   notch each line runs from the stretch left of it on into the one right of it, as text on both
   sides of a wrap does, and below it the lines take the whole width. Undo.
3. Drag the oval a little: its `x:` and `y:` change, and its text keeps inside it where it now
   stands. Undo.
4. In Source write `width: 3in` on the oval: refused where written, "a shaped frame takes shape:
   as a geometry call or a declared outline's name, with x and y and no width, height, area,
   corner, column-balance or stroke by edge". Undo.
5. Open the second page: the buoy is a shaped frame in a group turned 12 degrees, its lines set
   inside its own oval and turned with it. With the text tool click into its text and type: the
   caret stands turned with the line and the words move inside the turned oval. Undo. With the
   frame tool click it: Shape reads Ellipse; set it to Rectangle and back with Undo, as on the
   first page. The two tide seals below are one artwork, `\seal`, whose frame is an ellipse: each
   use sets the same text inside its oval. In Source change the seal's ellipse to `width: 54mm`:
   both ovals widen and their lines with them. Undo. Write `inputs: (w: 44mm)` on the artwork and
   `width: w` in its ellipse: refused at `w`, since an artwork's outline is the same in every use.
   Undo.

A line takes the stretches inside the outline across its own height that are at least a quarter
of the column wide, left to right; with none, the line goes down a sixty-fourth of an inch at a
time. Text in a shaped frame is plain paragraphs
yet: footnotes, tables, lists, split or spanning paragraphs, the baseline grid, drop caps and
first-line styles are refused at that text. A frame in an artwork takes no `inset`, `columns` or
`gutter`, shaped or not, and its outline reads none of the artwork's inputs.

### Frame alignment

Open **Frame alignment** from the example gallery. The blue card holds its title in its middle,
`vertical-align: center`; the sand notice below it stands at its foot, `bottom`; the framed times
beside it are spread down to theirs, `justify`; the two-column guide is aligned to the top, the
default, so it writes no option, and its `first-baseline: cap-height` stands each column's first
capitals on its top inset.

1. Choose the frame tool and click the card: the frame inspector's **Vertical align** reads
   Center. Set it to Top: Source removes `vertical-align: center` and the title rises to the card's
   top inset, one Undo step. Undo: it is back in the middle. Set it to Bottom: Source reads
   `vertical-align: bottom` and the title sinks to the foot. Undo.
2. Click into the notice with the text tool and type a sentence: its last line keeps its place at
   the foot and the lines above it move up as the text grows. Undo.
3. Select the guide and set Vertical align to Justify: each column's lines spread down to the
   frame's foot, the second column's by its own room. Undo.
4. In Source write `vertical-align: middle` on the card: refused at `middle`, "vertical-align is
   top, center, bottom or justify; …". Undo. Draw a rectangle across the notice with a wrap
   (`wrap: bounds`): the notice's `vertical-align: bottom` is refused at its value, since its lines
   would move out of the stretches the wrap leaves; `wrap-ignore: true` on the notice lets it
   align again. Undo.
5. Select the guide: **First baseline** reads Cap height. Set it to Ascent: Source removes
   `first-baseline: cap-height` and both columns' first lines move down by their ascenders, one
   Undo step. Set it to Fixed and write 24 in First baseline (pt): Source reads
   `first-baseline: 24pt` and each first baseline stands 24 points below the inset; the columns
   hold a line less. Undo both. x-height and Leading place it by the face's x-height and the
   paragraph's leading.
6. Select the sand frame at the page's foot: it writes no `height`, and `grow: up`, so its
   **Height** is shown read-only, derived from its text. Click into it with the text tool and type
   a sentence: as its text takes a second line the frame grows up, its foot staying at its `y`.
   Undo. Deleting `grow: up` in Source makes it grow down from `y` instead (off the page here: a
   warning says output trims it); writing a `height` fixes its size again. Fit frame to text
   leaves such a frame unchanged.

Alignment moves lines already composed: what each column holds is what it holds at the top. A
shaped frame, text on the baseline grid, an object at a column's top or bottom and a spanning
paragraph keep their lines where they are set (other than `top` is refused at the frame's value),
and `justify` also refuses a table, split paragraphs and a drop cap. A first baseline, by
contrast, is composition: a column whose first line stands higher holds more lines. Other than
`ascent` it is refused in a shaped frame, in a story a wrap reaches and beside an object at a
column's top or bottom. A frame that grows with its text is refused (3176) with a shape, a path or
an `area`, with more than one column or balanced columns, with no width, when its story continues
into a later frame, when a wrap reaches it and beside an object at its column's bottom.

### Text on a path

Open **Text on a path** from the example gallery. The greeting is a frame with
`along: harbour-arc`, a curve declared with `\let`: its letters stand on the curve, each turned to
it, and with `path-align: descender` they stand clear of the curve's stroke. Under it a second
frame on the same arc has `path-side: bottom`: it reads the path backwards, its text on the
curve's other side, between `path-start: 20mm` and `path-end: 110mm`. The tour
runs round the basin, `along: \ellipse(…)`, then along the quay's zigzag, one line each; what the
two paths do not hold is set in the rectangular frame below them.

1. Choose the frame tool and click the greeting: the frame inspector's Shape reads
   Along harbour-arc, Path side reads Top and Path align reads Descender. Set Path side to
   Bottom: Source reads `along: harbour-arc, path-side: bottom` and the greeting turns over onto
   the curve's other side, one Undo step. Set it back to Top: the option is removed. Undo twice.
2. Set Path align to Baseline: `path-align` is removed and the letters' feet stand on the stroke.
   Undo, and set it to Ascender: Source reads `path-align: ascender` and the greeting hangs from
   the curve, below its stroke; Center sets the stroke through the middle of its letters. Undo.
3. With the greeting selected, set Shape to Along quay-line: Source reads `along: quay-line` and
   the greeting follows the zigzag, turning at each corner. Undo.
4. Click the quay's frame: Path effect reads Skew, `path-effect: skew`, so the quay's letters keep
   their verticals vertical as they climb and fall with it. Set Path effect to Ribbon: their
   horizontals stay horizontal and they lean with the quay instead. Stair sets them upright, each
   only moved to its place; Gravity turns them toward the centre of the quay's bounds; Rainbow
   removes the option and turns each letter to the quay. Each is one Undo step; with the text
   tool a click on a skewed letter places the caret beside it, slanted with it. Undo.
   With the quay selected, set Shape to Rectangle: Source reads `width:` and `height:` of the
   path's bounds in place of `along: quay-line`, and `path-effect: skew` is gone with it; the tour
   runs into the quay's box as into any frame. One Undo step brings back the path and its effect.
5. With the text tool click just inside the greeting's first letter, W: the caret stands before
   it, turned with it, square to the curve there. Type `Old ` and the words move along the arc;
   Backspace four times takes it back. Press Shift+Right three times: the three letters are
   highlighted, each turned with its letter; type `X` and it replaces them. Undo. Press End: the
   caret goes to the greeting's last position on the arc; Shift+Home selects the whole line back
   along it, and Home returns the caret before the W. Type a word
   into the tour: the words move round the basin, along the quay and into the frame below. A
   link, a strike or a boxed paragraph in text on a path is refused where written.
6. In Source write `columns: 2` on the greeting: refused where written, "text on a path takes
   along: as one open or closed path". Write `path-effect: wave`: refused the same way, naming
   the five effects. Undo.

A frame on a path holds one line; its text is plain paragraphs (no footnotes, tables, lists,
strikes or underlines). An empty frame on a path takes no caret. On the second page the swell
is a frame on the quay's path inside a group turned 15 degrees: its letters follow the path
turned with the group, and with the text tool a click on them places a caret turned with its
letter, as on the first page; the two lanterns are one artwork, `\lantern`, whose frame is set
along a circle. The berth inside the basin is an ordinary frame: click its
text and the caret stands there, though the basin's path frame is drawn over it.

### JPEG images

Open **JPEG images** from the example gallery. A colour, a grey and a CMYK JPEG are placed as PNGs
are, each by its file and `sha256:`. The colour one carries an sRGB profile, as a camera's or a
phone's photo does; it paints as an untagged JPEG would. Under them, a photo stored on its side
and one in wider colours.

1. The harbour is 4in wide (`width: 4in`); the grey and CMYK copies below write no size and show
   at their natural size, 480 by 300 pixels at their JFIF density of 240 per inch: 2in by 1.25in.
2. The left one of the bottom pair is stored 300 by 480 pixels, as a phone stores a photo taken on
   its side, with an EXIF orientation asking for a quarter turn and an EXIF resolution of 240 per
   inch (no JFIF density). It stands upright at 2in by 1.25in, its natural size that of the
   picture as shown. Export the PDF: it stands upright there too.
3. The right one is in Adobe RGB's wider colours with that profile embedded. The screen shows it
   through the profile and the PDF carries the profile (`/ICCBased`) with the pixels, so it looks
   like the first harbour in both.
4. Choose the image tool, pick a JPEG of your own (Image tool or **Images → PNG, JPEG, TIFF, PDF or SVG file**) and
   click on the page: it lands at its natural size, upright, its file stored under `images/` with
   a `.jpg` name, one Undo step. A photo with any working colour profile (sRGB, Display P3, Adobe
   RGB), or with bytes after its image (a camera's trailer, a phone's second picture), is placed.
   One whose profile cannot be used (damaged, or a grey profile on a colour photo) is refused and
   nothing changes; the editor names why ("Image refused: This image's embedded colour profile
   cannot be used …").
5. Export the PDF: each JPEG is embedded as its exact bytes through its end-of-image marker (CMYK
   stays CMYK in the PDF; the screen shows the browser's conversion).
6. In Source change one digit of a `sha256:`: the image is refused where it is named. Undo.
7. Choose **File → Dependencies**. Each image file is listed with its facts: format, pixels as
   shown, natural resolution, colour (sRGB, untagged, an embedded profile and its size), its EXIF
   orientation, how often it is placed and its lowest resolution as placed. The harbour at 4in
   wide prints at 120 pixels per inch: it is marked **Low resolution** (under 150), and Problems
   lists the same warning at its `\image`. Make it `width: 3in` and it is no longer low.
8. **Repair image…** Save the project (**File → Download project**), then cut
   `resources/harbour.jpg` short in that project (as an interrupted copy leaves a file) and open
   it. The document opens; the harbour is refused where it is named, and Dependencies says its
   bytes changed on disk. **Accept the changed file** points its `sha256:` at the bytes held (one
   Undo step); the row then says **Refused: This image's file ends before its picture does**.
   Choose **Repair image…**: the dialog shows what the browser decodes, the missing part white
   and offered as a trim. **Save copy** saves a new JPEG under `images/` named by its digest and
   points the `\image` and its `sha256:` at it in one Undo step (a `width:` is written when the
   source gave no size and the copy's natural size differs); the cut file stays in the project.
   A CMYK file's copy is RGB, as the dialog says. **Convert to PNG** makes a lossless copy instead.
9. **Convert on place.** Choose the image tool and pick a WebP, GIF, BMP or AVIF file: documents
   place none of these, so the editor offers **Convert to PNG**, showing what your browser decodes
   (a GIF's first frame). **Save copy**, then click on the page: the PNG copy lands at its natural
   size, stored under `images/` named by its digest, one Undo step. The dialog says it: the copy
   does not follow later edits of the original. Cancel places nothing.

### PNG forms

Open **PNG forms** from the example gallery. The same river is placed four ways, each 320 by 200
pixels at 160 per inch (its `pHYs`), so 2in by 1.25in: grey at 8 bits, a 216-colour palette,
16 bits per sample and interlaced (Adam7). Below them a star stored as a 16-entry palette whose
`tRNS` makes its corners clear over a blue square, and the river once more, its samples in linear
light, stated by a `gAMA` of 1.0.

1. Each paints as its pixels decode to 8-bit RGBA (16 bits rounded to 8); the screen shows the
   file's exact bytes, which the browser decodes.
2. The linear river looks like the others, not darker: the browser decodes it by its gamma, and
   the PDF states it as calibrated colour (`/CalRGB`, gamma 1) for the reader to do the same.
3. Choose the image tool, pick a PNG of your own in any of these forms (one with text or time
   chunks, a colour profile or an EXIF orientation too) and click on the page: it lands at its
   natural size, upright, one Undo step.
4. Pick an animated PNG, or one whose colour profile cannot be used: it is refused, nothing
   changes, and the editor names why ("Image refused: This image's embedded colour profile cannot
   be used …").
5. Export the PDF: each PNG is embedded as its decoded pixels, the star's transparency as its soft
   mask, a profile as `/ICCBased` beside them.

### TIFF images

Open **TIFF images** from the example gallery. An RGB TIFF (LZW with a predictor), a CMYK TIFF of
16 bits a sample (ZIP) and a star with an alpha channel are placed as PNGs and JPEGs are, each by
its file and `sha256:`.

1. Both harbours write no size and show at their natural size from the TIFF's own resolution: 480
   by 300 pixels at 240 per inch and 320 by 200 at 160 per inch, each 2in by 1.25in. Browsers show
   no TIFF, so the page shows the engine's own PNG of each file, made once per file.
2. The star is clear around its points over the blue square: its alpha channel, as a PNG's is.
3. Choose the image tool, pick a TIFF of your own (Image tool or **Images → PNG, JPEG, TIFF, PDF or
   SVG file**) and click on the page: it lands at its natural size, upright if it states an
   orientation, its file stored under `images/` with a `.tif` name, one Undo step. Grey, RGB and
   CMYK at 8 or 16 bits, with alpha or without, uncompressed or LZW, ZIP or PackBits, in strips or
   tiles, are placed; a multi-page TIFF shows its first page.
4. Pick a TIFF a scanner saved with JPEG compression, or a fax-coded, palette or bilevel one: it
   is refused, nothing changes, and the editor names why and how to save it again ("Image refused:
   This TIFF holds JPEG-compressed data …").
5. Export the PDF: each TIFF's samples are embedded at their own depth, the CMYK harbour as
   `/DeviceCMYK` at 16 bits, so a press file prints its own inks, and the star's alpha as its soft
   mask.
6. Choose **File → Dependencies**: each TIFF is listed with its format, pixels, resolution and
   colours (the 16-bit harbour's are CMYK). A refused TIFF offers **Replace from file…** but not
   **Convert to PNG**, since the browser cannot decode it.

### Blend modes

Open **Blend modes** from the example gallery. Each cell places the river and a blue band, then a
group holding an orange disc with `blend:` set: normal, multiply, screen, overlay, difference and,
in a clipped group, luminosity.

1. Open **Layers** and select the group around the second cell's disc (its row shows a **blend**
   badge). Its form shows **Blend: Multiply**.
2. Choose **Screen**: Source writes `blend: screen` on that group, one Undo step, and the disc
   lightens the picture. Choose **Normal**: `blend:` is removed. Undo twice to return.
3. In Source, write `blend: plus`: problem 3095 at the value lists the sixteen modes. Undo.
4. Export the PDF and compare it with the screen: each cell blends the same way, the last inside its
   clipped group (the disc below the band stays orange there, but turns blue in the difference
   cell, which blends with the white paper).

### Shadows and glows

Open **Shadows and glows** from the example gallery. A card casts the default shadow, a turned
photograph a softer one further away, a rose spot is feathered, a yellow tag casts a hard shadow,
a white badge glows gold on a dark band, a white arrow beside it glows blue along its stroke, the
word "Glow" on the band glows pink from its letters' own outlines, two sparks (one artwork, used
twice, the second turned) each glow cyan, a star below the notes casts a shadow from its PNG's
alpha, the heading casts a hard shadow from its letters' outlines and from the red dot set in
its text, a turned green leaf shows through a mask whose ellipse glows, a slanted ribbon under the
word glows along its stroke in `dusk` (a gradient named with `\let`), and a blue chip set in the
notes' text casts its own shadow.

1. Open **Layers** and select the group holding the card (its row shows a **shadow** badge). Its
   form shows **Shadow** ticked, with its colour, Offset X and Y 1 mm, Blur 1 mm and Opacity 75%:
   the defaults, since the source writes only `shadow: black`.
2. Type `3` in the shadow's **Blur (mm)**: Source writes `shadow: (paint: black, blur: 3mm)`, one
   Undo step, and the shadow softens. Type `0`: `blur: 0mm`, a hard edge, drawn as vector (the
   card's shapes again, black, moved by the offset at 75%), with no pixels. Empty the field: the
   blur goes back to its default and the option back to `shadow: black`.
3. Select the badge's group and pick another colour in **Glow**'s colour: `paint:` changes in
   `glow:` and nothing else does. Untick **Glow**: `glow:` is removed. Undo twice to return. In
   **Glow**'s **Swatch**, which lists the document's colours and gradients by name, choose `dusk`:
   Source writes `paint: dusk`, one Undo step, and the glow shades from orange to violet across its
   pixels: a gradient fills the effect's pixels' box through a mask of them (an axial shading in
   the PDF). In Source, change that glow's `blur: 3mm` to `blur: 0mm`: problem 3129 at `dusk` (a
   hard glow has no pixels for a gradient to span). Undo twice. (While a paint reads a shared
   value, Layers leaves its other parts to Source.)
4. Select the rose spot's group (a **feather** badge): **Feather (mm)** shows 4. Type `6`: Source
   writes `feather: 6mm`, one Undo step, and the spot fades over a wider edge. Empty the field:
   `feather:` is removed and the edge is sharp. Undo twice to return.
5. In Source, add a stroke to the card's first rectangle (`stroke: black`): the shadow follows the
   stroke's outer edge. Undo. Add `scale: (x: 50%, y: 100%)` to the arrow's group: the glow follows
   the squeezed stroke, its round join drawn as the ellipse the scale makes of the pen, as the
   ribbon's slant (its `matrix:`) skews its pen. Undo. Write `blur: 0mm`
   in the star's shadow: problem 3131 again (an alpha has no outline to copy as a hard shadow).
   Undo. The yellow tag's hard shadow is a CMYK colour, `(c: 60%, m: 50%, y: 30%, k: 80%)`: the PDF
   prints those inks and the screen shows their preview. Select its group in Layers (its **Blur
   (mm)** shows 0) and type `1`: the shadow softens; it is now a mask of its pixels over a rectangle
   of those inks, so the PDF still prints CMYK and the screen shows the same preview. Undo. Write `blur: -1mm` in the photograph's
   shadow: problem 3130 (a blur is a length, 0 for a hard edge). Undo.
6. Select the group of the word "Glow" on the band (the frontmost **glow** badge in Layers): its
   **Glow** shows pink, Blur 2 mm. Type `1` in its **Blur (mm)**: the glow hugs the letters more
   tightly, one Undo step. Type `0`: a hard glow, the four letters' outlines again in pink beneath
   them, drawn as vector with no pixels (the text itself is written once). Undo
   twice. In Source, type `s` after `Glow` in `\block(neon){Glow}`: the glow follows the new letter,
   and no other effect is drawn again. Undo.
   In Source, add `\underline{…}` around the word: the underline glows too. Undo. Type
   ` \group(width: 4mm, height: 4mm){\dot}` after `Glow`: the dot, an object set in the word's
   text, glows pink with it. Change `\dot` there to `\spark`: problem 3131 at the word's `glow:`
   (the spark brings a glow of its own, and effects do not nest). Undo back to `{Glow}`.
7. Select the turned spark's group in Layers (its only badge is **transform**): **Rotation** shows
   30. Type `45`: Source writes `rotation: 45deg`, and that spark's glow is drawn again for its new
   angle, still blurred evenly on the page; the other spark's glow keeps its pixels. Undo. Each use
   of an artwork, and a group inside a turned or scaled group, has its effects drawn where it stands
   on the page. Select the leaf's group (badges **transform** and **mask**): **Rotation** shows
   -6. Type `20`: the mask's glow is drawn again where the mask now stands, still blurred evenly
   on the page, since a mask paints in the coordinates of the group it masks. Undo. The chip in the
   notes is an artwork set in text: its shadow is drawn where the chip stands in its line.
8. Export the PDF and compare it with the screen: the shadows, the glow and the feather's mask are
   the same pixels, computed by the engine; the PDF reader smooths them as the browser does. The
   yellow tag's hard shadow is vector in both, sharp at any zoom.

### Placed PDF pages

Open **Placed PDF pages** from the example gallery. Three pages of two PDFs are placed whole, each
by its file and `sha256:`: a leaflet's front and back pages and its cover.

1. The preview draws each page as its box, crossed, with the file's name, the page and "placed PDF
   pages paint in PDF output only": no PDF is rendered in the editor. The front page shows at its
   natural size, its crop box of 288 by 180 points (4in by 2.5in); the back page (`pdf-page: 2`) is
   3in wide; the cover, turned a quarter by its own file and cropped, stands as it is shown, 3in
   high.
2. Export the PDF and open it: each page is there, its drawing, picture and lettering intact, the
   cover turned. Nothing of the leaflet is re-rendered; its pages are copied in.
3. In Source change the back page's `pdf-page: 2` to `pdf-page: 3`: the image is refused where it is
   named, "this PDF has fewer pages than pdf-page asks for". Undo. Add `pdf-box: media` to the cover:
   it shows its whole media box, with the 12-point margin its crop box cut away. Undo.
4. Choose the image tool, pick a PDF of your own (Image tool or **Images → PNG, JPEG, TIFF, PDF or SVG file**)
   and click on the page: its first page lands at its natural size, its file stored under `images/`
   with a `.pdf` name, one Undo step. A PDF that is encrypted or damaged, or whose first page has
   annotations, layers or a font it does not embed, is refused and nothing changes (the editor says
   the file was refused): flatten it or save it again with its fonts embedded. Where Source names
   such a file, or supplies it under **File → Dependencies**, the image naming the page is refused
   with the reason in the problem list.

### Placed SVG

Open **Placed SVG** from the example gallery. A compass rose drawn in SVG is placed twice, by its
file and `sha256:`.

1. The larger rose shows at its natural size, its `width` and `height` of 2 by 2 inches; the small
   one is placed 1in wide (`width: 1in`) and keeps its shape. Both are the editor's own paint, not
   the browser's: the radial gradient of the face, the needles turned by transforms, the sea
   clipped to the inner circle at 35% opacity and the dashed ring are what the PDF prints.
2. Select the small rose and drag a corner: it scales like any image, one Undo step. Undo.
3. Export the PDF and open it: both roses are there, vector, the same as on the page.
4. Choose the image tool, pick an SVG of your own (Image tool or **Images → PNG, JPEG, TIFF, PDF or
   SVG file**) and click on the page: it lands at its natural size, its file stored under `images/`
   with a `.svg` name, one Undo step. An SVG with text, a script, an embedded picture, a filter or a
   mask, a style sheet or animation, or one that does not read, is refused and nothing changes (the
   editor says the file was refused): convert its text to outlines, flatten its effects and save it
   with presentation attributes. Where Source names such a file, or supplies it under **File →
   Dependencies**, the image is refused with the reason in the problem list.
5. With a CMYK profile, a drawing's fills and strokes in exactly `#000` print as black ink alone
   (K100), as the page's text does, not as a four-colour black; a near black, or a gradient
   through black, stays as drawn: [Print-ready](#print-ready) step 1 shows it. Place an SVG of
   your own drawn in black, then under **Export** choose **Choose CMYK profile…** and name an ICC
   file: Source writes `\document(cmyk-profile:)`, and its black prints so too.

### Books: a document in several files

Open **A book in three files** from the example gallery. `book.litryn` sets the document, its
styles and two opening pages; `\include("chapters/one.litryn")` and
`\include("chapters/two.litryn")` splice each chapter's pages after them, with the main file's
folio on every page.

1. Page through the preview: the chapters' headings are numbered 1 to 4 across both files, the
   contents lists them with their pages, and the opening's references read chapter 1 on page 2
   and chapter 3. Click in a chapter's text: there is no caret, since another file's text is
   shown read-only here. Click in the opening's text and type: it is the main file's own text,
   written to its Source. In **Export…**, change the Author under Document identity and apply:
   it is written to the main file's `\document`; Undo. A chapter's styles, frames and stories
   refuse from here with the reason (another file of the book: open it to edit it). The main
   file's own records are edited from the preview as in one file. In **Pages**, choose page 1:
   **Page numbering** names the main file's paginate `opening`; set **Numbering** to **i, ii,
   iii** and press **Apply**: Source writes `numbering` `roman` on it. Undo. Choose a chapter's
   page and apply the same: it refuses with the reason, and the chapter is unchanged. So with
   the other records of the main file: text formats and styles in its text, the document's
   language and composition, a style's properties, paragraph and composition, a story's style
   and composer, the heading counter, a frame's columns and geometry, a graphic's paint and
   line, a box, a decoration's field, a shared value and a thread, a flow's columns and
   measures, a page's or flow's decorations, and a figure's options (in **Structure**: a
   chapter's figure refuses), a shape moved or resized on the page, a new frame drawn on one of
   its own `\page`s (threaded into one of its stories or with a story of its own; a generated
   page holds none, in a book as in one file), a field fixed to its
   shared value's number, and a font added from **File → Dependencies** (declared in the main
   file), and a page added from **Pages** (after the main file's last declaration, its last
   `\include`, so the book ends with it, on the chosen page's paper). The page tree, page order, images and frame fitting are edited
   in Source in a book for now. A label is renamed in the file that declares it, and every reference to
   it in the other files follows (step 3).
2. In Source, swap the two `\include` lines: the tide now comes first, and its heading number,
   the contents and the reference follow. Undo.
3. Open **File → Dependencies**. Each chapter is listed as included and ready. Choose **Open
   within the book** on `chapters/one.litryn` (accept the question about unsaved changes): the
   chapter opens as its own document, with its own Source and Undo, and its preview is the whole
   book: its headings are numbered 1 and 2 by the main file's style, its pages stand after the
   opening's, and Dependencies lists `book.litryn` as the book, read-only here. Change "The weir"
   to "The old weir" and see it in the book's contents in this preview. Click in the opening's
   text: no caret, since it is the main file's; Document identity in **Export…** refuses with the
   reason (another file of the book). In the **Outline**, select "The old weir", type `old-weir`
   and use **Rename id**: the chapter's `\heading(old-weir, …)` and the main file's two
   `\ref(old-weir…)` change together, one edit over both files, and the opening still reads
   chapter 1 on page 2. Press Undo once: both files have `weir` again; Redo. **File →
   Dependencies** lists **Download** on `book.litryn`: the main file's renamed bytes, which
   **Back to book** carries (as **Save project** does).
4. Reload the page: the chapter's session is still within its book (its preview the whole
   book). In **File → Dependencies**, choose **Open within the book** on `chapters/two.litryn`:
   chapter two opens within the same book, and its preview's contents already read "The old
   weir", since chapter one's new bytes came with it (its Undo did not, as at any Open). Open
   **File → Dependencies** again and choose **Back to book**: the book opens with the
   chapter's new bytes, and the contents and the reference read "The old weir". In the
   browser-owned editor with local recovery on, a chapter's recovery copy keeps its book too:
   restored, it opens within its book again, the main file among its kept files.
5. In the chapter's session, write `\paginate(opening){x}` at its end and go back to the book: the
   book refuses, located at the chapter's `\include` in Problems, and **File → Dependencies**
   shows the chapter as refused with its own line and column (`litryn compile book.litryn`
   prints `chapters/one.litryn:...: duplicate publication identifier`): `opening` is the main
   file's. A missing chapter is a missing file at its `\include`, supplied from Dependencies.
6. In the chapter's own session, write `\(x^2\)` in a sentence and go back to the book: the
   maths is set in the book from the chapter's own bytes. Write `\(x + \foo\)` instead and go
   back: the book refuses, and Dependencies shows the chapter refused at the `\foo`'s own line
   and column (maths has no name like this). Undo it in the chapter.

7. A chapter may include a file in turn. In the book's Source, delete the line
   `\include("chapters/two.litryn")`; open `chapters/one.litryn` within the book and add
   `\include("chapters/two.litryn")` at its end: chapter two now follows chapter one from there,
   numbered 3 and 4 as before, and Dependencies lists it as included by `chapters/one.litryn`. Put
   the main file's line back and the book refuses (chapter two is included twice); add
   `\include("chapters/one.litryn")` to chapter two instead and it refuses as a cycle, naming
   the chain `the main file > chapters/one.litryn > chapters/two.litryn > chapters/one.litryn`.
   A book holds at most 256 files, each at most 16 includes below the main file.

8. Any file of the book may hold Lua, under one grant for the book. Open `chapters/two.litryn`
   within the book and add at its end, in Source:

   ```
   \lua{function times() return 'twice' end}
   \command(tides){ return doc.text(times()) }
   ```

   then change "Twice a day" to `\tides{} a day`. The book asks for trust (the Lua is not run
   yet) and Dependencies names the file holding it; choose **Trust and run this document**: the
   sentence reads "twice a day", from the chapter's own helper. Go back to the book: the book's
   session asks for its own grant, and once granted the main file may call `\tides` too. A
   setup that does not compile, or a call that fails, is located at the chapter's `\include`
   with its own line and column. A book has one `\lua` setup, as one file has: a second, in any
   file, refuses there.

Pending: an edit changing several files at once (a book-level transaction), incremental
composition, and from a book's preview the page tree, page order, new frames or pages, images,
figures, flows, fonts and fitting.

### Tables

Open **Tables** from the example gallery. A `\table` holds `\row`s, and a row's cells are
separated by `|`.

1. Table 1 is set booktabs-style: a heavy line above the header, a hairline under it and a heavy
   line under the last row, no vertical rules. The header row's text is bold: the table's
   `header-style: table-head` gives it the style's text, and the style's `stroke: (top:, bottom:)`
   draws the row's top and bottom edges. The paragraph above it reads "Table 1" from
   `\ref(tides)`, and the caption below starts with the read-only "Table 1.". The Outline lists
   "Table 1 Readings at the outer wall." and "Table 2 Boats at the quay."; choose one to reveal
   its caption in Source.
2. The first column is 18 mm; the other two share the rest one to two (`1fr, 2fr`). In Source
   change `2fr` to `1fr`: the Height and Note columns become equally wide and each cell's text
   breaks again at its new width. Undo.
3. Click in "High water at the outer wall" and type: the text goes into that cell, which grows a
   line when it needs one, and its row with it. Type `|`: Source writes `\|`, a bar of text, not a
   new cell. Press Backspace twice: the bar and then your letter go, as in any text; press Delete:
   the "H" goes. Press Up and Down: the caret steps through the cells in the order they are
   written. With the caret at the start of a cell, press Backspace: refused, since a plain edit
   never merges two cells; the notice says the edit stops at a table cell's edge and Source
   selects the `|` between the cells. Selecting from "2.4 m" into the next cell and pressing
   Delete is refused the same way. Press Enter in a cell: Source writes `\newline{}`, a line
   break in the cell (a cell's paragraphs are written in Source as `\cell{…}`). Select all of
   "06:12" and press Delete: Source writes that cell `\cell{}`, whose empty body keeps the caret;
   type `7`: it goes into the cell, `\cell{7}`. Undo each step. Text in the turned gauge headings of Table 5
   deletes the same way. Select "outer wall" in that cell and press **Bold**: Source writes
   `\strong{outer wall}` inside the cell, as in any text; Undo. **Italic** writes `\emph{…}` in a
   turned heading, and **Strike** `\strike{…}`, its line drawn turned through the turned letters.
4. The last row's first cell is `\cell(span: 2){Calm all morning}`: it covers two columns, and the
   row still has three columns' worth of cells. In Source add a fourth cell to that row,
   `| extra`: the row is refused, located at the row, since its columns no longer match the
   others'. Undo.
5. Table 2 is `width: 80mm, align: center`, its caption written above its rows, its rows at least
   9 mm deep; its second column's cells are `vertical-align: bottom`, so their text sits at the foot
   of each row, and its outer stroke, row rules and column rule are drawn over the cells' fills.
6. The last page is a two-column paginate: Table 3, "The night watches.", stands in its first
   column, a column wide, its two columns sharing the column's measure one to two, and the text
   after it runs on down the column and into the next. In Source change the paginate's
   `columns: 2` to `columns: 3`: the table narrows to the new column and its cells break again.
   Undo.
7. Put the Source caret on an empty line after the last paragraph and choose **Edit → Insert
   table…**, enter `2 x 3`: Source writes a table of a header row and two body rows with words to
   type over; click a cell in the page and type.
8. In Source give Table 2 `width: 200mm`: it is refused at its first cell, since a table cannot be
   wider than its column. Undo.
9. The last two pages are the day's log, Table 6: it is longer than a column, so it breaks between
   its rows into the second column and onto the next page. Its header row (`header-rows: 1`) is
   painted again at the top of every column it continues in, and its footer row, "Range"
   (`footer-rows: 1`), at the foot of every column before the last, right below its last row; the
   last part holds the footer row as written. Click on a repeated header row: it is painted, not
   written, and read-only, so no caret goes there and typing changes nothing; click the row below
   it to type. In Source change the log's `Time` to `Hour`: every repetition reads "Hour". Undo.
10. Add a few lines before the log in Source: rows move from one column to the next and from the
   first page to the second, and the repetitions follow the breaks. Undo. Give the table
   `header-rows: 30`: refused at its first row (problem 3089), since thirty header rows repeated
   in every column would leave no room for a row. Undo.
11. The page before the log holds Table 4, "The crews by boat.", which is `span: all`: it stands
   across both columns of its two-column paginate, its columns shared out of the two columns'
   width, and the text after it goes back to the columns. "Curlew" is
   `\cell(row-span: 2, vertical-align: center)`: it stands beside Ada's and Tom's rows, centred
   down both, its white fill over them, and the hairline between those rows stops at it; "Grey
   Lady" spans three rows. Every other body row is filled sand by the table's
   `alternate-fill: sand`, counted from the first body row. In Source change Tom's cell to
   `Tom\newline{}and Kit`: Tom's row deepens and Curlew stays centred down both rows. Undo. A table breaking puts the rows a cell spans on one side of the break,
   never parted.
12. In Source give Curlew's cell `row-span: 9`: it is refused at `9`, since it would run past the
   table's last row. Change the table's `span: all` to `span: 1`: refused at `1` (a span is `all`
   or 2 to 16). Undo each.
13. Below Table 4, "List of tables" is `\contents(\table, page-numbers: true)`: one read-only line
   per table, its number and caption, then a tab and the page its first line is set on (its
   caption's, when written above its rows), "Table 6 The day's log at the outer wall." with the
   log's first page. In Source change Table 1's caption to `Tide readings.`: its entry reads
   "Table 1 Tide readings." Undo. Click in a cell of Table 1 and type a few letters quickly: each
   lands once, in order, though every edit composes again until the page numbers settle. Undo. In
   the Outline, put the Source caret on an empty line and press **List of tables**: Source writes
   another `\contents(\table, page-numbers: true)`. Undo. `\contents(\table, depth: 2)` is
   refused at `2`, since tables have no levels.
14. Export a PDF and open its tags in a reader that shows them (`pdfinfo -struct-text`): each
   table is a `Table` holding its `Caption`, a `THead` of `TH` column headers and a `TBody` of
   `TR` rows of `TD` cells; Curlew's cell says `/RowSpan 2`, the log's footer row is a `TFoot`, and
   the log's header row, painted again on every page it continues on, is read only once.
15. The page before the log holds Table 5, "Gauges along the wall.": "North pier" and "Outer
   wall" are `\cell(rotation: 90deg, vertical-align: bottom)`: each is turned a quarter
   counter-clockwise, reading up its narrow column from the header row's foot; "Inner basin" is
   `270deg`, reading down from the top, and the header row, which has no `min-height`, is as deep
   as "Inner basin", the longest name, and its insets. "repairs" is `\cell(rotation: 90deg,
   row-span: 2)`, standing in the Middle and Morning rows of the Outer wall column, with a barrier
   pictured in its line (a sized `\group`), turned with the word and counted in its length. The Middle
   row's "off" is `180deg`, upside down in its cell, and an underlined link: its underline is drawn
   above the upside-down word, turned with it, and in an exported PDF its link box stands over it. Click inside "North pier": the caret lies across the page, turned with its
   text; type `X` and it is written into the cell, the row growing if it is now the longest.
   Undo. Click inside "Outer wall" after "Outer" and press Enter: `\newline{}` is written there and
   "wall" turns into a second line beside the first, the row as deep as "Inner basin" still.
   Undo. Click inside "repairs" and type `X`: it is written into the spanning cell. Undo. Press
   Home, move right past "repairs " and press Delete: the barrier's whole `\group` goes and the
   cell is shorter. Undo. In
   Source write "repairs" as "repairs to the outer wall": the cell, longer than its two rows,
   deepens the Morning row. Undo. In Source put the
   caret in "Inner basin" and choose **Edit → Turn table cell…**, enter `0`: the cell is written
   `\cell{Inner basin}` and its heading stands upright at the top of the row, one Undo step. Undo.
   Put the caret in "Watch" and turn it `90`: it is written `\cell(rotation: 90deg){Watch}` and
   reads up the first column. Undo.
16. In Source change the table's second column from `14mm` to `6mm`: refused at "North pier"
   (problem 3155), since its line, turned, no longer fits across the narrower column. Undo.
   Give the header row `min-height: 40mm`: the row is 40mm deep, "North pier" and "Outer wall"
   still read up from its foot and "Inner basin" down from its top. Undo. Click inside "North pier",
   press Home and Shift+End and press **Strike**: Source writes `\strike{North pier}` and its line
   runs up the column through the turned letters. Undo.

A table breaks between its rows: a row that does not fit where it falls moves to the next column
or page, and its header and footer rows repeat after every break. A table spanning columns breaks
on into the next frame still spanning, its header rows repeated. A cell turned a quarter is as
deep as its widest line; turned text is typed into, struck and underlined where it stands. The example is
[tables.litryn](../examples/tables.litryn).

### Spanning paragraphs

Open **Spanning paragraphs** from the example gallery. The article has three columns; the `title`
and `quote` styles set `span: all`, the `note` style `span: 2`, and the paginate sets
`column-balance: true`.

1. The title stands across all three columns at the top. The two paragraphs below it are balanced
   in three columns of even height and read down each column to the quote, which stands across
   all three columns below them, its space before it; the next two paragraphs go on in a new band
   of three columns under the quote. The note stands across the first two columns, the third
   beside it empty, and the last paragraph's band is balanced too.
2. Click just before “ledgers”, the start of the quote's second line, and type `X`: Source writes
   it before `ledgers`. Press Backspace. Click over the third column to the right of that line's
   end: the caret goes to the end of the quote's line, since the span holds that place; type `X`
   and it is written after `back.`. Press Backspace. Click at the start of the third column's top
   line and press Up: the caret goes to the second column's last line, as the text reads, not to
   the title above. Down at the end of the first column goes to the top of the second; Down on the
   quote's last line goes into the first column of the band below it.
3. Choose **Styles → Edit style**, pick the `quote` style and **Span**: it reads “Declared span”.
   Enter `2` and apply: Source writes `span: 2`, one Undo step, and the quote stands across the
   first two columns, its lines narrower. Click **Use inherited value**: Source removes `span: 2`
   and the quote is set in the columns with the rest of the text. Undo each.
4. In Source give `note` `span: 17`: it is refused, located at `17` (a span is `all` or 2 to 16).
   Give it `split: 2` instead: the note is refused at its text, since a spanning paragraph is not
   split. Undo.
5. In Source remove `column-balance: true`: the last band fills its first column first and the
   other two stay empty. Undo. A spanning paragraph that does not fit in the rest of its frame
   goes on spanning at the next frame's top; in frames of one column a span does nothing.

The example is [span.litryn](../examples/span.litryn).

### First-line styles

Open **First-line styles** from the example gallery. `first-line-style: smallcaps` on the
`opening` style sets the first line of each opening, as composition breaks it, in small capitals.

1. The first line under "The harbour" is in small capitals and runs the full measure; the lines
   after it are set as usual.
2. Under "The river", the `chapter` style adds a two-line drop cap: the cap keeps its own red, and
   the rest of its first line takes the small capitals.
3. Click at the start of the first opening and type a few words: the small capitals follow the
   new first line, ending where the styled words still fit. Source holds only the words you typed.
   Undo it.
4. Open **Styles**, open **Edit style — all references**, choose `opening` and the property
   **First line style**, choose `capital` in **First line in** and choose **Set local value**:
   Source writes `first-line-style: capital` in place of `smallcaps`, one Undo step, and the first
   line turns red in the text's own capitals. **Use inherited value** removes the option. Undo
   both.
5. In Source add `underline: true` to the `smallcaps` style: it is refused, located at the
   `first-line-style:` value (problem 3087), since a first line takes no lines drawn under it.
   Undo it.

The example is [first-line.litryn](../examples/first-line.litryn).

### Baseline grid

Open **Baseline grid** from the example gallery. The document sets `baseline-grid: 12pt`, and its
style, `body`, sets `baseline-grid-align: true`, which every paragraph takes: the headings and the
quote too.

1. The two columns' lines stand level across the gutter, line for line, although the headings are
   15 points with spaces of 7 and 5 points round them, and the quote is 10 points with 5 points
   before and after: every line's baseline is on a grid line 12 points apart from the columns'
   top. The columns are balanced, and each ends on the grid.
2. Click just before “printed”, the start of the first paragraph's second line, and type `X`:
   Source writes it before `printed`. Press Backspace.
3. Choose **Styles → Edit style**, pick the `quote` style and **Align to baseline grid**: it reads
   “Current value is inherited” (from `body`). Leave the box clear and apply: Source writes
   `baseline-grid-align: false` in the quote style, one Undo step, and the quote is set at its own
   12-point leading from where its space before it ends, off the grid; the paragraph after it
   returns to the grid. Undo.
4. Open **View → Document typography**: **Baseline grid (pt)** reads 12. Enter `24` and **Apply
   grid**: Source writes `baseline-grid: 24pt`, one Undo step, and every aligned line takes a whole
   24-point step, so the text stands double spaced. Enter `6` in **Grid start (pt)** and apply:
   every grid line moves 6 points down. Undo each.
5. In Source give the quote `leading: 13pt`: each of its lines needs more than one grid step and
   takes two. Give `body` `baseline-grid-align: 1`: it is refused, located at `1` (the alignment is
   true or false). Undo.
6. Choose **View → Baseline grid lines**: faint blue lines run down both columns, 12 points apart
   from the columns' top, and every baseline stands on one. They are on screen only: Source, Undo,
   the PDF and the proof are unchanged. Set the grid to 24 again and they follow; clear the box and
   they go.

The example is [baseline-grid.litryn](../examples/baseline-grid.litryn).

### Discretionary hyphens

Open **Discretionary hyphens** from the example gallery. `\-` marks where a word may break: it
shows nothing unless a line ends there, and then a hyphen.

1. The columns set `hyphenate: false`, yet the heading and the first paragraph break inside
   `harbour\-master` and `moor\-ings` with a hyphen at the line's end. The other marks, such as
   `tide\-tables`, fall inside lines and show nothing.
2. The second paragraph has no marks: its long words stay whole and the lines around them end
   early. Put the Source caret between `harbour` and `master` there and choose
   **Edit → Insert discretionary hyphen**: Source writes `\-`, and the word may now break there.
   Undo.
3. The third paragraph hyphenates (`hyphenate: true`), but `coast\-guard\-station` and the other
   marked words break only at their marks, as a word holding `\-` does.
4. The last line begins with `\--`, two hyphens of text. In Pages, put the caret at the start of a
   paragraph and type `--`: Source writes `\--`, since a line of source beginning with `--` would
   be a comment. Typed anywhere else, `--` stays as typed.
5. Put the Source caret just before a hyphen and choose **Edit → Insert discretionary hyphen**:
   it is refused, since `\-` followed by a hyphen reads as `\--`, two hyphens.
6. In Pages, put the caret at the start of a line that follows a mark's hyphen (step 1) and press
   Backspace: Source loses that `\-` whole, and the word no longer breaks there. Undo.

The example is [discretionary-hyphens.litryn](../examples/discretionary-hyphens.litryn).

### Page references

Open **Page references** from the example gallery. `\ref(weir, show: page)` is the number of the
page the heading `weir` was set on. The number is part of the text, so it can move what it points
at: the publication is composed again until every page reference reads its target's page, at most
four times.

1. Page 1 reads "The weir is described on page 2, the ford on page 3 and the estuary on page 4",
   the survey post is Figure 1 on page 3, and "The guide has 4 pages" (`\page-count`). Page 4
   points back to pages 3 and 2 and ends "This sentence is on page 4" (`\page-number`). Below the
   introduction, `\contents(depth: 1, page-numbers: true)` lists each chapter with its page at
   the right edge, after a dotted leader: the `for: \contents` style sets
   `tab-stops: [(at: end, align: end, leader: ". ")]`.
2. In Source, copy the weir section's last paragraph and paste it twice more after it, until the
   section runs onto a second page: the ford, the figure and the estuary move one page on, every
   reference to them and every contents entry follows, the guide has 5 pages and the last
   sentence is on page 5. Undo.
3. **Pages → Page numbering** on the paginate: choose **i, ii, iii** and Apply. Every page
   reference now reads ii, iii, iv. Undo.
4. Put the Source caret at the end of "by the sea wall." and type ` The ford is on page `, then
   choose **Edit → Insert page reference…** and answer `ford`: Source writes `\ref(ford, show: page)` and
   the page reads 3. Undo returns the text you typed before it.
5. Change `ford` in that reference to `nowhere`: it shows `[missing: nowhere]` and Problems
   locates it. Undo.

A reference whose page changes every time it is set (a document built to oscillate) is an error
at its first reference after four compositions; export is refused until it is resolved.

The example is [page-references.litryn](../examples/page-references.litryn).

### Document layers

Open **Document layers** from the example gallery. `\document(layers: [background, text, notes],
default-layer: text)` declares paint order by name, bottom first.

1. On page 1, the stamp is listed first in the paginate's `decorations:` yet paints above the text:
   its artwork's group is on the `notes` layer. The paper grain, listed last, paints under
   everything on `background`. The text is in the default layer, `text`.
2. **Pages → Layers** on either page: each top-level row names its layer after its kind.
3. On the plate, the backdrop group, caption frame and note group are written background, text,
   notes. In Source, move the `notes` group above the `background` one: it is refused at the group,
   since a page's children follow the declared order. Undo.
4. Give the stamp's artwork a second top-level group on another layer: refused at the artwork, as
   an artwork painting on several layers is not supported yet. Undo.

The example is [document-layers.litryn](../examples/document-layers.litryn).

### Non-printing layers

Open **Non-printing layers** from the example gallery. `\document(layers: [art, text, notes],
default-layer: text, non-printing: [notes])` lists the `notes` layer as not printing.

1. The yellow guide and the note's text are on `notes`: the page shows them, and the note's frame
   takes its story like any frame. In **Pages → Layers** their rows are marked "non-printing".
2. **Export… → Download PDF proof**: the wash and the body text are there; the guide, the note and
   its heading are not, nor are they in the PDF's text or tags.
3. **Pages → Layers → Document layers** lists `notes`, `text` and `art`, top first. Clear
   **Non-printing** on `notes`: `non-printing:` leaves `\document` in one source edit, and the next
   export prints the note. Undo: the bytes are back. Check it again to write `non-printing: [notes]`.
4. In Source, write `\ref(check-figures)` in the body frame's text: a problem at the reference,
   since output has nothing there to refer to, and export is blocked until it goes. Undo.

```sh
litryn compile examples/non-printing.litryn -o non-printing.pdf --font-dir tests/fonts/tinos
```

The example is [non-printing.litryn](../examples/non-printing.litryn).

### Text in a frame

Open **Text in a frame** from the example gallery. The headline and the caption are written inside
their own `\frame(…){…}` in Source; the article is a story whose `through: [left, right]` runs it
from the left column into the right one. Click the headline and type a word: only the headline's
braces change in Source, and the caret behaves as in any story. Undo restores the exact bytes.
Such a frame takes no story options and no list can name it; give it a `\block` inside its braces
for other text settings. It needs no id: the caption's frame is written `\frame(x: …, …){…}`
with none, takes typing the same way, and the editor knows it as `@frame1`, which Rename refuses as
derived. Delete `left,` from the left column's frame instead and it is refused at
that frame (problem 3047): without text of its own a frame needs the id the story's list names.
Undo. The example is [frame-text.litryn](../examples/frame-text.litryn).

### Native graphics

Open `examples/publishing-graphics.litryn` and explicitly enable evaluation.
The first page has editable native text over a blue rectangle; the second has a
native line. In **Publication → Graphics**, select **Rectangle**, set X to `3/4`, then **Apply
graphic properties**. In **Pages → Layers**, select the rectangle and **To front**: the shape moves
in front of the text. Undo twice restores the exact original source. Select **Line** to edit its
signed run from its start, which Source writes as its `to:`, in the line's own coordinates, and
its positive stroke width.
To duplicate, choose a page and **Create from these properties**: the copy has no id. **Delete
graphic** removes only that object; Undo restores it. Shapes grant no text-selection authority.
Use a document with a story while graphics-only publication support is unfinished.


### PNG image placement

Open `examples/publishing-graphics.litryn` and explicitly enable evaluation.
In **Publication → Images**, select `examples/resources/gradient.png`. Choose its page, X, Y
and a Width or a Height, and **Create from these properties**: an image has no id, so the new one
is listed as **Image** and its node, `#N`. Selecting a file alone changes nothing. Width or height scales the image and the
other follows its proportions; with neither it paints at its natural size, its pixels at their
stored resolution (72 per inch when the PNG states none). Both together refuse: a box is a
group's. **Fit** (*Contain*, *Cover*, *Stretch*) and **Content align** with **Apply fit** write
the `fit` and `content-align` of the group holding the image, wrapping it in a new group when
none does; neither clips by itself, and the group's clip is in Layers. The **Crop** tool drags
that group's box as a window with `clip: bounds`, or moves the image behind it. **Fit once**
writes the fit as the image's own placement instead.
Apply a fit, duplicate (Create again with no file), then Delete and Undo.
The source text, image mutations and native typing use one journal.

A PNG is read in every form (grey, palette, 16-bit, interlaced, with `tRNS`); an image has no fixed size limit. Unsupported
codecs and metadata and invalid placements refuse visibly, naming why. Images grant no text caret. A source-only save names each image's file by its
project path, not its bytes: keep the file beside the source, or reopen and supply it under
**File → Dependencies** to repair a missing file without a source/history change. Project Save/Open is described below.


### Image and graphic handles

In a current **Show all pages** publication choose **Select objects**. Select an image,
rectangle, ellipse or line to populate its numeric properties. Drag inside its dashed box to
move it, or drag the corner handle to resize; for a line this changes its `to:`, and moving a
line changes only its `x` and `y`, its `to:` going with them.
Arrows move by1/64 inch; Alt+arrows resize, Shift uses1/8 inch. Escape cancels.
The visible inch rulers/reference grid do not change those relative snapping steps.
Return to **Edit text** for native text selection; guides disappear from that view.
Image handles retain its exact PNG; a group that fits an image is what moves it, so its handle
refuses and says so. All accepted object edits share
Undo with source and text; invalid line endpoints and stale gestures refuse visibly.

### Save a project with its image files

Use the matching native or browser-owned build with the pinned **Tinos** family
and all four bundled Tinos faces. Open `examples/publishing-graphics.litryn`, trust
it, and place `examples/resources/gradient.png` using the image controls above.
Press **Download project**. The `.litryn-project` file contains exact source, the placed PNG at
the path its image names (`images/…png`), the licensed fonts and the declared layout profile. Ordinary
**Download source** remains source-only. A download is an exported copy, not an
acknowledgement that an OS-linked file was saved.

Open the downloaded project through the existing **Open** control. The source and its files, at
their paths, open together as a new untrusted document with empty history.
Grant trust explicitly; the same native placement becomes current. Type in the
native text frame and Undo to verify that the reopened document has its own journal.
Saving an invalid but admitted source does not require a successful preview.

A mismatched profile or an incomplete project refuses before replacing the current document, and
so does a file the editor cannot use (bytes that are no usable PNG): the message names the file
and the current document stays exactly as it was. After structurally valid project
validation, **Download exact source from refused project** offers a separate source
file; it does not migrate the profile, discard wrappers or enable evaluation.
The profile currently requires the pinned providers/static Tinos family. Custom
host fonts retain normal source Save/Open but are not this portable profile.
The project transport has no size bound of its own.
For browser recovery, enable **Keep local recovery copies for this tab** after
placing the image. Wait for a row labelled **checkpoint with files and matching
profile**, reload, then Restore and grant trust again. The exact image, at its path, and native
text return with a fresh journal. If the profile/files cannot be read, the row says
**source-only**. If the editor refuses one of the copy's files, Restore names it, keeps the current
document and offers to restore the exact source only.
Restore then asks for explicit source-only confirmation. Download recovery copy
always downloads exact source; use Download project for a complete file package.

The canonical version-control form is an unpacked directory of those exact entries.
On Linux, use new destinations (existing files/directories are refused):

```sh
node tools/project.mjs unpack Publication.litryn-project publication
node tools/project.mjs pack publication Copy.litryn-project
node tools/project.mjs extract-source Copy.litryn-project Exact.litryn
```

The tool does not run Lua, compose, fetch resources or claim that a project is
complete when entries are missing. It verifies manifest byte identities; editing
canonical entries requires corresponding identity metadata updates, rather than
silently accepting a corrupted transfer. `.git` metadata is never packed. If a
filesystem error interrupts unpacking, inspect the newly created directory; its
manifest is published last and no existing project is overwritten or deleted.

### Independent publishing SDK client

The browser asset build also contains `publishing.html`. Open that path at the
existing browser launch URL for a small independent source/frame client. Choose
**New**, explicitly **Trust evaluation**, replace `\blankline` with prose,
and **Apply source edit**. Frame width, Undo, exact source/project downloads and
canonical layout facts use the same engine owners. Unapplied drafts must be applied
before another action. This is an SDK example, not the visual canvas replacement.
The [SDK contract](PUBLISHING_SDK.md) includes the headless checked-automation command
and source/profile comparison procedure. Its Preflight and PDF/SVG controls use
the same native proof service as the primary editor.

### Current native proof downloads

Open **Paragraph styles (development)**, explicitly trust it, and show all pages.
In **Publication → Current native proof**, select **Preflight**. A current fitting
publication reports zero blocking stories. **Download PDF proof** emits all pages;
**Download SVG page** uses the one-based page input. Neither action recomposes,
changes source/history, marks a source Save or upgrades typography. Close the panel
and continue editing with the same native reader.

To exercise blocking and repair, open the publishing stories example, change the
Article composer to Line-oriented and
show all pages. Set the `lead` frame height to `1/8` inch. Preflight names Article
as overset and offers its story controls; export explicitly refuses. Undo the
geometry change and run current preflight again. Unplaced and overfull stories
also block proof. Missing resources, invalid styles or failed composition must be
repaired before a current complete publication can be exported.

To see links and structure, open the **Tagged publication** example, then **Export… → Download PDF
proof**: in a PDF reader its links follow, including across the wrapped line, and with poppler
`pdfinfo -struct-text` lists its headings, lists, quotation, figure description and links in reading
order. The reader's bookmarks panel lists its two headings, the second nested under the first, and
each goes to its heading (`pdftohtml -xml -stdout` prints the same outline). On the second page its
footnote reads as a `Note` where its mark stands, the mark its `Lbl` and the note's text inside it,
and `comme il se doit` as a `Span` whose language is French; delete `\format(language: fr){…}`
around those words in Source and the next PDF reads them as English text of the paragraph. Its last paragraph is a `\quote`, set in by a step. Click in it in Document: letters type and
delete there as in any paragraph, Enter breaks it into two paragraphs of the quote and Backspace
at the second's start joins them again, and **Bold** over a word writes `\strong{…}` inside it;
Undo each. In Source select a plain line of your own and
press **Quote** to wrap it in one, and Undo removes it. The reader's title bar shows **Tagged
publication**, and `pdfinfo` lists its title, author, subject and keywords: they are `\document`'s
`title:`, `author:`, `description:` and `keywords:`. Open **Export…** again: **Document identity**
shows them. Change the title, type `structure, links` as the keywords and press **Apply**: Source
writes the title and a keyword list into `\document`, each field one Undo step, and the next PDF
carries them. Clear a field and apply to write it empty. From
the command line it compiles from its own directory, whose `resources/gradient.png` its figure names.

PDF uses native vector outlines, straight-alpha raster images and each colour in its own
space (sRGB, grey, CMYK or the document's CMYK profile, Lab, spot inks; see
[Print colour](LIVE_PUBLISHING.md#print-colour)), with authored trim/bleed boxes. Its text can be searched and copied in reading order, its links work
and it is tagged to a [stated profile](LIVE_PUBLISHING.md#tagged-pdf-profile). It is not PDF/UA, PDF/X (that is
**Download PDF/X-4**, [Print-ready](#print-ready)), color-managed
commercial-print output or a claim of cross-viewer pixel identity. A download
request is separate from confirmation of durable storage. The headless command in
[the SDK guide](PUBLISHING_SDK.md#headless-checked-automation) emits the same native
PDF into a new directory with exact source/project and a final result record.
### Field Notes: four-page editorial walkthrough

Choose **Examples → Field Notes — four pages**. The explicit bundled-example
selection enables evaluation of its visible edition registration, as for
other gallery entries. Its original river image travels with the source; opening
the `.litryn` file alone does not acquire `resources/river.png`, which its image names. Ordinary project Open and
recovery require fresh **Trust and run this document** in the primary editor
(**Trust evaluation** in the independent client).

1. On page two, click the article and type. Its story continues through the left
   column of page three and two columns on page four. Compare **Source**, then
   **Undo**: one journal restores the exact bytes. Headings are native `\heading`
   blocks; the generated running headers and folios are read-only.
2. In **Publication**, choose `article` and its `article-open` frame. Change its
   width or height and apply. The three-frame thread recomposes with the authored
   line composer; the headings and pull quote retain paragraph-wide composition.
   Undo restores the frame and source. Use the existing frame tools to create,
   duplicate, move, resize, thread or delete a frame. Keep enough space or preflight
   will report the story as overset; text is retained even when it cannot fit.
3. Select the river image (**Image** `#N`: an image has no id) in the image controls to inspect
   its immutable resource and placement. Shape controls expose the colored panels and rules.
   **Decorations** shows each page's `journal` artwork; changing page order updates the folios
   without editing generated output.
4. **Download project** preserves exact source, all four licensed Tinos font
   faces, the original image and layout profile. Reopen it in a fresh editor or
   the independent `publishing.html` client and explicitly trust evaluation.
   The source-only download deliberately does not embed resources.
5. Show all pages and use **Publication → Current native proof → Preflight**.
   The unchanged example has four pages and no blocked stories. Download PDF and
   select pages 1–4 for individual SVG proofs. Proof uses the current native
   publication; it does not switch composer or recompute typography for export.
6. Enable local recovery, make an edit and wait for its checkpoint confirmation.
   Restore it in the same browser profile. The exact acknowledged source and
   admitted resource/profile checkpoint return in a new **untrusted** document
   with empty history. Save the project separately for durable ownership.

The example deliberately authors the long article with the line composer. Its
paragraph-wide variant reaches the existing search-edge allowance;
there is no implicit fallback or raised quota. Neither this example nor proof
output establishes the unmet responsiveness targets.

## Explicit typography preferences

Open **Examples → Typography preferences**, then **View → Document typography**.
Expand **Advanced objective and scoring**. Set Automatic hyphen penalty to `20000`
and Apply. Inspect Source for the single literal change; Undo restores it exactly.
The other coefficients are separately labelled native costs, with exact integral
values. Score-only is advanced and may produce overfull output; Fit-first minimizes
positive horizontal overflow first. Neither makes proof pass when preflight blocks.
These controls edit document defaults. Use the contextual inspector for a paragraph
override, or Styles for shared declarations and editable named presets.

## Glyph scaling, letter spacing and optical margins

Open **Examples → Glyph scaling and letter spacing** (`editor-microspacing.litryn`), then
**View → Document typography**. Source shows the three justification ranges:
`word-spacing: (min: 100%, max: 100%)` holds every space at its natural width,
`glyph-scaling: (min: 99%, max: 101%)` lets glyphs widen or narrow by 1%, and
`letter-spacing: (min: -0.4%, max: 0.8%)` lets the residual width go between letters, as a share
of the face's own space (in Tinos a space is 0.25em, so 0.8% of it is 0.002em). The Typography
fields read **Word spacing** 100, 100 and 100, **Glyph scaling** 99 and 101, **Letter spacing** -0.4,
0 and 0.8 (min, desired and max, in percent; desired glyph scaling is shown, fixed at 100%). Set
**Glyph scaling max (%)** to `100.4` and Apply: Source becomes
`glyph-scaling: (min: 99%, max: 100.4%)`, only that part changes, and the justified lines
recompose. Set **Glyph scaling min (%)** to `100` and **Glyph scaling max (%)** to `100` as
well: glyph scaling is now off (100% throughout) and letter spacing takes the residual alone. Set **Letter spacing max (%)** to `0`
and **Letter spacing min (%)** to `0` to compare with glyph scaling alone. Undo restores each
step's exact source. **Optical margin alignment** writes `protrusion: true` or `false`. Entries outside
a part's range (word spacing 50% to 200%, glyph scaling 98% to 102%, letter spacing -5% to 5%),
finer than its unit (whole percents, 0.0001%, 0.01%), or that would put min above desired or
desired above max are refused. Only proved Latin left-to-right clusters in justified soft lines
adjust; in a paragraph that is not justified min and max do nothing, and the desired values (the
**Desired spacing** example) set every line.

## Paragraph styles and typed Content

Open **Examples → Paragraph typography**. Headline, Body and Caption share the
story and select their own native settings. In Styles, edit a shared Body
composition field and observe the paragraphs using it. Source shows the deliberate
`hyphenate:false` local override on one paragraph. Removing that local field restores
inheritance; an equal explicit value remains an override. The final two paragraphs
show trusted typed Lua style application to forwarded Content and generated text.
Generated text remains read-only.

Place the caret in a Body paragraph. The inspector shows its effective paragraph
style, alignment and hyphenation with suppliers. Choose hyphenation Off to create
one local override; **Inherit hyphenation** removes that field. Undo restores exact
source. **Advanced typography** opens the dedicated editor; choose Style: Body to
edit every reference, or Selected paragraph to edit one local preference. A mixed
selection shows mixed observations and requires one paragraph for local editing.

In Styles, create **BookBody** from **Book body**, then edit its ordinary properties
or advanced scoring. Choose BookBody in the paragraph inspector to apply it at the
caret. Creation, application and each later edit have distinct reversible source
transactions. Existing names refuse. The preset inherits the document font family;
its other initialized values are readable in the declaration.
