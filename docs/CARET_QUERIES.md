# Caret queries and relocation

[WHITESPACE.md](WHITESPACE.md) owns explicit-space behavior, including ordinary Paragraph whitespace normalization
and source-aware literal input.

Litryn exposes three private mapping mechanisms over one immutable EditorView:

1. **streaming one-result queries** for production hit testing and relocation;
2. **dense one-run maps** for complete enumeration, detached lifetime, and the
   independent correctness oracle; and
3. **selection endpoints/ranges** that preserve an authoritative source affinity.

These mechanisms own neither source authority nor geometry. All coordinates are
revision-local.

## Visual targets

A visual target is one of:

- `LITRYN_EDITOR_VISUAL_RUN` with a run index and display UTF-8 byte offset; or
- `LITRYN_EDITOR_VISUAL_EMPTY_BLOCK` with a block index and display offset zero;
- `LITRYN_EDITOR_VISUAL_PARAGRAPH_START`, the existing insertion-only vacancy; or
- `LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY`, a selection-only block index with offset
  zero before the owner or one after it. This is never a collapsed edit target.

Targets are meaningful only for the current EditorView/source association. They are
not anchors and must not be carried across revisions without exact relocation.

## Streaming queries

`litryn_editor_caret_query_display()` maps one display byte offset in one run to a
source-linked candidate.

`litryn_editor_caret_query_source()` tests one exact source caret against one run and
returns the corresponding display candidate when it is representable there.

The queries:

- allocate no retained storage;
- do not promise scalar rank or total stop count;
- validate the complete LiteralBytes run before accepting a display boundary;
- preserve source identity/revision/length and affinity checks;
- return `NO_EXACT_BOUNDARY` for a valid coordinate that is not a stop;
- return `NONINTERACTIVE` for unsupported run content;
- leave all outputs unchanged on operational failure.

Inside a run, invalid UTF-8 is reported before an apparent boundary/affinity match.
A source coordinate outside the candidate run is an exact miss and does not require
decoding that run.

Temporary memory is constant-sized decoder/query state. Literal byte work remains
proportional to the selected run when its validity has not already been established
by a stronger current proof.

## Dense maps

`litryn_editor_caret_map_create()` constructs every source/display stop for exactly
one run. The map owns its stops, may outlive the source/frontend/view objects, and
retains the SourceId/revision metadata needed for later validation.

Dense maps remain useful when a caller genuinely needs:

- complete stop enumeration;
- scalar ordinals;
- detached inspection; or
- an independent oracle for streaming-query equivalence.

Production one-result action resolution and reverse relocation do not build dense
maps.

## Empty blocks

A blankline marker has no fabricated zero-length Text run.
`litryn_editor_caret_empty_block()` queries its dedicated profile-derived insertion
caret. Nonempty blocks, unsupported blocks, and blocks without an insertion origin
return an unsupported disposition rather than inventing a text position.

Recovery items are a separate read-only inspection namespace, not runs or empty
targets. Source ranges and diagnostic locations must not become synthetic-label
carets. The containing unsupported block remains noninteractive; inspection must
not snap to an independently editable neighbor.

An empty-block caret being representable does not itself prove that a requested edit
is supported; editor-action routing still performs the authored ownership/profile
checks.

## Reverse relocation

`litryn_editor_caret_locate_source()` relocates one exact current source caret into a
newly built/published EditorView.

The search:

1. validates current view/source association;
2. probes ordered block/run source summaries to narrow candidates;
3. runs an exact streaming source query only on plausible runs;
4. returns one exact visual target or `NOT_FOUND`.

It does not snap to neighboring carets, retry a different affinity, return geometry,
or create a persistent anchor.

Persistent EditorView storage keeps the candidate search sublinear in block count;
selected-run decoding may still be proportional to that run's bytes.

After adjacent empty-Paragraph removal, the only post-caret is the planner's finalized
predecessor Text end with AFTER_PREVIOUS affinity. This is an absolute source coordinate certified in root Content, outside any
configuration header. The removed insertion target is
not a current target. Clearing may already have removed a run and shifted suffix run
indexes; callers reacquire targets after each publication and reverse relocation
uses current source summaries. No historical run/block ordinal participates.

## Affinity-preserving selection mapping

A canonical collapsed stop chooses one source affinity for a visual position. Its
contract is unchanged: an interior literal stop chooses AFTER_PREVIOUS, and a
collapsed source query for BEFORE_NEXT there remains an exact miss.

`litryn_editor_selection_locate_endpoint()` explicitly maps a source-selection
endpoint. A complete validated LiteralBytes run supports both requested affinities
at each strictly interior encoded-scalar boundary: actual preceding and following
literal content exist there. The query preserves the requested source position and
affinity without querying another affinity and relabelling its answer. At a run edge,
only BEFORE_NEXT at the start and AFTER_PREVIOUS at the end have the required side.
EscapedPunctuation, HorizontalWhitespace, SoftWhitespace, ExplicitSpace and HardBreak retain those two atomic edge roles; their
source interiors, including CRLF interiors, never acquire endpoints. Delimiters,
headers, comments, opaque/recovery material and gaps are not nearest-run targets.
Whole relied-on literal validity precedes boundary/affinity acceptance, including
invalid/incomplete UTF-8 after an apparently valid candidate.

An endpoint carries its exact source caret and visual target together with source,
result and view identity tokens and source length. The live matching objects and
SourceId/revision/length are required for mapping/reuse. View construction records
the source object; persistent preparation preserves that token and publication
records its current source. Equal bytes and revision metadata in another source
cannot establish this association. Tokens own nothing and are not persistent anchors.
Construction-time syntax is not borrowed. Same-revision compaction preserves mappings;
new revisions require fresh lookup. Existing collapsed query association is unchanged.

`litryn_editor_selection_map_range()` returns an all-or-nothing pair of exact
current document endpoints in normalized source/display order. Different Text
owners, Paragraphs, blank markers and unsupported intervening owners do not make
otherwise supported endpoints unmappable. Source-mappable Style endpoints may also form a range, while formatting and
replacement in that container remain unsupported. The enclosed source interval is
not an editable envelope. Host state stores this one range plus anchor/focus direction;
complete-Paragraph clearing is a command refinement, not another selection kind.

Structural endpoints retain before/after-block or empty-marker roles alongside
source coordinates. The block query validates the current view/result/source and
whole owner origin. Block ordinals and run ordinals remain distinct. Ordering uses
current block order and within-block roles, not just byte length: before a marker
and its empty position share a source byte but have distinct document coverage.
After one compact marker and before the next also share a byte, with
AFTER_PREVIOUS/BEFORE_NEXT affinities. The owned finalizer validates these roles
before accepting a zero-byte range; separator spelling does not decide whether
boundary-only formatting is a no-op.
Before/after-block source coordinates bracket the actual owner (including its owned
terminal newline); they never authorize editing adjacent configuration. They grant no source
envelope editing permission. Empty markers have their real empty position, no Text.
An empty Content body has no block range endpoints; its vacancy remains insertion-only. Empty
source has no story and no caret ([AUTHORING](AUTHORING.md#the-root)).

Exact post-selection roles travel with the owned formatting plan. Relocation uses
indexed origin lookup for structural endpoints and existing source queries for Text;
it neither searches selected strings nor tries neighboring affinities. Unsupported
owners can be bracketed by block endpoints but remain barriers to commands. A range
from after one Paragraph to before the next contains a document boundary and no
text; formatting is a no-op after validating its covered ownership/trivia. Redundant
raw source newlines create no additional endpoints. Left/Right collapse resolves
the selected endpoint's existing legal block-edge caret through C, without a gap
stop, source edit or preliminary selection publication.

`litryn_editor_selection_same_text()` explicitly refines a current mapped range
for commands that require contiguous supported fragments of one Text. It checks
same owner/block, consecutive fragment indexes, contiguous origins and complete
intervening literal validity. Deletion obtains this refinement before its restricted
planner. Replacement independently proves text-only coverage within one supported
ordinary Paragraph, including comment-free fixed scopes. Complete clearing separately
proves its Paragraph endpoints and removable envelope. Mapping establishes no
Unicode or mutation permission.

Unsupported start/end/shape outcomes publish disposition, reason and work only;
the caller's range output and authoritative input selection remain intact. Invalid
associations, stale revisions, checked bounds/overflow and operational failures are
errors and leave all outputs unchanged. Production mapping uses ordered source
summaries and constant decoding state, allocates nothing and builds no dense maps.
Endpoint queries validate their complete relied-on runs; the extent walk does not
revalidate those runs. Two endpoints within one literal may each validate it. Work
is linear in participating fragments and their full literal bytes, plus endpoint
search paths. `extent` measurements report the intervening work separately.

`litryn_editor_selection_resolve_display()` is the bounded inverse transport for
two normalized displayed endpoints, each with its own current run and local UTF-8
offset. Start requests BEFORE_NEXT; end requests AFTER_PREVIOUS. A boundary supplied
as the other adjoining run edge can transfer only across a proven same-Text,
consecutive-fragment, identical source boundary, to its justified source side.
This preserves the authoritative source position; it is neither snapping nor a
collapsed-affinity retry. Atomic and encoded-scalar interiors remain exact misses.
Both endpoints validate before publication. A Paragraph-edge endpoint can use its
actual content-side affinity even when its slice in that Paragraph is empty; it
does not move into the adjacent Paragraph. Restricted extent work is measured
separately when a command requests its refinement.

For `a\space\space{}b` (18 source bytes), display is `a  b`. Selecting both
spaces maps to source `[1,17)`; selecting the second maps to `[9,17)`. Their normalized
source affinities are BEFORE_NEXT and AFTER_PREVIOUS. Current visual representations
are respectively runs 1@0 to 2@1 and run 2@0 to 2@1. Source byte interiors 2–8 and
10–16 are not endpoints. The independent endpoint enumeration and range witnesses
cover flat/persistent views, fragmented source, compaction, scalar/atom interiors,
invalid UTF-8 suffixes and interrupted ownership/correspondence.

## Atomic fragments

Caret stops preserve the authored fragment's atomic source semantics:

- LiteralBytes: scalar boundaries in the literal source bytes;
- HorizontalWhitespace: one ordinary U+0020 mapped to the complete ASCII space/tab run;
  no interior source boundary, ordinary-horizontal survivor classification;
- ExplicitSpace: two stops bracketing the complete command, displaying one U+0020;
- HardBreak: two stops around one logical LF, with the exact command origin and
  the derived line-edge coverage described below;
- EscapedPunctuation: two stops around the complete source escape;
- SoftWhitespace: display space boundaries bracket the complete LF, CRLF, or CR
  source spelling;
- unsupported fragments: no guessed interactive stops.

No caret may land inside an escape, inside CRLF, or inside one encoded scalar.

## Measurements and regression gates

Production query measurements report literal passes/bytes, source spans, candidates
and allocation counts. Production relocation keeps dense-map counters at zero.

Current performance and scaling expectations are summarized in
[VALIDATION.md](VALIDATION.md).

Correctness tests compare streaming display/source queries against dense-map results
across ordinary text, Unicode, escapes, soft newlines, invalid UTF-8, fragmented
source, compaction, empty blocks, stale associations, and large runs.

## Suppressed Paragraph whitespace

Runs retain whole authored fragment origins plus profile suppression extents. Wholly
suppressed fragments have no visual run. A clipped literal exposes its content-side
start/end only: `   test` starts at source 3/BEFORE_NEXT; `test   ` ends at source
4/AFTER_PREVIOUS. Hidden source positions are exact misses, with unchanged outputs.
Dense references and allocation-free queries validate the complete literal, then
emit only visible boundaries. Same-Text range endpoints obey the same clipping;
adjoining-run transfer still requires the identical source boundary.

A surviving ordinary suffix can span consecutive source-backed whitespace fragments
of the same Text. Private profile/view facts retain its extra source extent and
hidden-fragment count, without changing the supplier origin. The final displayed
boundary maps to the sequence end; all intermediate positions are exact misses.
For `Hello   \n    world`, display separator [5,6) maps to source [5,13).
Range continuity includes every hidden participating fragment and any suppressed
prefix of the following literal. Complete contributing literal UTF-8 is validated.
Queries remain allocation-free; ordinary-fragment visits and repeated persistent
record-directory/page work are reported separately. Formatting-side positions retain
ownership rather than extending these same-Text extents through wrappers.

## Source-authored blank Paragraphs

A BLANKLINE empty block has one BEFORE_NEXT target at the real command start,
with its marker kind and whole origin retained in the block. No command interior
or end is another stop. Literal input replaces the marker; Enter preserves it and selects a following
paragraph-start gap. After literal publication the retired empty target is replaced
by exact relocation of the planner's ordinary Text caret.

## Vacant paragraph-start targets

The private `VISUAL_PARAGRAPH_START` role is separate from RUN and EMPTY_BLOCK.
Its engine-issued boundary token identifies the canonical end of a proved current
BlockFlow gap. It has no run-local offsets or Text handle. The authored gap query
validates the current root Content, immediate owners, exact source trivia and one
insertion boundary. Host/source/result/view/publication association remains exact.
Tagged finalized post-locations select this role explicitly; ordinary reverse Text
lookup never snaps to a gap. Fresh-load discovery is source-derived and selection
may be adopted without a source transaction. See [WHITESPACE.md](WHITESPACE.md#ordinary-enter-and-paragraph-start-gaps).

Directional correction finalizes one explicit Text, blank-marker or paragraph-start
post-role. Text ends use AFTER_PREVIOUS before suppressed trailing source; Text starts
use BEFORE_NEXT after suppressed leading source. Marker relocation additionally
requires the current empty block's BLANKLINE kind. Gap relocation revalidates current
canonical gap identity. A source-no-op retreat/advance may replace a selected gap with Text
without rebuilding or advancing publication; no historical run index is reused.

Final-grapheme clearing retires its Text/run target and finalizes POST_BLANKLINE at
the actual new command start, BEFORE_NEXT. It cannot fall through into marker removal
in the same event. Collapsed editing additionally checks the view's recorded source
object identity, matching the existing range endpoint rule; read-only source-entry
comparisons retain their current contract. Same-object compaction remains valid.

Adjacent-marker removal initiated at an ordinary Text edge finalizes POST_TEXT for
that same originating Paragraph. End/Delete uses AFTER_PREVIOUS; start/Backspace uses
BEFORE_NEXT. The source finalizer maps the retained content-side position through
marker removal and necessary separator insertion. Exact current-source relocation
reacquires the Text; old run indexes, marker lengths and neighbor snapping are never
used to compute the returned location.

## Selection deletion admission

Common document mapping does not grant mutation permission. DELETE_SELECTION
refines the checked range to a supported Paragraph or proved document-owner interval. Same-Text leaf
operations keep their existing continuity/source proof; cross-scope deletion validates
all affected fixed-format ownership and both grapheme endpoints in the complete
Paragraph projection, then checks survivors. Complete visible clearing retains its
independent structural endpoint/envelope proof. Document deletion proves every selected
Paragraph/marker and preserves structural endpoint roles; it never narrows those
roles to Text. Partial deletion returns the exact
finalized collapsed Text caret; complete clearing returns POST_BLANKLINE. No endpoint
snapping or affinity retry occurs.

## Forced-break boundaries

HardBreak has two logical endpoints and no command-interior stops. Derived prefix
and suffix facts cover consecutive same-Text hidden line formatting; all relied-on
literals still receive complete UTF-8 validation. Range continuity includes each
hidden fragment exactly once. Between repeated breaks the preceding break owns
intervening formatting. True Paragraph exterior formatting is excluded; transparent
wrapper boundaries retain existing source-side affinity rather than crossing owners.
See [the exact examples](WHITESPACE.md#forced-inline-line-breaks). Dense references,
streaming one-result queries and persistent lookup use the same coverage contract.

For admitted partial edits beside retained horizontal forced-line formatting, the
source planner finalizes the resulting coverage boundary before publication. Removing
a line's last text can put the caret at a retained break's command start/end rather
than the removed text's old source offset. Current-view relocation resolves exactly
that position and affinity; it does not retry another side or snap through hidden
formatting. Source-identical literal replacement uses the same exact post-selection
without rebuilding the view.

## Ordinary document navigation

Native document navigation is selection-only. It validates the
current source object, SourceId/revision/length, syntax/authored/view and publication;
it never creates an edit plan, reconstructs derived state or advances publication.
Errors leave selection and output sentinels intact. FOUND, document EDGE and
UNSUPPORTED barrier are distinct outcomes.

Left/Right stream the affected canonical ordinary Paragraph projection through the
same pinned Unicode scalar/atom decoder and stateful grapheme backend as deletion.
Segmentation crosses valid Strong/Emphasis boundaries. Navigation does not
inherit deletion's same-leaf mutation permission or survivor-seam test. Complete
relied-on literal validity is checked, including hidden bytes and the suffix.
No dense map, flattened Paragraph or per-character allocation is built. A request
at a scalar boundary inside a grapheme refuses; it does not snap a source query.

One logical boundary can have two source representatives around formatting syntax.
Right lands AFTER_PREVIOUS on the content just traversed; Left lands BEFORE_NEXT
on the content it just traversed. True content starts/ends retain their only supported
side. For `a\strong{b}c`, rightward source positions are `0,1,10,12`, and leftward
positions are `12,11,9,0`. Thus rightward landing at 1 inserts outside Strong, at 10
inside Strong; leftward landing at 11 inserts outside and at 9 inside. Delimiters
are not extra stops. Opposite directions restore logical boundaries, not necessarily
the same source representation.

At Paragraph edges, candidate view neighbors must be consecutive actual root Content
children with supported intervening source trivia. Unknown/recovery/opaque owners,
Style, unproved shapes and comments are barriers. A real blankline contributes one
empty-block target. Inactive source gaps are skipped; an already selected gap may
be left for its immediate supported neighbor without changing source. No vacancy
is selected merely by traversing a Paragraph boundary.

Horizontal navigation collapses a valid checked range to its normalized start/end
without another grapheme step. Both endpoints retain the existing range association;
a nongrapheme candidate refuses. Arbitrary geometric snapping,
full bidi visual ordering and modified/word-navigation commands are not implemented.

Reverse endpoint lookup retains the requested affinity. Restoring its overlay does
not reselect through the canonical pointer mapper and thereby discard that affinity.

See [INPUT_TRANSPORT.md](INPUT_TRANSPORT.md#gestures-and-commitment).
