# Working context

Before substantial work, read [docs/STATUS.md](docs/STATUS.md), then the relevant
design document and public headers/tests. STATUS records implemented state,
accepted decisions, unresolved work, and the next task; do not infer completion
from design examples. Keep it current when those facts change so work can resume
without conversation history. Preserve the constraints below.

The active implementation assignment is
[LANGUAGE_12_TASK](docs/LANGUAGE_12_TASK.md): implement the frozen iteration-12
language of [LANGUAGE_12](docs/LANGUAGE_12.md) in slices. Read both before
substantial work. Where the language and model invariants below (grammar, native
vocabulary, extension manifests) conflict with
LANGUAGE_12, LANGUAGE_12 is the target and those bullets describe the current
engine until the owning slice lands and rewrites them; LANGUAGE_12_TASK §3 lists
exactly which. The performance and capacity requirements of
[LANGUAGE_AND_EDITOR_TASK](docs/LANGUAGE_AND_EDITOR_TASK.md) (W11–W12) still apply;
its W5–W7 acceptance is superseded as stated there. The maintainer authorizes broad
prerelease consolidation without legacy compatibility. STATUS and the owning
contracts must continue to distinguish current behavior from pending work.
Preserve the durable source, ownership, trust, correctness and evidence invariants
below.

# Current-state repository policy

Keep the checked-out tree about the system that exists now. Git history is the
archive for superseded implementation milestones, old grammar spellings, one-off
comparison scripts, local evidence transcripts, and obsolete design alternatives.

Retain older material in the live tree only when it still has an operational current
role, such as a regression test, compatibility contract, conformance/version pin,
negative control, or current benchmark/reference oracle. Name tests, comments,
documents, counters, and tools by the behavior they prove rather than the task that
introduced them. When a design is superseded, update current contracts and remove the
obsolete narrative instead of appending another chronological section.

Litryn is unreleased. Optimize for one coherent current language and product. Do not
keep experimental spellings, compatibility aliases, historical product modes,
parallel source formats or parallel runtime routes merely because they existed
before. Litryn has no legacy to accommodate: a removed name is simply unknown, with the same
located diagnostic and exact source access as any unknown name. Do not keep tables, hints or
messages that name removed spellings. Input is not migrated on Open and needs no legacy runtime. A format identifier or
asset/layout compatibility check may remain where it prevents misinterpretation.
This never permits weakening safety, ownership, oracle or evidence requirements.

# Project identity and C style

- The project is Litryn. Public C identifiers use the `litryn_` namespace;
  public constants, enum values, macros, and include guards use `LITRYN_`.
- Public headers live under `include/litryn`. Do not add compatibility aliases for
  the former pre-release namespace.
- Internal link-visible identifiers remain namespaced. File-local `static` helpers
  may use concise descriptive names without the project prefix.
- [docs/STYLE.md](docs/STYLE.md) is authoritative for C naming and formatting and
  names the JavaScript/TypeScript (Prettier) and Python (ruff) formatters;
  `tools/validate.py format` checks all of them.
  Run the root clang-format configuration over changed project-controlled C/H
  files; do not manually introduce a competing style.

# Validation workflow

Do not run tests that switch the maintainer's desktop keyboard/IBus engine without
fresh explicit permission. Nested Xwayland does not isolate the global IBus engine.
Desktop IME tests are default-off and require `LITRYN_ALLOW_DESKTOP_IME=1` after
operator consent; do not set it automatically to complete a validation gate.
Ordinary browser tests must not change or restore the desktop input language.


When a language server is available, prefer go-to-definition, find-references and call
hierarchy over text search for C symbols, especially file-local `static` names. clangd
reads the git-ignored `compile_commands.json` at the checkout root; point it at a
configured tree of that same checkout. Its diagnostics are advisory: the build,
`tools/validate.py modules` (exact include lists) and `tools/run-clang-tidy.sh` are
authoritative, so never drop an include on include-cleaner advice.

Use [tools/validate.py](tools/validate.py) and CTest labels for the normal edit loop.
Run the smallest owning subsystem first (parser, authored, editor, or integration)
instead of repeating the full release matrix after every source change. Before
review, run the native GCC/Clang gate; before accepting production-C work, run
the complete release-grade matrix in [docs/VALIDATION.md](docs/VALIDATION.md).
Focused validation reduces iteration cost; it does not weaken the final acceptance bar.
# Durable engine and editor invariants

- Use portable C17 and the clean C ABI. Core has no C++, OS/graphics/network API,
  mandatory external dependency or mutable global state. Keep private interfaces
  private; do not freeze a general editor-session API during cleanup.
- Caller/context allocators own memory. Direct malloc/free belongs only in the
  explicit system allocator adapter. Make lifetimes, quotas and failure cleanup
  explicit. Prefer dense storage, stable handles and arenas where justified;
  do not split atomic algorithms merely to reduce line count.
- Editable source bytes are persistent authority: preserve arbitrary bytes, BOM,
  NUL, malformed UTF-8 and unedited line endings. New documents use UTF-8 without
  BOM. Byte offsets are not semantic identities. Owner-local revisions reject
  stale edits and wraparound. One Source and one reversible byte journal serve
  source, visual, formatting and history commands.
- Stage complete bounded transactions and reserve history/projection before
  commitment. Failed transactions are unobservable. Source commitment and derived
  rendering outcomes are independent. One visible coordinator owns commit cleanup.
- Tokens partition bytes exactly. Derived data may be incrementally replaced;
  preserve independent full recomputation/reference oracles. Never retain piece
  pointers in tokens or replace source via whole-model serialization.
- Source revision and layout/publication have separate
  identities. Editing requires current publication-bound authority and exact owner
  evidence. Refuse stale targets, generated content and ambiguous relocation.
  Geometry, hit regions and provenance alone do not grant edit permission.
- Preserve exact lost-response replay, duplicate-changed-payload refusal and bounded
  receipt eviction. Preedit is transient and never mutates source. A composition
  end or sink buffer alone grants no commitment authority.
- Parsing/lowering never execute scripts. Evaluation trust is explicit and separate
  from syntax and source ownership. Use the current prose/Content/command grammar.
  Native formatting is Strong (`\strong`), Emphasis (`\emph`), Strike (`\strike`), the
  one-property short forms `\underline` and `\color(value)`, and `\format`/`\block`
  scopes; `\em` is not an alias. Unregistered names receive ordinary diagnostics.
  Besides commands, text has only LANGUAGE_12's notations (`\( … \)`, prose `^{…}`/`_{…}`,
  brace-literal bodies of `\verb` and `\verbatim`, `[[…]]` literal groups at bodies and
  values); there are no other shorthands or source constructors. Common structure is native
  reserved vocabulary needing no setup: `\heading`, `\list`/`\item`, `\link`, `\ref`,
  `\verb`/`\verbatim`, `\figure`/`\caption`, `\table`/`\row`/`\cell`, `\footnote`/`\endnote`/
  `\endnotes`, `\equation`, `\page-number`, `\page-count` (LANGUAGE owns forms);
  appearance comes from named styles, generated numbers and markers stay read-only;
  generated Content keeps real forwarding proof. New source forms must belong to
  the one typed native model with explicit receivers and non-executing inspection;
  do not restore superseded aliases or add a parallel component/slot/macro language.
  One `\paginate` owns its text's pages; "template" means only a starter source
  file copied at New, never a page rule or a Content construct.
- Native core and generic builds need neither C++ nor optional shaping/runtime
  providers. Configure/build stays offline. Preserve pinned upstream bytes and
  explicit invalid-combination/dependency refusals. Version changes require audit.
- One source language and one native document model: a `\paginate` owns its text and
  the pages that text needs, stories own text set in frames, pages own physical geometry
  and order, frames own placed regions, and the ordered page tree (bodies of `\page`,
  including a page written in a paginate's text, with
  `\group`) owns paint order by sibling order alone ([AUTHORING](docs/AUTHORING.md)). Do not
  restore `page:`, `z:` or identifier tie-breaks. Explicit transforms, fitting,
  clipping, masks and opacity belong to `\group`, the one owner of visual composition
  (leaves place and paint); a neutral group remains the identity. Output participation
  is by document layer (`non-printing:`). Common visual operations and typography
  inheritance have distinct documented semantics. The file root admits declarations only:
  root text, bare Content and calls with no receiver are located diagnostics, decided
  without executing anything and with exact bytes kept. No text name is privileged; empty
  source has no paginate, story, page or frame, and output needing pages reports no pages. Editing and output compose with the
  document's selected paragraph or line policy. There is no Writing/Optimize split,
  quality upgrade, optimize-on-idle or typing-time typography downgrade. Generated
  continuation pages derive from source and paginates; they are never serialized
  or recorded as history. Exact dependency matches may reuse plans with fresh
  mappings and placement. Keep cold/full and cache-off controls.
- Supported product paths are defined in STATUS; tests alone do not justify
  retaining an experiment. Direct text editing identifies the real authored owner
  and admitted receiver; ordinary story text currently uses DIRECT_STORY. Generated
  provenance alone grants no edit authority. Never fake a forwarded input.
- Keep exact quantities, layout rounding, glyph/font identity and separate spacing,
  expansion and tracking contributions. Browser shaping/text geometry cannot
  substitute for native editing coordinates. Page/body translation occurs once.
- Use strict GCC/Clang warnings. Preserve allocation-failure/overflow/boundary tests,
  full reconstruction and numerical oracles. Review portability, undefined behavior,
  ownership, accidental dependencies and unnecessary complexity.

# Contract map

Read the relevant contract and public/private headers/tests before changing a
subsystem. These documents own detailed supported profiles and refusal conditions;
this file does not duplicate their evolving implementation inventories.

| Area | Current contract |
| --- | --- |
| Ownership and module/target boundaries | [DEVELOPMENT](docs/DEVELOPMENT.md), [ARCHITECTURE](docs/ARCHITECTURE.md) |
| Language, CST and authored lowering | [LANGUAGE](docs/LANGUAGE.md), [GRAMMAR](docs/GRAMMAR.md), [FRONTEND](docs/FRONTEND.md), [AUTHORED](docs/AUTHORED_SEMANTICS.md) |
| Source planning and Unicode boundaries | [EDITING](docs/EDITING_CONTRACT.md), [UNICODE_DELETION](docs/UNICODE_DELETION.md) |
| Native session/protocol and input | [EDITOR_APP](docs/EDITOR_APP.md), [INPUT_TRANSPORT](docs/INPUT_TRANSPORT.md), [FORWARD_EDITING](docs/FORWARD_EDITING.md) |
| Document model, continuation and layout reuse | [AUTHORING](docs/AUTHORING.md), [LIVE_PUBLISHING](docs/LIVE_PUBLISHING.md), [EDITOR_PROSE](docs/EDITOR_PROSE.md) |
| Typography, paper and paint | [EDITOR_TYPOGRAPHY](docs/EDITOR_TYPOGRAPHY.md), [PAGE_LAYOUT](docs/PAGE_LAYOUT.md), [TEXT_DISPLAY](docs/TEXT_DISPLAY.md), [NATIVE_INSPECTION](docs/NATIVE_INSPECTION.md) |
| Optional execution | [LUA_RUNTIME](docs/LUA_RUNTIME.md), [COMMANDS](docs/COMMANDS.md) |
| Exact values and per-property admission | [QUANTITIES](docs/QUANTITIES.md), [VALUE_MATRIX](docs/VALUE_MATRIX.md) |
| Accepted decisions and deferred designs | [ROADMAP](docs/ROADMAP.md) |
| Provider versions/conformance | [TYPESETTING](docs/TYPESETTING.md), [provider and module checks](tools/validate.py), [Unicode witnesses](tests/unicode/README.md) |

# User-facing delivery

An implemented user-facing capability requires access in the existing editor,
a bundled example and a short manual walkthrough before claiming completion.
Keep unsupported/platform-dependent lanes and experiment restrictions visible.
Library-only results and inactive controls are not completed product features.
Use [EDITOR_QUICKSTART](docs/EDITOR_QUICKSTART.md) as the single launch walkthrough;
keep STATUS current when defaults, limitations or the next task change.
