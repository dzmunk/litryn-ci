# Source-native Live publishing

The publishing candidate implements the bounded workflows described here, with the
[limits](#limits) below. Every document is one publication in
the [authoring language](AUTHORING.md): root declarations describe pages,
paginates, stories, frames, styles, artworks and media. Text belongs to a declared paginate
or story.
Editing and proof output use the same authored composition;
there is no separate final-layout step. The former `authoring` and `layout`
document options are unsupported options with a located diagnostic. Opening source
never converts it or grants execution consent.

## Authoritative model

Source owns declarations, Content and their order. Immutable native graph snapshots
are derived from the current SourceId/revision; they are not a second document.
Pages, stories, frames and styles use distinct authored ASCII identifiers
(maximum 63 bytes), not positions or editing capabilities. Page array order is page
order; reading order is `reading-order`, otherwise page order; sibling order in the
[page tree](AUTHORING.md#the-page-tree) is paint order, with no tie to break. A story's Content occurs once in its braced body.
A frame's page is the body it is in; exactly one story's `through:` list names it, and the
list's order is the thread. A list names each frame once. Removing its last
frame leaves the story unplaced; it does not delete its text.

The graph admits pages, stories, text frames and the style/furniture
records defined below, and one row per file the images name. A page
requires id, width and height, with optional bleed. A frame requires id, story, x,
y, width and height, with optional inset, columns and gutter; all lengths are exact context-free native values.
Width/height and usable column sizes must be positive. No transforms or external
references are admitted. Missing, duplicate, unknown, malformed, dangling or cyclic
fields refuse with a source-associated diagnostic. There is no coercion from text,
Lua or a relative unit into geometry. This is a closed schema. A `\story` has no placement of its own: it needs a frame, and is
otherwise reported unplaced. A `\paginate{...}` places its own text on the pages it
generates; in the graph that text is a story with the paginate's id, which no frame may read.
A single optional root Lua setup is admitted but parsing/model queries never run it.

A page or paginate may name artworks in `decorations: [name, ...]`, or on a paginate by page
`(first: [...], rest: [...])` and on a page `(rest: [...])`; each paints whole, in list order,
before the page's own content. An artwork's repeated text is `\frame(...)`: `id` (one text per
id in an artwork), exact `x`, `y`, `width`, `height`, braced Content and optional named `style`.
Unresolved names, keys a page or paginate cannot have and unsupported fields refuse, located.

Each use of an artwork on each page composes its text afresh through the existing native
story/frame composition and scene owners, inside the artwork's groups. The copies have distinct
page/use/item associations and are always visually read-only, including uniquely forwarded
Content and empty markers. Geometry/provenance never permits editing the artwork through a copy.
Source story/frame operations explicitly reject derived rows. The graph retains original Content
handles. Artworks, repeated texts, source stories, resolved copies and frames have no count
ceiling (ROADMAP D11). The internal ID `@page/use/item` (the use's own id, or a decoration's
artwork) must fit 63 bytes. The source graph query exposes repeated-text records separately from
editable source stories/frames. The Publication panel sets a declared page's or paginate's
decorations list. Repeated text remains source-declaration-owned, with no invented native inverse
edit.

Native `\page-number` in repeated text generates decimal text for the one-based
current authored page order, for example furniture Content `{Page \page-number}`. A
registered Lua command can return the same value through `doc.page_number()`. Ordinary
story/prose evaluation has no page context and the operation refuses there. Page
reordering recomputes the number without source rewriting. Preparation/replay binds
the same explicit page context; generation retains existing trust and resource limits.

Checked source planners edit a page's decorations and move a use of an artwork by its own `x`
and `y`; there is no per-use override of an artwork's parts. All plans require the exact current source owner/revision and stage
caller-owned insertion bytes before the shared journal can commit.

Named text presentation is source-owned in `\style(body, font-size:12pt,font-weight:400)` declarations. A record may
name one `base`; identifiers are unique, cycles/dangling bases refuse, and the
styles have no count ceiling; inheritance is bounded at 16 levels. Properties use the
existing closed Style vocabulary: font-family, font-size, language, strong and
emphasis. Values retain the native typography validator and exact units. A style
contributes its nearest declared value for each property; unspecified values are
inherited from its base, then from the enclosing text context. Local explicit
Style properties win over named contributions regardless of argument order.

A story's optional `style:body` supplies its default text presentation;
`style:none` uses document defaults. Relative `em` values resolve against the
actual enclosing document/style context, not an unrelated engine baseline.
Within a story, `\format(body){...}` uses the same declaration resolver.
The graph query and checked story-reference planner never execute Lua, mutate
source, or confer visual authority. Missing/stale names refuse rather than
silently falling back. The planner changes only the reference (or inserts a
missing field), preserving Content/comments and accepting an exact no-op.
The Publication panel applies or resets the selected story’s named text style through
a captured source/revision intention and operation 31. It shares the native journal
and action-result ownership with other publication controls. “Apply to native selection”
captures the existing current native token and applies a named reference through
operation32. Its scoped source/Unicode/footprint proof and owned batch preserve all
selected and unrelated bytes. Missing declarations, collapsed/generated/stale
selections and unproved ranges refuse visibly. This is an explicit inner contribution,
not arbitrary replacement/removal of existing Style scopes. Story defaults additionally admit paragraph properties in each named declaration, flat
like every style property: `\style(body, leading:20pt, space-before:0pt, space-after:6pt,
composer:line)`. Each property inherits
independently, nearest declaration first. The story's explicit `composer` wins
against the named default. Lengths are exact nonnegative absolute values; leading
must be positive. Unknown, duplicate and relative properties refuse.

A paragraph declaration also admits `break-before:none|column|frame|page`.
The nearest declaration wins, including explicit `none`; resetting the field restores
inheritance. A paragraph scope overrides the story default for its contained
paragraphs. A break the position already satisfies does nothing (LANGUAGE_12 §7): with nothing
set yet in the current column, a column break stays, and a frame or page break stays when that
column begins its frame or page, so `break-before: page` on a paginate's first heading adds no
page. Otherwise a break leaves the current finite column; frame/page breaks skip the remaining
columns of the same frame/page in thread order. Authored page array order does not change the thread. The preceding paragraph's
after-space is consumed first, then the break, then this paragraph's before-space.

Spacing at region boundaries follows LANGUAGE_12 §7. A paragraph's before-space is dropped at
the top of a column, frame or page (nothing used yet in that column), except when the paragraph
has `break-before: page`, which keeps it whether or not the break moved anything, so a chapter
opener with that break keeps its space on every page. `break-before: column` and `frame` drop it
like any other top: only an explicit page start keeps it. A paginate starts on a new page, which
counts as one: the top of its first page keeps its first paragraph's before-space, and its later
columns and pages drop it (the frames route's `opens_page`, from the story's `paginated`). A paragraph box's top inset
is space inside the box, not before it: a top keeps it. No spacing crosses a column's end: an
after-space, or a before-space wider than what is left, is cut there, and the next line starts
at the next column's top, which then drops the next paragraph's before-space. A paragraph whose
before-space fits but whose first line does not moves on with nothing before it; a list item's
before-space is judged where its marker stands. Text set past
the last column (the virtual overset suffix) has no top, and spacing accumulates there. The
optimizer (`litryn_optimizer_flow_before`, `litryn_optimizer_flow_spacing`) and the placement
check (`place_plan` and the plan-less `place_thread` in `pagination.c`) decide this separately
from the same inputs.

Balanced columns (`column-balance: true` on a frame or a paginate, LANGUAGE_12 §5). After its
paragraph loop the optimizer balances the frame holding the text's last line, when that frame
balances, has two columns or more and nothing is overset (`litryn_optimizer_balance`,
`litryn_paragraph_flow.balance`). Its columns share one measure (`litryn_publishing_column
_materialize` rounds a balanced frame's column width once) and a line's height does not depend on
where it stands, so balancing places the selected lines again and never breaks them again: a
trial is the loop's own placement, from the cursor the loop entered the keep group holding the
frame's first line with, with every column of the frame cut to the trial extent; transitions,
floors, the spacing rules above, a short drop cap's missing lines and the keep rules, which raise
floors as the loop does, all apply. A trial fails when a line ends past the frame or a line
before the frame would move. The least extent is found by a threshold scan: each failed trial
records the least extent above its own at which any test of a balanced column would go the other
way (a fit, a spacing cut, a column filled exactly, a drop cap's room), every extent below that
repeats the trial, and the scan starts at the tallest line or the lines' total over the columns.
It charges no search budget and enters no plan key: plans are stored as composed, so a reused
plan balances as a cold one does; the story's layout key holds each frame's flag
(`native_publication.c`). The plan carries the frame and its extent (`litryn_publishing_flow
_balance`), and `place_plan` uses that extent for every fit, cut and top of the frame's columns
and refuses a limit on columns that are not one whole frame, one not below the columns' extent,
or a frame not holding the last line, or any with text overset. The page count and the
speculative composition at the last page are unchanged: a balanced frame holds what it held.

Split paragraphs (`split`, LANGUAGE_12 §4; LANGUAGE "Split paragraphs"). A split paragraph's
lines have its lane's measure in every column (`litryn_paragraph_flow.split_measures`), so its
breaks do not depend on where it stands; after its search they are placed again in lanes from
where its first line could start (`litryn_optimizer_place_lanes`): the least band height, each lane
taking lines while they fit, or past the column's end the lanes filled to it and the rest split
again at the next column's top. A balancing trial places it with the same function at the trial
extent. The plan carries each paragraph's lanes and every line's lane
(`litryn_publishing_flow_plan.splits`, `litryn_publishing_flow_position.lane`), which `place_plan`
checks: lanes in order from the band's top, each line at its lane's place and measure, within the
column. Each placed line carries the box it is set in, its lane's within the band, which glyph
geometry starts it from and the display gives as its line box; a paragraph box paints across the
column (`litryn_text_display_view.line_columns`). The lanes enter plan keys through the paragraph
identity (lanes, gutter and lane measure).

Spanning paragraphs (`span`, LANGUAGE_12 §4; LANGUAGE "Spanning paragraphs"). With a spanning
paragraph in a thread of frames with columns, the optimizer's regions are bands made as composition
proceeds (`paragraph_bands.c`): the list holds the bands closed so far and then the default
continuation for the span class of the band holding the cursor, a pure function of (frame, top,
class): that band's regions from its top, then each later frame's at its full height. A paragraph
of another class closes the band (`litryn_optimizer_band_change`): a band of columns is balanced by
the balancing search over that band's regions alone (`litryn_optimizer_balance_band`), a span band
ends below its lines, and the list past it is made again for the new class below it, or from the
next frame's top. Keep groups end at a class change, so no rewind reaches back across a close;
inside a band, region order is the flow's ordinary order. A spanning paragraph's measure is its
span's (`litryn_paragraph_flow.span_measures`) in every region and it takes the exact search, never
the uniform index made at a column's measure. A span band's top below another band is no column
top: the span keeps its before-space there. The final band of the frame holding the last line is
balanced only by `column-balance`. The optimizer view returns the regions and their bands (frame,
first column, columns, top); text layout maps them into the plan
(`litryn_publishing_flow_plan.regions`, `span_columns`), whose boxes are made by one function,
`litryn_publishing_region_materialize`. `place_plan` checks them independently: bands in thread
order, none above the one before it in its frame, a band of columns holding every column at its own
width, a span at the start or end edge; each paragraph's lines in regions of its own class, a
paragraph of another class going on in the next band, keep chains ended at a class change. Glyph
geometry and the display's line boxes take the region box. The span enters plan keys through the
paragraph identity (columns, edge and measure, words 12 and 13); stories with spans neither shift
nor reuse placed lines and replay their plans. Stories without spans are unchanged.

The baseline grid (`baseline-grid`, LANGUAGE_12 §4; LANGUAGE "Baseline grid"). With an aligned
paragraph text layout gives the optimizer the grid's increment and start, each rounded once, a
tolerance of 2⁻¹⁶ inch, and each paragraph's alignment (`litryn_paragraph_flow.grid_align`). One
rule, `litryn_layout_grid_place`, places a line: from where it would stand, its baseline moves down
to the first grid line at most the tolerance above it, never above its region's top. Every
placement calls it through `litryn_optimizer_grid_top`, with the region's grid origin (its top
within its frame: a span band's top, else zero): the search before each fit, balancing trials, a
split paragraph's band top. A table's paragraphs, the lines beside a drop cap after its first, a
marker's line and the virtual suffix are not aligned. The fit then holds the moved line, so a
balancing trial learns its thresholds as before. The plan carries the alignments and the tolerance
(`litryn_publishing_flow_plan.grid_align`, `grid_tolerance`); `place_plan` reads the increment and
start from the publishing model, not the plan, recomputes each aligned line's place from the block
layout's baseline with the same rule and refuses any other, the same for a lane part's top. The
grid enters plan keys through the paragraph identity (aligned, increment, start; words 14 to 16, 17
words with a grid). A kept plan shifts with a paragraph moved by an edit above only by whole grid
increments, both starts below the grid's start by more than the tolerance, where the rule repeats
with the grid; otherwise it replays. Stories with no aligned paragraph are unchanged.

A table breaks between keep groups of rows (LANGUAGE_12 §8, AUTHORING "Tables"); its row parts
(`litryn_paragraph_flow.row_roles`, the plan's `row_roles`) enter no plan key: where a row may
stand is decided again on every build from the incoming cursor, the header rows' extent (added to
a continuing row's cursor before its plan is looked up, so it reaches the key through the cursor)
and the footer rows' extent held back (asked only where a row closes, never inside a stored
plan); a table placed again for its footer rows rewinds through the store like a keep group.
`place_plan` checks continuations, header room and footer room apart from the search. Repeated
rows are paint: while a document repeats rows every page's paint key is computed afresh and no
line paint is copied from the last publication (`repeated_rows_follow_edits`, equal to verify's and to cold).

Missing destinations leave the remaining text explicitly overset. Further breaks
cannot restart that virtual suffix or invent paint. Exact reuse includes the break
and remaining frame/page boundaries; checked placement verifies the same boundary
against the actual graph independently of search. The existing declaration form
sets/resets this field through the shared journal, with exact no-op/replay semantics.

Paragraph declarations also admit `keep-with-next:true|false`, `orphans:0..8`
and `widows:0..8`. They inherit independently; explicit false/zero restores
unrestricted behavior. Orphans is the minimum number of physical lines before a
split, widows after a split; zero or one is unrestricted. A paragraph wholly in
one region is exempt. Keep-with-next joins consecutive paragraphs: each finite
paragraph end must share the next nonempty paragraph's first region. The last
paragraph cannot demand a nonexistent successor. Paragraph scopes override story
defaults through the same native resolver.

The selected composer tries the current flow position, then moves the complete
violating keep group monotonically through finite regions and recomposes at their
actual widths. Explicit frame/page breaks still restrict retry destinations. This
is a bounded deterministic rule, not global paragraph-placement optimization or
redistribution of already painted lines. Every trial charges the existing budgets;
constraints are never relaxed to fit. Impossible groups remain explicitly overset. In a
paginate, whose pages grow while its text is overset, a pass that places no more lines than the
one before (a group no fresh column top can hold, footnotes' demand included) stops the growth:
the text is refused, problem 3091, located at the paragraph holding its first unplaced line,
rather than pages added until the search budget is spent.
Independent native placement checks the final split/chain geometry. Warm and cold
runs produce the same layout and budget admission. The declaration form sets or
resets these fields through the existing source-only transaction, with exact replay,
no-op, inheritance and shared Undo. The bundled Paragraph keeps example exercises
both split minima and keep-next, including native input after reflow.

The native publisher materializes these defaults once per story. Leading is a
minimum line extent split 10:3 above/below the baseline, with nearest ties-even
Q31.32 rounding; actual font ascent/descent may exceed those minima. It never clips
large text. A positive leading that rounds to zero refuses. Before/after spacing
replaces the corresponding native paragraph default, including an explicit zero;
adjacent spacing adds and is never collapsed. These resolved values participate in
existing exact frame/reuse inputs. Local inline `\format(...)` contributes text
properties only; applying it to a word does not change the surrounding paragraph's
composition. A named declaration can also contain composition options such as
`hyphenate:true, word-spacing:(max:120%)`. This uses the existing document composition
schema and native validator, applying document defaults, then base declarations,
then the selected declaration. A named override can omit an inherited value.
Individual fields, including each part of a justification range (`word-spacing`,
`glyph-scaling`, `letter-spacing`), inherit independently: a part writes only itself. Each
contributing record must be valid against its inherited configuration. Root
configuration defaults to fit-first when the objective is omitted. Unknown/duplicate fields, invalid types,
quotas and unsupported combinations retain ordinary native diagnostics.

Story defaults therefore carry actual native text, leading/spacing and composition
policy; inline `\format(...)` still contributes only text. An explicit
`\block(caption){...}` scope supplies named text and paragraph-record
values to each contained paragraph. It establishes boundaries before and after
its Content, including adjacent scopes with the same name; surrounding flow regains
its original defaults. Leading/spacing/composer inherit unspecified fields from
the story, and a locally declared composer overrides the story choice. Generated,
forwarded and persistent-empty Content retain their actual ownership. No paragraph
is inferred from its first glyph. Nested paragraph scopes and introduction of a
paragraph scope inside a native heading refuse; a heading inside a paragraph scope
retains its heading semantics. Inline-only realization refuses block scopes.

Paragraph scopes apply the declaration's composition properties through the same
native cascade as story defaults. Explicit local `composition` records override
individual fields after the named chain. Source, Lua Content and native layout
share these values; character styling stays independent. Exact reuse includes all
effective composition parameters as well as metrics, spacing, composer and incoming
flow. The Publication panel applies a named paragraph style to a fully selected,
current native paragraph by inserting one checked scope around its original bytes.
Mixed Strong/Emphasis wrappers and exterior comments remain exact. Partial or
multiple paragraphs, interior comments and unsupported structural owners explicitly
refuse new-scope insertion; no partial setting is applied. For an existing scope,
select its entire sole paragraph to replace only the literal style reference. Equal
names are a source/history no-op. The original wrapper and all Content bytes remain
exact. A scope containing additional paragraphs (including empty, suppressed or
overset siblings), generated/generic interior calls or an unproved outer forwarding
boundary refuses replacement. Discovery from native scope metadata is not authority:
the source planner independently proves the entire wrapper lies inside the original
editable Content. Its operation-local Content projection supplies shared whitespace
and Unicode checks; it cannot be reused by unrelated mutating planners. The bundled
paragraph example provides native geometry, input, reference replacement and exact
Undo witnesses.
The Publication panel edits a named declaration's minimum leading, before/after
spacing and composer independently of its references. Values are exact points
(decimal or fraction); “Use inherited value” removes only that local override.
The native source planner preserves surrounding comments, record spelling and
all other bytes. Comments inside a changed value/binding cause explicit refusal.
Equal declared values are no-ops; equal inherited values still create a local
override. The shared journal covers set/reset, and all current references recompose
under their existing native owners. The panel shows current declaration evidence
separately from typed values; routine queries cannot change a captured intention or
erase an action refusal. The same form sets/resets font family, exact absolute font size, language, Strong
and Emphasis. Family/language inputs are literal UTF-8 values, not source snippets;
the native owner quotes them and validates language tags. Existing relative size
expressions remain supported in authored source; panel assignments use points.
Identical canonical text-property spelling is a no-op, while an equivalent alternate
spelling can canonicalize that selected value once. Unavailable families report
render failure with the accepted source/journal intact; source-only declaration
controls can repair the family without current visual geometry. Composition declaration controls set/reset automatic hyphenation, the min and max of the
word-spacing, letter-spacing and glyph-scaling ranges, and optical protrusion. Each part is an
exact Ratio within its range. Setting a part of an absent range introduces that range's record
with the one part; a part writes only itself, and a reset removes only that part. The normal
resolver still checks the resulting
inherited combination; a render failure never rolls back acknowledged source.
Typed input is separate from queries and old-document actions cannot overwrite
current feedback. The declaration form also sets or resets `align:start|justify`.
Line breaking is always optimized (there is no `line-breaking` setting). Under `fit-first`, start
alignment retains paragraph-wide or line-oriented search, hyphenation and logical-start
optical fitting without stretching spaces. Its soft-line shortfall is scored against
the fitted measure; overflow remains the first criterion. Expansion or tracking with
start alignment refuses explicitly, rather than disabling requested typography.
Justified composition and its objective are unchanged. The private scoring/replay
contract is defined in [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md).

The explicit native evaluation service can select one story from the exact graph,
source and authored owner. Root setup and document style/composition defaults apply
through the existing evaluator; only the selected Content is traversed. Each story
has the existing isolated invocation semantics, with no cross-story mutable Lua
environment. Generated and uniquely forwarded Content retain their distinct native
provenance. A blank story realizes an empty flow. Results copy the stable story ID
and own their materialized data; graph/body handles still require their original
borrowed authored snapshot. Selected-story paint is produced through the frame
composer described below. The native presentation owner now accepts an explicit
original graph/story association, captures its native frame geometry and editing
evidence, and serializes a selected-story result. Source, frame, inspection, interaction and serialized
output are staged and discarded together on any failure; no partial owner escapes.
Blank markers receive only their real native caret. The envelope identifies the
selected story and overset state; it is not a complete multi-story publication.
Its fallback dimensions derive from the first authored page body, while actual
variable page/column geometry remains in SVG and the inspection packet.

A private complete-publication query owner now assembles real story presentations
without combining their semantic/render-frame owners. Each child must match the
original Source/authored body, current publication and common retained font resource
owner. Combined lines follow authored page and page-tree paint order; reading
order remains story/thread order. Component, target, cluster and caret namespaces
have explicit global-to-child mappings. Overlapping targets remain ambiguous and
cross-story ranges refuse. A noninteractive authored-break record stays paired with
its real following cell. The combined reader is detached, but mutations still need
the original child's current source and private target proof. Child owners remain
immutable and alive through scene destruction.

The complete-publication producer evaluates and captures all stories, owns their
immutable child presentations and combined scene, and keeps one exact source copy.
Evaluation, projection, selected lines (including overset), outline work, target
capture, inspection and caret construction consume remaining allowances across
stories. One search budget includes cold-equivalent admission for reused plans.
Depth and individual-query ceilings remain local; the scene has its own aggregate
query/index limits. A shared allocator charges simultaneous retained and scratch
storage, rather than adding unrelated historical peaks. Font-provider allocations
retain their existing separate boundary. Failed production releases all partial
owners and leaves the caller's previous publication untouched; it never commits
source or history. This explicit execution operation requires the caller's trust
gate. Each story may borrow its own stable-ID reuse store; the cold route remains
independent. Capture-only story production omits duplicate source copies, packets,
SVG and HTML.

A session with plan reuse also retains each story's evaluated and captured result
between publications (`litryn_story_store`, a bounded quarter of the publication storage; a
result that does not fit is simply recomputed). It is reused only on an exact byte comparison of everything
that story reads: its declaration, its frames and their geometry, its own semantic
entries, and the whole semantic index once its body mentions `\ref`, `\contents` or
`\link`; and, for the whole store, every other root declaration, page geometry, fonts,
resources, library digests, the baseline and the registration allowance. Repeated text
keys on its record and its page. A story during which any extension ran is never retained,
because nothing states what it read. Any change to the store-wide inputs,
including a page-count change, currently empties the store, and a story whose frames
moved to other pages is recomputed.

Reuse replays the story's whole cold accounting (document, capture and search budgets,
and storage), so a publication is admitted or refused exactly as if computed. A retained
result grants no authority: the handles and source offsets in it are those of its
capture, and a handle does not survive an authored update. Paint, hit testing and the
reader's packet use only its logical geometry, with its source positions moved by the
distance its declaration moved. Selecting, formatting or otherwise acting on a story
first re-evaluates and recaptures it from the current source, and that result must
paint identically before it replaces the retained child; a stale target is refused as
for any publication. Omitting the store is the independent cold route, and
`litryn.publication_locality` and `litryn.editor_flow_plan_reuse` hold every warm
publication, snapshot source offsets included, byte-equal to it.

The native
scene painter now emits the complete authored page set once, with one shared outline
dictionary and the same exact global line/cluster namespace as inspection. It uses
the existing SVG tuple/transform writer; a temporary bounded paint projection never
becomes a combined semantic or render-frame owner. Every child line must occur once,
with matching publication, resource owner and paper geometry. Source commands and
user markup never enter the generated SVG. The complete-publication session adopts this paint through the shared current-reader
owner described below; native edits always resolve to an original story proof.

The private live/editor session now accepts explicit selected-story preparation by
stable ID at the expected source revision. It uses the existing trust gate,
publication generation, candidate/adopt slots and one native journal. The graph
is derived from the current frontend for the operation, not retained as editable
state. A new story at the same source revision acquires a fresh publication;
previous-story targets cannot edit it. Failed preparation retains the last-good
owner, and source commitment remains independent of rendering. Complete
preparation never implicitly selects a story. The shared worker/host now exposes revision-bound graph queries and selected-story
preparation through the current application wire; see [EDITOR_APP](EDITOR_APP.md#publishing-graph-and-selected-story).
Graph queries do not execute Lua. The Publication panel selects a story and
changes its explicit composer through this same session owner. The same panel returns to the complete multi-story canvas without changing source.

Selected-story semantic snapshots retain comparison-only original Source/authored
associations and the selected body handle. Direct story text uses an explicit
DIRECT_STORY capability acquired from the original graph and matching evaluated
scope. Root-document admission cannot substitute for it. All direct and uniquely
forwarded story targets require the original owners and current semantic identity;
a same-byte Source or separately lowered snapshot is not an interchangeable owner.
The scoped planner preserves unrelated bytes and refuses stale input. Generated
and repeated output gains no direct target. These source-planning capabilities do
not supply native caret geometry by themselves. Frame-bounded native capture now
combines them with current geometry; editor adoption remains required before visual
input. Existing authored hard-break atoms retain whole-atom source boundaries;
nonpaint logical coverage permits ranges across them. Empty hard lines receive
only their actual native composed-line singleton and adjoining source-break proof.

Checked commands identify SourceId, expected revision, object kind/ID and field.
They produce minimal source edits against exact authored origins. The existing
native coordinator now reserves and commits the complete edit/history batch. Neither
pointer feedback nor a derived graph writes Source independently. Comments and
unrelated bytes remain exact; comments inside a replaced expression cause refusal. Comments outside its exact
replacement span remain untouched. A pointer gesture commits once on pointer-up; Escape has no source effect.
The private session now exposes revision-bound multi-field frame geometry commands with identical
receipt replay, exact-value no-op, shared Undo/Redo and source/render independence.
Combined dimensions are validated before any edit is staged; edits follow actual
source order even when properties were authored in a different order. A combined
resize commits once rather than passing through invalid intermediate dimensions.
A complete-frame-order intention for one story rewrites only that story's `through:` list,
in one transaction. It requires a permutation of all that story's existing
frames; missing, duplicate, foreign or stale identities refuse. Page/paint order
and story Content are unaffected. An unplaced story accepts an empty no-op.
The caller's list is an intention, not a second mutable graph; the next derived
snapshot resolves the authored links again. Exact receipt identity includes the
bounded ID list. This operation reorders existing frames without transferring story ownership.
Creation inserts one compact record in its page's ordered body and
splices it at the requested story position (empty `after` means the head). A
UI duplicate uses the same checked operation with copied explicit properties and
a fresh ID. Deletion removes the chosen record and its own comments, preserves
outside comments/trivia, and reconnects the predecessor; the final frame's deletion
leaves the story's Content exact and unplaced. The planner reuses the core name rules and parser comment scanner
for new IDs and existing sequence gaps; it does not invent a second lexer. These
two private dependencies are explicit in the module check. No existing record or
story is reserialized. All object planners
check that the prospective source length does not wrap before publishing their plan. Source
editing itself retains its existing independent admission/error behavior.
The same coordinator now accepts an explicit source-only story composer change.
It replaces only the existing `paragraph`/`line` value or inserts the missing field
inside that story record. It preserves Content and unrelated bytes, accepts an
exact semantic no-op, and uses the shared journal and receipt replay. This operation
is available without Lua execution consent; rendering still requires explicit trust.
It is never a budget-triggered fallback.
The composer operation is exposed through the Publication panel and worker
operation 25. Frame mutations are exposed through wire operations 26–29 and the shared host;
the Publication panel exposes numeric geometry, creation/duplication, deletion
and complete thread order. The complete page canvas also exposes the frame tools described below. UI lengths are parsed as exact nonnegative decimal/fractional inches;
there is no floating-point source conversion. Submission captures a complete
intention before the source barrier, refuses superseded source, and never queues
an automatic retry. Creation validates its own ID/columns fields; those draft
values cannot suppress a separate Delete or Thread action.

The native page-geometry service materializes each column boundary from exact
rational frame/inset/gutter values using the existing Q31.32 ties-even conversion.
It rounds absolute boundaries, avoiding cumulative drift from repeatedly adding a
rounded third-width. Positive columns that collapse at native precision and numeric
overflow refuse without publishing partial geometry. These page-local boxes grant
no editing authority and do not compose or paint text.

The paragraph optimizer now accepts a positive physical-line width prefix with an
explicit uniform tail. Widths participate in exact search, mandatory-boundary state,
scoring, replay and plan-reuse identity. Different line ordinals cannot dominate
each other when they face different future measures. The independent exhaustive
path oracle covers variable widths with spacing, expansion, tracking, fitting and
hyphenation; the uniform caller behavior remains unchanged.

The pagination owner can assess a composed story against its finite frame thread.
It follows thread order then column order, drops before-space at a column's top and cuts
spacing at a column's end as above, keeps native lines indivisible and reports an unplaced suffix rather than clipping
it. Absolute line coordinates include frame translation once. Every nonfull column
attempt must agree with the line's composed measure, including a skipped column;
a mismatch records the line/column and makes the entire assessment non-publishable.
This matters because recomposition at a different width may change the line height.
Overset is line-based, not a claim that excess trailing spacing is visible content.
These read-only results borrow the immutable graph and native geometry chain; they
neither grant editing authority nor compose text. The exact optimizer now has a finite-region route that selects widths jointly with
native candidate height and flow state, with a complete-path reference oracle.
It retains virtual overset lines and verifies their vertical facts on full replay.
The selected-story producer below supplies exact dependency identity for plan
reuse and emits native frame paint. Frame inspection/caret capture retains exact
column boxes and reading order. The Live publication/input owner combines these results with the original story
proofs; neither assessment nor paint alone grants editing permission.
No iterative guess-and-clip route is admitted.

## Composition and output contract

The publishing route uses one composition in editing and proof output. Paragraph-wide and line-oriented composers are authored choices, never
quality levels selected by timing. Applicable typography remains enabled during
input. Exact cold/reference and incremental results must agree across edit history,
cache state and supported runtimes. Old paint may be visible while pending but has
no current editing authority. Failed layout preserves acknowledged source/history.

Frames consume a story across explicit columns and pages, with native geometry,
current text mappings and explicit overset. A variable-width thread requires real
per-line measures; uniform-width composition followed by clipping is not admission.
The complete canvas and selected-story panel share the same native composition.

A paginate's text is sized once per paginate, in page order, against that paginate's
remaining capacity; the final composition must use exactly the resolved occurrences.
Each prepare reports a continuation outcome: ready, unplaceable (a line fits no text area of
its pages), limit (the most pages a 32-bit page number counts; sizing otherwise doubles a
paginate's capacity while it is overset) or search (sizing exhausted the bounded paragraph
search; the paginate and exhausted kind are named), plus the count of unplaced stories. Texts whose regions and overset suffix share one measure use the
uniform paragraph search and then place that path exactly; regions of differing
measure use the exhaustive flow search, which ordinary paragraphs exceed. See
[AUTHORING](AUTHORING.md#continuation).

## Selected-story paint production

`text_layout.frames` admits a graph/story with its authored (or default fit-first)
optimized composition policy. It materializes the actual thread columns, resolves native
paragraph struts, and uses actual candidate font metrics during finite-region
search. Declared paragraph spacing is a resolved per-paragraph value array; the
uniform route's geometry-dependent spacing callback is not interchangeable.
Selected region/start facts pass to pagination's checked plan path, which verifies
width, height, monotone flow, exact spacing and the virtual overset cursor against
the final native line geometry. It does not guess a width from a completed layout
or infer skipped-candidate fit from geometry at another width.

Native glyph and display owners then preserve original composition identity while
painting authored page and page-tree order. Detached capture retains reading order, page boxes,
exact mapping ranges, resources and an explicit overset result. Ordinary page
prototypes cannot be mixed into this request.

The producer can reuse exact selected paragraph plans with current text/font/policy,
resolved strut and spacing matches; in one measure the incoming flow cursor and frame
heights are not part of the key ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)). Hits
restore outgoing flow state when the placement inputs also match, otherwise their breaks are
placed again by the exact flow placement, and always replay against current owners,
producing fresh mappings. Elsewhere changed dependencies invalidate downstream search until
exact flow convergence. Source evaluation and shaping still execute; this is not an effect cache.
Independent cold composition remains available by omitting the reuse store.
An optional story `composer:paragraph` (the default) or `composer:line` selects
paragraph-wide or line-oriented composition. The latter evaluates real next-line
candidates with all selected typography active and fixes each selected prefix;
it never acts as a budget fallback. Both policies have cold/reuse native witnesses.
Named paragraph scopes supply their explicit composer overrides through the same native per-paragraph policy.
The Live editor retains exact per-story plan reuse while using the declared composer.  Story inspection and detached native caret capture now use exact column bounds,
reading order, and separately admitted source owners. Selected-story adoption uses the existing current-reader owner. Multi-story publication uses the same child proofs. Existing SVG fragment
painting validates geometry/diagnostic tuples; this alone is not preflight or a
complete proof export and cannot hide the explicit overset result.

Source-bound story Text may contain existing `\newline` atoms. Typing beside
them and selecting/deleting across them uses exact native logical coverage and
whole-atom source planning, including shared Undo. Break coverage records grant no caret of
their own; actual composed empty hard lines have independent native singletons.
Generated/repeated text remains read-only. Shift-Enter inserts no hard break. Plain multiline paste
uses the same native planner and current caret authority; its normalized LF bytes
become explicit hard breaks in one shared history transaction.

Copy/Cut extract plain UTF-8 from a current admitted native selection within one
story. Paragraph boundaries and hard breaks become LF; formatting commands are not
copied. The extractor allocates nothing and refuses stale, cross-story or generated
ranges. Browser clipboard write must succeed before Cut revalidates the original
selection and submits one checked deletion through the existing shared journal.
Changing selection/document during clipboard permission never causes a later edit.
The operation does not create a second text owner or source serialization path.
The current app-wire contract is in [EDITOR_APP](EDITOR_APP.md); the inspection packet is in [NATIVE_INSPECTION](NATIVE_INSPECTION.md).

## Scoped publication snapshot

The complete-publication serializer emits HTML snapshot 4 (flat control 3): one exact source, one
native query packet and one authored page set, with semantic metadata scoped by
story ID and evaluation identity. Selected-story snapshots are version 2.
The existing inspector adapter validates bounded story records and concatenates
only its read-only transcript. Native target logical offsets, packet bytes and
source remain untouched. Component/target namespaces follow native scene story
order; inspection IDs never substitute for the original child source proof.
Overlapping paragraph mapping ranges refuse before traversal, so malformed
metadata cannot multiply the bounded mapping work. The live session stages and
adopts complete output through its existing revision/generation owner. A selected
story remains an explicit focused view; returning to all pages changes no source
or history. Complete snapshots do not fabricate one combined semantic view.
Native edit/reveal/format requests resolve global IDs to the original child proof,
and cross-story ranges refuse. Once the publication's editing index is built from every story's
cells, each story's own index releases its query structures and keeps its descriptors
(`litryn_native_edit_release_queries`): descriptor and stop lookups still answer, every other
query refuses. A range is then proved once, on the publication's index over those same cells,
both for an edit's selection and for the post-edit relocation; a selected story, which has no
publication index, keeps and uses its own. On the 110-page report this took the worker from 571
to 531 MB after a render and its peak from 1.48 to 1.37 GB. A publication of one freshly captured story whose
lines keep their own order, under the same identity and page boxes, has every base zero and every
renumbering the identity, so its assembled descriptors would equal that story's own entry for entry:
the scene borrows the story's inspection and editing index instead of building equal copies, and the
story keeps its queries (`litryn_native_scene_borrowed`). A retained story, several stories or any
reordering builds the publication's own as above. On the report this took the worker from 531 to
398 MB after a render and its peak from 1.21 to 0.94 GB, and a keystroke about 5% faster. Per-story exact reuse follows stable story IDs,
with cold controls and fresh mappings; it never skips effectful evaluation.
Source length is the caller's allowance; publication collection keeps only its
node cap.

The complete-publication owner copies stable story IDs and the exact source,
then stages packet, SVG and HTML under its existing shared memory allowance.
Failed serialization retains its previous output. Original graph/frontend owners
may retire; comparison-only original source tokens never grant current permission.
Fresh post-edit relocation uses the same exact source-stop proof as single-story
output and maps only admitted stops into the current scene. Unplaced or ambiguous
endpoints gain no caret. A single blank story may select its real initial marker;
a multi-story publication does not guess which story the user intends to edit.

## Object canvas controls

The complete-publication view offers separate Text and Object tools. Object controls
are a temporary SVG overlay over the current native page coordinates; they do not
supply text geometry or source authority. Selection populates the existing numeric
properties. Drag inside a frame to move it, or its lower-right handle to resize.
Displacements snap to a 1/64-inch grid relative to the original exact position or
size. Arrow keys move; Alt+arrows resize; Shift changes the displacement to 1/8 inch.
Numeric properties retain arbitrary admitted exact fractions. Escape cancels a drag.

A gesture captures document/revision/publication and the read-only graph. Only one
pointer owns it. Release submits one existing checked native geometry transaction;
no source changes during pointer motion. Invalid geometry refuses atomically.
Source changes, replacement publication/graph and document replacement retire the
controls and any pending gesture. Old-document completions cannot write current
feedback. While the canvas has no current graph (an edit's graph not yet read, or another
query in flight) the handles drawn from the last graph stand, inert. A press on one waits,
shown busy on what was pressed: the next installation that is current, or the same one current
again once the query ends, selects the object of the same key and takes up the gesture if the
pointer is still down. An object without an id is `#N` of its revision and is found only in a
graph of the same tree shape. A press the current graph cannot take (the object gone, another
tool chosen, no current graph within ten seconds) says so on the canvas line and selects
nothing; it is never dropped silently. Focused keyboard controls reacquire fresh frame controls after adoption
without restoring stale capability tokens. Undo uses the same journal as text.
The same owner manipulates images, rectangles and lines through their existing
source transactions. Image movement/resizing preserves resource, clip and fit.
A line's resize handle moves its signed endpoint, including a valid sign crossing;
negative or coincident endpoints refuse. Selecting an object populates its existing
numeric panel. No image or graphic obtains text-edit permission.

Object mode displays inch rulers and reference grid lines over native page coordinates.
There are at most33 ticks per axis, with a power-of-two interval no smaller than1/4
inch and coarser intervals on large pages. Guides do not capture input. Displacement
still snaps to1/64 inch relative to the original object, independently of the visible
reference interval; there is no magnetic edge alignment. Rulers/guides retire with
the controls and never enter source, recovery or proof output. Custom guides and
pointer thread connections are not provided; thread order is an explicit panel action.

## Story capacity

The Publication panel reports native overset for each story in the current adopted
publication. Overset means source text exceeds its threaded frame capacity; it does
not discard bytes or mean an overfull line. Deleting a story's final frame leaves
its Content intact and reports it as unplaced. Select that story's controls to
add or enlarge frames, change their order, or choose the focused story view.

Capacity comes from the immutable native snapshot and is unavailable after reader
retirement. A stale or failed composition is labeled unavailable, never inferred
to fit. Graph queries establish source structure, not successful composition.
Frame gestures also require pending queries/input to finish; a refusal is visible
and does not become an automatic action after those operations complete.

## Page order

The Publication panel moves a selected stable page ID earlier or later in the
authored page sequence. Its captured complete permutation crosses the existing
source barrier and is checked natively at the expected revision. The planner
stages exact source-record bytes before commitment; it never serializes the model.
Internal comments move with their records; all intervening commas, whitespace and
gap comments stay exact. Frame references and story threads still identify the same
objects, even when their reading order crosses the new page sequence. New native
composition derives page indices and current editing authority afresh. Old paint
may remain visible while pending but is noninteractive. Undo restores the original
source, and identity order is a no-op. Repeated text stays owned by its artwork's
declaration.


## Native graphics

The private source graph admits drawn shapes ([AUTHORING](AUTHORING.md#drawn-shapes)) in a page
tree body: `\rectangle` and `\ellipse` with exact `x`, `y`, positive `width` and `height` (or
`area:`), `\line` from `x`, `y` by `to: (x:, y:)`, in its own coordinates, `\path` from its
segments, and an outline drawn at `x`, `y`: a declared one written as a command, or `\union`,
`\intersect` or `\subtract` of the outlines in its body.
Each is opaque sRGB paint: `fill:` a colour, tint or gradient, `stroke:` a colour, tint or gradient at its
width (1pt unless a line record states one), a line's stroke black by default; a shape painting
neither paints nothing. A line holds its end, not a delta; the editor's wire carries its run, end
minus start, which the graph keeps exact. Exact endpoint addition precedes native ties-even
materialization; collapsed shapes refuse. The SVG proof backend also refuses a rectangle or a line
that collapses under its existing nine-decimal output precision (an outline, filled or stroked, is
written as its path); it does not alter the source or generic number formatter. Coordinates are page-local, with no extra body-margin translation. The
Publication panel creates, selects, changes, duplicates and deletes shapes through checked source
intentions; it exposes exact geometry, page, a line's stroke width and the fill's (a line's
stroke's) RGB; Layers owns paint order. Changes use the shared journal. An existing shape's kind
is fixed and it has no id: it is `#N`. Changing only equal values is a no-op; changing a value
containing an interior comment refuses without rewriting that comment.

Paint records: a rectangle's fill (`data-graphic` kind 0), a line (1), a filled outline (2: an
ellipse's four cubics or a rounded rectangle's edges and quarter circles, at most ten segments
held in the record, a drawn outline's rings or a path's outlines) and a stroked outline (3: a
rectangle's edges, rounded or not, an ellipse, or a path's outlines, open or closed), which
follows its shape's fill as one more record of the same source. A box stroked by edge has one
kind 3 record per run of alike edges, its open outline (at most four segments) held in the record
along the edges' own lines, its extent the box's, its alignment already in its points. A frame's own fill and stroke are
the same records of a rectangle in its box, under a source of their own, before its text. A path's record is its segments
translated by its origin, the record's left and top; its right and bottom are the origin plus its
points' furthest corner, so for a path they bound nothing (its outline may lie left of or above
the origin). PDF draws kind 3 as its path with `w 0 J 0 j 4 M S`, so a stroke has butt ends and
mitred joins at SVG's default miter limit; SVG draws it with `fill="none"` and `stroke`. A path's
`via` curve is a quadratic, `Q` in SVG and its degree elevation to a cubic, `c`, in PDF. Native scene paint merges page and
page-tree order with text lines, including blank and zero-glyph frames. Shape paint grants no text
caret or source-edit authority. The complete SVG carries exact graphic diagnostics and
fixed-decimal paths/colors. The browser retains an exactly equal mixed page, but uses complete
replacement when mixed paint changes; the existing contiguous-glyph splice remains limited to
text-only pages. Fresh inspection ownership is unchanged.

## Immutable image paint

The private graph admits `\image` records with an optional `id`, a file (identified by the SHA-256
of its exact PNG, JPEG, TIFF, PDF or SVG bytes), exact `x` and `y` and at most one of `width` or `height`, with the
placement forms of [AUTHORING](AUTHORING.md#images-file-natural-size-fitting-and-cropping), in a
page tree body. Images share the existing object ceiling and ID namespace. The natural size comes
from the file's header (a PNG's pixels and `pHYs` resolution; a JPEG's frame and its JFIF density
when it has a unit, else its first Exif APP1's IFD0 `XResolution`, `YResolution` and
`ResolutionUnit` (2, inch, by default; 3, centimetre), else its first XMP APP1's `tiff:`
properties, as attributes or elements; a TIFF's IFD0 `ImageWidth`, `ImageLength`, `XResolution`,
`YResolution` and `ResolutionUnit`, by EXIF's rules), read by bounded header readers in core when the graph
locates the file, not from source claims; for EXIF orientations 5 to 8 its axes, pixels and
resolution, swap. A PNG's profile (`litryn_png_profile_read`, every chunk header to IEND, no CRC or
decompression) is read there too, so the graph and the optional decoder refuse alike: an animated
PNG (3219), `cICP` (3220), a `gAMA` (4 bytes), `cHRM` (32), `iCCP` (a name of 1 to 79 bytes, a
NUL, method 0, a stream of at least 2 bytes) or `eXIf` twice, or one of the first three after the
data, a `PLTE` or `tRNS` out of its place or shape, a depth its colour type does not have or an unknown
critical chunk (3064), bytes ending before IEND (3215) or after it (3216), a header
that does not read (3064); the decoder adds the CRCs and the compressed data (3216); a file
whose bytes are not what its name ends in (`.png`, `.jpg` and `.jpeg`, `.tif` and `.tiff`, `.pdf` or
`.svg`) does not read. The
optional image provider decodes the pixels, admitting the same resolution: libpng's transforms make
every form straight 8-bit RGBA (a palette and grey below 8 bits expanded, `tRNS` made alpha,
16 bits scaled to 8 rounded, grey made RGB, an opaque form given alpha 255), and libpng is handed
only IHDR, PLTE, tRNS, IDAT and IEND, every other chunk being the profile's and skipped unread.

How an image's pixels are shown is read once, by `litryn_image_colour_read` (`src/image_colour.c`),
for the graph, which refuses, and for the image owner, whose view output writes from; it is the one
place an image's colour space is chosen. Its decisions follow what Chrome and Firefox show of the
same file in the preview's SVG `<image>` (probed 1 December 2026, both colour-managing an embedded
profile in JPEG and PNG, grey and RGB). Orientation is EXIF's IFD0 tag 274, from a JPEG's first
Exif APP1 or a PNG's `eXIf` (`litryn_exif_orientation`); a value that does not read or is out of
range is 1. Colour is one of three:

- Device: the samples as stored, DeviceGray, DeviceRGB or DeviceCMYK. Untagged samples; an `sRGB`
  chunk of any intent; a profile that is sRGB by its colorimetry (below); a `gAMA` alone within 5%
  of 1/2.2 (22 times its value from 950000 to 1050000, libpng's threshold, which both browsers
  apply: Chrome's measured range is 43182 to 47727); a `cHRM` without `gAMA`, which both browsers
  ignore. PDF writes these in the device space of their samples.
- ICC: any other usable profile, written as `/ICCBased` with `/N` the samples' components: a
  JPEG's APP2 `ICC_PROFILE` parts joined in order, a PNG's `iCCP` zlib stream as it is, with
  `/FlateDecode`. An `iCCP` overrides `sRGB`, `gAMA` and `cHRM`, as both browsers read it. A grey
  PNG in ICC or calibrated colour is written as one channel.
- Calibrated: a PNG's `gAMA` otherwise, with its `cHRM`'s white point and primaries, or D65 and
  sRGB's primaries without one: `/CalGray` or `/CalRGB` with `/Gamma` 100000 over `gAMA`,
  `/WhitePoint` and `/Matrix` (RGB to XYZ, white's Y 1) computed from the chromaticities. Chrome
  shows it exactly; Firefox approximates a `gAMA` alone (128 grey at gamma 1 as 186 for 188).

A profile is usable (`litryn_icc_judge`, `src/icc.c`, judged in place without conversion) when its
parts are complete, its header and tag table lie within its bytes, it has `acsp`, version 2 or 4,
the class input, display, output or colour space, the connection space XYZ or Lab, and the data
colour space of the samples (GRAY for one component, RGB for three, CMYK for four); a PNG's `iCCP`
must inflate (growing from four times its stream to at most 1032 times, what deflate can make of
it) to exactly the size its header states, and a JPEG's profile part after the first scan is
refused as the decoder reads it. Anything else refuses at the image (3093): the browsers either
disagree on a mismatched profile (Chrome applies an RGB profile to a grey PNG, Firefox ignores
it) or ignore it, so no output could match the preview. A `gAMA` of zero, or a `cHRM` beside
`gAMA` whose chromaticities make no colours (a y of zero, primaries on one line, a white outside
them), refuses (3218). CMYK profiles were not probed: the preview of CMYK is approximate anyway.

Pixels are decoded only where something reads them. Admission decodes a PNG or JPEG whole to
check every byte and keeps no picture: a PNG streams through one row buffer (an interlaced one
needs its whole picture while its seven passes fill it, the transient state D11 accepts, and hands
its rows after the last) and, when it has transparency (an alpha channel or `tRNS`), traces its outline as it goes (per row, the first column not clear and one past
the last; `litryn_raster_view.outline`), which `wrap: outline` reads instead of pixels; a JPEG's
picture is freed once decoded. A reader asks the file's owner for its pixels
(`litryn_raster_image_pixels`, released after): PDF output decodes each PNG it cannot pass
through (below) for that output and frees it after, and a shadow or glow over a PNG with alpha
decodes it once and keeps it with the file, so its pixels are cached by the file's digest. SVG
output and the preview embed the file's bytes and decode nothing.

A TIFF is read in core (`src/tiff.{h,c}`, no dependency): its header and IFD0, every strip's and
tile's place and byte count against what its compression could make, without allocating, at the
graph (so a cut file refuses there, 3215, and one in a form or compression not read, 3221 to
3223); its decoder holds one band of strips or tiles, never the whole picture unless one strip is.
The owner decodes it once at admission (3216 for damaged data), traces its outline when it has
alpha, notes whether any pixel is not opaque, and writes its preview: one 8-bit PNG per digest
(grey stays grey, a grey or RGB profile carried as `iCCP`, rows filtered by PNG's minimum-sum rule
and deflated at fixed settings, so the same file makes the same PNG), which SVG output and the
preview embed in its place, since browsers show no TIFF. Where pixels are read (shadows and glows,
the outline) a TIFF is straight 8-bit RGBA: 16 bits rounded, CMYK painted as a JPEG's. A refused
TIFF is not offered Convert to PNG in Dependencies: the browser decodes none, so it is saved again
from its own program.
PDF output decodes it again, a band at a time, and writes its samples at their own depth (16 bits
kept) as PNG-predicted Flate rows, in `/DeviceGray`, `/DeviceRGB`, `/DeviceCMYK` or its profile's
`/ICCBased`, with a soft mask of its alpha only when a pixel is not opaque.

The editor's preview (the sections form, [PUBLICATION_UPDATES](PUBLICATION_UPDATES.md)) holds each
PNG or JPEG file once however often it is placed: after the outline definitions, one element per
file, in first use order over every graphic of the publication, `<svg width="0" height="0"
aria-hidden="true"><defs><symbol id="litryn-image-` and the file's SHA-256 in hex, with a viewBox
of its stored pixels and `preserveAspectRatio="none"`, holding an `<image>` of those pixels' size
with `image-orientation:none` and the file as a data URL. Each placement's clipped `<svg
data-image>` then holds a `<use>` of that id with the `x`, `y`, `width`, `height` and EXIF matrix
the `<image>` would have had (Chrome and Firefox show the two alike, every orientation, probed 1
December 2026). The definition's bytes follow from the digest alone, so an unchanged file is a unit
neither wire sends again. A shadow's, glow's or feather's raster, a placed PDF page's box and a
placed SVG's place stay inline, as does every other output: standalone SVG, proofs, complete HTML
and `litryn present` embed the file in each placement and stand alone. The preview keeps each
definition's element while publications still use it, outside the pages (`#litryn-pictures`), so a
kept picture is not parsed or decoded again. A stream of rows
(`litryn_raster_image_rows`) equals the whole decode byte for byte (`litryn.raster_png`, every
bundled PNG and JPEG fixture, cold and kept).

PDF writes each image once however often it is placed: one image XObject, and one copy of its
profile, per file (by its digest, format and smoothing; a placed PDF page by its page and box
too; an effect's raster by its PNG's digest), every use naming it. A PNG whose rows can be shown
as they are stored (`litryn_png_look`'s `direct`: not interlaced, no alpha channel and no `tRNS`;
grey at any depth, RGB at 8 or 16 bits, a palette) is written as its own zlib stream, its IDAT
payloads joined, with `/FlateDecode` and `/DecodeParms << /Predictor 15 /Colors n
/BitsPerComponent d /Columns w >>`, and nothing is decoded for it: a palette as `/Indexed` over
its space, filled out with black to every index its depth gives (libpng decodes an index past
`PLTE` as black), grey as one channel. Every other PNG, and every shadow, glow and feather
raster, is written from its decoded 8-bit pixels: its colour (one channel for grey) and, only
when some pixel's alpha is not 255, a DeviceGray soft mask, each as rows filtered by PNG's five
predictors (per row the one whose bytes, signed, sum smallest) and compressed by the raster
provider's zlib (the pinned 1.3.2 at fixed settings: level 6, a 32 KiB window, memory level 8,
the default strategy, so the same bytes always make the same file). A build without the provider
writes deflate's stored blocks (`litryn_text_svg_stored`). Grey device PNGs are DeviceGray, as a
grey JPEG is, so a RIP prints them in black ink alone. Read back by core's inflater and PNG's
predictors, the samples equal the provider's decode for every PNG fixture and seed
(`native_png_pdf_samples`); each admitted mutant's passed-through stream inflates to exactly its
rows (`litryn.image_fuzz`); both compressors inflate to their input however it is split into
writes, and refuse a failed allocation cleanly (`native_deflate_round_trip`).

A JPEG is read by an in-tree decoder in core (`src/jpeg.c`; no dependency), within a closed profile:
baseline, extended sequential and progressive Huffman coding at 8 bits, 1, 3 or 4 components,
sampling factors 1 to 4 in integral ratios, restart intervals. Grey, YCbCr (JFIF, or Adobe
transform 1) and RGB (Adobe transform 0, or components named R, G, B) decode exactly as
libjpeg-turbo's ISLOW IDCT, fancy upsampling and colour conversion give them (conformance digests
in `tests/jpeg`); CMYK and YCCK (Adobe transform 2) are read with Adobe's inversion when an Adobe
marker is present. The header refuses, at the image naming the file: arithmetic, lossless,
hierarchical and 12-bit coding, two components, fractional sampling and a height given by DNL
(problem 3092), and four components with no Adobe marker, whose inversion readers disagree on.
A profile is sRGB by its colorimetry, never its name: an RGB display profile to XYZ with no lookup tables
(no A2B, B2A or D2B tag), whose colorants are IEC 61966-2-1's adapted to D50 within 0.001 and whose
three tone curves are the sRGB curve, as parameters (type 3, or 4 with no offsets) within 0.001
or as at least two samples that, interpolated, stay within half an 8-bit step of it at every
8-bit input; its parts (APP2 `ICC_PROFILE`, in any order) must each be present once. Such an image
paints as an untagged one, sRGB; Display P3, Adobe RGB, Rec. 709 and every other usable profile
are carried as ICC (above). Other metadata is read for nothing. Decoding refuses
truncated or corrupt entropy data, a restart out of sequence, a progression out of order, a
missing scan; bytes after EOI (a camera's trailer, a phone's second picture) are the file's,
not the image's: the image is its bytes through EOI, and output embeds those. Data ending before EOI, in a segment or the entropy data, is the
file ending early (3215), any other such refusal damaged data (3216). `litryn compile` reports
such a file at the image naming it, with its problem's message. The editor's image tool and a
supply stay atomic: they refuse the file, naming it and that problem (`image_refusal`,
[EDITOR_APP](EDITOR_APP.md)), and change nothing. Open (and recovery) holds an image file whose
header reads but whose decoder refuses it: the bank keeps its exact bytes with that problem
(`litryn_library_bank_hold_asset`), no picture is admitted, and the graph refuses each `\image`
naming the file with the problem where it stands, as `litryn compile` does, so the document opens
and File → Dependencies can repair or replace it; other bytes at that path clear it. A file no
`\image` names refuses nothing. Bytes whose header does not read as an image (3064), and a decode
that runs out of memory (3217), still refuse the whole Open. Admission checks a JPEG without making samples or pixels
(`litryn_jpeg_decode` with no `rgba`): a sequential one holds only its tables, a progressive one
its coefficients, which later scans refine. PDF embeds a JPEG's exact bytes through EOI as an image with
`/Filter /DCTDecode` in DeviceGray, DeviceRGB or DeviceCMYK, or its profile's `/ICCBased` (with
`/Decode [1 0 1 0 1 0 1 0]` for Adobe-inverted samples) and no soft mask; native SVG, and so the
preview, embeds them as `data:image/jpeg`, decoded by the browser (whose CMYK conversion is its
own; PDF keeps DeviceCMYK). An orientation other than 1 is an exact matrix in both: PDF composes
it with the placing matrix (`[a·sx b·sy c·sx d·sy e·sx+x f·sy+y]`, the picture's unit square
mirrored or turned within itself, no negative zero), and SVG draws the stored picture with its
stored aspect under `transform="matrix(…)"`, every raster `<image>` (PNG, JPEG or a TIFF's PNG) carrying
`style="image-orientation:none"` so the browser does not turn it again; a browser journey holds
the matrix with `none` equal to the browser's own turning. The outline `wrap: outline` reads, and
a shadow's sampling of the alpha, are of the picture as shown. Exact rational placement rounds native endpoints once;
collapsed or overflowing output refuses. A group's clip reaches paint as a scope around its
children.

A placed PDF page (`\image("leaflet.pdf", pdf-page: 2, pdf-box: trim)`, page 1 and the crop box
by default) is read by a bounded reader in core (`src/pdf.c`; no dependency: its own inflater,
held to the pinned zlib by `litryn_pdf_inflate_tests`), which never renders and never repairs:
classic cross-reference tables and cross-reference streams, hybrid `/XRefStm` sections and `/Prev`
chains of updates, object streams, FlateDecode with PNG predictors where it decodes, the page tree
with inherited resources, boxes and rotation. The graph reads the named page and box when it
locates the file: its natural size is the box, intersected with the media box, as shown after the
page's `/Rotate`, in points over 72 per inch, exactly (numbers with up to nine decimals); each page
and box an image names is a resource row of its own. It refuses at the image naming the page: a
structure that does not read, a damaged or missing cross-reference section, no page tree (3097);
encryption (3098); a filter other than Flate, or a predictor other than PNG's, where the reader
decodes, a cross-reference or object stream or one of several content streams (3099); annotations
on the page (3100) and optional content its resources reach (`/OC`, an OCG or OCMD in
`/Properties`; 3101), which a placed page would not show or choose between; a reached font that is
not Type 3 or Type 0 and names no FontFile, FontFile2 or FontFile3 in its descriptor (3102: a placed
PDF must embed its fonts); a page past the document's (3103); past the reader's bounds (a stream
inflating to more than deflate can make of its bytes, 1032 for each), 32 levels of nesting, 64 sections, 64 page tree levels (3104); a version after 1.7, a user
unit other than 1, a rotation not a multiple of 90, an external stream (`/F`), a box number with
more than nine decimals, or resources reaching the page tree (3105); and `pdf-page:` other than a
whole number from 1 or `pdf-box:` other than `crop`, `art`, `trim`, `bleed` or `media`, or either on
a PNG, JPEG or TIFF (3106). The image owner keeps the PDF's exact bytes, its structure read through its
first page (refused there only as damaged, encrypted or past bounds; what a page holds is refused
where an image names that page), and decodes no pixels. PDF output reads each placed page again
and writes it as a form XObject: the box as `/BBox`, the rotation as the `/Matrix` taking the box to
the upright rectangle from the origin, the page's resources, transparency group and its one content
stream with its filters untouched (several content streams are decoded and joined, unfiltered,
since they share graphics state), drawn from a page's first graphics state (black in DeviceGray,
solid 1-unit lines) whatever the page around it has set; every object those reach is copied byte for byte with each
reference renumbered (one to no object written `null`), streams with their filters untouched. The
page dictionaries, page tree and annotations are not copied, nor the page's structure tree: the
placed page is an artifact, or its figure's content. No renderer of PDF exists in core or the
browser build, so native SVG, and the preview with it, draws the page's box, crossed, with the
file's name, the page and the notice "placed PDF pages paint in PDF output only", as an SVG image
of fixed markup the preview admits exactly; native and browser draw it alike, and the difference
is between preview and PDF, said in the notice.

A placed SVG (`\image("compass.svg")`) is read by a bounded reader in core (`src/svg.c`, no
dependency) into native paint, so the preview and the PDF are one paint, never the browser's
rendering of the file. The XML reader admits UTF-8, the five predefined entities and character
references, comments, CDATA and processing instructions other than a style sheet; a DTD, another
encoding, a duplicate attribute or a root other than SVG's `svg` refuses (3108); namespaces are
resolved, so an element of SVG's namespace under a prefix is drawn and another namespace's
(Inkscape's, RDF in `metadata`) is ignored. Drawn: `g`; `path` with every command, implicit lines
after a move, smooth curves, and elliptical arcs as cubic Beziers of at most 90 degrees (radii
grown as SVG's notes say, a zero radius a line), each arc ending exactly where it was written;
`rect` with its radii, `circle`, `ellipse`, `line`, `polyline`, `polygon`. Paint: fill and stroke
as `none`, a colour (`#rgb`, `#rrggbb`, `rgb()`, the CSS names, `currentColor`) or a gradient by
`url(#…)` with a fallback; `opacity` (a scope), fill and stroke opacity (a scope around that
record), the fill rule, stroke width, caps, joins, miter limit and dashes (an odd list doubled).
Linear gradients in user space or the shape's box (its exact bounds), through `href` and any
`gradientTransform`, become native gradients with their own geometry; a radial one only where the
map keeps a circle (box units on a square box, a similarity transform), with no focal point. A
`transform` list is a scope's matrix; `clip-path` names a `clipPath` of one shape in user space,
its own and the shape's transforms folded in, with its rule. The root's `viewBox` and
`preserveAspectRatio` (alignment, meet or slice) map user units onto the viewport, the natural
size its `width` and `height` (absolute units; a number is CSS pixels, 1/96 inch; one missing
follows the viewBox's aspect, both missing are the viewBox in pixels), exactly. Refused at the
image naming the file: a `script` or an event attribute (3109); an `href` or `url()` outside the
file (3110); `image` and `foreignObject` (3111); a filter or a mask (3112); a `style` element, an
`xml-stylesheet` or CSS beyond declarations of the presentation properties in a `style` attribute
(3113); animation (3114); text (3115); `use`, `symbol`, `marker`, `pattern`, `switch`, `a`, a
nested `svg`, visibility, paint order, vector effects, a non-zero dash offset, a zero dash, gradient
spreads, focal points, stop opacity, gradient strokes, more than eight stops, a clip of more than
one shape or in box units, percentage and font-relative lengths, and attributes it does not know
(3116); no size (3117); past 16,384 elements, 64 levels of nesting, 24 scopes, 4,096 items,
coordinates of a million units or 32 MiB (3118). The image owner keeps the file and its drawing
and refuses only an SVG that does not read or is past bounds; what else it holds is refused where
an image names it. The scene paints it as a scope clipped to the image's window, a scope mapping
the viewport onto the image's rectangle, then the drawing's scopes and filled and stroked paths,
every record the image's source. In a document with a CMYK profile (`\document(cmyk-profile:)`),
a fill or stroke in exactly `#000` (an unset fill among them), not a gradient, prints as the
page's black, DeviceCMYK K100, rather than four-colour black, its preview the same black; native paint gained an even-odd fill and clip, a miter limit and
a gradient's own geometry for it, in both writers, the page keys, the facts and the preview's
validator. Native SVG writes an empty image in the image's place first, so the editor finds the
image's frame, window and rectangle; PDF writes nothing there. Arithmetic is IEEE double with
`+ - * /` and an iterated square root (no library function, no fused multiply-add), rounded once
to Q31.32, so every host derives the same records.

The complete-publication owner borrows an explicitly supplied resource bank during
construction and retains each used immutable resource for the scene lifetime.
Missing or ambiguous identities refuse; builds without the optional image provider
also refuse. Native SVG embeds exact PNG or JPEG bytes, or a TIFF's PNG, as data images (a PDF page's box, a placed SVG's
empty place), with native clip
and placement coordinates. Image paint is interleaved with text and shapes and
has no text-edit authority. Mixed pages retain whole-page equality checks and
fresh inspection readers; changed mixed paint uses complete replacement.

The private image mutation planner stages exact CREATE/UPDATE source
transactions; Fit once, Crop and Fit are page tree actions on the image's group, and Delete is
the page tree's. Updates change only unequal scalar values; comments inside a changed
expression refuse. IDs remain fixed, duplication supplies a new ID, and shared
object quotas apply. Resource acquisition and placement-versus-resource validation
belong to the committing owner, not the non-executing source planner.

The private live session can stage PNG acquisition with an image mutation. It
checks exact encoded identity and native placement before the existing
journal reservation and source commit. The inventory grows as resources are staged, reserving a
new one's slot before commitment and returning it if the transaction fails; all allocations share
the session's allocator. An acquisition has no fixed bound on its pixels, sides, decode memory or
encoded size, in the editor as in `litryn compile` (ROADMAP D11): an allocation that fails refuses
it (3217), and the size arithmetic is checked for overflow. No external reference is fetched. Used and currently unreferenced resources
remain until document replacement so Undo can restore their references. The acquired bytes are a
project file at the path the image names (`images/` and the digest's first 16 hexadecimal digits,
`.png`, `.jpg`, `.tif`, `.pdf` or `.svg` by its format; a PDF places its first page),
so Download project, recovery and Dependencies carry them like any other file; a file an image
names that is missing is supplied by path, under **File → Dependencies**, with no source revision
or history step. Source-only deletion remains available without the image provider.

The private editor IMAGE command routes through that owner and the same reversible
journal as source, text and frame changes. Exact receipts include image parameters
and every supplied image byte. Identical replay does not reacquire a resource or
commit another edit; changed-payload duplicates refuse. An acquisition that changes no source is
replayable and does not advance history. Acquisition never grants Lua evaluation trust.

The Publication panel acquires a selected local PNG, JPEG, TIFF, PDF or SVG only on an explicit image
Create/Apply action. It captures exact geometry and file bytes before the
source barrier; source/document replacement and superseding attempts refuse. The
native owner rechecks identity, dimensions and profile. Routine queries cannot erase
refusal feedback or a newer file choice. The artifact policy allows data images,
not external network image sources. Project files carry each image's file at its path;
source-only files carry the paths alone, so keep the files beside the source.

Project Open, the editor's examples and starters, the SDK's `openProject` and complete recovery
open the exact source with every file at its path as one transaction
([operation 86](EDITOR_APP.md)): the new session receives each file through the same bank and
decoder as **File → Dependencies**, and replaces the current document only when every file is
admitted. An image file that does not decode, a path no declaration form admits or named twice, or files
past the session's storage refuse the whole Open, naming the file, and the current document keeps
its source, revision, history and files. An invalid source can still be opened for repair with
its files. No file lookup executes Lua or adds source history, and a new
editor never inherits execution consent or a live publication. Each response carries the files
generation (`files_generation`), which changes whenever a file is supplied, replaced or acquired:
recovery reads the files again exactly then.

### Source-first project bytes

The private file owner defines project version 4. The canonical unpacked entries
are `project.json`, exact `source.litryn`, `profile.json`, and hash-named
`fonts/<sha256>.ttf`, `licenses/<sha256>.txt`, `libraries/<sha256>.litryn` and
`assets/<sha256>.png|jpg|jpeg|pdf|svg|ttf|otf`. A library's or file's manifest row adds `source`, the exact path
its `\use`, image or font names, so a project carries the document's exact closure; another
version refuses, and its source can still be extracted.
The manifest lists exact byte sizes and SHA-256 identities. The optional
`.litryn-project` transport is canonical UTF-8 JSON containing these same entries
as base64, without compression, scripts, cached paint, workspace state or trust.
It does not replace the existing `.litryn` text encoding.

The file owner preflights closed paths/counts and sizes before copying or decoding,
then verifies every present byte identity. Duplicate/case-colliding paths, unknown
fields or field order, noncanonical base64/JSON and unlisted entries refuse. A project has four
font files and one license (two library paths, or two file paths, with identical bytes refuse);
libraries, files, entry sizes, the profile, the manifest and the transport have no ceiling (ROADMAP D11). Missing declared dependencies remain explicit and exact
source can be extracted; this is not a fully recovered portable project. A matching
profile and all declared entries are required for complete admission.
The pure byte owner performs no filesystem access, extraction, evaluation or layout.
`cli/project_reader` is its bounded C peer for `litryn compile`: it admits the same closed
spelling by exact comparison, verifies every identity and uses the carried fonts, files
and libraries. It holds no expected profile, so it reads `profile.json` only to tell faces
apart; exact profile comparison stays with the editor. A reopened project imports no trust.
The editor's Download project/Open path opens the source with its files by path in one Open, with
session-owned capture. Configuration/renderer failure does not prevent capturing
admitted exact source. The session owner refuses capture if an export completion
has already released pending source work; it cannot borrow or release that work's
slot. Late file completion never marks a replacement document saved.

`profile.json` declares layout contract `native-live-v1`, exact engine input identity,
current defaults/overrides, font hashes/face 0/static instances, hyphenation data,
portable Lua admission and explicit trust. CMake records a conservative sorted
SHA-256 fingerprint of first-party C/H/INC inputs, provider sources/manifests and
generated data when building the worker. It is separate from source revision,
compiler/runtime identity and worker binary identity. Compatibility currently
requires exact fingerprint/profile bytes: even a non-layout native source change
may require a deliberate profile migration. No migration occurs automatically.
Cross-runtime conformance must still establish semantic/geometry equality; a
matching identity alone is not that proof.

The profile's own faces are the pinned licensed Tinos family, for a document declaring no
[`\font`](LANGUAGE.md#fonts); a document declaring any carries those faces with their paths under `assets`
and uses them alone. Only the editor providers are supported by this initial profile. Package admission checks that its manifest includes the
exact font/license dependencies named by the expected profile, then verifies their
bytes; omitting a declaration is not a complete project. Open uses the matching
host's immutable font owners, never system fallback. Workspace state, trust,
history, native inspection readers and cached publications are not imported.
The Linux directory adapter in `tools/project.mjs` reads through held directory
handles with no-follow file admission, bounded sizes and exact manifest checks.
Only canonical project paths are admitted; `.git` workspace metadata is ignored
and never serialized. Symlinks, special files and nested/unlisted paths refuse.
Output files are flushed before exclusive publication and existing destinations
are never overwritten. Unpack creates a new directory and publishes its manifest
last. A filesystem failure may leave that new incomplete directory for inspection;
it is not an admitted project and no recursive cleanup can remove unrelated work.
The byte format is portable; this filesystem adapter is currently Linux-qualified.
Pack/unpack do not evaluate scripts or certify geometry/profile availability.
Browser recovery retains exact source/profile/PNG bytes within its existing allowance; incomplete records are explicitly source-only. The four-page resolved project has exact canonical-facts and proof comparisons across Linux GCC/Clang, LuaJIT/PUC and browser Wasm. Other operating systems remain unqualified.

### Canonical layout facts

The private scene query emits `LTF1LE` version 1 from the current native scene and
its original live Source/authored graph. Numeric source IDs and revisions alone
are insufficient: every story is checked against its original owner/content proof
before traversal. The query neither evaluates nor recomposes and grants no editing
authority. Its detached bytes can be compared with the exact project profile;
they do not replace source/dependency admission.

Fields are explicit little-endian u64 words (signed Q31.32 values use their u64
representation), length-prefixed UTF-8 identifiers and exact resource bytes.
The header counts pages, stories, frames, graphic/image records, painted lines and
font entries. Font bytes and face/UPEM/glyph-count identity occur once. Page/frame
IDs, exact lengths and thread relationships precede story text and its native
line/cluster/glyph records. A separate line order states paint order. Shape/image
records retain IDs, interleaving, colors, image digest and exact clip/placement.
Publication/evaluation/resource namespace tokens, source offsets and permission
mappings, timings and allocator statistics are excluded. Complete source and the
layout profile remain separate comparison inputs; unused declarations are not
represented as painted geometry.

The caller bounds output and owns its allocator quota (including vector capacity).
Both sizing and emission are read-only; failure leaves the previous output untouched.
The live/editor session query additionally requires explicit trust, the current source
revision and exact adopted complete-publication identity. It refuses staged, stale,
selected-story snapshots without preparing, adopting or mutating history.
Its detached vector uses the session allowance and must be destroyed before that
session. A pending newer candidate does not prevent querying the still-current adopted
scene at the same source revision.

This query is not part of typing or checkpointing. Its owning tests cover independent
full scenes, warm reuse, changed publication/resource namespaces, foreign-owner
refusal and allocation/output failure. The experimental [publishing SDK](PUBLISHING_SDK.md) exposes the query through the same session owner. The resolved four-page witness agrees across fresh Linux GCC/Clang and LuaJIT/PUC hosts, C/UTC and Danish/Pacific-Auckland environments with unavailable ambient font configuration, and browser Wasm in Chrome/Firefox. This is a bounded profile/corpus witness, not all-platform certification.

## Native preflight and proof services

The private scene owner can emit bounded PDF 1.7 vector-outline proof from the
same captured draw/shape/image ordering as SVG. It does not compose, mutate source,
change typography or grant editing permission. The private live/editor session now
checks explicit trust and the exact current adopted complete-publication identity.
Preflight reports graph-indexed overset, unplaced and overfull stories, including
repeated text. Any such story blocks both proof formats. Staged, selected-story,
stale or failed-current publications refuse; a new same-revision candidate
does not retire the still-current adopted result. Queries do not prepare or adopt,
execute Lua, acknowledge a save, or change source/history. Missing resources,
unsupported content and invalid graph/style references already prevent a successful
complete publication; unavailable composition is not a passing preflight.

**Warnings** (LANGUAGE_12 §12, "Errors and warnings") never block: a ready graph lists them
(`litryn_publishing_view.warnings`, located, in source order) and output goes on. A graph warns of
a drawn shape with no fill and no stroke (4001), a style no name, `for:` or quoted string in the
main file applies (4002), a frame placed directly on its page past the page's bleed or slug,
whichever reaches farther on that edge (4003), and a
frame whose story holds no text (4004), and a root spread that a blank page moves onto a left
page under a binding (4005); a library and an included file warn in their own build.

**Side breaks and settling.** Composition marks each occurrence that a `page`, `left` or `right`
break opens (it takes `first:`) and each blank occurrence a side break inserts (it paints
nothing): `litryn_publishing_occurrences.marks`, carried like the written pages' places through
the flow report, a speculation's expected values (exact only when they agree) and the live
session. Under a binding the written pages' places decide the sides of the pages after them, so
sizing composes again with the places its last pass found, at most once per written page, until
they settle.
The live session carries a composed graph's warnings (at most 16) with its problems, code
`LITRYN_PUBLISHING_WARNING_BASE` (4000) plus the kind, on the existing problem record: no wire
change. The editor lists them as warnings, apart from errors. `litryn compile` prints each as
`FILE:LINE:COL: warning: …` on stderr and exits as it would without them; it also warns, unlocated,
when `hyphenate` is on for text in a language with no hyphenation patterns (that text is not
hyphenated). A PNG, JPEG or TIFF placed on a printing page so that it prints at fewer than 150 pixels per
inch along either of its axes, through every group's map (scale, rotation, fit), warns (4015), once
a file at its lowest, located at the `\image` of that lowest placement (else the first naming it) (compile also names a file
only a figure shows, unlocated; the editor lists that one in Dependencies alone). It is found in the
composed scene (`litryn_native_scene_image_uses`), not the graph, so the editor's list follows the
publication of the current revision. PDF/X-4 export alone warns of an ICC profile of version 4.3
or 4.4 (4020, [PDF/X-4](#pdfx-4)), found when that export is made, not by the graph or the preview. Not yet warnings: a
frame an auto-size grows past the bleed, the hyphenation warning in the editor, and a frame with
no owner, which stays a refusal (problem `FRAME_OWNER`): every later stage places a frame through
its story, so an ownerless frame needs a placement of its own first.

The same native painter emits a self-contained standalone SVG page with its exact
outline and PNG resources. Its viewport reaches the page's bleed or slug on each edge, the
farther, without moving the paper origin or changing layout; current paint metadata remains
diagnostic only.
The independent recorder compares every page element/resource/transform against
the existing complete fragment. The detached PDF/SVG vectors use the session
allocator and must be destroyed before it. Allocation, output-cap or preflight
failure leaves prior output untouched. The application wire and the experimental SDK expose these current queries. The independent
browser client downloads native proofs; its resolved-project witness compares exact
PDF and SVG bytes across native LuaJIT and browser PUC in Chrome and Firefox.
The primary Publication panel also exposes those queries, with current-reader
admission and explicit late-result refusal. The headless SDK host stages each file under a held Linux directory descriptor,
flushes it, then publishes it with an exclusive hard link. A prior destination is
never overwritten. Its new output directory may remain incomplete on failure; the
complete-set record is published last. This is not a transactional directory
replacement or a claim of all-platform filesystem qualification.

Paper dimensions define TrimBox. Each edge's bleed (Insets, merged by edge from the document,
the paginate and the page, LANGUAGE_12 §7) extends BleedBox on that edge; MediaBox and CropBox
reach the farther of that bleed and the document's `slug:` on the same edge, both measured from
the trim. A uniform bleed with no slug writes the same boxes as one length always did. The
paper's colour (`\document(paper:)`) is painted only under each page of the editor's preview
fragment, with the `paper` paint previewed in it; the PDF and the standalone SVG never paint
the paper, and `paper` there is no ink. Bleed and slug have no effect on text composition;
unrepresentable proof bounds refuse export without invalidating ordinary editing.
The backend uses native font outlines and exact admitted straight-alpha pixels,
image objects with a soft mask where a pixel is not opaque, and the existing bounded decimal
geometry approximation. It requests non-interpolated PDF samples. SVG/PDF viewer resampling
and antialiasing are not canonical facts: the enlarged two-pixel translucent-image
comparison is not rasterizer-identical. Literal native-scale alpha samples, image
clip/placement, stacking, glyph transforms and curve geometry have separate checks.

Every colour is painted in its own space ([below](#print-colour)), which is not a press
certification; [PDF/X-4](#pdfx-4) is an export setting. Its text is searchable through an unpainted text layer ([below](#pdf-text-layer))
and tagged to a [stated profile](#tagged-pdf-profile) that is not a conformance claim. Native
quotas bound output, scratch, fonts and outline traversal; staging failure preserves the previous
output. No image codec, colour-management library, font discovery or HTML retypesetting is added.
The format follows the [PDF specification](https://pdfa.org/pdf-standards/).

### Print colour

Each colour value carries what it prints as, its ink, beside the sRGB that previews it
(LANGUAGE_12 §5, [QUANTITIES](QUANTITIES.md#shared-values)). The PDF paints the ink; the editor,
the SVG and the HTML show the preview, and the SVG and HTML say what each preview stands for in a
`data-ink` attribute (`cmyk c m y k`, with `black` for the built-in, `gray share`, `lab L a b`,
`spot index tint`, `registration tint`) and `data-overprint="1"`, outside the editor's glyph-run
form.

| Colour | PDF space and operators | Preview, rounded half up to 0 to 255 |
| --- | --- | --- |
| sRGB | DeviceRGB, `rg`/`RG` | itself |
| grey | DeviceGray, `g`/`G` at one less its share | 255 (1 − share) |
| CMYK | DeviceCMYK, `k`/`K`, which `\document(cmyk-profile:)` characterises | 255 (1 − c)(1 − k), and so on |
| Lab | `/lab`, `[/Lab << /WhitePoint [0.9642 1 0.8249] /Range [-128 127 -128 127] >>]`, `scn` | below |
| spot | `/spN`, `[/Separation /Name <CMYK> <<FunctionType 2, C0 no ink, C1 its fallback>>]`, `scn` at its tint | its fallback times its tint, as CMYK |
| registration | `/all`, `[/Separation /All <CMYK> <<… C1 [1 1 1 1]>>]` | every ink at its tint, as CMYK |

The page's black, what text with no colour is in, is the built-in `black`, K100. Text in it, by
default or named, overprints its fill: a run of such glyphs on a line is painted under one
ExtGState `/ov`, `<< /OP true /op true /OPM 1 >>`, so with overprint mode 1 the K plate prints
over what is under it and the C, M and Y plates keep it; its underlines and strikes, a K100 record,
an sRGB black and a tint of black do not overprint. Text's own `overprint:` overrides that rule
for its glyphs: typography folds it into the run's ink (`LITRYN_INK_OVERPRINT` for `fill` and
`both`, `LITRYN_INK_KNOCKOUT` for `none` and `stroke`, uncoloured text then naming the built-in
black), so it travels with the colour through the display's colour spans and the page signatures,
and the writers read one predicate (`text_overprints`) for the `/ov` resource and the state; text
lines take their text's colour without it and knock out. A `text-stroke` carries its own ink
(`LITRYN_INK_OVERPRINT` for `stroke` and `both`, `LITRYN_INK_KNOCKOUT` otherwise, unset too: the
built-in black overprints its fill alone), read by the same predicate, so each glyph's stroke
after its fill opens or closes the line's `/ov` state as it needs. The standalone SVG writes
`data-overprint="1"` on a glyph whose `overprint` includes its fill and on a text stroke whose
`overprint` includes the stroke. A shape's `overprint: fill | stroke | both`
puts its fill's or stroke's record (and its arrowheads) under the same state, inside that record's
own `q … Q`; nothing else does, so a knock-out is never inherited. A gradient's shading is in its
stops' one space, its functions' ends their components exactly.

A spot ink's tint transform is exact: a FunctionType 2 from no ink to its fallback, so a tint t
of a spot whose fallback is (c, m, y, k) is (t c, t m, t y, t k) where the ink is not printed.
With a CMYK profile, the profile's bytes are embedded once, unchanged, as an ICC stream of `/N 4`
with `/Alternate /DeviceCMYK` (the last object, its length after it), and the catalog names it as
the document's output intent, `/OutputIntents [<< /Type /OutputIntent /S /GTS_PDFX
/OutputConditionIdentifier (Custom) /DestOutputProfile … >>]`: it characterises DeviceCMYK, which
CMYK paint, the page's black, spot fallbacks and CMYK shadings stay in. They are not written in an
ICCBased space because nonzero overprint mode applies to DeviceCMYK alone (ISO 32000-1 8.6.7), and
K100 text must leave the C, M and Y plates. A reader that is not output-intent aware shows device
CMYK. The file is a project file located as a font is; its header must be an ICC profile's whose
size is the file's, with the signature `acsp` and the data colour space `CMYK` (problems 3074 to
3076); its tags are the reader's to interpret. The ordinary PDF names no PDF/X version; the
[PDF/X-4 export](#pdfx-4) is a tool setting that does.

Transparency blends in one space, the blend space (`pdf_blend_space` in `src/text_svg.c`): with
a CMYK profile, DeviceCMYK as the output intent characterises it; otherwise DeviceRGB, as SVG and
the preview blend. A page that blends is a transparency group in the blend space, its white paper
painted first (`0 0 0 0 k` in CMYK, `1 1 1 rg` in RGB); so is every isolated group the PDF makes
for an opacity, a mask, a blend or a clipped scope holding a blend, except the group a blurred
shadow's or glow's ink fills through, which takes no space of its own and blends in its parent's.
With a profile, then, K100 text on a page that blends separates to the black plate alone and
CMYK inside a group with opacity stays those inks; without one, inks painted inside a blend are
converted to RGB there, so print colour holds exactly outside such groups. The preview is
unchanged (browsers blend in RGB).

The preview is deterministic integer arithmetic, the same on every host and in Wasm, with no
colour management: grey, CMYK, spots and registration naively as above. Lab goes through XYZ
under D50 (the inverse of CIE's f, its cube above 6/29) and the Bradford-adapted sRGB matrix to
10<sup>-7</sup>, in 2<sup>-30</sup> fixed point, then sRGB's transfer by a table of its exact
rounding thresholds. A preview is not a proof of print: viewers that convert CMYK themselves show
another colour (Poppler, like Acrobat with a press profile, shows K100 as about (35, 31, 32) where
the preview shows black), and the screen shows no overprint. Ghostscript's fast conversion
(`-dUseFastColor`) agrees with the preview for black and grey inks, not for chromatic CMYK (it
subtracts k rather than multiplying).

Facts record each spot ink, the profile's bytes, and every paint record's and text style's ink other than
sRGB, and its overprint, exactly.

### PDF text layer

The outlines are what paints; a Type 3 font whose glyphs draw nothing is what readers select and
extract. Each page's text follows everything it paints, because a layer that draws nothing has no
place in paint order: the stream holds lines in **reading order** (`reading-order:`, otherwise
declaration; stories it omits follow, then repeated furniture), while paint keeps sibling order.
Choosing another reading order moves no pixel.

- **Position.** Each cluster is placed from native geometry at its own size and baseline, and
  scaled across exactly the extent it paints, so justification, tracking and mixed sizes on a line
  leave its selection where it paints. Within a line, clusters are left to right as PDF text is:
  readers apply bidi to it.
- **Unicode.** One code per distinct cluster text, mapped by ToUnicode. A ligature reads as its
  letters and a multi-glyph cluster as one text. A hyphen a line break inserted reads as U+00AD,
  PDF's incidental hyphen (ISO 32000-1 14.8.2.2); a hyphen in the source is a character. Code 0 of
  each font is reserved at half an em, because a reader that cannot see inside a Type 3 font guesses
  its scale from its first width and word spacing depends on that guess.
- **Maths.** An equation's maths is one cluster, the object's U+FFFC, and so is inline maths
  with no break; inline maths that may break is a U+FFFC per piece and per space between two
  (one item, one object, one `Formula`). Its marked content holds a `/Span << /ActualText … >>` of
  its TeX source exactly as written, so a reader copies and finds the notation (`x^2`), and its
  element is a `Formula` ([tagged profile](#tagged-pdf-profile)). Broken across lines, columns or
  pages, each line's part is a sequence of the one `Formula`: the line where it starts reads the
  whole TeX, each line it continues on an empty ActualText, so it reads once, as a hyphenated
  word does. Line breaks inside the notation are kept.
- **Scope.** A line takes the maps and clips of the scopes it paints in, so rotated, reflected and
  scaled frames select in place. Opacity and masks change no position, so a line in a transparency
  group stays in the page's stream and no form has to be opened to find it. A masked line's text is
  offered even where the mask hides its pixels.
- **What is not offered.** A line under an empty clip or zero opacity, since nothing of it can show.
  Text a frame's clip only partly hides stays whole, as readers treat a clip as paint.
- **Repetition.** Furniture repeats per page because it paints per page: each page holds its own
  once. `pdftotext -raw` shows it after the page's own text.

Evidence: `litryn.composition_output` reads every statement above through `pdftotext -raw` and
`-bbox`, and compares `pdftoppm` pixels across reading orders.

### PDF links

`\link` is an annotation with a URI action. `\link` and `\ref` are GoTo actions to
a named destination in the catalog's `/Dests`: the label's first placed line, at its page, left edge
and top. A label furniture repeats leads to its first page in reading order.

- **Geometry.** One annotation per visually contiguous run on a line, from the clusters native
  layout placed and that line's box, so a wrapped link has one per line and bidi may divide it
  further. A link under a transform has its `Rect` as the bound and its real corners in
  `QuadPoints`.
- **Style.** A `for: \link` style or any other style changes paint only: annotations are
  byte-identical in place and action, except as a changed font moves the text itself.
- **Addresses.** Written as 7-bit ASCII as PDF requires: other bytes and spaces are percent-encoded,
  and nothing else is rewritten or checked. Annotations hold only URI and GoTo actions, so no
  address runs anything on opening; following one is the reader's decision.
- **Not linked.** A link whose target has no placed line stays plain text. `\contents` entries are
  not linked. Links exist in PDF only; SVG output has no anchors.

### Tagged PDF profile

Every PDF is marked and carries a structure tree, built from what the source says and never from
paint. This is a defined profile, not PDF/UA or any other certification: no conformance validator
has been run on it, and none is claimed.

| Source | Structure |
| --- | --- |
| The document | `Document`; catalog `/Lang`, `/MarkInfo << /Marked true >>`, `/StructTreeRoot` |
| `\document(title:, author:, description:, keywords:)` | Info `/Title`, `/Author`, `/Subject`, `/Keywords`; with a title, `/ViewerPreferences << /DisplayDocTitle true >>` |
| Page numbering | catalog `/PageLabels`, a range wherever the style or prefix changes or the count does not go on by one; absent when pages are numbered 1, 2, 3, ... |
| `\heading(level: n)`, generated headings | `H1` to `H6` |
| Each heading read in the tree | A bookmark (catalog `/Outlines`), titled with the heading's plain text: its number, its maths as TeX, scripts' plain characters, no soft hyphen or note mark, white space collapsed; nested under the nearest heading before it of a lower level whatever levels lie between, every item open, going (`/XYZ`) to the start of the first line it is read on. A heading overset, non-printing or under an empty clip has none; a document with no heading read has no outline |
| Prose, `\block`, `\contents` entries | `P`; a `/Lang` where a paragraph's differs from the document's |
| The text after a block inside its paragraph ([LANGUAGE](LANGUAGE.md#blocks-inside-a-paragraph)) | A `P` after the block, its sibling, marked continuing the paragraph's text before it: `/A << /O /UserProperties /P [ << /N (Continues) /V true >> ] >>`, and then the catalog's `/MarkInfo << /Marked true /UserProperties true >>`; a block that begins its paragraph (after a heading or blank line) has no text before it, so the text after it is an ordinary `P` |
| `\verbatim` | `Code` |
| `\list`, `\item` | `L`, `LI`; the generated marker is `Lbl`, the item's blocks are in `LBody` |
| `\quote` | `BlockQuote` holding its paragraphs |
| `\figure` | `Figure` with its picture's `/Alt`, a Layout `/BBox`, and its `Caption` inside, read before the picture when written before it and after it when written after |
| `\table`, `\row`, `\cell` | `Table` holding its `Caption` (above or below as written), then `THead`, `TBody` and `TFoot` for its header, body and footer rows, each row a `TR`; a header row's cells are `TH` with `/A << /O /Table /Scope /Column >>`, every other cell a `TD`; a cell spanning rows or columns carries `/RowSpan` or `/ColSpan`, and a position a spanning cell covers has no element; an empty cell is still a `TH` or `TD`; a cell's paragraphs and lists are inside it |
| A figure whose picture has `alt: ""` | Decoration: no `Figure`, an `/Artifact`; any caption stays real text |
| An anchored `\group` or `\image` in text on its own lines, at a column's top or bottom or in a margin | `Figure` with its own `/Alt` and a Layout `/BBox`, no caption, where it is written in reading order, when it writes `alt` that is not empty; otherwise decoration: its picture an `/Artifact` |
| An anchored `\group` or `\image` in its line | Its picture is marked content of its paragraph's `P` (its `alt` is not read yet), and U+FFFC stands for it in the text layer |
| `\link`, `\ref` | `Link` among its paragraph's text, with `MCR`s to its words and an `OBJR` per annotation |
| A run of a paragraph in another `language:` than the paragraph's | `Span` with its `/Lang`, among its paragraph's text (inside the `Link` it is written in, holding the `Formula`s written in it); a note's mark splits it |
| `\footnote` | `Note` read where its mark stands, among the text of the paragraph (or `Link`) holding the mark, wherever the note is set and wherever it was written (a cell, an item, a quote): the mark is its `Lbl`, then its paragraphs; its number where it is set repeats the mark and is `/Artifact << /Type /Pagination >>` |
| `\endnote`, `\endnotes` | Each endnote an item of the `L` where `\endnotes` collects it: `LI` with its number as `Lbl` and its paragraphs in `LBody`; its mark stays text of its paragraph |
| Inline maths `\( … \)`, an `\equation`'s maths | `Formula` among its paragraph's text (inside the `Link` it is written in), its TeX source as `/Alt`; an equation's paragraph is a `P` holding the `Formula` and its number as text; its MathML is its associated file (`/AF`, PDF 2.0's key, which a 1.7 reader ignores): a file specification `formula-N.mml` with `/AFRelationship /Supplement` and an embedded `application/mathml+xml` file holding presentation MathML (`math_mathml.c`: each character as it is set, in `mi`, `mn` or `mo` by its class, `\text` as `mtext`, limits above and below in display style, an equation's `&` and `\\` as an `mtable` of right and left columns) and the TeX as its `application/x-tex` annotation |
| Repeated furniture, and a table's header and footer rows repeated after a break | `/Artifact << /Type /Pagination >>`; in no element |
| A drawn shape or `\image` in a page tree, every glyph outline and text rule | `/Artifact` |
| Content on a layer `\document(non-printing:)` lists | Nothing: it is not painted, so no text, marked content, link, destination or element of it |

- **Order.** The tree is reading order: `reading-order:`, then stories it omits, within each its
  source order, and a story's paragraph across pages or generated continuation is one element.
  Pages, stacking and paint order are only what its leaves point into, so they can change with no
  change to the tree.
- **Marked content.** The visible outlines are artifacts, and the [text layer](#pdf-text-layer) is
  the marked content. Each line has one sequence per run of link state, and one per maths object.
  Text is always in the page's
  stream. A figure painted inside a transparency group is marked in that form, whose own
  `/StructParents` and whose `/Stm` in the `MCR` find it.
- **Bookkeeping.** `/StructParents` per page and per marked form, `/StructParent` per annotation, one
  `/ParentTree` number tree. An element nothing placed falls under has no place in the tree, nor
  has one under an empty clip or zero opacity.
- **Not in the profile.** Inline formatting (`\strong`, `\emph`, `\verb` and the rest are no
  element: PDF 1.7 has no standard type saying strong or emphasis, and a `Span` without an attribute
  says nothing), a note's `/ID` and the `Reference` from its mark, table
  `/Headers` and `/Summary` (header cells say only that they head their column),
  `/ActualText` other than maths', the MathML files in the catalog's `/EmbeddedFiles` (a reader's
  attachments list), `/Title`, and a bookmark depth (an export
  setting LANGUAGE_12 §7 names; every level is written). An `\image` in a page tree
  takes no alternative text, so it is always decoration: use `\figure` for an image that means
  something. A missing `alt:` leaves a `Figure` with no `/Alt`, which only the source can repair.

Evidence: `litryn.composition_output` reads `examples/tagged-publication.litryn` back through
`pdfinfo -struct-text`, and with its own parser checks that every MCID on a page is named under the
same type by the parent tree; `tagged_table_evidence` does the same for a table broken across two
pages, with a row span, a column span, an empty cell and a list in a cell. `bookmark_evidence` reads the outline
back through `pdftohtml -xml`, `note_span_evidence` a footnote's `Note` and a language's `Span`
through `pdfinfo -struct-text`, and `math_tagging_evidence` each Formula's MathML file through the
PDF's own objects (`litryn.math` `mathml_forms` pins the MathML of each kind of atom). `composed_tagged_failures` in `litryn.native_scene` fails each
allocation of a tagged PDF and pins its storage budget.

### PDF/X-4

`litryn compile --pdf-standard x4` and the export dialog's PDF/X-4 choice write the same pages as
PDF/X-4 (ISO 15930-7:2010), a tool setting and never the document's (LANGUAGE_12, "Export presets
are not language"). Every rule below is checked by `litryn.pdfx_output`, which parses the X file
with its own reader and breaks each rule in a negative control (the ordinary PDF of the same
document, or a one-token edit of the X file). An external preflight (Acrobat, callas pdfToolbox or
veraPDF's PDF/X profile) has not been run: the maintainer records it (STATUS, row PDF/X-4 export).
No press certification is claimed.

- **Version:** `%PDF-1.6`; the catalog has `/Metadata`. The Info dictionary has
  `/GTS_PDFXVersion (PDF/X-4)`, `/Trapped /False`, `/Title` (required), the identity's `/Author`,
  `/Subject` and `/Keywords`, `/Creator` and `/Producer (Litryn)`, and `/CreationDate` and
  `/ModDate` equal, in UTC (`D:YYYYMMDDHHmmSSZ`), at the export's time: `SOURCE_DATE_EPOCH` when
  set, otherwise now, for the command line; the clock for the editor. Equal sources, settings and
  times write equal bytes.
- **Metadata:** an uncompressed XMP packet (`/Type /Metadata /Subtype /XML`) saying what Info
  says, as `pdfxid:GTS_PDFXVersion`, `pdf:Trapped`, `pdf:Producer`, `pdf:Keywords`,
  `xmp:CreateDate`, `xmp:ModifyDate`, `xmp:MetadataDate`, `xmp:CreatorTool`, `dc:title`,
  `dc:creator`, `dc:description` and `dc:format`, with `xmpMM:DocumentID` and `xmpMM:InstanceID`,
  `xmpMM:VersionID` 1 and `xmpMM:RenditionClass` default. The identifiers are a version-5-layout
  UUID of the SHA-256 of every byte before the packet, and the trailer's `/ID` is that digest's
  first 16 bytes, twice.
- **Output intent:** the document's `\document(cmyk-profile:)`, as in [Print colour](#print-colour),
  with `/Info` from the profile's `desc` tag (`Custom` when it has none) beside
  `/OutputConditionIdentifier (Custom)`. X-4 needs it to be an output profile (class `prtr`) for
  CMYK, of ICC version 2 or 4.0 to 4.4; 4.3 (ICC.1:2010) and 4.4 (ICC.1:2022) are written with a
  warning (**Warnings** below). The bundled `examples/resources/litryn-cmyk.icc` is one, generated by
  `tools/icc_profiles.py` from a documented ideal-ink model; a print shop's own profile replaces it.
- **Colour:** no DeviceRGB. Every sRGB colour is `/srgb`, `[/ICCBased n 0 R]` of a built-in ICC
  sRGB profile (v2.1, `src/srgb_profile.h`, generated by the same tool and recognised as sRGB by
  core's judge, `src/icc.c`), set with `cs`/`scn`; an sRGB shading, image, PNG, JPEG, TIFF or effect
  raster names the same space. CMYK, grey, Lab, spots and registration are as in [Print
  colour](#print-colour); an image's own ICC profile stays its own. Blending is in DeviceCMYK, the
  blend space with a profile, so no transparency group blends in RGB.
- **Boxes:** every page has MediaBox, BleedBox and TrimBox, nested (as in every PDF Litryn writes).
- **Not written:** link annotations (X-4 admits no annotation on the page but trap networks and
  printer's marks; the links' structure stays tagged, and outlines stay), the MathML associated
  files (`/AF`, PDF 2.0), and `/Interpolate true` (an effect raster's smoothing is false). Text is
  outlines with an invisible Type 3 text layer, so every font is in the file.

**Refusals.** Export refuses, writing nothing, with every reason and where it is (problems, one
code a reason): no `cmyk-profile:` (3225) and no `title:` (3227), each at the `\document`
declaration, where the option is written (unlocated when the source has no `\document`); a
profile that is not an output profile of version 2 or 4.0 to 4.4 (3226, at the option); a title,
author, description or keyword holding a control character, which XML cannot carry (3228, at that
field's value); a page larger than PDF's page size limit, 14,400 units (200 inches) a side with its
bleed and slug (3232, at its `\page`, or once at the `\paginate` whose pages they are); an image
whose own ICC profile (a JPEG's APP2, a PNG's iCCP, a TIFF's tag, written as `/ICCBased`) is of a
version after 4.4 (3233; a version-5 profile is no profile any PDF carries, so such an image is
refused when it is read, in every export; a profile sRGB by its colorimetry is written as the
built-in sRGB profile, so its version does not matter); and for each placed PDF page, once by its
file, page and box, at the `\image` naming it: DeviceRGB in its content, resources, forms,
patterns or Type 3 glyphs (3229) that default colour spaces do not characterise; `/Interpolate
true`, a transfer function or an ICC profile of a version after 4.4 anywhere it reaches (3230); or
content the check does not read, a filter other than Flate, a stream it cannot lex or an ICC
profile it cannot read the version of (3231). A placed page's DeviceRGB (`rg`, `/DeviceRGB` in an
image, a shading or an inline image) is characterised, as PDF 1.7 8.6.5.6 remaps it, when every
resource dictionary of the page (its own, its forms', tiling patterns' and Type 3 fonts') holds a
CIE-based `/DefaultRGB` (`[/ICCBased s]` with `/N 3`, or `[/CalRGB …]`) and no transparency group
has `/CS /DeviceRGB`; the page is then written as it is, its DefaultRGB with it. A placed page's
fonts are already refused at admission, as in every PDF. The command line exits 7 with the located
messages; `--check` runs the same checks without writing. An unknown `--pdf-standard` value, or one
with output other than PDF, is a usage error (exit 2).

The ordinary PDF writes a page past 14,400 units as it is, with no `/UserUnit`: the limit is an
implementation limit of PDF 1.7 (annex C), which readers such as Acrobat apply by clamping or
refusing the page, while others show it; only PDF/X-4 refuses it.

**Warnings.** This export reads ISO 15930-7 as citing ICC.1:2004-10,
ICC version 4.2, and that reading is unconfirmed. The maintainer decided (2 December) that a
profile of version 4.3 or 4.4 is written with a warning rather than refused: the export succeeds,
and warning 4020 says the profile's version (4.3 or 4.4) is newer than the 4.2 this export reads
PDF/X-4 as citing, so the print shop's preflight should confirm it is accepted. It stands where the
profile is named: the output intent's at the `cmyk-profile:` option, an image's own profile at its
`\image` (once a file), and a profile a placed PDF page reaches at that page's `\image` (once a
version a page). Versions after 4.4 (5, iccMAX) stay refused (3226, 3230, 3233); 2 and 4.0 to 4.2
are written without a warning. The command line prints each as a located `warning:` line ending
with `(ICC version 4.3)` and exits 0. The editor lists each in the Export dialog after the file is
downloaded, with its version and **Show in source** (EDITOR_APP, operation 93). The ordinary PDF
warns of none of this and is unchanged.

**Choices recorded, pending the external preflight:** the 4.2 reading of ISO 15930-7's normative
reference and the warning for 4.3 and 4.4 (the maintainer's decision, above); DeviceRGB under a
CIE-based DefaultRGB is taken as characterised, and a transparency group in DeviceRGB is not,
conservatively.

## Limits

The nine editor journeys in [STATUS](STATUS.md#live-publishing-candidate) own what is verified
now. Physical key-to-photon, continuous pointer-drag smoothness and all-device tail latency are
not established. System HarfBuzz is blocked by installed 14.1.0 versus pinned 14.5.0; vendored
14.5.0 is the supported route. Desktop IME, manual OS Save As, browser UI zoom, hosted Actions and
other operating systems are unrun. Enlarged translucent-image raster resampling, commercial print
and tagged output retain the limits above. Reopening never migrates source or restores
trust; a profile or version mismatch refuses while exact source remains extractable.

## Dependency categories

What a publication depends on, by the kind of change that invalidates it. This is the vocabulary
for retaining work; what is retained today is listed beside it.

| Category | Changed by | Retained today |
| --- | --- | --- |
| Content and semantics | Story bytes, setup Lua, command manifest, libraries, the semantic index read by `\ref`, `\contents` and heading numbers | One root declaration of authored lowering; nothing after it |
| Text metrics | Style chain, resolved composition, fonts | Paragraph plans per story, keyed after shaping |
| Region and flow geometry | Frame chain, column boxes, the page box list | Last ready flow counts |
| Paint and effects | Fill, stroke, opacity, clip, mask, transform | Per-page paint when the page key matches |
| Resources and fonts | Figure and image digests, font identity | Decoded resource bank; a font change drops every plan store |
| Page-dependent generated fields | `\page-number` in furniture; instance pages | Nothing separately |

A local edit still evaluates and captures every story (`litryn.publication_locality`), and
serialization visits every page.

## Proportional publication (design; partly implemented)

An edit today rebuilds every whole-document stage: glyph geometry, the display capture, the editing
index, inspection, page keys, the inspection packet and the HTML. Each is linear in the document, and
no single one dominates (on a 440-page story: serialization 2.5 s, inspection 1.3, composition 1.1,
capture 0.6, geometry 0.5 of an 8 s edit), so the remaining route is work proportional to what
changed. Measurements and the order of what remains are in [STATUS](STATUS.md).

**Unit: the page, then the line.** Paint elements and retained bytes are per page, and packet units
per page head and per line, numbered relative to their page, run and line, so an unchanged page
encodes to the same bytes after an edit before it, and a line an edit moved to another place or page
keeps its packet unit and its paint records ([NATIVE_INSPECTION](NATIVE_INSPECTION.md),
[TEXT_DISPLAY](TEXT_DISPLAY.md#glyph-runs)). Paragraph plans give the
exact per-paragraph proof upstream: after a one-paragraph edit of that story 2,639 of 2,640 plans are
reused.

**Page identity.** A page is unchanged when an exact signature of its inputs equals the retained one:
the ordered plan entries placed on it with their line ranges and page-relative placements, the page
box, the colour and decoration runs and graphics it paints, and the resource identity. The signature
is O(lines and objects), not O(glyphs); every input of the paint element and the packet unit must be
in a plan's key or in the signature, which `LITRYN_PUBLICATION_REUSE=verify` checks against full
computation on every reuse.

**Consequences, in implementation order.**
1. Output without copies. Done: a retained packet unit is a shared block: the sections output
   refers to it instead of copying it (the publication holds a reference on each, so it outlives
   the next retention update) and retention keeps the same block for the next one; only changed
   units are written and stored, and the transport and response read the buffer and its pieces in
   logical order (at 440 pages the output buffer is 60 MB of the sections' 180 MB). Earlier: the
   output buffer is reserved at the last size plus a margin, so an
   edit no longer grows it by half at its end; a single story in paint order is painted from the
   display's own arrays instead of a copied view; the inspection packet is sized first and each page
   encoded in place. Remaining: page paint the same way (the SVG writer still copies a reused
   page's retained paint, and retention copies paints and keys out again), and new units written
   straight into their own blocks instead of copied from the buffer.
2. Serialization by identity: an identical page takes its retained paint and packed unit without the
   per-glyph key walk, the raw packet encoding or the unpacking comparison. Done for the packed
   unit and the key walk where a publication has one story: a page whose display records and
   semantics were taken from the retained publication's same page (`record_pages`) skips its raw
   packet encoding, and its paint key keeps the retained one's glyph part. A page key is its
   inputs outside the glyph records first (box, its lines' paint order, rules, graphics), then its
   glyphs; such a page computes only the first part, and when it equals the retained key's start
   the whole retained key is taken (`litryn_text_svg_paging.same`). Verify serializes every page
   cold besides. Remaining: the same for several stories, and the raw packet still written for
   each changed page.
3. Native records by page (design accepted 5 November; the active task in STATUS). Today a
   matched page's records are copied and rebased into whole-document arrays, so during an edit the
   current publication (kept until the client adopts the candidate, `litryn_live_adopt`) and the
   candidate each hold every page: at 550 pages the inspection regions, editing cells and display
   records are about 1.2 GB of a 2.9 GB peak, the only term that grows with the document.

   *Chunks.* A page's records live in one immutable chunk: its inspection regions, contributors
   and editing cells first, then its display records (lines, clusters, glyphs, draws, mappings,
   display bytes, rules). Every index inside a chunk is relative, as in the v13 packet segment:
   lines and clusters to the page's first, contributors to the page's first and component numbers
   to their run's base, edit targets, navigation groups and logical bytes to their run's bases (a
   run is a maximal stretch of one story's lines on the page). Geometry is already page-local. A
   record names its run, so its bases are found without a search. Records hold 32-bit relative
   fields (a representation width the capture refuses past, never a truncation): a region about
   56 bytes and a cell about 64 instead of 80 and 96, contributors 4 instead of 8.

   *Directory.* A capture owns a page directory: per page the chunk, the global bases of its
   lines, clusters, regions, contributors and cells, and per run the target, group, component,
   logical and frame bases, the same bindings the packet table carries. Global stop, line and
   cluster numbers still cross the protocol (session anchors, the scene's stops, the Wasm exports,
   the JS reader); they are resolved through the directory, so the change stays in native code.
   A record is read by value through the directory (base plus relative field); a dense per-record
   page number (4 bytes, not shared) keeps a global index O(1) for the indexes that are still
   global. Consumers that walk pages in order (the SVG and PDF writers, outlines, both captures,
   the scene, the packet writer) take a page cursor; nothing keeps a pointer into another
   generation's arrays.

   *Sharing.* A chunk carries a reference count and its allocator. A page whose display and
   semantic signatures match the story's last capture references that capture's chunk (count up)
   instead of copying it; only its directory entry is new. Staging takes references before
   commitment and a failed build releases exactly the ones it took, so it stays unobservable.
   Releasing a capture releases its references, and the last one frees the chunk. The worker
   and the Wasm build are single-threaded per session, so the count is a plain integer. The
   proof does not change: the line and page signatures, the semantic signature and the
   identical-page record (`record_pages`) decide reuse, and a shared chunk equals what a rebased
   copy would have been, so serialization by identity becomes "same chunk as the retained unit's"
   (no zero-filled body for a kept page). `LITRYN_PUBLICATION_REUSE=verify` captures cold, with
   new chunks, and compares every record read through both directories; cold/full builds and
   cache-off controls build every chunk new.

   *Order.* (a) Inspection regions, contributors and editing cells in chunks, shared; the
   inspection and editing indexes read them through the directory. (b) The display records,
   shared the same way, with the glyph geometry they come from. (c) The indexes over them (the
   editing index's orders by target and start, range, visual and words; inspection validation,
   line and cluster pages, coverage) per page inside the chunk or updated incrementally, so an
   edit stops rebuilding O(document) indexes. (d) Earlier in the pipeline: shaping and
   composition results per paragraph keyed by their exact inputs, shared the same way (step 4).
   Done: (a) and (b), and the worker's inspection index without its coverage index. (d) comes
   before (c) by measurement: after (b), what (c) could still remove is about a tenth of a typing
   edit at 550 pages and tens of MB, (d) about half of it. Done since: the page-record readers
   inline in their headers (cold render about 5% faster, typing edits about 5%).
   Inventory (4 November): about 85 to 90 functions read these arrays; about 70 walk pages or need
   a base added, about 15 build or search the whole-document indexes of (c).
   Measured (4 November), comparing every page's records with the last render's after subtracting
   the page's bases: after a one-letter edit in the middle of the 440-page story, 439 pages have
   equal display, inspection and editing records; on a framed 18-page report with headings,
   lists, strong, emphasis, strikes and code, 17 of 18. A long insertion that moves lines across
   pages leaves 15 of 18; the layout converges again two pages later. The fields that need a base:
   lines, composition lines, input lines, paragraphs, clusters, shaped clusters and glyphs,
   glyphs, logical bytes, display mappings and display bytes (both a cluster's and a mapping's),
   source bytes of the editing stops, and edit target and component numbers: a new paragraph or
   a `\strong` renumbers the targets of every later page (10 of 18 matched until targets had a
   base). Unit work, measured: inspection records cost about 200 ns per region to build and the
   display and geometry about 500 ns per record, against 10 to 20 ns to copy and rebase, so
   unlike shaping (step 4) a rebased copy pays where consumers are many; zero-copy sharing is
   still the end state for memory. About half the inspection stage is not page records but the
   indexes over them (inspection tree and coverage 0.26 s, editing orders 0.26 s), which need
   their own per-page or incremental construction.
   (c), the editing index (6 November): built for the worker, which needs neither movement nor
   points. Typing-only profile at 550 pages before it: the editing capture was 15% of an edit
   (index construction and validation 5.6%, word annotation 3%, copying matched pages' cells
   2.5%, packing chunks 1.5%, the cell-bound prepass 1%). Now:
   *Orders by identity.* An index needing neither movement nor points stores no target or range
   order when its cells are already in both orders, with ends increasing in each group
   (`cells_in_order`); the queries read the identity (`order_at`, `range_at`, `range_end`).
   *Pages passed through.* A matched page is not copied out of the last capture's chunk: its
   chunk is placed on the new page by the two pages' semantic bases (target, line, cluster,
   logical start, and authority for the groups, which the page signature holds relative to the
   page) and its stop sources copied and moved (`pass_page`). Only a passed page holding a target
   that a new page holds too is read back, for its word edges; it keeps its chunk unless they
   change. *Assembly from page chunks* (`litryn_native_edit_assemble_pages`): each chunk carries
   its counts, largest relative numbers, first and last text clusters, whether its cells are in
   order and each target's first cell; a chunk taken from the last index is checked by that
   summary, by its page box and line boxes against the ones it was checked with, and at its seams
   with the chunks beside it, while a new chunk's cells are checked one by one (`check_cell`,
   shared with the general construction). Cells out of order anywhere are read whole and
   assembled the general way. Verify compares the reuse capture with a cold one cell by cell and
   source by source. Remaining: the cell-bound prepass and the inspection-region cursor still walk
   every display cluster and region, and the stop sources are one array for the whole story.
   Several stories, measured (6 November) on the 550-page story split into six stories with a
   flow each: a typing edit spends 7% in layout, 26% assembling the publication's scene (its
   editing index built from every story's cells, 15%, and its inspection records), and 52% in
   serialization (packet units compared or encoded for every page, paint for every page),
   because the single-story proofs do not apply: the scene borrows a story's index only when it
   has one story, and a page is `identical` (packet unit and paint key taken) only then. The
   design: the scene keeps its last index and takes a page's merged chunk from it when every
   story's records on that page were taken from the same page of the last publication and the
   page's own inputs are equal (its box, frames with their paint order, graphics); that page is
   then `identical` for the packet and paint as with one story. Done, the second half: the
   retention keeps each story's id and the publication its records were captured for, and each
   page's lines as (story, paint position) in paint order (`retention_layout`); a page is
   `identical` with any number of stories (`pages_same`) when every recaptured story took its
   records on the page from the same page (or has no line there) and every retained story keeps
   the capture the pages were made with, and the page's lines are the same stories' in the same
   paint order. On the six-story probe a typing edit went from 1.03 to 0.70 s. The scene's
   editing index, for a host without movement or points, is assembled by page (`by_page` in
   native_scene.c): a page whose lines are one story's consecutive lines takes that story's own
   chunk for the page, placed with the story's target, group, line and cluster bases, and any
   other page's cells are read, renumbered and built into a new chunk;
   `litryn_native_edit_assemble_pages` checks the placed chunks' boxes, summaries and seams. A
   story's chunks outlive its released queries, so the editing capture passes pages through with
   several stories too. The scene's inspection is assembled the same way: a page of one story's
   consecutive lines takes that story's inspection chunk, placed with its line, cluster,
   component and target bases, and other pages' regions are read and renumbered into new chunks
   (`litryn_native_inspection_assemble` still validates every region). On the six-story probe a
   typing edit went from 0.70 to about 0.49 s with both. Remaining on that probe: painting
   gathers every story's draws into one joined display before it skips the unchanged pages, and
   the inspection's validation and the section data still visit every page.
   Done: a stable identity for each paragraph a plan store records
   (`litryn_paragraph_optimizer_paragraph.identity`): a restored plan keeps the identity of its
   entry, a replay whose breaks and measures equal the entry's keeps it too, anything searched
   gets a new one, and each store a session makes numbers its identities in its own range. Of
   several entries with equal keys the one placed where the paragraph is restores, so a repeated
   paragraph no longer replays another's plan. Glyph geometry places each page's lines and hands
   them to a signer (`litryn_text_display_sign_page`) before building its clusters. The page's
   exact signature holds each line's paragraph identity, line in its paragraph, page-relative
   placement and boxes, the page box, and the decorations and colours over its bytes. A page whose
   signature equals one of the story's last display (`litryn_text_display_view.matches`; the
   snapshot's `pageReuse`) is not built: geometry leaves its clusters and glyphs unwritten
   (`litryn_glyph_geometry_view.reused`), and capture takes them from the matched page, every index
   rebased and the composition's own records read as a built page reads them, each glyph checked
   against the new shaping. A rebased copy, not yet shared storage.
   `LITRYN_PUBLICATION_REUSE=verify` composes each story with a match again cold (no previous
   display, no plan store) and refuses the render unless the two displays are equal
   (`litryn_text_display_equal`). Measured: 439 of 440 pages after an edit of the 440-page story,
   17 of 18 on the framed report, 11 of 12 on `editor-prose-100`, each verified; glyph geometry
   0.53 to 0.18 to 0.25 s and display capture 0.50 to 0.23 s per edit. A signature without the
   paragraph identity matched the page of a digit replaced by another of the same advance; the copy
   refused it (its glyph differs from the new shaping) and `litryn.editor_reuse_oracle` keeps the
   case. What remains of those two stages is allocating whole-document arrays.
   Done after it: each page also has a semantic signature (`litryn_page_semantics`): the items and
   mappings over its bytes with their roles, components, forward states, targets and authorities,
   the source origins of targeted mappings, its persistent empty paragraphs and its gaps, each
   number relative to the page's first of its kind. Only what the regions and cells read is in it:
   a target's extent, which only word edges read, and its marker origin and gap position, which
   only an empty paragraph's and a gap's cell take, are left out elsewhere, or no page after an
   edit would match. A page with matching display and semantic signatures takes its inspection
   regions, contributors, editing cells and stop sources from the story's last capture, every
   number rebased (the snapshot's third `pageReuse` count). A copied cell keeps its word edges when
   the last capture classified every text target (`litryn_native_edit_capture.words_complete`):
   edges depend only on the text between line feeds, so only the line-feed segments holding a new
   cell are classified again, after the whole target is checked as strict UTF-8 (0.14 to 0.04 s per
   typing edit at 550 pages; `test_unicode_word` checks segment-wise classification against the
   whole text). Verify captures inspection and editing again cold and compares them
   field by field; a signature without targets was refused once a new paragraph renumbered them.
   17 of 17 matched pages of the framed report, 439 of 440 at 440 pages.
   Serialization by identity, the first part of step 2: a packet unit's body is relative to its
   page, so a page whose regions and cells are copies of the same page of the publication the
   retained units are from (the presentation records which, and retention records its
   publication) takes its retained packed unit without encoding its body or proving it by
   unpacking; only its bindings in the table are computed. So far where the scene's index is its
   one story's own. Verify encodes every page and serializes cold, so every unit taken this way is
   checked; a signature claiming every page was refused. Serialization 0.95 to 0.7 s at 440 pages.
   Then the sections refer to the retained packet units instead of copying them in (pieces shared
   by reference through retention and the transport), and a paragraph's snapshot chunk whose
   inputs equal one of the story's last capture keeps its written bytes. The worker builds no
   index it never queries: the editing index without its arrow and word movement arrays, the
   inspection index without its bounding tree (both are queried only by the inspection module,
   from the packet). Serialization is now about 0.3 s at 440 pages.
   Remaining, in order: the indexes the worker does query (the editing index's tree and orders,
   inspection validation and coverage) are still built over the whole document; paint by
   identity; the same identity across stories.
   Authored update within a story, design (7 November, not built). A typing edit inside a story
   lowers the whole story again: `plan_create` widens the parser's changed-children interval to the
   story's root declaration (`widen_to_root_declaration`), and `litryn_authored_reuse_replace_regions`
   removes and imports that root child's whole subtree. Replacing a root child is itself cheap:
   later root children move by their rope item's `gap_before` alone, their pages, origins and
   locators untouched. The cost is the width of what is replaced, about 6.5% of a typing edit in a
   single 550-page story (8% at 440 pages), with visual targets after it (about 8%: one stateless
   text query per occurrence, handles renewed). The source projection is a byte mapping and does
   not depend on handles; the native edit capture already keys pages without them.

   - **The representation.** A story body's Content children become a persistent sequence of the
     same kind as the root's (`reuse_rope`: relative extents, order keys, path-copied edits),
     reached from the body Content node instead of a `children` range in a page. Each paragraph
     item has its own origin group, and every origin in its subtree is relative to that item's
     start; a group's locator names its sequence and order key, and expanding an origin adds the
     item's prefix in its sequence to the body's start, itself expanded through the root item
     (`expand_reuse_origin`, two levels). What changes today: every origin in a story is relative
     to the story's start, so replacing one paragraph would rewrite all later ones (at least three
     records a plain paragraph: its node, its text node and a fragment; about 14,000 in the
     440-page story for a mid-story edit, the same order as lowering it).
   - **The replacement.** A region may name the body Content and an interval of its children.
     The changed children are lowered with `litryn_authored_lower_region` at
     `LITRYN_AUTHORED_REGION_CONTENT` with the body Content as owner, imported as items of the
     body's sequence, and the sequence is path-copied; later items move by their `gap_before`.
     The ancestors whose extents change (the body Content, the `\story` construct, the root rope
     item's extent and its issue and completeness flags) are rebuilt on a new page: O(depth).
     Untouched paragraphs keep their pages, origins and locators; `litryn_reuse_store_remap_dense`
     keeps their handle indexes except when the result shrinks at the tail.
   - **When it is local.** The parser's evidence has `new_owner` as the body Content, or a
     Content nested in one of its children; the update is local when every changed record lies in
     the body's children (an interval widened to the nearest body child, never past the body),
     the story's opening and closing delimiters and arguments are untouched, and the parser
     reports no root issues; otherwise it widens to the root declaration as now. Authored
     lowering resolves no names, so nothing else need be decided here: what a story reads from
     the rest of the document (styles, frames, shared values, the semantic index) is compared
     byte for byte at evaluation (`litryn_story_store`), unchanged. Region lowering is equal to
     full lowering only where the parent-walking decisions agree (`presentation_separator`,
     `heading_site`, `enclosing_core`): for a `\story` body, whose construct has no core form,
     they do; the owner is therefore always a story body, never a nested core container.
   - **What follows from it.** Stable locators for untouched paragraphs let visual targets keep
     each paragraph's targets by locator, and let itemization carry an owner that survives the
     edit, from which shaping can skip signing paragraphs whose owner, bytes and contexts are the
     previous ones (the layout-side propagation), each checked by its cold route.
   - **The oracle.** `litryn.authored_update` compares every incremental result with full
     lowering structurally, origins as expanded absolute positions. New cases: insert, remove and
     change a paragraph in the middle of a long story body (`full_lower_calls == 0`, one region);
     an edit to the story's arguments or delimiters widens; an edit inside `\block` within a story
     widens to the body child; paragraphs that split and join across the edit; and an edit that
     adds a story.
   - **Order.** First the representation alone, every update still widened. Built (7 November): a
     root item of a construct without a core form holds its Content argument's children as a
     sequence (`reuse_rope_item.body`, `body_start`), each item with its own origin groups; a body
     group's locator is its key in that body and `parents` holds its root item's key
     (`litryn_reuse_query_group_base` resolves both levels); import, replacement, order-key
     rebasing and the checks keep them. Children are still read from their pages. At 440 pages a
     typing edit is about 10 ms slower (inspection's origin reads now resolve two sequences) and
     13 MB less is held. Then the in-story replacement, built (7 November) as below, admitted for
     `\story` bodies and one change, with no paragraph replaced or made carrying issues (the
     story's flags then stay its own); anything else lowers the story whole as before. Leaves
     hold each item's width prefix, so a key is found by binary search. At 440 pages a typing
     edit went from 722-762 to 686-727 ms (the update lowers its paragraphs, not its story;
     inspection's two-level origin reads cost about 8 ms of it back); the lowering work of an
     edit is the same for a story of 1, 100 or 1000 other paragraphs
     (`story_edits_lower_only_their_paragraphs`).
     - *Plan.* The parser's `new_owner` is walked up to the direct child of a story body; the
       interval is that child, or the region's children when the owner is the body; regions are
       united. It widens as now when the owner is not inside a body, the root item has no body
       (an empty story), the root reports issues, or any change touches the story outside its
       body's children (its name, arguments or delimiters).
     - *Lower.* `litryn_authored_lower_region` at `LITRYN_AUTHORED_REGION_CONTENT`, owner the
       body Content, the changed children selected; the donor's children are imported as body
       items (`litryn_reuse_import_children` with `bodies` false).
     - *Splice.* The body sequence's items are replaced (the next item's `gap_before`
       recomputed, as the root path does); the replaced items' groups are cleared and the new
       ones located under the root item's key. The story construct and body Content nodes are
       rebuilt on a new page with `convert_node` read from the old result: their origins mapped
       through the transition (positions before the change kept, after it shifted, none inside
       it), entry and reference targets by their current refs, the body's children list from
       the new sequence's items, flags from the sequence's summaries. The root item's child,
       extent and flags follow. Removed: the replaced paragraphs' subtrees and the two
       ancestors' node and name records; `litryn_reuse_store_remap_dense` as now.
     - *Oracle.* Full lowering compares every result; local cases assert no full lowering and
       one region; deleting every paragraph leaves no body; a `\page` or other construct body
       either matches full lowering or the plan admits only `\story` bodies.
     Then visual targets by locator, built (7 November; `litryn_visual_answers`, the session's
     `authored_lineage`, test `story_answers`): at 440 pages inspection went from about 137 to
     95 ms and a typing edit from 735-745 (before the authored steps) to 647-668 ms. A target's records are of
     the current publication (its id, occurrence, mapping and paragraph indices, logical
     interval) and are rebuilt every time, as FORWARD_EDITING requires. What costs is admission:
     one `litryn_authored_content_text_query` per Text occurrence, of which only the yes/no
     answer is kept. The answer is not authority: a text edit re-runs the scoped query when it
     is planned (`plan_text`), and a verbatim Text is admitted without one. So a stale "admitted"
     can only give a target that refuses when edited, and a stale "refused" hides an editable
     span; neither grants an edit. The design:
     - each Text occurrence of a story with direct authority keeps its answer under the Text's
       locator, in a table the presentation emits whole (kept and fresh answers) and the next
       capture of that story reads from its previous presentation;
     - a locator (domain, page, slot) names one node for its domain's life: pages are immutable
       and new nodes land on new pages (`next_page_id` only rises). The table is stamped with
       the session's authored lineage, a count the session advances whenever an update is not
       an incremental replacement of the result before it, so a freed domain's address reused
       by a new one is never consulted;
     - forwarded inputs always query (their answer depends on the current forwards, and a
       repeated input is read-only by rule); documents that edit through forwarded inputs gain
       nothing here;
     - the answer assumes the story's authored and syntax results agree, which the authored
       update's oracle proves per edit;
     - under `LITRYN_PUBLICATION_REUSE=verify` every Text is queried and any answer differing
       from the table's refuses the publication: the oracle the targets have lacked.
4. Upstream by paragraph: a paragraph whose plan and placement are reused keeps its glyph geometry
   and display chunk. Typing that pushes a line onto the next page changes every later page: at 550
   pages of uniform prose, after such an edit in the middle, 274 of 549 pages match (those before
   it) and the layout never converges, so the edit costs 5.1 to 5.4 s against 3.4 s for one that
   moves no line. The unit there is the line, at a new position: a plan's line is the same plan's
   line wherever it lands. Done, the first part: each line also has a signature
   (`litryn_text_display_view.line_signatures`) of what its records follow from apart from where it
   stands (its paragraph's identity and line in it, extent, advances, protrusions, height about its
   baseline, the spans over its bytes). On a page that matches nothing, a line whose signature equals
   a line of the story's last display is not built by glyph geometry
   (`litryn_glyph_geometry_view.reused_lines`); capture takes that line's clusters and glyphs,
   moved by the difference of the two baselines and inline origins, rebased and checked glyph by
   glyph against the new shaping (the snapshot's fourth `pageReuse` count). Verify checks every
   render that moved a line against a cold one, and `litryn.editor_reuse_oracle` requires moved
   lines after such an insertion. At 550 pages 9,606 lines move per edit; geometry and capture
   fall by about 0.1 s together, since what remains of them is whole-document arrays. Remaining, in
   order: the inspection regions and editing cells of a moved line (page semantics per line), the
   packet unit of a shifted page, and the selection stage's exact placement of every later
   paragraph at its new cursor (1.2 s against 0.8 s).
   Composition by plan (done, 5 November; measurements below). Every edit composes all 19,200 final lines again
   (0.26 to 0.40 s at 550 pages), though a restored or replayed plan keeps its identity and its
   lines. First the records shrank: the final composition was 176 MB (clusters 96 bytes, glyphs 40,
   visual order 8), now 118 MB (56, 32, 4; 32-bit indexes as a representation width). The design:
   one retained composition per story, shared by its sizing and final plan stores (whichever pass
   finishes last holds it, retained by reference with the store's generation and borrowing nothing
   from its render). A paragraph whose plan entry has a nonzero identity equal to a paragraph of the
   retained composition, with the same line count and line lengths, copies that paragraph's lines,
   runs, clusters, glyphs, mappings, bidi runs, visual order and bytes, every index rebased and its
   logical and display offsets shifted, and advances the measurement-fragment numbering as composing
   it would; anything else composes. A mismatch in a copied paragraph refuses the render rather than
   falling back. Verify then runs when any paragraph was copied, and composes cold. Measured at 550
   pages: 4,799 of 4,800 paragraphs copied per typing edit, composition 0.29 to 0.07 to 0.11 s,
   a typing edit 2.5 to 3.1 s against 2.3 to 2.8 s, a reflowing one 4.2 to 4.3 s against 3.8 to
   4.0 s, the opening about 0.8 s faster. Cost, first: idle RSS 1.40 to 1.54 GB (the retained
   composition) and peak 3.44 to 3.71 GB, the allocator's live peak being at serialization, where
   two displays are alive. The geometry and display records then took 32-bit indexes too (display
   cluster 152 to 112 bytes, glyph 112 to 88), bringing the cost to idle 1.47 GB and peak 3.49 GB
   (main before composition by plan: 1.40 and 3.47). The final replay
   contract changed with it ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)). Follow-up:
   justification and expansion per paragraph (0.09 s). Measured on the way: reusing a paragraph's shaping (runs, glyphs, bidi
   levels, scripts, rebased into the document arrays) was built and reverted, because HarfBuzz
   and bidi analysis are a small part of shaping and copying rebased records costs what building
   them does (0.06 to 0.1 s per edit at 440 pages, for about 57 MB). Reuse at this level pays
   only by sharing unchanged chunks without copying, which is what step 3 provides.
   Design (accepted 5 November; the active task after step 3's records, which now share pages):
   shaping and composition results per paragraph, in immutable reference-counted chunks keyed by
   their exact inputs and shared between a story's successive layouts, the page chunks' pattern
   one level up. Profiled at 550 pages after step 3 (perf, typing edits of about 1.8 s): layout is
   about half (the line-breaking stage 18%, of which hashing every paragraph's plan key and
   placement about 6% and building the flow engine, twice, about 3%; shaping 9%; display capture
   7%), serialization 13%, the editing capture 9%, authored update and evaluated preview about 10%
   (itemization is realized whole per edit, upstream of shaping); each proportional to the story
   though one paragraph changed, and no single function above 5% of its own. Copying the
   composition per paragraph (`copy_paragraph`) is under 1% of the time; its cost is memory, the
   new composition beside the retained one. The key of a shaping chunk is what shaping
   reads: the paragraph's bytes, its itemization runs (face, size, features, language, script,
   direction, bidi embedding) and the resource identity, compared exactly; a plan's identity is
   not enough, since it is assigned after shaping. A composition chunk is keyed by its paragraph's
   plan identity and line lengths, as the copy is now. Consumers read through a per-story
   paragraph directory of bases (logical bytes, scalars, clusters, glyphs, runs, mappings), as page
   records do; global numbers keep crossing every boundary. Order, by the profile: shaping first,
   then the retained composition patched instead of copied (memory), then the placement of every later
   paragraph at its new cursor, which is pagination, not records.
   Shaping, decided after measuring (5 November): not chunks but one retained result per story,
   patched in place. The shaping result is created and destroyed inside each layout (nothing else
   holds it: the frame keeps only the display and the semantics), its readers are the line-breaking
   core in hot loops, and the reverted experiment above lost because it copied every record into
   fresh arrays. So the story's plan store keeps its last shaping result (one for the store and its
   sizing partner, in the store's allocator, as the retained composition is), and the next layout
   patches it (`litryn_typesetting_request.previous`): the longest equal run of paragraphs from
   the front stays where it is; the longest equal run from the back is moved and renumbered (byte
   offsets, item numbers, scalar, grapheme, run, glyph and cluster indexes, the run's paragraph);
   only the paragraphs between are shaped. A paragraph is equal when its signature is: its bytes
   and each item's kind, place and, where its context is not the previous item's, typography key
   by value. Every kept run's key is read again from its first item, since the typography pool is
   rebuilt by every realization. Fonts need no signature: the session's stores end when its fonts
   change. Everything that can fail (room for the records, the keys) is done before a record
   moves, so an operational error leaves the retained result as it was and the store keeps it; a
   refusal consumes it. The cache-off route (`LITRYN_NATIVE_PLAN_REUSE=off`) has no store and
   shapes cold; verify (`LITRYN_PUBLICATION_REUSE=verify`) shapes cold beside every patch and
   refuses the layout unless every record is equal (`litryn_typesetting_equal`). The records first
   took 32-bit offsets and indexes (184 to 116 bytes a character, 208 to about 130 MB at 550
   pages). One layout runs per edit at 550 pages.
   The analyses made from shaping alone follow its patch (the report's `front`, `back`, `was` and
   `previous_generation`): line-break opportunities and hyphenation spans and candidates of the
   kept paragraphs are copied and renumbered, the rest analyzed; a hyphenation key per paragraph
   (whether its policy hyphenates, or hyphenation is off) must also be unchanged, and each kept
   span's language is read again from the new pool. The store holds shaping and these analyses
   as one set, so an analysis never outlives the shaping it was made from, and each records the
   shaping generation it was made at, so one left from a failed layout is never kept from.
   Verify compares each with a full analysis (`litryn_linebreak_equal`,
   `litryn_hyphenation_equal`).
   Composition, decided the same way: the plan store's retained composition is patched in place
   when nothing else holds it (`litryn_line_compose_reuse.patch`, its reference count one, the
   build's allocator). Its paragraphs copied in order at the front stay in place, those at the
   back are moved and renumbered, and the paragraphs between (composed, or copied from elsewhere
   in it) are built from zero and spliced in; the result is the same object with one more
   reference. Equal plan identities are equal compositions, so the lookup prefers the earlier
   paragraph at the same place from the front or the back, which keeps a story's repeated
   paragraphs in the runs. Patching clears the store's identities for it until the generation is
   saved, so a build that fails part way leaves a composition no plan will copy from. The page
   verifier's cold serialization checks every patched composition.
   Justification kept the same way was built and measured (6 November) and not kept: following the
   composition's patch with a per-paragraph spacing key (the resolved composition policy by value)
   saved about 2% of a typing edit at 550 pages (1.03 to 1.01 s), while the retained
   justification added 35 MB idle and 48 MB to the peak; copying its records costs nearly what
   computing them does. Not kept either: the plan key's paragraph input part, which reads more than
   shaping's signature (mapping roles, decoration, suppression, the composition policy) and would
   need its own signature for at most 3% of an edit. Reserving the retained shaping with a patch's headroom at the
   cold render, to spare the first edits from growing it, raised the peak instead (2.53 to
   2.57 GB at 550 pages, twice): not kept. The composition build now borrows the search evaluator's
   line-flow engine (`litryn_line_compose_request.engine`, checked by `litryn_flow_serves`), so
   a layout measures its story once instead of twice (about 3% of a typing edit). Freeing at the
   end of a whole-document render was measured (6 November): trimming the heap right after the
   cold render took the worker from 2.15 to 1.28 GB at once, but the next edit faulted those pages
   back (1.05 to 1.33 s) and the edits' peak stayed 2.53 GB, so it bought only the seconds before
   the idle trim would have run; not kept. The idle trim stays until an edit's transients stop
   reaching about 0.5 GB. The
   line-breaking fast index's space and tracking points are kept only for the paragraphs that
   search, in pooled blocks (they were 400 MB of an edit's live peak at 550 pages).
   Plans of unchanged paragraphs are taken without keying them (6 November): the shaping
   signature also holds every plan input the key reads beyond shaping (the paragraph's kind and
   composition, each item's suppression, each mapping's place, role, typography and decoration).
   Each plan store records the generation of the shaping its last generation followed; a search
   whose shaping was patched from that generation takes the paragraphs the patch kept at the
   front and the back (`litryn_typesetting_report` front, back, was) under the same composition
   defaults, with no copy of the signatures (7 November; it was a second copy, compared again).
   Generations name one shaping across a store and its partner: a new shaping for them starts
   above every generation they have recorded or hold (`litryn_paragraph_reuse_first_generation`),
   so a store that missed builds cannot match a later shaping that reused its number. Such a paragraph's key takes its input part from the stored
   entry instead of serializing it; when the whole key equals the entry's and so does the
   placement (the same start cursor, and the flow regions from there on equal the last
   generation's, compared once per search), the entry's plan is restored without a hash or probe.
   At 550 pages keying fell from 8.3 to 1.9% of a typing edit; the selection stage from about 170
   to 128 ms, against 9 ms more signing in shaping. The rest of the stage is whole-story: the
   justification (5%), the line-flow evaluator's construction (3%) and font expansion (2%).
   Inspections assembled from page chunks no longer read the regions of a chunk taken from
   another inspection (6 November): `litryn_native_inspection_assemble` takes, per segment, the
   inspection and segment its chunk was validated in, and such a segment is checked by the
   chunk's extent (largest line, cluster span, largest target and component, bounds), its page
   box and its line boxes, which are everything a region is checked against; the editing capture
   and the scene pass theirs. Clusters rise from page to page, checked across both kinds of
   segment. The line and cluster tables the checks use are freed once the inspection is made. At
   550 pages the inspection stage of a typing edit went from 168 to 121 ms.
   The shaping signature writes its numbers as base-128 digits (one byte for most), gathered in
   a small buffer and appended a buffer at a time (shaping 42 to 25 ms of a typing edit at 440
   pages). The line-flow evaluator keeps the allowance of each size and units per em it has met,
   searched once rather than per run, and writes its cluster measures in place.
   The display capture shares the pages it takes whole before it holds any cluster or draw, and
   then holds only those from the first page it rebuilds to the last (213 MB for every page of
   550 at a typing edit, zero-filled, before); the stage went from 43 to 80 to a steady 36 ms.
   The section packet finds each page's records from the inspection's and editing index's
   segments (framed records are page-major, one segment per page) instead of scanning them, and
   a page taken unchanged with one run of lines writes its table bindings from those segments'
   bases, each the smallest value of its records, as the bindings are: no record of it is read.
   At 550 pages serialization of a typing edit went from about 105 to 72 ms.


### Edit-proportional layout (design, 7 November; being built)

The steps above reuse unchanged work, but each still visits every paragraph of the story to prove
it unchanged: a typing edit costs about 1.35 ms a page (740 ms at 550 pages), the profile flat
across some fifteen whole-story passes. The design that makes a typing edit cost what the edited
paragraph costs:

- **The unit.** Each stage's output is an immutable chunk per paragraph (per page once paginated),
  reference counted and shared by the next version of the story, its numbers relative to a
  segment base and read through an inline accessor: the pattern of the page chunks already in
  place (`litryn_native_edit_segment_cell`, `litryn_inspection_segment_region`, the display's
  page records). A version references every unchanged chunk and builds only the changed ones; a
  copied record is not reuse (copying kept justification cost nearly what computing it does).
- **The stop.** After the changed paragraphs, a stage goes on until the state it passes to the
  next paragraph (the flow cursor, and numbering state made explicit) equals the previous build's
  at the same paragraph, exactly; from there on every result is the previous one's, shifted.
  Never a geometric "bounds look equal".
- **Generated values across paragraphs.** Page numbers, `\ref` and counters are explicit state at
  the stop; when it differs, only what reads it is laid out again, to a fixed iteration bound.
- **Position-free plans.** A paragraph's breaks do not depend on where it lands (step 1), so an
  edit that adds a line re-places later lines on pages without shaping or breaking them; what
  remains proportional to the rest of the story is rebuilding, serializing and installing the
  moved pages.

Order: the per-line passes after the plan search (justification, font expansion, tracking,
protrusion; about 10% of a typing edit at 550 pages, read by geometry and the layout's line usage)
as per-paragraph chunks first, their stage time flat across 25 to 550 pages as the bar; then the
plan search's own stop and geometry; shaping and the line analyses; page bases in a tree so a
shift renumbers no later page; the browser patching by page (in parallel: its staging is 142 of
277 ms for a caret at 50 pages); and the nested lowering sequence (the authored splice above).
Background pagination is not taken (maintainer's decision, 10 November): a publication stays
complete and exact, and a keystroke that moves every later page is made cheaper page by page
(a kept paragraph's placement moved within its region, PARAGRAPH_OPTIMIZATION; then the moved
pages' captures and serialization).

Built so far: justification. A result is a list of per-paragraph segments over reference-counted
chunks (`litryn_justification_segment`, read through `litryn_justification_reader`); the plan
store keeps the last search's segments, and a paragraph whose composition the search copies from
the store's composition, with the same line count and alignment and fitting flags, takes its
segment by reference with new bases. Under verify the result is compared with a fresh
justification of the same request. Only the store's own last search is a source (a partner's
segment would keep the partner's whole chunk alive), and only a final build is kept: its records
are copied a paragraph at a time into pooled blocks, exactly sized, while candidate builds keep
theirs in the result. At 440 pages this cut selection and replay from 116-137 ms to 81-92 ms a
typing edit and holds 22 MB more at idle, the chunk the store keeps.

Then font expansion, in the same form (`litryn_font_expansion_segment`, read through
`litryn_font_expansion_reader`). The store keeps the last search's expansion beside its
justification. A paragraph keeps its expansion segment only when its justification segment is the
held one, taken by reference: the same records are the same input to every line. Under verify the
result is compared with a fresh expansion. At 440 pages selection went from 67 to 55 ms a typing
edit, for 4 MB more held. Tracking and protrusion remain whole-story (tracking is about 0.5% of a
keystroke without a tracking policy; protrusion about 2.5%, built in the layout, which holds no
store).

Then glyph geometry's checks. It used to check and index every cluster, glyph and spacing,
expansion and tracking adjustment of the story before placing a line. They went into a fact
array for the whole story, 1,126,890 clusters of 120 bytes at 440 pages, although a line the
display takes from its previous build reads none of them. Now:

- The whole-story pass checks only the partitions: lines into runs, runs into clusters and
  glyphs, lines into adjustments, and the page placement.
- A line's own clusters, glyphs and adjustments are checked and indexed when the line is
  emitted, into facts sized to the story's longest line.
- A cold build emits every line, so verify's cold layout still checks every line.

At 440 pages a typing edit went from 630 to 595 ms and geometry from 80 to 56 ms.

The cluster and glyph arrays are still sized to the whole story, with reused lines' slots left
unwritten: about 170 MB at 440 pages, zeroed on every build. Native peak memory is set by the
cold open (2.2 GB), so they do not raise it there. In the Wasm engine, whose memory never
shrinks, storing only the emitted lines' records is the next memory step for geometry.

Learned elsewhere: ONLYOFFICE's editor keeps each paragraph's laid-out lines in the paragraph and,
for a change inside paragraphs, lays out only them again (`Recalculate_FastWholeParagraph`,
accepting when the paragraph's page count, page bounds and end state are unchanged); otherwise it
recalculates from the changed page in 10 ms slices after two pages, later pages briefly stale.
Its mutable objects would break staged, unobservable failed transactions, and bounds equality is
weaker than an exact stop, so the unit is taken, not the mechanism. Typst memoizes layout per
element under recorded reads (comemo) and runs introspection to a fixpoint (at most five
rounds); it still walks the document each compile and trusts 128-bit hashes for equality where
Litryn compares exact bytes, so its framework is not taken, only the one declaration of a stage's
inputs (the signature and the key generated from it, the verify check kept) and the bounded
fixpoint.

Cold, cache-off and verify routes stay as independent oracles at every step.

### Identity across stages (contract, 10 November; being built)

Each stage of a story's layout rebuilds its output for the whole story and then proves, record
by record, which parts equal the previous build's. Those proofs are now most of a keystroke's
whole-story cost (at 550 pages: display capture's page check, snapshot chunk matching, page
semantics, kept paragraphs' plan keys). The contract that lets a stage take the proof from the
stage before it instead:

- **The root.** Shaping's signatures decide which paragraphs are kept: its leading and trailing
  unchanged paragraphs against the generation the story's plan store holds (one changed interval;
  several changes keep only what lies outside all of them). Nothing upstream of shaping is
  trusted yet.
- **A stage that takes from its previous output** publishes, with its output: a stamp unique in
  the session (drawn from the plan store's identity range, which only grows and is disjoint per
  store), the stamp of the output it took from, and for each kept region its extent and the
  differences of its bases.
- **A consumer** may skip its content check for a unit (a page, a paragraph) only when its own
  previous output was built from the stamp its producer names as taken from, and every record of
  the unit lies in one kept region whose differences it then applies; otherwise it runs the check
  as before. A refused or failed render stamps nothing a later build could name.
- **Oracles.** Under `LITRYN_PUBLICATION_REUSE=verify` every skipped check also runs and a
  difference refuses the render; each link has a negative control in which a wrong difference
  refuses it.

Order, against the one above (the plan search's stop next): the links whose output is already
shared by reference and only the proof is whole-story come first, because they need no new
representation. First composition to display: a patched composition (its kept paragraphs at the
front in place, at the back moved by one difference) lets a display page matched by signature,
whose lines all lie in one kept region, take its bases from the previous page's without checking
each cluster (`share_page`, 5.4% of a typing edit at 550 pages). Then the other proofs (snapshot
chunk matching, page semantics, kept paragraphs' plan keys), then records relative to their
paragraph so that a kept region moves without rewriting its records (the composition patch still
adds its difference to every record behind the edit).

Built: composition to display. The final composition carries a stamp from its plan store and,
when it patched the store's retained one, that one's stamp, its kept front lines, and its moved
lines' differences (`litryn_line_compose_patch`); a display records the stamp it was captured
from. A page matched by signature whose lines all lie in the front or all in the back takes the
previous page's bases plus the region's differences (`carried` in `text_display.c`); under verify
every such page is also checked record by record and a difference refuses the render. Display
capture of a typing edit: 100 pages 6 to 2.3 ms, 550 pages 34 to 13 ms. A wrong difference
refuses under verify (negative control). The speculative composition at the last page counts
used to discard any failure and run the ordinary route; under verify a failure there is now
returned, since it is the oracle's refusal.

Next: realization by paragraph, records relative to their paragraph (design, measured 10
November). Realization walks the whole story and builds the itemization (items, mappings, bytes,
paragraph records, typography contexts, occurrences) from nothing on every keystroke (8.8% at 550
pages), and the evaluated view copies it into its own records (5.5%); chunk matching, page
semantics and visual targets then prove each paragraph unchanged. The design:

- **Identity.** A paragraph is the previous build's paragraph when the sequence of its mappings'
  Text locators (`litryn_authored_locator`: a node's page and slot for its domain's life; pages
  are immutable and new nodes land on new pages) equals that paragraph's, under the same authored
  lineage. Dense handles are not identities: a replacement gives a new node a removed node's
  handle, and a shrinking update renumbers tail nodes into holes
  (`litryn_reuse_store_remap_dense`). A paragraph with any generated mapping, a list marker or a
  heading (generated numbering) is never kept. Measured against snapshot chunk equality on
  typing, split, join, delete and restore edits in np436, editor-prose-100, the uniform report,
  editor-book, headings and technical-article: the rule kept every paragraph chunk equality kept
  (435 of 436, 85 of 86) and claimed none it refused, except paragraphs whose records differed
  only by own contexts renumbered after a split or join, which the relative records below make
  equal.
- **Records.** Each paragraph's items, mappings and bytes in its own reference-counted chunk,
  holding nothing that changes from one evaluation to the next, since the previous presentation
  still reads a chunk the next one keeps: offsets and ranges relative to the paragraph, origins
  relative to their supplier's, and every supplier (the Text, owner occurrence and context a
  record names) by a local ordinal. Each evaluation's walk still enters every node, so it builds
  the occurrences and contexts as now and, per paragraph, the small supplier table the ordinals
  index (two entries in almost every paragraph, at most eight in technical-article): no context
  value needs proving, and an edit that changes a style keeps every chunk whose text is the same.
  What the walk skips for a kept paragraph is building its items and mappings (`literal` is 6.8 of
  realization's 8.4 points at 50 pages). The walk tests one body child at a time, at a paragraph
  boundary whose flow state (`pending`, `group`, `leading`, `after_break`) equals the one the chunk
  records; the chunk records the fragments it consumed and its exit state, so the walk steps over
  them. Readers go through accessors that resolve the ordinals and add the bases
  (`litryn_text_display_page_cluster`'s pattern); hyphenation and shaping, which index items
  globally, seek the paragraph first. The story's text stays one buffer, filled from the chunks'
  bytes each evaluation.
- **Scope.** As the maintainer chose (10 November), every reader of the itemization moves to the
  chunks in one change, with no flat copy kept beside them: nothing lands until the whole
  conversion is byte-identical. The evaluated view holds the same chunks (below, built).
- **Ownership.** Chunks shared across evaluations are held by the story's store, not by one
  realization's allocator (the retained composition's teardown order applies). A chunk is never
  made with a counting allocator whose state ends with its maker (realization, document,
  publication), since a view holds it past them and moves with an adopted frame: the store's
  allocator when there is a store, else the publication's caller's, else the document
  evaluation's own argument. The realization charges the chunks its itemization holds to its
  storage cap whichever allocator made them, so limits do not depend on reuse. The document result is destroyed after its capture, so the story's presentation
  retains the itemization's chunk set (each chunk with its Text locators, its entry and exit flow
  state and the budget charges building it made, so a kept chunk charges what building it would)
  for the next evaluation, which receives it with the session's authored lineage.
- **The walk.** A paragraph is decided at its end: the walk enters every node as now (occurrences,
  contexts) but defers the paragraph's fragments; at the boundary it takes the previous chunk when
  the deferred fragments' locators, the entry state and the paragraph's settings are the chunk's,
  and otherwise replays the deferred fragments through the builder in order. Any other flow event
  inside the paragraph (generated text, a marker, a heading, a context that opens a new paragraph
  scope) replays what was deferred first.
- **Stages.** Built (10 November), the first two together: the relative chunks, every reader
  through accessors, and kept chunks. A deferred paragraph takes the previous chunk its logged
  fragments match (`keep` in `text_itemize.c`), the store holding each story's keepable chunks
  (`litryn_text_chunk_set`) for its next evaluation of the same lineage; Text locators come through
  a callback (`litryn_text_locate_fn`), so itemization does not depend on the authored store.
  Under verify the story is evaluated again without them and the itemizations compared
  (`litryn_text_itemization_equal`); a wrong supplier base refuses (negative control). At 50
  pages 434 of 436 paragraphs are kept per typing edit; at 550 pages realization fell from 8.8% to
  2.5% of a typing edit's CPU (the walk still enters every node), peak memory 2.50 to 2.39 GB and
  idle 1.34 to 1.39 GB (the retained chunks, while the evaluated view keeps its own copy). The
  render equals the previous worker's on twelve documents with typing, phrase, split, join,
  delete and restore edits. Shaping reads through the accessors about 6 ms slower at 550 pages.
- **The evaluated view on the chunks** (built 10 November). The view holds the itemization's
  chunks (a reference each), copies only the chunk places and the supplier table, and still checks
  every record as it reads it (charging the records and visits a copy would), finding each chunk's
  bases (least source, occurrence, construction and context) as it goes. Readers go through
  `litryn_evaluated_item_at`/`litryn_evaluated_mapping_at` (component and forward declaration are
  the mapping's occurrence's). Snapshot unit i is chunk i, so the writer takes a unit's bases from
  the view, and `litryn_snapshot_chunks_match` compares two views holding the same chunk by their
  suppliers only (relative to the bases); under verify every pair is compared by value too and a
  disagreement refuses (negative control: a shortcut answering wrongly refuses under verify and
  only loses reuse without it). At 550 pages: chunk matching 3.1% to under 0.8% of a typing
  edit's CPU, the view 6.2% to 3.6% (its record walk and text copy remain), the snapshot's units
  4.4% to 3.6% (writing every context remains), typing 492 to 478 ms, idle memory 1.39 to
  1.32 GB, peak unchanged.
- **Shaping's signing on the kept chunks** (built 10 November). A paragraph's shaping signature
  stays content-exact, in two parts: what its chunk gives (bytes, records relative to it, each
  mapping's supplier ordinal) and what this evaluation adds (where it lies in its chunk, which
  suppliers share a context, each context by value with its decoration, the plan inputs). The
  shaping result holds each keepable paragraph's chunk; a paragraph whose chunk the previous
  result's paragraph at the same place from the front or back held copies the first part instead
  of signing it (a held chunk's address is never another's). Fresh but equal chunks (first open,
  an authored lineage reset, a sizing pass without a store entry) still match, so reuse never
  depends on a chunk having been kept. Before joining, only the run keys `rekey` reads are
  checked. Flow sizing passes take the story's chunk set when the store has one, and under verify
  are evaluated again cold and compared like the story's evaluation. Negative control: dropping
  the contexts' values refuses a font-size edit under verify. Typing at 550 pages 486 to 477 ms;
  cold renders unchanged.
- **Line stages carried by the composition's patch** (protrusion built 10 November). The
  stages after composition examine every line on every keystroke. A line the composition's patch
  kept (`litryn_line_compose_patch`: the front lines in place, the tail moved by its differences)
  has the same records, so a stage built on the patched composition (matched by stamp) takes that
  line's records from its last result, every index moved by the patch's differences and a run's
  key read from this composition (its strings are this evaluation's pool's). Margin protrusion
  does so for lines at the same final advance (`litryn_margin_protrusion_request.previous`); the
  plan store holds the layout's line records between renders (`litryn_paragraph_reuse_lines`,
  opaque to it), and only their own records are read, their borrowed chains being gone. Under
  verify protrusion is built again cold and compared (`litryn_margin_protrusion_equal`; negative
  control: a carried line's optical advance off by one refuses). 1740 of 1744 lines carried per
  typing edit at 50 pages; typing at 550 pages about 18 ms faster. `editor_reuse_oracle` runs
  splits, joins, sentence deletes and restores and a style change under verify. The strike and
  color intervals are not per line but scan every mapping; they now pass over a chunk none of
  whose suppliers' contexts is decorated or colored (closing an open interval when it has text),
  which is almost every paragraph of prose. Together about 7% of a typing edit's CPU at 550
  pages. Next: line geometry and glyph geometry's line placement the same way.
- **The plan search for kept paragraphs** (built 11 November). A paragraph the shaping kept has
  its last inputs and so its last candidate lines (line breaks and hyphenation read nothing
  else): its plan key copies both from the kept entry, and its candidates are collected only when
  its plan is not taken (`litryn_optimizer_candidates`). Their charge is made where collection
  makes it, one unit per opportunity or automatic candidate (`litryn_optimizer_charge_many`
  leaves the budget as single charges would), and counted as admitted when the plan is taken, so
  admission stays cold-equivalent. Stored plans name a line's break source from the paragraph's
  first opportunity or automatic candidate, so restoring and saving need no candidates. Under
  verify every paragraph is collected and keyed afresh, and a copied key that differs refuses
  (negative control). With protrusion and the intervals, a typing edit at 550 pages uses about
  13% less worker CPU than before them. What remains of the search's common build is
  story-wide: the flow engine's measurements are prefix sums of advances across the story, so an
  edit changes every later one; making them per paragraph is where shaping's own storage would
  become per paragraph.
- **Visual targets** find a forwarding authority's content once for each run of mappings under
  it, not once per mapping (it depends on the authority alone): about 4% of a typing edit's worker
  CPU at 550 pages.
- **Page semantics copied for matched pages** (built 11 November). A page's semantic signature
  (`litryn_page_semantics`) decides whether a page the display matched takes its regions and cells
  from the last capture. Its items part (every item and mapping its range reads) is copied from
  the matched page's signature when every item lies in a chunk that page read at the same place
  among its items, the same held chunk at the same distance from the page's start, and each
  supplier's component, forward declaration's state and origin, and each mapping's target, target
  kind, authority and authority kind, moved by one delta per kind (`same_items`). The page's bases
  for the kinds that part set are the matched page's plus those deltas; the paragraph kinds and
  gaps are signed afresh (the last capture keeps no gaps). Under verify every page is signed, and
  one that would have been copied must equal the copy in bytes and bases. Negative controls: an
  expected base off by one refuses under verify; a copied target base off by one breaks the
  inspection reuse it feeds (the source base is not read by it). 48 of 50 pages copied per typing
  edit at 50 pages (23 after an edit that moves pages); about 5% of a typing edit's worker CPU at
  550 pages. The items a page reads are those of its runs: its lines in logical order, a run
  ending where another page's line starts before the next of its own. A page holding footnotes
  reads its text's run and its notes' run (the bodies stand after all the text), not everything
  between them; each run is compared and signed relative to the page's start, so a page whose
  notes moved by another delta than its text is signed again (STATUS Outstanding 9).
- **Item searches** (built 11 November). Finding the item at a logical position searches the
  chunks by their first items, then one chunk's records, from the walk's last answer
  (`litryn_text_item_search`); a binary search over items had searched the chunks again at every
  probe. An edit that moves later pages at 550 pages: 2.58 to 2.28 s.

### Line records by reference (design, 11 November; being built)

An edit that changes a paragraph's line count moves every later line to another place. At 550
pages such an edit (big440, a phrase inserted near the start) takes about 2.3 s: the display
matches 17,306 of its 19,202 lines to lines of the last display by their position-free
signatures, and 54 of 549 pages, yet the captures build every region and cell of the 495 moved
pages from nothing. Of its worker time: serialization 24%, layout 23%, edit capture 21%,
inspection capture 14%, display capture 8%.

Measured (a probe comparing each display-matched line's records with its previous line's): on
that edit and on insertions, splits, joins, deletes and restores in five documents, every such
line's cells and regions equal its previous line's moved by one difference per kind for the
line: target, logical start, navigation group, cluster, line, inline and block position, stop
source position, contributor component, edit target. Word edges never differed. A line that
differs exists: the same edit with a doubled space later in the story (`a.  B`, same display)
leaves one moved line whose stop sources move unevenly. The proof below must refuse it.

The design: a page's records are references to line records, each placed with offsets.

- **The unit.** One immutable chunk per line, reference counted, from the story's records
  allocator, every number in it relative to its line: record indexes to the line's first records,
  positions to the line's origin, logical and source positions and target, component, authority
  and group numbers to the line's smallest. A page keeps one segment in the editing index, the
  inspection and the display, because the packet's kept-page encoding, the browser's decoding and
  the multi-story scene read a page's bases from its one segment; its chunk becomes a list of line
  chunks each placed with offsets. A page the display matched passes its chunk with new bases; a
  page with moved lines lists their previous line chunks with new offsets; only a changed line
  builds a chunk. Packet and SVG bytes are unchanged; changing their formats is a separate
  contract decision.
- **The proof for a moved line** (built 11 November: `litryn_line_moves_create`, computed once
  and read by both captures through `litryn_inspection_reuse.lines`). The display's line match
  (`line_matches`, now kept in its view) proves its display records. Its cells and regions follow
  from the items and mappings over its logical range (with the item ending just before it, which
  a hard line's break coverage reads), their targets, authorities, components, forwards and source
  origins, and its line box: the proof requires the same held itemization chunks at the same
  places with one difference per kind (`same_items`), equal cluster count and logical length, and
  block start, baseline and end moved by one amount. The differences come from that comparison,
  not from page bases. The display names the first previous line of equal signature, which in
  repeated text is another paragraph's line and fails the proof; then the line at the shift a
  single edit gives every later line, and the last proved line's offset, are tried, each of
  byte-equal signature. Lines with gap placements (the last capture keeps none) and persistent
  empty paragraphs are built, as are cells and regions of other kinds than text clusters, source
  breaks, cells and glyph outlines.
- **Word edges** are classified per target from text that may lie outside the line. A moved
  line's cells keep their edges as a matched page's do: classification runs over the segments
  that hold a new cell, and a kept cell whose edge changes there makes its line be built afresh.
  Kept and clean are kept per line (built), and the capture's `words_complete` must come out as a
  cold capture's.
- **Stop sources** (built 11 November) stay out of the editing index, which holds no source
  positions: the capture keeps them in chunks of one line each, positions relative to the line's
  smallest, read through `litryn_native_edit_source_read`, and a page passed from the last capture
  references that capture's line chunks with its bases moved (`sources_kept`; the copy path does
  the same when the records allocator made them). A typing edit at 550 pages places 19,165 of
  19,200 lines' stop sources by reference instead of copying 2.2 million stops. Under verify the
  cold capture's sources are compared; negative control: a placed base off by one refuses.
- **Moved lines' cells and regions** (built 11 November): a proved line's cells and regions are
  the last capture's for its line, copied into its new page chunk with every number moved
  (`pass_line` in the editing capture, `pass_regions` in the inspection), its stop sources' line
  chunk referenced. The snapshot's sixth `pageReuse` count is the lines whose cells passed. On
  the 550-page edit above, 17,305 of 17,306 display-matched lines pass, and the edit falls from
  2.05 to 1.82 s, timed alternately with the build before (edit capture 21% to 11% of it).
  Typing is unchanged (its capture about 4 ms less). The edit's peak is 2.74 GB against 2.15 GB
  for typing; by record sizes about 0.3 GB of that difference is the moved pages' copied display
  records, cells and regions, which line chunks by reference would share. Under verify both
  captures are compared with cold ones; negative controls: skipping the proof refuses the
  doubled-space edit, and a passed region's edit target off by one refuses.
- **Line chunks measured and not kept** (11 November): one editing chunk per line, a page the
  run of its lines' segments, lowered that edit's peak by 16 MB but cost every typing edit 6 to 9
  ms (placing 19,000 segments and touching their chunks per keystroke).
- **Ranges of a page's regions by reference** (built 11 November). A page's inspection chunk
  stays whole; a segment may stand for a range of a chunk's regions
  (`litryn_inspection_segment_range`), placed with bases, position offsets and a contributor
  shift, and carries its range's extent (smallest and largest line, cluster, edit target and
  component), which the proof, the packet's page bases and the passing checks read instead of
  taking a base for a smallest value. Proved moved lines' regions join one pending range while
  they follow it in the same chunk moved by the same differences; a range of fewer than four
  lines covering less than a quarter of its chunk is copied instead, so a few lines do not keep a
  whole chunk. A page may hold several segments; the packet encoder and the multi-story scene
  take each. A typing edit after an edit that moves pages passes those ranges on unread as it
  passes whole chunks. At 550 pages: that edit's capture 334 to 270 ms of CPU (render 2.01 to
  1.92 s), typing after it unchanged, live bytes at its peak 98 MB fewer; after 40 scattered
  edits (30 moving pages) the peak is 144 MB lower and idle 4 MB higher. Its resident peak hardly
  moves: it is set by freed heap the allocator keeps, not by the live peak. Under verify ranges
  are compared with the cold capture; negative control: a range's target base off by one
  refuses.
- **Display pages as pieces** (built 11 November). A page's display chunk is flat or a list of
  pieces (`litryn_text_display_piece`): each piece a range of an older page's flat chunk, moved by
  one difference per page-relative number and by inline and block offsets, or the page's own
  records for lines built afresh. Read through `litryn_text_display_raw_cluster` and `_draw`, a
  piece page's records are exactly what a flat chunk of the page would hold, so the page's bases,
  its sharing by a later display (in constant time, as a flat chunk), the style pass and the
  glyph uses are unchanged. Pack makes a page of pieces when most of its records are moved lines
  whose records lie contiguous in one flat chunk (an older piece page's are read through to its
  flat chunk, so no piece names a piece chunk), each run checked record by record against the
  page's own; at most eight pieces, else the page is built flat. At 550 pages an edit that moves
  later pages makes 495 pages of two pieces each; its live peak is 193 MB lower and the resident
  peak of that edit and the typing after it 255 MB lower (2.67 to 2.41 GB); its time and typing's
  are unchanged. Negative control: a piece's offset off by one after its check changes the
  published bytes.
- **Edits that change the page count** (built 12 November). Such an edit was a full render: the
  story store's shared key held the resolved pages, so a new page dropped every story's last
  result, the final composition matched no page, and serialization took no retained unit, since
  it asked for the same page count. At 550 pages, 40 scattered edits made two such renders of
  4.7 s each, and their live peak (2.5 GB) set the run's resident high-water mark. Now the pages
  and the number of stories are a key of their own: when they change, no story is replayed whole (its key is emptied), but
  each last result stays the one its story's capture takes proven pages and lines from.
  Serialization takes retained units for every page the retention holds one for. A speculative
  composition at the last counts that is not exact implies counts
  (`litryn_native_publication_flow_estimate`: a flow whose story stopped short keeps the
  occurrences it used; an overset one adds the pages its unplaced lines would fill at the rate of
  its placed ones), and the stories are composed once more at those, accepted by the same
  exactness check alone, instead of two capacity passes and a final composition
  (`LITRYN_PUBLICATION_SPECULATION_ESTIMATED`). At 550 pages a page-adding edit takes 4.7 to
  1.0 s (one near the start, moving 490 pages, 4.8 to 2.1 s) and keeps 549 of 550 pages; the 40
  edits' resident high-water mark 3.25 to 3.05 GB; other edits unchanged. Byte-identical with
  the previous build over the probe documents, plainly and under verify;
  `flow_counts_tried_first` covers exact, estimated, and rejected then sized, and
  `editor_reuse_oracle` a page added and removed (pages before the edit matched, verified).
- **Next**: resident memory still climbs across continuous editing (40 scattered edits at 550
  pages: from about 1 to 3.05 GB, back to 1.35 GB when the worker trims after ten idle seconds):
  freed heap the worker keeps between requests by design (`M_TRIM_THRESHOLD`, `M_MMAP_MAX`).
  Measured per request (12 November): 1.06 to 1.13 GB live plus 269 MB of retained units, live
  peaks of 1.55 to 2.1 GB, and the heap about 0.35 GB above the highest live peak. A pool of its
  own for long-lived records could recover at most that, and the story store's allocator is no
  lifetime boundary for one (it also carries each capture's temporaries, 250 MB on a typing
  edit). The ceiling is the live peak of edits that move pages: old and new presentations
  together, plus serialization.

## What a shared value invalidates

A story's retained result is keyed by what it reads, not by the source around it. A
[shared value](QUANTITIES.md#shared-values) is therefore not an input of every story:

| The value is read by | What recomputes |
| --- | --- |
| A frame's geometry, or the geometry of a paginate's generated pages | That thread's story, or that paginate's text: its key holds the resolved lengths |
| A story's own Content | That story: its key holds the values named in its declaration |
| A drawn shape, image or group in a page tree | No story: painting them recomposes no text |
| Nothing | Nothing, including when the declaration is edited or removed |
| A `\style` or `\artwork`, or a `\let` outline (by its whole bytes) | Every story, as editing that declaration would |
| A `\page`'s or paginate's paper size | Every story, as any change to resolved pages does |

Resolved pages (their count and sizes) and the number of stories (a generated page's furniture is
a story of its own) are keyed apart from the rest: a change there replays no story whole, but each
story's last result, found by its id, stays the source of the proven pages and lines its next
capture takes, so an edit that adds a generated page recomposes every story without starting cold.

An image's file is the same kind of input. Its bytes are in no key: a placed image and a figure are
painted from the current inventory, by the path they name, when the scene is assembled, and a
figure's layout is its declared box, so changing the file at a path recomposes no story and
repaints what uses it. A
library's bytes and the set of faces are still inputs of every story: a face's identity is its
position in that set, so changing one changes what every story's glyphs refer to.

Keys hold the resolved value and never its spelling, so `36pt` for `0.5in` retains everything. A
Symbol that shares a value's name counts as reading it, which can only recompute more. Style-level
dependence is deliberately coarse: a story's style chain includes roles chosen by its Content, so a
finer key would have to be proved against evaluation. `litryn.publication_locality` holds each row
against the cold route.
