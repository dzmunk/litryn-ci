# Authored source editing contracts

[WHITESPACE.md](WHITESPACE.md) owns explicit-space behavior, including ordinary Paragraph whitespace normalization
and source-aware literal input.

Multiline headers retain the existing semantic edit routes. Removable fixed-format envelopes use actual delimiter origins rather than
canonical spelling lengths. Newly generated wrappers can use canonical headers;
unrelated authored headers remain unchanged. Comment-bearing header removal or
marker/atom replacement refuses before mutation. Literal name seams after bare
atoms gain an empty `{}` when needed. Typed punctuation stays readable:
only `\`, `{`, `}` and a `-` that would extend a preceding bare `-` into a dash run
are escaped.
Generated-command lookahead inspects the byte directly after the command and refuses
capture of retained sibling Content or a literal group. Any retained gap stops
attachment.

Ordinary invocations can attach further Content after a completed group. The shared
prospective command-join proof checks retained completed calls and the right join
of generated closing wrappers against the entire edit batch. An exposed `{` or
literal opener directly at a command's end refuses as UNSUPPORTED_STRUCTURED_BOUNDARY
unless an existing source-preserving route proves the operation. An empty `{}` is that
command's one body, so a later `{` is no input (in text, a bare group: `BARE_GROUP`). For example, Strong ON for `A{B}` refuses while `A {B}`
yields `\strong{A} {B}`; deleting the sole Text `X` in `\strong{A}X{B}` already
refuses under the empty-Text contract, and variants with a surviving gap stay
independent. Ordinary one-group edits
remain supported. Unknown invocation interiors retain their existing unsupported
visual profile; intentional source edits can change their attachment topology.
No compact publication certificate describes a shielded or refused edit shape.

Presentation flow can cross logical Paragraphs. Clean interior Enter retains the
source wrapper (`\strong{AB}` becomes `\strong{A\n\nB}` with actual newlines),
with the same rule for Emphasis and admitted Style. Local Text insertion
and partial deletion select the complete logical Paragraph stream by their real
source-linked Text. Unicode scanning does not bridge a ParagraphSeparator.
Clearing a partial logical Paragraph cannot authorize deletion of a wrapper that
also owns another; unproved structural clearing refuses before mutation. Inside such a wrapper
Backspace and Delete edit as in unwrapped text: a character or space of either paragraph goes
alone (the wrapper's last character in one paragraph too, `\strong{A\n\n}`), Backspace at the
later paragraph's start or Delete at the earlier one's end removes the separator again, and a
selection across it deletes as written, the wrapper kept; emptying the wrapper refuses
([DELETION](DELETION.md#populated-paragraph-joins)). Style
properties and hidden comments remain protected. Selected-range transformations
retain their separately proved scope splitting, rather than normalizing source.

## Current syntax and command contract

[GRAMMAR.md](GRAMMAR.md) defines the one active language;
[FRONTEND.md](FRONTEND.md) records frontend implementation details.
The executable source/footprint witnesses are in
[test_editing.c](../tests/test_editing.c), [test_editor_queries.c](../tests/test_editor_queries.c),
[test_editor_action.c](../tests/test_editor_action.c), and
[test_editor_session.c](../tests/test_editor_session.c).

Literal visual insertion shields the complete supplied payload. Typing visible
`\format{hello}` inserts literal escaped source, not a command. Commands may begin
intraword: `pre\style(font-weight: 700){fix}es`. Existing neutral wrappers remain valid;
no wrapper is needed just to make a following command eligible. `@` and square
brackets are prose. Literal syntax-bearing punctuation encoding and comment-boundary
shielding are planner-owned. A star
has no formatting-specific boundary rule. This does not create a general formatting UI.

A Binding owns a name and independently classified Value. Quantity/Lua values
remain computed even inside aggregates. Boolean presentation properties require
supported literal values. Lua stays opaque and unexecuted.

## Authority and scope

Persistent source bytes are authoritative. Visual editing selects an authored
owner, proves a source mapping and prepares an owned source transaction; it never
reserializes the authored document. Unsupported structure is an explicit outcome,
not permission to delete syntax, invent an inverse, flatten content, or guess a
selection. Generated content has only the forwarded route below.

Current private planners cover restricted literal replacement, ordinary nonempty
Paragraph split/join, restricted inline-wrapper formatting, source-authored blankline expansion and ordinary ParagraphBreak dispatch. The action adapter exposes collapsed insertion, ParagraphBreak and Unicode deletion,
plus checked range formatting, literal replacement, deletion and ParagraphBreak. Availability
of a source planner does not imply browser routing or general selection support.
The exact owner/profile predicates are in [EDITING_PROFILES.md](EDITING_PROFILES.md)
and [DELETION.md](DELETION.md). Document selections can cross owners and Paragraphs; each command refines its own
interior domain. These planners do not themselves own clipboard, undo, IME or shaping, and arbitrary owner mutation is refused.

The paragraph-position planner validates payload pointer/length consistency before
UTF-8 decoding: NULL with nonzero length is INVALID_ARGUMENT with all outputs
unchanged. This also applies to its direct gap-action route. NULL/zero is a
well-formed empty payload, unsupported for literal input at a gap or marker.
Enter requires the same pointer/length consistency but otherwise ignores payload
contents; existing Enter callers pass NULL/zero. Only blankline/paragraph-start
target kinds and valid line-ending/affinity enums are accepted by this planner.
Malformed literal UTF-8, CR, NUL and unsupported controls retain capability refusal.
Literal LF emits an explicit hard break; punctuation stays literal. The shared
encoder preserves adjacent explicit spaces and same-Text retained visible separators.
Unproved cross-owner break/separator or post-caret joins refuse before commitment.

## Selection, source mapping, and footprint conventions

Inputs must identify the exact source object, SourceId, committed revision,
matching syntax/authored result and current visual view where required. Revisions
and byte lengths alone do not establish cross-object history. Public handles and
run/block ordinals are snapshot-local; reacquire them after every publication.

A selected content slice uses BEFORE_NEXT at its start and AFTER_PREVIOUS at
its end. A document range with an empty slice at a Paragraph edge instead retains
that endpoint’s exact content-side affinity (AFTER_PREVIOUS at the preceding
Paragraph end or BEFORE_NEXT at the following Paragraph start). A collapsed source caret retains its own affinity. LiteralBytes map exact
UTF-8 scalar boundaries; complete EscapedPunctuation maps its entire escape;
SoftWhitespace retains the entire LF, CR or CRLF spelling within the ordinary
Paragraph whitespace projection.
ExplicitSpace maps the complete command spelling to one preserved U+0020.
HardBreak retains the complete command origin and projects one LF with derived
line-edge coverage as specified in [WHITESPACE.md](WHITESPACE.md).
HorizontalWhitespace maps the complete collapsed ASCII source run to one ordinary
U+0020. Input spelling and retained-separator shielding follow
[WHITESPACE.md](WHITESPACE.md), shared by insertion and replacement.
No source position inside a scalar, escape or CRLF is invented. Empty blocks use
their insertion origin rather than a fabricated Text run. Whole relied-on-run
UTF-8 validity remains mandatory. [CARET_QUERIES.md](CARET_QUERIES.md) specifies
exact streaming queries and the retained detached dense-enumeration API.

A replacement may span complete fragments within its certified Text owner.
Comments elsewhere in the same Text do not disable an ordinary edit. A selection
crossing their hidden source span remains a specific boundary-trivia refusal.
Ownership boundaries, source-only gaps and unsupported constructs are not silently crossed. Literal replacement is not necessarily a bytewise splice:
newly exposed punctuation can require shields or a wider certified footprint.
Prospective formatting batches check newly adjacent retained hyphens and escape the
right literal atom before it can open a comment. Literal visual input escapes
punctuation; source-mode input keeps its bytes. Retained bare commands still need
independent empty-option shielding. A retained `--` already ends a bare name, so
ordinary typing at a writable post-comment boundary needs no added `{}`. Plan
construction independently refuses any edit that would change whether retained
or inserted text opens a line-prefix comment. This
does not permit a new options/body attachment or deletion of the hidden comment.
Shielded wrappers do not receive an old compact wrapper certificate, and source
selections include any new escape spelling.
Only necessary source bytes change; unrelated bytes and surviving authored meaning
must remain exact. Generated `\space{}` suffixes are checked against the immediate
retained source and canonical Content ownership before finalization. A suffix that
would attach a surviving Content sibling returns `UNSUPPORTED_STRUCTURED_BOUNDARY`
without a plan or source mutation; see [generated command boundaries](WHITESPACE.md#generated-command-boundaries).
The check also covers retained-separator shielding and admitted joins. Original
normalization, line endings, BOM and arbitrary stored bytes are never repaired to
simplify editing.

## Outcomes and atomic ownership

Planner outcomes distinguish prepared change, approved no-op and explicit
unsupported capability. Invalid/stale associations and operational errors are
errors, not optimization misses. Failed preparation preserves caller outputs and
source. A plan owns its emitted bytes, exact source-object/revision expectations
and finalized post-selection (a range for wrapper formatting, otherwise the operation's caret); it can outlive construction frontends.
Same-revision compaction does not invalidate logical plans. Applying a stale or
wrong-object plan fails, including when bytes and revision numbers happen to match.

A real change is one atomic source transaction and increments revision once.
A source no-op emits zero edits and preserves revision (including at exhaustion).
Its post-selection is operation-specific: satisfied formatting retains its range,
while literal replacement collapses to its finalized post-caret even when bytes are
identical. No-op selection adoption creates no transition or presentation certificate.
Revision wraparound is rejected. Detached plans
retain no source span, fragment pointer or borrowed temporary discovery state.
Allocation/retain failure and retry tests must exercise real ownership sites.

The shared finalizer validates source revision/length independently of equality,
then validates every old-coordinate edit's pointer/length, bounds, strict ordering,
nonoverlap and predicted-length arithmetic. Owning planners separately establish
source-object/SourceId, syntax/authored publication and semantic admission. Footprint
bounds, post-selection coordinates, endpoint roles/affinities and revision exhaustion
remain checked. Planners pass the actual endpoint roles into construction before
validation and publication. A zero-byte Text caret requires matching affinities;
a proved structural range can have different affinities at the same source byte.
Before-block/empty-marker roles require BEFORE_NEXT; after-block requires
AFTER_PREVIOUS. Current owner identity and normalized block order remain the
mapper/planner's proof, not an inference from byte length. The caret accessor
rejects structural ranges, including those with matching affinities.
Unequal deletion/insertion lengths cannot be identical and need no equality reads.
Equal nonempty lengths compare exact source spans with constant-size state; no
old-byte buffer is allocated. Traversal errors propagate even after a mismatch.
Zero-length edits do not dereference NULL. Comparison preserves all byte values.

Filtering remains per edit, in original order: it neither coalesces changes nor
recognizes separate changes that cancel globally. The finalized footprint and
operation-specific post-selection remain unchanged. Only effective payloads copy
into the final owned allocation; source spans and caller payloads never become
borrowed plan storage. The private raw-batch test seam exercises finalization without
semantic admission or operation proof and is not a command entry point.

The planner computes post-edit coordinates from its actual emitted spelling,
including shields and preserved headers. Hosts do not subtract guessed deletion
lengths, try the other affinity or snap to neighboring stops. Generic replacement
keeps its established post-caret behavior; Unicode deletion uses a private staging
finalizer before plan publication, as specified below.

## Literal replacement and formatting

Ordinary replacement requires the supported Text ownership and complete-fragment
selection. Input is literal displayed text, not markup. Existing invocations and other structured neighbors retain their source and ownership;
unsafe delimiter joins or unrepresentable surviving structure are rejected.

Collapsed literal continuation can locally replace one immediately preceding,
canonical, comment-free `\space{}` atom with a raw ASCII separator, together with
the normally encoded input, when the current same-Text facts prove visibility,
marks and separator multiplicity. The exact admission and conservative misses are
specified in [WHITESPACE.md](WHITESPACE.md#ordinary-prose-normalization-and-source-aware-input).
This authorized representation change is unavailable to selection replacement.
All other retained-prefix/suffix literal checks remain mandatory. An optional
spelling miss keeps explicit source; allocation and association errors remain errors.
One owned edit computes the actual post-caret from the encoded payload. The wider
transaction deliberately omits INSERT_LITERAL evidence and uses canonical fallback;
it is not relabelled as DELETE or REPLACE_LITERAL. No frontend buffer escapes planning.

Strong (`\strong{...}`) and Emphasis (`\emph{...}`)
use the shared source-aware scope-boundary operation in `authored_edit_format.c`.
ON ensures the requested effective mark on selected content; OFF removes every
matching fixed-format ancestor there. Other marks and all unselected content stay
unchanged. Substrings, words, phrases, punctuation, ordinary/folded spaces and
complete escaped/explicit-space atoms are supported across Text owners and ordinary
Paragraphs in root Content. Each Paragraph keeps its own inline scopes.
Selected HardBreaks, configured/header-trivia scopes, Style, comments, malformed and
opaque editing remain explicit refusals. Such content can remain inside a checked
selection without granting this command permission. An unrelated supported HardBreak
does not disqualify eligible text elsewhere in the Paragraph.

Retained command boundaries are checked against the complete proposed edit batch,
including both removed envelopes. Unwrapping `a\space\strong{word}` produces
`a\space{}word`; `a\newline\strong{word}` similarly retains its HardBreak.
The same rule protects a bare atom inside the removed wrapper and parenthesized
literal content. Already terminated atoms retain their spelling. This check uses
CST atom identity and the parser's adjacency rule, not command-prefix
matching or punctuation alone. A shield is inserted only at the retained atom's
actual end: newly attaching a Content
body or destroying argument-list comments is not a proved repair and refuses before
mutation. Compound deletion/replacement routes without a proved delimiter/caret
repair likewise refuse a newly exposed command boundary. Ordinary safe routes
remain available. Added delimiters participate in source selection mapping;
shielded removals do not carry the compact-wrapper publication certificate.

The small single-Text path retains the two named Strong/Emphasis entry
points and its two-boundary transaction. The document coordinator acquires one
operation-local `litryn_authored_format_range`: current request association, actual
body-child interval, owned per-Paragraph projections and clipped selected slices.
Indexed child lookup proves both endpoint owners belong to the same root Content;
the bounded child walk inspects invisible/unsupported owners and exterior trivia.
Blank markers remain unchanged and have no pending mark state. Raw separator bytes
are not extra Paragraphs. Empty endpoint slices contribute no formatted characters.
The common range admits Text, before/after-block and real empty-marker endpoints.
The coordinator proves structural roles against the corresponding body child's whole
origin, clips each Paragraph slice to its visible content, and validates markers at
endpoint and interior positions. Marker-only and boundary-only ranges produce owned
no-op plans with exact roles and no edits; they create no pending mark state. Post
roles and both positions are derived from the finalized batch, including delimiters
inserted exactly at structural boundaries. No fabricated Text is used.

ON emits a wrapper around each selected contiguous Text portion lacking the mark.
Effective portions remain untouched. This deterministic spelling makes selected
`Hello Litryn`, for example, emphasized as
`\emph{Hello }\strong{\emph{Litryn}}`. OFF processes each shared scope once. It closes
retained prefix paths, opens only other kinds for the selection, deletes selected
matching internal delimiters, then closes/reopens the necessary suffix paths.
All matching repeated ancestors are filtered. Coincident opening/closing boundaries
are consumed instead of creating empty wrappers; scopes without selected content
are not normalized away. Retained siblings and atom bytes remain in place.
The single-Text path uses the same boundary splitter, source-join predicates and
fixed spelling authority. No separate algorithm exists for individual mark kinds.

Plans own one atomic original-coordinate batch. Boundary storage grows with affected
contexts/owners, not selected characters. File-local iterative heapsort orders the
acquired edit array in O(E log E) worst-case time with constant auxiliary storage and
no allocation. Equal positions retain every record for the existing conflict checks;
sorting never chooses between overlapping edits. Adjacent removed delimiters are
coalesced before prospective joins are checked. The finalizer keeps a four-edit stack path;
larger batches allocate bounded temporary edit records, then copy edits, changes
and payload into the same detached owned-plan allocation. Checked arithmetic,
strict ordering/nonoverlap, per-edit no-op comparison and source/revision validation
apply at every size. DELETE and wrapper proof limits remain independently bounded.
No component plan is published or committed independently.

Both post-endpoints map through the actual finalized boundary edits, with insertion
at the selected start included and insertion at its end excluded. The exact logical
highlight and direction survive run-count and Paragraph changes. Entirely satisfied
ON/OFF returns a zero-edit plan with the original source coordinates and affinities;
it never normalizes redundant markup. No-op still incurs validation/planning work.

The dependency-free source planner validates association, current scope ownership,
whole literal UTF-8, scalar/complete-atom boundaries and prospective joins. The
optional action borrows the acquired projections to validate grapheme endpoints
through the pinned full-Paragraph Unicode stream. Context does not restart at Text,
formatting or source-piece boundaries; Paragraph boundaries delimit contexts.
Invalid suffixes remain failures of admission. Formatting retains characters and
does not use deletion survivor-seam validation. All projections and path buffers
are operation-local, destroyed on success/refusal/error, and never retained in plans.

Raw/code/math, comment-introducing, retained-punctuation, whitespace-coalescing and
Content-attachment joins remain conservative pre-commit refusals where unproved.
No source normalization, Paragraph serialization or global scope merging occurs.
Existing independently certified word/compact-wrapper transactions keep local
publication. Multi-owner/Paragraph batches use canonical reconstruction; they do
not acquire a wrapper certificate from their action name.

## Private range actions

`litryn_editor_range_action_request` explicitly distinguishes `SET_WRAPPER` from
`REPLACE_LITERAL` and payload-free `DELETE_SELECTION`. The discriminator is validated
before any operation-specific union read. Literal replacement accepts a nonempty literal
payload and exact text endpoints within one supported ordinary Paragraph, including
comment-free Strong/Emphasis scopes and multiple Text owners. Both endpoints
retain their checked association, scalar/atom boundaries and normalized order. The
action validates grapheme boundaries over the complete current Paragraph projection;
Unicode state continues across scope and source-piece boundaries. In particular,
replacing only a combining mark inside a cluster is refused, even though the direct
source planner's scalar/atom policy can represent that source edit.

The operation-local range owns one projection and borrows the current source/CST/
authored association. The source planner validates actual comment-free scope headers, complete
atoms, literal UTF-8 and affected coverage independently. The first selected content's
scope path supplies the replacement marks, regardless of range direction. Common
ancestors remain in place; the planner closes the retained selected-start path after
the encoded payload and reopens only the retained suffix path. Fully consumed ending
scopes lose their justified closing delimiters. The resulting original-coordinate
transaction inserts the payload once and preserves exterior content and marks.

Literal encoding and the owned finalizer are shared with ordinary Text replacement.
The direct ordinary Text path retains its existing shielding and certificate proof;
populated formatted/cross-owner paths can use the bounded Paragraph publication proof. Intended spaces are nonempty
payload and use explicit spelling where ordinary separators would disappear or merge.
New scope joins retain conservative raw-delimiter, list/Content, hidden-empty-envelope
and forced-line barriers. Existing same-Text HardBreak replacement keeps its separate
coverage proof. Comments, configured/malformed scopes, Style, opaque/recovery content,
structural endpoints and unsupported selected block structure remain refused.
Text-to-Text cross-Paragraph replacement follows the separate document splice contract below. No
intermediate deletion, blank marker, or source publication occurs. Temporary projections
and scope arrays are released before returning an independently owned plan.

Native range replacement requires a current checked range and exact host
association. Changed edits commit once through the shared coordinator, then relocate
the actual finalized caret. For selections within one LiteralBytes fragment, a distinct
REPLACE_LITERAL proof from successful literal finalization permits one ordinary
Paragraph to publish locally when canonical LOCAL
authored evidence establishes one-to-one owner replacement. Wider regions retain
canonical view reconstruction. Atom/multi-fragment direct Text paths retain their existing fallback; scope-trimming
selections have separate bounded Paragraph evidence. A literal
space replacing `\space` changes source despite equal display. Replacement is never
labelled INSERT_LITERAL, DELETE or
SET_WRAPPER evidence. Complete emitted payload verification includes shields and is
not bounded by formatting-command lengths; the returned caret can precede the emitted
footprint's end. See [the presentation contract](EDITOR_VIEW_INCREMENTAL.md#literal-range-replacement). A source-identical replacement
resolves its caret in the existing view with no source or derived publication. In both
cases the host adopts a collapsed selection and clears transient range direction.
Unsupported operations and pre-commit errors preserve the checked range. Committed
source remains authoritative through derived recovery; unavailable relocation clears
editing selection without snapping or rollback.

The native reader's input adapter routes ordinary `beforeinput insertText` over this
restricted range through an explicit replacement command, separate from collapsed
insertion and wrapper formatting. Selection/focus freshness is checked synchronously;
see [INPUT_TRANSPORT.md](INPUT_TRANSPORT.md#gestures-and-commitment).
Trusted plain-text paste uses the same literal insertion/replacement operations;
CR and CRLF normalize to LF and LF becomes `\newline`. Rich paste and replacement
suggestions remain unsupported; committed composition follows
[FORWARD_EDITING](FORWARD_EDITING.md#native-word-and-committed-input-adapter). Selected Enter uses the
explicit range ParagraphBreak intention below.

`DELETE_SELECTION` requires an already-admitted Paragraph deletion domain and authentic
full-domain Unicode range validation after mapping. Ordinary Text and supported
same-leaf fixed-format routes retain their separate ownership checks. Text-only
cross-owner ranges within one supported Paragraph share replacement's scope-path
mechanics with a distinct deletion/survivor proof. Both endpoints must be grapheme
boundaries. Partial deletion checks the surviving seam and uses the common source-aware
empty-replacement planner; complete visible deletion uses the shared structural
Paragraph-to-blankline stage. Selected command comments remain a refusal. The exact
finalized caret can precede a widened separator shield. Eligible ordinary partial deletion shares the finalized DELETE presentation proof;
canonical local one-owner replacement and the independent consumer checks still
control publication. It never issues REPLACE_LITERAL evidence. Supported fixed-format
and HardBreak deletion can use this proof; clearing, unsupported profiles and wider
regions retain canonical presentation fallback. The application selection-deletion command uses the common commit/relocation coordinator;
[DELETION.md](DELETION.md#checked-selection-deletion) owns its admission and post-targets.

## Selected ParagraphBreak

A nonempty Text-to-Text checked range in supported ordinary Paragraphs within one
root Content can be replaced by one Paragraph boundary. Canonical fixed-format Text
owners may differ. The action validates endpoints over complete original Paragraph
Unicode projections. It does not simulate deletion or require a temporary deletion
survivor seam. Structural endpoints, selected HardBreaks and unsupported body owners
remain refused; complete interior coverage does not bypass those barriers.

The one-Paragraph range text planner acquires one scope path per endpoint, trims only
consumed envelope edges, closes the surviving prefix scopes, emits LF/LF, CRLF/CRLF
or CR/CR, and reopens only surviving suffix scopes. All edits use original source
coordinates in one owned batch. Retained ordinary edge separators are shielded with
explicit spaces; source atoms and every surviving mark remain. Unproved exposed
block punctuation, comment/configured/opaque owners and hidden empty-envelope shapes
refuse before commit. Restricted literal replacement remains nonempty and separate.

A missing prefix produces one persistent blank marker on the left. A missing suffix
produces an active right vacancy, with its position proved from body/neighbor ownership
and exterior trivia. Selecting all visible content therefore produces a marker and
right vacancy, without empty fixed-format wrappers or persistent typing style.
Otherwise the returned caret is the surviving right content start, BEFORE_NEXT,
computed through the complete finalized edit batch. No range collapse precedes success.
A separate document ParagraphBreak planner borrows `document_splice_facts` for the
selected owner interval, source envelopes, edge projections and scope paths. It removes
selected edge content and every fully selected middle Paragraph/canonical blank marker
in the same batch. Raw separators remain source trivia. Each retained edge keeps its
own fixed marks; Enter has no replacement-style inheritance. The new boundary uses
the requested line ending independently of removed separators. Unselected exterior
bytes, including exterior markers, remain exact. The single-Paragraph and document
routes share the same source-prefix refusal and right-vacancy ownership mechanics.

Two populated results from one old Paragraph can publish locally through the existing
private bounded region proof. A document break consumes an arbitrary selected owner
interval and always uses canonical authored/View/browser publication; producing two
Paragraphs does not establish a one-to-two proof. Marker/vacancy results keep canonical
fallback. Ordinary collapsed MIDDLE certificates are never attached to selected breaks.

## Ordinary split and join

The source split planner handles supported nonempty ordinary Paragraph positions;
START/MIDDLE/END are distinct mappings and post-caret cases. The join planner has
its own nonempty sibling/separator policy and ownership proof. A SoftWhitespace
atom is not a Paragraph separator, and invisible comments/declarations cannot be
removed as if they were blank bytes. Neither planner grants a general deletion
join route. [EDITING_PROFILES.md](EDITING_PROFILES.md) retains the profile decisions.

Ordinary MIDDLE ParagraphBreak borrows its already acquired Paragraph/Text and
selected-child context into the same file-local split mechanics used by the direct
split entry. The direct entry independently validates and acquires its context.
Both retain split-specific boundary, nonempty-side, trivia and shielding checks;
route classification is not a substitute. Callers own the temporary context and
release it after planning; the finalized plan owns its payload. Context reuse is
confined to one synchronous source/result association, with no mutation or
publication between acquisition and use. Presentation evidence remains attached
by the router only after successful component finalization.

## ParagraphBreak

Ordinary Enter uses the [route/gap contract](WHITESPACE.md#ordinary-enter-and-paragraph-start-gaps).
Private finalized post-selections distinguish Text/range, blank-marker and paragraph-start roles.
Gap queries prove canonical root Content bounds and immediate neighbors without a
fabricated Text, and source-no-op gap adoption changes only selection. Shared
separator planning fills compact ordinary/marker boundaries without merging owners.
Unsupported neighbors and line-start hazards refuse before commit.

## Unicode deletion

[DELETION.md](DELETION.md) and [UNICODE_DELETION.md](UNICODE_DELETION.md) define
implemented logical backward/forward deletion of default extended grapheme clusters
using pinned Unicode 18.0.0 / utf8proc 2.12.0. Direction is logical content order.
There is no script whitelist or scalar/byte fallback. Supported domains include ordinary sole direct Text and the fixed-format Text-leaf
domain below.

The starting exact scalar caret must also be a cluster boundary. Discovery and
survivor validation stream original source spans, preserving complete source atoms
across fragments. The surviving seam must remain a cluster boundary; a merged seam
is rejected before application. Invalid suffixes cancel candidates. One authentically
discovered cluster covering the complete visible ordinary domain can instead use
[structural blank-marker clearing](WHITESPACE.md#clearing-the-final-visible-grapheme).
Other grammar-horizontal-only survivors (ExplicitSpace is present content) and unsupported
SoftWhitespace/trivia changes reject. Selected fixed-scope crossings use the common
Paragraph range planner. Collapsed outward EDGE can join immediate supported
Paragraph siblings under the [separate join proof](DELETION.md#populated-paragraph-joins);
selected cross-Paragraph deletion uses the [checked document range](#document-selection-deletion).
Nonempty Text-to-Text document replacement validates its own result seams; it never
requires a valid temporary deletion seam.

Deletion reuses empty literal replacement and finalizes its post-caret before
publishing the plan: surviving prefix means AFTER_PREVIOUS; no prefix with suffix
means BEFORE_NEXT.
The coordinate remains planner-computed. Certified outer-edge no-ops preserve the
original selection; structural boundaries are not disguised as document edges.

## Derived publication and host recovery

The committed source remains authoritative after a derived-stage failure. Successful
host recovery keeps that source and the original failure cause; failed recovery
leaves readable source and an unavailable editor. Stale views never become current.
Exact relocation must succeed to publish a post-selection. See
[INPUT_TRANSPORT.md](INPUT_TRANSPORT.md) for browser intentions and selection lifetime.

Parser/authored/full-view reconstruction remains the independent correctness oracle.
Insertion, ordinary MIDDLE ParagraphBreak and eligible ordinary deletion use certified
publication where their existing proofs apply, as described in
[EDITOR_VIEW_INCREMENTAL.md](EDITOR_VIEW_INCREMENTAL.md). ParagraphBreak evidence
admits only ordinary MIDDLE, independently checked by its consumer; other route facts fail closed. A missing certificate is not a newly unsupported edit.
Certificates bind the actual finalized plan, emitted payload, transition and new
authored publication; Unicode policy is not reimplemented by presentation
certification.

A valid `\document` declaration is non-rendering, protected source. Paragraph edits inside a
story's Content preserve it exactly. The root-Content planners here are library-level; a document
with no story has no editable target. Cross-owner operations that would
remove or retarget configuration refuse before mutation. Clearing one paragraph
may preserve a blank marker; clearing visible text is never permission to erase
invisible metadata. Comments retain their independent preservation barriers.

Unchanged valid configuration can remain shared during certified paragraph updates.
Metadata changes, invalid configurations and unproved regions use canonical
reconstruction. Typography property resolution is not implied by editor admission.

Each supported route checks hand-specified source patches, surviving display bytes,
origins, projected counts, exact post-target/affinity and fresh full equality.
Histories reacquire current handles, mix commands with canonical fallback, compact
source and verify balanced destruction. Wrong-object/stale application, revision
exhaustion, detached-plan lifetime, allocation/retain sweeps and pre/post-commit
host recovery remain required. Failure controls must fail the named assertion with
ordinary nonzero exit, not through a crash. Timing excludes independent oracles;
source planning, Unicode passes, lexer/parser, authored/view publication and reverse
relocation are measured separately in [VALIDATION.md](VALIDATION.md).

## Paragraph-edge literal intentions

[WHITESPACE.md](WHITESPACE.md) owns the implemented content-side endpoint policy.
Literal insertion/replacement uses the shared encoder to spell intended edge spaces
as repeated `\space` commands, retaining suppressed formatting bytes. Bounded
source/CST neighbor inspection treats Strong/Emphasis as transparent and bare
Content/opaque owners as barriers. Surviving visible separators exposed by deletion
are shielded explicitly within the finalized footprint. Generated-command Content
capture remains a pre-commit refusal. No-op detection uses exact finalized bytes.
Enter START/END classification and empty-Paragraph correction retain their existing
operations and source spelling, using the content-side endpoint when raw edge
whitespace is suppressed. Existing split/formatting capability restrictions remain.

SoftWhitespace participates in the same ordinary Paragraph sequence as horizontal
prose. Same-Text folded-separator selection covers its entire source extent.
Literal input beside it uses the shared source-aware encoder; repeated spaces beside
explicit atoms remain repeated commands. Source seam shielding accounts for complete
ordinary sequences, including newline spellings. Unicode deletion discovers one
logical scalar for the sequence while retaining source-domain and survivor checks.
Formatting-crossing operation restrictions and generated-command body safety remain
unchanged. See [the exact endpoint contract](WHITESPACE.md#folded-sequence-endpoints-and-editing).

## Source-authored blank Paragraphs

The private BLANKLINE literal target uses the shared text-edit planner but replaces
the complete current marker envelope. It requires a direct valid root Content marker,
nonempty validated payload, exact command-start BEFORE_NEXT selection and safe
neighbor boundaries. Comment-bearing expansion and unproved compact neighbors
refuse before commit. The owned finalizer returns the exact collapsed ordinary Text
caret; no INSERT_LITERAL certificate is asserted for replacement.
See [the source plan policy](WHITESPACE.md#persistent-empty-paragraph-markers).

## Gap and blank-marker directional correction

DELETE_BACKWARD and DELETE_FORWARD follow the [explicit route table](WHITESPACE.md#directional-correction-at-gaps-and-blank-markers).
The shared private entry point uses a checked direction enum, is separate from Enter/literal input and requires no payload
(NULL/zero). Invalid request metadata preserves every output. Structural staging and
both surviving Paragraph domains' outward Unicode validation complete before plan publication.
Marker removal normalizes only the authorized local comment-free boundary under the
[separator rule](WHITESPACE.md#directional-correction-at-gaps-and-blank-markers).
Fixed-format neighbors use the comment-free Strong/Emphasis projection and its
exact visible endpoints and source-owning Text handles. Structural staging transfers
each temporary projection to the editing adapter, which releases it after complete
Unicode validation on success, refusal or failure. Domains borrow these projections;
finalized plans own only source edits and post-locations, never temporary projections.
The sole-Text path retains its existing domain acquisition. Wrapper boundaries do
not reset segmentation or independently grant source-edit permission.
The finalized post-location explicitly selects Text, marker or gap. Source-no-op
retreat/advance still adopts its returned Text target without derived reconstruction; formatting
range no-ops and literal replacement's collapsed no-ops retain their own policies.
Changed marker removal uses the common source commit/recovery coordinator and canonical
view fallback. No local certificate is issued for this transition.

Ordinary Text-edge correction follows [the retained-Text route table](WHITESPACE.md#marker-removal-from-populated-text-edges).
Only authentic outward EDGE discovery permits candidate lookup. A typed initiating
Paragraph/Text/position descriptor selects retained-Text finalization in the same
marker-removal stage; it cannot be combined with gap preservation. Complete surviving
Text validation precedes publication. The plan returns POST_TEXT, mapped through its
actual footprint, with AFTER_PREVIOUS for end/Delete or BEFORE_NEXT for start/Backspace.
Selected-marker target preferences remain unchanged.

## Explicit line-break intention

Private LINE_BREAK requires a current collapsed ordinary direct sole-Text target.
Its dedicated source planner accepts no payload (NULL/zero), validates metadata
before decoding/reads, owns the canonical `\newline{}` insertion, and finalizes
POST_TEXT after its actual spelling. Source-aware literal insertion stays separate.
At either complete boundary of a visible same-Text ordinary separator, the planner
replaces only that sequence with `\newline\space` or `\space\newline`.
One logical separator survives on its original side. The finalized caret follows
the break, including an interior replacement-payload position in the former case.
The domain's existing Paragraph projection supplies visibility and full folded
source extent; scalar/atom boundary and generated-command checks still apply.
Hidden formatting is not promoted to content. Complex hidden-formatting LINE_BREAK
insertion and cross-owner sequences remain refused. Partial deletion and nonempty
replacement beside retained horizontal same-Text break formatting use a shared local
result-coverage proof over validated typed Text/CST origins. The complete ordinary
Paragraph must be represented by that Text, apart from direct terminating trivia.
Retained physical-newline seams refuse before commit rather than risk a new Paragraph.

Empty replacement inside the source planner is reached only through an independently
admitted deletion action; public range REPLACE_LITERAL remains nonempty. Deletion
keeps authentic whole-domain grapheme/range and survivor validation. Literal replacement
validates grapheme endpoints in the action; direct source planning retains scalar/atom policy. The source planner excludes hidden formatting
from surviving-separator shielding and derives POST_TEXT from retained break origins:
true leading/trailing formatting falls outside break coverage, while inter-break
formatting belongs to the previous break. The common finalizer supports a post-position
before the source footprint or at a retained command after it. Nonempty payload carets
still use actual encoded lengths. The host never searches for another caret.

Eligible partial DELETE shapes use the common one-owner presentation proof;
other operations retain their existing fallback and source-authoritative recovery;
source-identical replacement still adopts its finalized caret without publication.
Complete same-Text break coverage
is admitted to existing collapsed/range deletion with Unicode validation. Comment-bearing
removed commands refuse.
[WHITESPACE.md](WHITESPACE.md#forced-inline-line-breaks) defines source coverage and fallback.

## Fixed-format Paragraph leaf editing

A current ordinary Paragraph in root Content, with or without configuration can contain several
Text leaves under valid Strong/Emphasis scopes. The operation-local
`litryn_authored_formatted_text_query` acquires the canonical Paragraph projection,
checks the root Content and selected leaf, and retains exact wrapper ancestry,
fragment origins and Paragraph-wide whitespace visibility. It rejects Style,
opaque/generic or malformed content. Comments outside the requested edit are
retained; edits spanning their protected source ranges refuse. Scope-envelope
changes additionally require comment-free headers. The caller owns and destroys the projection; plans never borrow it.

Collapsed deletion and DELETE_SELECTION validate the complete logical Paragraph
using the pinned Unicode stream, without restarting segmentation at wrappers.
Both selected endpoints must be genuine grapheme boundaries. Collapsed discovery
recognizes both source representatives of one transparent logical boundary, then
resolves the removable extent to its actual single Text owner in the acquired
projection. The original caret remains exact; owner resolution is not navigation.
Leaf-relative prefix and post-affinity facts come from that owner. A grapheme spanning
multiple Text owners still refuses. Partial range deletion retains its original
same-Text endpoint and containment contract. Surviving grapheme seams retain their existing
refusal policy. Nonempty range replacement retains its separate existing domain.

Partial leaf deletion reuses source-aware literal/shielding planning. A surviving
prefix **within that leaf** gives AFTER_PREVIOUS; otherwise its surviving suffix
gives BEFORE_NEXT. Complete leaf removal may remove canonical, comment-free fixed
scopes whose complete interiors become empty. Other marks and siblings survive.
Visible neighboring ordinary separators receive explicit shielding when necessary;
hidden formatting is never counted as an extra intended space. Unproved shared
whitespace, physical-newline removal seams and newly exposed block introducers
refuse before commit. Clearing all visible content from a single supported leaf
and its exact enclosing scopes uses the existing blank-marker structural planner.
Hidden interior trivia that prevents exact envelope removal remains unsupported.

Enter inside a comment-free fixed scope closes its active scopes, emits the requested
LF/CRLF/CR paragraph separator, and reopens those scopes in outer-to-inner order.
For example `Hello \strong{Lit|ryn}` becomes
`Hello \strong{Lit}\n\n\strong{|ryn}` (the `\n` notation denotes source LF).
Whole edge scopes stay on their populated side. Genuine Paragraph starts/ends
retain ordinary blank-marker/gap semantics. Unsupported headers, comments,
whitespace boundaries and scalar/atom interiors do not gain a split route. Direct
ordinary splitting and the single-acquisition MIDDLE path remain independently
validated and unchanged.

Exact grapheme-aligned formatting composes across supported Text
owners and ordinary Paragraphs. ON ensures an effective mark; OFF splits all matching comment-free ancestors
while preserving other marks and outside siblings. Both endpoints and the highlight
survive changes, no-ops and refusals. Checked document deletion and nonempty
Text-to-Text replacement use their separate interval/result policies below.

Leaf deletion and justified envelope removal share the existing finalized DELETE
proof for supported populated one-Paragraph replacements. Nested formatting and
scope splitting retain canonical fallback and do not acquire new certificates.
Other certified direct operations retain their independent proof gates.

## Document selection deletion

Checked DELETE_SELECTION admits one proved root Content interval containing ordinary
Paragraphs, comment-free fixed scopes and persistent blankline markers. One atomic
source batch preserves outer survivor text/marks, removes selected structure, proves
the new Unicode/source seam and returns one exact current caret. Empty results
retain one blank editing position. Structural boundary and marker inclusion rules
are specified in [document deletion](DELETION.md#checked-document-deletion).
Document deletion currently uses canonical presentation fallback without widening
bounded topology certificates. Nonempty Text-to-Text replacement uses the separate
result policy below.

## Document text replacement

The file-local checked splice facts borrow the common range's current association,
body interval, projections, origins and marker identities. They derive retained
edge scope paths and source envelopes once. Deletion and replacement consume these
structural facts but own separate result policies. Replacement obtains its inheritance
path from the normalized selected-side start, independently of direction. At an exact
Paragraph-end Text endpoint with no selected scalar in that Paragraph, that endpoint
Text supplies the path. The retained suffix keeps its independent marks.

One owned original-coordinate batch removes selected edge content, intermediate
Paragraphs and selected markers. It preserves exterior source, encodes the literal
input using the existing encoder, and closes/reopens only required scope paths.
Whole selected content becomes one populated Paragraph, never an intermediate blank
marker or gap. Tabs follow ordinary literal input and represent one intended space;
explicit spelling preserves requested space multiplicity. Command-looking input and
punctuation remain literal. Existing inline, retained-punctuation
and generated-command boundary checks prove the final source; unproved joins refuse
before commit. Encoded escaped punctuation cannot open a raw delimiter with a retained
neighbor. No replacement-specific punctuation table exists.

Original endpoints must be grapheme boundaries in complete valid edge Paragraphs.
The pinned Unicode stream then visits retained first prefix, literal payload and
retained last suffix without resetting state. Both payload seams must be boundaries.
This pass does not test prefix directly against suffix: replacement can be valid when
deleting the same range would merge graphemes, or invalid when deletion would be safe.
No flattened document or per-character map is built.

Finalization returns one collapsed current Text caret immediately after the encoded
payload, AFTER_PREVIOUS, accounting for wrapper/escape/space spelling and shielding.
A refused operation retains the complete current range/direction. The host commits
once, publishes derived state and adopts only that returned target. This wider route
uses canonical View publication; it issues no bounded topology certificate.
Established one-Paragraph replacement and bounded publication remain independent.

## Explicit forwarded Content structure

The native generated-output editor reuses these source planners under a current
`litryn_authored_content_scope`; see [FORWARD_EDITING.md](FORWARD_EDITING.md).
Permission comes only from one unique direct supplied `doc.forward(Content)`, not
from the Text operation site's provenance or geometry. Current structural ownership
proves the Text/Paragraph and immediate neighbor in that exact Content. Generic
invocations and other arguments remain barriers.

This native profile admits collapsed MIDDLE Enter with two populated sides and
START/END insertion of persistent blank markers. A current marker admits Enter,
nonempty literal typing and directional correction. Text-edge deletion removes one
immediate marker before considering a populated join. Marker and neighbor ownership
is proved in the supplied Content; root EditorView vacancy behavior remains unchanged.
Zero-child supplied Content has a separately proved GAP route for literal/marker
insertion and validated deletion no-ops. Space/tab-only authored Paragraphs and
arbitrary nonempty-Content gaps remain deferred. HardBreak, modified Enter and
cross-forward joins remain unsupported. Existing formatting, comment,
whitespace and source-shielding admission remains authoritative.

A range's format range takes, for each end, the supplied Content's child holding its Text as
its Paragraph. A table, list or figure written on its own lines after other text is a
standalone construct there, not a Paragraph: the range then looks through such constructs of a
core scope (table, row, cell, list, item, figure, caption, block) to the Paragraph of their body
holding the Text. Rows and items on their own lines are standalone too, so that Paragraph may be a
bare cell's own, in its row's Content; the session tests hold every deletion, replacement, Enter
and edge refusal there to the outcome and bytes of the same table written inside a Paragraph.
Both ends must reach the same body, and only a child that is no Paragraph is looked into (its work
counted then only). A Paragraph whose whole (unwindowed) projection refuses because it holds such a
container (a table first in its text, a cell, an item, a caption) is looked through the same way
to the innermost Paragraph holding the Text, and a standalone table's body Paragraph holding its
rows on to its cell's: so Strong, Emphasis, Strike and named formatting over a cell's or an item's
text write their wrapper there, in either placement. A caption's Text stands directly in its
Content, beside its figure's picture: Format then retries once with the window of a deletion,
which reads the caption as the text's scope and leaves the picture out, and a scope wholly beside
the selection in that window (a table's row beside its caption, with no separator between them)
is a neighbour, not a boundary; only a container (a row, a cell, an item, a caption) is, so a
`\format` or `\block` beside a selection in a paragraph still refuses. The container look and the
retry serve wrappers and named formats only (`litryn_authored_content_scope.containers`); paragraph
styles and composition in a container refuse as before. Each of these is taken only after the plain attempt refused, so
other text does the same work. A `\quote` is a block for every planner, exactly as `\block`
(its only option is `style:`). A row or an item standing on its own lines that holds the edit's
position is transparent to the text planner's edge scan, as a construct holding it is, so a line
break typed over a selection there is written `\newline{}` as in a table first in its text.
In a written `\cell` whose `rotation` is other than `0deg` (LANGUAGE_12 §8), Strong, Emphasis,
Strike and named formats are written as in an upright cell (their lines drawn turned with the
text), and Enter and a typed line break write `\newline{}` as in an upright cell. A hard break's source-break cell on a turned
line has no stops and is not bent with the line's text (a bent cell with no stops refused the
whole edit index, so a cold open of a turned cell holding a break refused at every turn). The
empty turned line a break at the text's end opens holds a hard-line cell bent as the nearest line
of its paragraph before it in its frame (a cell's lines turn as one block), so the caret stands
there and the next key lands; an empty line on a path, with no such line before it, takes none
(`turned_cell_breaks`). An empty line's hard-line stop is a backward deletion's start as a
cluster's is (`litryn_native_edit_adjacent`): Backspace there spans back over the source break to
the cluster before it, so the page deletes the `\newline{}` as a range, upright or turned, as at a
line's first cluster, and Backspace at the first cluster after an empty first line spans back to
that line's stop. Delete there, and Backspace on an empty first line, find none (never the stop
itself), so the page sends them collapsed and the planner decides (`cell_empty_line_backspace`). The session tests `quote_editing`,
`container_text_editing`, `table_cell_deletion` and `turned_cell_deletion` hold each placement to
the same outcome and bytes, each committed edit equal to a cold compile.

Inside a table's cell: a deletion emptying a written `\cell(…){…}` leaves `{}`, and one emptying a
bare cell replaces the deleted text with `\cell{}` (the layout spaces beside it kept), whose empty
body takes the post-edit caret; an empty bare cell would be a generated no-break space with no
caret. Enter whose ends both stand in one cell is planned as the line break typed there
(`\newline{}`), never as a paragraph break; one from a cell into another refuses as a range over a
cell's edge. The text planner's edge scan ends at the closing brace of a written `\cell` holding
the position, so the layout spaces and the next cell beside it in its row are no neighbour of its
text, and the emptied cell's post-edit caret is its empty body's gap (`cell_enter_and_empty`,
`cell_edges_and_formats`).

Selected Enter acquires one Text/Text range under the exact supplied Content, sharing
the root format-range and same-Paragraph/document break planners. Endpoints may belong
to different editable Text leaves in the same current unique forward. Blank/GAP endpoints
remain unsupported; canonical blank markers may lie inside the selected interval.
Replacement, deletion and Enter share the optional editing-layer Unicode range/seam
certifier with EditorView. Deletion with no survivor produces one persistent marker. The scoped empty-right policy
emits a persistent marker instead of a root vacancy; empty left remains persistent.
Whole supported Text/Text selection produces two markers, with POST_BLANKLINE at the second. A
populated right side returns POST_TEXT at its start. Navigation groups alone never grant
source range authority. Root selected-break behavior remains unchanged.

Every finalized structural footprint and edit site must fit inside the authorized
Content's BODY interior derived from its current delimiter origins. Plans never
consume its braces/header or another input. Native-session LF/CRLF/CR policy supplies
new separators. One plan batch commits once; exact post-source selection evidence
relocates into the new frame or clears the caret. Structural edits may reevaluate
and lay out the whole document; arrow navigation remains detached and zero-work.


Native word movement chooses existing same-target stops without granting source
permission. Trusted plain paste and verified committed IME payloads use the literal
source planner and Unicode seam checks. Clipboard CR/CRLF normalizes to LF and
LF becomes an explicit hard break; composition still requires single-line input. A composition captures
one current native selection but neither preedit nor compositionend alone authorizes
a mutation. The tested Firefox/Anthy trusted terminal input can finalize once;
untrusted or unsupported platform sequences refuse. Cancellation does not delete a
range. Empty/malformed/oversized clipboard payloads and multiline composition refuse; no fallback substitutes
a collapsed selection. Postcommit failure retains new source and requires a fresh
exact relocation on rebuild. Root EditorView composition remains unsupported.

## Application source and root capabilities

The unified editor intentionally authorizes source syntax edits through a revision-bound
UTF-16/LF projection, independently of successful rendering. This is not a fallback for
a refused visual command. Its DIRECT_STORY visual capability admits supported Text,
Paragraph and blank ownership in a declared story's Content, while FORWARD_INPUT retains
current unique supplied Content proof. Generic commands, configuration, Lua and hidden unsupported boundaries
remain semantic range barriers.

Both routes and formatting use the same source transaction participant and byte journal.
Undo restores exact bytes as a new revision even while syntax is broken. No-op/refused
commands retain redo; postcommit derived failure retains source and history. Persistent
empty native Paragraphs do not change root EditorView's separate vacancy policy.
A story with no Content has one transient caret line, with no source marker; typing there
inserts between its braces through the gap planner. Deleting the last `\blankline{}` or the
last text of a story, when only whitespace remains, leaves the braces empty: the caret line
replaces the marker, so no caret-only marker persists. Comments keep the marker. The caret
line is not a Paragraph, so applying a paragraph style to it refuses, with exact bytes and no
history step; the story's own style remains available. Neighboring
Paragraphs/markers retain their ordinary correction behavior, and supplied Content retains
its scoped gap policy.
See [EDITOR_APP](EDITOR_APP.md).
