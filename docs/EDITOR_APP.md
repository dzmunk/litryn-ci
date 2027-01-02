# Litryn Editor

The editor is one session over one Source and one reversible journal, shown as pages and,
optionally, as source text. This document owns the session's commit boundary, the application
protocol, browser input, history and scheduling, files and serving, the browser app's structure and
its controls. [EDITING](EDITING.md) owns edit authority, the planners and source-safe spelling;
[PUBLISHING](PUBLISHING.md) the document model, what each authoring action writes ([source
ownership](PUBLISHING.md#source-ownership-and-editing),
[assistance](PUBLISHING.md#source-authoring-assistance)) and [publication
transfer](PUBLISHING.md#update-transport); [OUTPUT](OUTPUT.md) the inspection packet and its reader;
[EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) the budgets. Editing and proof output compose with the
document's authored paragraph or line composer; composition settings are source-owned, and no
operation chooses a layout purpose.

## Ownership and commit boundary

One private coordinator owns one `litryn_live_session`, hence one Source; source edits, visual
plans, formatting and history replay converge at its checked byte-batch commit. History and the next
source projection are prepared before the batch applies, so publishing them cannot fail; a frontend
or render failure never undoes commitment. The projection and history helpers take caller allocators
and depend on no font, evaluator, browser or filesystem; history keeps owned forward and inverse
edits, never owners, syntax handles or geometry.

**Outcomes.** Errors distinguish malformed, stale, revoked or busy, unsupported, limit and
committed-but-not-renderable. An exact retained duplicate returns its previous acknowledgement; a
changed payload under an old identity refuses; an evicted sequence below the high-water mark refuses
and requires status resynchronization. A timeout never implies no commit; no refused intention is
replayed or queued.

**Document replacement.** New, Open and Restore carry the current revision and next sequence. The
worker stages the whole candidate and reserves the old session's lifecycle acknowledgement before
destroying it; a refused candidate consumes its identity and keeps the old source and history. One
owned request frame keeps the latest lifecycle result for exact replay across the switch; different
bytes under that identity and older evicted document IDs refuse. The host keeps only a bounded
fingerprint and routing receipt. A new document resets trust.

**Writer lease.** A page instance and writer token jointly own the loopback writer lease, so a
second tab, even with copied `sessionStorage` tokens, cannot edit silently; explicit takeover
revokes the previous page; pagehide releases only that page's lease. Reload reconnects to the
running host with source and history and a fresh native publication, never the disk file or old stop
IDs. A page asks for that publication, as for every other, in sections (JSON `sections`) of the
pages it looks at, its first page until it shows one; a client that asks for none gets the whole
page. Disconnection keeps acknowledged bytes and the unacknowledged draft apart.

**Feedback.** Typography activation refuses during a visual continuation or preedit, then passes the
source barrier and revision check with the value captured before it; stale native settings there
refuse without dispatch. Each form and panel action owns one result, cleared by its next attempt,
replaced by a refusal, left clear by success; queries, publication changes and reopening a panel
never erase it. Document replacement clears it, and an old document's completion publishes nothing.
Query completion is not acknowledgement.

## Source projection and visual authority

### Source projection

Source wraps a long line over rows at the pane's width. Its line number stays on the first row.
The next rows follow the line's indentation up to 24 columns, stopping at a tab stop when the
indentation includes a tab. View → **Wrap Lines in Source** changes that workspace's preference.
The browser remembers it. The choice changes only CodeMirror's display, leaving the selection,
source bytes and history alone (`ui/source/wrapping.ts`).

The projection (`src/source_projection.c`) admits any bytes. Each maximal run of bytes that are not
well-formed UTF-8, and each NUL, is an atom: one UTF-16 unit shown as U+FFFD, no position inside it,
its place in an ordered table of eight bytes an atom (its bytes stay in the source; its unit comes
from the boundary map), so a mostly binary file opens within the projection's storage; a genuine
U+FFFD is ordinary text, and patches compare atoms by their source bytes. Insertions are well-formed
UTF-8 without CR or NUL, so they never make one. The editor opens any file. A response carries the
projection's atoms after the projection, `atom_count` records of three words (its unit, its first
byte and its length), and Source draws each as a box of its bytes in hexadecimal
(`core/source_atoms.ts`, at most four spelled and how many more): its accessible label reads
"invalid byte E9", its tooltip says the file keeps the bytes exactly, and it is one caret stop that
Backspace or Delete takes whole. A run of other control characters that are not text, units of the
projection that draw nothing, is drawn so too. Until the next response gives them again, the atoms
are carried through the edits made since, an atom an edit replaced gone. A UTF-16 position becomes a
byte of the page's source ranges with each atom counting its own bytes. An initial BOM is kept and
hidden from selection; CRLF, CR and LF display as LF; UTF-16 positions map only at whole scalars and
line endings; an inserted LF uses the first original line ending (LF if none). The projection is a
revision-bound presentation, built and indexed in O(N) with no source cap
([DEVELOPMENT](DEVELOPMENT.md#no-artificial-limits)) and mapped by binary search over runs, each a
stretch of one byte width and one UTF-16 width (a paragraph of Chinese is one run, a position inside
it arithmetic), each holding its first boundary's text byte. An edit's projection is derived from
the last one (`litryn_source_projection_derive`): the bytes from the boundary before the change that
follows a one-byte scalar to the next such after it are scanned again. Runs after it move once a run
starts where it did, as do the atoms after it. The patch compares the texts from that span outward.
The whole paragraph control and publication reuse off build it whole. Verify also builds an
independently owned copy and compares both results.

When no CR or atom needs conversion, the text reads the immutable session snapshot after any BOM.
The projection is destroyed before those bytes are released. Otherwise it owns normalized text
and copies the preserved prefix and suffix. Both forms charge the same logical text against the
storage limit. Derivation updates the CR count over the rescanned span, checking old bytes only
when the old snapshot had a CR. Open work includes copying the session's bytes on each edit,
copying normalized text and moving each run and atom after the edit (plain ASCII is one run).
Staging may stream a batch into temporary bytes but never creates another
committed Source. The receipt carries one scalar-safe changed interval (`patch_from`, `patch_to`,
`patch_inserted`, `patch_visits`), computed before commit within the reserved projection and applied
to the CodeMirror view; full snapshots serve document changes and resynchronization.

### Visual authority and reader

DIRECT_STORY authority covers supported Text, Paragraph and blank owners in a declared story's own
Content and an empty story's transient caret line; FORWARD_INPUT identifies a real, current, unique
supplied Content ([EDITING](EDITING.md#forwarded-editing)). Generic invocation, generated, repeated,
mixed and unsupported owners acquire none; mutation revalidates ownership and the whole footprint in
C; the packet carries no source positions, plans or handles
([OUTPUT](OUTPUT.md#read-only-wasm-and-transport)). The embedded HTML snapshot is version 8, for a
complete publication, an update and a selected story alike ([Update
transport](PUBLISHING.md#update-transport)); other versions are rejected before a reader exists. The
asset manifest is version 13, pinning `base64-v1` packets, `owned-shell-v1` presentation and
`current-metadata-v1` paint reuse; its `workerProtocol` must equal the wire version or startup
refuses; worker and app hashes bind serializer and shell. Detached inspection has no
document-settings authority.

### Exact source reveal

13 `reveal_source` maps a current native selection to projected source positions, or a projected
selection to an exact native location; 14 `reveal_component` maps an inspected component to its
generating invocation, never a union of glyph origins or an editing grant. Each end is found in the
native source-stop capture without allocating, evaluating or rebuilding, by halving: the display's
held text names its logical position, its flow's lines the page and line, and that line's
cells alone its stop. For a unique empty paragraph marker the text names the paragraph
directly, so the lookup checks its page even when every line in the story is blank. Other
structural positions such as gaps use the pages from the nearest placed position before
them to the one after them (the last page when that one is overset), or the first page
when neither is present. A story that ran a script keeps its own text and
composition lines for this lookup, even when its page records cannot be shared. The whole
control without plan stores reads every stop, as does verification alongside the lookup.
A stopped control needs the index too, since pending pages have no stops. It needs unique exact endpoints and an admitted range; affinity ties, syntax-only locations
and missing geometry refuse, with no nearest caret. A place on a page left
[pending](PUBLISHING.md#pending-pages) refuses with `reveal_page` one more than that page, which the
editor requests with the pages its scroll can expose (JSON `ask`, [Pending pages](PUBLISHING.md#pending-pages)) before it reveals again. `has_selection` marks `selection_from` and `selection_to`, and `history_object` an
Undo or Redo of an object's step ("Undo and Redo of an object"); `reveal_epoch` to
`reveal_focus` carry the native location (zero `reveal_epoch`: none). Only the Source pane receives
source coordinates. Undo and Redo return the affected interval as a reveal fallback.

## Protocol

[`protocol/editor_app.json`](../protocol/editor_app.json) owns the operation IDs, word positions,
record sizes, limits, composition field order and format flags, and through them the wire version:
the first 32 bits of the SHA-256 of the file's canonical JSON (sorted keys, no spaces), which
`tools/editor_protocol.py` writes into the generated C and Node constants and its `--check`
verifies. Nobody numbers a version by hand, so branches changing the wire in parallel each get
their own and a merge of both gets a third. A change to a payload's layout that the file does not
otherwise show runs `tools/editor_protocol.py --new-payload-layouts`, which gives the file's
`payloadLayouts` token a fresh random value; a merge conflict on that token or on the generated
constants is resolved by running it again. Every request and response carries the version in its
first word, and the worker, the host's reader and the asset manifest each refuse any other. Its
`carriers` name the response fields only some operations carry (a section's length, a refused
file, a paragraph's scopes): each run of fields, the operations that carry it, answered or refused,
and whether an answered one always does. The worker's encoder (`litryn_app_field_carried`) and the
host's reader (`CARRIERS`) both take them from the generated constants, so neither keeps a list of
its own; any other field may be in any operation's response. The same generator reads the names a response or a
publishing record gives by number from their owners (the engine's refusal, outcome, kind, fit and
blend enumerations, its property registry, the file's composition fields) into the constants and
a type declaration (`protocol_constants.d.mts`) the page reads, so neither keeps a copy and
`--check` fails when an owner changes until they are regenerated. Payload layouts are
the worker's decoder's (`app/editor_worker.c`, `app/editor_request.c`) and the host's encoder's
(`apps/editor/host/session.mjs`); `apps/editor/host/protocol.mjs` decodes bodies,
`apps/editor/src/protocol.ts` validates browser types and authority fields, and
`tests/editor_wire.mjs` holds independent literal-offset fixtures.

Each body follows a four-byte big-endian length. A request header is seventeen big-endian u64 words
(136 bytes), a response header 255 (2,040 bytes). The request header's last eight words say where
the page looks and what it is about to look at. The first two are the preview's viewport's first
page and its last plus one, 0 when not stated. The page measures them once a frame after a scroll, a
resize, a change of scale or an installation (`litrynViewport`; a document not shown yet opens at
its first page, so `[0, 1]`, as does a tab that shows none yet), every request carries them (JSON
`looks.viewport`, `[first, end]`; the host keeps the writer's last ones for the worker requests that
follow). The next two are the pages the request asks for before the page shows them, its first and
its last plus one (JSON `ask`), which the sections it renders make exact besides the viewport's
([Pending pages](PUBLISHING.md#pending-pages)); the host carries them to the worker requests serving
that request alone. Then come the pages the Pages list shows, its first and its last plus one (JSON
`looks.list`), and the pages the selection starts and ends on, counted from one, 0 for none (JSON
`looks.ends`); every request carries both, and with the viewport they say which pages [stay
exact](PUBLISHING.md#the-pages-kept). All eight are outside every replay identity. Every request
names a closed operation and a document capability; a mutation also needs the writer lease, an
increasing sequence, an operation identity and the expected revision (decimal strings in JSON). Its
replay identity includes `typing` ([Typing and Undo](#typing-and-undo)) and `source_format`
(`sourceFormat`: 0 readable, 1 compact, admitted only for the operations the protocol's `formatted`
lists: frame and page creation and fitting, graphic and image edits, page tree actions, style
presets, paginate and paragraph fields, table commands, placed uses and paragraph kinds; the page
asks it of every change and the host passes it on to those alone). It includes `given` too, how the
lengths a change carries came: 0 exact, as typed or worked out; 1 dragged; 2 by a key; 3 moved at
least so far (`LITRYN_FORM_EXACT` and those after it, [lengths
written](PUBLISHING.md#source-ownership-and-editing)). Only the operations the protocol's `pointed`
lists carry another than 0: `frame_geometry`, `frame_create`, `graphic_edit`, `image_edit`,
`free_move` and the page tree's translate, copy and crop. A gesture's lengths are in 1/65536 inch
(`limits.steps`), finer than the step of any unit. Payloads and counts are checked before
allocation; no operation takes a filesystem path, font URL, JavaScript or native method name. The
host serves one request at a time: one made while another is served waits and is served after, in
the order made, never refused for it; a command's exchange is one turn, its render and update served
before the next request (`serve`). A request whose page has gone (its connection closed) before its
turn is dropped then, never served. The page's session sends one at a time too: a query, an Open or
a reveal made while a request is in flight waits its turn. A read of a revision that an edit
replaced while it waited is refused in the page, never sent.

### Problems

A problem travels as its code alone, its text that of
[`protocol/problems.txt`](../protocol/problems.txt), the problems section of the one catalogue whose
other section is the editor's [messages](#messages); `tools/catalogue.py --check` keeps
`src/problem_text.c`, `apps/editor/src/problem_text.ts` and `apps/editor/src/problem_kept.ts` current
with every code covered.

A session has one list of its document's problems (`litryn_live_problems`), which every reply,
Preflight and each export read: all there are, each once, in the order of their places in the
source, one of an included file at the `\include` leading there, and the warnings after the others.
What the syntax and the lowering find follows each edit at once. What setting the pages finds is
theirs: between an edit and the pages of its revision it stays listed, moved with the edit, and goes
with the bytes it is about; the pages then tell their own. A revision that is refused lists what
refuses it among what is written wrong.

A reply tells what changed in that list since the reply before it (`app/problems_told.h`), so a
letter among thousands of problems carries what it carries among none. The worker, its host and the
page each keep the list and move it with what the reply [replaces in the source](#source-replacements):
a problem that ends before the replaced range stays, one that begins behind it moves, by its bytes
and by its UTF-16 units each with their own range, and one the replacement cuts goes. The reply's
changes are then made in it in order: so many more that stay, so many that go, so many that come. A
response whose source is whole tells the whole list, as does the first one after memory ran out in
telling it. The host (`apps/editor/host/problem_list.mjs`) numbers each list it sends; the page
names the one it holds with its source and is sent the changes since, or the whole list where the
host has not both ([PUBLISHING](PUBLISHING.md#update-transport)). `litryn.document_problems` holds
one who reads the changes, some replies lost and some allocations failing, to one who is told
everything, `tests/editor_protocol.mjs` two workers' hosts, both over random edits.

What a reply says of a problem is what places it: its code, its bytes, the UTF-16 range that shows
them and, where no text stands in its place, the page's box that marks it. What else there is to say
of one is asked as it is shown (129 `language`, `litryn/problems` with `problems`, each `code` and
`at`, its first byte; answered in their order, null for one that is listed no more):

- `note`, what `litryn compile` says after the problem's text (`litryn_editor_session_problem_note`):
  for a call in error, why, a Lua message whole; for a value its option refuses, what the option
  takes, from its value matrix row; for an option its command does not take, the commands that do;
- `command`, where the command it is about begins, absent in text no command holds;
- `stands`, what the pages show in its place (`STAND_INS`): a class of
  [LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins), `text` for any command in text that stands as
  it is written, whatever is wrong with it; none for a warning, for what is left out of a text that
  holds none of it, and while no page shows the revision.

### Names

An id, name or `#N` key travels as a _name_: its byte length as a big-endian u64, then its bytes,
none NUL, zero-padded to a multiple of eight, with no length bound, in the order each operation
lists (23's story id alone fills its payload after one word). A name running past the payload,
holding a NUL, nonzero padding or empty where one is needed is malformed; one the worker cannot hold
fails as the allocation fails, changing nothing. IDs are names, not capabilities. A rename refuses a
name the language would refuse at the declaration, such as a `\let` colour named like a built-in
colour ([LANGUAGE "Names"](LANGUAGE.md#names)).

### Source replacements

Every response carries the source and its projection. After 100 `source_replacements` the worker
sends each as a replacement of the last response's (only the bytes between their shared start and
end, kept projection parts ending on character boundaries), or whole when it holds no copy of the
last. The host (`ProtocolWorker`) keeps both as pieces (`apps/editor/host/source_pieces.mjs`), so a
keystroke allocates only what changed, and refuses a replacement without a base, kept parts beyond
it or a projection of another length; responses arrive in order. Atoms likewise: the response keeps
`atoms_kept_start` of the last one's atoms at the start and `atoms_kept_end` at the end, each of
those moved by the change in units and bytes, and carries the records between; the host and the
page refuse kept atoms beyond the last ones and atoms out of order or outside the source and its
projection. [Problems](#problems) follow the same replacement. `LITRYN_SOURCE_DELTA=off` on the
native host is the whole-response control (`tests/test_editor_response.c`). JSON replies may carry
the source likewise ([PUBLISHING](PUBLISHING.md#update-transport)), rebuilt exactly before anything
reads them.

### Response payloads

A response holds the source, its projection, paint, diagnostics (a message whole, within the 100,000
bytes the preview allows a Lua message) and the sections its operation returns. The
language name is the document's tag, of any length, and line diagnostics at most 16. Of its
`problem_count` [problems](#problems) it tells `problem_changes`, three words each (how many more
stay, how many go, how many come), then the `problems_added` that come: each its code, its first
byte and length, its UTF-16 range and, where the page marks it with no text standing in, its page,
frame and box. Other sections are bounded only by the frame's length, checked without wrapping; the
body equals the header plus their sizes, and operation and status agree with each section returned.

| Word                                       | Meaning                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| ------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `files_generation`                         | Changes whenever project files change.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `flow_outcome`                             | 0 ready; 1 limit (more pages than a 32-bit page number counts); with `flow_failed` (UINT64_MAX when ready), `flow_passes`, `flow_unplaced`. A refused evaluation reports INVALID_ARGUMENT or LIMIT with the outcome.                                                                                                                                                                                                                                                                                                                                                                                        |
| `edit_refusal`                             | Why a visual edit was refused (EDITING "Planners and admission"): 1 `cell-boundary`, a range from a table's cell to text outside the table whose cells the general edit does not clear (part of a block in a cell); 2 `profile`, 3 `source`, the planner's refusal; 4 `caption`, Enter that would put a paragraph between a caption and its picture or table; 5 `problem`, an edit beside text holding a problem (an unfinished form, an error), which Source mends; why a table command (113) did: 6 `table-no-cell`, 7 `table-one-cell`, 8 `table-across`, 9 `table-problem`, 10 `table-number`, 11 `table-columns`, 12 `table-last-row`, 13 `table-last-column`; why Body Text (119) did, 14 `heading-named`; a link's command (111), 15 `link-none`, 16 `link-target`, 17 `link-place`, 18 `link-comment`; an insert (110), 19 `insert-place`, 20 `insert-source`; and a level command (109), 21 `heading-none`, 22 `heading-top`, 23 `heading-bottom`, 24 `level-none`, 25 `level-outermost`, 26 `level-first`, 27 `level-deep`, 28 `element-none` for an element style (107). Zero with an error status is the general edit's check failing, an internal error (EDITING "The general edit"). The selection words hold the source range Source then selects (a caret's byte for a caret). |
| `tree_refusal`                             | A page tree or image reason, in `litryn_publishing_tree_refusal` order, named as `apps/editor/host/protocol.mjs` names it.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| `refused_file`                             | One more than the index of the file an Open with files refused.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| `written_object_start`                     | The object in text a committed command wrote (a free object moved or resized, one whose options or anchor were set, one carried by a drop, a shape drawn or a picture placed on a paginate's page): one more than the UTF-16 offset its call starts at in the projection of the response's revision, as `text-objects` lists it (`source`); zero for none. |
| `provisional`                              | 1 while what was last done is a setting that waits for its text (EDITING "Settings before any text"): the client then says where the caret goes, by 128.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| `clipboard_source`; `paste_reason`, `paste_from`, `paste_to` | What the last bytes of 30 are; why a paste's source was not taken (its low 8 bits a [reason](EDITING.md#copied-source), a problem's code above them) and the bytes of the source that say so. |
| `refusal_problem`                          | The problem a change was refused with (such as 3325, 3326, 3260 and 3196 below), or a file's when read (`litryn_live_file_problem`: 3064, 3092, 3093, 3215 to 3223, 3028, 3250).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `cpu_us_0` to `cpu_us_9`, `command_cpu_us` | Host CPU microseconds per phase and for the source command (zero may mean unavailable); core layout reads no clock.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |

### Replies

The host answers the page in JSON (`apps/editor/host/session.mjs`), `protocols.app` 8, each reply
naming the `document` and `revision` it describes. The lease's reply and `GET state` hold the
session's whole state: source and projection, history, trust, the publication and the render's
usage, and what is fixed for the host's life: the release's `policies`, and the portable
`projectProfile` (base64) or `projectError`, why there is none. The page keeps that fixed part as
each lease gives it (`session.host`, checked by `replies.ts` `hostFixed`): after a reconnection, or
another lease, the diagnostics, the release's packs and an Open of a project read that lease's. A
command's reply (a command, a render, an Open or New, a rename, a library supplied, the embedding
licences) carries the state without the fixed part. A query's answer carries only what it describes,
its status and its own fields (`replies.ts` `Answers`, each checked by `parseAnswer`):
`format-state` the state of each wrapper it asks about, in the order asked and each with its own
status, so one refused leaves the others answered, `reveal` the target and the selection after,
`publishing-state` the publishing graph (below), the settings readings a composition
(`paragraph-settings` besides, when asked, the settings of the story its selection stands in, with
their own status), `layout-facts`, `preflight` and `proof-export` their publication with the facts,
report or bytes, `recovery-files` the files and their generation, `project-snapshot` the project's
bytes and warnings, and so on. A reader drops an answer for a document or revision no longer
current, as it drops any reply overtaken. The transport asks with `ask`: in its turn behind what was
sent before, naming no source (`X-Litryn-Source`), and failing as a posted request fails, a lost
lease, a stopped worker, a timeout or a refusal ending in the same place with the same reconnection;
a query is never replayed, since it changes nothing. Recovery records keep the profile of the lease
they were saved under ([Local recovery](#local-recovery)).

**Reading the publishing graph.** An edit changes little of the graph: typed text only the places in
the source. The host keeps the graph it read last with its bytes, and a table whose bytes are the
same, every table's count alike, is not read again (`host/publishing.mjs`). A page that names the
read it holds (`held`, the `read` of its last answer) is sent the tables that changed and the names
of the others (`same`, `host/graph_reads.mjs`), which it keeps as the very arrays it has
(`core/graph_tables.ts`). A panel made of some tables so sees at once that none of them changed: the
Pages list looks at no row then (`sameRows` in `ui/pages/page_list.ts`).

**What a page reads of an edit's publication.** The units the edit left are the very objects the last
publication had, frozen (`section_units.ts`). What was read of them stands: a text's rows
(`app/native_same_ends.js` finds the ones that stand at both ends of the list), a page of paint,
and a page's drawing, whose size the zoom follows (`pageSizes`). So a page is scaled again only when
its size, its section's attributes or the zoom changes.

### Operations

Every source-changing operation is one replayed, journaled command: one checked source edit and one
Undo step, identical replay exact, a changed-payload duplicate refused, a no-op keeping redo, a
refusal changing nothing, commitment independent of rendering. Malformed payloads refuse before
receipt admission; none grants caret, pointer or execution authority. Values are spelled as source
spells them, lengths as [PUBLISHING](PUBLISHING.md#source-ownership-and-editing) writes them; a
comment inside a span an edit would change refuses. JSON intentions name fields
(`auto-hyphen-penalty`), never numbers. A host route is named where it differs from the operation.

| Session and text                                                       |                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| ---------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1 `open`; 2 `source_edit`; 3 `visual_edit`                             | Validated bytes with an explicit discard and trust decision; ordered UTF-16 changes against a projection, then optionally the Source pane's caret or selection before and after them (anchor and head of each, 32 bytes; [Undo and Redo](EDITING.md#undo-and-redo)); a plan against the current publication's opaque stops, committed with exact relocation. In inserted text a line feed is a line break and U+2029 a [paragraph break](EDITING.md#pasted-text). It takes the [formats chosen](#formats-at-a-caret) at its caret: bits 8–15 of the action word count their records, which stand before the text, each 56 bytes and its value's (a kind: mark, text property, one bound to an expression, text style, or, as the first alone, what an edit left there; five words, a mark's wrapper and state, the property as 35 takes it or the revision that edit made; the value's length). Bits 24–31 offer up to 255 [additional inputs](#typing-and-undo). For actions 0 and 4 each adds a cumulative byte offset in the text, and for action 4 a second in the source. These pairs or words stand before the ordinary payload. The reply names how many it took in `repeated`, and in `formats_kept` whether the edit [left its caret formats](EDITING.md#formats-an-edit-leaves). Action 4 pastes [copied source](EDITING.md#copied-source): the plain text's length in a word, the text, then the source. |
| 4 `undo`, 5 `redo`; 11 `export_snapshot`, 12 `mark_snapshot`           | [History and checkpoints](#history-and-checkpoints).                                                                                                                                                                                                                                                                                                                                                                                                 |
| 6 `prepare`, 19 `prepare_sections`, 101 `complete`; 23 `prepare_story` | A publication ([PUBLISHING](PUBLISHING.md#update-transport)), 101 the shown one's [pending pages](PUBLISHING.md#pending-pages) near where the page looks made exact (route `render` with `complete`); one selected story's, changing publication authority only (an unknown one fails with no fallback; the host keeps the choice until replacement).                                                            |
| 7 `status`; 8 `trust`; 9 `format_state`, 10 `set_format`               | Status; evaluation trust; [format](#gestures-and-commitment) of a selection; 57 reads a caret's.                                                                                                                                                                                                                                                                                                                            |
| 13, 14; 24 `publishing_state`; 100                                     | [Reveal](#exact-source-reveal); the [graph](#publishing-graph); [replacements](#source-replacements).                                                                                                                                                                                                                                                                                                                                                |
| 125 `find`                                                             | [Find](#find): each match's UTF-16 from and to (16 bytes, in order, at most 10,000); JSON of each counted match's index, pending page and stops.                                                                                                                                                                                                                                                                                                     |
| 30 `extract_text`                                                      | A current selection's semantic UTF-8 (LF for a line break, U+2029 for a paragraph's or a listing line's end) under editing's range proof, objects and maths passed over, then its [copied source](EDITING.md#copied-source), the last `clipboard_source` bytes; cross-story, generated and stale selections refuse.                                                                                                                                                                                                                                                                                        |
| 70 `outline`                                                           | Headings, figures, references and every reference target in logical order, as JSON. A figure without a visual carries `pictureless: true` and shows **No picture** in Outline. Only figures with pictures count toward the painted figure index. It needs no trust and evaluates nothing.                                                                                                                                                                                                                                                                                                                         |
| 129 `language`                                                         | What `litryn lsp` answers about an open file ([Language server](PUBLISHING_SDK.md#language-server)), here about the session's text at this revision: the payload is a method of the Language Server Protocol and its parameters as JSON, `{"method": …, "params": …}`, the answer that method's result. A place is a UTF-16 offset of the projection, given as a character of line 0; a method whose answer is in lines refuses. It needs no trust and reads the revision's one graph.                                                                                                                            |
| 71 `label_rename`; 72 `figure_set`; 73 `explain`                       | A label with its references; a figure's width, height, alternative text, id, `anchor`, `align` or `span`, its value as spelled or none, written as one of [an object in text](#objects-in-text) is; [layout explanations](TEXT_COMPOSITION.md#layout-explanations).                                                                                                                                                                                  |
| 130 `inspection` | As JSON, what the sections of the publication shown leave out of its snapshot, its source and its texts with their calls and mappings ([Update transport](PUBLISHING.md#update-transport)); its 8-byte payload names that publication, and any other refuses (route `artifact/D/G/inspection.json`, beside that publication's `update.bin`: 204 once another is shown). |
| 113 `table_edit` | A table command ([Tables from the page](#tables-from-the-page)) on the table a format's selection stands in: that selection as 3 sends it, its wrapper and state zero, then the operation in `litryn_table_operation` order (`TABLE_OPERATIONS`): merge, a row above or below, a column before or after, rows or columns out, the header row, the next or previous cell, the table out, the cells' text upright or turned to the left, upside down or to the right. `next` and `previous` name the text to select and write nothing, but for a row past the last cell; in no table they name none. The selection words hold what is selected after it; `edit_refusal`, or `refusal_problem` the problem it would have, why it was refused (route `command`, `table-edit`). |
| 106 `reference` | [References at the caret](EDITING.md#references-at-the-caret). The format selection as 113 sends it, two UTF-16 offsets and the index in `REFERENCE_SHOWS`, then one name. Both offsets zero name an existing id. Otherwise they delimit the exact call and the name suggests its first id. Route `command`, `reference`. |
| 107 `element_style` | [An element's own style](EDITING.md#an-elements-own-style) at a format selection as 113 sends it, followed by one style name. An empty name removes `style:`. |
| 109 `paragraph_level` | Items of lists and headings one level in or out ([Levels](EDITING.md#levels)) at a format's selection as 113 sends it, then in bits 0–7 what it acts on in `litryn_live_level_of` order (`LEVELS_OF`: either, items, headings) and in bit 8 whether a level in. The selection words hold what is selected after it, none where items alone were asked for and it stands in none; `edit_refusal` why it was refused (route `command`, `paragraph-level`). |
| 111 `link_edit` | The links of a format's selection ([Links](EDITING.md#links)): that selection as 113 sends it, then 1 to take them away, or 0 and from byte 128 on the target they take, an id or an address in UTF-8. The selection words hold what is selected after it; `edit_refusal` why it was refused (route `command`, `link-edit`). |
| 110 `insert` | [Blocks at the caret](EDITING.md#blocks-at-the-caret). A format selection as 113 sends it, followed by the place in `litryn_live_insert_place` order (`INSERT_PLACES`). From byte 128, UTF-8 source. For Code, UTF-8 literal text at a caret or zero bytes over a selection. The reply gives the new selection or the refusal (`edit_refusal`, `refusal_problem`). Route `command`, `insert`. |

| Document                                          |                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| ------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 82 `document_identity`                            | Into `\document`: title, author, description, keywords (an emptied one removes its option), `cmyk-profile` (a project `.icc` or `.icm`), `baseline-grid`, `baseline-grid-start`, `paper` or `slug`, of any length; or one language's `hyphenate-exceptions:` (any length; empty removes it; a list the graph refuses is 3260).                                                                                                                                                                                                                                                                                                                                   |
| 83 `page_numbering`; 84 `counter_style`           | `numbering:` or `start:` on a page or paginate; `numbering:`, `reset-at:`, `label-style:` or a note's `mark-style:` in an element kind's `for:` style; a value the kind's elements take already (a more general `for:` style's, else unnumbered headings and equations, arabic for the rest) writes nothing and removes the style's own.                                                                                                                                                                                                                                                                                                                         |
| 87 `non_printing`; 81 `font_add`                  | `non-printing: [...]` from layer indices, a word each, bottom first from 0, each once, however many ([layers](PUBLISHING.md#layers)); one `\font` per face of held font files, in one edit, from what each file says: its typographic family (name ID 16, else 1), `font-weight:` its `usWeightClass` unless 400 or covered by a `wght` axis, `font-width:` its `usWidthClass` unless 100% or covered by a `wdth` axis, and `italic: true` when its `fsSelection` marks it italic or oblique (with no OS/2 table, its `macStyle` italic); a collection's file copied once and each face declared with its `index:`.                                              |
| 79 `value_set`; 80 `value_fix`; 112 `value_given` | A `\let` value for every reader; up to 16 expressions replaced by their values ([relationships](PUBLISHING.md#relationships)); for any number of value starts, each expression's fixed value and range, or null (route `value-given`).                                                                                                                                                                                                                                                                                                                                                                                                                           |
| 108 `embedding_licensed`                          | Replaces the SHA-256 list of font files whose restricted faces the person may embed: the person's decision through the host, as trust is, never the document's ([LANGUAGE](LANGUAGE.md#fonts)), kept in this browser apart from source, projects and recovery (`apps/editor/src/state/embedding_licences.ts`) and sent at every connection (route `embedding-licensed`); the export refusal's **I have a licence that allows embedding FILE…** states what the person asserts and adds the file after confirmation, and Dependencies, which shows each font file's permission, lists it as "Restricted — embedding licensed on this computer" with **Withdraw**. |

#### Lifecycle and project files

**86 `open_with_files`** opens a source with the project's library, image (PNG, JPEG, TIFF, PDF,
SVG) and font files as one lifecycle transaction under Open's rules, each path of 1 byte or more
named once with exact bytes. Framing, paths and the storage quota are checked before allocation,
each file is supplied as by 74, and only a session admitting every file replaces the current one. A
refusal (a path named twice, an image path holding no image (3064), the quota, memory) consumes only
the sequence and sets `refused_file` and `refusal_problem`; an image its decoder refuses is held
with its problem ([PUBLISHING](PUBLISHING.md#immutable-image-paint)). The `open` route sends 86 when
its body carries `libraries` or `assets` (project Open, examples, starters, Restore, the SDK's
`openProject`), else 1.

**Project files** ([libraries](LANGUAGE.md#project-local-libraries), images, fonts, included files)
live beside the source with no revision and never enter the journal. A font file (`.ttf`, `.otf`,
`.ttc`, `.otc`) is read when it arrives: one holding no usable face (3028, 3250) is held at Open
with its problem, each face naming it standing in, and refuses when supplied, naming the file, the
current document unchanged. 74 `library_supply` (identical bytes change nothing), 75 `library_state`
and 76 `library_get` run nothing and need no trust. 75's 8-byte payload states 1 for what the
publication's pages draw of each file besides (a picture's uses and lowest resolution, a font's
instances), as the Files window asks. Library-state's `luaFiles` spans the whole book, so one trust
covers it; its `includes` gives each included file's state (`ready`, `missing`, `invalid-path` or
`refused`, with `chain` for a cycle), and `unresolved` lists once each file named but not held
(`missing`) or differing from its pin (`pin-differs`), a missing included file among them, with what
names each and Supply file… or Replace from file… in Dependencies; `releaseDiffers` names each
carried family of another release.

**Books.** 91 `book_context` (the main file's project path, then this file's) makes the document
that file of its book once (the same paths change nothing, others refuse), with no Source, history
or Lua change; the session then composes the whole book with its own bytes in place, recomposing
whenever an included file is supplied, and edits as below
([books](LANGUAGE.md#books-included-files)). Locations in another file stand at its `\include` (with
`sourceFile`); mappings of included text carry no range. A command runs only when `book_admits`
(`app/editor_session.c`) lists its kind (every source-changing kind but paragraph fields and use
place, each audited to plan only this file's bytes) and its target is this file's; anything
else is tree refusal 24 (`included`). A rename reaching other files is one commit and Undo step
(`litryn_live_apply_book`), whose Undo or Redo refuses once one of those files was supplied anew.
**Open within the book** opens an included file (the host sending 91); **Back to book** reopens the
main file with every file's current bytes.

A session over the main file shows and inspects every file's pages and edits the main file's own
content from its preview as one file's is: its stories' text, formats and paragraph settings, its
settings and styles,
frames, graphics, boxes, decorations, flows, figures, shared values and their fixes, new frames on
its pages, new pages (after its own last declaration), fonts it declares, its labels, the order of
its own pages and paginates among their own places (another file's stand where its `\include` puts
them), Fit frame to text and Extend to fit on its own routes measured in the book, every page tree
action on its own nodes (a shape or image copied in its own file, a master page applied between two
of its own pages, one of its own decorations detached onto its own page), and its images placed,
moved, cropped and fitted. Another file's text has no caret there, and an edit of another file's
record refuses. An included file's session composes the whole book with its own bytes in place,
reading the main file and the other files as they were when it opened, so the main file's names,
styles and numbers apply and its pages stand in their book positions; it edits its own content, and
another file only where a rename or deletion of its own declaration reaches it. A main file that no
longer includes it refuses (3157); a problem in the main file or another file stands at its start,
naming that file. Renaming a declaration of the session's own file renames its references in the
other files too (the `\ref`s and `\link`s to a label or an object, the lines tied to an object, a
frame's entry in a story's `through:`, an artwork's uses, decorations and masks, an outline's uses, clips and frame shapes): one edit over
several files, committed together and undone in one step; another file's declaration is renamed in
that file's session. Deleting one of the session's own frames that another file's story lists
removes its entry from that `through:` list in the same edit, as in one file (a list naming it alone
is left empty, the story's text unplaced); a comment inside that list refuses the deletion. An
artwork a figure pictures, in any file, refuses to be renamed.

#### Library sessions

A writable [project library](LANGUAGE.md#project-local-libraries) is edited in its own session:
Dependencies → **Open in Source** opens its bytes with the project's files and the using document's
bytes, the host sending 91. When no file includes the path but one `\use`s it
(`litryn_library_book_compose`), the engine composes the using document with the session's bytes at
the library's path, the session's own file a detached entry contributing nothing
(`LITRYN_AUTHORED_BOOK_DETACHED`); the preview equals a cold session of the using document with
those bytes, its text another file's (`included`). Source edits, Undo and Redo are the library's own
journal, and its completion offers what the library itself declares. Each problem in the library's own
bytes is told in its Source, the first as `ownProblem` too, and the document stands without that part. **Back to document** reopens the document with the
library's current bytes, also after a reload or local recovery. A path the book neither includes nor
uses refuses as detached (3157). Elsewhere a library's style is read-only: Styles marks it "_q_
library, read-only", and Edit Style disables its fields. A style based on a library's can still
name the supplier of a character or paragraph option. The style record's character property mask
at byte 152 and its paragraph mask at byte 8 include the library's declared fields. Their byte
ranges are empty in the document. The host gives those option names as `external`, separate from
the current file's `written` spans. Edit Style gives the supplier's name in place of its source
spelling until the document overrides it. No external value can serve as an edit location.

An edit in Dependencies advances the host's `libraryGeneration`, even when the using document
keeps its revision. The editor keys the graph, style readings and settings by that generation
as well as the document and revision. It drops a late reply from an older generation. Edit
Style reads the current graph again before showing the new supplier.

#### Source completion

What Source offers at its caret, and the note on a name under the pointer, are what `litryn lsp`
answers about an open file ([Language server](PUBLISHING_SDK.md#language-server)), asked of the
session's own text with 129 `language` (`app/editor_session_language.c`): no second copy of the
text, no second reading and no trust needed. The page knows no command, option or word itself: it
narrows the answer by the letters typed since and draws it
(`apps/editor/src/ui/source/completion.ts`).

It asks after a backslash and an opening bracket; after a comma, colon, quotation mark, full stop
or slash in a paragraph that has an opening bracket before the caret; on Ctrl+Space; and for the
name under a resting pointer. A letter asks nothing. A question waits, as every query does, until
what was typed before it is answered, and is then asked for where the caret stands. Escape, a caret
gone elsewhere and a newer question drop it, a late answer is not shown, and the list closes when
the text loses the keyboard. No option is chosen until a letter is typed or the person asks for the
list or moves in it, so Enter and Tab are the text's until then. What is taken goes in as typing
does, one change of Source (`tests/editor_source_completion_browser.mjs`).

**Show Declaration** (F12, the Edit menu, or Ctrl+click on the name, Cmd on a Mac) selects in Source
the name where the document declares it, and from one of several places, as a family's faces have,
goes to the next (`apps/editor/src/commands/declaration_command.ts`). A name of another file is said
with that file, since opening it here would leave this file's Undo. An answer about a text changed
meanwhile shows nothing, and a press on what nothing declares is only a press.

#### Composition and paragraph settings

Composition fields follow `compositionFields`, the last the composer (`composition_composer`: 0
paragraph, 1 line); range parts are absolute signed values
([payloads](TEXT_COMPOSITION.md#private-app-protocol)). No recipe number crosses the wire; the
typography shortcuts write through 18 and 59.

| Operation                                                                                |                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| ---------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 15 `composition_state`; 16 `set_composition`; 17 `set_language`; 18 `composition_record` | The document style's composition and default language, read without layout or Lua; one field; the language; the whole record flat in `\document`, none removing it.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| 25 `story_composition`; 94 `story_settings`                                              | A field of a story's text (a declared story or `@@paginateN`) on a `\block` wrapping all of it, created as `\block(field: value){…}` and removed with its last option, the text kept byte for byte; a frame's own text, a repeated copy and an unknown story refuse. What its first paragraph starts from.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| 36 `style_composition`; 56 `paragraph_composition`                                       | A style's override (container and profile-only fields are not setters); a local field at a native target, a reset removing it rather than copying an inherited value.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| 57 `paragraph_settings`; 58 `style_settings` | Settings by native target, or by a source caret or range mapped as by 13; a style's: values, mixed and supplier masks, each field's supplying scope (engine, document, paragraph style, local, enclosing); 57 adds the written scopes round the paragraph, how many of them, nearest first, its start and end indents may come from (`indents`, one more where the text's style may give them: what an item or a quote adds its own to is none of its own), its `\list`, the [kinds](EDITING.md#paragraph-kinds) that every paragraph selected is and that one of them at least can be made, with the level of headings all of one, the problem a list would be where none can be one and whether only their names keep headings from being body text (`named`), the `\link` written round the caret or the words (its target, an address without its quotes), the `\table` a table command would act on and whether it has header rows (`header`) and by how many degrees the cells selected are turned (`turn`, null where they differ), null in none, and its numbered element with its own `numbering:`, `start:`, `style:` and `label-style:` and its kind's `for:` counter options, and in a caption the `label-separator:` of its `for: \caption` style; and what one paragraph resolves to where it starts (its family, weight, size, tracking and baseline shift, its spaces and indents, the start and end ones as what to write for the place it has, and its leading where a rule writes one), which Properties and the Text toolbar show muted in a field nothing round the paragraph writes. Of a selection it adds what its words show and which fields its paragraphs differ in ([Values of selected text](#values-of-selected-text)), and at a caret what text typed there will show with the formats chosen, sent after the target as 3 sends them. Mixed selections are read-only. |
| 95 `paragraph_fields`                                                                    | A paragraph's own fields at a native target, never its style, an identifying or element-only option, or a cell's `span` or paint: set one, clear all, move them into its style (composition parts merged by name) or a new `\style(name, base: its style, fields…)`, or remove the style its scope names. On one paragraph, box-on sets a black stroke only where no paint is active. Box-off writes both stroke and fill as none. A set may be a text property, paragraph field, box option, an option of its `\list` (checked by compiling; a refused value sets `tree_refusal`), numbered element or kind (as 84; a caption's `label-separator:` in its `for: \caption` style), or a shared value. Values are checked as a style's (tab stops, a drop cap's style and a marker refuse); `inherit` or an empty value removes the paragraph's own option or part, while `none`, `0` and `column` are written; a paint naming no paint is 3325; a stroke part edits the scope's `stroke:`, and an inset side the scope's `inset:` alone, one length becoming the record of four sides. A paragraph without its own scope gains `\block(…){…}` (a bare cell `\cell(…){…}`); a paragraph among others in a scope takes a `\block` of its own; a comment in what changes, a library's style and another file's refuse. |
| 128 `paragraph_leave`                                                                    | The caret or selection has come here (a format's selection), or, with no payload, to no text: what was set on the paragraph it left, with nothing typed there, is taken back with its Undo steps ([EDITING](EDITING.md#settings-before-any-text); route `command`, `paragraph-leave`). Nothing to take back changes nothing. |

#### Styles

**Show in Source** in the Styles row menu selects the complete local declaration, including an
unnamed `for:` style. The native publishing graph gives its byte span. A library, a different
file and **No style** supply none. The command checks the reading and source revision after
pending input settles, then checks both ends against the source projection before selecting.
A changed reading invalidates the menu target, including an unnamed style's ordinal.

Style operations write or remove an option in place: a new one follows the subject, and a removed
one takes its own comma.

| Operation                              |                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| -------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 31 `story_style`; 32 `text_style`      | A story's style reference, empty resetting to the document defaults; a style on one current native selection (offsets, generated text, collapsed selections, a stale publication and an unsupported range refuse).                                                                                                                                                                                                                                                                                                               |
| 33 `paragraph_style`                   | One proved, clean authored Paragraph takes a style: a scope round its bytes, or a style symbol in a scope owning exactly it; inside a scope holding other paragraphs a new scope goes round it. Generated or unproved ranges, hidden siblings and a composition change in a shared scope refuse.                                                                                                                                                                                                                                 |
| 34 `style_paragraph`                   | A paragraph field: break-before none, column, frame, page, or left or right under a binding; keep-with-next any 32-bit count; orphans and widows 0 to 8; `keep-together` and `balance-lines` 0 or 1; `hyphenate-across` 0 `true`, 1 `false`, 2 `spread`; leading positive (for both 34 and 95, bit 16 alone in the unit word of a leading value means em, with the exact ratio in the length slot); `first-line-style` a declared style a first line can take (none setting `language`, a text line, `overprint` or `text-stroke`; 3087), never on a library's style. A value equal to inheritance still overrides; resetting an absent field is a no-op. |
| 35 `style_property`; 59 `style_create` | A text property, checked against its words (size positive, Strong a weight 1 to 1000, tracking -0.1em to 1em, text of any length, tags validated); a style holding exactly the values carried, an existing name refusing.                                                                                                                                                                                                                                                                                                        |

#### Publishing graph

24 returns the current revision's source-derived graph without trust or Lua, a read-only
observation granting no authority: the one its publication was composed on, which the session holds
and every question and edit of that revision reads (`litryn_live_publishing`), so that none makes
another. A successful response carries its counted header even for a semantic refusal, operational
errors none. Counts may be zero (empty source is a ready, empty graph) and have no ceiling.
Records, sized by the schema's `records` and decoded by `apps/editor/host/publishing.mjs`, hold
quantities as reduced exact-inch triples, never doubles, and UINT64_MAX for an absent reference.
Generated frames follow source frames; there is one flow per `\paginate`; the document's style is
the last style, `#document`, which no source spells and style operations write in `\document`;
images and graphics are keyed by node `#N`, nodes in source pre-order, layers in paint order; a
shared value carries what it spells whole, a gradient every stop; an artwork input's default or a
use's value over 127 bytes, or a use's value written in another file, has empty text. The decoder
checks lengths, names, canonical values, IDs, bounds, duplicates, complete acyclic same-story threads
and acyclic style inheritance of any length.

#### Pages, frames and objects

What each writes is [PUBLISHING](PUBLISHING.md#source-authoring-assistance)'s; refusals are the
[`tree_refusal`](#response-payloads) names.

| Operation                                                     |                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| ------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 26 `frame_geometry`; 27 `frame_thread`; 50 `frame_properties` | A frame's x, y, width, height, gutter and inset, its four edges alike or one of them, checked together; its story's frames by a complete permutation; columns (1 or more) and `column-balance`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| 28 `frame_create`; 61 `frame_fit`                           | Create a frame with optional id (empty generates one). Empty story requires empty after and creates a story. Otherwise insert after the given frame or at the head. Fit frame to text or Extend to fit returns `litryn_frame_fit_outcome` in `fit_result`. Delete through the page tree.                                                                                                                                                                                                                                                                                                                                                                                                                  |
| 49 `page_create`; 37 `page_order`                             | A `\page` with a reference page's settings; pages moved by a complete permutation of the current page IDs as exact-byte units.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| 55 `flow_set`                                                 | One `\paginate` page-geometry field everywhere it occurs: a length, columns (1 or more), `column-balance`, an edge of its own `bleed:` (one an inside or outside entry decides refuses), or `size:` replacing a written `width:` and `height:` (a comment inside them is 3326).                                                                                                                                                                                                                                                                                                                                                                                                                           |
| 38 `owner_decorations`; 90 `decoration_field`                 | A page's or paginate's `decorations:` (any number of artworks; a list by page or an unknown artwork refuses); a running head or `\page-count` at the end of a decoration artwork's frame text.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| 40 `graphic_edit`; 85 `graphic_paint`; 88 `graphic_line`      | A rectangle, ellipse or line created (on a paginate's page, free in its text: [drawing there](#drawing-on-a-paginates-page)) or its spans updated by `#N` (never a path); a colour or gradient as the whole `fill:` or a line's paint; a `stroke:` part, `overprint:`, or a CMYK paint from percentages ([drawn shapes](PUBLISHING.md#drawn-shapes)).                                                                                                                                                                                                                                                                           |
| 89 `box_edit`                                                 | A frame's or rectangle's [paint and shape options](PUBLISHING.md#a-frames-own-paint) or a style's [paragraph box](PUBLISHING.md#the-paragraph-box); `none`, `0` and every other value are written, an empty value takes the box's own part away (refused where the box does not write it), and a part from the object style is written as the object's own, merging by name with the style's, the style unchanged; a style's inset side is written alone, one length becoming the record of four sides; each part's origin travels in the box record; a paint naming no paint is 3325.                                                                                                                                                                                                                                                                                                                                                                                                    |
| 41 `image_edit`                                               | An image's `x`, `y` and one size from PNG, JPEG, TIFF, PDF (first page) or SVG bytes, digest, profile, dimensions and geometry verified before commitment; it names the document's file for those bytes or a new `images/` file named by all 64 lowercase hexadecimal digits of the digest; no filename or URL is resolved. Insert carries the digest, a text selection with its place (`line` or `block`) as in `insert`, and the file bytes. One drawn on a paginate's page is written free in its text ([drawing there](#drawing-on-a-paginates-page)). [Crop, fit and fit once](PUBLISHING.md#images-file-natural-size-fitting-and-cropping) refuse as `unknown`, `derived`, `not-shared`, `relationship`, `depth`, `comment`, `geometry`, `empty`, `no-fit` or `coordinates` (a crop under a fitted group).                                                                                                                                  |
| 92 `use_input`; 114 `use_place`                               | The value a use gives one input ([PUBLISHING](PUBLISHING.md#reusable-compositions)); a use at the end of a page's body, refused on a generated, blank or another file's page (route `command`, `use-place`). A value of another kind is `value-invalid`; a use placed without a required input refuses with its problem (3196).                                                                                                                                                                                                                                                                                                                                                                           |
| 115 `free_move`                                               | An object standing free in text ([objects in text](#objects-in-text)) moved or resized: its story's id, its index among that story's figures, the grip dragged (0 its box; else the side held across in bits 0–1 and down in bits 2–3, 1 left or top and 2 right or bottom, Alt bit 4, Shift bit 5) and the pointer's displacement across and down in 1/65536 inch (route `command`, `free-move`); one structural edit and Undo step. One not free, a written name, a vanishing size, resizing one its options do not size, an invalid grip or a line turned back past its start refuses.                                                                                                  |
| 116 `text_object_set`; 117 `text_objects`                     | One option of an object in text, a figure included, written with what goes with it, its value as spelled or none (route `command`, `text-object-set`; [objects in text](#objects-in-text)), one structural edit and Undo step, a problem it would make refusing with that problem; the objects written in the current publication's stories as JSON (route `text-objects`), read only for a publication that paints one.                                                                                                                                                                                                                                                                                  |
| 118 `text_object_move`                                        | An object in text that does not stand free carried to a text position ([objects in text](#objects-in-text)): its index among its story's figures, the position as a collapsed visual target of the shown publication (ten ids, as a visual edit's), then its story's id (route `command`, `text-object-move`): the session maps the position to its source byte as Show in Source does, and moves the whole call there, its anchor kept; one structural edit and Undo step. A drop on or beside its own place, or a bare call against a name's letters, refuses.                                                                                                                                          |
| 119 `paragraph_kind`                                          | Every paragraph a selection takes made a heading or body text, or all of them one list, numbered list or quote ([EDITING](EDITING.md#paragraph-kinds)): a format's selection (visual flag, wrapper and state zero, Source UTF-16 range, ten target ids), then a word holding the kind in bits 0–7 (0 heading, 1 list, 2 numbered list, 3 quote, 4 body text) and a heading's level, 1 to 6, in bits 8–15, zero for the others (route `command`, `paragraph-kind`); one transaction and Undo step, refused as a whole, naming the problem a list would be in a turned cell, or the heading's name that keeps it from being body text.                                                                                                                           |
| 120 `margin_text`, 121 `margin_typed` | Set a header or footer's slots on the chosen owner, or type into a header or footer on the chosen page. Both use the command route and one Undo step. |
| 122 `text_object_delete` | Delete one [object in text](#objects-in-text) through the command route (`text-object-delete`). Three unsigned 64-bit words give the story's object index, whether to take the adjacent gap (0 or 1) and the current publication. The remaining bytes name the story. |
| 77 `page_tree`                                                | One checked action on subjects named by ID or `#N`: move, group, ungroup, rename, translate, delete, front, back (sibling-scoped), set (one `\group` option, a page image's description, a named object style, or `wrap`, `wrap-side` or `wrap-gap` of an object or a decoration, the gap as spelled, all round or at the edge `specified` names), materialize, copy, mask, page-copy, detach, page-delete, transform (rotation, scale or effects on one page object). Renaming an id-less node is `derived`, a written group's name `name-invalid`; directly setting a group field on a leaf is `not-group`; moving a node an arrangement places is `coordinates`; a mask over a leaf writing `layer:` is `layered`; a copy needing what only its source says is `not-copyable`, a detach under a later decoration `decoration-order`; deleting a generated or blank page is `derived`, one of a spread's two `spread`, another file's `included`. |

The frame inspector's Shape, Path side, Path align and Path effect write `shape:`, `along:` and the
path options of [text on a path](LANGUAGE.md#text-on-a-path), each one Undo step, the default
removing the option; Shape set to a rectangle, an ellipse or a declared outline takes a frame off
its path, writing its box or shape in place of `along:` and removing every path option in the same
step. Text on a path is edited in place as a straight line is: each caret stop and selection cell
turns with its letter under every effect ([turned cells](OUTPUT.md#turned-cells)), a click places
the caret at a letter's nearer edge, Left and Right move along the path, and typing and deletion
work as on a straight line; an empty frame on a path takes no caret.

#### Facts and proofs

These need zero sequence and count, explicit trust, the exact revision and an adopted complete
publication, refusing staged, stale and selected-story ones; none composes, changes layout policy,
commits or marks a save ([OUTPUT](OUTPUT.md#preflight-and-proof)).

| Operation                                       |                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| ----------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 44 `layout_facts`                               | The publication's identity and opaque `LTF1LE` bytes, every source and story association validated first ([PUBLISHING](PUBLISHING.md#canonical-layout-facts)).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| 45 `preflight`                                  | Counts and a flag word per graph story (overset 1, unplaced 2, and on the first story 4 where Problems lists an error), parent furniture stories counted, unknown bits, inconsistent counts and other versions refused; overset or unplaced stories block proof export, with no override.                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| 46 `proof_pdf`, 47 `proof_svg`, 93 `proof_pdfx` | Exact opaque bytes. SVG takes a page below 2^32 − 1; [PDF/X-4](OUTPUT.md#pdfx-4) is dated in whole seconds since 1970 UTC by the editor's clock, at most 253402300799. A problems word of 1 (**Export anyway**, route `proof-export` with `problems: true`) writes a document with problems standing in ([LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins)); any other value refuses it. Each answers its file (X-4 `%PDF-1.6`) or `LTXR1` and up to 64 reasons with their UTF-16 places: X-4's 3225 to 3233, and for all three a face whose licence keeps its outlines out of output (3360); X-4's warnings (4020, an ICC profile of version 4.3 or 4.4) follow `LTXW1`. The dialog lists each reason as Problems lists a problem, with **Show in Source** where it has a place. |
| 126 `proof_epub`, 127 `proof_html`              | [Reflowable output](OUTPUT.md#html-and-epub): the publication, the time in whole seconds since 1970 UTC (at most 253402300799), the problems word as a proof's, then the title of a document with none of its own, 1 to 255 bytes of UTF-8 without NUL (route `proof-export`, `format` `epub` or `html`, `time`, `title`). Each answers `LTXA1`, how many figures it writes as their alternative text in a word, then the EPUB or the HTML's stored ZIP archive; a refusal is a proof's. |

The editor delivers a publication result only to the document, revision, publication and complete
reader it captured, checked before dispatch and after completion, and never during unfinished input
or preedit. A browser download does not acknowledge durable storage.

## Input

Browser input becomes native semantic actions; JavaScript never computes visual-edit source patches.
[EDITING](EDITING.md) owns authority, whitespace, spelling and the adapters' event contracts ([keys
and committed input](EDITING.md#word-movement-and-committed-input), [pasted
text](EDITING.md#pasted-text)).

### Selection and geometry

The native inspection reader supplies hit targets, selection endpoints, word boundaries and caret
geometry, with page and body translation once; browser text ranges and glyph or line measures never
supply editing coordinates. A click on blank paper proposes the closest region (a containing frame
column, then vertical and horizontal distance), refusing equal-distance competing owners, and the
native caret query must still admit it. Source reveal uses no proximity. Paint grants nothing:
document, revision, publication and native target must agree. The visual input service
(`apps/editor/src/core/visual_input.ts`) owns event translation and continuations, the publication
service (`apps/editor/src/core/publication.ts`) adoption and retirement; candidates stay
noninteractive until adopted, and obsolete readers cannot revive a selection.

CodeMirror owns revision-bound Source input. When a mouse press gives Source focus, the text
stays under the mouse even if the last scroll notification is still pending. CodeMirror chooses
the caret or range and handles a drag and Shift as usual. The Chrome EditContext and Firefox
textarea bridges serve the page. Both panes use one Source and journal.

In the Text tool every authored frame's outline, an empty frame's included, is drawn dashed as a
screen-only guide (`apps/editor/src/ui/canvas/guides.ts`): no hit surface, never in source, proof
or export (the Select tool's outlines are its handles); clicking a frame that refused visual text
says why.
With Select, a text frame's dashed edge always shows. A shape's or picture's handle, on a page or
written in text, with Select or the Text tool, draws nothing while it is neither chosen, pointed at
nor focused; pointed at or focused, one thin outline a pixel wide at any zoom and the move cursor;
chosen, that outline and its small grips, as in Word, Figma and Canva
(`ui/canvas/quiet_handle.ts`), so a page of shapes reads as it prints. A line draws no box: a thin
stroke along it while pointed at, and chosen its end grips alone (a line in text its two ends, a
page's line the end its `to:` writes, its start moving with the line).
A change of tool changes the pages only where the tool draws, and where it covers or veils what
stands off them ([Rulers and the page edge](#rulers-and-the-page-edge)):
`tests/editor_quiet_canvas_browser.mjs` opens every example and starter and compares the pages in
view with the Text tool and with Select, nothing chosen, within each page's cut box, which differ
only on the text frames' edges, and then with one object of each kind chosen, which differs only on
its outline and grips. It runs in Firefox on both routes: Chrome squashes the page's own paint into
the layer of what stands over the glyph canvases, as large as what the tool draws there, and a
change of tool alters its pictures and the edges of its shapes by a few levels though the page draws
the same.

In tracked text the caret between two letters stands after the first's spacing, before the next
letter, and a selection covers the spacing between the letters it holds. Caret stops follow
`horizontal-scale`'s scaled widths; under any character transform the caret, a selection and a hit
region keep the line's height and stand upright ([LANGUAGE](LANGUAGE.md#character-transforms)).

### Rulers and the page edge

The rulers stand along the top and left edges of the page view, as in Word and InDesign, in the
workspaces that show them: in Design to begin with, not in Write or Review. **View › Rulers** turns
them on or off in the workspace in use, each of which keeps its own choice; the tool in use has no
part in it. They lie over the page frame, which fills its pane with them or without
(`ui/shell/frame.css`): where they are off the pages reach the pane's edges at any zoom. The pane
has the pasteboard of the frame's document, in either theme, which shows until that is drawn; a
document without pages says so on it too.

Turning them on or off, or their code arriving, moves nothing on the pages (`ui/canvas/rulers.ts`
`keepRoom`). The frame's document has room for them at its sides, so that a page wider than the view
scrolls out from under the left one, and is scrolled by as much in the same step; only a page within
two rulers' depth of the view's width moves, by half a depth at most, to stand clear of the left one.
The room is the document's `scroll-padding` too: what scrolls to a place, a page stepped to or an
object shown, brings it clear of them (`clearView`, `ui/canvas/page_scale.ts`), and the next
publication's frame takes it over before it shows. A press on them leaves the keyboard where it was.

They count millimetres from the top left corner of the paper of the chosen object's page, else of the
page most in view, at the canvas's zoom, labelled at the smallest step that keeps labels 48 pixels
apart. Each is drawn three times as long as it shows: a scroll moves it along its edge, an edited
page in the place of the one before leaves it as it is, and it is drawn again only when the zoom, the
theme or the size of the view changes, or the view has moved past what it holds: a key typed draws
nothing (`tests/editor_typing_calm_browser.mjs`). A label the ruler's end would cut is not shown, only
its ticks: what is left of −40 there would read 0. Their code loads half a second after the first
pages show, in a moment the browser has free, so that a letter typed at once does not wait for it
([Loading](#loading)).

A change of workspace takes the tools away or gives them back beside the page, and Write closes
Source: the page point in the middle of the view stays in its middle across, and at its height
(`keepMiddle`, `ui/canvas/pinch.ts`).

With the Text tool each page is cut at its edge, at its bleed box where the page has a bleed, as it
will be printed: what stands off it, an object dragged past its edge or text overflowing its paper,
is covered by bands of the pasteboard's colour round its cut box (`ui/canvas/page_edge.ts`). With
Select objects and the drawing tools the same bands are a veil at 60%, so that what stands off a
page stays in view, weaker, and an object dragged off can still be found and brought back. The bands
cover the page's own marks there (a selection or a problem past the page) and stand under the
canvas's handles, so the handles and grips over them stand at full strength. They reach to the
middle of the gap between two rows of pages, or to a bleed wider than that, and two screen sizes
past the pages on their outer sides, with none between the pages of a spread. Over them the page's
shadow is drawn again, as the page style draws it under the page and at the bands' strength, so
that where nothing stands off a page it looks as it does without them. Nothing clips a page: a
browser draws a clipped page's pictures and glyphs a little differently, so a clip would change the
page itself when the tool changes. What stands above a page past the middle of the gap shows over
the page before it, and what stands below it there stands under the next page. Only the pages the
canvas draws over have bands ([Handles drawn again](#handles-drawn-again)).
`tests/editor_page_edge_browser.mjs` checks both tools' pages, the rulers and the pane without them
in both browsers.

### Objects stay on their page

A move with Select or from the Text tool, by the pointer or an arrow key, takes an object on a page
or standing free in text no farther than leaves a quarter inch of it, or all of it where it is
smaller, on its page across and down, so a fast flick never loses it: its paint, its handle and the
lengths Properties shows during the drag stop there, and the release writes that place
(`edits/on_page.ts`), an arrow key's cut short there as a drag to it. A page's drawn rectangle, ellipse or line, or its picture, that no group
turns, scales, places or fits, dragged with the pointer inside another page written in source goes
there, whatever is drawn under the pointer, itself held at its own page's edge over that page
included, and over what hangs off a page outside its box stays on its own: the page under the
pointer is the one whose box holds it ([below](#a-drag-reads-no-layout)). Its outline
is drawn on that page where the release puts it, the point pressed under the pointer and a quarter
inch of it kept on that page as a move keeps one, and the release writes its call, with that `x`
and `y`, at the end of that page's body, one Undo step, the object staying chosen
(`ui/canvas/page_drop.ts`; the session's graphic and image edits with that page's id). A text
frame, a drawn outline, what a group places, and any object dragged over a page a paginate's text
makes stay on their own page, as far as a move takes them there, and the canvas line says why while
the pointer is over the other page and after the release (`edits/page_carry.ts` `staysOnPage`). One already farther off moves back toward the page as asked and no farther
away; a resize and a turn are not held. A value typed in Properties or Source is written as typed.
Problems names an object of a page's own that stands wholly off its page (4005), and its **Bring
onto Page** moves it the least way that puts it whole on its page (where it is larger than the
page, its top left to the page's on that axis), to the first step of its unit there or past it, one
Undo step, by the [one rule](#a-change-pressed-on-an-object) (`object.onto-page`). An object standing free in
text moves on its own page only, and one wholly off it is not yet named in Problems.

### Groups on the page

On a page, a press with Select on anything a group holds chooses the outermost group holding it,
as InDesign does (with the Text tool, a press on its shapes' and pictures' paint): one thin outline
round all it holds, **Properties** on **Group**, the row chosen in Layers. A drag moves it whole,
its shapes' and pictures' paint following the pointer, and the release translates it once, as
Layers' **Move By…** writes it, one Undo step, a quarter inch of it kept on its page
([above](#objects-stay-on-their-page)); it never goes onto another page. An arrow moves it a
sixty-fourth of an inch, Shift an eighth; Shift+click or Ctrl+click adds it to the objects chosen.
A right click opens the group's menu, and Delete removes it whole, once it is the selection (its
Layers row chosen). A double click goes inside: what the group holds under the pointer is chosen, a group within it
whole, and from then on a press inside the group chooses what it holds as it is, until a choice
outside it, or Escape, which chooses the group holding the choice (InDesign's Select Container).
An object chosen in Layers inside a group stands inside it the same way. A picture's own group,
the one its fit or crop made round it alone, is the picture's: the picture is chosen as it is. A
group holding a hidden or locked object draws no handle of its own, and its objects are pressed as
they are (`edits/group_choice.ts`, `ui/canvas/group_handles.ts`).

### Gestures and commitment

Gestures use the current native capability; refusals are explicit, change nothing and never fall
back to source editing. A source barrier orders earlier source input before a visual intention.
Accepted continuations keep their proven owner and cannot retarget a replacement publication; a
layout or admission failure never discards committed source. Enter submits a paragraph intention;
Shift+Enter a line break, `\newline` at the caret or over the selection (`\newline()` where what
follows would continue its name), an Undo step of its own whose caret stands at the next line's
start, where Backspace takes it whole; in a caption it is the way to break a line
(`tests/editor_line_break_browser.mjs`). Collapsed deletion sends the key with its adjacent native
range, widened to whole graphemes ([EDITING](EDITING.md#unicode-boundaries)). Plain text goes in as
text, command-looking bytes too, the breaks and the control characters of a paste by [one
rule](EDITING.md#pasted-text); a trusted paste while an edit lands may join the continuation at the
exact relocated caret. Cut and Copy take their turn in the [continuation](#one-keyboard-owner),
which a drop interrupts; preedit never becomes a paste.

**Clipboard.** Copy in the page writes the text 30 extracts, a line for each paragraph and U+000B
for a line break, and, as HTML of the same text, one element whose `data-litryn` attribute carries
its [source](EDITING.md#copied-source) (`core/copied_source.ts`); where the browser takes no HTML,
or refuses it, the text alone. A paste sends both; when the session does not take the source, a
notice says that the text was pasted and why. Ctrl+Shift+V is the browser's paste of the text
alone. Cut waits for that write, rechecks the exact selection, then submits one native range
deletion; denial or a superseded selection changes nothing, and a write accepted before the
selection changed is reported as copied but not deleted.

**Format.** `set_format` puts a mark (`\strong`, `\emph`, `\strike`, `^{…}`, `_{…}`, `\underline`) on
the selected words or takes it off, as [EDITING](EDITING.md#formatting) writes it, the selection
staying on them. A mark a property, a style or a built-in look sets shows on and is taken off alike.
Collapsed carets issue no format queries per keystroke.

### A press that meets pending work

One rule holds for a press on the page while earlier work is pending: an object's or a Crop
handle, a drawing tool's press, and a press in a story's text.

- **Order.** A press takes effect after everything the person did before it (typed keys still
  landing, a command in its turn) and before everything after it. Keys typed after a press never
  drop it: they wait for it and act where it put the caret or selection.
- **What starts at once.** The busy mark and what the pointer does. While the canvas stands on the
  current graph, which a read in flight leaves as it is, the gesture starts too: capture, its drag
  feedback, and its transaction queued behind the read. A read that only fills a panel (the
  selection's formats, the objects in text, a story's settings) holds nothing back: the canvas is
  drawn on a publication's new pages while it runs, its handles taking a press (`publishing.ts`
  `steady`). A gesture started so is carried: a reading
  that lands while it runs and draws the canvas anew takes it up where the pointer is, never ending
  it (`waiting_press.ts` `carryStarted`); a change of its publication or source ends it and says so.
  Otherwise (a publication on its way, typed
  input still waiting, composition) nothing is drawn: the press only keeps the pointer's path, or
  its place in the text. A press that waited, once the canvas drawn for that publication takes it,
  is that canvas's gesture as if begun there (`takePress`): carried through every reading that
  draws the canvas again on that publication and source, so that its release sends its change or
  says why not.
- **What waits.** The press's effect on the document: the caret placed, the selection made, the
  object's transaction. It waits for earlier input to land, for a read to end and for a publication
  on its way. A change of source or publication invalidates the handle; an arrow pressed meanwhile
  waits as [arrows do](#arrows-that-meet-pending-work). A read alone never ends a press.
- **Identity.** A press in text is a place in the text, followed through each edit; one where the
  page the person pressed showed no text taking a caret stays a press on no text, as it would have
  been taken then, whatever a later publication puts there; an object's is
  its key, an `#N` object only in a graph of the same tree shape. A drawing tool's is the page it
  was made on, by that page's key, and its point on that page as it stood; a page drawn before its
  graph was read names none, and a page numbered by order (`@page2`) is that page only while the
  pages, paginates, artworks and spreads are the same. A drawing whose page is not so proved is
  taken on the page the person then sees under the press, where the pointer is on it, and with none
  there asks to be drawn again, never placed on a guess. A new graph or publication is what
  takes a waiting press: still down, the gesture goes on from where it was pressed; released, it is
  committed once, there.
- **Whose it is.** A publication's pages show before its graph is read, and only the graph says
  where its objects' handles stand and which text its frames show. A press made on a page drawn
  anew meanwhile (with the Text tool, on an object the graph read last has there, or while one is
  chosen) is nobody's yet: it waits in the typing's continuation as a press in text does, then, its
  turn come, for what the canvas draws from the graph (`ui/canvas/press_turns.ts`). The handle then
  standing where it was made takes it, as pressed there by the part it fell on, the keys held and
  the way its pointer went with it (`ui/canvas/placed_press.ts`): the object is chosen, and a drag
  begun so goes on, or is committed where it was let go. With none there, the text takes it. What
  was typed after a press an object took has no caret to go to, and is kept for recovery.
- **The pointer, wherever it goes.** A waiting press hears its pointer on the page and around it,
  not only on the handle it was pressed on, which may be drawn anew before the press is taken: a
  release anywhere, even on the new handle, is the press's. A press taken still down is followed the
  same way, since its new handle may not hold the pointer (a browser may refuse it to a handle on a
  page frame that replaced the one pressed, or drawn anew on the same page, as Firefox does, or take
  it back, as Chrome does on a new page frame): a move with the button down goes on, its release
  commits there, and a move with no button or another press commits it where the pointer last went;
  a second finger pressed while it is down goes to what it pressed. The handle losing the pointer
  ends nothing. One commit or none, never two. The pointer of a press in text has gone nowhere until
  it is four pixels from where it was pressed: released there, the press puts the caret where it was
  made, whatever text the publication brought under it.
- **Ending.** Escape gives a waiting press up silently, and so does another tool the person chooses
  (not the Text tool a press in text goes back to by itself);
  replacing the source or the document ends it. One whose object or text is gone, or that nothing
  takes within ten seconds, is said (an object's on the canvas line), never dropped silently; what
  was typed after a press in text that ended so is kept for recovery, never written elsewhere.

The page's presses on objects, Crop handles and drawing tools follow this rule
([PUBLISHING](PUBLISHING.md), `apps/editor/src/ui/canvas/waiting_press.ts`,
`tests/editor_publishing_browser.mjs` `canvas-drag-held-*`), and so does a press in a story's text
made while typed input or an edit lands. The typing's continuation orders it among the keys and
takes it in its turn; meanwhile the canvas holds it as its one waiting press, the page busy at once
(`apps/editor/src/ui/canvas/text_press.ts`, `core/visual_text_press.ts`). Released before its turn,
its selection reaches the place in the text where it came up, followed through each edit as the
press's own place is; taken still down, its drag goes on, on whichever page is then shown. With
nothing typed after it the typing ends once the press is taken, so a panel takes a press at once and
what it changes waits its turn behind any reading (`core/visual_continue.ts` `carryMove`;
`tests/editor_publishing_browser.mjs` `replace-paragraph-style`). Escape gives it up with the
typing, as Escape on the page does. One that waited ten seconds says the
document is still updating, and one whose text has gone asks for the press again
(`core/visual_press.test.ts`, `ui/canvas/waiting_press.browser-test.ts`,
`tests/editor_press_turn_browser.mjs`). A press on a page still pending is held so too, typed input
waiting or not: the pages are completed and it is taken at its point once its page is exact
([PUBLISHING](PUBLISHING.md) "Update transport"; `tests/editor_publication_reuse_browser.mjs`). So
is one on a page whose graph is still read, whose release is then known by its point alone
(`ui/canvas/press_turns.browser-test.ts`, `tests/editor_object_moves_browser.mjs`).

### Arrows that meet pending work

An arrow on the focused handle of an object, on a page or standing free in text, moves it a
sixty-fourth of an inch, Shift an eighth, or with Alt sizes it: one change, one Undo step. One
pressed while the handle is not kept, whatever the session is busy with (a read, a render, the change
of the arrow before it, the quiet completion of pending pages), is neither lost nor refused while
its object is chosen and its handle has the keyboard: it is remembered, and the arrows after it of
the same kind, moves or sizes, add up. The object's handle, once kept again, makes them as one change
from its own graph, its steps rounded once and a move keeping a quarter inch of the object on its
page; arrows of the other kind pressed after them are the next change. The handle is drawn anew by
the publication that lands, or is the same one again when the work changed nothing the canvas
shows, as the session's status when the work ends draws the canvas again. The arrows are the same
document's and tree's as they were pressed on: another document drops them, and an object gone or
a tree changed meanwhile says so. Escape, a press, another choice, another tool or the keyboard
moved elsewhere drops them silently, and no drag or waiting press takes one. While the session is
busy, an arrow on a handle not chosen says the document is still updating
(`ui/canvas/arrow_keys.ts`, `ui/canvas/arrow_keys.browser-test.ts`,
`tests/editor_publishing_browser.mjs` `canvas-frame-keyboard-held`).

### Handles drawn again

The canvas draws its handles, grips, guides, page edges and drawing surfaces over the pages again at
each installation: a new publication, a reading of the objects in text, a change of the choice it
draws (`ui/canvas/overlay.ts`). Drawn again for the same tool in the same page frame, each element
that still stands on its page is kept, asked for by where it stands and its key: an object's handle
by the object's key, a group's by its own, an object in text's by its story and figure, and each
part inside one by its kind (its box, corner, grips, turn grip, outlet and the hits of its paint).
A handle carries its colour as `color`; each part names its own fill and stroke, `currentColor`
where it shows the handle's, so nothing drawn in one is painted by inheritance.
Only what changed is written: an attribute or style already as asked is not written again; what an
installation no longer draws, an element, an attribute or a style, goes once it has drawn; and each
element's children stand in the order asked for, the fewest moved, since moving an element ends
its pointer capture and click as removing it does (`ui/canvas/kept.ts`). Drawn again with nothing
changed, the canvas writes nothing to the page. A press therefore goes on across a redraw: the
element pressed keeps the pointer, and the browser's own click and double click reach it, as when a
reading lands between a double click's two presses (`ui/canvas/kept.browser-test.ts`,
`tests/editor_object_moves_browser.mjs`). A page that replaced its own, a new page frame or another
tool has its handles drawn new.

Through a refresh the handles stand as they were, inert, a document's scripts run or waiting for
Trust alike: the handle that has the keyboard keeps it, and a press on one waits for the
installation that reads the publication's graph, which takes it, as when the quiet completion of
pending pages lands ([A press that meets pending work](#a-press-that-meets-pending-work),
`tests/editor_publishing_browser.mjs` `canvas-frame-press-completion` and
`canvas-frame-press-completion-untrusted`). A publication that draws pages anew while its graph is
still read leaves the handles on the pages it did not replace standing alike, for an installation
that is never current; on a page drawn anew only the handles of the objects in text its paint
places stand in, its page objects' coming with the graph, which alone places them there: a press
there meanwhile waits for them (`ui/canvas/overlay.ts` `standIn`,
`ui/canvas/frame_tools.browser-test.ts`). Which handle has the keyboard is read as each drawing
begins, before anything drawn goes, so that one whose layer went with its page, or with its page
frame, has it again once drawn anew; a page frame that replaces its own takes the keyboard itself
where no caret does (`core/publication_frame.ts`). The keyboard found elsewhere while its handle
stands, or a press elsewhere after its layer went, gives that up. No focus event is read, which a
window without the system's focus is not sent (`ui/canvas/keyboard_note.ts`,
`ui/canvas/keyboard_note.browser-test.ts`).

The canvas draws over the pages near the view alone: those the view shows and one on each side, in
their order (`ui/canvas/near_pages.ts`), so that it draws as much, at the same cost, at 4 pages as
at 1,000. Which pages show is the page view's own account, measured once a frame after a scroll, a
change of scale or an installation ([PUBLISHING](PUBLISHING.md#pending-pages),
`app/native_viewport.js`), by which the glyphs of the pages within a viewport of the view are drawn
too. When it is another, the canvas is drawn over those near then, what stands on a page that stays
near kept, found by the page itself, and what stood on one that left removed. A page drawn anew
where one shown stood is near as that one was, so an edit or a completion that draws some of the
pages in view anew leaves none of them without its handles (`ui/canvas/near_pages.test.ts`). A
gesture under way holds a drawing for other pages off until it ends. The handles of what is chosen,
of what has the keyboard and of what a press or an arrow waits on are drawn wherever their pages
stand, as is the drawing surface of the page a press waits on, so a choice made in Layers keeps its
handle, a handle keeps the keyboard when the view leaves its page, and a drawing made while the page
is on its way goes on the page it was made on, though a page written before it has taken its place
in the view (`ui/canvas/draw_tool.browser-test.ts`,
`tests/editor_changes_while_typing_browser.mjs`). What the canvas stands on a page it marks its own
(`data-canvas`): `tests/editor_near_canvas_browser.mjs` counts it, as many nodes at 4 pages as at
103 in a window of one size, and follows the view to the last page and back.

### A drag reads no layout

A drag's moves read no layout, find nothing under the pointer and give the keyboard to nothing.
Where the pages stand in their frame's view is read once, at the press, before it draws anything,
and again after the frame scrolls or changes its size or the pressed page its own, as a zoom does,
in the frame's own steps (`ui/canvas/page_places.ts`): the page under the pointer, where a drop may
go, comes from those rectangles, and the point on a page from the matrix read with them. A scroll
moves the view under the pointer, and the drag follows what the pointer is then over; any other
change read moves the pages and not the drag: the point of the view the pointer was last at stays on
the point of the page it was over. Properties narrows the page view it opens beside, so where a press
on the page opens it, it opens once the pointer is up (`ui/canvas/pointer.ts` `whenUp`): the pages
stand still under a pointer held down on them, and a click moves nothing. A move
writes the dragged object's paint, its handle and the lengths Properties shows, each length only
where the move changed it; Properties' fields stand in a body as tall as its panel, never as its
fields, so a field written is laid out once (`ui/properties/publishing.css`). What reads layout
besides reads it where the browser lays the page out anyway: the rulers in the page frame's own
animation frame, before they are drawn (`ui/canvas/rulers.ts`), the pages' thumbnails and a toolbar's row once a resize
observer reports their boxes after layout (`ui/pages/page_thumbnails.ts`,
`ui/shell/toolbar_overflow.ts`). The release and the installation of the move read nothing their
own writes left out of date, but for the keyboard given at once to the handle drawn anew with its
page ([above](#handles-drawn-again)), so that no key goes elsewhere meanwhile.
`tests/editor_layout_reads_browser.mjs` watches every read of layout in the editor and its page
frame through such a drag, natively and in the browser build, in both browsers
(`tests/layout_reads.mjs`). A drag of an object standing in text still finds, at each move, the
place in its text under the pointer where it would drop (`ui/canvas/in_text_handles.ts`).

### One keyboard owner

The page has one input field for its window's life (`app/native_keyboard.js`). It
keeps focus across every edit and in-place adoption and is never disabled (a phone's keyboard
closes, and an Android composition ends, when its field loses focus or is disabled). Callbacks
that read a publication on this field or its window belong to the publication. Its abort signal
removes them on retirement or cancellation so neither target holds a past snapshot. What is typed
while an edit lands it hands in order to the continuation through the frame bridge, or between
publications to the window's adapter, as it does a key pressed while a page being replaced shows
no caret; the continuation keeps its order, limit, recovery and replay. Caret keys are carried with
the text and deletions around them: an arrow (by word or paragraph with Ctrl, Option on a Mac),
Home and End (to the story's edge with Ctrl), PageUp and PageDown, each extending the selection
with Shift, move the caret each edit's page places as
the page's own key would, and text, Backspace or Delete after a range they made replaces or deletes
it. A key the page refuses is said, even while its page is being replaced; one pressed on a current
page that shows no caret asks for one. Only the person's own press or key on the page makes the page
the pane the editor's keyboard is in: a selection the page moves by itself (one it restores when a
publication is installed or adopted, a reveal, a caret the editor asked it to place) leaves the pane
where it is, so Source keeps its caret and the format states shown are its own; a command that puts
the caret on the page for the person (Show on Page, Insert › Header or Footer, a frame's text, a
document's first caret with the keyboard) makes the page the pane itself. Such a selection leaves
the keyboard on the handle of an object on the page that has it, too, so the arrows go on moving
the object when a publication completing the pending pages restores the caret
(`core/visual_frame.ts` `selection`).

A mouse press on the window's chrome (a panel's tab, a tool on the rail, a status line button, the
Write, Design and Review switch, a button of the selection's toolbar, a button, switch or choice in
Properties, a ruler) leaves the keyboard in the text that had it, page or Source
(`ui/shell/keyboard_stays.ts`, and every toolbar verb, `verbButton`), as Word's ribbon does: the
next letter goes on at the caret, after a list level refused outside a list too. The keys still
reach each control, and a control that opens a field, menu or dialog takes the keyboard itself.
The Pages and Layers lists keep it, as their choice takes the selection from the text. A list's
entry or a colour well's swatch chosen with the mouse gives the keyboard back to the text
(`RETURN_KEYBOARD`) before it acts; elsewhere a choice made with the keys stays on its control. In
the Text toolbar every choice gives it back before its command runs, made with the keys as with
the mouse, as Word's ribbon does: a list's entry (the value already chosen too), a swatch or a hex
colour, an item of its menus, a verb or switch pressed, and Enter in one of its fields (Size,
Leading, Tracking, the spaces), which writes the field's value as Word's font size box does and is
never typed in the text. What is typed straight after a choice goes to the text and waits there
for it: the choice's command takes its turn among the keys typed on the page (its `turn`, which
every setting of the caret's paragraph or text has), so what follows lands after it, in order,
whether it is written or refused (`ui/shell/text_fields.ts`). A field left with a value typed in it
writes it on the paragraph it was shown for (a value for [the text typed next](#formats-at-a-caret)
goes with its caret), wherever the press that leaves it goes: on the page the value has its turn
first, then the press, then what is typed after it (`focusPage` in `core/visual_input_state.ts`,
`commands/paragraph_write.ts`); a press in Source leaves the field before it moves the caret
(`leavesFields` in `core/source_state.ts`), the caret stays there when the value is written
(`settle` in `core/session_adopt.ts`), and what is typed there waits for it
(`tests/editor_text_settings_browser.mjs`).

All the person gives the editor that may change the text is answered in the order given, whichever
pane it was given in: a key on the page, an edit in Source, an Undo or a Redo, a command of a menu
or a panel (`core/session_given.ts`). Quick presses so leave the document slow ones would. What they
do in Source behind something not answered yet is answered after it (`core/source_held.ts`): each
key runs its command, and text typed or pasted goes over the selection, from the place the answer
leaves. The pane shows it at once, done where its caret stands, and does it anew once the answer is
in; until then what reads the source reads it without, but for Save where the engine does not
answer. A press of the pointer is where what is typed after it goes; behind something done in Source
that itself waits, and behind a command given there, which has yet to act at the selection, it waits
too and goes where its text then is. What is typed or pressed on the page behind a command given
elsewhere waits for that, ahead of the keys after it (`core/visual_submit.ts`;
`core/visual_behind.test.ts`, `tests/editor_history_caret_browser.mjs`). A command acts in the pane
it was given in, wherever the person goes before its turn comes, and the answer to an Undo or a Redo
leaves the keyboard on the page when they have gone there since.

The toolbar's list menus and colour well open over the page against their control, so the toolbar's
single row neither clips them nor lays their entries out side by side
(`tests/editor_toolbar_values_browser.mjs`: each list and the
well chosen with the mouse writes its value, shows it back on returning to the paragraph and
leaves the keyboard on the page; a heading kind chosen with the keys, the style in force, a size
entered and a list level refused outside a list, each typed after at once, land in order).

What is typed belongs in the document wherever the person presses next. Escape, a hidden tab, a lost
connection or text gone from under it end the continuation, its input kept for recovery; leaving the
page does not, for nothing outside moves its caret. What waits lands before what the person does
next: a command of a menu or Properties, and what is typed or pressed in Source, take their turn
after it. A command pressed away from the page, and Undo or Redo anywhere, waits only until what was
typed is sent, not for the pages that brings (`commands/settle.ts`, `core/visual_turns.ts`); one
that has waited ten seconds says it waits. A tool pressed meanwhile takes its turn as well
(`ui/canvas/tool_turn.ts`); only text an input method is still composing refuses it. A press on the
page takes its turn too: it goes to the same place in the text, not the same point of the screen,
once what was typed before it has landed, and what is typed after it lands there. The page keeps the
place (`litrynTextPlaces` in `app/native_geometry.js`) and follows it through each edit: one made at
the caret by the side of it the press is on, one made elsewhere (in Source, by a menu) by the text
the press is in, which stays or moves whole. Only the last press counts, after the last thing typed,
and one whose text has gone asks for the press again, what was typed after it kept for recovery.
Between an edit's publication and the next, the page's last reader still answers where a press is
(`core/text_places.test.ts`, `core/visual_press.test.ts`; `tests/editor_press_turn_browser.mjs`
presses at eight moments of an edit, in both browsers).

Only a frame replaced whole takes its field with
it, the new field taking the keyboard in the same task. While the person has moved the keyboard to
an editing control of the shell (a native field, a control whose role takes keys — textbox,
combobox, listbox, spinbutton, slider, searchbox — or an open menu), the page shows no caret and a
caret it restores (a publication adopted) leaves the keyboard where it is; a plain button, switch or
check box holds none, so after Bold typing goes on in the document, and Source's text gives it up to
the page, as every document opens on its canvas. So does a command that moves the page's caret once
the worker has answered (an outline entry or a figure pressed, an edit made from a form;
`showOnPage` in `apps/editor/src/commands/text_place.ts`): it moves the caret, and an editing
control the person went to since keeps the keyboard. A choice made with the mouse in a menu or
dropdown gives the keyboard back to the pane being edited, as Word does; one made with the keys
keeps it on the control, but in the Text toolbar (above), and a dialog keeps its own
(`tests/editor_select_apply_browser.mjs`). A key
handed over before the page its last edit brought placed its caret begins a new continuation there.
So does one typed while the session answers work that leaves the shown text as it is, above all the
completion of pages an edit left pending (PUBLISHING "Pending pages"), which starts by itself: text,
a paste, Enter, Backspace and Delete, over a selection too, wait for the page that work brings and
land at its caret, while caret keys move the caret shown meanwhile. An edit made while a panel reads
the page waits for that reading, and for other work on the same text that takes the session as it
ends (files read for recovery, that completion); so do Copy and Cut, at each of their steps
(`core/visual_gap.test.ts` presses every key there). A command pressed on the page
that edits at the selection or steps history (a format, an insert, a paragraph kind, Undo and Redo,
as keys or as the phone's own input events, Copy and Cut; `turn` in `commands/registry.ts`) and
Ctrl+A take their turn among the keys (`core/visual_turns.ts`): a command runs once what was typed
before it has landed, at the selection the page then shows, and what is typed after it waits until
the page shows what it did, at the selection it left. Undo and Redo pressed straight after one
another go one after the other, without waiting for each other's page. When what was typed before a
command does not land, the command is not run, and the page says so. Deletion by word
(Ctrl+Backspace, Ctrl+Delete) waits its turn too, its word found in the text as it then is.
`tests/editor_keyboard_owner_browser.mjs` proves it with replies held 500 ms in Chrome, with touch
and mobile emulation, and in Firefox; `tests/editor_carried_keys_browser.mjs` presses caret keys
between typing and a deletion, and `tests/editor_completion_keys_browser.mjs` types while a
completion's reply is held, Strong, Undo, Cut, deletion by word and Ctrl+A among the keys, in both
browsers.

### The field's text

With EditContext the field holds exactly the text this keyboard typed at the caret since it was
placed, already in the source, so a phone's keyboard can read, correct and delete it. Each change is
a real edit, once: added text typed at the caret, removed text Backspace per grapheme, a correction
Backspace for what differs and the rest typed, in the field's order. The field empties when the
caret moves other than by this keyboard, on losing focus and after a word deletion; an update out of
step refuses visibly and empties it. A composition the page gives up writes nothing,
and says so unless Escape ended it. The Firefox
textarea empties after each commit (`tests/editor_phone_keyboard_browser.mjs`).

### Composition and platform input

Preedit is transient and never mutates source; neither the field's text nor a composition end grants
commitment. Composition captures one publication-bound selection or, begun while an edit lands or
spanning an adoption, none, its committed word going to the continuation; stale, cancelled and
unsupported sequences refuse. The page's frame map arriving meanwhile only paints the same selection
in its frame: the composition goes on, unless the map refuses that frame. Source composition while
an acknowledgement is awaited is deferred visibly; preedit cannot attach to a superseded projection.
Platform input is positioned by native caret geometry. Simulated composition is not proof of desktop
IME behaviour: desktop IME tests need fresh operator consent, and no ordinary test or launch tool
changes keyboard or IBus state ([VALIDATION](VALIDATION.md)).

### Selection by unit

On page text a double click selects a word, a triple click a paragraph, Ctrl+click (Cmd on a Mac) a
sentence; presses within half a second and 4 pixels with no edit between them are one multiple
click, also where the page is drawn anew between them or the first one leaves an empty paragraph
whose settings go with that (EDITING "Settings before any text"), and a drag or Shift+click after
one extends by its unit. The unit is kept with the caret shown, as its column is, so a publication
of the same revision (pages left pending completed, [PUBLISHING](PUBLISHING.md) "Pending pages")
puts back the selection with its unit; an edit ends it (`app/evaluated_preview.js` `keepUnit`,
`tests/editor_pending_pages_browser.mjs`). Keys follow Word: Ctrl+Shift+Left/Right by words,
Ctrl+Up/Down by paragraphs (Option on a Mac), empty ones too, never into another text and from the
last to the text's end, Ctrl+Shift+Down to each paragraph's end, Shift+Home/End to the line's edge,
Ctrl+Shift+Home/End to the text's edge, Shift+PageUp/PageDown a view's height, Ctrl+A the text the
caret stands in, whose edges are those of its first and last paragraphs, with text or empty: a
story's own, or in a note that note's alone ([EDITING](EDITING.md#ranges-across-targets)). Units
come from the native index ([selection units](OUTPUT.md#selection-units)), so they hold in frames,
threads, turned groups, cells, notes and shaped frames
(`tests/editor_selection_units_browser.mjs`). The highlight is one rectangle for each run of a
selected line. On a line mixing directions it covers exactly the letters selected, with a gap where
letters side by side on the page are apart in the text. Selection and Find ask the reader for the
pages in view and one on either side. The selection also keeps the pages of its two ends. As the
view moves, `textLayer` in `app/native_geometry.js` draws newly visible highlights and removes
distant ones. Pending pages gain their highlights when complete. Ctrl+A leaves the view where it is,
also when it waited for the text's last page. The first Ctrl+A in a publication
can still build the movement index for the whole text. The work to draw the selection then depends
on the pages in view (`tests/editor_selection_highlight_browser.mjs`,
`tests/editor_long_selection_browser.mjs`).

### Touch selection

A finger follows Android's text fields (`app/native_touch.js`): lifted within 10 px before 500 ms it
places the caret; held still 500 ms it selects the word; moving first it scrolls, two pinch. The
selection is the page's own (`user-select: none`, no callout); a range has a handle at each end,
dragged to the nearest stop and scrolling within 32 px of the window's edge (`touch-action: none`).
The page's own menu offers Cut and Copy; paste is the keyboard's
(`tests/editor_touch_selection_browser.mjs`).

### The caret

The page's caret is its own layer (`app/native_caret.js`) on the engine's caret line, snapped to
device pixels, about one CSS pixel wide and never under one device pixel, as tall as its run's
ascent and descent. On a turned line its centre runs between the two native endpoints, including
both directions of a quarter turn in a table cell. It blinks with a 530 ms phase and soft fade (a step under reduced motion; View ›
Steady Caret stops it), glides 60 ms along its line while typing or deletion moves it (View ›
Animate Caret, off under reduced motion), moves at once on a click, an arrow, a new line or an
edit that replaced a selection (to the removed text's start, as Word does), and is never hidden
while a typed key is on its way. While an edit lands it holds a step back against the typing, at
most until the second it waits for the edit ends, then stands where the page placed it. Text of
more than one character sent at once (a paste, a keyboard's correction, a composition's words)
puts the caret at its end, a line or a page away: the caret is hidden from the edit's dispatch
until the page places it there, then drawn there in that frame, and the view stays where it was;
if no place comes within that second (a refused edit, a lost reply) it is drawn where the page
has it (`tests/editor_paste_caret_browser.mjs`). The keyboard leaving the page's text (a handle
pressed, a panel's field) hides it in the next frame, and its coming back shows it, as the page's
pane says (`data-input-focused`). Source's caret follows the same settings.

At a soft line end (a wrap between words, or a word hyphenated there, as "auc-" | "tion" in the
Balanced columns example) one position has two places: an arrow onto it, Home, Shift extending and
a click on the next line put the caret at the next line's start, where typing appears; End or a
click at the line's end put it after the line's last character. Typed, the character lands at that
position and the caret is drawn right after it (`tests/editor_caret_affinity_browser.mjs`).

A document has its caret once its first page is ready (`apps/editor/src/core/load_caret.ts`, at
the adoption that makes the page editable): typing needs no click. A document this tab had open
before goes back to where its caret last rested, in view, when its text is still the text that
place was taken in (the same length and SHA-256, the place kept as UTF-16 source offsets in the
tab's `sessionStorage`); any other, or a place that no longer resolves, starts at its first text in
page order, and a place on a page still pending is shown once that page is. What is typed or given
while the place is found waits for the caret there, in its turn: the page has the keyboard, with no
caret in it yet. A press on the page ends that wait and places its own caret; the keyboard taken
elsewhere ends it too, and the caret then comes without it. The place is mapped by the worker (13
`reveal_source`) once typing rests or a caret the person placed stays half a second, again on the
page that replaces the one it was asked on, and kept when the tab is hidden or left and before
another document replaces it, never while typing. The keyboard comes to the page with that first
page only: not after a press or Tab elsewhere while the document loaded, not from an open dialog or
a form field, not while the editor's window is in the background (the page's sandboxed frame takes
the focus only from the editor's focused window or a press of its own), and not on a touch-only
device, where the caret shows and the on-screen keyboard stays down. A document with no editable
text has no caret and the keyboard stays where it is. A reconnection keeps the person's caret.
`tests/editor_load_caret_browser.mjs` proves it on both routes.

The view follows the caret the person moves, as Word's does: a caret key (arrows, Home and End,
Ctrl+Home and Ctrl+End, PageUp and PageDown, Shift extending), a carried one once it lands, an edit
typed on the page (text, Enter, Backspace, Delete), Undo and Redo, Find and Show on Page scroll the
page's own window the least that shows the caret, or a selection's moving end, with about two lines
round it, clear of the rulers over the view's edges, across pages and at any zoom; PageDown and
PageUp move it about the height the view shows by lines, the view going with it, and on the story's
last line PageDown takes it to the story's end, on its first PageUp to its start. The caret is placed only on an exact page, so a key that reaches a page
still pending (PUBLISHING "Pending pages") is handed to the editor, which asks for the page it
reaches alone and then makes the move or deletion; one still waiting once that page came is not
made. These are Ctrl+Home, Ctrl+End and Ctrl+A when the text's edge may stand on such a page, any
pending one before its first known place or after its last (the document's first or last page is
asked for, and while the edge stays unknown twice as many from there as are exact: `pendingEdge` in
`app/evaluated_preview.js`), PageUp and PageDown when their view's worth of
lines goes on to one, an arrow or a deletion that passes one, and Right onto the end of a line whose next line stands on one. What
is typed after such a key lands after it. A pointer press with nothing typed between drops the key.
A press on a pending
page waits in the same way, and what is typed after it lands where it puts the caret; so does a
selection dragged onto one, which then follows the pointer on. PageDown and
PageUp keep their column across the completion.
A page that lands late undoes nothing the person did since. What puts in, takes out, joins or moves
content (typing, Paste, Cut, Delete, inserting an object, a note, a page or a break, Merge Table
Cells, Undo and Redo), moves the caret or shows a place (Find, an outline entry, Show on Page)
brings the view to it wherever it is pressed; what turns the paragraph or text already there into
something else (a heading, a list, code), sets how it looks or a setting does only by a key pressed
on the page, so Ctrl+B brings a scrolled view back and the toolbar's Bold leaves it. Each asks once,
as it is pressed, however late its page lands and though the pages left pending are completed before
the view has moved, and a wheel, scrollbar or touch scroll or a zoom after it ends the asking
(`litrynView` in `app/evaluated_preview.js`, `shows` in `commands/registry.ts`). A scroll the browser
reports in the frame the asking began was made before it or by it, and a page frame that takes
another's place stands where the editor put it: neither ends the asking; a caret taken away (Escape,
a press on no text, Document Settings) stays away. Add Page shows the new page and Undo of an object
the object, by the same rule; an object drawn or dropped on the page stands where the person looks
and asks for nothing. Nothing else scrolls: the view stays where it was put until the person next
asks, through the landing of what they typed before and the completion of pending pages
(`tests/editor_completion_keys_browser.mjs`), and an edit made in Source leaves the page's view be
(`tests/editor_caret_view_browser.mjs`).
`tests/native_caret.mjs` and `tests/editor_selection_delete_browser.mjs` (a selection by click, keys
or drag deleted by Backspace, Delete or Cut, in ragged and justified text, on both routes) prove it.
The one typing-rest signal (`apps/editor/src/core/typing_rest.ts`) rests 400 ms after the last typed key (at
once for a caret-only key or a press); blink, Properties' reading, Source's problem marks and what
mends a problem settle on it. `tests/editor_typing_feel_browser.mjs` holds keys against
`apps/editor/typing-budget.json`, whose `--write` only lowers
([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#typing-latency)).

### Pinch zoom

A touchpad pinch, Safari's gesture events or Ctrl+wheel zoom the page, never the interface
(`apps/editor/src/ui/canvas/pinch.ts`): the drawn page scales about the pointer, and 150 ms after
the gesture rests the editor's zoom (10% to 800%, bounding every zoom and fit) redraws sharp with
the point kept under the pointer; `litryn-view` messages keep caret, input and glyph tiles on the
scaled page ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#owned-presentation-reuse);
`tests/editor_pinch_browser.mjs`). One pinch is judged by its events' own times, not by when the
page took them: an event made within 150 ms of the pinch's latest one goes on with that pinch,
though a page held up meanwhile (a publication landing) rested it before taking the event, and the
pinch ends on the page point it began on, which a rest at a scale where the page could not scroll
so far (or scrolls by whole pixels) would otherwise have moved.

### Find

Source Find uses CodeMirror's search (case, whole word, Replace), counting at most 10,000 matches
(`+` when capped); replacements are ordinary ChangeSets in the shared queue and history. **Find on
the page** (Ctrl+F, Ctrl+H with Replace) sends every literal source match, once per publication and
query, in one request (125 `find`). The count is every match whose two ends the text holds, in one
story: a byte of text written as it reads, an escape's or an atom's edges, never inside a command's
name, an option or a comment; it is read from the held text and the composition's lines, not
from pages, so it is the same whichever pages are exact and does not change as matches are visited.
A match on exact pages is highlighted (`findHighlights`) from the stop nearest its start at or
before it to the one nearest its end at or after it, on the lines its ends stand on: a match of some
of a ligature's letters highlights their share of it. For a match one of whose ends stands on a page
left pending the reply names that page, and Enter and Shift+Enter, reaching it, request the landing
view and find again; a match in overset text, which no page shows, is selected in Source and the
count reads "in overset text". The whole control without plan stores, and verify beside the route,
read every stop instead: an end is held where a text cell's source span holds it (all of a cell
whose source is as long as its text, else its edges), its stops the nearest such outside it. Replace
writes the current match and Replace All every counted one, each one ChangeSet and Undo step,
refused when the text changed since. The bar keeps the keyboard through both; the page's caret then
stands after the last match replaced, where typing goes on once Escape has returned the keyboard to
the page. The matches of a publication that lands during a step or a replacement are found when that
is over, and Escape meanwhile ends it.

### Structure on the page

How writing commands ([LANGUAGE §8](LANGUAGE.md#8-writing-details)) behave under the caret:

- A quote's paragraphs are typed into, deleted in, broken, joined and formatted like a `\block`'s
  wherever the quote is written; a heading's body is edited with the same proof as a `\format` body
  ([EDITING](EDITING.md#formatting)). Text before and after a block inside a paragraph is typed into
  in place, and the caret crosses the block as a paragraph boundary.
- Scripts are typed into, and Backspace works at their edges, as in `\strong{…}`. Type → Superscript
  (Ctrl/Cmd+Shift+=) and Subscript (Ctrl/Cmd+=) put a selection in a script of their kind, in the
  place of one of the other kind round it (`m^{2}` becomes `m_{2}`), and chosen again leave it in
  neither. A script in a script is written in Source and edited like any other. An edit that would
  join a `^` or `_` to a `{`, making a script of a group, refuses.
- A drop cap's letters keep their caret stops at the cap's edges; typing before them or deleting
  them makes the next letter the cap. Not implemented: the caret's height at the cap, which is its
  first line's.
- The caret stands on a first line's styled glyphs; the source holds no formatting there, so editing
  the text moves the styled line with it. A tab keeps one caret stop, whatever its leader.
- Problems on a reference: one asking a number of a target with none (2006) offers to number that
  target (`numbering: arabic` on it), every one of its kind (its `for:` style, a heading's at its
  level) or to show the title; one asking a title (2007) offers its page.
- A [literal body](LANGUAGE.md#literal-text) is typed in as any text. In `\verb` and `\verbatim`
  what is typed stands as it is, the body written as a literal group where its braces would not
  balance, and Enter parts a `\verb` with its paragraph, as it parts any words in a format; prose
  in a literal group the change writes in braces ([EDITING](EDITING.md#prose-in-a-literal-group)).
  A `\verbatim` keeps what it shows exact: a line begun there takes the shared indentation once it
  holds text, as does one holding less that is typed on or joined by a deletion, a line left with
  nothing loses it, and Backspace at a line's start or Delete at its end joins the two lines with
  the indentation between. No caret stands in indentation a listing does not show or on its
  closer's line; where its last line is left blank the closer gets a line of its own
  (`\verbatim{two}` and Enter: `\verbatim{⏎two⏎⏎}`).
- [Inline maths](LANGUAGE.md#maths) is an atom: the caret stops at its edges, typing beside it goes
  into the text, and Backspace or Delete beside it removes the whole construct. Broken across lines
  it is still one atom: no stop inside it, its start where it starts (where the previous text ends,
  or the line's start when it opens a paragraph) and its end where it ends, the caret before it
  never drawn at the start of the line it ends on. Its pieces on each line are one region standing
  for the whole maths: a click on any piece's left part puts the caret before the maths and on its
  right part after it, and a selection holding the maths highlights it on every line. Left and Right
  cross it whole; Up and Down never stop inside it. Its notation is edited in Source. Insert →
  Inline Maths… and Equation… ask for the formula: `\(x^2\)` goes in at the caret, or over the words
  selected, which the dialog shows first, and `\equation{x^2}` after the caret's paragraph.
- At the start of the text after a displayed equation, a selectable drawing, `\contents` or
  `\endnotes` on its own line, Backspace selects that block. Delete at the end of the preceding text does the same.
  The next Backspace or Delete removes the block with the gap to the text where the caret was.
  A click, another key or a changed publication ends that choice. A drag selection deletes only
  the selected content ([EDITING](EDITING.md#the-general-edit)).
- An [object in its line](LANGUAGE.md#anchored-objects) is one caret cell: the caret stands before
  and after it, Backspace after it or Delete before it removes its whole command, a selection
  holding it deletes it ([with a space beside it](EDITING.md#the-space-beside-a-deletion)), and
  typing beside it types into the text there. A copy holding one carries its command ([copied
  source](EDITING.md#copied-source)).
- A figure is no caret position; deleting its source deletes exactly it and leaves the text round
  it.
- Table cells are their text's: typed into, deleted in and formatted (Strong, Emphasis, Strike,
  Underline, a named format) in place, upright or turned, wherever the table is written, as a list
  item's and a caption's text are. Enter in a cell, at the caret or over a selection, writes a line
  break, `\newline`, as one typed there: a bare cell holds no blank line, and a cell's paragraphs
  are written in Source as `\cell{…}`. The empty line a break at a cell's text end opens takes the
  caret (turned as the line before it), and Backspace there removes that break. Deleting a bare
  cell's last character writes it `\cell{}`, whose empty body keeps the caret, as emptying a written
  cell writes `{}`; a bare cell holding no text has no caret. Up and Down step through cells in
  source order. An edit over several cells, or from one to text outside the table, clears them and
  keeps the table ([clearing cells](EDITING.md#clearing-cells)). Turned text takes a caret where it
  stands, its caret and highlights turned with its glyphs as on a path. Repeated header and footer
  rows take no caret; editing the written row changes every repetition. Insert → Table… puts a table
  of the given columns and rows after the caret's paragraph, or in an empty one's place
  ([tables from the page](#tables-from-the-page)).
- A header's or footer's text takes the caret on its page as in Word ([EDITING](EDITING.md#headers-and-footers-on-the-page)):
  a double-click on it puts the caret in that page's copy and dims the rest of the page; a single
  click there leaves the caret where it is, and caret keys stay in that copy. Escape, or a click in
  the page's other text, goes back. Typing changes the one value that page shows, and every page
  showing it follows; `\page-number`, `\page-count` and running heads are atoms. A double-click in
  a top or bottom margin showing none, or Insert → Header or Footer on a page showing none, holds
  a caret there over the dimmed page. The first committed text writes the header or footer
  (`page.type-margin`, the session's `margin-typed`) through the page's ordinary input field.
  The command checks the publication again after waiting. The caret follows the inserted text
  in that page's copy and Escape lets it go. Insert → Header or Footer on a page showing text puts the caret at its
  start.
- A note's text is edited where it is set (an endnote's where `\endnotes` sets it), each edit
  writing the bytes inside the note. An empty note holds one caret line between its braces, sharing
  its line with the label before it. A paragraph holding a note's mark, as one holding a `\ref`,
  takes typing, deletion and Enter beside it, the mark kept whole; the mark itself takes no edit.
- Generated structure's only source is its call, where Reveal goes; Rename id does not apply to it.
- Edit Style's Italic offers **Toggle**, which writes `italic: toggle`.

### Select, then apply

Strong, Emphasis, Strike, Underline and the scripts apply to any selection on the page or in
Source, as Word applies them: part of a word, several words, a paragraph, or across paragraphs, a
heading's among them. Each paragraph's selected text takes its own command, a heading's inside its
braces, joined with one of its kind beside it, so the source stays minimal
([EDITING](EDITING.md#formatting)). If all the selection has the format the command removes it,
otherwise adds it; the button shows pressed, unpressed or mixed. A heading is bold by its style, so
Bold over a heading and plain text shows mixed, and Ctrl+B makes all of it bold, writing nothing in
the heading; Ctrl+B again clears all of it, the heading's bold by `\format(font-weight: 400)`
written over its selected text, as Word clears it. The selection stays, so the same key again takes
the format away; each change is one Undo step. `tests/editor_select_apply_browser.mjs` drags from a
heading into a paragraph and uses Shift+Down across three paragraphs, with Ctrl+I, Ctrl+B, Undo and
Redo, on both routes.

### Values of selected text

With text selected, the Text toolbar and Properties show what the selected words have, not what
their paragraph has: a word's size in a `\format`, in a heading or in code. A field where the words
differ reads **Mixed**; left as it is it writes nothing, and what is set there is set on all of them
([EDITING](EDITING.md#formatting)), so the field then shows that. Over several paragraphs the
spaces, the indents and the leading show the value they have alike, else **Mixed**. At a caret the
toolbar shows what the text typed next there will have ([below](#formats-at-a-caret)), Properties
what the paragraph has.

The reading is part of the paragraph settings (57, `app/live_session_text_values.c`), from the
evaluated text, so nothing is laid out for it. Beside the paragraph's own (`effective`, now what the
paragraphs resolve to alike) it holds `differ`, the names of those they differ in, and `text`, null
where no words are selected and none can be typed:

| Field | Is |
| --- | --- |
| `mixed` | the text properties the words differ in; an object among them and a line's end say nothing |
| `given` | each property that something nearer the words than their paragraph gives them alike: its name, its value as written, where that starts in the source, and whether it is the option of a command (`own`) or a style's |
| `effective` | the family, weight, size, tracking and baseline shift the words resolve to, where they have them alike |
| `caret`, `empty`, `marks`, `idle` | at a caret alone, whose `given` and `effective` are those of the text typed there: that it is one, whether its paragraph is empty, the marks that text will show (a bit for each wrapper), and which of the formats chosen there change nothing |
| `refused`, `problem` | in place of the rest at a caret whose chosen formats cannot be written: why not (`litryn_authored_edit_capability`), or the code of the problem one would be |

A mark (`\strong`) gives its value with no place; a built-in look (a heading's size, a `\verb`'s
face) has neither value nor place, and shows muted, as a paragraph's does. A field that nothing
gives a value shows, muted, what the document writes, else its option's default (`unset` in
`apps/editor/src/edits/style_fields.ts`, held to LANGUAGE §6's tables by its unit test); Balance
ragged lines and Keep with next stay empty then, as a heading's default is another. A field's mark
says which it is: **Written on the selected text**, which its **Reset** takes away, **From the
style …**, **From the selected text** or, where several commands give the same value, **From
several places**.
`litryn.editor_session.formats.*` holds the reading to selections of each kind;
`tests/editor_selected_values_browser.mjs` sets three sizes with the Size field's arrows and reads
the field after each, on both routes.

### Formats at a caret

With the caret on the page and nothing selected, what the Text toolbar, its keys and the menus set
of text is for the text inserted next there, as in Word ([EDITING](EDITING.md#formats-at-a-caret)):
Strong, Emphasis, Strike, Underline, the scripts, font, weight, size, colour, tracking, capitals and
the character style. The toolbar shows it at once, and Source changes only when text comes: typed,
composed, completed or pasted, it takes all that was chosen, in one Undo step with its first letter,
and typing goes on in it. A mark's key pressed again takes it back, as choosing the value the text
there has does. A control's tooltip says what its value is for: "for what you type next", "for the
selected text", "for this paragraph".

When deletion removes the last text using a format, or Enter starts an empty paragraph
after formatted words, the [formats the edit leaves](EDITING.md#formats-an-edit-leaves)
stay pressed in the toolbar. Typed text takes those formats with any further adjustments.
The session signals this in `formats_kept`. The client sends the revision returned by
that edit as the first entry in its list of chosen formats.

Enter takes what is chosen along to the new paragraph's first letter. Scrolling, a panel's reading,
a new layout and a setting of the paragraph (its style, a heading, a list) keep it; a caret move,
Escape, a deletion or any other change before the text drops it
(`apps/editor/src/core/caret_formats.ts`), a value still being read when Escape is pressed too.
Chosen while a letter is still landing, it goes with the letters typed after it. In an empty
paragraph a value is the paragraph's own ([settings before any
text](EDITING.md#settings-before-any-text)), a mark and a character style the text's. Properties
sets the paragraph's values, at a caret too.

The buttons and fields show the caret's reading, part of the paragraph settings (57) and asked with
what is chosen, once the caret has stood 120 ms and typing rests, so a held caret key and typing ask
nothing; while an object is chosen none is read. A choice is read before it is held: one that cannot
be written there is not, and its reason is said. A selection's marks are one question
(`apps/editor/src/core/visual_formats.ts`), asked once for a selection at its revision, and a format
command pressed while it is on its way takes its answer. Selection and caret are named by their
places in the text, so a page completed meanwhile asks nothing again and what is chosen stays
chosen. In Source, a format needs a selection.
`tests/editor_caret_formats_browser.mjs` proves the marks and
`tests/editor_typed_values_browser.mjs` the values, on both routes.

### Drawing on a paginate's page

A drag with Rectangle, Ellipse or Line on a page a paginate generates writes the shape into the
paginate's text as a [free object](LANGUAGE.md#anchored-objects), one Undo step: before the first
character of the line of that text under its top left, or of the line nearest it on the page (by
height, then across), on a line of its own where that line opens its paragraph
([written source](EDITING.md#written-source)), with `anchor: free`, its size as drawn and its `x`
and `y` its top left from that line's column's left edge and top, in half millimetres
([lengths written](PUBLISHING.md#source-ownership-and-editing)). A line drawn across, up or
left is held in that one edit in a `\group(anchor: free, x:, y:, width:, height:)` sized to it, as
the language asks of a line in text. Across a straight side the group holds half the stroke each
way, rounded up to whole ruler steps. The stroke keeps its width (`litryn_publishing_free_graphic`). It then moves with that line. A line whose start the source does
not spell (a list marker, a generated number, another file's text), that stands in a turned cell or
that is literal text (`\verbatim`) is passed over. On a page holding no line of the text it goes to
the text's first line, and in a text holding none after the free objects it starts with, on a line of
its own inside the braces. The keys pass it by there, as it takes no room
([objects standing free](EDITING.md#objects-standing-free)). A picture placed there with Image goes
the same way, by the same rule and the same one insertion (`litryn_live_free_anchor`,
`litryn_publishing_free_image`): `\image("file", anchor: free, x: …, y: …)`, the width dragged or
its natural size for a click, naming the file the document already gives its bytes or the `images/`
file the editor acquires for them, once. Frame refuses on such a page, naming Page › Add Page. The
shape drawn or the picture placed is then the selection, as a word processor selects what was just
drawn: Properties offers its wrap and paint at once. The session's answer names it by where it wrote
its call ([Objects in text](#objects-in-text)), a line's group by the group's; a line whose end is
later dragged so is named by where its source edit wrote the group (`commands/text_object_choice.ts`
`lineInText`: that edit's acknowledgement names the call it wrote). A press made before the shape is
chosen is the choice instead. A press on the page's own paint, not on a handle or other layer the
canvas draws, ends that choice and goes back to the Text tool, the caret it places taking the text
again (`ui/canvas/smart_press.ts` `releaseInText`). On a paginate's page, where such a press always
places the caret, it does so with Select whatever is chosen, and before the shape just drawn is: a
shape drawn first in a blank document, then a press beside it and typing at once, puts the words in
the text.

### Lines between objects

A line's ends go to objects or to places ([LANGUAGE](LANGUAGE.md#lines-between-objects)). Its two ends
have a handle each (`ui/canvas/line_ends.ts`).

- **Tying an end.** An end dragged within eight pixels of one of the eight points round an object's
  box goes to that point; elsewhere inside the box it goes to the object; anywhere else to the place.
  While the button is down the object is outlined and its point marked (`ui/canvas/line_target.ts`).
  Objects in a group are offered one by one, the group is not; an artwork's use, which has no handle
  of its own on the page, is chosen under **From** or **To** in Properties. An object that both ends stand inside
  of takes neither, so a line drawn over a backdrop stays free of it. Draw line follows the same rule
  for both its ends.
- **What is written.** One edit, the `tie` action of the page's tree (`litryn_publishing_tree_action`):
  `from:` and `to:` in place of `x`, `y` and the record, or those again for a place. An object without
  a name is given one in the same edit. Deleting an object turns the ends tied to it into places, and a
  name changed changes in every `from:` and `to:`.
- **Right angles and labels.** The handle on the piece after the first turn writes `turn-at:`, a label
  dragged along its line writes `label-at:` in whole percent. Properties' **Line** section sets these
  and the other options (`ui/properties/line_rows.ts`) and leaves out the rows the line has no use for.
- **A tied line is not moved whole**: where it goes is the objects' doing, and the refusal names the
  object.
- **A label is its line's one child** in the page's tree: moved, copied, ordered, grouped and deleted
  with it. It has no row in Layers, and a press on it chooses its line. Enter or a double click on a
  line, or **Add Label**, puts the caret in its label, writing an empty one first where it has none
  (`ui/canvas/text_entry.ts`); **Remove Label** takes it out with its options. In text a label is
  typed in Source, where Add Label puts the caret.

`tests/editor_tied_lines_browser.mjs` checks these on both routes.

### Objects in text

Native paint names each object written in text, including a painted `\figure`, by its story and its index among
that story's figures (`data-object`), and a free one with what Select may do with it (`data-free`:
`size` or `move`); the session finds it again in the current publication by that name: two shapes
spelled alike, or written one after another where no text stands between them, are each the one
asked for. With Select or the Text tool, a click on an object in text selects it and opens Properties on
it, as a click on a page's object does. Each object standing free in text takes a box over its paint,
on any page (a repeated row's copies of one take none), shown as [Selection and
geometry](#selection-and-geometry) says. A press selects the object and opens its controls, and the
same press drags it. One made while a change or a publication is on its way chooses the object in
the publication the session settles on, refused only where that holds no such object; a choice
asked after it, or leaving the object, takes its place (`commands/text_object_choice.ts`).
The selection toolbar and Properties share the X and Y fields for a free object and the
Width and Height fields for an object with its own size; a line, which runs to its end (`to:`),
has none. Each field uses the same
`object.set-in-text` command, bound to the selected object's document. The toolbar works with
Properties closed. During the drag the paint and handles follow the pointer. Both views preview each literal length
from the original anchor on a step of its own unit, negative positions included, and leave
unreadable expressions as written. A rectangle or ellipse drawn directly also previews changes in size.
Escape or lost capture cancels the gesture and restores the original values and paint.
Release sends one command, one Undo step, and writes whole steps of the unit the call uses
([lengths written](PUBLISHING.md#source-ownership-and-editing)); where that is no change, nothing is
written and the object goes back. The new publication supplies the exact values, including any
change of anchor. The session's answer names the object it wrote by
where its call then starts in that revision's projection (`written_object_start`), and the canvas
chooses the object of exactly that revision's publication whose call starts there, so one carried
to another line or paragraph stays chosen; a later revision shown first, a choice made since, or a
start no one object holds chooses nothing (`ui/canvas/history_follow.ts`). An anchor set in
Properties and a drop into text name it the same way. A move the session refuses puts the object back,
its paint, its box and its outline where they were, and the canvas line says why (`free_handles.ts`
`finish`; a line held in a group likewise). During the read, retained handles for that selection
are inert; its dimension fields stand as they were and in use, a field keeping the keyboard and
what is typed in it, its selection too, and a write naming the object and document shown, which
the session checks; read, a field not being typed in takes its new value, and a reading without the
object closes them then (`in_text_geometry.ts` `watchFree`, `kit/field.ts` `typedIn`). Where its own
options size what it draws, its box has eight grips, at its corners and the middles of its sides, as
InDesign's have (a side shorter than three grips takes none at its middle): a rectangle or ellipse
drawn directly and a group (its width and height, and `fit: stretch` where it fits nothing, so what
it holds takes the box dragged, as a page's group fits its children); a bare image or an artwork's
use, whose proportions are kept unasked (its one written length, its width when it writes none); and
a line drawn directly, whose two grips are its ends (its `x` and `y`, its `to:`). Which it is comes
from its command, read as the next paragraph says, so Select reads the objects in text once a page
it shows paints a free one; unread, the box takes the eight grips. A grip moves the sides it holds,
the opposite side fixed; Shift keeps the proportions by the larger of the two scales (a line its
direction), and Alt sizes about the centre, the opposite side moving as far the other way. A grip
dragged past the opposite side turns the box over, drawn there with a positive width and height, and
a line's end goes where it is dragged; one left with no width or height, or a line with its two ends
at one point, draws a line or a dot there and refuses on release. A line written in text has a size
of its own only running right of and below its start ([LANGUAGE](LANGUAGE.md#anchored-objects),
3310), so a line's end dragged level with, above or left of its start is written as the language
asks: one source edit holds the line in a `\group(anchor: free, x:, y:, width:, height:)` sized to it
(its stroke's width across a straight side), the group taking the line's anchor, place and wrap and
the line keeping its look (`edits/line_group.ts`, `object.line-in-group`); a line writing a length
other than a plain one is refused there, to change in Source. Line draws from where the drag began
to where it ended, in any direction, previewing the line itself while it is drawn, at least 1/16 inch long (`canvas.draw-line-too-short`): on a
page as drawn, and in text across, up or left held in a group the same way, which the session writes
with the line, one edit and one Undo step ([Drawing on a paginate's page](#drawing-on-a-paginates-page)). Otherwise the canvas sends the grip and the pointer's exact displacement (`free_move`); the session
works out the new place and size from exact lengths. A resize keeps the anchor while a
move may change it. Shift projects a line's displacement onto its direction. A path, which its points size, and a visual call, which takes no option, only move. An `x` or `y`
written as a name or a share of the line refuses, as does a size that would vanish. A move that
leaves its anchor paragraph anchors it again, as InDesign's anchored objects follow a drop: when the
line of its page's text nearest its new top left (by height, then across, as drawing places a free
object) belongs to another paragraph than its anchor's and is another line than the one nearest it
before the move, its whole call goes to the start of that line as a drawn one does, its `x` and `y`
written from there, one Undo step, and Show in Source finds it there. A move inside its paragraph,
or one that keeps it nearest the line it stood by (a nudge along it), changes `x` and `y` alone, and
on a page holding no line of a paginate's text it stays anchored where it is. A click on a box, or a
drag, selects that object.

A figure has a click-only box in Select. A solid outline shows the selected object, also when a
key or Layers chose it. The session lists its picture's command and options beside its own
(`picture`), and Properties shows both: Anchor, Align and Span are the figure's, Width, Height,
Alternative text, Fill and Stroke its picture's. The Outline's form names it by its ordinal in the
document (`figure-set`); the story's object index and the index of the picture clicked with the text
tool (`data-figure`) can both differ from that. The Outline shows that picture once the page is up to
date, never refusing the click for coming early (`outline_panel.ts` `figureClicked`), so the form
stays on it, unless a press or a key comes first; the release of a drag, which went a sixteenth of
an inch from its press as the canvas's drags do, clicks no picture (`outline_mount.ts`). A draft
without a picture stays in Outline.

Delete or Backspace on a focused box or its Layers row removes that command in one Undo step.
The action bar's Delete uses the same `object.delete` command for objects in text and on a page.
A selection made in Layers holds the exact rows on that page; Shift+click or Ctrl+click (Cmd on a
Mac) on a page object adds its row to it, or takes it out, and the page outlines every row chosen.
An object shortcut reaches the page keymap while a background read holds the same source
and publication. A stale handle or a drag blocks it. Group selects the group it made once
its publication shows it. Delete checks the whole selection,
including locks on descendants, before asking for one page-tree edit. A selection of several rows
has no editable single-object fields.
In a line it goes as its selection does, a [space](EDITING.md#the-space-beside-a-deletion) and a
format it stood alone in with it. Standing apart it leaves a blank paragraph, except that a free
object takes its separating blank lines. A key beside a figure without a caption
can first select it [from the text](EDITING.md#the-general-edit). Only the next deletion of that
same selection can also take the intervening gap. The session checks the publication and the exact
remembered source range. Escape cancels the choice.

**Contents** and **Endnotes** in Layers select the written `\contents` or `\endnotes` command.
They have no box or drawing options. The list's first placed line gives its page. A list without a
placed line has no page row and can still be chosen from adjoining text. Only a direct command in
the document's own story qualifies. The session numbers it after the story's drawings by its
occurrence in that publication. A new publication clears this choice. Deleting the command keeps
the headings and notes that supplied its entries. A note left without a collector is a problem.

**Objects this file does not write**: one a command's call draws in text with no source of its own
(the `doc.figure` and the `doc.rectangle` the Generated report's `\section` returns), and in a book
every object of another file's text. The page names them as it does written ones, with `data-made`
and never `data-free`, whichever file of the book is open. The session lists each apart (`generated:
true`), keyed the same way, with a command's name (`command`) and where that command is written: its
bytes in this file (`source`), or the other file (`file`), as File › Dependencies names it. The
command is the one whose call makes the object, read from the occurrence tree by the object's own
chain of parents (`litryn_live_listed_object_next`): the nearest call the source writes, so one that
another command's call makes is named by that outer call, as the `outline` query names a figure. An
object another file's text writes itself is named by its own command. The entry grants nothing:
every command that changes an object (moving, sizing, its options, its wrap, deleting it) refuses
one this file does not write, in the session, by its origin. Its box is click-only, as a figure's
is: a click (with Select, or with the Text tool on a drawn shape's paint) makes it the selection's
subject (a `made` subject) and draws its outline, with no grip, and says nothing. Properties shows
it as **Object**, its **Command** section *Made by* and the command's name, which, where this file
writes it, is pressed to select the whole call in Source, as View › Show in Source does; otherwise
the section names the file ("Written in lib/part.litryn, another file of this book."), and Show in
Source says to open it (`ui/properties/made_properties.ts`). Delete or Backspace on its box, or on
its row, sends nothing and says where it changes. A press on something painted that the session
lists nothing for says `canvas.made-by-document` ("The document makes this object itself."), the
last resort, never silence; the quiet canvas journey fails on it for every shipped example.

With Select, other objects written in text that do not stand free take a box over their paint too:
a click selects it, and a drag carries the box with the pointer while the drop caret shows the text
position under it (the page's `dropAt`, which leaves the caret and the selection as they are), as
Word moves a picture in line. The press takes the keyboard at once, so the text's caret goes with
it. A box's drag, free or not, is the canvas's carried press (`waiting_press.ts` `pressHandle`):
a press made while a publication is on its way waits for it, as a page object's does, and a
reading of the objects in text that lands mid-drag draws the handles anew and takes the drag up
where the pointer is, never ending it. A release on text sends that position (`text_object_move`), and its
whole call moves there as written, its anchor kept, one Undo step: an object in its line leaves the
space that would stand doubled behind; one on lines of its own (`above`, `top`, `bottom`) takes its
blank line with it and stands parted from the text where it lands, a blank line before and after
it, the space there going. A release where no text stands says so and sends nothing.

Once the objects in text are wanted, when Layers is first shown, one is first chosen by its box or
Select shows a page painting a free one, the app reads the objects of its stories (`text_objects`,
the `model` slice's `textObjects`, keyed by document, revision and publication), and again whenever
pages paint after. Layers and a selection also ask on pages without drawings. Layers lists under **In
text** those whose line stands on the page selected, which the object chosen in text makes its own,
each named by its command and where it stands (`Rectangle · free`, `mark · in its line`); choosing
one, in Layers or by its box, makes it the selection's subject (an `in-text` subject: its story and
figure, read again under each new publication, cleared when that publication no longer holds it).
Its row's menu (Shift+F10) and View › Show in Source select its whole command in Source. Properties
shows, for that subject, its Anchor, its X and Y when free, its Align and Span on lines of its own,
its Width and Height where its options size it, a picture's Alternative text, with **Decorative
image** for one that says nothing (`alt: ""`), Fill and Stroke for a drawn shape and its
[text wrap](#text-wrap), each as it writes it or empty (a shape drawing its default outline shows
that black muted in Stroke, the reply's `outlined`). Shapes written alike share one drawing.
Each shows that drawing's default line, including a figure's picture. An artwork's name
or a command producing a drawing has no Stroke field of its own.
A committed field writes that one option with
what goes with it (`text_object_set`, `src/object_options.h`), one Undo step, and Undo restores
every byte:

- an image and an artwork's use are sized by one length, so a Height given takes its Width's place;
- a `\group` with no box takes both lengths, in proportion to its size as shown, and `fit: stretch`;
- a new Anchor converts the object: free or in its line drops `align` and `span`, leaving free drops
  `x` and `y`, in its line drops its wrap's options, and above, top or bottom parts it from its text
  with a blank line on either side. Freed from lines of its own, it takes the one blank line after
  it away again (before it, last in its text), which parted it from its text; any more blank lines
  stay, and so does one beside an object that stood in its line;
- an Anchor or an Align that is the object's without writing it takes the option out.

The session reads the call as changed in a text of its own, inside what holds it, and refuses a
problem that it did not have before (`litryn_source_trial_text`): the field says that problem and
nothing is written. A drawn shape needs its width and height, while an image or a use emptied of its
size takes its natural one. **Float**, on the action bar and the Object menu while an
object in text is the subject (pressed for a free one), converts it as Anchor does: a free one into
its line, any other free, one Undo step. Freed with no X or Y given, by Float or Anchor, an object
stays where it is painted: its call goes to the start of the line nearest its top left, with the
blank line parting it when it stood on lines of its own, and its `x` and `y` are written from there;
where its page holds no line of a paginate's text it stands at its line's start.

### Text wrap

How text wraps the object chosen is one reading (`textWrap`, `commands/text_wrap.ts`), alike for an
object on a page, a decoration's entry and an object in text: its kind, its side, its gap as its
option writes it, and why a choice cannot be made. Properties' **Text wrap**
(`ui/properties/wrap_rows.ts`), the toolbars (`ui/shell/wrap_tools.ts`) and **Text wrap** in the
Object menu and a right click's show it, and each choice is one edit and one Undo step, through
`object.wrap` on a page and `object.set-in-text` in text. **Side** shows only where text stands
beside the object and **Gap** only where text is kept clear of it. The chain beside Gap opens a
field to each edge, inside and outside where the document's pages face, and closed again gives every
side the top's gap.

A choice the object cannot take is disabled and says why under its label, before it is chosen: in
its line an object wraps no text, a figure's text runs above and below it, and text follows the
shape only of an object on a page, whose node says whether it can (`wrapOutline`). What a choice
writes is [PUBLISHING's](PUBLISHING.md#the-page-tree).

## History and scheduling

### Typing and Undo

History decides typed text's Undo steps from the typed characters alone, however keys arrive. Typed
insertions of one typing run, each where the last ended, are one step until a word ends: spaces and
punctuation after a letter join it, the next letter opens one; a batch holding several is that many
steps in one commit. The first key over a selection opens the run with the replacement, so one Undo
restores the word typed over. Undo of the first word in an empty paragraph takes its first
letter too and restores any `\blankline`. The run continues inside the formatting of its first letter
([Formats at a caret](#formats-at-a-caret)), joining that step. When a batch writes formatting
around several words, the first step writes both ends. Undo of later words leaves that
formatting intact. Undo and Redo with no step to take are disabled and their keys are silent
(`tests/editor_load_caret_browser.mjs`).

A step closes at any other change (deletion, Enter, paste, formatting, a panel command), at Undo,
Redo, save and export, and at a new run: the client names each typed command's run (`typing`, a
positive integer on `source` and on `visual` but Enter), the page's and Source's apart, and starts
another at every caret or selection move, focus change, paste and composition, whose commit is a
step of its own. Queries, renders and refusals leave the run. An insertion holding a line break is
not typing. Letters are Word_Break ALetter, Hebrew_Letter, Katakana, Numeric, ExtendNumLet, joiners
and marks, and Other scalars past Latin-1 outside the punctuation and symbol blocks
(`litryn_unicode_word_typed`). On the page a character the source spells otherwise (`\x`, `\space`)
cuts the step where its spelling stands, and a word that [spells the run's last spaces
anew](EDITING.md#literal-spaces) goes on in their step; an insertion spelled otherwise, or not at
the run's end, opens one.

The visual queue offers a prefix of waiting inputs with the edit at the current caret.
`following.count` gives the number offered after the first. A move, a selection, a command,
a word deletion or a change of action separates offers. Only the acknowledged prefix leaves
the queue, including when a late reply finds the inputs in recovery. A proposed deletion
range can already include extra presses. They stay pending until that edit commits.

For pastes, `following.inputs` holds the corresponding text and optional copied source in
order. Typing, chosen formats and switches between plain text and copied source separate
offers. The host writes all text, then all source. Offsets in each start above zero, increase
strictly and end before the corresponding byte count. Both the count and the offsets belong
to the command identity for replay. The worker [checks each input and the resulting
insertion](EDITING.md#pasted-text). Each paste keeps its own Undo step.

For Enter, Backspace and Delete, the count records more presses of the same key. At a bare
empty paragraph at the closing brace of a direct story, the native planner can extend an
Enter or Backspace over a [proved run](EDITING.md#empty-paragraphs-and-blocks).
Every publication follows the caret while keys wait, subject to the same
scroll and focus rules as a single press. Each Enter keeps its own Undo step and the
caret on the new marker, including the intermediate steps of a single transaction.

Backspace or Delete held is one step: a typed deletion at or round the place of the newest step of
typed deletions joins it, one Undo restoring both (`litryn_source_history_prepare_deleted`), so the
last letter goes with its line or its formatting in the same step. A deletion after typing, typing
after a deletion and a deletion that also inserts open steps. Past the history's limits a typed
command is a step of its own, not refused.

### No blink while a change lands

A drawing, move or resize commits once, on release, and the page stays as the gesture left it until
the page that paints the change replaces it, in the same frame: what Draw drew stays on the page
(`draw_tool.ts` `afterimage`, taken with the page it stands on, or at once on a refusal); an object
moved or resized keeps the outline and grips its drag left, a text frame's outline too, while its
change waits its turn behind a reading and until that page comes (`object_gestures.ts` `commit`);
the page's edge and the baseline grid are drawn again on a page shown before its graph is read
(`overlay.ts` `standIn`); and an object in text keeps its outline through the change, then on the
new page around the same object until the selection is bound to it (`in_text_handles.ts`
`inTextOutline`). The native page itself is replaced, not patched, on each publication.
A drag draws the object's own paint (`drag_paint.ts`): a move, and a picture's resize, through a
transform; a rectangle or an ellipse resized by moving its outlines' points (`outline_points.ts`),
so its stroke, dashes and round corners are as wide in the drag as after it.
`tests/editor_free_line_browser.mjs` checks every frame from release to the new page, and
`tests/editor_publishing_browser.mjs` (`canvas-drag-held-page-*-second`) a frame's outline while its
change waits behind a reading held.

### Pages: text flows and pages

Pages lists pages under their owners (`ui/pages/page_list.ts`, `page_row.ts`). The editor calls a
`\paginate` a text flow. Its pages, including pages written in its text, stand under a button
reading "Text flow · name · N pages" (`pages.group`). For an unnamed flow the editor uses its
number, as in "Text flow 1 · 3 pages". The button folds the run away (`aria-expanded`) and
opens the flow's menu (`pages.flow-menu`), which offers Text Flow Settings… (its first page chosen, so
Properties shows the flow's page settings), Move Text Flow Earlier and Later (the whole paginate,
one Undo step), Decorations… and Add Page. A page the flow makes is read-only: its menu offers Go to
Page and the same flow verbs, and no Delete. A designed page stands under its own head and its menu
offers Add Page, Delete Page, Move Page Earlier and Later, and Decorations…. The page chosen
in Pages follows the focus end of the current text selection or the selected object. A caret kept
for display during a refresh grants no such choice. The Page menu names the owner it moves or sets
(`commands/object_commands.ts`), as in "Move Text Flow Earlier · guide". Delete names the page by
number and is available for a written page, including one written inside a flow. Add Page chooses
the new page once its publication arrives, unless the person has made another choice. Add Text Flow
places the page caret in the new text. The source and LANGUAGE use `\paginate`.
Folding is the panel's view, kept per document while it is open, never source.
The thumbnails drawn are those of the rows in view, found by halving as the list scrolls or changes
size (`ui/kit/rows_in_view.ts`): a row out of view costs a frame nothing.
`tests/editor_text_flow_browser.mjs` proves it on both routes.

### One tool for text and objects

The Text tool reaches objects as Word, Canva and Figma do, in Write and in Design. Each shape and
picture, on a page or written in text, takes the Select tool's handle there too
(`ui/canvas/frame_tools.ts` `installReach`), pressed, while it is not chosen, only where it paints:
its fill, its stroke and four pixels either side of it at any zoom, and the part of a picture that
shows, within every clip that cuts it (`quiet_handle.ts` `paintHits`). Text wins wherever it is
inked under the pointer: in those pixels about a stroke a press on a glyph's run is the text's
(`textOwns`), so a click on the words beside a small or hollow object in its line places the caret,
and one inside it, where no glyph stands, chooses it. A press there chooses it,
its outline and grips drawn and Properties on it, and the caret goes; the same press drags it, its
own paint following the pointer all through the drag, and the release makes one edit, one Undo
step, the Text tool staying. A click on text inside or under an unfilled shape not chosen places the
caret; once chosen, the shape takes a press anywhere in its box. Its grips size it, the arrows move
it (Shift by an eighth of an inch, Alt with them sizes it from its bottom right), and Delete removes
it, as with Select, and the status bar gives the chosen object's gestures and keys in place of the
Text tool's. Escape, or a click in text, gives the caret back: Escape on an object in text
puts it just after the object's call, past the calls of objects written straight after it, else
just before it (`object.leave-in-text`), and keys typed on the page meanwhile wait for it. An
object standing in its line follows the pointer too, the drop caret showing where it lands (see
[Objects in text](#objects-in-text)); a figure's click shows its Anchor and Align.
A press in a text frame painted above the object stays the text's, so a click between the lines of
a frame over a background box places the caret and never takes the box; there the pointer shows the
text cursor. Alt with the press chooses the topmost object there, the box behind the text included;
Layers chooses any object. An object, a page or the document chosen takes the choice from the text:
its caret goes, and so does one that an Undo given before or letters still landing bring
(`ui/canvas/page_text.ts`). Escape in a frame's text chooses that frame (the page drops its caret as
before; text still landing lands first); Enter or a double click on a chosen text frame goes back
into its text. Shift, Ctrl and touch presses stay the text's. An object on a hidden or locked layer
is not reached. The decision reads the page's paint geometry and the frames' paint order; while
typed input lands the choice waits for it. `tests/editor_smart_select_browser.mjs` proves it on both
routes, and `tests/editor_layers_browser.mjs` the choice in Layers.

### Object menu

A right click on an object on the page, or the Menu key or Shift+F10 on its focused handle, selects
it and opens its menu (`canvas.object-menu`, `ui/shell/object_menu.ts`): the commands of
`objectContextMenu` in `commands/menus.ts` (Duplicate, Delete, the Object menu's order, turn and
group commands, Float in Text and Show in Source), each labelled, keyed and run by the registry as
the menu bar's are. It offers only what the selected object takes now: an item the Object menu would
show disabled, and a separator left with nothing on one side, are left out (`offered_items.ts`),
so an object in text offers Delete and Show in Source but no stacking. Escape gives the keyboard back
to the object's handle; a choice made with the mouse gives it back to the page. A right click on
text opens the text menu (below).
`tests/editor_object_menu_browser.mjs` proves it on both routes.

### Text menu

A right click on a page's text opens the text menu (`canvas.text-menu`, `ui/shell/text_menu.ts`),
at the caret or selection the page holds: Cut, Copy, Paste and Select All; Strong, Emphasis and
Underline (shown disabled, saying why, until text is selected); Link…; Edit Link…, Remove Link and
Open Link when the caret or the selected words stand in a `\link`, and the table commands in a
`\table`; the document's paragraph styles; and Show in Source, each from the registry
(`commands/menus.ts` `textContextMenu`, `linkContextMenu`, `tableContextMenu`). The menu bar, the
toolbars and this menu read what stands round the caret from one place, its paragraph's reading
(`model.paragraph`, op 57; `commands/text_state.ts`), and never from the source again. A link a
script makes is none there. Cut, Copy and Paste are also in the Edit menu, the link commands in
Insert. They run the page's own clipboard route: the page's text input takes the keyboard and the
browser performs its Cut, Copy or Paste there, so the clipboard event the page hears is the
browser's own, never a forwarded one. A browser that keeps its clipboard from menus (Chrome's
Paste) refuses that, and the item reads "Paste (press Ctrl+V)" and the notice names the keys;
nothing is written. The session writes every change of a link ([Links](EDITING.md#links)). Link…
and Edit Link are one dialog, which shows the target of the link round the caret to be changed; a
web or mail address typed without its scheme (`www.example.org`, `name@example.org`) gets it. Open
Link opens an address in a new tab and names an id instead. Select All selects the caret's story as
Ctrl+A does, through the page's caret route. A right click is a press the page takes as any other
(`menuPress`): at once, or behind what was typed or pressed before it, in its turn. Outside the
selection it first puts the caret where it was pressed, as Word does; on the selection, as the text
then stands, it keeps it. The menu asks for its turn in the right click's own task, so it comes
after that press and before any key pressed later, and is built from the place the press chose;
Escape before then gives both up, the caret staying where it was. Shift with the right click keeps
the browser's own menu, as Google Docs does. `tests/editor_text_menu_browser.mjs` proves it on both
routes.

### Tables from the page

A table is written and changed from the page as a word processor's is (`commands/table_commands.ts`).
**Insert → Table…** asks for the number of columns and rows in separate count fields
(`ask.columns`, `ask.rows`). Both start at 3. Columns take 1 to 20 and rows take 1 to 50.
A refusal keeps both numbers and returns the keyboard to the count to correct.
The first row is a header when there is more than one row. Each cell has a word to type over,
with the first one selected. A table that would end its text is followed by an empty paragraph
(`\blankline`), a place to click and type after it.

The text menu and the Type menu offer in a table, and nowhere else, Insert Row Above and Below,
Insert Column Left and Right, Delete Row, Delete Column, Delete Table, Header Row, ticked while the
table has header rows, Keep Table Together, ticked while it stands whole in a column that holds it,
Merge Table Cells with text selected there, and Turn Table Cell, which opens the four ways a cell's
text can stand, the one it has ticked. Each is a change the session
makes (113, `src/table_edit.h`) of the innermost table the selection stands in, planned from the
rows and cells the engine reads there: it writes the bytes it changes and no others, as one Undo
step, and leaves the caret in the first new cell, or at the text of the cell that comes to stand
where one went. It acts on every cell the selection takes something of: with text of two rows
selected, two rows go, or two are put in.

- A new row or column has empty cells (`\cell{}`). A cell spanning the place where it goes grows by
  it, and one spanning what is deleted narrows; a cell that goes on below a deleted row then stands
  in the row under it, and a row left without a cell of its own goes too.
- A row put above or among the header rows is a header row too, and one among or below the footer
  rows a footer row: `header-rows` and `footer-rows` follow each row put in or deleted. Header Row
  writes `header-rows:` for the first row, or for as many as a cell of it spans, or removes it.
- Keep Table Together writes `keep-together: false` or, where a style or the text around the table
  writes that, `true`; it removes the option where the table needs none to stand as it is to.
- A new column is as wide in `column-widths:` as the one it is put beside, and aligned in
  `column-align:` as that one is; a deleted one takes its width and its alignment with it. One value
  alone stays, being every column's.
- Merged cells become the first one, what each held a blank line apart.
- A turned cell takes `rotation: 90deg`, `180deg` or `270deg`, counter-clockwise, a bare one written
  as `\cell(rotation: …){…}`; Upright takes the option away. What was selected stays so.
- A comment beside a `\cell` is no part of it and stays where it stands. A row written as one literal
  group (`\row[[A | B]]`) is one cell, which stands as `\cell[[A | B]]` once a column is put beside
  it.
- Delete Table takes one of the gaps beside the table with it; the caret stands in the text after
  it, else in the text before it.

A refusal writes nothing and says what to do (`edit_refusal`): in no cell, or merging text of one
cell; merging header or footer rows with others; a table with a problem, such as rows that do not
agree or text beside a `\cell`; a number of rows or columns given by a name or a calculation, where
it would change; widths given by a name, which other tables may use; the only row or column, Delete
Table naming the way; and, by the problem it would be (3155), turning a cell that holds a list, or
by a quarter one that holds a footnote or a drop cap.

On the page **Tab** selects the next cell's text as it shows, in its lists and scopes too, and
**Shift+Tab** the previous one's, across rows; Tab in the last cell adds a row and puts the caret in
its first cell. Tab is the page's alone (the `page` key scope) while the page holds the keyboard as
a text does, which it does once the keyboard comes to it otherwise than by Tab from another control,
or a key other than Tab is pressed at its caret (`ui.ts`): a person moving through the controls with
Tab passes through the page and is never held there. Source keeps Tab for its indent. In a list item
Tab and Shift+Tab move the item [a level in or out](EDITING.md#levels), elsewhere Tab writes a tab
(`\tab`); F6 moves the keyboard off the page.

### A change pressed on an object

A change the person makes to an object follows one rule (`commands/pressed.ts`): a Properties field
(`object.set`, `group.set`, `object.transform`, `object.wrap`, `object.appearance`), an Object menu
turn or flip, Duplicate, Delete, the Layers verbs, from the menus, the action bar, canvas keys or
Layers' own buttons, and every change Layers writes by the keys it shows: Rename, Move by, Move
into, a drag of a row or a declared shape, Convert to Path, Place on Page and a use's inputs
(`commands/object_actions.ts`). So do Pages' Add Page and Delete Page, an object drawn or a picture
placed with a drawing tool, Properties' Replace, whose file goes to the picture that opened its
picker however long it is chosen and read (`publishing.ts` `keyed`), and Problems' [Bring onto
Page](#objects-stay-on-their-page). Layers keeps the rows it drew, so a press on them never waits for
a reading to show them again, and they stand while one is dragged, a later reading's being drawn as
the drag ends. A change waits for what is in flight and for the reading at the session's revision (one
the page has in flight is waited for, and one refused for work that came meanwhile is asked again
once that work has landed), is planned there by the key the field, menu, rows or page showed, and is
written on that object at that revision, whatever was read or selected meanwhile. A relative change (a quarter turn, a flip, Bring Forward)
is worked out on the object as that reading has it, and Delete Page deletes, and Add Page adds
after, the page its key names there. It is refused, asking to select the object again (a drawing:
to draw it again), only where a key holds for one tree shape (`#N`, an ordinal name such as
`@frame2`) and may now name another object: its tree changed shape, or the reading it was pressed on is no longer held,
so nothing proves it; Delete never deletes a guess. A page's ordinal name (`@page2`, `@paginate1`)
is numbered against the pages, paginates, artworks and spreads alone, so text typed meanwhile that
gives a paginate another page leaves it naming the same page. An object or page gone by then is
said to be gone, and one the object no longer takes (a group field on what is now a picture) is
refused. What Layers decides (a locked layer, one object to select) it says under its list; the
session's refusal shows on the page's line, and a value a field or Place on Page asked that the
session refuses also says under the list what it takes.

Choosing an object follows the same rule (`commands/object_pick.ts`, `ui/canvas/object_picks.ts`):
the Text tool's press on an object, or Escape in a frame's text, made while typed text still lands,
and Review's **Select Frame** always, wait for what is typed or queued and for the reading at the
session's revision, then choose what they name there: the object pressed, by its key, or the frame
the story then runs out of. A press while nothing typed lands chooses at once. A key that may now
name another object asks to select it again, and a frame gone is said to be gone; neither is refused
because work is in flight. A story's row in Advanced publication chooses that story's controls so
too, once the reading at the session's revision has it, and a page's row in Pages, or its menu, its
page; while the page's own typing lands, Properties still refuses a press, which would take focus
from the page.
An entry pressed in the Outline, on its row, in its menu or beside a reference to it, is selected
once what is on its way has landed and the outline of what the page then shows is read
(`ui/pages/outline_reading.ts`), never refused for coming early: the entry with its id, or else the
one whose call the pressed one's is, followed through the one stretch in which the two sources
differ (`edits/outline_entries.ts` `entryNow`). One whose call the change took says so, and of
several pressed the last is shown.
While the page composes a story again, its row in Problems and in Advanced publication stays where
it stood, the same element with its button enabled at the rows end, where the rows words do not
move it, marked as being read (`aria-busy`, muted) and claiming neither fits nor overset until the
page answers (`ui/pages/story_capacity.ts`), so a press on it lands and waits as above.

`commands/object_fields.test.ts`, `object_tree.test.ts`, `object_actions.test.ts` and
`ui/canvas/object_picks.test.ts` hold the reading, or what was typed, open while the selection
changes; `ui/canvas/draw_tool.browser-test.ts` takes a drawing on its own page moved, on the page
under it, or on none, and `ui/properties/image_fields.browser-test.ts` a file chosen after the
selection moved. `tests/editor_changes_while_typing_browser.mjs` draws a rectangle while typed text
gives its paginate a page before the one drawn on, and presses Add Page, places and replaces a
picture and deletes a page while typed text lands (every reply held 600 ms): each writes exactly
what was asked after that text, and one Undo takes back that change alone.

### Undo and Redo of an object

Undo and Redo of a step that changed an object, on a page or written in text (a move, a resize, a
conversion of its anchor, Float, a Properties field, a Layers arrangement, an object drawn or
placed), select that object and scroll the page view to it, as Undo of typing leaves its caret in
view. The session marks such a step (`history_object`, beside the restored interval) by the kind of
command that made it; once the publication of the restored revision is read, the editor selects the
object whose source holds that interval, the smallest that does, found by its owner in that
publication: a frame, drawn shape, image or group by its page tree node (a group as a press on its
page chooses it, [above](#groups-on-the-page)), an object in text by its call
(`edits/history_object.ts`). A step that moved objects past each other, holding no one object, keeps
the selected one when it is among them, else takes the first. Nothing is chosen by where anything
was painted. A step that removed its object leaves the selection as it is, and so does any pointer
or key pressed after the step before its object is found: the person's choice stands. The page view
shows the object's handle, else what paints it, else its page (`ui/canvas/show_object.ts`),
centring it in a view that shows none of it and moving one that shows part of it the least that
shows it whole (the view less its scroll bars), and leaves the panels as they are; the source pane
selects the restored interval as for text.

### History and checkpoints

History is bounded by application policy to 1,000 complete entries and 32 MiB; the footer says when
the oldest steps were discarded. Inverse coordinates account for preceding deltas, equal-position
inverse insertions are canonicalized, and reservation, pruning and redo replacement are prepared
before commit; a no-op or refusal keeps redo; Undo and Redo are new transactions with new revisions.
Saved and exported checkpoints compare exact retained bytes, not revisions: export reserves one
snapshot before a file write, which `mark_snapshot` makes the saved or exported checkpoint only
after the frontend reports completion. At most one unmarked snapshot and two checkpoints are kept; a
second export supersedes an unmarked ticket; stale tickets refuse.

### Source queue

One mutation is in flight; up to 256 source transactions of any length may await acknowledgement,
each relative to its acknowledged predecessors. Consecutive unsent typing, backward or forward
deletion of one kind, selection and focus compose into one ChangeSet; the in-flight command is
immutable; paste, composition, selection motion, focus changes and other kinds separate batches.
CodeMirror has no history of its own. Native paint is stale and noninteractive until the source tail
and its render are current. A mismatch or lost response keeps the draft and enters explicit
recovery. What is typed in Source while a visual command, an Undo or a Redo is on its way is held and
written after its answer ([One keyboard owner](#one-keyboard-owner)). An answer that writes several
places over with as many lines as before changes each line where it differs, so a caret or a selection
between the places stays in its text; a selection inside what is written over becomes the caret after
what stands there now (`core/source_projection.ts` `upright`). There is no semantic merge, guessed
inverse or concurrent writer.

Trusted visual literals, Enter, Backspace and Delete may queue outside the replaceable frame.
Each dispatch needs the fresh, uniquely relocated caret of the uninterrupted chain. Typing
and [consecutive pastes](#typing-and-undo) each use about 64 KiB per turn. A larger input goes
alone. Deletion keys may join adjacent edges in one target into a range deletion. The queue
holds neither document offsets nor future stops.
A selection moved by anything else, a document change or a missing relocation breaks the chain,
keeping unsent intentions for recovery apart from acknowledged bytes ([One keyboard
owner](#one-keyboard-owner)): Problems shows their text first, to copy, until the person dismisses
it or opens another document. A press or a caret key can still open a pending page. It cannot
replace that text or start a chain of edits while recovery holds it. Source composition during a
continuation refuses. The visual queue grows with the input up to the host's storage and exact
count limits. An entry holds one intention
or a counted run of the same Enter, Backspace or Delete key. A word deletion,
move, command, paste or direction change starts another entry. The queue records structural
keys as counts, opening a new entry before a run could overflow the exact pending count. The offer uses one byte for the number
of additional inputs. Dispatch takes the waiting prefix up to that
limit without waiting for another key. A range deletion still follows at most 256 target-local edges
at a time. At a paragraph boundary the worker must prove each additional structural
edit. Only the acknowledged prefix leaves the queue, even if its receipt arrives
after interruption. Recovery preserves runs, with optional `extra` counting presses
after the first, so interruption and download never expand a hold into an array.

A page with transformed frames is ready once its revision's graph gives their matrices. An edit
needing frame coordinates waits for them. The placement of a figure or anchored object inside text
does not move the frame. Neither input nor caret drawing waits for a graph on its account. A key nothing can take, a
click on an unplaced page and a submission the host finds stale each refuse visibly; no key is
dropped. Dispatch is one at a time; a request made meanwhile is served after.

### The host's state

`preview` is `current` when the served publication was composed at the current revision with the
current trust, else `outdated`, or `untrusted` awaiting trust; a render of the story shown (a
completion, a page asked for) keeps it `current` while it is made. An untrusted document composes with
each Lua call a stand-in until Trust's render makes the trusted publication current. A document with
problems composes and is current, each problem standing in and boxed on the page with its quick
fixes ([LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins)), as is one with an option, declaration
or page object in error (left out, listed, boxed) or a paragraph that cannot take its lanes or span
(set without them); the status bar counts problems, with no banner. "Preview out of date." with
Retry shows only while the shown publication is not current and no update runs: an engine or
transport failure, or a problem refusing the whole document (class `document`).

Undo and Redo go in the order pressed: each press is taken at once and waits for typed input, the
queue, a query, a render and the press before it, one render following the last; work in flight
never disables them, nor an Undo not yet answered Redo (`presses` in `core/session_command.ts`). A
Trust press also waits, reading “Trusting after this update…”; it trusts the source shown when
pressed, unacknowledged input included, since trust is bound to the Lua bytes
([LANGUAGE](LANGUAGE.md#9-scripting)); source changed meanwhile refuses it. In source composition or
disconnected, Trust is disabled and its label says until when.

### Rendering ahead

Render eligibility follows [source
scheduling](TEXT_COMPOSITION.md#source-scheduling-and-reader-storage). A typed command whose render
will be eligible at once is one exchange: its request names `render: { sections, base }`, and the
response (`application/vnd.litryn.exchange-v1`, `apps/editor/host/exchange.mjs`) sends the `reply`,
then the `render` or the `update` against `base` as `update.bin` would send it, or `refused`, each
part when ready. The page adopts the reply, then the render while still busy, so nothing reaches the
host between them; the installation checks the carried update's headers and base, else asks
`update.bin`. A carried render grants nothing a render does not; a failed or empty command carries
none; a response lost before the reply is replayed, one broken after it leaves the render owed; each
part has a 30-second deadline. The three reads share one abort controller. Each arms its
own timer and clears it on success or failure, including when a replay is needed.
Each part and its source delta are checked before reading the next part. A malformed
part ends the stream, releases the reader and cancels outstanding delivery without
waiting for the peer to close. The page and service worker share one request channel
owner. A failed send, unreadable message or invalid stream frame ends delivery and
detaches the abort listener immediately. The state check (5 seconds) and a separate publication fetch (15 seconds) use the same deadline owner
(`apps/editor/src/deadline.ts`). A missed update leaves the render valid and allows a separate
fetch. `LITRYN_RENDER_AHEAD=off` on the native host is the same-build
control (`tests/editor_update_host.mjs`).

### Adoption and presentation

Candidates are staged and adopted as [OUTPUT](OUTPUT.md#browser-and-live-lifecycle) and [owned
presentation reuse](TEXT_COMPOSITION.md#owned-presentation-reuse) say: native geometry loads before
retired paint is replaced, at most one candidate and one displayed publication exist, cancellation
revives nothing, and a failed load is reported. A publication the shown frame cannot take, the first
one included, is painted in the next frame, hidden beside it, which then takes its place; that frame
belongs to no publication, so a newer one takes it as it stands, its shell loading or loaded. The
candidate holds callbacks into the displayed reader only until it takes over the reused pages or is
cancelled. Only adoption calls them.
An installation reads no layout after it writes the pages, in the editor's document or the page's,
nor anything after it before the frame lays them out: the shown document's view stays where it
stands, nothing reading or setting its scroll (another document's pages open at their top); an
input or frame focused already is not focused again; the caret's reveal, the touch handles and where
the editor put the view are read in the next frame, before it draws, and the input's place for the
platform once that frame has laid the page out, never among its steps before, one of which moves
the caret's layer (`tests/editor_layout_reads_browser.mjs`, whose watch, `tests/layout_reads.mjs`,
wraps every property that reads layout).
During a continuation the retired frame keeps its
caret or range as inert paint until the fresh frame is ready, its authority retired at once; clicks
in it interrupt queued input. Source-focused adoption never focuses the document sink. The CSP
allows `wasm-unsafe-eval`, not eval; assets stay local and manifest-bound; packets have no cap
([sections](TEXT_COMPOSITION.md#bounded-installation-sections)). Prepared paint is reused only as
[metadata binding](TEXT_COMPOSITION.md#current-metadata-and-resource-binding) allows (`reusedKeys`,
`retainedPaintCodeUnits`), owned paragraph plans only under exact input equality
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)). Status queries use
a constant-size summary, overlays stage only touched pages, performance marks keep no text
(`tests/editor_repeat_browser.mjs` with `LITRYN_REPEAT_PARAGRAPHS`,
`editor_prose_capacity_browser.mjs`). The line breaker does no emergency character wrapping; the
browser never inserts newlines, clips or shrinks native text.

The repeated-key journey holds Enter from the blank starter through at least
50 pages and deletes back to the original source. At 32 ms per key it checks
the last page before reversing. At 16 ms it switches straight to Backspace
and holds it past the start. Both passes check the visible caret, Undo to
the full source and Redo to the blank page. Another pass holds the first exchange
through 300 Enter presses, reaches at least 30 pages, deletes them and immediately
repeats the cycle without an intervening Undo, Redo or wait for the blank page.
The final Undo checks the complete second run. A final key checks continued editing
(`tests/editor_repeated_keys_browser.mjs`).

A document opens at Fit Page: the widest and the tallest page whole in the pane, by their paper: what
stands off a page changes no scale. The zoom follows the pane, there or at Fit Width, as Source opens
beside the page, the splitter moves or the window changes, until the reader chooses a scale, which
stays until another document opens. A pane that only loses height, as Problems opens under it, keeps
its scale
(`apps/editor/src/ui/canvas/page_scale.ts` `zoomFit`). Zoom and scroll survive publication with no
unscaled intermediate. Zoom scales the SVG viewport, never CSS zoom (which Firefox leaves out of its
SVG screen transform), keeping the caret in view, as a visual edit does: a caret in sight keeps its
place. With none (Open leaves none on a touch screen) a scale or Fit width
keeps the first lines shown in sight (`keepView`): the top edge of the topmost page whose top edge
is in sight stays where it is, from its left end when that is in sight too, so that a page growing
wider than the window keeps its lines' starts, else from the view's middle across; with no top edge
in sight the view's middle stays. A pane the zoom follows scales the pages by the same rule. A pinch
keeps the point under the fingers. Ctrl++ and Ctrl+- step the zoom from anywhere in the editor, the page's text and every field included, and the browser
never zooms the interface: `+` is any key printing it but Equal (the keypad's, or a layout's own +
key, as Danish and German have), `-` any key printing it. Equal is Subscript at a caret and
Shift+Equal Superscript; where no caret is, both zoom in ([the command
flow](#the-typed-command-and-event-flow); `tests/editor_pinch_browser.mjs`). Toggling Source, Fit
and an accepted zoom return focus to the caret; zoom and pane resizing never reflow content; the
pointer is never hidden. The status bar's activity shows after 100 ms and holds across a burst with
a 250 ms quiet interval; beside the name the document says [how it stands to its
file](#application-and-files), the footer “In-memory document” unless disconnected.

## Files, recovery and serving

### Application and files

The header filename is host metadata of at most 128 UTF-8 bytes bound to the document and lease. The
`rename` route checks the revision and a decimal `nameVersion`, replays only an identical last
request and changes no source, history, publication, saved identity or file; New and Open reset it,
reconnect keeps it, Save As adopts the chosen file's name unless the person renamed meanwhile. Open
validates bytes before replacement and runs no imported Lua without consent. Save As writes an exact
revision-bound snapshot and says Saved only after a successful close; Download records an export,
never a save.

Beside the name the document says how it stands to its file, by the one reading New, Open and
leaving the page use too (`apps/editor/src/state/standing.ts`): “Saved” or “Exported copy” while its
text is what the last Save or Download wrote; while nothing in it has changed, “No file yet” for a
new document, a template or an example and “No changes” for an opened file; else “Unsaved changes”,
the only ones asked about before they go. The host tells an untouched document (`untouched`: `new`,
`opened` or null): its history stands at the start with no step dropped, and no project file was
supplied since it began. An `open` that does not say where its bytes come from is null, as a
restored recovery copy is; a file of a book opens with what its book has.

Save and Download of the source need no engine, and wait for nothing before they begin: the press is
refused only while a character is being composed (`commands/document_commands.ts`). With the session
well the file holds the session's own export, made once the keys typed on the page and the source
typed behind them have been sent. When the connection is lost, or that and the export do not answer
in ten seconds, the page writes the text Source shows (`apps/editor/src/core/kept_source.ts`, its
bytes `kept_bytes.ts`, which Node runs alone in the hosts' tests): the bytes of the snapshot that
text was made from with every edit made to it since, so a byte no edit touched is the file's own. A
change the session made and Source could not take is no part of it and is never worked in by
comparing texts. Should the edits not lead to the text shown, that text is written all the same,
with the line ends and unreadable bytes of the snapshot where both have the same ones, and otherwise
the message says that these may differ. The message says who wrote the file, and quotes or names
what it lacks: letters typed on the page that no reply confirmed, deletions and line breaks made
there, a command whose answer was lost, the change Source could not take. Problems keeps those
letters to copy, as it keeps typing that reached no place: while the engine may still answer they
are marked not yet in the document and go by themselves once they land; if the session is lost first
they stay, as for an engine that ended. The document stays unsaved, so leaving it asks first. A
project is packed by the engine: it is refused then, naming the source's Save.

One file is written at a time, and a save asked for meanwhile says so; everything else goes on. The
file holds the document as it was when Save took it: an export and the project packed of it are one
turn of the session, behind which what is typed waits. Only the document and the text written count
as saved: with another document opened meanwhile the message says which one the file holds, and
leaving the page asks until the file is closed, however the document stands
(`tests/editor_save_overlap_browser.mjs`).

The local host serves only bounded capability routes with Host, Origin and CSP
protections and no browser-supplied paths. Other programs' formatting in a paste, collapsed formatting state,
cross-authority navigation and colour-managed commercial print are outside the editor; PDF/X-4 is
its press format.

### Browser-owned execution

The browser package runs `litryn_editor_worker` in a dedicated Web Worker with pinned PUC Lua 5.1.5,
called, not piped: `apps/editor/browser/engine.mjs` hands each frame to `litryn_worker_request`,
which writes the whole response before returning, the session persisting between calls. Tabs are
independent; a service worker restart cannot create a second journal.
`apps/editor/browser/start.mjs` replaces `window.fetch` so a request for one of the tab's engine
routes (`apps/editor/browser/routes.mjs`) goes to the engine with the service worker's method and
content-type checks, the answer carrying the requested `url` since publication transfer refuses
redirects. `apps/editor/browser/service.mjs` is the release's service worker and a stateless route
for the publication frame's navigations, forwarding only to the matching tab.

Packaging binds module, Wasm and inspection hashes, the module checked against its script's hash
before instantiating. The pinned Tinos faces (`fonts`) are checked and written into the module's
file system before `main`. The maths face (`mathFont`) is fetched when a document first holds maths;
one that cannot be had leaves maths refused, asked for again when the browser is back online. A
[catalogue](LANGUAGE.md#font-catalogue) or release fallback family is fetched the first time a
document names or needs it and kept offline; text whose family cannot be had is set in what stands in
for it, a located `missing font`, and the family asked for again when the browser is back online. A
language's hyphenation pack
(`policies.hyphenation`) is fetched when its text first hyphenates ([packs on first
use](TEXT_COMPOSITION.md#packs-on-first-use)): a language without one has none (4041), one
unfetchable or failing its digest leaves text unhyphenated (4042), retried on `online`; a script's
word list (`policies.words`) likewise, its absence breaking only at spaces (4066). Nothing uploads
source or evaluates without trust ([VALIDATION](VALIDATION.md#browser-owned-engine-1)).

### Serving the browser app

`node apps/editor/build.mjs … --browser` writes the app as a static host serves it
(`apps/editor/served_form.mjs`): every loaded file also under a hashed name (`app.js` as
`app.<first 16 hex digits of its SHA-256>.js`; a `chunk-*.js`, named by esbuild's hash of its
content, under its own name) served
`Cache-Control: public, max-age=31536000, immutable`; `index.html`, `manifest.json` and
`browser-service.js` under their names, `no-cache` with their digest as `ETag`; Brotli and gzip
copies of a file compressing by a twentieth or more; `release-HASH.json` listing a release's hashed
files. A Wasm module with a custom section refuses the build.

`browser-service.js` serves the page and its files from its release's cache, filled as files are
fetched and, once the page is editable (or after half a minute), with the rest, so repeat and
offline visits start from it; offline, the app starts only once the whole release is held.
Hyphenation packs and word lists are held once fetched, unless File › Keep All Languages Offline
holds all. The Language lists offer every language of the release by name and tag ([language
tags](TEXT_COMPOSITION.md#language-tags)), marked `hyphenation` or `no hyphenation`,
`lines break between words` and `held offline`. A new release installs as a new worker that fetches
all its files first and takes over when no page of the old one is open. A page starting from a held
release first asks the host for a newer one: it fetches the host's `manifest.json` past its worker
and compares it with the held release's, which names every file of the release and, by its SHA-256,
the worker's own code (`serviceWorkerSha256`), so a release that changes only the worker changes the
manifest too. Only when the two differ does it ask the registration (`registration.update()`), whose
check a browser holds back a second or more; offline or unreachable, the held release starts. A
page the worker does not control (a reload that bypassed it) asks the registration at once. When
there is a newer release and the page is the only one open, it says _Updating
Litryn…_ while the new worker fetches its files, and starts again from the new release, never from
the held one: one reload after a deploy is enough, whether or not the host kept the old release.
With other pages open (a window another opened counts; frames do not) it starts the held release,
which they keep. The old worker answers or ends every request it routes: a request whose page has
gone (reloaded or closed) ends, and a page whose engine could not start answers 503, so no open
request keeps the old worker busy and the new one waiting (Chrome activates a worker that skipped
waiting only once the old one is idle). A page the worker does not
control (a reload that bypassed it) asks to be, and is claimed before its pages show. A page starts
only from its own release's manifest, served by its worker or fetched with it from the host, listing
every hashed file the page names; a page and manifest of two releases (a first visit racing a
deploy) load once more, then say so. A start that cannot complete says why; a page never mixes
releases.

A host keeps each release reachable while a page may hold it: hashed files are immutable and
additive, a deploy replaces only files named without a hash (`index.html` last), and
each hashed file stays at least 30 days after the last release naming it was replaced
(`tools/release_files.mjs` `deploy`, recording `releases.json`, and `prune`). A 404 or 410 for a
hashed file means the release is gone (a network error means offline): the service worker calls
`registration.update()` and tells each page once, the feature degrades with its usual problem, and
the page shows message 4068 with **Save** and **Reload**, which keeps a recovery checkpoint first
when recovery is on; nothing reloads by itself. `tools/editor_browser.mjs` serves this form on
loopback, checking every copy against the manifest; `/browser-service.js` keeps root scope.

### Local recovery

Local recovery is opt-in. A checkpoint copies `Snapshot.source` raw bytes after native
acknowledgement only, never drafts, intentions or preedit, and changes nothing else. IndexedDB
`litryn-source-recovery` keeps at most eight versioned records without eviction, a fresh random
owner and record per tab and document or re-enable; one write and one waiting snapshot bound the
pipeline. Each transaction checks the expected token, owner and generation, Discard the observed
token; completion means transaction `complete`, strict durability requested, not promised. Failure
stops automatic writes, keeping completed checkpoints; re-enabling forks a record; disabling deletes
nothing.

Version 3 records keep the project's files and the layout profile, read at the exact revision and
again whenever `files_generation` changes, the read waiting out the exchange in flight, never
interrupting input or queueing an edit, and once the source has moved on the newer acknowledgement
reads instead; source has priority, so oversized or unavailable files
give an explicitly source-only checkpoint; a book's file keeps `book`, so Restore reopens it within
its book. Versions 1 and 2 restore as source only. Restore rechecks token and document, verifies
every hash and the profile, and opens through normal Open: a complete matching record as one 86 (a
refused file refuses the Restore, naming it and offering the source alone), others only after
source-only confirmation. Fonts come from the matching host's pinned assets; trust, file handles,
saved state and inspection authority are not restored. Corrupt or incompatible records stay visible,
offering only raw download or Discard; filenames are text, never markup. A lost connection's
recovery is one JSON download: the acknowledged source as base64 and, as separate uncommitted
fields, the draft, unsent batches and visual payloads.

## Browser app structure

The browser app under `apps/editor/src` has this structure; the worker, wire, host and browser
engine are outside it. A module named without a directory is at the top of `apps/editor/src`. Areas
still to move keep their [current owners](DEVELOPMENT.md#browser-owners) ([Workspace
rebuild](#workspace-rebuild)).

### Layers and dependency direction

```text
        main.ts, root/   composition root: creates everything, mounts #app
           │
   ui/ ──▶ commands/ ──▶ core/ ──▶ wire (protocol.ts, transport.ts, publication.ts, …)
   │          │           │
   │          └──▶ edits/ ◀┘          pure source-change builders
   ▼
   ui/kit/   state/ ◀── one writer per slice, handed out by main.ts
```

An arrow is "may import values from"; type-only imports of wire types are allowed everywhere and
everything else is forbidden: core never imports ui or commands, state imports no values, ui never
imports core, the kit imports only itself and the icon sprite, and there are no cycles. Messages may
be imported by edits, core, commands and ui, and so may the engine's generated names
(`host/protocol_constants.mjs`, data importing nothing), as the wire does. A top-level module other than the wire modules is
_legacy_: it may import anything, and no layered module may import it. `apps/editor/src/testing/`
holds test support outside the layer rules.

The wire is `protocol.ts`, `replies.ts` (the [replies](#replies) a query and a lease give),
`transport.ts` (the tab's writer and page identity, exact replay; `request_records.ts` its records
for tests),
`publication.ts` (with `section_units.ts`, `section_ranges.ts`, `section_head.ts`, `sha256.ts`),
`publication_observation.ts`, `section_bytes.ts`, `exchange.ts`,
`native_bridge.ts` and `inspection_reader.ts`. `apps/editor/src/core/` holds the
services ([owners](DEVELOPMENT.md#browser-owners)) and every barrier, each with a `Deps` interface;
`apps/editor/src/edits/` pure functions from source and a selection to `ChangeSet`s and intentions;
`apps/editor/src/state/` the store, slices, selectors, events and `preferences.ts`;
`apps/editor/src/messages/` the catalogue and `say`; `apps/editor/src/commands/` the registry,
keymap, `settle.ts`, `text_place.ts` and `CommandServices`; `apps/editor/src/ui/kit/` the controls
and `apps/editor/src/ui/` the components. The root (`main.ts`, `apps/editor/src/root/`) creates
store and events, then commands and shell, then the legacy `ui` owner and the services (the wire's
transport among them), connecting last, handing each slice writer to its owner.

Core touches the DOM only through elements it is handed: the CodeMirror view and the preview frames
are platform adapters living as long as the session. Services refer to one another through one
record filled in creation order, read when used, never while created (`tests/editor_assembly.mjs`).
The canvas overlay (`apps/editor/src/ui/canvas/`) works from a `CanvasContext` keyed
`document:revision:publication` (`null` while anything is unsettled: a source change composed,
queued or sent, one waiting its turn behind a reading included (the session's `changing`, which the
status shows as updating and the diagnostics' queue counts), a publication on its way, its graph
unread; never for a read that only fills a panel) and reaches the session only
through `CanvasPorts`, which grant nothing: a gesture sends a change with the context captured at
pointer-down, refused when the key no longer matches, and the session checks authority at the write.
The key stands while only a read is in flight (`held`): a gesture under way goes on through it.
The prompt for a drag of a field reading a shared value expires with this key. Accepting it
fixes the fields at that revision. The drag can follow only on the next revision of that
document. The definition inputs keep their drafts on a graph refresh only for the same
document, name and expression.

### One state owner

The store (`apps/editor/src/state/store.ts`) is the app's one read model, plain data in typed
slices; it holds no source beyond the projection, no journal, no undo stack and no edit authority.

| Slice         | Holds                                                                                                                              | Only writer                                                                    |
| ------------- | ---------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------ |
| `session`     | document, revision, name, saved and exported, trust, problems, history, phase, queue, connection                                   | `apps/editor/src/core/session.ts` (via `apps/editor/src/core/store_mirror.ts`) |
| `publication` | id, generation, revision, whether current                                                                                          | `apps/editor/src/core/store_mirror.ts`                                         |
| `model`       | query results keyed by document, revision and library generation, plus the publication for page readings                           | `apps/editor/src/core/queries.ts` and the readers                              |
| `selection`   | the subject (an object by owner key and publication, or text), formats, the page Properties shows                                  | `apps/editor/src/core/selection.ts`                                            |
| `feedback`    | each command's last outcome by owner                                                                                               | `apps/editor/src/commands/registry.ts`                                         |
| `workspace`   | workspace, theme, declaration format, caret settings, source pane, baseline grid, each workspace's rulers and Source wrapping, zoom, collapsed sections, the style being edited | workspace commands, kept by `apps/editor/src/state/preferences.ts`             |

`createStore()` returns a read API and one writer per slice, which `main.ts` hands to its owner
only. The writes of one task reach watchers as one change (`store.transaction` groups writes across
a call); `store.watch(selector, render)` renders only when the selected value changed; components
unsubscribe in `destroy()`. One-shot requests go through `apps/editor/src/state/events.ts`, and a
consumer may decline. Browser-stored state is the preferences' one validated `litryn-workspace`
entry, the embedding licences, the tab's writer identity (`sessionStorage`) and recovery copies
(IndexedDB), never in source or the project.

The selection names owners (object ids, a text selection's native target, page ids), never offsets,
with the publication it was made on; on a new publication `apps/editor/src/core/selection.ts`
re-resolves each owner or clears the selection, never retargeting by offset. The caret
is not in the store (in Source it is CodeMirror's, on the page `litrynPreview.commandSelection`);
`model` entries are written only while their key is current and stand until the next reading;
editing asks core for current authority at the edit. Typing never goes through the store. A change
moving core code or the store runs the responsiveness journeys
([EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md#requirements)).

### Calm while typing

A panel keeps its last reading until the next arrives, then changes in place only the fields whose
values changed: nothing rebuilt, emptied, collapsed or scrolled. A list is keyed on what it shows,
never on the source's revision or the publication: Pages keeps each page's row while its place,
producer, objects and decorations stand (`ui/pages/page_list.ts`); a frame's thread, the page
choices (`ui/kit/steady.ts` `keepOptions`), the Problems list (`ui/shell/problem_list.ts`) and the
Diagnostics line select (`status_lists.ts`) keep theirs likewise. Layers' Shapes and artwork keeps
each declared outline's and artwork's row while it is declared alike (`keyedRows`,
`ui/pages/layer_sources.ts`), so what is typed in a row, the keyboard and a press under way outlast
a change elsewhere, and a row whose outline or artwork is gone (renamed, say) goes with what it
held; Shared values keeps a definition's row while it edits the same expression, and a field's row,
with its Use fixed value, while the field's binding is listed (`ui/properties/shared_values.ts`);
Move Into Group keeps its choice while the same row stays chosen and the group is offered. A state
written only when it changes is never written by a key typed. Properties for text reads the caret's
paragraph at once when the caret moves to another paragraph or the edit was not typed, else once
typing rests (`apps/editor/src/core/paragraph_reading.ts`), and Source's caret's likewise, the text
of Source counting as one paragraph; a reading whose caret moved on while it waited its turn is
never asked. It asks besides for the settings of the story the caret stands in, once at each
revision, which the Story composer then shows without asking
(`apps/editor/src/core/session_queries.ts`). Edit Style's fields stay open on the last reading of
its style after a change, so what is typed or chosen in one meanwhile is written, and Properties ›
Composition's do too: what one is given while its revision is read waits for that reading and is
written once, on what it says (`apps/editor/src/commands/composition_commands.ts`); only a field the
revision writes in a form Source alone edits says so. What a control of Properties, Edit Style or a
toolbar was given stands until it is read back, as long as it shows the same subject: a reading of a
revision before the one it was written at is of what stood there before, and shows only when the
change is refused (`apps/editor/src/ui/kit/field.ts` `keepGiven`, `showRead`); so each step of a
number field goes on from the one before it. What is typed in a field and not given yet stands over
any reading, and Escape gives it up for the last one (`typedOver`). A place in Source is that of the
revision read: Replace with Fixed Value and Show in Source, offered for a field written as an
expression, wait for the reading at the revision shown and act where the expression then stands
(`apps/editor/src/commands/paragraph_settings.ts`). From a key typed on the page until the page with
it is shown the shell stands, and is rebuilt once that is painted, the character and caret first
(`status_schedule.ts`), and at most 250 ms after it was asked for when that page is slower;
otherwise once per task. A closed menu is brought up to date as it opens. What source
commitment decides, the history and with it Undo and Redo, and the work in flight, is copied into
the store at the acknowledgment itself (`store_mirror.ts` `commit`), never waiting for a page's
installation. `tests/editor_typing_calm_browser.mjs` requires Properties for text never to empty,
disable or rebuild a field or show "Reading…" while typing.

The format buttons keep their last reading from the key press through publication
(`state/steady_formats.ts`). This includes a key waiting for a read to finish while the old page
is current. The session counts the key as landing from submission. The page still shows its caret
but cannot offer it to another command. A report of none or busy in that interval leaves an armed
mark pressed and a selection being read still shown. A new reading or the person's own selection
replaces it at once. The editor reads the selection again once the edit has landed.
When one text selection replaces another, the last reading stays visible until the new one arrives.
A format command pressed meanwhile waits for that reading and explains any refusal. Typing adds
Undo steps only, so Redo stays disabled.
`tests/editor_format_state_typing_browser.mjs` presses Strong at a blank page's caret and types:
Strong never greys or unpresses, Emphasis never greys and Redo stays disabled.

### The typed command and event flow

A key, click or menu entry runs a command spec (`apps/editor/src/commands/registry.ts`): an id in
the hook grammar (`format.strong`), label, menu place, keys, context, `available(state)` giving why
it is disabled (its tooltip) and `run(ctx, args)` returning an `Outcome` (`ok`, `refused` with a
reason, or `stale`) that `feedback` holds. Menus, verbs, tooltips and menu shortcuts read the
registry, so a key is written once. The keymap (`apps/editor/src/commands/keymap.ts`) reads
`event.key` for letters and punctuation and `event.code` for digits, brackets, backquote and Equal (with a printed = also accepted for subscript); `+` is any key printing it but Equal. It takes AltGr
characters as typed, and does nothing during a composition (`isComposing`, key code 229) or in the
document name field, but for the keys a browser zooms itself with (Zoom In, Zoom Out, Fit Page and
100%). A key bound to two commands where it is pressed runs the nearer scope's that
can act now (Subscript at a caret, else Zoom In), and when neither can, the nearer, which says why. The page's buttons name their command (`data-run`) and dialog
(`data-close-dialog`).

`run` captures `{document, revision}` (and the publication for page geometry) at the press; core
refuses a stale identity. An outcome stays until its owner's next attempt; queries have no
`feedback` writer. A field's commit is a command owned by the field: a refusal shows in its
section's alert line, and the field goes back to the value in force
(`ui/properties/field_commit.ts`). A menu's item and a toolbar's control have no such line, so they
run their command `aloud`: the [notice](#messages) says the refusal, and a toolbar's field goes back
likewise. A disabled control's key still runs the command, which refuses with the reason. Undo and
Redo (Ctrl+Z, Ctrl+Y, Ctrl+Shift+Z) wait as [the host's state](#the-hosts-state) says; the adopted
`postSelection` is selected and revealed in Source and the publication's relocation places the
page's caret, and the keyboard stays where the press was: a press on the page while it holds a caret
leaves it on the page; a press in Source, or on a page holding no caret, puts it in Source (a
`focus-source` event) ([EDITING](EDITING.md#undo-and-redo)).

### Commands at the caret

Confirming an insert dialog returns focus immediately. A page insert takes a new turn in
the same queue as page keys. It checks the document, revision and source when the turn
starts and holds that turn through the caret reveal. Keys typed after confirmation wait
in order even if the new page appears before the caret. If the page cannot supply a valid
target, the usual input recovery rules apply.

Every command acts from the caret, selection or object where the person works, on the page or in
Source; Source is a second view, never a requirement. Source's alone are the source text itself, an
expression (the page shows its value and offers to fix it), a value holding a comment and a
library's styles. No command refuses because typed input is landing:
`apps/editor/src/commands/settle.ts` waits for it (`input`), the queue (`queue`) and, at the page's
caret, for the page to show that revision (`page`). A format over Source's selection names the
source the session holds. The states of its marks are read from the pages of that revision, so it
waits until those are laid out (`laid`), also right after typing there
(`tests/editor_history_caret_browser.mjs`), not until the page has installed them (an Undo's page
held in `tests/editor_keyboard_browser.mjs`); only the page's own selection waits for that
(`core/visual_formats.ts` `selectionCommand`). A render waiting on the coalescing timer still
counts as pending when a command puts the caret back. A text command finds its place through
`apps/editor/src/commands/text_place.ts`: Source's selection when Source has the keyboard, else the
exact range the worker maps the page's selection to (generated text has none). Insert sends a
session command. For ordinary inserts `commands/structure_commands.ts` supplies the text and
where it belongs. The session finds the place in the document, spells Code and references
itself and returns the selection ([Blocks at the caret](EDITING.md#blocks-at-the-caret)).
A list, quote or heading takes the caret's
paragraph: its own text, inside the bodies around it, so a story's first and last paragraphs
(`\paginate(text){First.` … `Last.}`) convert as the others do, and an empty paragraph
(`\blankline`) becomes one with text to type over. The page uses the selection
the session proved for the new publication. A paragraph made a heading or a list item keeps
its caret after the same words, and a tab or field leaves the caret after it. The
Text toolbar and menus use the same commands' availability and checked state. For paragraph
kinds the current paragraph reading supplies what the selection can become and what every
paragraph already is. List, Numbered List and Quote show the latter as a pressed button or
a tick. Choosing an object clears those marks and the text formats. The Text toolbar's
paragraph style list offers the kinds first, as a word processor's does: **Body
Text**, **Heading 1** to **3** and **Quote** (`ui/shell/text_fields.ts`), each the command of that
name. The list shows the kind of the paragraph holding the caret, **Heading 2** in a level 2
heading that names no style, rather than **No style**. Body Text (`paragraph.body-text`,
Ctrl+Shift+N), Word's Normal, takes every paragraph selected out of its heading, its title or its
quote ([EDITING](EDITING.md#paragraph-kinds)). Document commands refuse while a composition or the
page's input is unfinished.

An insert that needs a value (Link…'s address, Table…'s columns and rows, the formula of Inline
Maths… and Equation…) asks for it in the editor's own Ask dialog
(`ui/dialogs/ask_value.ts`, opened by `commands/asked.ts`), never the browser's prompt; Enter
writes the answer in one edit where the caret was, unless the document changed while the dialog was
open, and Escape writes nothing. An answer that is refused (a size no table has, a formula with a
brace left open, a place that takes no link) is not lost: the dialog opens again with it, the
reason at its field. Increase and Decrease List Level move the list items and headings selected [a
level in or out](EDITING.md#levels), Promote and Demote Heading the headings alone.

Contents, the lists of tables and figures, Endnotes, a table, an equation and a figure follow the
caret's paragraph, or take an empty one's place. Endnote writes `\endnotes` too, at the end of its
text, where none there sets it yet. **Image…** and **Figure…** ask for a file. Image replaces
the words selected in the line. Figure puts the picture in a 3in by 2in box with its proportions
kept. Artwork Figure takes the first artwork the document declares. Both figures leave their
caption selected to type over. A figure written without a picture still prints its caption.
The Outline says **No picture** for that figure.

Refused on the page with their reason: declaring an artwork or editing its body; text on a path or
in a frame flattened to a line; resizing a shape by its segments; decorations by page, and inputs
too long for a field or in another file; copying an object that turns or scales by itself or whose
copy needs artwork inputs, its own story or decorations by page; grouping an object naming its own
layer; moving a paginate with no pages; removing a figure's written span; an id for an Outline
entry other than a heading, figure, table or equation; renaming an artwork story text names. Moving
table cells across rows or columns and splitting a merged cell have no page command; Source does them.

### Messages

A message is **progress** (the status bar's indicator, no sentence), **confirmation** only when the
result is not otherwise visible ("Saved"), **refusal** in plain words saying what to do, beside what
it concerns (under a field or panel; a command's by the caret, the selected object or Source's
caret, else the message line), or a **document problem** (Problems and its count). A command
returns its refusal to the field that asked for it. For menus, tools and keys the same refusal
goes to the notice. This includes drawing on the page and moving a page in Pages.
The status bar never changes height; a message stays until the person acts, another replaces it
or another document is opened (`apps/editor/src/ui/shell/notice.ts`); an alert is linked to its controls; unchanged messages are
not rewritten. The tool's hint and a message in the bar show as many of their sentences, in order,
as its line holds (two lines below 1280 pixels), never part of one and never an ellipsis; a press on
either opens its whole text in a small panel above the bar, which a press elsewhere, Escape or the
same press closes (`ui/shell/whole_sentences.ts`, `ui/shell/whole_text.ts`). Where no sentence fits,
as at a phone's width, the press stays, its mark alone in the bar. An unanswered request is a lost connection (`editor.connection-lost`), and one the
host refuses because its document or revision has changed since (409) was overtaken
(`editor.changed-meanwhile`); only faults reach the console.

Texts live in the messages section of the one catalogue, `apps/editor/messages/*.txt`;
`tools/catalogue.py` writes `apps/editor/src/messages/catalogue.ts`, read by `say(key, values)`
(`apps/editor/src/messages/say.ts`) with keys and placeholders typed. The build keeps in it what the
first view's modules name and gives each other module the rest of its own texts, so that a dialog's
or a panel's load with it (`apps/editor/build.mjs`). A thrown `Refusal`
(`refusal(key)`) shows its text through `shown(error)`; any other error shows a plain fault message.
`--check` (in `tools/validate.py modules`) fails on an internal term (native, capability, revision…)
in a message, a problem, `index.html`'s visible and spoken text or the example list, a key or text
written twice, a key used nowhere, and literal text where a message is shown.

### Components from the kit

Every visible part is a component, one factory per module (`create<Name>(props, ui)`) returning
`{root, update(props), destroy()}`: it builds its subtree from kit controls, writes only what
changed and never looks outside its root. Connected components take a `UiContext`
(`apps/editor/src/ui/shell/context.ts`), leaves take callbacks, and none calls core. A part shown
later loads through `lazyComponent`.

**Test hooks.** Everything a journey uses carries a literal `data-test` hook naming what it does
(`area.action`: `export.pdf-x4`), unique in `index.html` or set where a control is built; a repeated
item has one hook and a key (a semantic attribute or `data-test-key`). Journeys select only by hook,
never by id, class or `data-command` (`tests/editor_hooks.mjs`). `tests/editor_test_hooks.mjs` fails
on a hook a journey names that the app lacks, a repeated static hook or a raw selector and, with
`tests/editor_hook_map.json` (each hook kept, merged or retired), on an app hook the map lacks, a
kept hook the app lacks and a journey naming a gone hook. A journey is never weakened: it is
rewritten to the new interaction with the same assertions on source, history and output.

**Tokens.** `apps/editor/src/ui/styles/tokens.css` holds every token (spacing on a 4px grid) and the
interface faces' `@font-face` rules and is the only file with colour literals or raw pixel lengths.
Each colour token is written once as `light-dark(light, dark)`; `data-theme="dark"` or `"light"`
sets the root's `color-scheme`, else the system preference chooses (so the app needs Chrome 123 or
Firefox 120). A canvas reads a token through a property that resolves it (the rulers' ticks through
`outline-color`), never as the token's text. The kit's gallery (`#kit`) adopts its own stylesheet,
which the shell's `style.css` does not carry. Inter, JetBrains Mono and Lucide are vendored
unmodified, each with a `LITRYN_VENDORED.json` checked by `apps/editor/vendored.mjs`, the fonts
served under `font-src 'self'` ([DEPENDENCIES](../apps/editor/DEPENDENCIES.md));
`tools/editor_icons.mjs` generates `apps/editor/src/ui/kit/icon_data.ts`.

**The kit** (`apps/editor/src/ui/kit/`, one module and stylesheet per control, `.kit-<control>`):
each control gives an accessible name, the states empty, disabled, mixed, error (`aria-invalid`, the
refusal under the field) and loading (`aria-busy`, inert), and its keyboard behaviour: a dialog
traps Tab and returns focus on Escape; menus open on Enter, Space or Down, a context menu also on
Shift+F10 or the Menu key, a list on the value in force; segmented choices, lists and tabs are one
Tab stop; a tree opens with Right; a toast leaves after five seconds unless hovered or focused. What
a control opens over the page stands against it inside the window (`ui/kit/stand_at.ts`) and closes
as the person turns to something else, a press outside it or Escape, on the page as in the shell
(`ui/kit/stands_open.ts`): Escape then does nothing more, and what opened last closes alone. A
number field keeps a length as Litryn writes it (`92mm + 3pt`), works out typed arithmetic exactly
(`12pt+2` is `14pt`, `*1.5` and `/2` scale its value, `3/8in` is `0.375in`, a quotient with no exact
decimal is written as a division) and steps its last term exactly, by the arrows and by one step per
wheel notch while focused (Ctrl with the wheel stays the zoom). A comma before a digit is a decimal
point in it (`10,5`); an entry that is no quantity is refused under the field, which shows the value
in force again. Given a preview callback, a step, a scrub or a slider drag only previews, Enter or
leaving the field commits once and Escape ends the preview; a field nothing writes here is empty and
shows the value in force as its placeholder. A scrub number drags (Shift ten steps, Alt a tenth, Escape
restores) and commits on release. A colour well shows a fill, stroke, text colour or highlight and
opens the document's swatches, None where the paint may be absent, and a hex field; an icon group is
one Tab stop of buttons each pressed on its own; a section may carry an Enabled switch beside its
header, its fields dimmed while off. A provenance mark on a field's left edge says where its value
comes from, as the field's tooltip does under its name: accented for one written here, grey for one
a style, the document or a block round it gives, seen only on hover for a default. Its menu says
that a value set in the field overrides one from elsewhere and opens Edit Style on the style that
gives it, or offers Reset for one written here (`ui/kit/provenance.ts`). Controls report through callbacks and never write source. In text
Properties, the paragraph's count and length fields use the same number control as character size. A
count step stops at the field's limit. Typed values still go through the owning command's checks. A
bare length takes the unit beside it and an explicit unit stays with the value. Properties shows an
object's lengths together in one unit, the one of inches, millimetres and points that writes most of
them in few decimals (`edits/pages.ts` `lengthTexts`), and a bare number typed there is in the unit
its field shows, else the one its section's other lengths do, else in points
(`ui/properties/length_field.ts`). The gallery (the app's address with `#kit`; no session) shows
every control in every state and theme.

**Controls that cannot be used now** say why. The reason is the one thing that disables a control
(`ui/kit/barred.ts`), so none is grey without one: it stands in the control's tooltip under its name
once the pointer rests on it, at once as it is pressed, and is the description a screen reader reads.
A menu's item that says it under its label has no tooltip to repeat it, and a control busy with a
press says so itself. One set of listeners shows every tooltip (`ui/kit/tooltip.ts`), in an open
dialog too, where it stands in the dialog. `tests/editor_disabled_reasons_browser.mjs` walks the
editor and refuses a grey control that says nothing.

### Size, naming and styles

A module is at most **400 lines** and a function with its nested functions at most **60 lines**, as
Prettier formats them, bar the checker's named exemptions (`protocol.ts`, literal-data modules).
Files are `snake_case.ts`, one concept each (`create<Name>`, `create<Name>Service(deps)`,
`<name>Slice`). Each component imports its own stylesheet, bundled into the one `style.css`
`apps/editor/build.mjs` emits; a lazily loaded part whose rules the first view never shows (the
Layers panel, Dependencies, Export, recovery's panel, the rulers) imports its sheet as text (`./x.css?text`, minified)
and adopts it when its code runs, before it builds anything (`ui/kit/adopt_sheet.ts`), the Layers
tab staying hidden until then. The find bars, built when Ctrl+F first opens one, adopt theirs
then. The shell's shared viewport breakpoints stay in `apps/editor/src/style.css`, with pane sizes
and offsets in the tokens. The base sheet covers elements and the selectors CodeMirror owns. Classes start with the component's name (`.action-bar__verb`, BEM) or
`kit-` and the module and are styled only by their own sheet; states are attributes
(`[aria-pressed]`, `[data-mixed]`, …). No inline styles but computed geometry.

No word of the interface is cut short: a label, a choice or a value longer than its room in a panel
takes another line, and a hint is written to fit its field. An ellipsis is left for names a person
chose (a file, a page, a layer), whose tooltip says them whole while they are cut (`saysWhole`,
`ui/kit/tooltip.ts`). `tests/editor_properties_fit_browser.mjs` measures every text of
Properties, with every section open, to a part of a pixel. In a window 1280, 1440 and 1920 pixels
wide, `ui/shell/shell_text_fit.browser-test.ts` finds no text wider than its box and no empty
field's placeholder wider than the field in the status bar, for each tool's hint and each example's
message, which show whole sentences only, in the Pages panel, whose text flow heads take two lines at
most with their count whole, and in Properties' head for each kind of subject, with Find a property.
A colour is shown as its hex.

A press on a problem mark, once the pages show the current publication, offers its actions for the
document and revision it was made on and for the problems it offers (`core/problem_marks.ts`):
another publication of that revision, a completion bringing layout problems or clearing them,
leaves the popover open while each problem it offers is still listed, and closes it once one is
not. A later press or Escape cancels a popover still loading. Show in Source and the quick fixes
check the same again, including after a file with identical text opens, another document.

The Problems list, a mark's popover and Export's question show a problem as one component
(`ui/shell/problem_item.ts`, hook `problem.item`, its `data-severity` an error's or a warning's):
the object it is about, by its kind and its own name, a file's name or the words a heading begins
with, and any other command as it is written (`edits/problem_object.ts`); the source in error, on one
line and short, where that says more; its line in Source; what is wrong and how it is put right (the
problem's text and note); what the pages show until then, by what stands in its place (the messages
`problems.stands-*`); and what acts on it: `problem.show`, Show in Source, and `problem.fix`, its
quick fixes by their keys and Bring onto Page. Export's, asked before a file is written, only shows
it. Show in Source, there and wherever a panel offers it, opens Source and brings the place to the
middle of its view (`root/reveal_source.ts`).

Its quick fixes are what `litryn lsp` answers ([Language server](PUBLISHING_SDK.md#language-server)),
asked of the session with 129 `language` (`core/problem_fixes.ts`) once the problem is in view and
typing rests, for those that come into view together in one question: a problem stands at once and
its fixes follow. A fix is one Undo step of this Source, so one that would change another file of
the project is not offered.

A list draws the problems in view and those a view's height before and behind, however many there are
(`ui/shell/problem_list.ts`): it stands in blocks of a few rows, and one that comes near asks what
there is to say of its problems and draws them, one that leaves is empty and as high as it was. A
row stays its problem's as long as that is listed in the same block. Problems is drawn while its
pane is open, for the source that stands with nothing on its way, and once typing rests, so typing
draws and asks nothing; meanwhile its rows stand, and act on nothing until they are told again. The
status bar's count is each reply's.

Source marks a problem's text, or its line where it has none (`core/source_problems.ts`). An edit
moves the marks and takes those it cuts; those of the text it makes are drawn with its reply, or
once typing rests. A mark's tooltip says the problem's text, and its note once the pointer comes
over it.

### Loading

`apps/editor/build.mjs` builds `app.js` minified and split at its dynamic imports into content-named
`chunk-*.js` files with unreferenced source maps. The first view's code is one chunk, which the page
preloads beside `app.js` on the native route: each lazy part also imports what `main.ts` imports, so
esbuild does not split it into a chunk per set of parts sharing it (the load budget holds the first
load's script requests too). The first frame is `index.html`'s own, painted from its inline style
alone: the ground of the system's theme (`prefers-color-scheme`, the tokens' `--c-bar`) and a
centred _Starting Litryn…_ mark. The shell lays out unseen behind it (`data-starting` on the root;
on the browser-engine route not at all until `browser/start.mjs` keeps the page) and shows whole in
one frame (`apps/editor/src/core/shell_reveal.ts`, the `litryn-revealed` mark) with the first
publication shown, or with the session or its pages saying why they could not be. A start that fails
before then says why in the mark's place, with **Reload**. On the browser-engine route the app loads
while the engine starts. The frame of the first publication loads its shell while the session opens
(there once the service worker, which answers it, controls the page), so that publication waits for
its own bytes alone (`apps/editor/src/core/publication_frame.ts`). Each request's deadline includes
waiting for the engine and service worker. Expiry detaches only that request. It cannot reach the
engine on a late start. An engine that cannot start (a damaged release) is the app's to say once
its code has loaded, as its session's refusal in the shown shell, and the mark says only what keeps
the app's code from loading. A part a first view does not show loads when first opened (the Examples
and New lists, the gallery, Edit Style, Dependencies, Export, Properties' sections for an unseen
scope and for the document's composition, none before the shell shows, since the document may open
with its caret in text, Insert's structure commands (including pictures, breaks and titles), the
text menu's link commands,
what a setting of the caret's paragraph or text writes at the first one given (what is typed after it
waits for it as ever, `commands/paragraph_settings.ts`), the reader of the caret's paragraph and of
what is typed at the caret next at the first reading wanted (none is held until then,
`core/queries.ts`),
a heading's or list level's step until first used, Properties' object
fields and the object commands (rotate, flip, Fit Frame, Add Frames, thread order) at the first one,
the controls of a page's Decorations with the first document that has an artwork
(`ui/properties/decoration_fields.ts`), their planner at the first change, the page's match and
replacement code on the first query
(the page and Source build their Find controls synchronously on first use, with the shared
styles in the shell so the first keystroke reaches a visible field),
the page object handles on first Select (with them the free shapes' and in-text objects' handles
and the drawing tools, so a drawing tool chosen later is ready; what selects a shape just drawn
loads with the first one), the rulers half a second after the first pages, in a workspace that
shows them (`ui/canvas/rulers_loader.ts`), the completion list and the notes under the pointer at the first character that asks for suggestions, on Ctrl+Space or when the pointer first moves over Source,
the Header and footer section’s fields until first opened (Find reads the labels and opens the section), Insert’s Date…, Page Number, Header and Footer until first chosen, Layers and the Outline until their tabs show (Layers too at the Object menu's first verb, its part
inert until then; the Outline too at a figure first clicked on the page, which it then shows in
Source; no outline is read before), the Crop tool until first chosen, Repair image and Convert to
PNG until first offered (placing a file the engine reads never loads them), the objects in text,
read and listed once Layers first shows or one is first chosen, Local recovery's panel until its
status bar item first opens it, what shows a problem (`root/problem_parts.ts`, one part for the
list, a mark's popover and Export) once a source first has a problem: Problems lists them once it is
here; and the problems' texts, fetched once something first names a problem: Problems waits for them
too, a mark drawn before them says `Problem N` and is drawn again with them, and a refusal naming a
problem waits for them. Only the text of a release gone from its host stays in the first view
(`problem_kept.ts`), since nothing more can then be fetched); its styles come with `style.css` or with its own adopted sheet, and the build refuses a
chunk whose stylesheet `style.css` lacks. A part's or `app.js`'s fetch that fails (a dropped
connection, a host briefly refusing) is fetched again after 0.3 s, then after 1 s at a fresh address
(`?again`), which a browser that remembers a failed module for the page fetches anew
(`apps/editor/src/state/code_parts.ts`, `browser/start.mjs`); a part that still cannot load shows
message 4068 with **Save** and **Reload**, and `app.js` the start's failure with **Reload**. What is
made of a part and held for later wishes (the caret's paragraph reader, a dialog, a panel) is let go
when the part could not load, so that the next wish loads it again (`heldPart`); a panel or a
Properties section shown meanwhile loads it when shown again (`ui/kit/dom.ts` `whenShown`,
`properties_frame.ts` `lazyComponent`). No form submits the page
(its policy is `form-action 'none'`): `createUi`, which the root creates first, and on the
browser-engine route `browser/start.mjs` before the page shows, prevent every submission, which each
form's own handler acts on; the load journey proves it. `tests/editor_load_browser.mjs` measures
fresh and repeat loads against `apps/editor/load-budget.json`, whose `--write` only lowers ceilings;
`--throttled` uses the [slow link](EDITOR_PERFORMANCE.md#load-on-a-slow-link)
([measurements](EDITOR_PERFORMANCE.md#load)). It also watches each frame from before the page
parses: the start mark shows first, on the theme's ground, no element of the shell is visible before
it shows whole, and it reports the time to that (`revealedMs`).

### Testing

Store, selectors, commands and edits have `node:test` units beside them (`*.test.ts`), bundled by
`tests/editor_units.mjs`, over a fake core with no DOM faked. Components have `*.browser-test.ts`
beside them, run by `tests/editor_components_browser.mjs` in Chrome and Firefox with a fake
`UiContext` (no jsdom); `tests/editor_kit_browser.mjs` drives the gallery. The components runner
is in `tests/editor_acceptance.mjs`'s full suite, the kit runner in `tools/validate.py
editor-browser` (Chrome).
esbuild, Prettier and TypeScript are pinned devDependencies of `apps/editor/package.json`.

### Enforcement

`tools/editor_architecture.mjs`, run by `python3 tools/validate.py modules` and
`tests/editor_acceptance.mjs`, checks: (1) value imports against the layers, no cycles; (2)
`document.getElementById`, `document.querySelector*` and `document.getElementsBy*` only in
`main.ts`, an element's `.querySelector*` only in the root and under `apps/editor/src/ui/`,
`innerHTML` and `insertAdjacentHTML` only in the icon sprite; (3) the sizes; (4) `writers.<slice>`
only in `main.ts`, `localStorage` only in `apps/editor/src/state/preferences.ts`; (5) literal hook
names, the kit exempt, and no `title` set on an element, whose tooltip is the kit's; (6) colours and pixel lengths only in `tokens.css`, classes prefixed by their
component, whose sheet for what only lazily loaded parts show is `<component>.<part>.css`
(`tests/editor_architecture.mjs` also requires the dark blocks equal). Modules breaking a rule,
mostly the legacy ones, are held within `apps/editor/architecture-baseline.json`: the checker
fails when an offender's number grows, a new file offends, or a number falls without the baseline
lowered in the same commit; `--write` rewrites it, so a raise is a visible diff.
`tests/editor_architecture.mjs` proves each rule on fixtures.

## Workspace rebuild

The editor is rebuilt area by area to the approved workspace design: each step moves one area into
the structure above, deletes what it replaced and keeps every journey passing in Chrome and Firefox,
with `npx tsc`, the architecture checker, the hook check, units, component tests and the bundled
example PDFs byte-identical. The legacy owners (`ui.ts`, `publishing.ts`, `layers_panel.ts`,
`outline_panel.ts`, `dependencies.ts`, with their helpers `image_copies.ts`, `image_repair.ts`, `outline_mount.ts` and
`dom.ts`) read the services through `EditorPorts` (`editor_ports.ts`), a live view built by
`main.ts`; each goes when its baseline entry
reaches zero.

The context toolbar and Properties share four placement fields for a single page frame,
drawn shape or picture. X and Y set the position. W and H set the size, or the run of a line.
A text frame also shows columns, gutter, inset and vertical alignment in both places.
Text on a path takes no vertical alignment. The same limits apply in both places.
A shaped frame keeps its size, a frame keeps the
sizes it takes from its text, whose fields say so, and one growing up also keeps its Y. A path or
named outline keeps its geometry.
A page rectangle, ellipse or unfitted picture previews its painted box in the handle's
local axes. Only its display transform changes. A frame previews its outline until
release, when composition can set the text and recompute wrap. The paint tuple identifies
what to show and provides no editing authority.
During a move or resize, both views show the lengths the gesture would write, including
a negative position in the bleed. Moving a fitting group leaves its child's own lengths
unchanged. This preview belongs to one object and publication. Escape restores the prior
reading. Only release proposes an edit, with the usual check for bound dimensions.
During a new reading of that selection the toolbar's fields stand as they were and in use: a field
keeps the keyboard and what is typed in it (Enter, then Tab and typing, as a person goes on), and
a field not being typed in takes the value read; a reading without the object closes the row then
(`page_toolbar.ts`). When the toolbar changes width or other controls appear, a field that still
fits keeps its focus and selection. Only overflow controls move back into the row for measurement
(`toolbar_overflow.ts`). The fields use the same checked `object.set` edit as Properties, which
checks the object and document it names on the graph it is made on.

A page picture has Fit and Replace in the toolbar and Properties. Fit edits the group
holding the picture or wraps the picture in one. Each file picker belongs to its selection
and publication. Replacement checks the current subject before reading the file and
checks again after decoding, conversion and hashing, before proposing the edit.

The selected raster image reports effective pixels per inch in Properties and the toolbar. Its
fixed publishing record ends with two unsigned 32-bit readings, horizontal then vertical after image
orientation. Bit 8 of the specified-size word distinguishes measured zero from no reading (both
words zero, hidden for vector art). As for print preflight, map the full picture through its fit
and enclosing transforms before clipping and round down on each axis. The weaker axis below 200
ppi prompts a size check and below 150 shows Low. Dependencies lists the least of all printing
uses of that file instead. Placement counts, resolution and font uses belong to both the
source revision and the generation of project files that produced the pages. Changing a file
invalidates these facts even when the source stays the same. After a change, Dependencies
waits for the new pages before refreshing. If composition fails, the files and repair actions
remain available without stale placement data.

Bit 9 of the image record's specified-size word marks a written `alt`. Only then does a
length-prefixed name follow that record, holding the decoded UTF-8 description. Length zero
means decorative. Page tree Set on `alt` carries a string in the name slot, quoted by the
native planner. Clear removes the binding. Each edit addresses one authored page placement and
checks the entire proposal before committing. Other placements of the same file keep their descriptions.

Select a page rectangle, ellipse, fixed rectangular text frame or unfitted picture to
resize from any corner or side. Small objects omit middle grips where there is no room.
A drag fixes the opposite side or corner. Alt fixes the center instead. Shift keeps the
proportions, as pictures always do. A side drag with proportions held centers the other
axis. Dragging past an opposite edge keeps a positive size. Release at zero size refuses.
The outline previews the local displacement. Release applies it to the original exact
lengths, with one check for affected relationships and one edit for position and size.

With Select objects, a selected frame, shape or image has a round rotation handle above its
box when the object admits a transform. The pointer turns the selection outline about its pivot
in the enclosing group's coordinates. It adds whole degrees to the exact angle, or steps of 15°
with Shift. Escape or a cancelled drag restores the outline. Release asks for one page-tree
Transform on the held publication. Native sets or keeps the exact origin as for Properties.
A group is turned through its controls. An explicit matrix has no separate angle to edit.

The Object menu and selection toolbar turn a single page frame, graphic, image or group by
90° or flip either axis. Left adds 90° and right subtracts 90° from the exact authored angle,
wrapping only beyond ±360°. A flip reverses one scale sign in the object's local axes and
keeps both magnitudes. These actions share the target and checked edits of Properties.
A matrix must be removed in Properties before using named transforms.

A single page frame, graphic or image has **Transform**, **Effects**, **Shadow** and **Glow** in Properties. The page tree action
`transform` writes a group around just that declaration, or edits the immediate group if the
object is its only child. The session checks the complete proposed source before commitment.
A new wrapper moves an unnamed child's selection one row only on the next revision of the same
document, with the expected owner, parent, child kind and unchanged declaration length. A new
selection uses the fresh graph. A layer option that would become nested, a generated frame or an
arranged child cannot be wrapped. A matrix disables rotation and scaling. Choose the group in
Layers for its matrix, origin or skew.

Every key binding is pressed in both browsers by `tests/editor_keyboard_browser.mjs`; a Properties
field commits on Enter or on leaving it, its refusal under it. A field of the page, the document or
its composition, committed with nothing selected, keeps Properties there. The engine marks a
blank story's default starting point with `relocationInitial`. When the person has put the
caret away in this document, the preview ignores that default across revisions. An actual
edit or history relocation still takes effect. Fields share the ordered committer in
`ui/properties/field_commit.ts`. A later press can immediately choose text or an object.
A page's decorations are in its
Properties and its order in the Page menu; pictures, shapes and groups have their own sections. Choosing a group in Layers opens
Properties on that group. Each edit checks the group selection, the graph, its revision and the
publication again after waiting for input. A group has no box corners, so its node record uses
bytes 832–879 for two signed skew angles in degrees. Both are present or both absent. Text wrap
in Properties changes a shape, picture, group or artwork use on the page. A decoration selected in
Layers exposes only the wrap of its owning `decorations:` entry. It has no object edit key. A node's
word at 792 holds its wrap's kind, its side and whether text can follow its outline, and its last
name its gap as its option spells it.
On an authored text frame, **Ignore text wrap** sets `wrap-ignore: true` or removes the option.
Bit 1 beside column balance in the frame record reports its setting. The page tree planner checks
the frame's authored owner and the session checks the proposed source before commitment. Remaining work includes (1) the remaining object verbs and fields, (2) Pages with the decorations strip, the Layers tree, Outline, rulers and
guides; (3) the Review workspace, the library session strip, Export with presets and the remaining
dialogs; (4) the palette (Ctrl+/), the `/` insert list, narrow layouts, landmarks, `index.html`
reduced to the mount point, `editor_ports.ts` and the baseline deleted, `tools/check_docs.py`
reading controls from the registry. With them come history step kinds on the wire and multi-object
sets as one Undo step; until then Undo and Redo step without a History list and mixed fields are
read-only.

## GUI controls

A **setting** writes document meaning into source; an **action** writes ordinary source through a
checked native planner; a **workspace** preference or screen **overlay** stays outside the document.
Saved source compiles identically with `litryn compile`, so no control supplies meaning any other
way. Each source-writing control is one Undo step; a refusal states its reason and changes nothing.
`tests/editor_starters_browser.mjs` proves workspaces, zoom, panels and the declaration format
change neither source, publication nor paint, `tests/editor_layers_browser.mjs` that Hide, Isolate
and Lock change neither source nor publication. Guides store nothing, and no control is build
configuration. Numbers name operations.

| Control                                                                 | DOM                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | Class     | Writes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| ----------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Properties › Composition (nothing selected), default language           | `composition.form` and its fields (`typography.alignment`, `.composer`, `.language`, `.hyphenation`, the word, letter and glyph range parts, `.protrusion`, `.line-penalty`, `.auto-hyphen-penalty`), `composition.starting-sets` (Book, Glyph Scaling and Letter Spacing, Optical Edges, Remove Composition: `typography.preset-book`, `-glyph-scaling`, `-optical-edges`, `-none`), `composition.show-source`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | setting   | A field by value-matrix path (`word-spacing.min`) at the revision its input lands on (16, 17); a starting set as one record of the fields that differ from what `\document` inherits, Remove Composition removing it (18).                                                                                                                                                                                                                                                                                           |
| Styles dock (Window › Styles)                                           | built by `apps/editor/src/ui/dock/dock.ts` and `styles_list.ts`: `dock.panel`, `dock.styles`, `styles.create` above `styles.dock` with one `styles.row` per style keyed by its id (No style keyed `''`), `styles.menu` holding `style.apply-paragraph`, `style.apply-selection`, `style.apply-story`, `style.apply-element`, `styles.edit-style`, `styles.show-source`, `styles.duplicate`, `styles.delete`, `styles.new`; `styles.action-error`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | setting   | A style for the caret's paragraph, the selection, the story, or (`style:`) the heading, list, table, figure, note or equation around the selection. **Apply to Element** sets `style:`. Under **No style**, **Remove Element Style** removes it.                                                                                                                                                                                                                                                                                                                                                              Duplicate in the open file copies a direct named style without a selector before the original, preserving its spelling except for a fresh numeric suffix checked across the declaration namespace. One Undo removes it. Delete rechecks ownership, the exact revision and a complete native count of other symbols spelling the name. It requires zero and no selector, Lua, command declarations, library, includes or omitted or malformed nodes. A declaration on its own line takes one following line ending with it. An unused-style warning alone grants no edit. |
| Edit Style (Type › Edit Style…)                                         | built by `apps/editor/src/ui/dialogs/edit_style.ts`: `edit-style.dialog` (its `data-revision` the reading shown), `edit-style.style`, `edit-style.state`, `edit-style.section`, `edit-style.field`, `edit-style.origin`, `edit-style.reset` and `edit-style.error` (keyed by option), each field's link glyph `properties.link` and its menu as Properties for text's, the Font family list `typography.font-families`; the commands `style.edit`, `style.set`, `style.reset`, `value.set`, `value.fix`, `value.show-source`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | setting   | One option of Document or a declared style, read along the base chain; Reset removes the style's own. Font lists offer the document's families (Tinos when none), then the catalogue's (`policies.fonts`).                                                                                                                                                                                                                                                                                                           |
| New Style from Preset                                                   | built by `apps/editor/src/ui/dialogs/new_style.ts`: `new-style.dialog`, `new-style.name`, `new-style.preset`, `new-style.create`, `new-style.close`; the command `style.create`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | action    | A `\style` with those of Book body's, Narrow column's or Display heading's values that change what the document's style gives it (59).                                                                                                                                                                                                                                                                                                                                                                               |
| Properties for text (a page caret)                                      | `properties.text`: the inset side chooser `paragraph.inset-side` (in Edit Style, `edit-style.inset-side`), the style bar's `style-bar.paragraph`, its `style-bar.overrides` (`+n`) and `style-bar.menu` (`style-bar.apply-story`, `style-bar.apply-selection`, `style-bar.update-style`, `style-bar.clear-overrides`, `style-bar.new-from-selection`, `style-bar.edit-style`, `style-bar.new-style`), each section `paragraph.section` (keyed by title) with its refusal line `paragraph.error` (keyed by field), `paragraph.alignment`, `paragraph.direction`, the Enabled switches `paragraph.hyphenation`, `paragraph.drop-cap` and `paragraph.box`, the range parts and penalties `paragraph.value` and `paragraph.toggle` (keyed by field), each field's `properties.origin` mark and its `properties.reset`, the List section `paragraph.list` with `paragraph.list-field` (keyed by option) and `paragraph.list-error`, a shared value's or an expression's link mark `properties.link` (keyed by field) and its menu `properties.link-menu` with `properties.link-all` and `properties.link-fixed` when a commit asks, else `properties.link-replace` and `properties.link-source` | setting   | A field of each paragraph selected, a text property on selected text its `\format` ([EDITING](EDITING.md#properties-over-a-selection)), or of its `\list` (95, 56) or style (33); a shared value or expression offers 79, 80 or Show in Source; ▾ gives the style to the story (31) or selection (32) or moves own fields.                                                                                                                                                                                           |
| Bold, Italic, Underline, Strike                                         | `format.strong`, `format.emphasis`, `format.underline`, `format.strike`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | setting   | `\strong`, `\emph`, `\underline`, `\strike` (Ctrl+B, Ctrl+I, Ctrl+U, Ctrl+Shift+X).                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| Paragraph alignment | `paragraph.alignment` | setting | Ctrl+L, Ctrl+E, Ctrl+R and Ctrl+J set the same alignment as the Text toolbar. Start and End follow the paragraph direction. The first three, and `selection.align` in its toolbar, place the object in text chosen: its own `align`, or its paragraph's where it stands in a line. |
| Type → Single Spacing, 1.5 Line Spacing, Double Spacing | `type.single`, `type.one-half`, `type.double` | setting | Paragraph leading of 1.2em, 1.8em, 2.4em (Ctrl+1, Ctrl+5, Ctrl+2). |
| Type → Superscript, Subscript                                           | `format.superscript`, `format.subscript`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | setting   | `^{…}` or `_{…}` (Ctrl+Shift+=, Ctrl+=).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| Properties for a text frame (a selected frame) | built by `apps/editor/src/ui/properties/object_properties.ts` and `object_rows.ts`, loaded when an object is first selected: `properties.object` (keyed by the frame's key), its sections `properties.frame` (Position and size, Columns, Text inset and alignment, Story, Fill and stroke, Shape and text on a path), the fields `frame.x`, `.y`, `.width`, `.height`, `.columns`, `.gutter`, `.column-balance`, `.column-rule`, `frame.wrap-ignore`, `.inset` with its link `.inset-linked` and `.inset-top`, `.inset-bottom`, `.inset-left`, `.inset-right`, `.vertical-align`, `.first-baseline`, `.first-baseline-length`, `.fill`, `.stroke`, `.stroke-width`, `.corner-which`, `.corner`, `.edge`, `.edge-paint`, `.edge-width`, `.shape`, `.path-side`, `.path-align`, `.path-effect`, the note `frame.styled`, the story `frame.story` and its thread `thread.list`, `story.fit-frame`, `story.extend`, the refusal line `frame.error`; the commands `object.set`, `frame.fit`, `story.extend`, `story.thread` | setting | Each committed field is one edit of the frame (26's geometry, 50's columns, 89's box options), planned by `edits/object_fields.ts`. A value committed while the frame is read again is written on the frame its field showed ([one rule](#a-change-pressed-on-an-object)); shapes and pictures follow it too. Fill, stroke, width, the chosen edge and corner show `data-from-style` on their control when supplied by the style. Emptying a field clears the frame's own part. None and zero are explicit values. A thread frame moved earlier or later rewrites `through:` (27); Fit and Extend are 61. |
| Properties for a shape and a picture (a selected one) | built by `apps/editor/src/ui/properties/graphic_properties.ts` and `image_properties.ts` within `object_properties.ts`: `properties.graphic` with its sections Position and size (`graphic.x`, `.y`, `.width`, `.height`), Colour (`graphic.fill`, `.overprint`), Stroke (`graphic.stroke-paint`, `.line-width`, `.line-dash`, `.line-cap`, `.line-join`, `.line-position`, `.line-start`, `.line-end`), Corners and edges (`properties.graphic-box`: `graphic.corner-which`, `.corner`, `.edge`, `.edge-paint`, `.edge-width`) and Print colour (`graphic.cmyk`), a paint or width the shape does not write shown muted as the value in force (its default outline's, or its style's), its refusal line `graphic.error`; `properties.image` with Position and size (`image.x`, `.y`, `.width`, `.height`), Fitting (`image.fit`, `.content-align`, `.fit-once`, the note `image.fit-note`) and Image (`image.placement`, `image.resolution` (also `selection.resolution` in the toolbar), `image.alt` and `image.decorative` via `object.appearance`, `image.replace` with its file `image.replace-file`), its refusal line `image.error`; the command `object.set` | setting | Each committed field is one edit of the owning call, planned by `edits/leaf_fields.ts` on the source as it is at that moment; other fields and comments stay. A picture's size written clears the other, which follows its proportions; its fit is its group's (41), and the picture stays selected when a new group wraps it. |
| Decorations | `decorations-open`, `page-menu.decorations`; in the page's Properties `properties.decorations`: `decoration.current`, `decoration.artwork`, `decoration.add`, `decoration.remove-last`, `decoration.detach`, `decoration.frame`, `decoration.level`, `decoration.which`, `decoration.show`, `decoration.insert-running-head`, `decoration.insert-page-count`, the refusal line `decoration.error`; with no artwork, `decoration.none` says what one is and offers `decoration.header` and `decoration.footer` (`insert.header`, `insert.footer`); the command `page.decorate` | setting | `decorations:` of the chosen page or its paginate (38), planned by `edits/decoration_changes.ts` (loaded with the first change) on the source as it is then; **Detach a copy** (77); a running head or `\page-count` (90). |
| Figure and label                                                        | `insert.figure`, `figure-*`, `semantic-*`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | setting   | Insert → Figure… chooses a file for a `\figure` (41). A label is renamed with its references (71, 72).                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Insert → Image…, Artwork Figure, Artwork in Text, Shape in Text | `insert.inline-image`, `insert.artwork-figure`, `insert.inline-artwork`, `insert.inline-shape`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | action    | Image chooses a file for `\image("file")` at natural size (41). The others (110) write a `\figure` of `\name(alt: "")` with a caption, `\name` (`\name()` before a name character or bracket), or `\rectangle(width: 3mm, height: 3mm, fill: black)`.                                                                                                                                                                                                                                                                                                                    |
| New, New from a starter file; Examples                                  | `file.new`, `new-publication`, `new.create`, `new.cancel`, `file.examples`, `examples`, `examples.close`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | action    | A blank document, or a copy with no relation opened through Open.                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| Draw frame, rectangle, ellipse, line; Place image; Add page | `tool-frame`, `tool-image`, `tool-rectangle`, `tool-ellipse`, `tool-line`, `place-image-file`, `pages.add` | action | Ordinary declarations without ids for shapes and images; a placed image's drag writes `x`, `y` and `width`, a click its natural size. A new frame writes no zero `x`/`y`, and its inset, gutter and columns only where not 0in, 0in and 1 (all three when a `for: \frame` style may give its own); a new page its paper and bleed only where not what a page takes. |
| Outline: numbering of headings or figures                               | `semantic-numbering`, `semantic-numbering-format`, `semantic-numbering-apply`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | action    | `numbering:` in the `for:` style (84), declaring one if needed.                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Shape swatches; print colour | `graphic.fill`'s swatch list; `graphic.cmyk`, `graphic.overprint` | action | 85; CMYK shares and **Overprint** (88). |
| Properties: Page                                                        | `properties.page` (its producer in `data-owner`), `page-numbering.style`, `page-numbering.format`, `page-numbering.start`, `page-numbering.error`; the command `page.set-numbering`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | action    | `numbering:` or `start:` of the page chosen in Pages (83); the first Numbering choice or an empty Start removes it.                                                                                                                                                                                                                                                                                                                                                                                                  |
| Properties: Text flow                                           | `properties.paginate`, `paginate.size`, `paginate.length` (keyed `width`, `height`, `margin.*`, `gutter`, `bleed.*`), `paginate.columns`, `paginate.balance`, `paginate.error`; the command `paginate.set`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | action    | One paginate option (55); None removes `size:`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Properties: Header and footer | `properties.header-footer`, `header-footer.owner`, `header-footer.header` and `header-footer.footer` (keyed by slot: 0 every page, 1 first, 2 left, 3 right, 4 the rest), `header-footer.first-page`, `header-footer.sides`, `header-footer.error`; the commands `page.set-margin-text` and `page.type-margin`; Insert's `insert.page-number`, `insert.header`, `insert.footer` | action | The `header:` or `footer:` of the document, or of the page's paginate or page, one Undo step; a field it does not write shows what its pages inherit, greyed. Insert › Page Number, Header and Footer act on the one the current page shows: its page's, else its paginate's, else the document's, the nearest that writes it, and the document's where none does. Page Number writes `{\page-number}` there or ends each text of the one written with it, and says so and writes nothing when its text already holds the number; Header and Footer put the caret in the page's header or footer (above), writing nothing until a key is typed; `page.type-margin` writes the first. A value written in another form than text or none (a call, a name) is shown and changed in Source. |
| Properties: Document                                                    | `identity.title`, `identity.author`, `identity.description`, `identity.keywords`, `identity.error`; the command `document.set-property`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | action    | Each committed field, in commit order (82).                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| Properties: Text defaults, Paper and output                             | `baseline-grid.increment`, `baseline-grid.start` and `baseline-grid.error`; `identity.paper`, `identity.slug` and `identity.paper-error`; `identity.cmyk-profile`, `identity.cmyk-profile-choose`, `identity.cmyk-profile-file`; the commands `document.set-property` and `document.set-cmyk-profile`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | action    | 82 (empty removes); Choose File… supplies `profiles/NAME`. Removing the grid or profile is a Source edit.                                                                                                                                                                                                                                                                                                                                                                                                            |
| Properties: Hyphenation exceptions                                      | `exceptions.words` (keyed by language tag in `data-test-key`), `exceptions.language`, `exceptions.error`; the command `document.set-exceptions`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | action    | One language's `hyphenate-exceptions:` (82), comma-separated; Add language takes a tag; a refused word shows 3260.                                                                                                                                                                                                                                                                                                                                                                                                   |
| Dependencies: add fonts                                                 | `dependencies.font-add`, `dependencies.font-file`, `dependencies.font-local`, `dependencies.font-local-family`, `dependencies.font-local-add`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | action    | **Add font files…** and **Add fonts from this computer…** (Chromium's local font access; elsewhere the file chooser): each face's file under `fonts/` and its `\font` (81), a collection's with `index:`, a lent face by PostScript name.                                                                                                                                                                                                                                                                            |
| Shared values                                                           | `relationships` (`ui/properties/shared_values.ts`) | action    | A definition changed or a field fixed (79, 80); a drag on a field reading a value asks first.                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Object transform and effects | The group's controls for rotation, scale, opacity, blend, feather, shadow and glow, plus `object.flip-x` and `object.flip-y` | setting | `object.transform` writes one group field (77). A flip negates one scale. One scale sets both axes. Clearing both removes scale. A shade part changes without replacing the other parts. |
| Object style and mask | `object-style.choice`, `object-style.menu`, `object-style.edit`, `object.mask` in Properties | setting | Choosing a style sets the object's own `style:` (77). None clears it. The session checks that the proposed style resolves before committing. Choosing a mask writes the parent group's `mask:` when the object is its only child, otherwise wraps it (77); None takes it off. |
| Delete object selection | `object.delete` in the action bar | action | Page tree (77) for a page selection, text object (122) for an object in text. |
| Object action bar | `object.duplicate`, `arrange.front`, `object.forward`, `object.backward`, `arrange.back`, `transform.rotate-left`, `.rotate-right`, `.flip-x`, `.flip-y` | action | Duplicate a frame after itself in the thread (28), or a picture or shape with its options kept, offset a quarter inch (77). Ctrl+D duplicates a selected leaf. Ctrl+] and Ctrl+[ move the selection forward and backward among siblings. Shift takes it to the front or back. Ctrl+G and Ctrl+Shift+G group and ungroup through Layers. Form fields keep their keys. |
| Layers actions                                                          | `layers-forward`, `layers-backward`, `layers-group`, `layers-ungroup` (its icons); a row's menu (`layers.menu-reveal`, `layers.menu-front`, `layers.menu-back`, `layers.menu-rename`, `layers.menu-move`, `layers.menu-into`), the last three showing their form (`ui/pages/layer_forms.ts`) until it is sent or Escape: `layers-reparent`, `layers-target`, `layers-rename`, `layers-name`, `layers-move`, `layers-dx`, `layers-dy`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | action    | One page tree action (77); Group writes `\group{…}`; id-less rows are `#N`, not renamed; a declared outline is renamed from its chip.                                                                                                                                                                                                                                                                                                                                                                                |
| Properties for a group selected in Layers | `ui/properties/group_properties.ts` and `group_rows.ts`, loaded on selection. Position and size, Transform, Arrange, Fitting, Effects, Shadow and Glow, each value as `group_facts.ts` reads it, what holds where the group writes none muted. | setting | `group.set` writes one checked page tree field as `edits/group_fields.ts` spells it, both axes together: an X, an origin or a skew given alone leaves the other at 0, a scale is both axes', and a width waits for its height. Any part of a shadow or glow given turns it on. Removing a matrix restores the named controls. |
| [Text wrap](#text-wrap) of the object chosen, on a page or in text, or a decoration's | Properties' `properties.wrap`: `wrap.choice` with its note `wrap.note`, `wrap.side`, `wrap.gap`, `wrap.gap-linked`, `wrap.gap-top`, `.gap-bottom`, `.gap-left`, `.gap-right`, `.gap-inside`, `.gap-outside`; the page's toolbar `placement.wrap`, `placement.wrap-side`, `placement.wrap-gap`, an object in text's `selection.wrap`, `selection.wrap-side`, `selection.wrap-gap`; the menus' `object-menu.wrap` with `object-menu.wrap-none`, `object-menu.wrap-bounds`, `object-menu.wrap-outline`, `object-menu.wrap-jump`, `object-menu.wrap-jump-column`; the commands `object.wrap`, `object.set-in-text` | setting | One page tree `set` (77) or `text_object_set` (116) for each choice. An empty or zero gap takes the option out. |
| Layers: a use of an artwork; Place on Page                              | `layers-instance-scope`, `layers-instance-inputs`; `layers.source-place`, `layers.source-input`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | setting   | Each input's value (92), its size (`layers-instance-size`) in proportion; a new use on the page chosen in Pages (114).                                                                                                                                                                                                                                                                                                                                                                                               |
| Crop tool; Image fit | `tool-crop`; `image.fit`, `image.content-align`, `image.fit-once` | setting | 41's crop, fit and fit once; the file never changes; the group's clip is edited in Layers. |
| Text in a rotated, scaled or overlapping frame                          | `selection.show-in-source`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | action    | States the refusal and reveals the source; a translated frame edits visually.                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Properties › Layers, Non-printing                                       | `document-layers.properties`, one `document-layers.non-printing` switch per layer                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | action    | `non-printing:` (87).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| Layers: Hide, Isolate, Lock                                             | `layers-isolate`; per-row Hide and Lock in `apps/editor/src/layers_panel.ts`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | workspace | Tab-local presentation and hit testing.                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| Draw next frame | a selected frame's outlet on the canvas, past its right side at its foot, so over none of its text, or in that corner where its page ends first (`data-publishing-outlet`) | action | A new frame after it in its story's `through:` list (27, 28). |
| Reorder pages | `page-menu.earlier`, `page-menu.later`; a Pages row's menu `pages.menu-earlier`, `-later` | action | 37, on the page chosen in Pages; a page a paginate makes moves its paginate. |
| Object and Page menus | `menu.object` (`object-menu.front`, `.forward`, `.backward`, `.back`, `.rotate-left`, `.rotate-right`, `.flip-x`, `.flip-y`, `.group`, `.ungroup`, `.isolate`, then Show in Source), `menu.page` (`page-menu.add`, `.add-paginate`, `.delete`, `.earlier`, `.later`, `.decorations`, `.settings`), `pages.menu` (`pages.menu-add`, `-delete`, `-earlier`, `-later`) | action | Registry commands Layers or Pages act on as their own buttons do. |
| Insert and Type structure                                               | `insert.heading-1`, `insert.heading-2`, `insert.heading-3`, `heading.promote`, `heading.demote`, `outline-promote`, `insert.code`, `insert.list`, `insert.numbered-list`, `insert.quote`, `insert.link`, `insert.reference`, `insert.page-reference`, `insert.tab`, `insert.table`, `insert.discretionary-hyphen`, `insert.page-break`, `insert.column-break`, `insert.frame-break`, `insert.footnote`, `insert.endnote`, `insert.endnotes`, `insert.math`, `insert.equation`, `insert.contents`, `insert.table-contents`, `insert.figure-contents`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | action    | Insertion (110), links (111), references (106). References offer every target and every page, frame, story and paginate with an id, giving the target an id first when it has none. A break (Ctrl+Enter page, Ctrl+Shift+Enter column) parts the paragraph as Enter does, `\break(kind)` between the two, what formats the text going on after it. |
| Properties › List › Marker, Marker gap, Numbering | `paragraph.list-field` (`data-test-key` the option) | setting | `marker:`, `marker-gap:` or `numbering:` (a style or a format with `{n}`) on the `\list` round the caret. |
| Source pane, Undo, Redo                                                 | `view.show-source`, `selection.show-in-source`, `selection.reveal-document`, `source.show-declaration` (F12), `semantic-goto`, `edit.undo`, `edit.redo`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | action    | The one source and journal.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| Dependencies                                                            | `file.project-files`, `dependencies-dialog`, `dependencies-run`, `dependencies-close`, `dependency-cancel`, `dependency-file`, `dependency-text`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | action    | A library in its own scope, never the document's journal.                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| Workspaces, theme, panels                                               | `view.workspace-write`, `view.workspace-design`, `view.workspace-review`, `window.problems`, `view.theme`, `view.theme-system`, `view.theme-light`, `view.theme-dark`, `window.pages`, `window.properties`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | workspace | Browser-local chrome over one document, no product mode; the page stays paper.                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| Source pane toggle, switching pane; zoom                                | `view.source-pane` (``Ctrl+` ``), `view.switch-pane` (F6); `view.zoom`, `view.fit-width`, `view.actual-size`, `view.zoom-in`, `view.zoom-out`, `view.fit-page`, `view.previous-page`, `view.next-page`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | workspace | Presentation and viewport scale (Ctrl++ and Ctrl+- or Ctrl+wheel to zoom, Ctrl+0 for Fit Page, Ctrl+Alt+0 for 100%).                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| Properties header                                                       | `properties.title`, `properties.summary`, `properties.find`, each section's head                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | workspace | Find filters by label; open sections kept per kind. The summary keeps its words: where Find would cut it, Find takes the next line. A paint field's hint ("#1e3c5a or a colour name") is its tooltip, not text cut off in the field.                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| Canvas tool; declaration format                                         | `publishing-frame-tool`, `publishing-text-tool`; `view.declarations-readable`, `view.declarations-compact`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | workspace | How a gesture is read; `source_format` per transaction.                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| Baseline grid lines, rulers (View)                                      | `view.baseline-grid`, `view.rulers`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | overlay   | The lines down every frame, the rulers over the page view's edges, each workspace its own choice; nothing in the document.                                                                                                                                                                                                                                                                                                                                                                                           |
| Source wrapping (View)                                                  | `view.wrap-source`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | workspace | Wrap long Source lines to fit the pane. Each workspace keeps its choice.                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| Show story, Show all pages                                              | `publishing-story`, `publishing-select`, `publishing-canvas`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | workspace | Reading focus (23); the complete publication stays the proof route.                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| Story composer (Advanced Publication, from the Properties menu) | `publishing-composer` | setting | The chosen story's `composer:`, including one with no caret to reach. The choice belongs to the graph revision it was read from (Publication stories walkthrough). |
| Trust this document                                                     | `session.trust`, `trust-what` (what it runs, in File › Dependencies)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | workspace | Session execution consent, never saved or granted by a document.                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| Local recovery; filename                                                | `recovery.item`, `recovery.panel`, `recovery.enabled`, `recovery.refresh`; `file.name`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | workspace | The status bar item (off, on, the last copy's time) opens the panel of browser-local copies; the download name.                                                                                                                                                                                                                                                                                                                                                                                                      |
| Open, Download                                                          | `file.open`, `open-file`, `file.save`, `file.save-project`, `file.download-source`, `project-extract-source`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | workspace | Exact bytes in and out; where the browser saves in place, File → Save is Save As… beside Download Source.                                                                                                                                                                                                                                                                                                                                                                                                            |
| Export                                                                  | `file.export`, `export-close`, `publishing-preflight`, `publishing-proof-pdf`, `publishing-proof-pdfx`, `publishing-proof-svg`, `publishing-reflowable-epub`, `publishing-reflowable-html`, `publishing-proof-show-problems`, `publishing-proof-anyway`, `publishing-proof-page`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | workspace | Reads the current publication (45 to 47, 93).                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Problems, diagnostics, Find, About; session recovery                    | `problems`, `problems.toggle`, `problems.capacity` with each overset story's `problems.capacity-show` (its last frame selected), `diagnostic-line`, `edit.find`, `publishing-refresh`, `help.about`, `about`, `about.close`; `session.render`, `session.reconnect`, `session.takeover`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | workspace | Inspection; retry or reattach.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
