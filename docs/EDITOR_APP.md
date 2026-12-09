# Litryn Editor

**New** copies a starter: by default one empty `\paginate` on its first page
([AUTHORING](AUTHORING.md#source-authoring-assistance)).
Every document is composed with its authored paragraph or line composer during
editing and proof output; there is one composition model and no layout-purpose
operation. Authored composition settings are source-owned.

The optional unified editor shares one native source and journal between source
and native-page editing.

## Ownership and commit boundary

One private editor coordinator owns one `litryn_live_session`, hence one Source.
Source edits, visual plans, formatting and history replay converge at its checked
byte-batch commit boundary. The coordinator prepares reversible history and the
next source projection before applying the batch. After commit, publishing those
prepared records cannot allocate or fail. Frontend/render failure is a separate
derived outcome and cannot undo commitment or history advancement.

The portable source projection and history helpers have caller allocators and no
font, evaluator, browser or filesystem dependency. A projection is a revision-bound
presentation of Source, not an independently editable document. History retains
owned forward/inverse edits, never Source owners, syntax handles or geometry.

Typography activation refuses while visual continuation or source/native preedit is
active, before pointer focus can cancel accepted queued text. After that input drains,
the settings command still passes the ordinary source barrier and revision check.
The same restriction applies to keyboard activation and presets. This adds no new
IME completion protocol and does not grant permission to run desktop IME tests.

Settings submissions capture their value before the source barrier. If that barrier
finds stale native settings, the form reports refusal without dispatching a command.
A later configuration query refreshes values but must not erase the action refusal;
the next submission of that form clears its previous result. Query completion is
not acknowledgement of a user intention.

The panel keeps native query/configuration status separate from preset/reset,
source-reveal and blocked panel-activation results. These panel actions share one
result: their next explicit attempt clears the old result; refusal replaces it,
and success leaves it clear. Routine queries, publication changes and panel
close/reopen preserve it for the same document. Document replacement clears it;
old-document or superseded-attempt completions cannot publish feedback. Query
recovery clears only query status, never an action refusal; clearing action feedback
cannot hide a configuration error. The alert is linked to panel controls and unchanged
messages are not rewritten during refresh. Per-form results retain their separate
submission-owned lifecycle above. No refused intention is replayed or queued.

## Source projection

Valid UTF-8 without NUL is admitted for interactive source editing. An initial BOM
is hidden from ordinary selection and retained. CRLF, CR and LF each display as LF;
UTF-16 positions map only at complete scalar and line-ending boundaries. Original
bytes outside edits remain exact. Newly inserted LF uses the document's immutable
first-original-line-ending policy (LF if absent). A legitimate U+FFFD is valid.
Invalid Open leaves the previous document untouched.

The first implementation rebuilds an indexed O(N) projection; source has no
fixed cap ([ROADMAP D11](ROADMAP.md#d11-size-no-artificial-ceiling--accepted-3-november-being-implemented)). Mapping queries binary-search boundary records; token/diagnostic
mapping must not rescan source per span. Staging may stream a prospective batch
into temporary bytes; it never creates another committed Source.

## Visual authority and reader

The application enables tagged DIRECT_STORY authority for supported Text, Paragraph
and blank owners in a declared story's own Content, and for an empty story's transient
caret line. FORWARD_INPUT identifies a real current unique supplied Content. Generic
invocation, generated, repeated, mixed and unsupported owners cannot acquire story
authority. Every target identifies a real
authority record; navigation groups are detached evidence only. Mutation
revalidates current source ownership and complete footprint in C.

Inspection packet v14 / ABI14 add explicit direct-story region admission while
retaining the page table and region/cell widths. They contain no source positions,
plans or authored handles. Older private readers refuse. Incompatible worker and reader assets refuse; the native worker wire is specified below.

The embedded HTML snapshot is version 2 for a selected story, with
Strong/Emphasis/Strike/Style contexts, and version 4 for a complete publication (version 3 is
its flat same-build control). Contexts are display-only inspection data, read without key
validation. A complete snapshot carries
publication metadata scoped by story; its read-only transcript adapter leaves
native packet/target identities untouched. The iframe rejects other versions before native
reader construction. Worker and app hashes bind the matching serializer and shell. The manifest also
declares `workerProtocol` equal to the app wire version; host startup refuses a
different declaration.

## Application protocol

[`protocol/editor_app.json`](../protocol/editor_app.json) owns operation IDs,
request/response word names, record sizes, limits and flags. `tools/editor_protocol.py --check` checks the small
committed C/Node constants; native builds remain offline and require no generator.
`apps/editor/host/protocol.mjs` decodes complete bodies independently of process I/O.
`apps/editor/src/protocol.ts` owns browser data types and authority-field validation;
`native_bridge.ts` contains the dynamic read-only Wasm/preview interface.
Independent literal-offset fixtures in `tests/editor_wire.mjs` complement the
native worker lifecycle/replay fixtures. Generated peers alone are not an oracle.
Operations 20–22 are not supported. Source commitment, derived status and
publication remain separate outcomes.

All requests have a closed operation name and a document/session capability.
Mutations additionally require writer lease, monotonically increasing sequence,
operation identity and expected source revision (decimal strings on JSON).
Payloads and all counts are capped before allocation. No operation accepts a
filesystem path, font URL, JavaScript or arbitrary native method name.

| Operation | Additional evidence | Result |
| --- | --- | --- |
| CREATE / OPEN | validated bounded bytes, explicit discard/trust decision | new document identity, source projection, empty history |
| SOURCE_SNAPSHOT / CURRENT_STATUS | current document | exact bytes/projection or source/render state; no evaluation |
| SOURCE_EDIT | projection identity, ordered UTF-16 changes | commit acknowledgement and history frontier |
| VISUAL_EDIT | current publication/resources/evaluation and opaque stops | planner result, commit, exact fresh relocation |
| SELECTION_COMMAND_STATE / SET_FORMAT | current source or native selection token | native capability/state or one formatting batch |
| COMPOSITION_STATE / SET_COMPOSITION | current source revision / ordered typed field and optional opaque visual bookmark | bounded native configuration and projected origins / one source-safe settings transaction |
| SET_LANGUAGE / COMPOSITION_PRESET | current revision, closed typed value/action, optional opaque bookmark | one preserved source/history transaction or refusal |
| UNDO / REDO / HISTORY_STATE | current history frontier | new revision or read-only availability |
| PREPARE_OR_RETRY | current revision and document evaluation consent | derived publication or located refusal |
| REVEAL_SOURCE / REVEAL_DOCUMENT | current exact mapping evidence | projected source range or exact native location/refusal |
| EXPORT_SNAPSHOT / MARK_SAVED_SNAPSHOT | current document / completed-write snapshot token | raw bytes/content identity / checkpoint |

The native app worker uses version 95 with a 64-byte request header (eight
big-endian u64 fields) and a 1,984-byte response header (248 big-endian u64 fields).
Composition field indices 0–18 follow `compositionFields` in
`protocol/editor_app.json` (the native schema order, checked at compile time); they
index the per-field origin, supplier-scope and mask words: origins of fields 0–15 at words 81–112
and of fields 16–18 at words 192–197, suppliers at words 223–241. Each range's `desired` is a field
of its own, between its min and max. Words 66–74 carry each justification
range's min, desired and max as absolute signed parts in two's complement: word spacing in whole
percents, glyph scaling in parts per million, letter spacing in hundredths of a percent; word 75
is reserved zero. Words 198–205, 209 and
242–246 are reserved zero. Word 208 (protocol 95) names why a visual edit was refused, only
on a refused command: 0 unnamed, 1 `cell-boundary` (a range, or Backspace at a cell's start or
Delete at its end, across a table cell's edge); the selection words 37–39 then hold the source
range between the two texts, which the editor selects in Source (host `editRefusal`). Request word 6 selects generated source formatting:
0 readable, 1 compact; word 7 is reserved zero. Compact is admitted only for
frame/page creation, graphic/image edits, style presets and paginate-field edits.
It changes only newly generated declarations and records; existing source spans retain their exact spelling. The choice
is part of the command's replay identity. Host JSON uses `sourceFormat: "readable"`
or `"compact"`, defaulting to readable. Host and SDK JSON
intentions name the field (for example `auto-hyphen-penalty`); numbers refuse.
Words 187–190 report each prepare's flow outcome (0 ready, 1 unplaceable: a line
fits no text area of a paginate's pages, 2 limit: more pages than a 32-bit page number counts, 3 search: sizing a story
exhausted the bounded paragraph search), the failing flow index (UINT64_MAX when
ready), the number of paginates sized and the number of unplaced source stories. A search outcome also carries the sizing search usage
and exhausted kind. A refused semantic evaluation reports status INVALID_ARGUMENT
(or LIMIT) with the document outcome. Operations 51/52 are not supported.
Operation 53 arranges page objects. Operation 54 is not supported.
Operation 55 (`flow_set`) changes one `\paginate` page-geometry field: 64-byte paginate ID, field index,
exact-inch numerator/denominator and a column count (1–16); one checked source edit
changes every occurrence. Field 8 is `column-balance`, its column word 1 on (writes
`column-balance:true`) or 0 off (removes the option). Fields 9 to 12 (protocol 116) are the
edges of its own `bleed:`, top, right, bottom, left, its column word zero: an entry in a record,
a new record of that edge, or a single length turned into the record of all four; an edge an
inside or outside entry decides refuses. Field 13 (protocol 129) is its `size:`, its column
word a named paper 1 to 8 (`a3`, `a4`, `a5`, `a6`, `b5`, `letter`, `legal`, `tabloid`) or 0,
which removes it; refused where the paginate writes `width:` or `height:`. Operation 50
(`frame_properties`) is a 64-byte
frame ID, its column count (1–16) and its `column-balance` (0 off, removing the option, or 1 on),
one checked source edit.
Operation 61 (`frame_fit`) is [Fit frame to text or Extend to fit](AUTHORING.md#source-authoring-assistance):
a 64-byte frame ID then a u64, 0 for Fit or 1 for Extend. It composes proposed source
in memory and commits one source edit, or refuses with no change. The `fit_result`
response word holds the outcome in its low byte (`litryn_frame_fit_outcome`), pages
added in the next byte and compositions run above that.
Each request/response body is preceded by a four-byte big-endian unsigned body
length. That transport prefix is excluded from the fixed header sizes and from
the length it encodes. Operations 1–14
retain their meanings. Operation 15 queries composition/default language without
layout or Lua. Operation 16 sets one admitted composition field (objective 0 with values 1/2,
alignment 1, hyphenation 2, word-spacing min/max 4/5, glyph-scaling min/max 7/8, letter-spacing
min/max 10/11, protrusion 12; the records 3, 6, 9 and 13 are not settable). A range part's value is
its absolute signed part in the units above, a two's complement word; its bounds are the source
schema's bounds. Its two-u64 payload optionally carries ten opaque visual
target words. Operation 17 sets language; operation 18 applies a closed preset or
removes composition. Their exact payloads and bounded reporting fields are specified
in [EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md#private-app-protocol).

Operation 19 prepares native body/snapshot/binary-packet sections with the same
revision and trust requirements as operation 6. See [PUBLICATION_UPDATES](PUBLICATION_UPDATES.md)
for exact lengths, aggregate admission and lifetime; it grants no new mutation.

After the fixed response header, payloads appear in this order: exact source
bytes (`source_length`), projected UTF-8 (`projection_length`), optional paint
bytes (`paint_length`: standalone HTML or native sections), diagnostic text
(`diagnostic_length`), syntax diagnostic records (`problem_count`, 24 bytes each,
every problem the session lists), language UTF-8 (`language_length`, at most 255 bytes), then line
diagnostic records (`line_count`, 88 bytes each, at most 16), then an optional native publishing graph (`publishing_length`), then selection UTF-8
(`clipboard_length`), then an optional exact file section
(`resource_length`: digest32 followed by the file's original bytes, operation 76 only).
`files_generation` changes whenever the session's project files change, by a supply, a
replacement or the image tool's acquisition. A final optional `facts_length` section carries canonical layout facts. Graph, clipboard, resources, facts and paint have no fixed allowance
([ROADMAP D11](ROADMAP.md#d11-size-no-artificial-ceiling--accepted-3-november-being-implemented)):
their sum is bounded only by the response frame's four-byte length, checked without wrapping. Zero lengths/counts
omit the corresponding payload. The schema owns limits; the encoder and decoder
require the complete body size to equal the fixed header plus these payload sizes.

Operation 44 (`layout_facts`) reads the exact adopted complete-publication scene.
Its payload is one publication u64, with zero Sequence/Count and current document
and revision. It requires explicit evaluation trust and refuses staged, stale,
selected-story publications. It never prepares/adopts or mutates history.
Success returns the requested publication identity and opaque `LTF1LE` bytes in
`facts_length`; no other operation may return those bytes. The native owner
validates every original source/story association before serialization; the wire
decoder checks the format tag and framing rather than interpreting layout records.
See [canonical layout facts](LIVE_PUBLISHING.md#canonical-layout-facts).

Operation 60 (`command_schema`) returns the document's
[declared commands](COMMANDS.md#declarations) as canonical JSON in
`schema_length`, for source completion and contextual controls. It has no payload,
zero Sequence/Count and the current revision. It reads each `\command` signature as data, so
it needs no trust and runs no Lua; a refused declaration is a `problem` inside the JSON
with status zero. No other operation returns those bytes.

Operation 70 (`outline`) returns the semantic index as JSON in the same field: logical-order
headings and figures with level, number, title, label, story, source and reveal ranges,
non-reading flag and a figure's authored options, and every `\ref`/`\link` with its target.
It has no payload, zero Sequence/Count and the current revision; it needs no trust, layout or
evaluation. Operation 73 (`explain`) returns [layout explanations](EDITOR_TYPOGRAPHY.md#layout-explanations)
for the current adopted publication: payload the publication and optionally a ten-word native
target for the supplier chain. Operation 71 (`label_rename`) carries the current and new label
as two 64-byte IDs; operation 72 (`figure_set`) carries a figure ordinal at this revision, a
field (0 width, 1 height, 2 alt, 3 label, 4 `anchor`, 5 `align` on the figure itself, protocol
81, and 6 `span`, protocol 83) and the value bytes; operation 82 (`document_identity`) carries a
field (0 title, 1 author, 2 description, 3 keywords as `a, b`, 4 `cmyk-profile` as a project path
ending in `.icc` or `.icm`, protocol 71; 5 `baseline-grid` and 6 `baseline-grid-start` as points to
six decimals, written `12.5pt`, protocol 80; 7 `paper` as a declared colour's name or a
built-in other than `paper`, and 8 `slug` as decimal inches written `0.5in`, protocol 116, either
removed by an empty value) and at most 1024 value bytes, written into `\document`; operation 83 (`page_numbering`) carries a page or paginate ID (64 bytes), a field
(0 `numbering:`, 1 `start:`) and the value bytes; operation 84 (`counter_style`, protocol 57)
carries the element (1 heading, 2 figure, 3 numbered list), its level and the numbering's bytes;
operation 85 (`graphic_paint`, protocol 64) carries a drawn shape's `#N` and a colour's name, two
64-byte IDs: the colour becomes its whole `fill:`, or a line's stroke paint, added where none is
written, a gradient by name too; operation 88 (`graphic_line`, protocol 67) carries a drawn
shape's `#N`, a stroke part (1 width, 2 dash, 3 cap, 4 join, 5 align, 6 start, 7 end) and at
most 31 bytes of its word (a width in points such as `0.5`; `solid`, `dashed` or `dotted`; a cap,
join, alignment or arrowhead by name), merged into the shape's `stroke:` as
[AUTHORING](AUTHORING.md#drawn-shapes) describes, or (protocol 71) 8 its `overprint:` (`none`
removes it, `fill`, `stroke`, `both`) or 9 its fill, a line's stroke paint, as CMYK: four shares in
percent, `80 10 0 20.5`, written as `(c: 80%, m: 10%, y: 0%, k: 20.5%)`, or (protocol 84) 10 a
rectangle's or ellipse's `wrap:` (`none` removes it with its gap and side, `bounds`, `jump`,
`jump-column`, and (protocol 105) `outline` on a drawn shape but a line, under no clip or
mask) or 11 its `wrap-gap:` as one length in points (`0` removes it), or (protocol 92) 12
its `wrap-side:` (`largest` removes it, `left`, `right`, `both`, and with a binding
`towards-spine`, `away-from-spine`); operation 89 (`box_edit`, protocol 68; edges protocol 69) carries a
source frame's ID or a rectangle's `#N` (64 bytes), an option (0 fill, 1 stroke paint, 2 stroke
width, 3 corner, 4 + k edge k's paint and 8 + k its width, edges 0 top, 1 right, 2 bottom, 3
left; 12 a frame's shape, since protocol 87: `rectangle`, `ellipse` or a declared outline's
name, written as `width:` and `height:` or `shape:` of its box, and since protocol 89 `along:`
and a declared outline's name, `along: name`; 13 a path frame's side, `top` or `bottom`, since
protocol 89; 14 its `path-align`, `baseline`, `center`, `ascender` or `descender`, since protocol
93, the default removing the option; 15 its `path-effect`, `rainbow` (the default), `skew`,
`ribbon`, `stair` or `gravity`, since protocol 93; 30 a frame's `vertical-align`, `top` (the
default, removing the option), `center`, `bottom` or `justify`, and 31 its `first-baseline`,
`ascent` (the default, removing the option), `cap-height`, `x-height`, `leading` or a length in
points such as `12` (written `12pt`), since protocol 113; 32 a source frame's `column-rule:`,
since protocol 115: a colour's name written in place of the line there, `none` removing it;
33 + k the radius of corner k alone, corners 0 top-left, 1 top-right, 2 bottom-right, 3
bottom-left, since protocol 126: one length becomes the record of the four corners with that one
changed, a record's part is replaced, added or (`0`) removed, the option going with its last
part; a rectangle takes 3 to 11 and 33 to 36) and at
most 63 bytes of its value (a colour's name or `none`; a
length in points such as `4.5`, `0` removing a corner), written into the frame's or rectangle's
options as [AUTHORING](AUTHORING.md#a-frames-own-paint) describes; with the option 16 + f
(protocol 70) the ID names a style and f is an option of its paragraph box, the twelve above plus
12 its inset (a length in points, `0` removing it) and 13 its box-width (`column` removing it,
`text`, or a positive length in points), and with 37 + k (protocol 126) corner k of its box,
written into the `\style` as
[AUTHORING](AUTHORING.md#the-paragraph-box) describes. A frame's or rectangle's fill, stroke or
corner that it takes from its object style (protocol 126) is edited as the style's value as
written, and that value with the change is written as the object's own option (`none`, or a
corner's `0pt`, where the change would remove it); the style is never changed. The host's
`box-edit` command takes `corner: 'top-left' | 'top-right' | 'bottom-right' | 'bottom-left'` on
the `corner` field alone, as field 33 + k, or 37 + k with `style: true`. It names fields
4 to 11 `edge-paint` and `edge-width` with `edge: 'top' | 'right' | 'bottom' | 'left'`, refuses
an edge on any other field, and with `style: true` adds 16, admitting `inset` and `box-width`
then only. A style record (288 bytes, protocol 70) ends with the paragraph box properties its
style sets, bit k for fill, stroke, corner, inset and box-width. Operation 90
(`decoration_field`, protocol 72) carries an artwork's ID (64 bytes), four words, the field (0 a
running head, 1 the page count), the heading level (0 any), which heading (0 the last on an
earlier page, 1 the first on the page, 2 the last on it) and what it shows (0 label, 1 number, 2
title; the page count takes zeros), then at most 63 bytes naming the artwork's text frame (none:
its first), and writes the field at the end of that frame's text as
[AUTHORING](AUTHORING.md#decorations-and-pages-of-their-own) describes; the host's
`decoration-field` command takes `artwork`, `frame`, `field: 'running-head' | 'page-count'`,
`level`, `which: '' | 'first' | 'last'` and `show: 'label' | 'number' | 'title'`. Operation 92
(`use_input`, protocol 123) carries a use's tree node `#N` (64 bytes), one input of its
artwork's (64 bytes) and then the value's expression as UTF-8, none for the default: the value
replaces what the use gives that input, is written after the use's last option (in a list of
its own when it has none), or with none is removed (the list with its last option), as
[AUTHORING](AUTHORING.md#reusable-compositions) describes; the worker proves the proposed source
resolves, as for a shared value, so a value of another kind or a required input left without
one refuses as `value-invalid` with source unchanged. The host's `use-input` command takes
`use`, `input` and `expression`. All ten are ordinary replayed, journaled source commands. A colour value's record spells its
resolved colour, `(r: 180, g: 80, b: 40)`, where a number's spells the number.
Operations 74–76 carry [project library](LANGUAGE.md#project-local-libraries) files, which live
beside the session's source rather than in it, have no revision and never enter its journal.
Operation 74 (`library_supply`) takes a u64 path length, the path and the exact bytes; replaying
identical bytes changes nothing and parses nothing. Operation 75 (`library_state`) returns JSON
in `schema_length`: `trustRequired`, each declared `uses` entry with its `status`, `writable`,
`sha256`, styles, command count and any `problem` located in the library's own bytes, and the
bank's `files`, whose order indexes operation 76 (`library_get`), answered like a resource.
All three run nothing and need no trust; operation 60 adds used libraries' commands as
`house.note`. Since protocol 85 the state also lists `includes`: each file the document's
`\include` declarations name ([books](LANGUAGE.md#books-included-files)) with `status`
`ready`, or the one that stopped composition (`missing`, `invalid-path`, `refused` with its
`problem` in its own bytes), and an `unresolved` missing included file as a missing asset is.
An included file is supplied as a library is (operation 74), and the book recomposes from its new
bytes at once. Operation 91 `book_context` (protocol 94; zero sequence and count; payload a u64
length, the book's main file's project path, then this file's path) makes the current document
that file of the book whose main file the bank holds at that path: once per document (the same
paths again change nothing, others refuse), no Source change, no history, no Lua, and from then
on it composes the whole book with its own bytes in place (LANGUAGE "Books"). Library-state's
`includes` lists every file of the book but the session's own, depth first; `book: true` marks
the main file in such a session, `via` names the file including a nested one, and a refused
file's `problem` adds `chain` for a cycle. Library-state's `luaFiles` lists each file that may
hold Lua (`""` for this document's own bytes): authorization reads every file of the bank in a
book, so one grant covers the book, and Dependencies names those files where it asks for trust. File → Dependencies → **Open within the book** opens
an included file with the project's files and the main file's current bytes at its name, the
Open request naming `book` (that path, one of its files) and `bookPath`, and the host sends
operation 91 for the new document before it answers; in that session every file of the book is listed (edited only where a rename of this file's label reaches it), each other included file with
**Open within the book** (the same Open naming the same book, this file's current bytes carried
as one of its files), and **Back to
book** reopens the main file with this file's current bytes. While the current revision includes files, a command runs only when its kind's
planners were audited to plan this session's own file's bytes and a test shows both outcomes
(Source edits, Undo, Redo, snapshots, trust, a replacement; visual text edits, Format, Text
style, Paragraph style and Paragraph composition on this file's text; the document's settings
in the main file's session: Document identity, Non-printing layers, Language, Composition and
Composition preset; Style property, paragraph, composition and preset; Story composer and
style; Page numbering and Counter style; Frame geometry and properties; Graphic paint and line;
Box edit; Decoration field; Value set and Value fix; Thread; Flow; owner decorations; Figure;
Graphic; frame creation and Auto frame; Font add; Label rename; Page create, whose new `\page`
follows this file's last declaration on any file's page's paper) and its target is this file's own
(found as its planner finds it: a style or value by name, an element by id, a graphic by id or
`#N` and its page, a new frame's page, story and preceding frame, a counter's `for:` style by
command and level, a label by its declaration; the document and the document style; a visual
target is this file's text by construction): any other refuses with tree refusal
25 (`included`) and changes nothing, and each admitted planner refuses another file's target
itself. Still refused in a book: the page tree, Page order, Fit and images.
A value's proposal is checked in its composed book. **Label rename** is a book transaction: the
label is this file's, and every `\ref` and `\link` to it in the book's other files changes with
it in one commit and one Undo step of this session (`litryn_live_apply_book`; the other files'
bytes change in the bank, `files_generation` advances, and Undo or Redo refuses with nothing
changed once one of them was supplied anew). Dependencies downloads each file of the book, and
Back to book carries the session's current bytes of every file. Only a story of this file has edit targets in the preview, and an offset in an included file never reaches the
wire as one of this source: problems, outline and explanation origins stand at the `\include`
(outline and explanations add `sourceFile` and the like), and the preview's mappings of included
text carry no source range.

Operations 45–47 expose current native preflight and proof queries. All require
zero sequence/count, explicit trust, exact source revision and an adopted complete
publication. Preflight(45) and PDF(46) carry one publication u64; SVG/page(47) adds
a zero-based page u64 below32. These operations never compose, change layout policy,
commit source/history or mark a save. Staged/stale/selected-story snapshots
refuse. Native preflight blocks proof export on overset, unplaced or overfull stories;
there is no bypass/production override.

Only successful preflight returns `preflight_length`: four u64 values (format1,
page count, story count, blocked count), then one u64 flag per full graph story
in source/parent-instance order. Flag bits are overset1, unplaced2, overfull4, label or reference problem8;
unknown bits, inconsistent counts and other versions refuse. Counts include parent
furniture stories. Only successful PDF/SVG export returns `proof_length` with exact
opaque bytes; these never pass through UTF-8 decoding. Both new sections follow
facts and share the existing16MiB aggregate artifact allowance. The operation/status
must agree with the returned section; missing success payloads refuse. Matching
Matching workers and readers are required.

Operation 93 (protocol 128; its warnings answer, protocol 131) is PDF/X-4 export ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#pdfx-4)), a
tool setting: under the same rules as PDF(46), it carries the publication u64 and the time the
file is made, whole seconds since 1970 UTC, at most 253402300799 (the editor's clock). A
successful answer's `proof_length` holds either the file, starting `%PDF-1.6`, or its refusal:
`LTXR1` in 8 zero-padded bytes, then for each reason X-4 cannot take (at most 64) three u64 words,
its problem code (3225 to 3234), and its place as UTF-16 offsets from and to, both 2^64 − 1 where
it has none. A file written with warnings (warning 4020, an ICC profile of version 4.3 or 4.4)
follows them: `LTXW1` in 8 zero-padded bytes, their number (1 to 64) as a u64, then for each four
u64 words, its warning code, its place as a reason's is, and the profile's ICC version as its
header writes it (`0x04300000` for 4.3), then the file. The host returns them as `pdfxRefusal`, or
`pdfxWarnings` with the version as `"4.3"` beside the file as `proof`, and the export dialog lists
them, each with **Show in source** where it has a place.

The Publication panel exposes current preflight and PDF/SVG download. Its session
query owner captures document/revision/publication and checks the current complete
reader before dispatch and after completion. Pending source/native input, preedit,
retired readers, replaced documents and changed publications refuse delivery.
Queries do not become source commands or automatic composition. Native refusal
responses need no successful proof identity; only successful bytes can be delivered.
Proof feedback is separate from source-action/query feedback. Preflight story
buttons navigate current story or parent controls and retire on publication change.
A browser download request is not an acknowledgement of durable file storage.

Operation 86 (`open_with_files`, protocol 61) is Open with the project's files, one lifecycle
transaction under Open's identity rules (the next document, sequence and revision). Its payload is
a u64 source length, a u64 file count, the source, then for each file a u64 path length (1–255), a
u64 byte length, the path and the exact bytes, ending at the frame's end. Each path is a library,
image (PNG, JPEG, TIFF, PDF or SVG) or font path, named once. The worker checks the framing, then builds the new session whole:
paths, and the source plus every image's and font's bytes against the session's storage quota, are
checked before anything is allocated; each file is then supplied in request order exactly as
operation 74 supplies it. Only a session that admitted every file replaces the current one. Any
refusal (malformed framing, a path named twice, bytes at an image path that are no image (3064),
the quota, memory) destroys the candidate and leaves the current document's source, revision, history and files as
they were, consuming only the request's sequence, as a refused Open does. Response word
`refused_file` is then one more than the refused file's index in the request (zero when the
refusal is not a file's); no other operation sets it, and an identical request replays the
refusal with it. Response word `image_refusal` (protocol 120) is the problem code an image file
was refused with when it was decoded (`litryn_live_image_problem`: 3064 a header that does not
read, 3092 a JPEG's coding, 3093 an unusable colour profile, 3215 bytes ending early, 3216 damaged
data, 3217 memory, 3218 to 3220 a PNG's colorimetry, animation or cICP, 3221 to 3223 a TIFF's
JPEG data, other compression or form), zero otherwise; a refused Open
with files (the refused file's), a refused supply (operation 74) and a refused image tool's file
(operation 41) set it, and the editor states that problem's message. Open does not refuse an image
file whose header reads but whose decoder refuses it: it holds the file with its problem, and the
document opens refused at each `\image` naming it ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#immutable-image-paint)).
The library state (operation `library-state`) gives each image file of `assets` an `image` record
from the engine's readers: `format`, `pixels` and `ppi` as shown, `colour`, `orientation`,
`profileBytes`, `blackK100` (a placed SVG with a CMYK profile), the held `problem`, and, when the
last good publication is the queried revision's, `uses` and the lowest `placedPpi` on a printing
page with `low` under 150; File → Dependencies shows them as the image list. A library with problems is admitted holding its located problem and a font's
bytes are read when composed, as after operation 74, so the new document composes as Open followed
by each supply would. Files leave a session through operation 76 (`library_get`).

Operation 30 (`extract_text`) is a read-only query carrying ten opaque native
selection words. Sequence/count are zero; document, source revision and complete
publication association must match. It uses the same exact native range proof as
editing, refuses cross-story/generated/stale selections, and copies semantic UTF-8
with LF for hard breaks and paragraph boundaries. It neither evaluates nor changes
source/history. The native extractor measures without allocation; the worker uses
its existing quota for the bounded response buffer. Nonempty clipboard bytes are
valid only for a successful extraction response. Old wire versions refuse.

Copy/Cut in the native pane require a current nonempty native selection. Copy
writes the extracted plain text through the platform clipboard. Cut waits for that
write to succeed, rechecks the exact selection and then submits one ordinary native
range deletion. Denial or a superseded selection leaves source unchanged. An old
document's completion cannot overwrite current feedback. A clipboard write already
accepted by the platform cannot be rolled back if the selection subsequently changes;
Cut reports that text was copied but deletion was refused. No automatic replay of
this user intention occurs. Source-pane clipboard behavior remains CodeMirror-owned.

The browser asset manifest contract is version 8 and pins `base64-v1` (the packet's bytes);
old worker/assets fail startup. This identity is separate from application wire
and the HTML snapshot and inspection contracts above. Detached inspection
receives no document-settings authority.

Commitment and derived status are distinct. Errors distinguish malformed,
stale, revoked/busy, unsupported, limit and committed-but-not-renderable.
An exact retained duplicate returns its previous acknowledgement; changed payload
under an old identity refuses. An evicted sequence below the high-water mark
refuses and requires status resynchronization. A timeout never implies no commit.

## Publishing graph and selected story

Operation 24 queries the current revision's source-derived publishing graph without
trust or Lua evaluation. A successful response always includes its counted graph
header, even for a semantic refusal. Operational errors have no graph.
The graph payload is appended after line diagnostics. Its header is twenty-one
big-endian u64 words (168 bytes): version, outcome, diagnostic byte start/length,
resolved page, source story and source frame counts, style/furniture/instance/graphic/image
counts, then flow, generated-frame, owner, node, layer, shape, value, binding and font counts.
Every count may be zero: empty source is a ready graph with nothing in it. Pages (declared and
generated), flows, stories, frames, instances, graphics, images, styles and furniture have no
count ceiling (ROADMAP D11). Repeated text does not appear in the editable source story/frame
arrays. IDs are 64-byte zero-padded
ASCII fields, not capabilities. Page records are ID + four (numerator, denominator,
sign) exact-inch triples for width/height/margin/bleed, then flow index and occurrence (a declared
page has flow UINT64_MAX and occurrence zero, a generated page `@F/N` names F and N), then
(protocol 56) the page's label in 64 zero-padded UTF-8 bytes and its producer's numbering as
written: style (0 unset, 1-7 arabic, roman, upper-roman, alpha, upper-alpha, symbols, none, plus 8
for a format), `start:` (zero for none) and a format's prefix in 48 bytes, then (protocol 116)
its other bleed edges, right, bottom and left, and its slug, top to left, each an exact-inch
triple from the trim; the earlier bleed triple is its top edge (472 bytes).
Story records are ID + first-frame index + composer (0 paragraph, 1 line) + style
index + flow index, 96 bytes. Frame records are ID +
page/story/next indices + columns/paint position + six exact-inch triples in
x/y/width/height/inset/gutter order, then generated flag, flow index,
occurrence, tree node and a word holding `column-balance` in bit 0 (a generated frame its flow's)
and, since protocol 87, its `shape:` in bits 8 to 15 (0 none, 1 an `\ellipse` call, 2 a
`\rectangle` call, 3 a declared outline, 4 another geometry call) with a declared outline's place
among the declared outlines (the shape records' order) in bits 16 to 47, and since protocol 89
text on a path, 5 along a declared outline and 6 along another geometry call, with bit 48 set for
`path-side: bottom` and (protocol 93) its `path-align` in bits 49 and 50 (0 baseline, 1 center,
2 ascender, 3 descender) and its `path-effect` in bits 51 to 53 (0 rainbow, 1 skew, 2 ribbon,
3 stair, 4 gravity), and (protocol 113) its `vertical-align` in bits 54 and 55 (0 top, 1 center, 2
bottom, 3 justify) and its `first-baseline` in bits 56 to 58 (0 ascent, 1 cap-height, 2 x-height,
3 leading, 4 a length), then (protocol 89) a shaped or path frame's bounds' start from its x and y,
two signed Q31.32 words, zero for a rectangle, then (protocol 113) its `first-baseline` length as an
exact-inch triple, zero for a word (328 bytes);
source frames precede generated body frames. Flow
records, one per `\paginate` (its text is the story it names), follow frames: ID, seven exact-inch triples
(width/height/four margins/gutter), then columns, story, minimum occurrences, resolved
occurrences, first page index and `column-balance` (0 or 1), then (protocol 116) its generated
pages' bleed, top to left as on a right page, four exact-inch triples
(376 bytes). Style records follow flows and contain
an ID plus base-style index, paragraph specified mask (bits 0–20 in the `LITRYN_PUBLISHING_*` paragraph field order, 0–7 leading/before/after/composer/break-before/keep-with-next/orphans/widows, 16 and 17 `split` and `split-gutter` since protocol 75, 18 `span` since protocol 77, 19 `first-line-style` since protocol 78, 20 `baseline-grid-align` since protocol 80),
three exact-inch triples, then composer, break choice, keep boolean and two line counts (192 bytes). Break choices
are 0 none, 1 column, 2 frame, 3 page. Absent lengths are canonical zero;
absent composer/break/keep/count fields are zero. Keep is a canonical boolean; line counts are integers 0–8. These values are declaration-local, not resolved inheritance. UINT64_MAX denotes an absent frame/style/base/parent.
Furniture records follow styles: the IDs (64 bytes) of artworks' repeated texts.
Instance records are page/item indices, four exact-inch triples (x/y/width/height), paint
position and resolved style index (128 bytes): one per repeated text per use on a page, an
use's or a decoration's, so one artwork used twice on a page repeats its texts twice. A node
record's flags word carries bit 128 for an instance node that is a use (`\name(…)`) rather than a
decoration (protocol 50). After the last record the graph ends with the document's identity
(protocol 55) and its CMYK profile (protocol 71): five u64 lengths, title, author, description,
keywords joined with `, ` and the `cmyk-profile` path (empty for device CMYK), then each value's
UTF-8 bytes zero-padded to a multiple of eight; then its layers (protocol 63): a u64 count
(at most 16), the u64 bits of the non-printing ones (bit k for layer k), and each layer's
zero-padded 64-byte name, bottom first; then its baseline grid (protocol 80): the increment and
the start, each an exact-inch u64 numerator and denominator (a zero increment: no grid); then
(protocol 116) its paper's colour: whether `paper:` is set (0 or 1), its 0xRRGGBB, and its
name in 64 zero-padded bytes when it is one (empty for a literal colour); then (protocol 123)
the u64 counts of artworks' inputs and of the values uses give them, each input (208 bytes: its
artwork's owner row, its zero-padded 64-byte name, its kind, 0 length, 1 colour, 2 paint, with
bit 8 for a required one, and its default as written in 128 zero-padded bytes, the type name of a
required one) and each value (160 bytes: the use's node, the input's row, the value's start and
length in source, and its text in 128 zero-padded bytes). A default or value too long for 127
bytes, or written in another file of a book, has empty text: it is edited in Source.
These are resolved read-only observations, not visual targets or edit capabilities.
Graphic records follow instances, one per drawn shape: ID (always empty: a drawn shape has no id,
its key is its tree node's `#N`), page index, kind (0 rectangle, 1 line, 2 ellipse, 3 path;
protocol 65), five exact-inch triples x/y/width/height/stroke, RGB channels, paint position, tree
node, a derived-extent flag, the outline it draws (0 none, 1 a declared one, 2 a union, 3 an
intersection, 4 a subtraction written in place), that declared outline's zero-padded 64-byte
name, then its stroke (protocol 67): whether it strokes, how its `stroke:` is written (0 not, 1 a
paint, 2 a record, 3 a line's name, 4 by edge, protocol 69, whose edges its node carries), its
width as an exact-inch triple for every shape (1pt
unless written), and one word holding its cap, join, align, start, end and dash a byte each from
the low one (the dash 0 solid, 1 `[3pt, 2pt]`, 2 `[1pt, 1pt]`, 3 any other pattern), then its
print colour (protocol 71): a word of its overprint bits (1 fill, 2 stroke) and, in its second
byte, its fill's ink space (a line's stroke's: 0 sRGB, 1 grey, 2 CMYK, 3 Lab, 4 spot, 5
registration), and a word of that ink's four 16-bit channels from the high one (a CMYK share in
hundredths of a percent) (384 bytes). A line's width and height are its run, its `to:`,
which is in its own coordinates, and its stroke its width; a rectangle's or ellipse's stroke triple is zero, and its RGB is
its fill. A path and a drawn outline (kind 0 with a nonzero outline word) set the derived-extent
flag: the row holds only its origin x and y, width, height and stroke zero, and its extent is its
painted outline's, which the canvas reads from the paint record's points; Layers names a drawn
outline by its declared name or its operation. An artwork's rows have no page and are not sent: its uses paint them.
Image records follow graphics: ID (always empty: an image has no id, its key is its tree node's
`#N`), page index, exact 32-byte SHA-256 digest, four
exact-inch triples x/y/width/height (x and y signed; at most one size is written, named by the
specified bits, 1 width or 2 height, and an unwritten one is all zero bytes: none is the natural
size), the image's group, the specified bits, its parent, paint position, tree node, then the
window and the placed rectangle as four signed exact-inch triples each (432 bytes, protocol 63). Parent is the node of the group holding the image as its only child,
whose box, fit and content-align its node record gives; group is that node when its own transform
is at most a translation, it has no mask and its clip is none or `bounds`, so a crop or fit edits
it in place (either is 2^64-1 for none). Crop space is that group's own coordinates, where its box
is (0, 0, width, height), or, with no group, the image's parent's coordinates; the window is the
group's box there (the image's rectangle when it has none, or when a crop would wrap the image)
and placed is the image's rectangle there through the group's fit, exactly. A copy a flow repeats
has zero window and placed.
Coordinates of graphics and images are signed and may leave the page. Line width/height are signed.
Rectangle and ellipse extents and line stroke are positive; their unused stroke is 0/1/false; a
path's or drawn outline's extent comes from its derived rings, not its row.
RGB channels are 0–255. Page tree records follow images, derived from source and read-only:
owners (120 bytes, protocol 51: ID, kind 0 page/1 flow/2 artwork, flow, first and end
node, declaration start and length), nodes (1168 bytes since protocol 126: ID, empty for a group, an image, a use and
a drawn shape, kind 0 group/1 frame/2 graphic/3
image/4 instance/5 text, owner, parent, end, depth, placed leaves, declaration start and length,
then effect flags, whether it is on a non-printing document layer (0 or 1, its own or its
top-level ancestor's; protocol 63), world matrix, authored values, the artwork an instance places, the
pages it is on: 0 every, 1 first, 2 rest, its document layer, its children's matrix (world, then a
group's fit), a group's width and height triples (zero without a box), fit (0 none, 1 contain,
2 cover, 3 stretch), content-align (0 top-left to 8 bottom-right, row by row) and whether it clips
to its box (protocol 60; 1, or since protocol 117 2 for `clip: outline`, its children's outline), then a frame's own paint and a frame's or rectangle's corner (protocol
68): its fill and its stroke's paint, each 0 none, 1 written but not as a name, 2 to 5 `black`,
`white`, `paper`, `registration`, 6 + k shared value k; its stroke's form (0 not written, 1 a paint,
2 a record, 3 a line's name, 4 by edge) and width triple (zero when it has no paint of its own);
the corner's form (0 not written, 1 one length, 2 a record) and its top-left radius's triple; then a
frame's or rectangle's stroke by edge (protocol 69), from byte 888, 40 bytes for each of top,
right, bottom and left: how the edge is written (0 not, 1 a paint, 2 a record, 3 a line's name),
its paint as above, and its width triple when it paints (zero otherwise). A group has no box paint:
from byte 808 it carries its shadow, then its glow (protocol 86), 112 bytes each and present
exactly when effect flag bit 13 (shadow) or 14 (glow) is set: the paint as `0xRRGGBB`, the offset's
x and y triples, the blur triple and the opacity as a Ratio triple, as merged over the defaults
(flags bits 8 to 12 are its blend mode); and with flag bit 15 its feather's length at byte 1032,
numerator then denominator, positive (protocol 88); then at byte 1048 a group's, a use's or (protocol 125) an image's text
wrap (protocol 96), as a graphic's word at 368 holds one (kind in bits 16 to 23: none, bounds,
jump, jump-column and, protocol 105, outline; side in bits 24 to 31, gap from bit 32), zero for any other node; and (protocol 117) at byte 1056 a group's arrangement, its kind in bits 0 and 1 (none, row, column, grid), bit 2 a grid counted by rows, bit 3 set on any node an arrangement moves, a grid's count from bit 16 (present exactly on a grid), and at 1064 its gap triple when it arranges, zero otherwise; then (protocol 126) a frame's or
rectangle's corners top-right, bottom-right and bottom-left as triples at 1088, 1112 and 1136, the
top-left's being at 864, all four present exactly when it has a corner (one length repeated, a
record's unnamed corners zero), and at 1160 what it takes from its object style, bit 0 its fill,
1 its stroke, 2 its corner; zero for any other node; in source pre-order, so a subtree is `[index, end)`; a decoration
is an instance node of its page or paginate with no ID) and layers (64 bytes: page, owner, node,
object row, kind 0 group/1 frame/2 graphic/3 image/4 body text/5 repeated text/6 instance, depth,
paint position, paint source index), page by page in paint order. The header gives their counts. Current graph quantities are reduced
rationals, never JS doubles.
The decoder checks complete lengths, canonical scalar values, IDs, index bounds,
duplicate IDs, complete acyclic same-story thread membership and style inheritance
with a maximum of 16 levels. Geometry and source
admission remain native; a query does not provide text-editing authority.

Operation 25 explicitly changes one story's authored composer. Its payload is one
u64 choice (0 paragraph-wide, 1 line-oriented), then 1–63 non-NUL story ID bytes;
count is zero and command sequence/current revision are mandatory. The native
planner emits a minimal source transaction through the existing journal. Equal
values are no-ops, identical replay is exact, and changed-payload duplicates refuse.
It does not require layout or execution trust; subsequent evaluation still does.
No error, budget exhaustion or timing condition dispatches this operation automatically.

Operation 77 is one checked page tree action, `count` subjects long: action (0 move, 1 group,
2 ungroup, 3 rename, 4 translate, 5 delete, 6 front, 7 back, 8 set, 9 materialize, 10 copy: a drawn shape's own bytes after it, moved by dx and dy, protocol 122; 11 mask, 12
page-copy, 13 detach, protocol 124), dx and dy
as signed exact-inch triples, 64-byte target, before and name, then 160 bytes (field, clear, two ratios, width, height, two reserved zero words,
specified bits, RGB), then the subject IDs,
each an authored ID or `#N` for node N of this revision (408 + 64 × count bytes); a group, an
image and a drawn shape have no id: such a node is addressed only so, and rename refuses it as
`derived`. A group the action writes has no id, and a `name` given for it refuses as
`name-invalid`. A refusal sets status and word `tree_refusal`
to its reason, in `litryn_publishing_tree_refusal` order; nothing is planned or committed. A set's
field is 0 position, 1 rotation, 2 scale, 3 origin, 4 clip, 5 mask, 6 opacity, 7 matrix
(clear only), 8 box (width and height in the length slots), 9 fit and 10 content-align (a symbol in
`name`, as a clip's declared outline, `bounds` or (protocol 117) `outline` and a mask's artwork are; protocol 60), 11 blend
(a mode's name), and 12 shadow and 13 glow (protocol 86): `specified` names the part, 0 paint (a
colour's name in `name`, or the RGB words as `(r:, g:, b:)`), 1 offset (dx, dy; a shadow's only),
2 blur (the width slot), 3 opacity (ratio 0), merged into the written option as a stroke part is,
`clear` taking the part back to its default; 4 is the effect itself, set adding it with its
defaults and clear removing it; 14 feather (protocol 88), a positive length in the width slot,
written in millimetres where that is exact; and on a group or a use on a page (protocol 96) 15
`wrap` (`bounds`, `jump` or `jump-column` in `name`, and on a group (protocol 105) `outline`;
`none` or clear removes it with its gap and side), 16 `wrap-gap` (a length in the width slot, written in points; zero or clear removes it)
and 17 `wrap-side` (`left`, `right`, `both`, with a binding `towards-spine` or `away-from-spine`;
`largest` or clear removes it), a gap or side refused without a wrap; and (protocol 115) 18
`skew`, x's angle in the ratio slot, degrees below 90 in magnitude, written as one Angle (`-15deg`) in place
of what is written, clear removing it; and (protocol 117) 19 `arrange` (`row`, `column` or `grid` in
`name`; a grid with no count is written `columns: 2` too, a row or column loses its count; clear
removes it with its count and gap), 20 `columns` and 21 `rows` (a grid's count, a whole number from 1
in ratio 0, each written in place of the other, never cleared alone), and 22 `gap` (a length of zero
or more in the width slot, written in millimetres where exact; zero or clear removes it), each
refused where what it belongs to is absent. A Layers move of a node an arrangement places refuses
(coordinates), as an edit of its x or y does. A clip
with no name and the box in the length slots writes the geometry call `\rectangle(x:, y:, width:,
height:)`. A rename or materialize whose subject is a declared outline's name renames it with its
uses and clips, or writes a boolean's rings as its `\path` value. A rotation, in a set request and in a node record alike, is the source's `rotation`: degrees counter-clockwise (LANGUAGE_12 §12). A set of a transform, clip, mask or opacity on anything but a group refuses as `not-group`; an image's clip is the clip of the group holding it. The mask tool (10) paints subject 0 through
the artwork in `name`: a group takes `mask:`, a leaf its group's when that group holds it alone,
else a new `\group(mask:)` wrapping it (`layered` where the leaf writes its own `layer:`); `clear`
takes the mask from the group so found. Page-copy (11) applies a master page: designed page subject
0's content is copied into designed page `target` after the target's own content of each layer,
every copied id made unique (`note` becomes `note-2`), a story's frame joining the end of its
`through:`, and subject 0's own `decorations:` becoming the target's. Detach (12), with no subjects,
copies artwork `name`, the last decoration of designed page `target`, into the page where it
painted (before the page's own content of each layer) and removes it from the page's list, which
keeps the other entries as written (an inherited list becomes the page's own). Both refuse as
`not-copyable` where the copy would need what only its source says (an artwork input, a use with
inputs or a body, an artwork's own story, a declared command, decorations by page), and Detach as
`decoration-order` where a later decoration paints over it; a generated page is `derived`.

Operation 40 creates or updates a drawn shape. Its 288-byte payload contains
64-byte zero-padded shape/page keys (an existing shape's `#N`, its node in this revision; an
empty key creates one, a name refuses), operation (0 create, 1 update),
kind (0 rectangle, 1 line, 2 ellipse), five numerator/denominator/sign triples and
RGB. A line's width and height are its run, which the planner writes as its `to: (x:, y:)`, in
the line's own coordinates. Create writes `\rectangle(x:, y:, width:, height:, fill:)`,
`\ellipse(…)` the same, or `\line(x:, y:, to:, stroke:)`, the stroke a `(paint:, width:)` record when
the width is not 1pt; update of a line's width where none is written adds it to its stroke. A path
is neither created nor updated here (its outline is its segments in Source): Move translates it
with the page tree action, and operation 85 writes its fill.
The graph's quantity/range constraints apply; count is zero. Update retains the existing kind and
changes only unequal scalar spans; comments within a changed value refuse. Create inserts one
complete record; Delete is the page tree action. These are source-only
transactions through the existing journal, receipt and revision checks, with no
new text authority or execution consent. The JSON host calls its page field
`pageId`, preserving the separate writer lease's `page` identity.

Operation 41 is the image tools, with count zero and a 384-byte prefix followed, for create and
update, by optional exact image bytes, a PNG, a JPEG, a TIFF, a PDF or an SVG told by its signature (any length the frame
holds; JSON `png`). The prefix is a 64-byte image
key: an image has no id, so an existing one is `#N`, its node in this revision, and create's key
is empty; a name refuses as an invalid request. Then a 64-byte page ID, the operation (0 create, 1 update, 2 fit once, 3 crop, 4 fit), the
32-byte digest (SHA-256 of the image bytes; JSON `digest`), four signed exact-inch triples x, y,
width and height, the specified bits (1 width, 2 height, at most one; zero for the natural size),
the fit (0 none, 1 contain, 2 cover, 3 stretch), the content-align (0 top-left to 8 bottom-right,
row by row; 4 is the centre, which writes no field) and the window, four signed exact-inch triples.
Every field an operation does not use is its canonical zero: lengths 0/1/false, IDs and digest
zero. Create and update use the page, digest, lengths and specified bits and write the image's own
`x`, `y` and its one size: an image paints at its natural size, its pixels at their stored
resolution, or scaled in proportion by `width` or `height`. Fit once, crop and fit carry only the
ID and their own fields, edit the group holding the image alone (`group` of its record) or wrap the
image in a new id-less `\group(x:, y:, width:, height:, …){…}` in one checked edit, and refuse
as a page tree action does, setting `tree_refusal`: `unknown`, `derived`, `not-shared` (not an
image), `relationship` (a field reads a shared `\let` value or an artwork input), `depth`,
`comment`, `geometry`, `empty`; for fit once, and for a crop of a stretched group, `no-fit`;
and for a crop under a fitted group, which would fit the window again with the rest,
`coordinates`. Fit once writes the contain or cover fit
of the image's parent as the image's own `x`, `y` and `width` and removes the group's `fit` and
`content-align`; the group keeps its box and clip. Crop takes the window and, in x, y and width,
the image's place in crop space: the group's `x` and `y` move by the window's corner, its box
becomes the window's size with `clip: bounds` and no fit, and the image's `x` and `y` become its
place less that corner and its `width` its placed width (a written `height` gives way). Fit with
0 removes the parent's `fit` and `content-align`; otherwise, when the parent has a box, it writes
them there, and when it has none the image's rectangle becomes the box of its group, or of a new
one, and the image moves to 0, 0, so nothing moves.
For create and update the native owner verifies digest, profile, dimensions,
and geometry before journal commitment. The image names a file: one the document already names
for those bytes, or the project path the editor gives them (`images/` and the digest's first 16
hexadecimal digits, `.png`, `.jpg` for a JPEG, `.tif` for a TIFF, `.pdf` for a PDF, whose first page
is placed, or
`.svg` for an SVG),
which the bank holds before commitment; new
bytes rewrite the file and an existing `sha256:` pin. Identical replay includes every image
byte. Bytes the session already holds may be named without retransmission. No filename or
external URL is resolved. JSON uses `imageId` and `pageId`, not the writer lease; a crop's
`window` and `placed` (x, y and width), and a fit's `fit` and `contentAlign` (a position name, the
centre when omitted, and none with `fit: none`).

Operation 87 sets which document layers do not print (protocol 63): 8 bytes, bit k for layer k of
`\document(layers: [...])`. It writes `non-printing: [...]` into `\document`, or removes the field
for none, as one checked source edit and one Undo step; an unchanged set is no edit, and a
document without layers, or a bit past them, refuses. The preview paints non-printing content; the
PDF, standalone SVG and facts leave it out (AUTHORING "Non-printing layers"). Group and shape
actions are in operation 77 below.

Operation 38 sets a declared page's or a paginate's decorations: its zero-padded 64-byte ID, then
`count` 64-byte artwork IDs in paint order (at most 64; zero writes `[]`). It replaces a list
value whole, or appends `decorations:` last in the argument list; a value by page (`first:`,
`rest:`) or one holding a comment refuses, as do an unknown artwork and an owner that is neither.
It requires the normal sequence/current revision, not Lua trust or visual geometry. The shared
source planner/journal owns commitment, no-op, Undo/Redo and exact receipt replay. The JSON host
request is `owner-decorations` with `owner` and `decorations`; `page` remains reserved for the
writer-page lease. The Publication panel captures the whole intention before waiting and
preserves action refusals across query refresh. Matching assets are required.

Operation 31 applies a story text-style reference. Its exact 128-byte payload is
one 64-byte zero-padded story ID and one 64-byte zero-padded style ID; an empty
style ID resets to document defaults. Count is zero. The named declaration must
exist in the current graph. The existing source revision, journal, exact receipt
replay, no-op and trust separation rules apply, as for composer changes. Graph
records and operation admission require matching assets.

Operation 32 applies a named text style to one current native selection. Its exact
144-byte payload is ten opaque target u64 words followed by one nonempty 64-byte
zero-padded style ID; count is zero. The native owner checks both the publication
selection and the current declaration, then stages canonical Style references in
one source transaction. It does not accept browser source offsets, generated text,
collapsed selections or a stale publication. Unsupported ranges return explicit
refusal, not a successful no-op. The original source/journal/receipt guarantees
apply. The current wire rejects incompatible workers.

Operation 33 applies a named paragraph style with the same 144-byte target/ID
payload as operation 32. A current caret or partial selection expands to one native paragraph only after
current-stop and original source-owner proofs. It requires a single clean authored
Paragraph owner; generated and unproved structured ranges refuse. The source planner inserts one paragraph scope around the original
bytes, preserving internal formatting/comments and using the shared journal.
An existing paragraph scope uses a separate replacement proof: its whole wrapper
must lie inside the original editable Content and own exactly one fully selected
paragraph. Only the literal style symbol changes. Equal references are native
no-ops; hidden/empty siblings and unsupported interior calls refuse. A scope holding
other paragraphs too, such as a text's starting `\block(style){…}`, is not the
paragraph's own: the new scope is inserted round that paragraph inside the shared
body, from the separator before it (or the body's brace) to the one after it, and the
siblings, overset ones too, keep their bytes and style; the shared scope's own style is a no-op after the same
proofs. A local composition change in a shared scope refuses. The
private editing projection contract is version10; this in-process extension changes
neither wire25 nor inspection packet12/ABI14.

Operation 34 sets or removes one named declaration's paragraph override. Its exact
104-byte payload is a nonempty 64-byte style ID followed by five u64 words: field
(0 leading, 1 before, 2 after, 3 composer, 4 break-before, 5 keep-with-next,
6 orphans, 7 widows), inherit/reset boolean,
choice, exact-inch numerator and denominator. Composer choice is 0 paragraph/1 line;
break choice is 0 none/1 column/2 frame/3 page. Keep choice is 0/1; orphans/widows choice is 0–8. Request Count is zero. Reset/choice fields
use canonical unused length 0/1; reset/length fields use zero for the unused choice.
Leading must be positive; spacing may be zero. Native exact-value validation still
applies. Missing declarations, stale revisions and comment-bearing changed spans
refuse. Only the field/value and necessary separator change; unrelated bytes remain
exact. Identical declared values and reset of absent fields are no-ops; explicitly
setting a value equal to inheritance still creates an override. Workers and
app assets must match.
Field 19 is `first-line-style` (LANGUAGE_12 §4, protocol 78): set, the payload is 168 bytes,
the five words followed by the named style's 64-byte ID, choice zero and length 0/1; reset has no
name. The planner refuses a library's style, a name that is no declared style and a style the
first line cannot take (no text property it takes, or `language`, `underline` or `overline`);
the name enters the command's replay identity.

Operation 35 assigns/removes one named text property. Payload is a nonempty 64-byte
style ID, then five u64 words (field 0 family/1 size/2 language/3 Strong/4 Emphasis/5
underline/6 overline/7 colour, and the OpenType properties 8 caps/9 figures/10 figure-spacing/11
ligatures/12 discretionary-ligatures/13 kerning/14 fractions/15 ordinals/16 swash/17
stylistic-sets, 18 tracking, and since protocol 91 19 math-font; inherit boolean, boolean value,
exact-inch numerator/denominator), then up to 255 UTF-8 bytes for family/language/math-font (written
as a quoted string), or an OpenType property's spelling (`small`, `false`, `[1, 3]`), which the
planner checks against the words that property takes, or tracking's (`0.05em`, an em length from
-0.1em to 1em with at most six decimals). A colour is `0xRRGGBB` over one with no text, or (protocol
122) a paint's spelling with 0/1, a colour's or a gradient's `\let` name (`dusk`), which the planner
writes as it is and the graph reads as any written colour. Count is zero. Reset has no text, false boolean and
0/1 size. Size has no text/boolean; family/language have false boolean and 0/1;
Strong/Emphasis have no text and 0/1. Noncanonical unused fields refuse. The native
planner validates positive absolute size, UTF-8 family text and language tags;
quotes/backslashes are escaped as literal value bytes. Source commits independently
of resource availability. Identical canonical spelling is a no-op; equivalent
other spellings can canonicalize the selected value once. Reset restores inheritance.
No script is evaluated to plan the edit. Packet12/ABI14 are unchanged.

Operation 23 prepares one explicitly selected story at the current revision. Its
payload is one representation u64 (0 complete HTML, 1 sections) followed by 1–63
non-NUL ID bytes; count/sequence remain zero. Existing native trust, graph binding,
staging and adoption rules apply. The shared host remembers selected story intent
across source edits and reconnects and clears it on document replacement.
Unknown/deleted stories report failure; no root
prose fallback is attempted. Selecting a story changes publication authority, not
source/history or consent. The source-only `publishing-state` route uses the same
writer/document/current-revision checks. The Publication panel exposes story
selection and explicit composer choice.

Operations 26–29 expose the existing source-only frame planners. Each requires
an exact current revision and command sequence, without execution trust. Fixed
IDs are 64-byte NUL-terminated, zero-padded fields; empty is admitted only for
creation's `after` (insert at head). Lengths are six pairs of big-endian u64
numerator/denominator in x/y/width/height/inset/gutter order: reduced nonnegative
inches, including canonical zero 0/1. There are no floats or contextual units.

- 26 geometry: frame ID, u64 nonempty six-bit field mask, six length pairs
  (168 bytes). Unselected fields must be 0/1. Count is zero. The native planner
  checks the combined geometry and commits one minimal batch.
- 27 thread: story ID followed by `count` frame IDs, any number. The native
  planner requires a complete permutation of exactly that story's frames.
- 28 create: ID/page/story/after fields, six length pairs and u64 columns (1–16), 360 bytes. Count is zero. Existing records and Content are
  not reserialized; the new record joins the chosen thread position.
- 29 delete: frame ID only, count zero. Native deletion reconnects the thread;
  deleting its last frame leaves the exact story Content unplaced.

Malformed payloads refuse before receipt admission. Semantic/planner refusals
use the existing exact receipt semantics. No-op, allocation failure, replay,
source/render independence and Undo/Redo retain the same native owner. These
source-only operations grant no text caret or pointer authority.

## History and scheduling

History is bounded to 1,000 complete entries / 32 MiB by application policy.
Inverse coordinates account for preceding edit deltas; equal-position inverse
insertions are canonicalized. Reservation, pruning and redo replacement are
prepared before commit. No-op/refusal preserves redo. Undo/Redo uses byte batches
as new transactions, increasing revision even when restoring older content. The
footer reports when the oldest complete steps have been discarded at the limit.
Native saved/exported checkpoints compare exact retained bytes, not revision
numbers. Export reserves one bounded snapshot before a file write; a subsequent
MARK moves that owned snapshot into the saved or exported checkpoint only after
the frontend reports completion. Newer source edits do not change that snapshot.
At most one pending snapshot and two checkpoints are retained (each bounded by the
source cap). A second export supersedes an unmarked ticket; stale tickets refuse.
Undo/Redo returns the exact affected source interval as a source-reveal fallback,
not an invented visual selection. Fixed-wrapper formatting has its separate exact
native two-endpoint relocation.

One mutation is in flight. Up to 256 source transactions, of any byte length,
may await acknowledgement, each relative to its acknowledged predecessors.
Consecutive unsent ordinary typing, backward deletion or forward deletion of the
same kind and selection/focus lifetime compose into one ChangeSet and one native
history command. The in-flight command is immutable. Paste, composition, selection
motion, focus changes and different operation kinds separate these batches.
CodeMirror remains mounted, with no independent history. Native paint is stale
and noninteractive until the source tail and its render are current. A mismatch
or lost response preserves the draft and enters explicit recovery.

Trusted visual literal, plain Enter, Backspace and Delete intentions may queue
outside the replaceable frame. They dispatch only through the fresh uniquely
relocated caret of the uninterrupted chain. Consecutive literals coalesce into replacements of about
64 KiB; a larger paste is one replacement of its own, with no ceiling. Consecutive deletion keys may select a bounded run of existing
same-target native adjacency edges and perform one certified range deletion;
Paragraph/blank boundaries require separate fresh transactions. No source offsets
or future stop identities are retained. Selection, pane/source/history/document
changes or missing relocation break the chain and retain unsent intentions for
recovery. Preedit never queues as text; composition and navigation during a pending
continuation refuse. At most 256 events await dispatch. Recovery separates
acknowledged bytes from uncommitted source, literal and structural intentions.

A page with transformed frames is placed once the parent states its frames' matrices from the
publication graph of its revision (or settles that the graph has none). Until then it is current
but not ready for keys needing its stops: a queued deletion waits for it, and a collapsed
Backspace or Delete pressed in the page then is handed to the continuation (begun at the page's
revision if none is active), which applies it at the page's exact caret once the page is ready.
Navigation moves among stops before placement and is painted, or refused for a refused frame,
once placed, as a relocated caret is. Typing and Enter need no frame. A key no caret or in-flight
edit can take, a click on an unplaced page and a submission the host finds stale are each refused
with a visible message; no key is dropped silently. While a visual edit lands, keys go to the
pending-input sink when that edit began a continuation; when it could not (earlier input retained
for recovery) the page keeps focus and refuses them visibly. Dispatch is one at a time; a request made while
one runs (an adoption, a page becoming ready) is served when it ends, never dropped.

Source rendering makes an isolated acknowledgement eligible in the next task.
Continuing acknowledgements use a 16 ms trailing window and a non-extending
64 ms maximum; the ordered pump still drains source commands before rendering.
These are eligibility timers, not acknowledgement or visible-update guarantees.
Visual changes and explicit history/format commands request rendering immediately.
A detached candidate publication loads native geometry before replacing retired
visible paint. The `owned-shell-v1` path retains the iframe realm and exact unchanged
native paint nodes and unchanged page roots, but imports the packet as a new reader generation,
refreshes page associations and creates new overlays and input callbacks. Cold opening and the full-frame diagnostic control
retain the original hidden-iframe renderer. See EDITOR_PROSE for identity and
resource equality, bounded transfer, cancellation and commit contracts. Fixed zoom, Fit width and scroll
position survive publication; no unscaled intermediate page is displayed. At most
one candidate and one displayed publication exist. Source-focused adoption never focuses
the document sink, so refresh cannot interrupt source composition. Candidate cancellation cannot revive
old interaction, and a failed current load is reported. During an acknowledged
visual continuation, the retired frame keeps its caret/range outline as inert paint
until the fresh frame is ready; its selection, input and Wasm query authority are
still retired immediately. Pointer clicks in that frame interrupt queued input.
Explicit zoom/Fit operations keep the actual native caret outline in the viewport
and reposition the input interface using that viewport transform only. Zoom scales
the SVG viewport width/height while preserving its native viewBox and attribute
dimensions. It does not use ancestor CSS zoom, which Firefox excludes from its
SVG screen transform and therefore cannot safely share with pointer conversion.

Document/Split, Fit and an accepted zoom choice restore typing focus to the
existing current native caret; merely stepping through the zoom selector with
arrow keys leaves that control keyboard-operable. Source/Find/name inputs retain
their deliberate focus policy. The application does not hide the mouse pointer.
After a visual edit, the exact newly relocated caret is brought into the viewport,
including when text wraps onto a later line/page. Retired caret paint remains
visible during a visual commit even when no continuation can begin. Queued
continuations keep focus in the persistent input sink until drained instead of
switching focus twice per new frame. Interruption still retains unsent input and
reports its reason. Collapsed deletion certifies its adjacent native range without
painting that temporary range.

The app caches immutable inspector JavaScript and its compiled WebAssembly module, and keeps
one reader instance for the session, never a packet or selection. Each publication loads a new
generation into it, binds its frame's queries to that generation and performs all existing
ABI/publication checks ([NATIVE_INSPECTION](NATIVE_INSPECTION.md#read-only-wasm-and-transport)).
A candidate's load or retirement cannot affect the displayed owner's generation, and a module
that traps is discarded for a fresh one. The application CSP allows only the narrow
`wasm-unsafe-eval` permission for this already-supported reader, not JavaScript eval; assets
remain local and manifest-bound.

Routine status/continuation queries use a constant-size selection summary rather
than the full diagnostic observer (which decodes all displayed text). Caret/range
and component overlays stage only touched pages and clear only previously painted
pages. Overlay ordering and native query results remain unchanged. Fixed per-frame
performance marks separate snapshot decoding, reader instantiation, packet loading
and UI readiness without retaining document text in timing records.

A complete page carries the packet as base64 of its bytes, validated completely against the
declared size before allocating one packet array; sections carry the bytes themselves, and the
reader imports each unit as it arrived.
It preserves the packet and ABI14; neither the packet nor the artifact has a fixed size cap. The encoding,
work bounds and independent byte oracle are specified in [EDITOR_PROSE](EDITOR_PROSE.md). Current evaluation/shaping and ordinary selected replay rebuild complete geometry
and interaction. The session may reuse independently owned paragraph plans under
exact resolved-input equality; see [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse). Packet import remains complete; the owned shell can retain exact current paint resources; these reductions do not make layout incremental or guarantee
smooth input at every document size. `tests/editor_repeat_browser.mjs` measures
exact repeated insertion/deletion and phase timings with optional
`LITRYN_REPEAT_PARAGRAPHS`.
The native line breaker does not provide emergency character wrapping: a long
unbroken word can overfill the body. Normal legal breaks still wrap; the browser
does not insert source newlines, clip or shrink overfull native text.

The bottom status bar reserves space for update activity. A 100 ms display delay
avoids flashing for short operations; a 250 ms quiet interval keeps one steady
indicator across a typing burst. Dirty state stays “Unsaved changes” for pending
source input rather than cycling through acknowledgement labels. The normal footer
says “In-memory document”; only disconnection or history pruning changes it.
Identical labels are not rewritten, and routine render scheduling does not flash
an out-of-date label or clear the current page indicator. These timers govern presentation only, never
source acknowledgement, input eligibility or IME completion. Collapsed carets do
not issue unavailable Bold/Italic state queries on every keystroke.

## Application and files

CodeMirror is an optional locally bundled source adapter. Native SVG/pages and the
existing Chrome EditContext / Firefox textarea input bridges remain the visual
adapter. Bold/Italic reuse native authored format planners and exact two-endpoint
relocation. No visual refusal falls back to the source-edit endpoint. SELECTION_COMMAND_STATE
and SET_FORMAT name a fixed wrapper by number: 0 `\strong`, 1 `\emph`, 2 `\strike`, and, since
protocol 90, 3 a superscript `^{…}` and 4 a subscript `_{…}` (Edit → Superscript, Subscript); a
script is not made inside the other kind.

Source Find uses a compact top panel without leaving Split view. Literal search,
case and whole-word options, match navigation and expandable Replace use CodeMirror's
search commands. Match counts retain at most 10,000 records and show a `+` when
capped; selection-only updates binary-search those records. Replacements remain
ordinary source ChangeSets in the shared native queue/history. No local history
or document-layout search authority is introduced.

The header filename is editable host metadata, bounded to 128 UTF-8 bytes and
bound to the document and writer lease. The `rename` route checks source revision
and a separate decimal `nameVersion`; only an identical last request can replay.
It does not modify source, history, native publication, saved content identity or
an existing disk file. New/Open reset this metadata; reconnect retains it.
Downloads and Save As use the name as their suggestion. A successfully closed
Save As adopts the selected handle's name unless the user renamed the document
while saving; failed/cancelled writes do not change it.

New copies a starter file; the default is one empty story with a transient caret line. Open validates bytes
before replacement and does not execute imported Lua without document consent. The host's `open`
route sends operation 86 whenever its body carries `libraries` or `assets` (project Open, examples
and starters, recovery Restore, the SDK's `openProject`) and answers a refusal with `refusedFile`,
the refused file's path; a body without files uses operation 1.
Save As writes an exact revision-bound native snapshot and acknowledges Saved
only after successful close. Download records an export request, never durable
save. Reload reconnects the current session; a page-instance writer lease prevents a
second tab silently editing, including copied sessionStorage tokens. Pagehide
releases that instance; reload obtains fresh native geometry. Explicit takeover
revokes the old page's commands. Disconnection retains acknowledged bytes and pending
draft separately. The local host serves only bounded capability routes with
Host/Origin/CSP protections and no browser-supplied filesystem paths.

Split/Source/Document modes, source search, accessible SVG controls, keyboard
splitter and Problems are application UI. Zoom and pane resizing never reflow
native content. Rich visual paste,
collapsed formatting state, generalized cross-authority navigation and color-managed
commercial-print export remain outside this editor profile; PDF/X-4 export (operation 93, below) is
the one press format.

## Exact source reveal

Query 13 (`reveal_source`) maps a current native selection to source-projection
positions or a projected source selection to an exact native location. Query 14
(`reveal_component`) maps a separately identified inspected component to source.
An inspected component reveals its exact generating invocation, never a union of
generated glyph origins and never an editable selection grant. Source-to-document mapping scans the bounded
private native source-stop capture once and requires unique exact endpoints and
an admitted native range. It does not allocate, evaluate or rebuild. Affinity ties,
syntax-only locations and missing geometry refuse; no nearest caret is selected.
The source pane receives projected UTF-16 locations under its source capability;
the inspection packet and Wasm still receive no source coordinates.

Reveal uses the shared [application response](#application-protocol), not a
separate header or payload layout. `has_selection` marks the projected UTF-16
`selection_from`/`selection_to` range. Zero-based response words 47–56
(`reveal_epoch` through `reveal_focus`) carry the optional exact current native
location; zero `reveal_epoch` means none. Source repair diagnostics are
parsed/lowered without evaluating Lua and are tied to the current projection
revision.

Document replacement carries the current document revision and next command
sequence. Before destroying the old session the worker stages the entire candidate
and reserves the old session's lifecycle acknowledgement. Refused candidates
consume their checked command identity but preserve old source/history. One owned
request frame (bounded only by its four-byte length) retains the latest lifecycle result
across the switch; an exact duplicate replays that result without replacing the
new owner or its history. Different bytes under that identity and older evicted
document IDs refuse. The host retains only a bounded fingerprint/routing receipt,
never an independent source transaction or inverse. A new document resets trust.

A page instance and writer token jointly own the loopback writer lease. Explicit
takeover revokes the previous page even when two tabs copied session storage.
Page retirement releases only its own lease; a stale page cannot release its
successor. Reconnection to the running host retains current source/history and
creates a fresh native publication, not the original disk file or old stop IDs.


## Native acknowledgement presentation patches

Before source commit, the coordinator compares the old projection with the
prospective projection built from the actual byte batch. One scalar-safe changed
interval and exact new projected insertion span are retained in the receipt
(fields 57–60: UTF-16 from/to/inserted length and charged byte visits). This is a
presentation change, not source normalization or a second source planner. It
allocates nothing beyond the already reserved prospective projection. Ordinary
visual/history acknowledgements apply that patch to the mounted CodeMirror view;
full snapshots remain for explicit document changes and resynchronization.

When source typing follows a visual command whose response is still in flight,
the bounded local source tail may be mapped across this exact acknowledgement
only where its intervals are disjoint. Each mapped intention is still submitted
through native projection validation in order. Intersecting or boundary-coincident
changes stop dispatch, retain the draft and require explicit recovery; no semantic
merge, guessed inverse or concurrent-writer policy is introduced. Tests delay real
responses by 350 ms and verify both Chrome and Firefox retain every character.
Source composition start during pending source acknowledgement is deferred with a
visible status; preedit cannot be attached to a superseded projection.

Recovery uses one JSON download: the acknowledged raw source is explicitly base64,
and normalized source draft/pending source batches/unsent visual payloads are separate
uncommitted fields. This avoids browser multiple-download blocking. It never claims
to be a committed or saved source file.

Native app response words 144–153 carry host CPU microseconds for semantic preview,
shaping, linebreak, hyphen discovery, selection/replay, geometry, display capture,
outlines, inspection and serialization. Word 154 measures the native source command.
These are process CPU time (zero may mean unavailable/below resolution), distinct from
Node round-trip wall time and browser reader/frame/drain marks. Core layout reads no
clock: an optional synchronous observer reports phase transitions to the host.

The **100 prose paragraphs** Example uses the exact frozen capacity source. All
four repeated/varied and letter spacing off/on variants have ordinary browser cold-open,
first/middle/later native edit, 40-insert/40-delete, fresh-caret, history and exact
Download/reopen checks in `editor_prose_capacity_browser.mjs`. Owned selected plans
can skip unchanged paragraph search after current evaluation/shaping. The preview
retains exact visual paint with current metadata while importing a complete fresh
reader; native replay, placement and capture remain current. Capacity success does
not imply the visible-update targets are met. See
[EDITOR_PROSE](EDITOR_PROSE.md) for current measurements and restrictions.

The optional `current-metadata-v1` paint adapter separates exact visual identity
from current global diagnostics. Installed SVG paths use a checked face/glyph
binding; publication-bound diagnostic records retain the native producer href and
complete tuple. Fresh packet/reader ownership remains mandatory. See
[EDITOR_PROSE](EDITOR_PROSE.md#current-metadata-and-resource-binding) for lifetime,
section extraction, equality and refusal rules; this changes no existing response field.

The current page also retains its exact prepared paint record. A candidate may
reuse that pure record only when paint bytes (including diagnostics), viewport,
resource namespace and all referenced producer outline strings match. Changed or
missing dependencies use the independent full validator. Storage is bounded by
the current publication and one candidate, with no history of preparations.
`reusedKeys` counts reused page preparations; `retainedPaintCodeUnits` reports
logical retained string length, not JavaScript heap. This saves repeated validation
and key construction while every adoption still imports a fresh packet/reader and
establishes current editing authority. See the
[Live preparation results](EDITOR_PERFORMANCE.md#bounded-live-preparation-and-remaining-acceptance-limits).

## Browser-owned execution

The optional browser package runs `litryn_editor_worker` in a dedicated Web Worker
with pinned PUC Lua 5.1.5. `host/session.mjs` owns the same host bookkeeping used by
`tools/editor.mjs`; `host/protocol_stream.mjs` owns identical framing and replay
transport for process pipes or Wasm byte callbacks. The native worker reads frames
from its pipe; the Wasm worker is called instead: `browser/engine.mjs` hands each
request frame to the exported `litryn_worker_request`, which writes the complete
response before it returns, so the engine needs no stack unwinding (Asyncify) and
keeps its session between calls. Native session/journal,
protocol schema, controllers and publication admission are shared unchanged.
`browser/service.mjs` is a stateless local route: it forwards only to the matching
tab capability, refuses missing owners, and never falls back to a network edit
endpoint. It serves the publication frame's navigations; the page's own requests do not pass
through it. `browser/start.mjs` replaces the page's `window.fetch` so that a request for one of
this tab's engine routes (`browser/routes.mjs`, the one list both use) goes straight to the engine
worker over a message channel, with the same method and content-type checks as the service
worker; anything else, including `Request`-object inputs, falls through to the browser's fetch.
`fetch` stays the single entry point so observers of the page's requests still see these. A local
response carries the requested URL as its `url`, since the publication transfer refuses a
redirected response by comparing it; nothing redirects on this path. On Field Notes this halved
source-pane acknowledgement (65 to 29–37 ms) and took commands from about 56 to 42 ms. The page, not the Service Worker, owns the engine lifetime. A Service
Worker restart cannot create a second journal. Each tab is independent.

Packaging binds actual module/Wasm/inspection hashes and tags browser execution;
the worker refuses a mismatched Wasm image and instantiates exactly the bytes it
checked rather than letting the generated loader fetch its own. This is an asset choice, not a wire
version change. No source upload, evaluation without trust or persistent browser
storage is introduced. See [EDITOR_QUICKSTART](EDITOR_QUICKSTART.md#browser-owned-engine)
for launch, examples and session-lifetime limitations.

## Browser-owned local recovery

The browser-owned engine offers opt-in local recovery in the Local recovery panel.
The native-host route remains unchanged. A checkpoint copies `Snapshot.source` raw
bytes only after native acknowledgement; pending source drafts, visual intentions
and preedit are excluded. Checkpointing does not request export tickets, evaluate,
compose, change history, or mark a document Saved.

IndexedDB `litryn-source-recovery` stores at most eight versioned records, of any
size the browser's storage quota admits, without eviction. Each tab and document/re-enable gets a fresh random
owner/record. One write and one latest pending snapshot bound the pipeline. Record
generations are independent of native revisions. The readwrite transaction checks
the expected token/owner/generation before replacement; Discard checks the observed
token. Completion means transaction `complete`, not request success. A strict
durability hint is requested, not a promise against browser eviction or device loss.
See the [IndexedDB transaction contract](https://www.w3.org/TR/IndexedDB/#transaction-lifecycle).

Failure stops automatic writes and reports that editing remains available; previous
completed checkpoints remain. Re-enabling explicitly forks a new record. Disabling
may leave an already submitted transaction committed; it never deletes a copy.
Restore rechecks the selected token and current document, then uses normal Open,
including its unsaved-work confirmation, byte validation and fresh empty journal.
Version 3 checkpoints also retain the project's files with their paths (libraries, and the files
images and fonts name, the image tool's acquisitions included) and the layout profile. Source has
priority: oversized or unavailable files/profile produce an explicitly source-only checkpoint,
not truncated files. A file of a book opened within its book also keeps `book` (`{main, path}`:
its main file's project path, one of the kept files, and its own; the host's snapshot names it
after operation 91, null otherwise), so a complete Restore opens it within its book again with
`book` and `bookPath`; a record without one restores as before. After a page reload the
session's snapshot still names its book, so Dependencies offers **Back to book** from it. Versions 1 and 2 are read as source only. File reads use the session
operation owner at an exact current source revision, without adopting a publication, and are
read again whenever `files_generation` changes; repeated source checkpoints at one generation
share them. Document replacement and persistence re-enable invalidate asynchronous
completions.

Restore verifies all stored hashes and compares the exact profile with the current
host. Complete matching records open the source with every file at its path as one Open
(operation 86): a file the session refuses refuses the Restore, names the file and keeps the
current document, then offers to restore the exact source alone. Other valid records
require explicit source-only confirmation; exact source download remains available.
Fonts resolve through the profile-matching host's pinned licensed assets, not browser
storage or system substitution. Cold offline application loading is not promised.
Trust, file handles, saved/export state and inspection authority are not restored.
Corrupt/incompatible records remain visible, with Restore disabled and bounded raw
byte download or explicit Discard available. Filenames are text, never markup.

Operation 36 edits one named declaration's composition override. Its 88-byte
payload is the 64-byte style ID followed by field, inherit and value u64 words.
Field IDs and integer units match the existing composition vocabulary; container
and profile-only fields are not setters. Reset requires value zero. Only the local
supplier changes; all source bytes outside its binding and owned separator remain
exact. Source-only editing needs no visual token or evaluation consent. The normal
rendering resolver validates inherited combinations separately. The current wire rejects old
assets; source profile1 and inspection packet12/ABI14 remain unchanged.

Operation 37 moves pages through a complete unique permutation of current page IDs.
Count is 1–32; payload is exactly count × 64 bytes of canonical fixed IDs, with
no story ID or extra data. Missing, duplicate, foreign and stale identities refuse.
Each changed destination replaces only its original complete page record with exact
source bytes staged from the selected record. Gap comments/separators stay in place;
record-internal comments move with their page. The one shared transaction preserves
frame page IDs, thread links and story Content, with exact Undo/Redo, no-op and receipt
replay. Rendering remaps page indices in a fresh publication; old readers cannot edit
using a reordered index. The asset builder records the generated worker version.

Operations 56–59 use the same contract. Operation56 sets/resets a local
paragraph composition field: ten current native target words, then field/inherit/value
(104 bytes, count zero). Operation57 observes effective selected-paragraph settings
with the 80-byte native target and no sequence/count. Operation58 observes a named
style with one 64-byte ID and no sequence/count. Responses use the composition
fields plus paragraph count, mixed-value/supplier masks, style index+1 (zero none),
style-mixed flag and 16 supplying-scope values (engine0/document1/story2/paragraph3/local4).
Origins reveal exact source suppliers; no query grants mutation permission.

Operation59 creates an editable named style from a starter recipe: 64-byte new style
ID and one recipe word (0 Book body, 1 Narrow column, 2 Display heading), 72 bytes,
count zero. The native owner writes ordinary explicit declaration values, refuses
existing names, preserves unrelated bytes and commits through the shared journal.
No preset identity or hidden style model is stored. Native reset removes the local
field instead of copying an inherited value. Local paragraph mutations currently
require one nonempty paragraph; mixed selections remain read-only observations.

For the new scoped queries, `composition.specified` names fields explicitly supplied
by the requested edit scope: the selected paragraph's local record or the selected
named declaration. Effective values and revealable origins can still come from
ancestors. The document-default query retains its document-local mask. This lets
editors distinguish inherited base-style values from local declaration values
without parsing source or granting mutation authority.
