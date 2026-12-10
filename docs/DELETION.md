# Deletion

[WHITESPACE.md](WHITESPACE.md) owns explicit-space behavior, including ordinary Paragraph whitespace normalization
and source-aware literal input.

Litryn implements logical backward/forward collapsed-caret deletion for the restricted
current editing profile. Source bytes remain authoritative; deletion produces one
owned exact source-edit plan or an explicit unsupported/no-op outcome.

Unicode grapheme selection and structural blank-marker correction are separate
internal routes under one editor action.

## Supported text domains

Unicode deletion is currently admitted for:

- an ordinary Paragraph whose editable body is one direct Text owner, directly in
  root Content;
- one Text leaf in a valid fixed Strong/Emphasis Paragraph, using its complete
  logical projection for Unicode validation and retaining leaf-local source ownership.

Root admission follows ROOT_CONTENT and verifies direct CST ownership and an
unambiguous source selection. Non-rendering configuration is protected independently
of prose; it is never an exterior wrapper or a deletion target. Unsupported nested
targets remain rejected. Interior edits may
fall back to canonical publication when parser evidence cannot establish locality;
this is distinct from planner rejection.

Unsupported formatting ownership, declarations, nested structures, invalid profile
ownership and unproved cross-Paragraph interiors reject rather than being flattened.

## Visual target to source caret

The action layer accepts one current RUN target and resolves it through exact caret
queries. The target, source, syntax, authored result and EditorView must all describe
the same current state.

The starting source caret must be an exact displayed scalar boundary. The command does
not snap to another boundary.

## Grapheme selection

The Unicode backend selects one default extended grapheme cluster in logical content
order.

Selection streams source/authored fragments; it does not flatten Text, build a
segmentation buffer, or construct a dense caret map.

Two independent passes are used:

1. discovery in the original representation;
2. validation of the surviving seam after removing the candidate cluster.

Invalid UTF-8 or a survivor seam that would merge two grapheme clusters rejects the
candidate.

See [UNICODE_DELETION.md](UNICODE_DELETION.md).

## Checked selection deletion

The private `DELETE_SELECTION` range action admits exact Text endpoints within one
supported ordinary Paragraph, including multiple Text owners under canonical fixed
Strong/Emphasis scopes. Backspace and Delete share one operation, independent
of direction. Empty literal replacement remains unsupported. Mapping retains the
common document range; deletion separately proves text-only Paragraph coverage and
validates both grapheme endpoints over the complete logical Paragraph. Partial
selection then validates the surviving Unicode seam before any source plan exists.

The existing same-Text leaf route retains its ownership, shielding and publication
proofs. Cross-scope deletion borrows one current Paragraph projection, shares the
replacement planner's source/atom checks and scope-path mechanics, trims only
consumed envelope edges, closes/reopens retained paths and preserves surviving
ordinary separators with bounded explicit-space edits. One original-coordinate
owned batch returns an exact content-side caret. Populated results can use bounded one-to-one Paragraph publication; no literal
replacement or DELETE evidence is fabricated. Selected HardBreak
coverage retains the existing same-Text admission; the cross-scope route refuses
that unproved shape. Comments and configured/malformed/opaque scopes remain barriers.

A complete visible selection uses the same structural blank-marker planner as
final-grapheme clearing, certified by range validation rather than a fabricated
single-grapheme result. Suppressed source formatting remains outside the selection.
Partial deletion returns POST_TEXT, AFTER_PREVIOUS with a surviving visible prefix
or BEFORE_NEXT with only a suffix. Full clearing returns POST_BLANKLINE at the
command start, BEFORE_NEXT. No second deletion or correction follows that event.

Complete mixed fixed-format Paragraph clearing has a separate operation-specific
endpoint proof. The generic same-Text mapper keeps its original meaning. C resolves
both displayed endpoints in the exact current view/source/result, requires the first
and last visible endpoints of one ordinary Paragraph, then validates the whole
Paragraph Unicode projection. The source stage independently checks the canonical
fixed-scope envelope and finalizes one owned `\blankline` edit. It neither joins
leaf source ranges nor loops partial deletions.

Admitted contents are direct Text and comment-free Strong/Emphasis scopes,
including nesting, explicit spaces, folded ordinary whitespace and HardBreaks.
Comments, configured headers, Style, opaque/recovery material and empty/invisible
fixed scopes remain barriers. Suppressed ordinary exterior source formatting survives;
visible whitespace inside a selected fixed scope is eligible content. No temporary
projection escapes the plan. The optional editing layer retains Unicode authority;
the dependency-free core does not acquire a Unicode dependency.

Collapsed discovery and its existing sole-Text/single-leaf clearing domain are unchanged.
Checked document deletion follows the interval policy below. Opaque/recovery owners,
selected Shift-Enter and arbitrary block deletion remain unsupported. Ordinary selected
Enter uses the separate [ParagraphBreak plan](EDITING_CONTRACT.md#selected-paragraphbreak). A refused current
range stays selected. Supported partial Paragraph deletion shares the finalized
DELETE presentation proof with collapsed deletion. Authentic admission remains
separate: range endpoint validation never fabricates a one-grapheme discovery.
Fixed-format leaf/envelope removal, complete HardBreak removal and partial Text
deletion beside retained breaks use the same proof after final source staging.
Clearing and wider canonical owner
regions retain presentation fallback.

## Checked document deletion

`DELETE_SELECTION` also accepts a normalized checked document range across ordinary
supported Paragraphs and persistent blankline markers in one root Content. Direction
is retained by selection transport and does not change deletion or the post-caret.
Nonempty Text-to-Text replacement uses the [document replacement contract](EDITING_CONTRACT.md#document-text-replacement),
with its own Unicode result seams and post-caret policy.

The shared document-range acquisition finds both body-child slots by identity and
walks exactly their inclusive interval. Every Paragraph obtains its current canonical
projection; every marker requires its real semantic/CST identity. Style,
generic/opaque/configured owners, declarations, comments, malformed recovery and
invisible empty fixed scopes are barriers. Unsupported children cannot be skipped
because they lack a visible run. Whitespace-only separators between proved owners
may be removed; raw blank lines never become selected marker objects.

The result is defined in document order:

- Two surviving outer sides become one Paragraph, preserving the first prefix and
  last suffix and their independent Strong/Emphasis paths. No word separator
  or mark is invented at the join.
- A completely selected first Paragraph contributes no prefix; a completely selected
  last Paragraph contributes no suffix. The other surviving side remains.
- Fully selected middle Paragraphs and markers disappear in the same transaction.
- If no content survives, the consumed interval becomes exactly one canonical
  `\blankline` editing position. Clearing's existing source-envelope rules retain
  suppressed exterior formatting. Already canonical single-marker clearing may be
  a source no-op that still collapses to that marker.
- BEFORE_BLOCK at the first Paragraph selects it completely; AFTER_BLOCK leaves its
  content as the prefix. BEFORE_BLOCK at the last Paragraph leaves its content as the
  suffix; AFTER_BLOCK selects it completely. Thus boundary-only coverage between two
  populated Paragraphs joins them without selecting their text.
- A first marker AFTER_BLOCK and a last marker BEFORE_BLOCK/EMPTY_BLOCK are excluded;
  the other marker edges include the marker. Excluded markers stay distinct outside
  the consumed interval. Marker-only selected intervals collapse to one marker.
  Boundary-only coverage with no removable selected owner/structure, such as between
  two unselected markers or after text immediately before a marker, refuses and
  preserves the complete range.

One owned original-coordinate batch contains the central removal with required scope
closers/openers and any retained-separator shields. Scope paths, complete clearing
extents, generated-command attachment checks and prospective physical-line/inline
join checks are shared with existing planners. It does not run partial deletion or
collapsed joins repeatedly, construct temporary documents, or serialize profile text.
Exterior bytes remain unchanged. For example, `1X\n\nY. item` with X through Y
selected becomes `1. item`; punctuation at a line start has no structural meaning and needs no
escape.
Unproved new block/delimiter syntax refuses before commit.

The action validates exact grapheme endpoints and complete affected Paragraph
Unicode domains. One stateful survivor pass then streams the retained first prefix
and last suffix, omitting selected content and the old Paragraph boundary. Combining,
ZWJ and regional-indicator seams cannot restart grapheme state at that boundary.
There is no flattened document or per-character map. Fully removed Paragraphs need
only their selected-coverage validation, not a survivor pass.

The finalized collapsed target is the surviving prefix end / AFTER_PREVIOUS, otherwise
the surviving suffix start / BEFORE_NEXT, otherwise POST_BLANKLINE / BEFORE_NEXT.
It is mapped through the actual batch, including explicit-space and punctuation
shields. The transient planning measurement records first consumed body slot and
old/new owner counts; these fields do not authorize presentation reuse.

Document deletion currently uses canonical View publication, even for two-to-one
results. Existing one-Paragraph and collapsed-join proofs keep their independent
narrow 1→1 / 1→2 / 2→1 checks and fallback behavior. Old authored/View snapshots stay
immutable; post-commit failures use source-authoritative canonical recovery.

## Source atoms

Displayed units map back to complete source atoms:

- LiteralBytes map to their exact UTF-8 source bytes;
- EscapedPunctuation maps one displayed scalar to the complete source escape;
- HorizontalWhitespace: one ordinary U+0020 mapped to the complete ASCII space/tab run;
  no interior source boundary, ordinary-horizontal survivor classification;
- ExplicitSpace maps one preserved U+0020 to the complete actual command spelling;
- SoftWhitespace maps one displayed U+0020 to the complete LF, CRLF or CR spelling.

A cluster may cross authored fragment boundaries. Source edits never split an escape,
CRLF sequence or encoded scalar.

## Representability and shielding

After Unicode selection, the authored planner verifies that deleting the selected
source range leaves a supported exact source representation.

It may shield newly exposed punctuation where the current grammar requires it.
Invalid final whitespace/trivia or grammar-boundary outcomes reject.

## Post-caret

The planner finalizes the new source caret before publishing the plan:

- retained prefix: `AFTER_PREVIOUS`;
- no prefix with surviving suffix: `BEFORE_NEXT`;
- ordinary final-grapheme clearing: POST_BLANKLINE with `BEFORE_NEXT` at the new command start.

The host relocates this exact source caret after derived publication. There is no
neighbor snapping or visual-index reuse.

## Edge no-ops

After complete-domain Unicode discovery establishes outward EDGE, supported plain
and fixed-format Paragraphs share one structural decision. An attempted adjacent-marker
correction remains authoritative, including refusal. Otherwise a proved outer root Content
edge produces the existing owned zero-edit NOOP plan, preserving the exact current caret
and affinity. It creates no source transaction, DELETE evidence or derived publication.

Body placement uses the current root Content's first/last child identity and exterior
source-trivia predicate, independently of Paragraph Text topology. The formatted route
queries these facts without acquiring another projection. A local Text-leaf edge inside
a Paragraph is not a body edge; the paired-boundary/grapheme-owner policy is unchanged.

Structural boundaries are not silently treated as document edges.

An outward no-op requires the actual first/last root child and whitespace-only
trivia to the source boundary. Configuration and unsupported owners are structural
boundaries, even when absent from the editable run list. They are not skipped or
deleted to create an apparent document edge. Supported neighboring paragraphs use
the join policy below. Blank-marker correction can preserve adjacent configuration
and its source trivia while returning a writable gap; a join across configuration
refuses. Final-grapheme clearing retains its own source and Unicode checks.

## Populated Paragraph joins

Authentic outward EDGE can join two immediate ordinary Paragraph siblings in the
same eligible body. The shared source join coordinator verifies CST separator
ownership and indexed body adjacency. Both Paragraphs must have supported plain or
canonical fixed-format content. Markers retain their independent one-marker
correction; unsupported/comment/declaration owners are never skipped.

The visual join removes the proved separator and suppressed exterior whitespace
fragments, retaining scope delimiters, explicit spaces and forced breaks. It inserts
no word separator and transfers no marks between surviving content. The source-level
join API retains its existing explicit separator policy. The optional editing layer
streams both complete projections through one stateful Unicode context, omitting
only the synthetic Paragraph boundary. A seam that ceases to be a grapheme boundary
refuses, as do invalid suffix bytes and unproved prospective source joins.

Removing the separator from `1\n\n. item` yields `1. item`, one ordinary Paragraph. Unicode
seam validation does not replace the grammar proof. Raw delimiter/comment joins use current CST literal
ownership, so complete escaped punctuation is not mistaken for a delimiter.
The scan borrows current source spans and uses bounded stack state, with no Text copy,
projection acquisition or allocation. Its inspected bytes count as source-context work.

A `\block` or `\format` body's paragraphs, and a fixed wrapper's (`\strong`, `\emph`, `\strike`)
whose body holds a blank line, as Enter inside it leaves it, are transparent flow in the root
Paragraph holding it (Text and ParagraphSeparator children of one Content, or of the wrapper), so
the joins above, between Paragraph siblings, do not reach them. Their own planners serve them,
down through nested scopes to the flow holding the ends. `litryn_authored_flow_delete_plan` serves
a range from one such paragraph into another, deleted or typed over (the paragraphs become one
holding the typed text, the caret after it, as across root paragraphs), whole paragraphs among
others, and all of one Text's text in a wrapper holding a break (deleting `b` from `\strong{a\n\nb}c` leaves
`\strong{a\n\n}c`: that paragraph goes on outside the wrapper, which one paragraph's format range
cannot plan). Collapsed Backspace at a paragraph's start and Delete at its end
(`litryn_authored_flow_join_plan`) join it to the neighbouring paragraph across one separator, or
remove an empty paragraph's marker there, and Backspace or Delete on that marker removes it with
its blank line (`litryn_authored_flow_blank_plan`). A `\block`'s braces are paragraph edges; a
`\format` family scope or fixed wrapper is inline, its paragraph going on outside it, so edges,
kept neighbours and whole paragraphs are read past its braces. A join therefore also reaches a
separator first or last in a wrapper's body (`a\strong{\n\nb}` joins to `a\strong{b}`) or last
or first in a wrapper just before or after the caret's Text (`\strong{a\n\n}b` to
`\strong{a}b`); it removes the separator and the whitespace beside it in its own flow and keeps
every brace. Every child between the ends must be clean Text or a separator, so structure,
nested wrappers and other markers between refuse; the ends cut at fragment or scalar boundaries.
The deletion is the written bytes: it inserts no separator or word space, and refuses where both
kept sides would be ordinary spaces, where an ordinary space would be left at a paragraph's edge
(for a join, where a space hidden at either paragraph's edge would show), where `-` would meet `-`,
or where an inline scope would be left no text (emptying a format refuses, as in one paragraph).
Typed text follows the typing rules: a space typed after `-` or text typed before `{` refuses. The
Unicode seams are proved by the live session in the displayed text
([UNICODE_DELETION](UNICODE_DELETION.md#displayed-seams)): a non-ASCII scalar joins as written, a
combining mark that would join the letter before refuses. Whole paragraphs leave one persistent
`\blankline{}`, as in root text; a `\format`'s body is a Content, so its marker takes a caret
there and is typed into, broken with Enter and removed as a block's is (a separator beside it in
that flow is the paragraph break already present). Among a fixed wrapper's own children the
marker would take no caret: a whole paragraph there refuses. The caret stays at the deletion: after the kept text before it
(inside the wrapper where that text is), else before the text after it, past the braces between.

Text in a heading, a list item, a caption or a table's cell is deleted in place by the range
planners, through the windowed profile's text containers. A deletion that would leave one of them
with no text (`litryn_authored_container_delete_plan`) is refused, with the refusal notice: an
empty bare cell is a generated, read-only no-break space, and an empty item, heading or caption
keeps no caret; a written `\cell(…){…}` is emptied to `{}` instead.

One owned batch maps the left surviving content end through the finalized edits and
returns AFTER_PREVIOUS, including
its content-side representation inside fixed formatting. No intermediate caret or
source action occurs. Two-to-one publication uses its independent bounded Paragraph proof and no DELETE
certificate. Checked document deletion reuses these source and Unicode policies;
general structural joining remains unsupported.

## Plan ownership and failures

Deletion plans follow the common authored-edit contract:

- exact SourceId/revision/length association;
- owned inserted payload;
- detached lifetime from syntax/authored/view inputs;
- same-revision source compaction compatibility;
- wrong-object rejection;
- stale/replayed revision rejection;
- allocation/failure atomicity.

Post-source failures in lexer/parser/authored/view publication use the host's
source-authoritative canonical recovery path.

## Presentation publication

Eligible ordinary partial deletion, collapsed or selected, uses one finalized
DELETE proof and independent canonical one-owner correspondence. The actual source
transaction may shrink, stay equal or grow through survivor shielding. Fixed
Strong/Emphasis and HardBreak content do not require separate certificates.
A supported break-only survivor is populated. Marker transitions, unsupported
profiles and wider canonical regions retain canonical fallback. See
[EDITOR_VIEW_INCREMENTAL.md](EDITOR_VIEW_INCREMENTAL.md#deletion-publication).

## Validation

Tests cover:

- ASCII and multilingual grapheme clusters;
- combining marks, emoji/ZWJ and Indic sequences;
- escapes and SoftWhitespace;
- invalid UTF-8;
- fragmented source and compaction;
- exact source patches and post-carets;
- forward/backward symmetry and edge no-ops;
- structural correction/refusal matrices;
- wrong/stale associations and detached lifetime;
- allocation sweeps and pre/post-commit recovery;
- equality against independent full frontend/view reconstruction.

Current performance/regression gates are in
[VALIDATION.md](VALIDATION.md).

Suppressed ordinary horizontal Paragraph-edge source is not a visual deletion
target. Exact content-side carets, whole-domain validation and bounded survivor
shielding follow [WHITESPACE.md](WHITESPACE.md); explicit spaces remain atomic
editable content. Backward marker correction can finalize at the predecessor's
visible end without deleting its hidden trailing formatting bytes.

## Gap and blank-marker directional correction

The [route table](WHITESPACE.md#directional-correction-at-gaps-and-blank-markers) defines
selection-only retreat/advance, one-marker removal and directional outer-gap no-op. Both surviving
sides require direct canonical adjacency and complete eligible Paragraph domains.
Ordinary sole-Text and valid fixed Strong/Emphasis neighbors share the same
local separator cleanup and content-side endpoint policy. The
source stage reuses body, neighbor and separator checks; the editing adapter invokes
existing outward Unicode discovery for each relied-on Text before publishing a plan.
There is no fabricated deletion cluster or survivor stream. Changed operations use
canonical presentation fallback. Ordinary Unicode deletion retains its separate contract.

Correction also admits [ordinary Text-edge marker removal](WHITESPACE.md#marker-removal-from-populated-text-edges).
Authentic outward discovery must report EDGE at the complete visible Text boundary
before adjacent-marker lookup. Delete from Text end retains that end; Backspace from
Text start retains that start. The shared stage proves the initiating owner is the
immediate surviving sibling and maps its source position through the finalized edit.
It never redirects a selected grapheme, performs a second deletion, or joins populated
Paragraphs.
The selected direction changes the marker candidate and preferred post-location,
while both directions share structural staging, separator planning and full
outward Unicode validation of both surviving Text domains.

## Forced-break deletion

HardBreak contributes one U+000A to the existing pinned Unicode stream, with its
complete same-Text line-edge whitespace coverage. Original, range and survivor
passes share this representation; no second segmenter is used. Deleting the break
in `a\newline{}b` removes [1,11), returns 1/AFTER_PREVIOUS and yields `ab`.
A grapheme-merging survivor seam still refuses. Complete break-only clearing uses
POST_BLANKLINE. Partial deletion beside retained same-Text horizontal break formatting
is admitted in ordinary sole-Text Paragraphs. The formatting remains unchanged and
hidden; surviving breaks prevent whole-Paragraph clearing. The source planner proves
the resulting coverage and exact caret, including the shared boundary between two
breaks after their intervening text is removed. Retained physical-newline partial seams,
comment-bearing removals and cross-owner coverage refuse before source mutation.
This does not relax grapheme endpoint or survivor-seam validation.

## Deletion inside fixed inline formatting

Ordinary Paragraphs containing valid Strong/Emphasis admit collapsed and
checked-range deletion inside one Text leaf. Complete projected Paragraph Unicode
validation precedes single-owner admission and survivor checking; wrapper boundaries
are not automatically grapheme boundaries. Both exact source representatives of a
transparent logical boundary target the same adjacent grapheme. Its actual Text
owner is resolved in the acquired projection, independently of the initiating caret's
Text. Cross-owner graphemes still refuse; partial range endpoints are unchanged.
Empty canonical, comment-free envelopes can be removed while siblings survive. An entirely emptied single-leaf Paragraph
clears to `\blankline` rather than disappearing. Exact source and content-side
caret rules, along with retained trivia/seam refusals, are in the
[owning contract](EDITING_CONTRACT.md#fixed-format-paragraph-leaf-editing).
Collapsed mutation still requires one complete grapheme owner. Selected cross-owner
deletion uses the separate Paragraph range proof above; Paragraph joins have a separate
structural contract.
