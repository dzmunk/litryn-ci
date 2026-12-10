# Language and publishing roadmap

The shared language and publishing decisions, the coverage state of each workstream and the
deferred designs. [STATUS](STATUS.md) is the account of what works now, owning contracts
(GRAMMAR, LANGUAGE, AUTHORING, CONTENT_VALUES, ...) hold the detail and
[INVENTORY](INVENTORY.md) holds every removal and its reason. *Implemented* means the owning
contract, tests, example and walkthrough exist; *deferred* means designed here and absent from
the language, with no dormant syntax.

The active implementation priority is [LANGUAGE_12_TASK](LANGUAGE_12_TASK.md): the
iteration-12 language of [LANGUAGE_12](LANGUAGE_12.md), in slices, with the performance and
capacity requirements (W11–W12) of [LANGUAGE_AND_EDITOR_TASK](LANGUAGE_AND_EDITOR_TASK.md) still
in force. Its completion (§4) covers every construct the
[capability matrix](LANGUAGE_12_CAPABILITIES.md) marks in scope; the constructs the maintainer
deferred are listed [here](#language-12-deferrals), and the maintainer's rulings on questions
the design left open, with its accepted deviations, under [open decisions](#open-decisions). The assignment is not evidence of
implementation: keep the supported contracts and STATUS accurate until each change is delivered
and verified, then reconcile these decisions rather than retaining parallel designs.

## Shared decisions

Each row names the owner, the supported source form, the stage that validates
it, editing behavior and failure behavior.

### D1 Standard vocabulary: native reserved commands — implemented

Common document concepts are native reserved commands in the fixed catalog
(`src/command_names.h`), not a declarative prelude: a prelude would add setup to
every new document and still need native layout owners. Reserved names cannot be
declared; a `\command` with a reserved name refuses with a located diagnostic.

| Name | Placement | Form | Owner |
| --- | --- | --- | --- |
| `heading` | block | `\heading(name, level: 1..6, numbering:, start:){inline}` | lowering, text flow, typography |
| `verb` | inline | `\verb{literal}` or `\verb[[literal]]` | lowering, typography, text itemization |
| `verbatim` | block | `\verbatim{literal}` or `\verbatim[[literal]]` | lowering (site), typography, text itemization |
| `link` | inline | `\link("..."){inline}` or `\link(label){inline}` | lowering, semantic index |
| `ref` | inline | `\ref(label, show: label, number or title)`, or a heading kind `\ref(\heading(level: k), which:, from:)` in repeated text; generated, read-only | semantic index (pre-layout); a running head reads where the headings were set, after layout |
| `list`, `item` | block | `\list(kind: bulleted\|numbered, start: n){\item{blocks} ...}` | text flow, line placement (start indent, hanging marker) |
| `figure`, `caption` | block | `\figure(name){\group(width: len, height: len, fit: contain, alt: "..."){\image("file")}\caption{inline}}`, or a `\group(…){\artwork-name}` picture | story-flow block object, semantic index |

Validation: the parser only recognizes names and delimiters; lowering validates
argument shape and receiving context; realization validates demanded Content.
Editing: native vocabulary bodies are DIRECT_STORY authored text with the same
proof as `\strong`; generated parts (numbers, list markers, reference text) are
read-only.

### D1a Attachment: adjacency only — implemented

Arguments and the one input attach only when directly adjacent: `\name(`, `)` to `{`/`[[`.
Whitespace, a newline or a comment ends the command, so `A\newline (Aside)` and
`A\newline{}(Aside)` keep the parenthesized text as prose, and in `\strong{A} {B}` the
braced text is a bare group, a located syntax problem (`BARE_GROUP`; GRAMMAR). Inside an
opened argument list trivia remains free, so long declarations still wrap. No attachment
depends on the registry or on invisible whitespace. A formatter never adds or removes a gap at an
attachment point.

### D2 Comments by code and text — implemented

In code (the root, option lists and visual or declaration bodies) `--` opens a comment
anywhere on a line; in text only as the first text of a physical line followed by a space,
tab, line ending or end of input ([GRAMMAR](GRAMMAR.md#comments-and-lua)). A comment ends
with its line; there are no long comments (LANGUAGE_12 §2). Two adjacent
hyphens still end a command name (`\a--b` is `\a` then `--b`). Lua islands keep Lua
comments. Owner: GRAMMAR / parser cursor; the token ledger stays context-free.

### D3 Literal text: long-bracket literal groups — implemented

A literal group is `[` + N `=` + `[` ... `]` + N `=` + `]` (N ≥ 0). It is recognized
exactly where a braced Content argument may attach (same gap rule G, including the
compact formatting commands) and as an argument value. Its payload is the exact bytes
between the delimiters, except that when a line ending immediately follows the
opener, that line ending and one immediately before the closer belong to the
delimiters. Commands, comments, braces, backslashes and quotes are literal inside it.
A payload that contains `]]` uses a higher level (`[=[ ... ]] ... ]=]`). Unterminated
groups own through EOF with a located diagnostic. Recognition never depends on
registration; `\lua` keeps only its braced chunk. As Content it lowers to one Text
with a single verbatim fragment; as a value it is a String. `\verb` preserves
spaces/tabs; `\verbatim` additionally preserves line endings and blank lines.
Elsewhere literal Content follows ordinary prose whitespace display. Visual typing
into a literal body currently refuses (`UNSUPPORTED_TARGET`) and Source editing
remains available; admitting typing that cannot form the closer is future work.
Owner: GRAMMAR / parser / lowering / text itemization.

### D4 Semantic structure — implemented

Roles: heading (block, levels 1–6), code (inline), listing (block), link (inline),
reference (inline, generated), list/item and figure/caption (block). Block constructs are
admitted only in block-receiving Content: story and item bodies. Headings admit one inline
paragraph. Logical
order is source order within a story; stories are ordered by the document's
explicit `reading-order` (on `\document`) and otherwise by declaration order.
Logical order never derives from page or paint order or
coordinates. Heading appearance comes from the named paragraph styles
`heading-1`..`heading-6`, which documents may declare with `\style`;
undeclared roles use native defaults. Changing the style never changes level,
label, numbering or outline.

### D0 Explicit content ownership and one ordered page tree — implemented

Each fact has one owner: a `\paginate` owns its text and the pages that text needs, stories
own text set in frames, pages own physical geometry and order, frames own placed regions and
threads, styles own presentation, the ordered page tree owns paint order, and checked transactions own source changes.

- **Root.** The file root admits declarations, definitions, imports, setup, whitespace,
  comments and the preamble. Root prose, bare Content and content-producing invocations with
  no receiver are located diagnostics, decided from grammar and schemas, never by executing a
  callback. Unsupported files stay byte-exact, editable and saveable; nothing wraps or
  migrates them. The internal root syntax node remains.
- **No privileged story.** `main` is an ordinary identifier. There is no implicit story, page
  or paginate, no reading-order priority and no default page. Reading order is
  `\document(reading-order:...)`, otherwise declaration order.
- **Empty source** has no paginate, story, page or frame, and Open never changes it. Output needing
  pages refuses with an explicit no-pages outcome instead of fabricating a blank page.
- **Paginate.** An authored `\paginate` whose text is empty derives one initial page: a uniform
  rule of the construct, independent of name, New, focus or caret. A story alone places nothing.
- **Anonymous Content** stays where a construct receives it: headings, lists, inline scopes,
  arguments, captions, furniture, declared values, generated Content.
- **Page tree.** Paint order and containment have one source representation: the ordered body
  of `\page(...){...}`. Objects (`\frame`, `\image`, the drawn shapes) and
  `\group{...}`, which has no id, nest there; earlier siblings paint first and a group paints its
  descendants contiguously. The former `page:` and `z:` object fields are removed with
  diagnostics; there is no identifier tie-breaking. A group has no style, flow, reading-order or
  namespace meaning. A neutral group is the identity; [composition
  properties](AUTHORING.md#visual-composition) are explicit, and children use their parent's
  coordinates.
- **Derived pages** (LANGUAGE_12 §4): a paginate's text fills the page minus its margins, its
  `decorations:` artworks paint first on every page, and nothing is placed on a generated page:
  a `\page` written alone in the text is a page of its own, after the page its position falls
  on, with the paginate's paper and decorations unless it gives its own. A paginate's body is
  its text: positioned and per-occurrence text areas are gone, and a design that varies by page
  is a separate paginate or designed pages.
- **Authoring state.** Hide, isolate and selection locks are workspace state keyed to stable
  identity: no source, export, capacity or authority effect.

### D0a One composable graphics model — core implemented

Supersedes the organization-only group of D0, which was a first milestone. Decided here, specified
in [AUTHORING](AUTHORING.md#visual-composition):

- **One node, one fixed order.** Transform, clip, mask and opacity are properties of `\group`, not a
  family of nesting commands. Each group has one processing order, so no spelling depends on which
  command was written first, and nesting two groups gives any other order. Plain nesting never
  selects an operation: a rectangle child never becomes a clip.
- **Explicit inputs.** A mask's input is a named `\artwork`, painted nowhere by itself; a boolean's
  operands are the body of `\union`, `\intersect` or `\subtract`; a clip is `bounds`, a geometry
  call or a declared outline's name. None of them can be mistaken for normally painted children.
- **Neutral stays neutral.** Children use their parent's coordinates, so a group with no property is
  the identity and emits no paint record. Every bundled document with no effect composes to the same
  PDF bytes as before the model existed, which is the regression floor.
- **Crop is placement plus its group's clip.** The independently resolved pixel `crop:` is gone. An
  image's file has a natural size, its pixels at their stored resolution; `x, y` and at most one of
  `width` or `height` place the whole image. Its group's box, `fit:` and `content-align:` are the
  continuing rule that fits it, and the group's `clip: bounds` decides visibility, so the common
  cover crop is one group around one image.
- **Rotation is not rational.** Each group's matrix materializes once to Q31.32 from a fixed integer
  series, so hosts agree bit for bit. Lengths stay exact until then.
- **Booleans are integer arrangements.** Flatten to a 1/65536in grid, split at crossings, classify
  every piece by ray-cast winding, stitch the boundary. Exact on every host, and failure is a
  located limit, never a wrong shape. Operands stay authored; **Convert to path** is the only way
  to edit a result directly.
- **Output participation is a layer's** (LANGUAGE_12 §12). `\document(non-printing: [...])` names
  layers that lay out but are not painted, tagged or referred to in output; the editor shows them.
  A page holding only non-printing content is still a page. A story's frames are all printing or all
  not: a story read partly in output is pending.
- **No per-page override of a decoration** (LANGUAGE_12 §7). A page varies reused artwork by a
  different decorations list, a field such as `\page-number`, or an artwork input.

### D5 One owner of continuing text: `\paginate` replaces `\template` and `continue` — implemented

Pages own physical geometry and order, frames own regions and threads, and one `\paginate`
owns its text and the pages that text needs. "Template" now only means a starter file copied
at New; it has no runtime construct.

```litryn
\paginate(article, size: a4, margin: (top: 20mm), columns: 1){Article text ...}
```

- A `\paginate` sits at its declaration position in page order and derives as many pages
  as its text needs. Its subject is its id, required for now, and names both it and its text;
  its body is the text. Each frame has one text owner: a paginate's text fills only its own
  pages, and a story set in frames never continues onto generated pages (LANGUAGE_12 §4).
  Derived pages are `@id/N`.
- `\story(continue:...)`, `\document(continue:...)`, `\document(page:...)` and
  `\template` are removed with located diagnostics; nothing is migrated.
- Defaults: `\paginate(s){...}` alone is complete, 6in by 9in with 0.75in margins, defined
  by the language. A story with no frame is reported `unplaced` (blocking preflight/export)
  and stays valid authored content.
- Different texts never compete for a destination.
- What every page of a paginate repeats is its `decorations:`; repeating geometry between
  paginates is a shared artwork. A separate design or sequence abstraction is not planned: it
  would be a second owner of what `\paginate` owns.

### D5a Scope: `\format` is inline, `\block` is a paragraph scope — implemented

`\format(...)` only ever contributes text properties inside a paragraph. A paragraph
scope is the separate reserved block command `\block(name, composition: (...))`.
`paragraph:` and `composition:` options on `\format` are refused with a diagnostic
naming `\block`. Adding or removing an empty record therefore never changes structure.

### D6 References and fields — implemented

Stages: (1) construct semantic content; (2) resolve labels, logical order and
semantic counters; (3) compose; (4) resolve page-dependent fields. The semantic index
is built with the source-derived publishing graph, never reads layout and is rebuilt
in time proportional to block count. `\ref` to an id resolves in stage 2. Labels are Symbols
unique within the document (one namespace across headings, figures). A duplicate or
missing label is a located semantic issue: the output shows a visible `[missing:
label]` generated marker so editing stays usable, and preflight/CLI block on it.
`\page-number`, `\page-count` and running heads (`\ref` with a heading kind) are the native
stage-4 fields. Repeated text is composed after the text owners and cannot change their
pagination. Page references (`\ref(id, show: page)`), `\page-number` and `\page-count` may also
stand in a text owner's own text: the publication composes until each reads its page, at most four
times (LANGUAGE "Page references"); running heads there remain unsupported (F6).
Numbering is the counter options of LANGUAGE_12 §8 ([LANGUAGE](LANGUAGE.md#numbering-logical-order-and-the-outline)): headings unnumbered by default, dotted per-level counters over logical order.
Logical order is page order, with the stories `\document(reading-order: [a, b])` lists moved
to the front; a story placed nowhere is not read ([AUTHORING](AUTHORING.md#the-root)).

### D7 Extensions — implemented

Calls remain isolated: immutable output from declared inputs, fixed declarations and explicit
context; no shared mutable VM state. A `\command` signature is the one signature, read as data,
so Open and completion inspect it without running Lua; after explicit trust its body runs with
its inputs as locals. Inputs are defaults, type names or choices; see
[COMMANDS](COMMANDS.md#declarations).

### D8 Compatibility — implemented

Four separate identities: source language (authored contract version), layout
semantics/defaults (layout profile), pinned resources/providers, and exact build
identity for proof reproduction. Source acceptance needs only the first; exact proof
reproduction needs all four. Unsupported source receives diagnostics; nothing is
migrated on Open. The language window and layout profile live in
`protocol/editor_app.json`; project `profile.json` (version 2) stores `language`, `layout`,
`resources` and `build`, and `litryn compile --json` reports `identities`. An unsupported
language refuses with exact source access. A layout, resource or build difference is stated
as a warning on Open and by compile; compile refuses it only with `--require-exact-proof`,
given `--expect-layout`, `--expect-resources` and `--expect-build`. The source has no version
spelling of its own, so `--expect-language` and the project profile state it.

The release (LANGUAGE_12 §7, P10) is a fifth, chosen rather than compared: a tool setting naming
the bundled data that decides pages besides the source. `cli/compatibility.c` lists the releases
a build carries (one, `2026.1`): the default family's four faces and the maths face by digest,
and the compiled-in hyphenation, shaping, line-breaking and Unicode data by pinned version.
`litryn compile --release NAME` refuses a release the build does not carry (exit 2) and a given
default-family or maths file whose bytes are not the release's (exit 5); unchosen, the build's
newest composes and any files given are used as they are. `--json` reports it as
`identities.release` with `chosen`.

### D9 One publisher: `litryn compile` — implemented

`litryn compile INPUT -o OUTPUT [options]` is the single standalone command, in C with no browser, session, journal or
writer lease. It calls one library entry point shared with the session's composition.
Explicit configuration that is invalid refuses; source settings win over profile defaults, and the effective profile
is reported. Exit codes separate language/type, geometry, dependency, work-limit,
blocking (overset, unplaced, semantic), no pages and operational failure.

### D10 Project-local libraries — implemented

`\use(house, file: "styles/house.litryn", sha256: "...")`, direct-root, with `sha256`
optional. A library is an ordinary source file admitting only `\style`, `\let`,
`\command`, one `\lua` of helpers and `\font`. Its names are reached only as `house.body`,
`\house.note{...}`, `house.gap`. Depth one; no count or size ceiling (D11).

- **No `as:`.** The subject is already the local name; a second spelling would add nothing.
- **No unqualified access.** Collisions reduce to a repeated qualifier or path, diagnosed.
- **Live, not copied.** Writable sources are not pinned in source: a pin there would make every
  library edit an edit of every dependent. `sha256:` opts into immutability; a portable project
  pins all library bytes by digest under the path the source names.
- **One file, one identity, and no fabricated owner.** `source_entry` stays 0 everywhere because
  authored results stay per file. A graph holds library declarations handle-free: typed style
  values reach typography as native candidates, as Lua-generated styles already do, and a
  merged declaration's origin is the `\use`. Composition records are read from the owner's own
  source and their handles stop there, with suppliers unreported. Planners refuse library styles.
- **A call loads one setup.** The alternative, loading every library chunk in one VM with
  prefixed registration, shares globals across libraries and charges every call for all setups.
  A fresh VM per call with only the owner's setup keeps D7's isolation. Preparation is lazy.
- **Deliberately absent:** network packages, arbitrary filesystem `require`, macro frameworks,
  registered-to-registered dispatch across files (F14). Library edits have their own scope, not
  the document's journal: the source journal's invariant is about one Source's bytes, and a
  library is a different Source.

### D11 Size: no artificial ceiling — accepted 3 November, being implemented

Litryn handles very large documents. A fixed ceiling on document size, pages, stories, frames,
source bytes, output bytes or memory never refuses a legitimate document; the only memory limit is
the platform's own, met by a clean refusal when an allocation really fails, with failed builds
unobservable as before. Budgets stay, measured and reported, as indicators of inefficiency to
fix, never as refusals. Limits that protect correctness stay: representation widths (where one
blocks a large document the representation widens) and bounds that stop malformed or hostile input
from looping or allocating without end, scaled to the input rather than fixed. Every fixed-size
table indexed by a document count becomes storage sized to the document. Memory efficiency remains
a goal of its own: the best footprint, not a number under a line. STATUS records the audit of every
limit on the editor path and what remains.

Bounds that stay, so this is not reopened: nesting depth; one query's visits and candidates;
the format bounds of an untrusted image (a deflate stream makes at most 1032 bytes of each, a
PNG's rows are as many and as long as its header says), though not its pixels, sides or decode
memory, which the maintainer ruled on 30 November have no fixed ceiling (STATUS, Images); the bounds on one evaluated call (instructions, VM memory, payloads),
which belong to evaluation trust; fixed-width record fields (a diagnostic, a language tag); and
the four-byte frame length of the private wire; and the 4 GiB a 32-bit WebAssembly memory can
address, a platform width rather than a target.

## Coverage checklist

| Workstream | State | Evidence |
| --- | --- | --- |
| 1 Baseline and decisions | implemented | this file, [INVENTORY](INVENTORY.md) with `tools/check_docs.py` |
| 2 Native vocabulary: heading | implemented | LANGUAGE#native-headings; `native_headings`, `heading_styles`, `editor_headings.mjs`, `examples/headings.litryn` |
| 2 Native vocabulary: verb, verbatim | implemented | LANGUAGE#literal-text; `literal_commands`, `editor_code_source.mjs`, `examples/literal-text.litryn`, EDITOR_QUICKSTART#code-and-literal-text |
| 2 Native vocabulary: link, list, item | implemented | LANGUAGE#lists, LANGUAGE#links-and-references; `test_semantic_vocabulary.c`, `editor_vocabulary_source.mjs`, `examples/technical-article.litryn` |
| 2 Native vocabulary: figure, caption | implemented | LANGUAGE#figures; `placement_acceptance`, operation 72, `examples/composition.litryn` |
| 3 Comments | implemented | GRAMMAR, LEXER, WHITESPACE; `document_comments`, `lexical_forms`, `comment_prefix_edits`, `comment_prefix_hazard` |
| 3 Literal text | implemented (groups) | GRAMMAR#literal-groups, LANGUAGE#literal-text; `literal_groups`, `literal_group_edits`, `literal_group_updates`, `literal_body_edits` |
| 4 Flow ownership | implemented | D5; `tests/editor_flow_host.mjs`, `language_admission`, `flow_edits` |
| 4b Composable graphics model | implemented | D0a; AUTHORING#visual-composition, `examples/composition.litryn`, `tests/test_path_geometry.c`, `tests/test_composition.c`, `tests/editor_composition_browser.mjs` |
| 4a Explicit content ownership and page tree | implemented | D0; AUTHORING#the-root, AUTHORING#the-page-tree, `tests/test_page_tree.c`, `tests/editor_layers_browser.mjs`, `tests/explicit_ownership.mjs`, `tests/editor_story_typing_browser.mjs`, INVENTORY#removed |
| 5 Semantic identity and order | implemented | D4, D6; `outline_and_rename`, operation 70, Outline panel, `tests/editor_outline_browser.mjs`, `examples/technical-article.litryn` |
| 6 References and fields | implemented, running heads and `\page-count` in repeated text and page references (`\ref(id, show: page)`), `\page-number` and `\page-count` in any text included; running heads in body text deferred (F6); contents page numbers settle | D6; `generated_outline`, Rename id (operation 71), inspector go-to, `running_heads_follow_edits`, Decorations → Insert running head (operation 90) |
| 7 Content anchoring | implemented for figures, tables and sized groups, with text wrap (F9); the rest is language-12 work in STATUS | AUTHORING#figures-and-placed-images, LANGUAGE#anchored-objects, LANGUAGE#text-wrap; `placement_acceptance`, operation 72, `examples/anchored-objects.litryn`, `examples/text-wrap.litryn` |
| 8 Schemas and manifests | implemented; richer shapes deferred (F11) | COMMANDS#declarative-manifest; `command_manifest`, `declared_commands`, `schema_constraints`, worker operation 60, `editor_source_completion`, `examples/declared-commands.litryn` |
| 9 Project-local libraries | implemented | D10; LANGUAGE#project-local-libraries; `library`, `library_commands`, `library_hosts`, `editor_library_host`, `tests/editor_library_browser.mjs`, `examples/house-style`. Tabbed library editing in one session is not built: Dependencies edits bytes in its own scope |
| 10 Value admission matrix, exact decimal | implemented | VALUE_MATRIX (generated, `value_matrix`), `doc.decimal` (LUA_RUNTIME, `quantity_errors`, `authored_quantity_peers`), `examples/exact-decimals.litryn` |
| 11 Capacity and responsiveness | capacity witnesses pass; caret and preview targets unmet, a named blocker | [STATUS](STATUS.md#responsiveness), [measurement](EDITOR_PERFORMANCE.md#same-session-measurement-1-november); F15 |
| 12 Starter files and source authoring assistance | implemented | AUTHORING#source-authoring-assistance, INVENTORY#gui-controls; `examples/starters/`, `examples/fixed-capacity.litryn`, `editor_frame_fit`, `publication_session`, `tests/publishing_batch.mjs`, `tests/editor_starters_browser.mjs` |
| 12 Explanations and compatibility | implemented | D8; EDITOR_TYPOGRAPHY#layout-explanations, `layout_explanations`, `style_states`, operation 73, `compile_refusals`, `editor_project` |
| 13 One publisher | implemented | D9; `cli/publication_compile`, EDITOR_QUICKSTART#standalone-compile, `compile_refusals`, `composition_hosts` |
| 16 Cleanup and cutover | implemented for source, docs and CLI help; open items in [INVENTORY](INVENTORY.md#open-simplification-candidates) | `tools/check_docs.py` |

## Language 12 deferrals

These constructs of [LANGUAGE_12](LANGUAGE_12.md) are deferred by the maintainer, so the
language-12 assignment completes without them (LANGUAGE_12_TASK §4). Every other construct the
[capability matrix](LANGUAGE_12_CAPABILITIES.md) lists is current work, its pending parts in
[STATUS](STATUS.md).

| Construct | Item | Today |
| --- | --- | --- |
| Running heads in body text (`\ref(\heading(…), show: title)` in a text owner's own text) | F6 | Refused, located; in repeated text they work ([LANGUAGE](LANGUAGE.md#links-and-references)) |
| Per-entry `entry-style` for `\contents` | F6 | Absent; a `for: \contents` style's stops set the entries ([LANGUAGE](LANGUAGE.md#numbering-logical-order-and-the-outline)) |
| Citations, bibliography, index and glossary | F7 | The names `cite`, `bibliography`, `index` and `glossary` are reserved only ([COMMANDS](COMMANDS.md)) |
| Conformance claims for tagged output | F8 | The tagged profile exists; no standard is claimed |
| Richer command signatures: input bounds, documentation strings, record inputs, repeated Content inputs | F11 | No spelling; LANGUAGE_12's own input types (`list` among them) are current work |
| Ratio, Relative or em in geometry | F12 | Refused ([VALUE_MATRIX](VALUE_MATRIX.md)) |
| `mask-mode: luminance`; capturing an adjusted photo in the editor | F16 | Unknown field; `adjust:` is removed |
| PSD and AI placement (later) | F19 | Refused at the image, naming the formats admitted |
| The AMS symbols, amssymb (on hold) | F20 | Refused at the maths, located |

## Open decisions

None is open. The maintainer ruled on 29 November 2026 (revised the same day) on every question
this section listed and on the ones below; STATUS and each owning contract record the ruling.
Three of them change example PDFs (`hyphenate`, the footnote rule, the page defaults); they land
together in one dedicated rebaseline commit in group G5 or G6, and nothing in group G1 changes them.

**Decided as LANGUAGE_12 says.** Until the slice named lands, the owning contract describes the
engine as it is.

- **`direction: ltr | rtl` is authored** (LANGUAGE_12 §6, "Paragraph"). This supersedes the
  recorded decision that direction comes from the text and has no authored setting
  ([EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#writing-direction)). Pending, in group G5 (audit
  Q16).
- **`hyphenate` defaults on** (LANGUAGE_12 §6, "Hyphenation"), where a hyphenation pattern exists
  for the text's language; where none does the text is not hyphenated, and a warning says so
  (built in G1e for `litryn compile`, unlocated: the composition counts the runs; the editor's and
  a located warning are pending in G5). The default is pending, in the rebaseline commit.
- **Footnotes draw the default separator rule** LANGUAGE_12 §8 gives the footnote area (a short,
  thin rule above it), where today none is drawn without a stroke
  ([LANGUAGE](LANGUAGE.md#notes)). Pending, in the rebaseline commit.
- **The design's page defaults are adopted**: A4 paper and a 4mm gutter, where today a page is 6in
  by 9in unless written ([AUTHORING](AUTHORING.md#paginate-and-page-order)). Pending, in the
  rebaseline commit.
- **Unequal-measure stories with no wrap are admitted.** W1b's paragraph windows open in a story of
  unequal measures with no wrap too, so a narrower middle frame composes (3 pages, 8 paragraphs,
  refused today); each paragraph crossing a measure change is searched twice, and the frozen
  witnesses' edge numbers are updated (about 3,173 to 4,750 for `publishing-stories.litryn` and
  5,880 to 10,120 for `long-unequal`) with no quota increase. Pending, scheduled last in group G5
  or G6, after the inline-object search capacity fix.
- **`wrap: outline` on an image follows its alpha** (LANGUAGE_12 §12, "Wrap"): the outer span of
  each row's pixels with alpha above zero, traced once when the host decodes the file and kept
  with it in the bank; layout reads that outline, never pixels ([LANGUAGE](LANGUAGE.md#text-wrap)).
  A PDF's or SVG's drawing has no outline yet (3158).
- **Long comments.** LANGUAGE_12 §2 ("Comments, as in Lua") gives line comments only: in code `--`
  starts a comment that ends with its line, and in text a line beginning `-- ` is one. There is no
  `--[[ … ]]` long comment: in code `--[[` opens a line comment, and in text a line beginning
  `--[[` is prose. Built (group G1, slice G1c-2).
- **A binary `+` or `-` needs spaces around it** (LANGUAGE_12 §2, "Values"; §12, "Values"):
  `1+2`, `a +2` and `5mm-2mm` are errors where written; a leading `-` or `+` is a sign. Group G1
  (slice G1c).

**Accepted deviations.** Each differs from the frozen design and stays as built:

- `\blankline` stays, the one spelling of an authored empty paragraph (LANGUAGE_12 §11 removes it;
  [WHITESPACE](WHITESPACE.md)).
- `objective` and `scoring` stay, engine settings LANGUAGE_12 does not name
  ([EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#which-choices-stay); LANGUAGE_12_TASK amendment 12).

**Pending as one final slice**, after the open branches merge: the engine's internal words
*graphic* (a drawn shape: the SDK's `graphic-edit`, wire operations `graphic_edit`,
`graphic_paint` and `graphic_line`, the graphic records, SVG `data-graphic`, the inspector's
`graphic-*` controls) and *instance* (one placed use of an artwork:
`LITRYN_PUBLISHING_NODE_INSTANCE`, the instance records and layer kind), about a thousand
identifiers, are renamed to current vocabulary. Neither is a source spelling.

## Deferred designs

Each item is designed so far as stated and extends the canonical page, paginate, story and frame
model; each needs its own editor access, example and walkthrough when built. F4, F5 and F9 are
built in part by LANGUAGE_12's slices and say what; nothing of them is deferred, and their pending
parts are current work in STATUS. F15 is in progress. Every other item is deferred: absent from
the language, with no dormant syntax or option. Dependency order of the deferred items, earliest
first; an item may start only after those it names.

| Order | Item | Depends on |
| ---: | --- | --- |
| 1 | F11 Richer schemas | A named consumer |
| 2 | F10 Extension utilities, data-driven publishing, caching | Measured need, F11 |
| 3 | F26 Document inputs and batch rendering | F10, F11 |
| 4 | F8 Tagged output conformance | D4, D6 |
| 5 | F7 Citations and bibliography | D6, D10 |
| 6 | F6 Layout-dependent fields | Page references (built, C6b) |
| 7 | F12 Contextual geometry and explicit constants | A named consumer |
| 8 | F14 Network packages and registered dispatch | D10, F11 |
| 9 | F25 Automation scripts with granted permissions | F10, F11 |
| 10 | F27 A stable rendering SDK | The editor protocol settled (language 12 accepted) |
| 11 | F13 Continuous page and frame assistance, helper cleanup | Fit and Extend history rules |

F16 to F23 follow, each with its own dependencies; F24 comes after all of them. F11 and F10 lead because document code needs them first and F25 builds on them. Numbers F1 and F2 (lists, block objects) are
implemented. F3, a design and sequence split, was decided against: see D5.

- **F4 Richer intrinsic pagination: built, nothing deferred.** LANGUAGE_12 builds it from
  existing owners: pages written in a paginate's text, placed after the generated page they fall
  on (B3e-4, B3f-1); front matter as a second `\paginate`; `numbering:` and `start:` on paginates
  and pages with PDF page labels (C2a); binding and sides, with side margins, side decorations and
  `area:` boxes by side (B3f-5, G3b); `break-before: left | right` with the blank page it may
  insert, which is never source (G3b); and `first:` decorations for openers and every page a page
  break opens (B3a, G3b) ([AUTHORING](AUTHORING.md#paginate-and-page-order)). Occurrence
  overrides are gone: LANGUAGE_12 has no override syntax (artwork inputs, decoration lists and
  detaching a copy replace them).
- **F5 Tables and notes: built, nothing deferred.** Tables (T1 to T6: rows breaking between
  columns, frames and pages with repeated header and footer rows, row and column spans, spanning
  tables, fills and edges, tags, turned cells) and notes (N1, N2: footnotes at their column's foot,
  carried on when they do not fit; endnotes collected at `\endnotes`) are built
  ([LANGUAGE](LANGUAGE.md#tables), [LANGUAGE](LANGUAGE.md#notes)). Their pending parts are
  language-12 work in STATUS (row C, T6; the notes' `reset-at`, raised marks, endnotes from another
  text and structures inside a note).
- **F6 Additional layout-dependent fields and page references.** Repeated text (decorations and
  artwork uses) already reads `\page-number`, `\page-count` and running heads after layout,
  since nothing in it can move the body text. The bounded
  stabilization below exists for `\ref(id, show: page)` (`litryn_publication_compile`, the first
  pass at a fixed assumption, `page_references_settle`) and for `\page-number` and `\page-count`
  in body text and for contents page numbers. *Deferred by the maintainer:* running heads in body
  text, and per-entry `entry-style` for `\contents`. *Decision:* resolved by bounded
  stabilization after composition, with deterministic comparison and a visible nonconvergence
  outcome. Callbacks never query final layout (a design study may later weigh document-order
  state and limited introspection for commands, as Typst has, against editing and incremental
  reuse). Width changes that alter pagination count as one
  iteration against a fixed bound. *Initial use:* a running head in a chapter's opening
  paragraph, and a contents list styling its level-1 entries apart. *Owner:* semantic index and
  publication route (`src/semantic_index.c`, `cli/publication_compile.c`). *Acceptance:*
  convergence in the bound on the report; a document built to oscillate reports nonconvergence
  and blocks output rather than guessing; output is independent of edit history; sizing and
  final passes agree.
- **F7 Citations and bibliography.** *Decision:* citation keys use the D6 semantic identity and
  reference infrastructure, resolved pre-layout, with bibliography data as a declared resource with
  a digest. No network lookup, and no Lua callback owns the sort. *Initial use:* numbered references
  in an article, from a declared data file. *Owner:* semantic index and libraries
  (`src/semantic_index.c`, `src/library.c`). *Acceptance:* an unknown key shows `[missing: key]` and
  blocks output; a changed data file refuses at its pin; Rename updates citations atomically;
  generated entries are read-only.
- **F8 Tagged output conformance.** The [text layer, links and tagged profile](LIVE_PUBLISHING.md#tagged-pdf-profile)
  exist. *Decision:* output conformance is its own acceptance work, and no standard is claimed until
  it is done. *Owner:* proof serialization (`src/text_svg.c`, `cli/native_scene.c`). *Acceptance:* a
  named conformance validator passes for a named standard; `\contents` entries link to their
  headings; a document title reaches the PDF; glyph geometry is byte-unchanged.
- **F9 Constrained floats and text wrapping: built in part, nothing deferred.** Anchored objects
  (A1 to A4: `above`, in the line, at the top or bottom of the column, margin notes, spans) and text
  wrap (W1 to W3: drawn shapes, images, groups and artwork uses wrapping by box or outline, on one
  side or both, with footnotes and objects at a column's top or bottom beside a wrap in W5, gate pending)
  are built ([LANGUAGE](LANGUAGE.md#anchored-objects), [LANGUAGE](LANGUAGE.md#text-wrap)). Their
  pending parts are language-12 work in STATUS (rows Anchored objects and Text wrap): a wrap on an
  object written in text and a frame's own wrap, lists, drop caps, first lines, balance, tables,
  lanes, spans and the grid beside a wrap, and the anchors still refused where written.
- **F10 Extension utilities, data-driven publishing and caching.** *Decision:* add around measured
  needs, keeping typed values, isolation, bounds and real dependencies. Each utility is a small
  native helper with a typed schema and each cache is keyed on exact inputs. No shared VM state.
  *Initial use:* a price list generated from a declared CSV resource;
  read-only data files of the project (JSON, CSV, XML, text), each a declared dependency pinned
  by digest, are what commands read. *Owner:* Lua admission and
  document evaluation (`src/luajit.c`, `src/document_evaluate.c`). *Acceptance:* data is a declared
  dependency with a digest; generated text stays literal; a cache-off run is byte-equal; a named
  measurement justifies each cache.
- **F11 Richer signatures.** *Decision:* record inputs, repeated Content inputs, Content
  defaults, input bounds and documentation strings, and broader inline and block contracts land
  only with a named consumer, as data in `\command`. LANGUAGE_12's own input types (`angle`,
  `color`, `paint`, `geometry`, `list`) are current work (STATUS row B1), not this item. *Initial use:* a note command with a repeated Content input. *Owner:* command
  schemas ([COMMANDS](COMMANDS.md)). *Acceptance:* completion and non-executing inspection see the
  shape; binding refuses before the callback, naming the field; omitted Content stays unevaluated.
- **F12 Broader contextual geometry and explicit constants.** *Decision:* define a basis and reject
  cycles before admitting Ratio, Relative or em in geometry; a Symbol never becomes an implicit
  lookup. Named constants are explicit declarations. *Initial use:* a frame width of `50%` of its
  page, and one named column width shared across frames. *Owner:* quantity resolution
  ([QUANTITIES](QUANTITIES.md), [VALUE_MATRIX](VALUE_MATRIX.md)). *Acceptance:* matrix rows prove
  basis and refusal per property; a cycle is a located diagnostic; layout rounding stays
  deterministic; Fit and planners write exact values or refuse.
- **F13 Continuous page and frame assistance, and helper cleanup.** *Decision:* Fit and Extend stay
  explicit until their checked actions and history rules are settled; automatic invocation, if
  added, is a separately documented workspace preference that writes the same plans. Cleanup removes
  only objects provably written by a helper and still unedited, and otherwise refuses. Rendering,
  Open, export, recovery, Undo and Redo never invoke it. *Initial use:* keep a finite article's frame
  fitted while typing. *Owner:* source planners and session (`cli/frame_fit.c`,
  `cli/editor_session.c`). *Acceptance:* every write has one Undo step and exact unrelated bytes;
  standalone output is identical with the preference on or off; stale measurement refuses.
- **F14 Network packages and registered-to-registered dispatch**, after D10. *Decision:* a package is
  a library with a pinned identity fetched outside composition; configure, Open and compile never
  touch a network. Dispatch between registered commands stays within a declared library and each
  VM stays per call. *Initial use:* one house-style package shared across repositories, and a library
  command calling its own helper command. *Owner:* project host and Lua admission
  (`apps/editor/host/project.mjs`, `src/library.c`, `src/luajit.c`). *Acceptance:* offline compile
  from the digest-pinned closure; a changed digest refuses; dispatch is bounded and reports its own
  provenance.
- **F15 Proportionate publication (in progress; maintainer priority; not deferred).** Landed:
  page-relative paint, packet v13 page segments, exact native retention of page paint and packet
  bytes with unit digests and reference transport, snapshot 4 position-relative units, unit-wise
  reader decoding and last-count sizing, each with an off switch and a cold equality oracle
  ([measurements](EDITOR_PERFORMANCE.md#proportionate-publication-slices)). *Next, by remaining cost:*
  share sizing's layout with production when last counts are rejected, keeping refusals identical;
  a proof earlier than capture so unchanged pages skip reflow output and capture;
  placement-changing edits, which still repaint and reparse every page; lazy installation of
  non-visible pages, only with a separately designed authority rule. *Owner:* publication route
  and reader (`cli/publication_compile.c`, `cli/native_publication.c`, `cli/native_snapshot.js`).
  *Acceptance:* the visual-first targets in
  [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#visual-first-endpoint-definitions) on the frozen
  fixtures, with cold equality kept.

### F16 Further compositing

**Depends on:** D0a. **Owner:** `src/text_svg.c`, `cli/native_scene.c`, `src/publishing.c`.
**Initial use case:** a photograph masked by its own luminance. (`blend:` on a group is built:
STATUS "Effects (group 7)", E1.) **Design:** `mask-mode: luminance` beside `mask:`, with luminance defined over sRGB-encoded values, matching what
PDF `/S /Luminosity` and SVG default mask behaviour do. Photo adjustments are not language
(LANGUAGE_12 §11): the editor captures an adjusted photo as a new image, which is pending.
**Refusal until then:** those names are unknown fields. No effect is silently approximated or omitted at export; a
filter with no exact PDF form needs a stated rasterization profile first. **Acceptance:** PDF and
SVG render the same exact formula against an independent pixel oracle, and neutral documents keep
their bytes.

### F17 Stroked shapes

**Depends on:** D0a. **Owner:** `src/text_svg.c`. **Initial use case:** an outlined boolean.
**Design:** stroke needs its own join and cap decisions and an offset path. **Acceptance:** an exact
oracle against the stroked outline in PDF and SVG.

### F18 Editor workspace: snapping, a starting view, hosted startup

**Depends on:** nothing in the language. **Owner:** `apps/editor`, the hosting build. Ideas from an
early editor-shell prototype (November 2026, not carried forward as code: it predates the current
editor and protocol). **Snapping:** dragging or resizing an object or frame snaps, exactly, to the
page edges, margins, column edges and gutters and to other objects' edges and centres, with a
visible guide and a toggle; the snapped position is written as the same exact source lengths a
typed value gives, never a rounded screen coordinate. **Starting view:** the editor opens on a view
that lists recent documents and the example gallery, and returns to it from any document, instead of
opening straight into a document with the gallery in a dialog. **Hosted startup:** the static
browser editor ships compressed, immutable, content-addressed assets with long cache lifetimes and
reuses embedded fonts, so a returning visitor loads only what changed. **Acceptance:** snapping by
a browser journey that drags to each target and reads the written source; the starting view by the
quickstart's first step; startup by measured transfer sizes and times on the deployed site.

### F19 Further placed formats: PSD and AI (later)

**Depends on:** P1 to P3's image model. **Owner:** image acquisition and paint
([LIVE_PUBLISHING](LIVE_PUBLISHING.md), "Immutable image paint"). **Design so far** (STATUS, Placement): PSD and AI are proprietary, and an AI file saved PDF-compatible is
placed as a PDF under its `.pdf` name. **Refusal until then:** each is the image path problem,
naming the formats admitted. TIFF is read (G10's I10, [LANGUAGE](LANGUAGE.md#image-files)), not
part of F19.

### F20 The AMS symbols in maths (amssymb, on hold)

**Depends on:** M2. **Owner:** `src/math_parse.c`, `src/math_layout.c`. The symbols and
commands of LaTeX's amssymb beyond M2's closed TeX subset ([LANGUAGE](LANGUAGE.md#maths)) are on
hold. **Refusal until then:** a name outside the subset is refused at the maths, located (problem
3150).

### F21 Export downsampling of oversized images

**Depends on:** the image admission work of STATUS Outstanding 10 (PDF image compression).
**Owner:** PDF export (`src/text_svg.c`, `cli/native_scene.c`) and the editor's export settings.
**Initial use case:** a 24-megapixel photo placed 5 cm wide is about 3,000 ppi in the PDF.
**Design:** an export option, off by default, that resamples only the images whose effective
resolution exceeds a threshold (for example above 450 ppi to 300 ppi), as other layout programs'
export settings do. Placement never changes: an image keeps its natural size or its written
size. The resampled samples are written to output only, never back to the project, and a JPEG
is re-encoded only when its own resolution exceeds the threshold. **Refusal until then:** no such
option exists; export writes every image at its own resolution. **Acceptance:** with the option
off, PDF bytes are unchanged; with it on, the resampler is deterministic on every host and checked
against an independent reference.

### F22 Print check: RGB images in a CMYK document

**Depends on:** the colour-profile pass-through of STATUS Outstanding 10. **Owner:** the
preflight warnings and the editor's image list (File → Dependencies). **Initial use case:** a
document that sets `\document(cmyk-profile:)` for print still holds RGB photos, which the print
shop then converts with its own settings. **Design:** a located warning per such image, naming
its colour space, as preflight in other layout programs reports it; nothing is converted.
**Until then:** no warning is given.

### F23 Reflowable HTML and EPUB 3 export

**Depends on:** language 12 complete (its figure semantics, tags and maths, which the tagged PDF
profile already reads). **Owner:** a new output writer beside PDF and SVG, read from the semantic
index that tagged PDF uses, and the editor's export dialog with `litryn compile --format`.
**Initial use case:** a web or e-book version of a book or report, readable on any screen and
accessible. **Design:** one source, no second layout model. Stories become HTML in reading order:
headings, paragraphs, lists, tables, figures with their alternative text, notes, links and
cross-references (as links), and maths as MathML. Named styles become CSS classes carrying their
font, size, leading, colour and spacing. CSS is an output only, never part of the language. The
reader's browser sets the lines, so Litryn's line breaking, hyphenation and protrusion do not
carry over: this is another rendering of the same text, never a substitute for page output.
Running heads and page numbers are dropped, and designed pages are left out or included as fixed
images. EPUB 3 packages the same HTML. Fixed-layout HTML (the pages as drawn) is not the goal.
Not a website builder: no navigation, scripts or interactive layouts. **Refusal until then:**
`--format` takes pdf, svg and facts only.

### F24 PDF/X-1a through an optional output module (after all other deferred designs)

**Depends on:** PDF/X-4 export (built: STATUS row PDF/X-4 export, LIVE_PUBLISHING "PDF/X-4").
**Owner:** an optional output module,
built and pinned like the PNG provider, used alike by the editor's export dialog and `litryn
compile`, never by core and never a GUI-only route. **Design:** PDF/X-1a forbids transparency and
any colour that is not CMYK or spot, so the module converts RGB to CMYK through the document's CMYK
profile with a pinned colour engine, and flattens transparency (blends, opacity, soft masks,
shadows and glows). PDF/X-4 keeps transparency live and lets the printer convert with its own
profile, which most printers accept and which usually prints better, so this waits for a job that
needs it. **Refusal until then:** no PDF/X-1a choice exists.

### F25 Automation scripts with granted permissions

**Depends on:** F10 and F11. **Owner:** the session's edit operations (`cli/editor_session.c`), the
project host and `litryn` (a run command). **Initial use case:** fetch prices from a service and
write them as a project data file that a catalogue's commands read; batch-place a folder of
images. **Design:** a second kind of Lua, separate from document code. An automation script runs
only when the user runs it (**Run script…** in the editor, or a `litryn` run command), never on
Open, layout, export, recovery, Undo or Redo. It changes the document only through the edit
operations the editor uses, so each run is one Undo step of ordinary source and project-file
changes, and the document afterwards compiles alike for anyone without the script. It has no
permission by default; the user grants reading or writing named folders and reaching named
network hosts, by flags in the CLI (`--allow-read`, `--allow-write`, `--allow-net`) and by a
permission dialog in the editor, remembered per project. Document code (`\command`, `\lua`) keeps
its isolation: no file, network or clock access, whatever a script was granted. **Until then:**
no automation script exists.

### F26 Document inputs and batch rendering

**Depends on:** F10 and F11. **Owner:** document declarations and evaluation, `litryn compile`,
the SDK and the editor. **Initial use case:** a certificate, a personalised letter or a catalogue
page set once in the editor and rendered for every row of a data file. **Design:** a document
declares typed inputs with defaults, in the inputs grammar `\artwork` and `\command` already use,
and reads them by name as values. A compile sets them (`litryn compile letter.litryn --input
name=Hansen`), the SDK passes them, and a batch run renders one output per row of a declared
data file (one template, N rows, N PDFs), as InDesign's Data Merge does. Inputs are values, never
markup or code; with none given, the defaults render, so the document opens and edits as any
other. The editor shows the inputs as fields and previews any row. **Refusal until then:** a
document has no inputs, and `litryn compile` renders one document as written.

### F27 A stable rendering SDK

**Depends on:** the editor protocol settled (language 12 accepted). **Owner:** `apps/publishing/`
([PUBLISHING_SDK](PUBLISHING_SDK.md)) and the release. **Initial use case:** a web service renders
invoices from Litryn templates on a server, and a web app embeds a Litryn preview. **Design:** the
experimental SDK becomes a versioned public package (native and WebAssembly) whose operations are
a contract: open a project, set inputs (F26), compose, export PDF or SVG, read problems. Its wire
stays private; a version changes only with a documented migration of the API, never of documents.
There is no second document model, composer or editing route: the package drives the same
native session the editor and `litryn compile` use. **Refusal until then:** the SDK stays
experimental, version 1, and its protocol is not a public contract.

## Out of scope

Unrestricted layout scripting, arbitrary generated-content inverse editing, a broad CSS-style
selector system, shared mutable VM semantics and implicit string-to-markup evaluation. If any is
reconsidered, it needs a separate design that preserves Litryn's stated ownership and composition
guarantees.
