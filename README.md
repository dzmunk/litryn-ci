# Litryn

Litryn is a pre-release document engine with a portable, dependency-free C17 core
and an optional canvas-first page editor backed by native C or client-side Wasm. Source bytes remain authoritative; source
and supported visual edits share atomic transactions and one Undo/Redo journal.
The same native layout supplies the pages, glyph geometry and editing targets.

There is one source language and one composition model ([AUTHORING](docs/AUTHORING.md)).
Text belongs to a declared owner: `\paginate{...}` sets it on as many generated pages as
it needs, and a `\story` runs through the frames that read it. Pages, paginates, stories,
threaded frames, named styles, decorations, PNG
images and basic graphics are readable declarations. Editing, SVG
and vector PDF proofs use the same native layout with the document's authored
composer; there is no separate final-layout step. **New** opens an empty paginate
ready to type, and typing past the end of a page adds pages. The
[continuous pages](docs/EDITOR_QUICKSTART.md#continuous-pages-walkthrough) and
[four-page Field Notes](docs/EDITOR_QUICKSTART.md#field-notes-four-page-editorial-walkthrough)
walkthroughs cover continuation, project packaging, recovery and the independent
host. This development subset is not commercial-print or universal performance
qualification. See [current capabilities, defaults and limitations](docs/STATUS.md).

A simple document is one paginate:

```litryn
\document(style: (font-family: "Tinos", font-size: 12pt))

\paginate(text){Exact source, with \strong{native formatting} and shared Undo/Redo.}
```

The [language guide](docs/LANGUAGE.md) describes prose, braced Content, named styles,
fixed formatting and `\command` declarations with Lua bodies. Common structure is native
reserved vocabulary needing no setup: `\heading`, `\list`/`\item`, `\link`, `\ref`,
`\verb`/`\verbatim`, `\figure`/`\caption`, `\table`/`\row`/`\cell`,
`\footnote`/`\endnote`/`\endnotes`, `\equation`, `\page-number`, `\page-count`. Besides
commands, text has only inline maths `\( … \)`, prose `^{…}`/`_{…}`, the brace-literal bodies of
`\verb` and `\verbatim`, and literal groups (`\format(...)[[exact text]]`), which supply exact
text at command inputs and values; backticks, dollars, list-like prefixes and stars are ordinary
punctuation.

The language is moving to its [iteration-12 design](docs/LANGUAGE_12.md) in slices
([LANGUAGE_12_TASK](docs/LANGUAGE_12_TASK.md)); [STATUS](docs/STATUS.md) says what is built and
[ROADMAP](docs/ROADMAP.md) what the maintainer deferred.

## Build and test

Core requires CMake 3.31.6 or newer and a C17 compiler. Native configure/build never
downloads dependencies. Core needs neither C++ nor optional runtime/shaping providers.
Use fresh build directories so existing editor assets stay usable.

```sh
cmake -S . -B build-core -DLITRYN_PROFILE=core
cmake --build build-core -j4
python3 tools/validate.py --jobs 4 parser
```

For the editor, follow the single [build, launch and Archive walkthrough](docs/EDITOR_QUICKSTART.md).
It uses locked frontend packages, pinned native providers and matching Emscripten
inspection assets. Startup identifies the worker, inspection assets, compiler and
providers. Opening a document does not grant evaluation trust automatically.

Before review:

```sh
python3 tools/validate.py --jobs 4 --build-root build-review \
  native
python3 tools/validate.py --jobs 4 --build-root build-review-app \
  editor-app --suite smoke
```

Browser prerequisites and the
complete production-C release matrix are in [VALIDATION](docs/VALIDATION.md).
Smoke is a development gate; platform/manual blocks remain explicit. Desktop IME
requires fresh operator consent and is never enabled by ordinary automation.

## Find the owner

| Need | Start here |
| --- | --- |
| Current capabilities and remaining work | [STATUS](docs/STATUS.md) |
| Active language and editor implementation task | [LANGUAGE_AND_EDITOR_TASK](docs/LANGUAGE_AND_EDITOR_TASK.md) |
| Code/target map and one edit's ownership | [DEVELOPMENT](docs/DEVELOPMENT.md) |
| Build profiles, executable gates and evidence | [VALIDATION](docs/VALIDATION.md) |
| Working rules and C style | [AGENTS](AGENTS.md), [STYLE](docs/STYLE.md) |
| Source language and grammar | [LANGUAGE](docs/LANGUAGE.md), [GRAMMAR](docs/GRAMMAR.md) |
| Source/visual session and wire contract | [EDITOR_APP](docs/EDITOR_APP.md) |
| Document model, pages and continuation | [AUTHORING](docs/AUTHORING.md) |
| Typography and paper coordinates | [EDITOR_TYPOGRAPHY](docs/EDITOR_TYPOGRAPHY.md), [PAGE_LAYOUT](docs/PAGE_LAYOUT.md) |

Public C headers live in `include/litryn`, core implementation in `src`, private
native application/hosts in `cli`, and browser/Node application code in `apps/editor`.
The [developer map](docs/DEVELOPMENT.md) links the specialized contracts and retained
independent numerical/reference oracles. Git history holds superseded milestones.

The [heading example](examples/headings.litryn) demonstrates native headings, which
need no setup. Browser-owned sessions also offer opt-in exact-source local recovery;
see the [walkthrough](docs/EDITOR_QUICKSTART.md).
