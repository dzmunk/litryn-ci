# Litryn code style

This document defines the naming and formatting conventions for Litryn-controlled C
and header files, and the formatters for the project's JavaScript, TypeScript and
Python. The root `.clang-format` is the mechanical authority for C layout; the root
`.prettierrc.json` and `ruff.toml` are the authorities for the other languages.
Changed project-controlled files must be formatted before commit.
Generated, vendored, and retained external files are excluded.
`python3 tools/validate.py format` checks all three languages.

## Names

The project hierarchy is Litryn, Litryn Core, Litryn Editor, Litryn CLI,
and Litryn SDK (future). The source language is called Litryn source or the Litryn
language unless a separate name is adopted later.

Public exported functions use:

```c
litryn_<subsystem>_<operation>()
```

Public types use the `litryn_` prefix. Public enum values, constants, macros, and
include guards use `LITRYN_`. Public headers live under `include/litryn` and are
included as `<litryn/name.h>` by consumers. There is no compatibility namespace for
the former pre-release names.

Prefer verb-oriented operation names such as `create`, `destroy`, `compact`,
`replace`, `validate`, `seek`, `copy`, `visit`, `lower`, and `compare`. Boolean and
query names should state the question, such as `is_valid`, `has_error`, or
`can_reuse`. Avoid vague link-visible names such as `process`, `do_work`, `thing`,
or numbered helpers.

Internal symbols declared in private headers and visible at link scope retain a
clear `litryn_` or subsystem-specific namespace prefix. File-local `static` helpers
do not require a `litryn_` prefix; concise names such as `seek_leaf`,
`rebalance_leaf`, and `validate_origin` are preferred when their file provides
enough context. Keep useful subsystem context when it improves clarity.

## Layout

- C uses an Allman brace layout. Opening braces are on the following line, and
  `else` begins on the line after the preceding closing brace.
- Indentation is four spaces. Tabs are not used.
- The target column limit is 100.
- Pointer stars bind visually to the declarator: `litryn_source *source`.
- Give each local variable its own declaration statement. Clang-tidy enforces
  this with `readability-isolate-declaration`; preserve initializer order.
- Control-flow bodies and function bodies are not collapsed onto one line.
- Structs, enums, loops, switches, and case blocks follow the same brace policy.
- Function declarations, definitions, and calls keep the function name and first
  parameter or argument on the same line when the formatter can do so. Wrapped
  items align after the opening parenthesis; do not manually build alignment that
  the formatter will replace.

Representative declarations and calls:

```c
litryn_result litryn_source_apply(litryn_source *source,
                                  litryn_u64 expected_revision,
                                  const litryn_source_edit *edits,
                                  size_t count);

result = litryn_source_apply(source, revision, edits, edit_count);
```

Do not use broad `clang-format off` regions to fight deterministic wrapping.
Formatter-disable regions are reserved for exceptional tables or macros where
automatic layout materially harms readability.

## Aggregate initialization

Named multi-member aggregate initialization uses C designated initializers when
members carry independent semantic meaning. This makes requests and records
readable at their construction sites and prevents a member-order change from
silently assigning an expression to the wrong member. The convention is source
style; it does not change C layout or ABI.

Retain `{0}` for concise complete zero initialization. Arrays and clear
single-member wrappers such as `litryn_source_id` and result-local handles do not
need struct-style designators. Do not reorder side-effecting expressions during a
conversion, and remember that omitted designated members still zero-initialize;
normal API and invariant validation remains required.

## Clang-tidy

The production static-analysis baseline uses LLVM clang-tidy 22 or later (first 22.1.8, now 23), configured
by [`.clang-tidy`](../.clang-tidy), with every selected diagnostic treated as an
error. Run it against a Clang compilation database from the repository root:

```sh
tools/run-clang-tidy.sh build-clang
tools/run-clang-tidy.sh build-clang src/native_edit.c src/forward_targets.c
```

The mandatory scope is every `src/*.c` translation unit. `app/*.c` and `cli/*.c` are
audited when the corresponding optional hosts are configured. Tests and benchmarks are
not part of the initial mandatory gate because their malformed-byte fixtures,
deliberate negative controls, and failure injection are intentionally unusual;
compiler warnings and their existing runtime checks remain mandatory.

The script selects the newest installed clang-tidy of major 22 or later, or the explicit
`LITRYN_CLANG_TIDY` path, reports the major it ran, and rejects an older one: a newer major may
add diagnostics, which are fixed like any other. Normal compilation never requires the analyzer. The
LLVM 22.1.8 packaged check list calls the selection-assignment check
`bugprone-assignment-in-if-condition`; the requested newer spelling
`bugprone-assignment-in-selection-statement` is unavailable. This LLVM build
lists `modernize-use-designated-initializers` and accepts its C options, but does
not emit that diagnostic for C17 translation units. The project convention is
therefore reviewed directly on this pinned generation while the check remains
enabled for a future implementation that diagnoses C.

An LLVM-major upgrade is deliberate: verify the configuration, inspect the full
active check list, run the complete production baseline, and review changed or
new diagnostics before changing the canonical generation. Clang-tidy complements
compiler warnings, GCC `-fanalyzer`, sanitizers, allocation-failure sweeps, and
differential tests; it replaces none of them.

## Formatter

The formatting configuration uses clang-format with C language mode and is intended
to produce a consistent style across the project's C source and header files.
Run it from the repository root:

```sh
clang-format -i path/to/changed.c path/to/changed.h
```

The configuration uses a 100-column limit, four-space indentation, spaces
instead of tabs, Allman braces, and right-aligned pointers. Function arguments
and parameters are bin-packed where possible.
`AllowAllParametersOfDeclarationOnNextLine: false` prevents clang-format from
moving an entire parameter list onto the line following the function name when
it does not fit. Long declarations, calls, or aggregate initializers may still
be expanded across multiple lines according to clang-format's deterministic
formatting rules; these layouts should be accepted rather than overridden with
widespread formatting suppression or manual alignment. Short blocks, functions,
conditionals, loops, case labels, and enums are kept on multiple lines.
Case labels are indented, definition blocks are separated, and consecutive empty
lines are limited to one. Empty lines at the beginning of files and blocks
and at the end of files are removed, and files are required to end with a newline.

## JavaScript and TypeScript

The pinned Prettier in `apps/editor` formats every project `.js`, `.mjs` and `.ts`
file: the editor app and host, the publishing SDK, `app/*.js`, `tests`, `tools` and
`benchmarks`. The root `.prettierrc.json` matches the C limits where they apply:
100 columns and four-space indentation, with single quotes. Prettier is used instead
of clang-format's JavaScript mode, which breaks lines inside `${…}` substitutions
of the browser-evaluated template strings that tests rely on, and reorders imports
unless told not to. Run it from `apps/editor`:

```sh
npm run format        # rewrite
npm run format:check  # check only
```

The root `.prettierignore` lists generated files; `host/protocol_constants.mjs` is
written by `tools/editor_protocol.py`. Prettier needs the installed `apps/editor`
dependencies; without them the format check reports UNRUN.

## Python

Python tools and tests use `ruff format` with the root `ruff.toml`: 100 columns,
four-space indentation and ruff's default double quotes. Ruff is not a project
dependency. Put it on `PATH` or set `LITRYN_RUFF` to its executable; otherwise the
format check reports UNRUN.

```sh
ruff format $(git ls-files '*.py' | grep -v '^dependencies/')
```

Lua exists only inside Litryn documents and C test strings; there is no standalone
project Lua source and no Lua formatter.
