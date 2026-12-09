# Editing profiles

[WHITESPACE.md](WHITESPACE.md) owns explicit-space behavior, including ordinary Paragraph whitespace normalization
and source-aware literal input.

Litryn editing is intentionally narrower than the full authored grammar. A profile
defines which authored owner/body shapes can be projected into the current interactive
editor and which source transformations are safe for that shape.

A profile is derived behavior; it never rewrites source into a canonical spelling.
The source literal planner can admit a direct Text beside Content even when the
visual profile cannot. Such edits still obey the [generated-command boundary
invariant](WHITESPACE.md#generated-command-boundaries); unsafe SPACE/body attachment
is refused before commit, without widening visual or join admission.

## Active-body projection

The current private profile projects one root Content child at a time.

Supported root items are ordinary authored source-flow Paragraphs and valid
source-authored `\blankline` markers. A source-flow Paragraph may project several
logical blocks through transparent wrappers. Their blocks share the real source
owner and retain separate event/run ranges; no invented contiguous origins exist.

Unsupported authored children remain whole unsupported EditorView blocks.
Malformed fixed wrappers can additionally have a read-only recovery stream; see
[EDITOR_RECOVERY.md](EDITOR_RECOVERY.md#current-source-read-only-presentation).

## Presentation flow profile

Strong/Emphasis and exact local Style share ordinary Text, whitespace and
ParagraphSeparator traversal. Style supports only `font-weight: 400|700` and Boolean `italic`
properties here, each read by its exact spelling; native typography separately supports family, size and language.
A windowed projection (below: deletion, typing and Enter over a range, a collapsed Backspace or Delete)
also reads `\underline`, `\color(…)` and a `\format`'s other properties as transparent Style scopes
setting no mark, so those plan in their text as in `\format(font-weight: 700)`'s.
Nested/empty/cross-paragraph wrappers preserve their source contexts and mark
suppliers. Wrappers on their own line introduce no extra boundary. Real block
children and unsupported properties retain whole-object unsupported presentation.
The selected-Style profile requires proof of its complete root source-flow owner;
it is not permission to treat a partial segment as a complete Paragraph.

A range's projection (the forward range planner's, for deletion, replacement and Enter over a
range: `windowed` in the profile request) leaves block structure — a heading, list, figure,
table, `\verbatim` listing, note, `\endnotes`, nested block, anchored object or empty paragraph's `\blankline{}`
— that a ParagraphSeparator (a
blank line, or a row's `|`) parts from the range as an opaque neighbour: it is not projected, so
its text is never planned as the range's and it cannot refuse the range. Structure the range
reaches, or that no separator parts from it, is projected as before and its whole paragraph stays
unsupported; a range never enters, crosses or deletes structure. Enter over a selection in one
Text is planned with its paragraph's whole projection first, and by the range planner where that
refuses (a `\block`'s body beside structure). EditorView, formatting and collapsed-caret
projections are not windowed, except a collapsed Backspace's or Delete's, whose window is the
caret. A windowed projection plans text in a heading, a list item, a caption or a
table's cell in place: those scopes, and the list, figure, table and row around them, are
containers of their text (their options untouched, a range never leaving one); of a container's
paragraphs only the one holding the window is projected (a window across two is unsupported), and
a figure's picture beside a caption window is never projected. Enter over a range refuses inside
such a container, which holds one paragraph (`container` in `litryn_edit_format_scope`), and
reads a flow separator in the projection as its paragraph's edge, so text past one is never the
range's kept prefix or suffix and an emptied side takes `\blankline{}`. The text planner reads a blank line in a native
scope's flow, or a row's `|`, as a paragraph edge, as root text reads its paragraph's end, so a
deletion beside one never consumes it.

An inline object (a sized `\group` set in its line, LANGUAGE_12 §5) is one opaque atom of its
paragraph's flow in a windowed projection (profile 15; inline maths from 16): an ATOM event, owned by its construct and
as long as it, visible, never text, and no edge of its paragraph (a space beside it is not
suppressed). Deletion beside it in its paragraph plans as before, its bytes untouched. A range
holding a whole one is the anchored planner's (`litryn_authored_anchored_delete_plan`, beside the
flow planner): Texts and inline objects between the range's ends in one paragraph, each end a
Text's cut or an object's edge, deleted as written in one edit; where that would leave two
collapsing spaces or a space at the paragraph's edge the space after the range goes too (before
it at the paragraph's end); all of a paragraph leaves `\blankline{}`, as the flow planner does,
never the story's only text. Typing over or Enter across a range holding one is refused, as is a
range ending inside one. Inline maths (`\( … \)`, a MATH leaf, LANGUAGE_12 §12) projects the same way: one ATOM
owned by its node, whose whole construct is its span; its notation is edited in Source.

## Blankline marker profile

A valid direct `\blankline` produces a BLANKLINE block with no runs or Content
interior. Its real command-start target authorizes whole-marker replacement. Malformed/placement-invalid markers are
unsupported; comment-bearing argument trivia can project an empty block but literal
expansion refuses before commit. Typing replaces the command with implicit prose
under the bounded neighbor policy in [WHITESPACE.md](WHITESPACE.md#persistent-empty-paragraph-markers).
Enter adopts a following source-backed gap. Restricted Backspace/Delete follow the
[gap/marker correction routes](WHITESPACE.md#directional-correction-at-gaps-and-blank-markers).
Formatting and ranges remain unsupported.

## ParagraphBreak

Ordinary MIDDLE retains the supported direct split domain. Clean interior Enter in
a presentation wrapper inserts the requested Paragraph separator inside that same
wrapper, retaining properties/marks and mapping the returned content-side caret. Enter over a
selection does the same: a `\block` or `\format` around it is the separator's container, never
closed or reopened, while fixed scopes inside it close and reopen round the break. Inside the
wrapper, Backspace at the later paragraph's start or Delete at the earlier one's end removes
that separator again ([DELETION](DELETION.md#populated-paragraph-joins)).
START inserts a blankline marker;
END establishes/adopts a source-backed paragraph-start gap. Enter at a gap commits
one marker and returns a following gap; Enter on a valid marker preserves it.
These targets require the selected eligible BlockFlow body and immediate ordinary
Paragraph/valid marker neighbors. Comments, declarations, unsupported owners and
unsupported nested Content are barriers. Empty/whitespace-only bodies with no semantic
children are eligible; whitespace-only Paragraphs remain unsupported.

## Literal editing

Literal input is encoded according to the current prose/source rules before insertion.
The planner preserves every unaffected byte.

The private range replacement action exposes only a noncollapsed selection in one
Text across contiguous LiteralBytes, HorizontalWhitespace, ExplicitSpace, EscapedPunctuation and
SoftWhitespace fragments, directly owned by an ordinary Paragraph,
in root Content, with or without configuration. The source planner retains its broader
source-level subset; this action does not admit formatted/nested Text, recovery or empty replacement. Whole-word selection is not
required for literal replacement.

An ordinary direct sole-Text Paragraph can become a BLANKLINE block when authentic
Unicode deletion selects its entire visible content as one grapheme. Suppressed
source formatting remains; the marker has no Text children or fabricated body.
An entirely formatted single-leaf Paragraph can also clear after complete projected
Unicode validation and exact envelope checks. A checked selection covering the exact
first and last visible endpoints may also clear a complete clean mixed fixed-format
Paragraph. Its separate structural proof admits comment-free Strong/Emphasis,
nesting and supported source atoms; it does not broaden same-Text range continuity.
Comments, empty/invisible scopes, configured headers, Style, recovery and
opaque clearing remain refused. Partial cross-owner deletion stays unsupported.


## Formatting

The shared restricted source-selection planner supports Strong and Emphasis
as distinct authored wrappers, with exact `\strong{}` and `\emph{}`
spellings. Shared scope splitting supports exact selections across supported Text
owners and ordinary Paragraphs in one eligible body, including supported
literal/space/escaped fragments and intervening blank markers.
The optional visual action validates full-Paragraph grapheme endpoints; the direct
planner validates scalar/atom/source boundaries. ON ensures an effective kind;
OFF splits all matching canonical ancestors, preserving other marks and outside
content. Effective ON/absent OFF are source no-ops. Selected HardBreaks, Style, configured/recovery/opaque interior owners and unproved
source joins refuse.
The established word/compact-wrapper proof remains narrow; new substring and
scope-split shapes use canonical publication fallback. Private selection mapping
supports current document endpoint pairs independently of command admission.
Its affinity-preserving endpoints are presentation facts, not an
editing-capability proof or permission to cross profile ownership. See
[EDITOR_VIEW_INCREMENTAL.md](EDITOR_VIEW_INCREMENTAL.md#restricted-wrapper-publication).

## Invalid and unsupported shapes

Profile rejection is not source deletion.

Examples that remain preserved but noninteractive include:

- direct Paragraph nested inside Paragraph inline Content;
- unsupported block content in an inline profile;
- configured/unrecognized core wrapper variants;
- malformed or missing bodies;
- unrecognized invocations and their owned Content.

Future semantic validation may diagnose these shapes more generally. The current
profile simply refuses to present them as supported editable blocks.

## Source authority

Profile projection stores authored/source associations and exact origins needed by the
editor. It does not become a new serialization authority.

Edits always produce exact source patches, and canonical full authored/profile/view
construction remains the oracle for incremental publication.

## Literal replacement publication boundary

Source-planner admission is unchanged. Display ranges carry both current run
indexes and offsets; C proves same-Text continuity. A finalized
nonempty replacement of one continuous LiteralBytes selection in direct ordinary
Paragraph Text can carry private REPLACE_LITERAL proof in either eligible document
body. Canonical one-to-one Paragraph publication permits local presentation; a wider
canonical region retains full-view fallback. Source-identical replacement adopts its
collapsed caret without source or derived publication. Formatting/Style, explicit
Paragraph, recovery and cross-owner range targets gain no capability.
Atom/multi-fragment replacements have no new presentation certificate and use
canonical view fallback.
See [the publication contract](EDITOR_VIEW_INCREMENTAL.md#literal-range-replacement).

## Paragraph whitespace projection

The private profile (`LITRYN_AUTHORED_PROFILE_VERSION`) retains whole authored fragment events and records suppressed
source prefix/suffix lengths and same-Text ordinary suffix extents. Paragraph-wide
projection folds horizontal content and SoftWhitespace, suppresses edge sequences,
and coalesces through Strong/Emphasis and Style. The first contribution
supplies marks; ExplicitSpace is a barrier. Whitespace-only flow emits no persistent
empty block. The separate empty-document and blankline targets retain their meaning. See [WHITESPACE.md](WHITESPACE.md) for exact semantics.

Ordinary direct sole-Text Paragraph edges can initiate adjacent blank-marker removal
after complete outward Unicode EDGE validation. This adds operation permission, no
new profile target or projection. Formatting-owned and unsupported
originating owners retain their existing capabilities. Both surviving siblings must
meet the shared correction profile and canonical source-adjacency policy.

## Checked range deletion

Same-Text range mapping is a presentation fact, not Unicode deletion permission.
DELETE_SELECTION additionally requires one direct Text in an ordinary Paragraph of
the selected eligible body, complete domain validity and grapheme-aligned endpoints.
Fixed Strong/Emphasis Text leaves are also admitted under complete
Paragraph Unicode validation. Recovery and partial cross-owner ranges remain refused;
complete clean Paragraph selection clearing has its separate structural proof.
Partial deletion preserves the Unicode seam; whole-visible deletion returns one blank
marker. See [DELETION.md](DELETION.md#checked-selection-deletion).

HardBreak projects one typed LF and terminates an ordinary-whitespace sequence at
each line edge. Same-Text prefix/suffix coverage and hidden-fragment counts map its
two sides without altering authored origins. Repeated/break-only content remains
populated. Transparent formatting supplies its inherited marks; Style is transparent to collapse; its hidden property/header extent remains protected. See [WHITESPACE.md](WHITESPACE.md#forced-inline-line-breaks).

The [fixed-format leaf contract](EDITING_CONTRACT.md#fixed-format-paragraph-leaf-editing)
shares canonical ancestry and whitespace projection across Strong/Emphasis.
It adds leaf deletion, comment-free scope Enter, exact envelope removal and composable
complete-word marks. It does not flatten Text ownership or broaden LINE_BREAK and
literal range replacement admission.
