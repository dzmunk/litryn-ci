# Whitespace and editable spacing

This is the owning language/editing contract for whitespace. `\space`, source-authored `\blankline` and `\newline`
are implemented from the explicit vocabulary. `\space(kind)` names a fixed-width space written
first: `thin` (U+2009), `hair` (U+200A), `em` (U+2003), `en` (U+2002) or `figure` (U+2007),
from the font. It is text in the line and never stretches or shrinks when a line is justified;
breaking around it follows Unicode (a figure space never breaks). Ordinary spaces on either side
of it merge into it (LANGUAGE_12 §8), as beside a tab: `12\space(thin) 500` is one thin space;
the explicit `\space` is itself an ordinary space and takes none. Any other name is a located
syntax error, "a space is thin, hair, em, en or figure"; `\space` stays the ordinary explicit
space. `\tab` is a tab character (U+0009), set as a space whose advance its line's stops decide
([LANGUAGE](LANGUAGE.md) "Tabs"); ordinary spaces on either side of it merge into it. Ordinary
prose whitespace, including soft physical newlines, normalizes within
semantic Paragraphs as described below. The name `paragraph` has no built-in significance.
Its invocations follow the generic grammar without rewriting source.

Source strings in this document are planner witnesses for a Content interior; in a document they
sit inside `\story(...){...}`, and prose at the file root is refused
([AUTHORING](AUTHORING.md#the-root)).

Strong, Emphasis and Style are transparent to ordinary flow and whitespace.
Neither braces nor source-line placement trim or separate text. `a \format{ b} c`
is `a b c`; `a\format{}b` is `ab`. A soft newline inside an otherwise empty wrapper
contributes a separator; a real blank line splits logical Paragraphs while retaining
the wrapper's presentation context. Source mappings remain separate across hidden
headers/comments; the first ordinary contribution supplies collapsed typography.

## Name endings and formatted headers

`\space`, `\newline` and `\blankline` take no options; empty parentheses after any
command are diagnosed (`EMPTY_OPTIONS`), and an empty `{}` ends a name before text.
`\strong` and `\emph` require exactly one Content argument. All attached groups are retained before that count
is validated. These retain distinct source bytes and real origins:

```text
\newline

\newline{}
```

Both produce the same forced break; `\newline(` followed by a newline and `)` is empty
options, diagnosed. Arguments and inputs attach only when directly
adjacent, while whitespace, newlines and blank lines **inside** the opened parentheses
are free. Any gap **before** an opener ends the command, so `A\newline (Aside)`,
`A\newline{}(Aside)` keep the following text as prose, in text `\strong{A} {B}` leaves `{B}` a
bare group (`BARE_GROUP`, GRAMMAR), and `\strong {x}` is diagnosed as missing `{`. Comments use `--`,
end with their line and remain source-owned; Lua retain their own boundary rules.

Comments contribute no visible whitespace themselves, but a comment begins only at
a line prefix, so the preceding line ending separates words: `a` + newline +
`-- note` + newline + `b` projects as `a b`. Mid-line `a -- note` is ordinary text. A
comment leaves its outside newline for soft separation. Comment-only lines, including indentation,
produce no empty text/Paragraph; real blank lines still separate Paragraphs.

Editor generation stays canonical. Existing spellings are not normalized on load,
save or unrelated edits. Typing a name character directly after a bare atom inserts
`{}` at that seam to keep its name maximal; only syntax-bearing punctuation
(`\`, `{` and `}`) is escaped. Hyphens are written as typed, so `--help` mid-line stays
readable; a `--` an edit leaves at a line's start is written `\--`.
Deleting an atom with an authored header comment refuses with boundary-trivia
capability rather than silently deleting that comment.

## Literal groups

A literal group's payload is one verbatim Text fragment whose spaces, tabs and line
endings are all data. Unless the receiving command preserves layout, display treats
every run of them as one ordinary collapsible separator, with the usual suppression
at paragraph and forced-line edges. A blank line inside the payload is therefore a
separator, not a paragraph boundary. Inside `\verb`, each space or tab is instead
one explicit space (a tab displays as one space) and a line ending stays an ordinary
separator. Inside `\verbatim`, spaces and tabs are explicit spaces and each LF, CR or
CRLF is one forced line break, so indentation and blank lines display exactly, except the
indentation its lines share and a last line of only spaces and tabs before the closer: those bytes
are suppressed ordinary separators, mapped and never shown ([LANGUAGE](LANGUAGE.md#literal-text)).
Source bytes are unchanged; typing in the payload is the literal plan's
([LANGUAGE](LANGUAGE.md#literal-text)).

## Accepted vocabulary

| Form | Meaning | State |
| --- | --- | --- |
| Ordinary prose whitespace | Lightweight source spelling for normal separation | Horizontal whitespace and soft newlines collapse in Paragraph interiors and are suppressed at Paragraph edges |
| `\space` | One explicitly preserved editable word-space unit | Implemented |
| Blank source lines | Boundaries between implicit populated paragraphs | Paragraph separation and checked vacant paragraph-start targets implemented |
| `\blankline{}` | One persistent editable empty paragraph position | Projection, literal typing, ordinary Enter, final-grapheme/selected-content clearing and directional correction implemented |
| `\newline{}` | Forced line break within one paragraph | Typed projection, bounded Shift-Enter, atomic/range deletion implemented |

## Forced inline line breaks

Canonical `\newline` is exact, case-sensitive and unqualified InlineFlow. It takes
no options; empty parentheses are diagnosed.
Supplied arguments may contain only trivia;
values, counts and bodies remain invalid and losslessly diagnosed. Qualified/longer names remain generic; opaque
regions and strings own their command-looking bytes. Own-line spelling remains
inline where the parser permits Paragraph continuation.

A valid command lowers to one Text `HardBreak` atom with U+000A and its complete
actual command origin, no invented source LF or secondary origin. It has the
normal enclosing Text/Paragraph and inherited formatting provenance. Adjacent
breaks remain separate atoms. A break-only Paragraph is populated content, distinct
from gaps and blank markers. `\newline` forces a line break,
and `\newline{}Text` supplies an explicit boundary before adjacent text.
`\br` is an ordinary unresolved invocation, with no forced-break effect or editable
break target. Source bytes are never rewritten into another command.

A hard break ends one line-content segment and starts the next inside the same
Paragraph. Ordinary horizontal and SoftWhitespace sequences touching it contribute
zero separators, including through transparent Strong/Emphasis/Style. ExplicitSpace remains visible: `a\space\newline\space{}b` projects
`a \n b`. Physical blank lines still separate Paragraphs. Source bytes never change
merely because of projection.

`a\newline{}b` has source length 12, command origin [1,11), display `a\nb`, and
break display boundaries 1 and 2 mapping to source 1 and 11. Same-Text formatting
adjacent to the break belongs to its derived editing coverage: in
`a   \newline   b`, the command origin is [4,14), while its two editing sides
are 1 and 17. No hidden interior byte is a visual endpoint. Between consecutive
breaks, intervening ordinary formatting belongs only to the preceding break.
True Paragraph leading/trailing formatting stays outside the first/last break:
`   \newline   ` exposes break sides 3 and 13. Across formatting owners, source
coverage does not cross delimiters; each side retains its existing formatting
ownership/affinity. Such cross-owner deletion remains refused.

Private projection/view facts retain a same-Text ordinary prefix and suffix plus
hidden-fragment counts on the hard-break run. These are derived coverage, never
serialization authority; every authored atom keeps its own exact origin. Unicode
original/survivor streaming uses the same logical LF and complete coverage. A break
can therefore be selected/deleted as one unit, with whole-domain UTF-8, grapheme
boundary and survivor-seam checks. Removing it joins lines, never Paragraphs.
Complete visible clearing of break-only content produces `\blankline` through
the established clearing route. Comment-bearing selected commands refuse removal.

The private LINE_BREAK intention admits a collapsed exact target in an ordinary
direct sole-Text Paragraph in root Content, with or without configuration. `ab` at source 1
becomes `a\newline{}b`, caret 11/AFTER_PREVIOUS. Typing X yields
`a\newline{}Xb`; another LINE_BREAK emits another command. Canonical start/end
positions work, including retained outer formatting. At either complete boundary of
one visible ordinary separator in that same Text, insertion preserves the separator
on its original side by re-spelling only its complete source extent. For `a b`,
before the separator replaces [1,2) with `\newline\space`, returning source
11/AFTER_PREVIOUS; after it replaces that extent with `\space\newline`,
returning 19/AFTER_PREVIOUS. The first caret precedes the retained explicit space,
rather than ending the replacement footprint. Collapsed spaces/tabs and folded
soft-newline sequences each preserve exactly one unit, regardless of source length.

Visibility and complete sequence extents come from the existing Paragraph projection.
Hidden indentation and break-edge formatting are not materialized as explicit spaces.
Partial collapsed/checked-range deletion and nonempty literal replacement beside
retained same-Text horizontal forced-line formatting are admitted in this ordinary
sole-Text domain. Hidden spaces/tabs remain source formatting; requested payload
spaces and surviving visible separators use the existing explicit-space shielding.
The source planner proves the resulting coverage before finalizing its caret:

| Edit | Result source | POST_TEXT |
| --- | --- | --- |
| Delete a from `a   \newline   b` | `   \newline   b` | 3/BEFORE_NEXT |
| Delete b from the same source | `a   \newline   ` | 14/AFTER_PREVIOUS |
| Delete X from `a\newline   X   \newline{}b` | `a\newline      \newline{}b` | 17/AFTER_PREVIOUS |

At true Paragraph edges, retained formatting lies outside the break's coverage.
Between retained breaks it belongs only to the preceding break. These boundaries
can differ from the old selection start; the host resolves the finalized location
without snapping. Nonempty replacement instead returns the actual encoded payload
caret, including source-identical replacement without a new publication.

New partial edits with retained physical-newline formatting at either seam remain
refused before commit: removing X from `a\newline\nX\n\newline{}b` could form a
blank source line and split the Paragraph. Cross-owner sequences and unsupported
ownership also remain refused. Existing complete covered-break deletion and full
visible-content clearing remain admitted through their established validation.
These partial edits use canonical presentation fallback; no proof is broadened.
Formatting owners, ranges, gaps and markers do not admit LINE_BREAK. Ordinary literal command-looking input is still escaped, and raw
LF in literal replacement is encoded as `\newline{}`, with adjacent input spaces
encoded explicitly. CR, NUL, other controls and malformed UTF-8 refuse. Cross-owner
leading breaks beside retained ordinary separators and trailing breaks before a
retained different Text owner refuse until their source/caret boundaries are proved. Generated-command Content capture remains
forbidden; no fallback can authorize it.

New hard-break edits carry no substitute presentation certificate. Affected
Paragraph projection and unproved transactions use canonical view fallback; existing
certified edits in unrelated owners keep reuse. Native composition consumes the
engine's typed LF. A composed empty hard line keeps its exact logical interval and
native page/column box. Its current adjoining source break supplies a singleton
caret with a real source affinity; no browser text measurement or geometry fallback
is used. Range-only break records remain noninteractive. Native multiline source
planning is used by the browser plain-text paste adapter, which first normalizes
CR/CRLF to LF. Pasted source-looking commands remain literal. Shift-Enter is still refused by the current adapter;
its library LINE_BREAK operation alone does not establish a browser gesture.
See [INPUT_TRANSPORT.md](INPUT_TRANSPORT.md#gestures-and-commitment).

## Persistent empty Paragraph markers

Canonical spelling is `\blankline{}`: exact, case-sensitive and unqualified.
It takes no options; `\blankline{}` ends the name and keeps the same marker meaning,
with its actual source extent. Comments inside the argument list are valid syntax but
marker replacement refuses them before mutation so typing cannot discard comments.
Qualified/longer names remain generic. Values, counts and attached bodies are
diagnosed, with actual syntax and descendants retained.
A nonempty attached body is invalid. InlineFlow placement is
also diagnosed without moving the marker out of its canonical owner.

A marker is a self-delimiting BlockFlow item, independent of line position or
padding. `\blankline\blankline` has two empty Paragraph positions. Raw blank
source lines remain separators/trivia and create no additional markers.

Authored storage uses a core ConstructInvocation with `CORE_BLANKLINE`. The bodyless form has no Content
or Text child. Whole-command, name and argument-list origins retain its identity;
malformed arguments/body entries and issues remain inspectable. Full and reusable
lowering share this representation. It is distinct from unsupported ordinary-whitespace-only Paragraphs.

The profile/view projects one empty block with no runs and a dedicated BLANKLINE
kind. Native layout supplies the blank paragraph geometry and inspection cell; the
application uses that current publication-bound target. Its single target anchors at the real command start with BEFORE_NEXT affinity,
and retains the whole marker origin, owner and current source/result association.
There are no stops inside the spelling or its parentheses. This anchor is a marker
replacement target, not permission for raw source insertion there.

Nonempty literal input in a direct marker of root Content replaces only the command envelope through the shared encoder and
owned-plan finalizer. `\blankline` + `Hello` becomes `Hello`, with caret
5/AFTER_PREVIOUS. `First.\n\n\blankline\n\nLast.` + `New` becomes
`First.\n\nNew\n\nLast.`, with caret 11/AFTER_PREVIOUS (the displayed `\n`
notations here represent actual LF bytes). Space emits `\space{}`; several spaces
emit repeated commands. Command-looking literal input is escaped. No explicit
Paragraph wrapper is introduced. The returned current target is an ordinary Text
caret and the marker target is retired.

## Ordinary Enter and paragraph-start gaps

The ordinary route applies to the existing supported direct-Text split domain in
a root Content with or without configuration, with immediate ordinary Paragraph
or valid blankline neighbors. Nested InlineFlow, comments, declarations, malformed
shells and unsupported structural neighbors are not gap targets.

| Checked target / route | Source effect | Final location |
| --- | --- | --- |
| Ordinary MIDDLE `Hel\|lo` | `Hel\n\nlo`, with existing split shielding | Right Text start |
| MIDDLE beside spaces `Hello\| world`, `Hello \|world` | `Hello\n\nworld`: the separator replaces the whole adjacent run of ordinary spaces/tabs | Right Text start |
| Ordinary END `Hello\|` | `Hello\n\n` | Vacant paragraph start at 7 |
| Ordinary START `\|Hello` | `\blankline\n\nHello` | Existing right Text start at 14 |
| Vacant paragraph start | Commit one `\blankline` and the following separator | Following vacant start |
| Valid blank marker | Preserve marker; adopt its following eligible gap | Vacant start, potentially source-no-op |

Here `\|` illustrates the caret and `\n` denotes an actual LF. A run of ordinary
spaces/tabs touching the caret would only be invisible paragraph-edge whitespace
after the split, so the separator absorbs it, also inside a formatting scope
(`\strong{a\| b}` becomes `\strong{a\n\nb}`). Explicit `\space`, hard breaks
and a run touching its scope's delimiters remain boundary-trivia refusals. Exposed
line-start punctuation (`=`, `-`, `1.`, `//`) has no structural meaning and needs
no shield. New separators use
the requested LF/CRLF/CR convention. Enter preserves retained bytes and line endings.
Existing sufficient separation is reused, including a terminating
newline in a Paragraph origin. CR/LF joins are counted as one physical CRLF.
START also preserves existing line-start syntax shielding/refusal: introducing a
line break leaves retained punctuation unchanged.

A gap is source-derived BlockFlow state, with no authored Paragraph or Text node,
no fake Content interior, and no semantic/exportable empty block. The private query
proves the selected root Content and its immediate child boundaries, exact canonical
gap interval, and one insertion position at the gap's end. A blank physical line,
an adjacent marker, or a genuinely empty body establishes eligibility; extra blank
source lines do not add targets. Whitespace-only bodies with no semantic children
are eligible; a profile-rejected whitespace-only Paragraph is not an empty body.
Queries binary-search current child origins and inspect only the immediate owners
and intervening trivia. A current source position inside CRLF, Text, a delimiter,
comment or opaque owner is not an alternative gap endpoint.

`VISUAL_PARAGRAPH_START` carries an engine-issued current boundary token, distinct
from run and empty-block indices. Actions reprove the source object, SourceId,
revision, syntax/authored result, current view and root Content. Host publication
and lifecycle checks reject stale selections. The plan's tagged post-location
explicitly requests Text, blank-marker or gap relocation; a source offset alone does not choose its role.
After publication C re-queries the current source/structure. Fresh load derives the
same eligible locations; only which one is selected belongs to interaction state.
Selecting an existing gap, or Enter END where sufficient separation already exists,
can preserve source revision and view publication while adopting the new selection.

Nonempty literal typing uses the shared encoder and materializes implicit prose.
`Hello\n\n` at gap 7 plus `World` yields `Hello\n\nWorld`, caret
12/AFTER_PREVIOUS. Space uses `\space` at this new Paragraph edge; repeated Space
keeps separate commands. Typing retires the gap and returns a current Text target.
Empty input, formatting and ranges refuse without changing selection.
Restricted directional correction and final-visible-grapheme clearing are defined below. Enter never falls through to a
neighboring Text, command byte or document delimiter.

Marker expansion and gap typing use the same bounded separator policy. Add only
missing physical line endings at the authorized insertion/replacement, preserving
all exterior bytes. `First.\blankline{}Last.` plus `New` yields
`First.\n\nNew\n\nLast.`, caret 11/AFTER_PREVIOUS. Filling the first of two adjacent
markers yields `A\n\n\blankline`; filling the second first yields
`\blankline\n\nB`. Either history finishes as `A\n\nB`. Comment-bearing marker
expansion and unsafe Content/opaque/unsupported neighbors still refuse before commit.
Generated SPACE attachment checks remain mandatory; canonical fallback cannot repair
an unsafe source transaction.

Ordinary MIDDLE retains its established split certificate. START, END, gap typing,
gap Enter and marker expansion carry no substitute insertion/deletion
proof. Source-changing shapes without a presentation certificate use canonical view
fallback; source-no-op selection adoption performs no reconstruction. Unchanged
markers/gap trivia retain authored reuse and sharing during certified edits elsewhere.
The native inspection reader supplies current blank and paragraph-boundary targets.
The application sends intentions and typed targets, never separator bytes or source arithmetic.

## Directional correction at gaps and blank markers

DELETE_BACKWARD and DELETE_FORWARD use checked source order within the selected
root Content. Direction names refer to logical predecessor/successor,
never screen coordinates.

| Selected target | Backward outcome | Forward outcome |
| --- | --- | --- |
| Vacant gap beside an eligible ordinary or fixed-format Paragraph in that direction | Source unchanged; predecessor visible Text end, AFTER_PREVIOUS | Source unchanged; successor visible Text start, BEFORE_NEXT |
| Vacant gap beside a valid blank marker in that direction | Remove predecessor marker; retain corrected gap | Remove successor marker; retain corrected gap |
| Vacant gap with no neighbor in that direction, including empty body | Source and selected gap unchanged | Source and selected gap unchanged |
| Valid selected blank marker | Remove selected marker; prefer preceding Text end or marker, then following Text start or marker | Remove selected marker; prefer following Text start or marker, then preceding Text end or marker |
| Selected marker with no surviving content | Empty-body paragraph-start gap | Empty-body paragraph-start gap |

These are operation outcomes, not nearest-position snapping, Paragraph joining or
undo. Leaving a gap can change only selection. Removing a marker changes persistent
content. Retained raw blank source lines remain formatting, not empty Paragraph counts.

`Hello\n\n\blankline\n\n`, selected gap 21, replaces `[5,21)` with two LF bytes and
becomes `Hello\n\n`, gap 7. Another Backspace preserves source, revision and
view publication and adopts Text caret 5/AFTER_PREVIOUS. `A\blankline{}B` becomes
`A\n\nB`, caret 1/AFTER_PREVIOUS. A selected marker in `A\blankline` can become
`A`; selecting its following gap instead yields `A\n\n` with a usable gap at 3.
Forward witnesses use the following exact LF transactions:

| Source / checked target | Result source | Final target |
| --- | --- | --- |
| `\n\nHello`, gap 2 | Unchanged | Text 2/BEFORE_NEXT |
| `A\n\n\blankline\n\nB`, gap 3 | `A\n\nB`; replace `[1,17)` with two LF bytes | Gap 3; next Delete adopts Text 3/BEFORE_NEXT without changing source |
| `A\blankline{}B`, selected marker | `A\n\nB` | Text 3/BEFORE_NEXT |
| `\blankline{}B`, selected marker | `B` | Text 0/BEFORE_NEXT |
| `\blankline{}B`, gap 0 | `\n\nB` | Gap 2 |
| `\blankline`, selected marker | Empty source | Empty-body gap 0 |
| `Hello\n\n`, gap 7 | Unchanged | Same gap 7 |

A gap remains anchored at its current canonical source end, not the old numeric
offset. Removing a selected marker need not preserve a vacancy; removing a marker
from a checked gap must keep that gap representable. A correction event never also
deletes the neighboring Text grapheme.

Marker removal may normalize its immediately affected comment-free block boundary
in the same atomic source transaction. Source-authored and editor-authored separator
bytes follow exactly the same rule; no persistent whitespace metadata is used.
Source elsewhere remains byte-for-byte exact. Loading, saving, projection, scrolling,
navigation and selection-only gap retreat never normalize source. Retreat is not
byte-for-byte undo of Enter.

Canonical root Content ownership and immediate surviving siblings bound the authorized
footprint: the actual removable command envelope, adjoining ordinary separator trivia,
and an adjacent Paragraph's terminal physical line ending only when its direct CST
Trivia ownership proves that it terminates this block. Inline SoftWhitespace, hidden
forced-line formatting, surviving owner indentation, literal content, formatting
wrappers, `\space` and `\newline` atoms remain exact. The scanner admits only
ASCII spaces/tabs and LF/CRLF/CR; Unicode whitespace is not separator authority.
BOM bytes and root configuration remain outside cleanup. Comments,
declarations, recovery and opaque ownership cannot be consumed as whitespace.
Unproved complex boundaries retain source-preserving removal where already admitted;
canonical presentation fallback never authorizes an unsafe source edit.

Required separation depends on resulting structure and the tagged target. Two
populated Paragraphs retain two physical line endings. A requested vacancy beside
ordinary prose also needs two. Self-delimiting surviving markers establish a gap
without added physical endings. With no vacancy requested, surplus edge separators
can disappear. Removing a sole marker leaves root configuration and its preceding
trivia intact; metadata is never part of a visible clearing operation.
New separators use the requested LF/CRLF/CR convention, accounting for retained
CR/LF seams without splitting CRLF. Output is bounded independently of the old
separator length. Line-start syntax and generated-command/body-attachment barriers
remain mandatory.

Both surviving immediate siblings must be valid markers or supported ordinary
sole-Text or valid fixed Strong/Emphasis Paragraphs, including nesting.
Complete relied-on Paragraph domains pass the existing outward
Unicode boundary validation, including suppressed source bytes and invalid UTF-8
away from the returned caret. Text relocation uses content-side boundaries before
suppressed trailing whitespace or after suppressed leading whitespace. A returned
marker uses its actual command-start target; a gap is rederived canonically.

Comments, unsupported owners, malformed placement and unsafe line-start seams are
barriers. Removal of a comment-bearing marker refuses; a surviving comment-bearing
marker can be returned unchanged. No operation skips a barrier or consumes body delimiters.

The structural source stage and existing Unicode boundary validation finish before
publishing the owned plan. The shared private directional entry point accepts
no payload (NULL/zero), validates the direction enum and target/line-ending/affinity
metadata before reads, and preserves caller outputs on errors. Changed routes use canonical presentation
fallback. Selection-only retreat or advance
performs exact relocation without parsing, lowering, view rebuilding or publication.
Checked ordinary sole-Text range deletion is defined below; cross-owner deletion remains unsupported.

## Marker removal from populated Text edges

Two additional gestures begin from an ordinary sole-Text or supported fixed-format
Paragraph in root Content, with or without configuration. Exact outward Unicode discovery must
first report EDGE at
the content-side visible boundary; SELECTED clusters, invalid UTF-8 and inside-grapheme
positions cannot enter this route.

| Originating target | Gesture / immediate sibling | Final location |
| --- | --- | --- |
| Visible Text end | Delete / following valid blank marker | Retained Text end, AFTER_PREVIOUS |
| Visible Text start | Backspace / preceding valid blank marker | Retained Text start, BEFORE_NEXT |

Only one marker is removed. Both surviving sides satisfy the same canonical adjacency,
complete Text validation and source-separator policy as gap/selected-marker correction.
The initiating Paragraph/Text identity is passed explicitly to shared structural
staging; the finalizer maps its retained source edge through the real transaction.
No host target override or command-length arithmetic is involved. Comment-bearing
removal, unsupported owners and unproved seams remain pre-commit refusals. Ordinary
populated-Paragraph joining uses its [separate source/Unicode proof](DELETION.md#populated-paragraph-joins).

For `A\blankline{}B`, removal emits `A\n\nB`. A-end Delete returns 1/AFTER_PREVIOUS;
B-start Backspace returns 3/BEFORE_NEXT. The selected-marker gestures instead prefer
B-start for Delete and A-end for Backspace. A selected gap preserves a gap.
For `A\n\n\blankline\n\nB`, deletion replaces `[1,17)` with two LF bytes,
and returns Text 1/AFTER_PREVIOUS or 3/BEFORE_NEXT. Accepted header trivia changes the
removed extent, never this target policy. Consecutive events can remove adjacent
markers one at a time using each returned current Text target.

These changed routes use canonical presentation fallback without an ordinary DELETE proof. Subsequent eligible Text edits retain existing
local publication. One event never also deletes a grapheme or advances to another
Paragraph. Existing no-marker outcomes, final-grapheme clearing and gap/selected-marker
correction remain distinct.

## Deleting selected ordinary content

A checked grapheme-aligned selection in one ordinary direct sole-Text Paragraph can
be deleted with Backspace or Delete. Supported atoms include literal bytes, escapes,
explicit spaces and complete folded ordinary-whitespace sequences. Partial deletion
preserves unselected content and source-aware separator shielding. Selecting all
visible content preserves one persistent Paragraph as `\blankline`, with its
command-start target. The source's suppressed leading/trailing formatting survives.

| Source and selected interval | Result | Final source target |
| --- | --- | --- |
| `abcdef`, [2,4) | `abef` | Text 2/AFTER_PREVIOUS |
| `abcdef`, [0,2) | `cdef` | Text 0/BEFORE_NEXT |
| `a\space\space{}b`, [1,17) | `ab` | Text 1/AFTER_PREVIOUS |
| `a X b`, [2,3) | `a \space{}b` | Text 2/AFTER_PREVIOUS, before shield |
| `Hello world`, [0,11) | `\blankline` | Marker 0/BEFORE_NEXT |
| `   Hello   `, [3,8) | `   \blankline   ` | Marker 3/BEFORE_NEXT |

The explicit range action has no payload. Empty literal replacement is still
unsupported. Complete Unicode domain/endpoint validation, survivor seam rules,
comment and structural boundary refusals remain mandatory. This is not cross-owner
deletion or Paragraph joining. Partial ordinary selected deletion may publish through
the shared finalized DELETE proof when canonical replacement is exactly one owner.
Already-supported fixed-format and hard-break deletions share that proof.
Clearing and wider-region cases retain fallback.

## Clearing a complete mixed fixed-format selection

A checked selection of all visible content of one clean ordinary Paragraph may clear
comment-free Strong/Emphasis leaves together, including nested scopes, ExplicitSpace
and HardBreak atoms. The engine proves complete visible endpoint coverage separately
from same-Text range mapping. The structural stage expands only through complete
comment-free fixed scopes and preserves suppressed ordinary exterior bytes.

| Exact source (line endings shown as escapes) | Exact result | Marker target |
| --- | --- | --- |
| `Hello \strong{world}` | `\blankline` | 0/BEFORE_NEXT |
| `  \strong{Hello} \emph{world}   ` | `  \blankline   ` | 2/BEFORE_NEXT |
| `\r\nHello \strong{world}\r\n` | `\r\n\blankline\r\n` | 2/BEFORE_NEXT |
| `\rHello \strong{world}\r` | `\r\blankline\r` | 1/BEFORE_NEXT |

This is one structural transaction, not a union of per-leaf deletions. Comments,
malformed/configured scopes, invisible empty scopes, Style and opaque/recovery
content are not disposable. Partial cross-owner selection and general replacement
remain unsupported. Existing collapsed final-grapheme admission is unchanged.

## Clearing the final visible grapheme

Collapsed backward or forward deletion in an ordinary direct sole-Text Paragraph
can replace its final visible grapheme with one canonical `\blankline{}`. It preserves
the Paragraph as persistent emptiness, even in a sole-Paragraph document. This is
separate from removing an already selected marker or leaving a vacant gap, and is
neither general Paragraph joining nor undo.

Admission follows current source/view association, the existing ordinary deletion
domain and authentic whole-domain Unicode discovery. The selected cluster must be
exactly `[domain.start + suppressed_prefix, domain.end - suppressed_suffix)`.
A non-boundary caret, invalid UTF-8 anywhere in the relied-on domain, unsupported
owner or merely unrepresentable survivor does not authorize clearing. This route
branches before the ordinary survivor pass because no logical content survives;
all other deletions keep their existing survivor/seam rules. It performs no second
segmentation pass to count characters. A grapheme may contain several scalars and
complete source atoms.

| Source / discovered range | Result source | Final marker target |
| --- | --- | --- |
| `X`, `[0,1)` | `\blankline` | 0/BEFORE_NEXT |
| `A\n\nX\n\nB`, `[3,4)` | `A\n\n\blankline\n\nB` | 3/BEFORE_NEXT |
| `\space`, `[0,8)` | `\blankline` | 0/BEFORE_NEXT |
| `   X   `, `[3,4)` | `   \blankline   ` | 3/BEFORE_NEXT |

The planner supports these owners with or without a neighboring declaration.
Suppressed horizontal and soft-newline formatting bytes survive outside the actual
discovered source range, including harmless horizontal trivia before the document
closer. The emitted marker has its actual whole command origin and no invented Text.
The plan explicitly returns POST_BLANKLINE, never a gap or a byte inside the command.
Typing expands this marker to implicit prose; Enter and subsequent backward/forward
correction use their distinct routes. Clearing preserves persistent emptiness; a
separate Delete on the selected marker removes it.

The structural planner revalidates the visible extent and canonical direct ownership,
and checks immediate ordinary/blank-marker neighbors and retained source trivia.
Content, opaque/unsupported owners, comments and unproved boundaries remain barriers;
no neighbor is skipped. Removal through a comment-bearing command atom initially
refuses rather than losing or moving authored comments. The new bodyless command
cannot capture a surviving Content sibling. No separator or surrounding byte is
rewritten by the admitted clearing transaction.

Visible survivors prevent clearing: deleting X in `a X` retains `a\space`;
deleting one of two explicit spaces leaves the other command. Empty REPLACE_LITERAL
remains unsupported. A complete visible selection in one supported fixed-format leaf
can remove its proven empty envelopes and use the same marker route; an empty leaf
alone does not establish an empty Paragraph. Cross-leaf clearing remains unsupported.

Plans use the common owned finalizer and publication coordinator. The growing
Paragraph-to-marker transaction has canonical presentation fallback and no ordinary
DELETE certificate. Unchanged
owners remain reusable; later certified ordinary edits retain local publication.

## Implemented explicit space

Canonical emitted spelling is `\space{}`. Recognition uses exact, case-sensitive,
unqualified core identity: `\namespace.space`, `\spaces` and longer names
remain generic. There is no alias, count, argument value or valid body form.
`\space(3)` is NOT valid explicit-space syntax in the current language.
Repeat explicit-space commands for several units.

Both `\space` and `\space` are valid. The optional argument list admits
only structural trivia, and attaches only directly after the name. A directly
adjacent body makes the command invalid, including empty `{}`. A body after any gap
stays independent. Names remain maximal, so `\spaceword` is generic.

One valid command contributes exactly one logical U+0020, independently of padding
or physical line position. It is an InlineFlow item, even on its own source line,
and explicitly present content. It is neither measured spacing nor a nonbreaking
space. A space-only body is populated, not a byte-empty body or blank-line marker.

The canonical CST `SPACE` owns the complete actual command spelling and its
ordinary header syntax. Valid lowering emits a distinct `ExplicitSpace` Text
fragment with value U+0020, one whole-command `TEXT_FRAGMENT` origin, and no
secondary origin. Consecutive spaces remain separate fragments inside the normal
Text/Paragraph owner. There is no per-space object, registry, invented literal
byte or SoftWhitespace substitution. Formatting marks retain enclosing suppliers.
The flat and reusable stores preserve the same discriminator, value and origins.

Incomplete or nonempty arguments, unterminated attached trivia and attached bodies
never produce a valid space. They retain `SPACE` syntax and diagnostics, lowering
to InvalidContent with ordered recovery descendants under that owner. Existing
ancestor-delimiter and sibling-recovery rules apply; a missing header token is
not a missing body closer. Opaque strings, comments, Lua own
their bytes; command-looking bytes there never become prose spaces. Authored
Content inside a value remains Content under the existing grammar.

## Presentation and editing

Every canonical presentation consumer gets one U+0020 from the engine. Hosts do
not parse commands. A fragment exposes only its before/after boundaries, with
BEFORE_NEXT/AFTER_PREVIOUS affinities respectively. For `a\space\space{}b`,
the display is `a  b`; source boundaries 1, 9, 17 correspond to display boundaries
1, 2, 3. Both adjoining fragment edges justify the shared boundary; they do not
add a second logical stop. Interior command bytes are not visual caret stops.
Collapsed-caret canonical affinity and separate selection-endpoint mapping remain
unchanged. Checked document ranges can cross Text owners and Paragraphs; each
command validates its own interior domain. Nonempty literal replacement requires
text-only coverage within one supported ordinary Paragraph, including canonical
fixed scopes. Formatting supports its proved multi-Paragraph domain; certified
REPLACE_LITERAL evidence retains its single-LiteralBytes restriction. Multi-fragment
direct Text replacements keep fallback; populated scope-trimming replacements have
separate bounded Paragraph evidence.

In supported ordinary Paragraph Text leaves, typing is admitted on either
edge and between adjacent atoms. Existing literal encoding still escapes supplied
command-looking text, including the characters `\space`. Ordinary Space-key
input uses the shared source-aware literal encoder below. Surviving commands keep their exact source
spelling except for the bounded continuation conversion described below. Collapsed backward/forward deletion uses the existing Unicode stream,
domain proof, survivor-seam validation, source planner and finalized caret. An
isolated space in ASCII surroundings deletes its whole command. Combining marks
can extend its grapheme. Complete visible loss in an eligible ordinary Paragraph
uses the clearing route above; invalid domains, unsupported seams and nested
formatting deletion retain their existing refusals.

Recovery presentation can show a valid space in Text while remaining read-only.
Malformed commands do not acquire writable space endpoints. One-result mapping
uses the existing allocation-free run query, without a document caret map.

Existing INSERT_LITERAL and DELETE proofs cover the tested ordinary space-edge
transactions and publish locally through canonical owner replacement. Unchanged
neighboring Paragraphs containing spaces remain reusable. No space-specific proof
family exists; unsupported transaction/region shapes retain canonical fallback.
Full independent token/CST/authored/profile/view construction remains the oracle.

## Ordinary prose normalization and source-aware input

A maximal contiguous run of ASCII space U+0020 and tab U+0009 already classified
as ordinary prose supplies one ordinary U+0020 atom. SoftWhitespace retains the
physical LF/CRLF/CR spelling of a continuation newline. Paragraph projection combines
these contributions into maximal ordinary whitespace sequences, suppresses them
at its true start/end, and collapses adjacent ordinary
separators across Strong/Emphasis/Style boundaries. It does not merge through
ExplicitSpace, escapes or opaque owners. Blank physical lines still
delimit Paragraphs; parser Paragraph formation is unchanged. Structural indentation, command/argument
trivia, comments, strings, Lua keep their owning semantics.
Non-ASCII whitespace is outside this rule. Existing bytes remain lossless on load/save.

Canonical lowering coalesces contiguous literal source before scanning horizontal
runs, independent of source pieces and lexer/CST leaf boundaries. Lone ASCII spaces
remain identity-mapped inside LiteralBytes, preserving economical simple sentences.
Multi-byte runs and lone tabs become `HorizontalWhitespace` fragments: value U+0020,
complete `TEXT_FRAGMENT` origin, no secondary origin or per-unit allocation. They
are ordinary collapsible content, distinct from ExplicitSpace and SoftWhitespace.
Full/regional lowering and flat/reusable storage share this representation.

For `a      b` (source length 8), the separator has source extent [1,7) and display
extent [1,2). Offsets 2 through 6 are not visual endpoints. Same-Text ranges may
include the complete atom. Source-level transactions remain byte edits; visual
queries never snap an interior source position to an edge. Marks retain their
normal enclosing suppliers, including in read-only recovery presentation.

These are implemented interpretations:

| Source | Logical spaces |
| --- | ---: |
| `a b` | 1 |
| `a      b` | 1 |
| `a<TAB><SPACE><TAB>b` | 1 |
| `a\space{}b` | 1 |
| `a\space b` | 2 |
| `a \space{}b` | 2 |
| `a \space b` | 3 |
| `a\space\space{}b` | 2 |

Literal input expresses intended units. The shared insertion/replacement encoder
uses one raw space followed by N-1 canonical `\space{}` commands for an isolated
run of N input spaces/tabs. If the payload run begins/ends against retained ordinary
whitespace (including a folded newline sequence), adjoins an explicit space, or
would be suppressed at a Paragraph edge, all N units use explicit spelling. Successive Space input through an edge sequence of explicit
spaces continues to emit one command per requested unit. Tabs in literal intentions
also request one separator each; this is not a tab-stop feature. The encoder does
not consume following source whitespace. Ordinary punctuation does not prevent the
continuation rewrite below.

For `test1      test2`, inserting one space at source 5 emits `\space{}` there,
producing `test1\space{}      test2`, caret 13/AFTER_PREVIOUS. Inserting at source
11 produces `test1      \space{}test2`, caret 19/AFTER_PREVIOUS. Both display
`test1  test2`. Subsequent typing uses the returned caret; the original six bytes
remain on their original side. Repeated and multi-space input remain additive.

An already-admitted collapsed insertion beginning with non-horizontal content can
convert the first unit of the immediately preceding contiguous run of canonical
`\space` commands to one raw ASCII space in the same transaction, so the run reads
as the encoder's canonical spelling (one raw space, then N-1 commands). Current Text fragments and their validated complete CST origins
identify the atom; no typing history or raw-source substring search is used. The
current implementation requires a LiteralBytes fragment before the run ending in
visible non-whitespace content in that same Text. It retains explicit
spelling beside any following ordinary/explicit separator or HardBreak (including
through a transparent fixed-scope boundary), after another
non-space atom, at a Text-leading edge, and for noncanonical/header-trivia/comment-bearing
commands. These conservative misses never reject otherwise admitted typing.

For `test\space` plus t, `[4,12)` becomes `" t"`, yielding `test t` and
6/AFTER_PREVIOUS. Inside `\strong{test\space}`, `[12,20)` becomes `" t"`,
yielding `\strong{test t}` and 14/AFTER_PREVIOUS. The raw separator and inserted
content retain that Text's effective marks. The raw byte has its actual literal
origin, not a fabricated ExplicitSpace origin. Repeated intentional spaces remain
distinct: `test\space\space` plus t yields `test \space{}t` (two separators). A trailing space
stays explicit until a qualifying insertion directly touches it. Loading, saving,
waiting and navigation never simplify it. Deleting the final t from `test t`
restores `test\space{}` through existing survivor shielding; retyping t restores
the readable interior spelling without accumulating units.

Conversion reuses the acquired Text context, normal input encoding, prospective
boundary checks and owned finalizer. It performs no additional Paragraph copy or
projection. Its widened, possibly shrinking source edit receives no pure-insertion,
replacement or deletion certificate and currently uses canonical presentation
fallback. Subsequent eligible ordinary insertions retain their existing local path.

When an admitted empty source replacement brings two retained ordinary separators
together, the planner widens through exactly the right separator and re-spells it
as `\space`. Deleting X from `a X b` yields `a \space{}b`, with caret 2 before
the retained shield. Collapsed Unicode deletion still discovers logical graphemes,
validates the whole domain and survivor seam, and deletes whole atomic source ranges.
HorizontalWhitespace counts as ordinary horizontal content for survivor restrictions;
ExplicitSpace remains explicitly present content. Existing Paragraph join spelling
also preserves both retained separators and any requested extra separator. Split
capability restrictions remain in force.

No-op detection compares the finalized source transaction. Replacing six source
spaces with one input space changes source and revision despite equal display;
byte-identical replacement retains publication while adopting its finalized caret.
All encoded bytes are plan-owned. Existing proof predicates remain authoritative:
ordinary eligible insertion/deletion can publish locally; atom/multi-fragment range
replacement and unproved structural/widened shapes use canonical presentation fallback.
No whitespace-specific certificate is introduced.

## Generated command boundaries

Literal source planning validates the finalized emitted suffix before preparing a
plan. A trailing generated `\space{}`, including retained-separator shielding,
must not attach surviving braced Content or a literal group. The planner checks the
byte directly after the suffix with
an allocation-free cursor bounded by the canonical Paragraph, then uses the CST to
identify an actual Content opener. It does not search unrelated owners, reinterpret
opaque braces, or change the grammar. Empty-body routes instead prove that only body
trivia, an ancestor closer or EOF can follow. The join planner applies the same suffix
check after its existing admission and shielding rules.

If that boundary would capture existing Content, the source planner returns
`UNSUPPORTED_STRUCTURED_BOUNDARY` with no plan or source mutation. In `a {b}`,
inserting a space at 2/AFTER_PREVIOUS is unsupported: a generated space directly
before `{b}` is refused rather than risk `{b}` attaching to it. Inserting at 1/BEFORE_NEXT
emits `a\space{} {b}`, whose retained separator keeps `{b}` independent. The same
refusal applies to multi-space/trailing-space replacements and retained separator
shielding when their finalized suffix touches the group. Deleting X from `a X {b}`
is one such source-level refusal; deleting X from `a X{b}` safely yields `a {b}`.
These source-planner shapes do not expand the current visual profile.

Literal text, formatting commands, escaped braces, opaque owners, EOF, ancestor
closers and any retained gap remain safe boundaries. For example, inserting ` x`
at 2 in `a {b}` emits `\space{}x`, producing `a \space{}x{b}` with caret
11/AFTER_PREVIOUS and the original Content still a sibling. Existing join admission
already refuses Paragraphs containing bare Content siblings. Admitted joins still
preserve their separators. An attached SPACE body remains diagnosed and retained;
canonical publication fallback never authorizes an unsafe source transaction.

## Paragraph projection and content-side carets

Ordinary horizontal prose whitespace and soft physical newlines form maximal
semantic sequences. Each sequence collapses to one separator in Paragraph
interiors, contributes zero at true Paragraph start/end, and remains losslessly
present in source. This is a Paragraph rule, never an independent trim of each
Text or formatting body. `Hello \strong{ world }` displays `Hello world`;
`Hello \strong{ world } tail` displays `Hello world tail`. The first ordinary
separator supplies the surviving separator's marks and provenance. Suppression
walks the complete Paragraph's inline profile. ExplicitSpace always contributes
one editable unit, including inside formatting at either Paragraph edge.

Authored fragments and whole origins remain unchanged. Profile events record
source prefix/suffix suppression and a same-Text ordinary suffix extent. Flat and
persistent views omit wholly suppressed fragments and clip the visible part of
a LiteralBytes run. The surviving supplier records extra source bytes and the
number of wholly suppressed following fragments; its final visual edge covers
that extent. A partly suppressed following literal retains its own visible run. No hidden-space
fragment kind, authored allocation or zero-width visual atom is introduced.
Queries still validate complete relied-on literal UTF-8, including hidden bytes.

For `   test`, visual offset zero maps to source 3/BEFORE_NEXT, never 0, 1 or 2.
For `test   `, the visual end maps to source 4/AFTER_PREVIOUS, never a trailing
source position. These content-side boundaries govern collapsed carets and range
endpoints. Hidden bytes have no selectable character or separate visual stop.
Typing X yields `   Xtest` or `testX   `, preserving formatting bytes. Space yields
`   \space{}test`, caret 11/AFTER_PREVIOUS, or `test\space   `, caret
12/AFTER_PREVIOUS. Repeated Space emits repeated commands, with the next carets
19 and 20 respectively. A literal replacement's intended leading/trailing spaces
use the same shared encoding path. Literal command-looking input stays escaped.

Unicode deletion validates the entire source domain while excluding suppressed
bytes from grapheme discovery. Outward Backspace/Delete at these visual edges
cannot consume formatting bytes. If removing visible content would suppress a
surviving ordinary separator, bounded shielding preserves its unit explicitly:
`a X` becomes `a\space`, caret 9/AFTER_PREVIOUS; `   X a` becomes
`   \space{}a`, caret 3/BEFORE_NEXT. Unsupported Unicode seams remain refused.
Only complete visible loss, certified by final-grapheme discovery or selected-range
validation, uses the ordinary Paragraph clearing
route; generic empty replacement remains unsupported. Explicit edge-space deletion
removes its whole command, creating a blank marker if it was the final grapheme.
Generated-command boundary validation still refuses Content capture before commit.
A source-only empty Text replacement at a coalesced formatting-neighbor seam is
unsupported when its separator spelling would require coordinating another Text.
This pre-commit refusal neither broadens visual formatting deletion nor silently
merges surviving units.

A Paragraph containing only ordinary whitespace retains its authored
fragments, but the current visual profile explicitly reports HORIZONTAL_ONLY
unsupported and provides no insertion target. It is not a blank-line marker.
Grammar-classified blank lines remain structural. Ordinary Enter START/END and correction use the content-side endpoint
while preserving the source formatting outside it.

Projection is recomputed for the affected Paragraph, with independent full
construction as oracle. Existing certificates are unchanged; unproved growing
shields or changed projection shapes use canonical presentation fallback. Unchanged
neighbor owners, including suppressed whitespace, retain reusable storage/sharing.

## Folded sequence endpoints and editing

`Hello   \n    world` has 18 source bytes. Its ordinary sequence is [5,13),
projecting to one separator at display [5,6). BEFORE resolves to source 5;
AFTER resolves to 13, immediately before `world`. Positions 6 through 12 are
exact visual misses, with no snapping or hidden stops. This also applies when
the supplier is an isolated raw space at the end of a LiteralBytes fragment.
Individual authored origins remain exact; the projection extent is derived state.
Queries validate consecutive same-Text fragments and complete relied-on literal
UTF-8, including a literal whose initial space participates in the sequence.

Typing X at these two sides produces `HelloX   \n    world` (caret 6) or
`Hello   \n    Xworld` (caret 14). Space produces
`Hello\space   \n    world` (caret 13) or
`Hello   \n    \space{}world` (caret 21), with AFTER_PREVIOUS affinity.
Repeated Space emits repeated commands, without input history. Backspace after or
Delete before the separator removes [5,13), yielding `Helloworld`, caret
5/AFTER_PREVIOUS. Selecting the separator and replacing it with X yields
`HelloXworld`, caret 6/AFTER_PREVIOUS, through the existing source planner.
Newly grouped selections have no replacement certificate and use canonical view
fallback. Existing proven operations retain their publication gates.

Across fixed formatting, the first ordinary contribution still supplies marks.
A group extent never crosses Text/formatting ownership. For `Hello\n\strong{ world}`,
the outside separator's AFTER side is source 6, before the command; the marked
word's BEFORE side is source 15, after its suppressed initial space. These are
existing formatting-side positions, not additional characters or permission to
select/delete across owners. An arbitrary suppressed source position is a miss.
A Text-only literal insertion/replacement that cuts such a shared sequence at
its owner edge is refused with `UNSUPPORTED_STRUCTURED_BOUNDARY`: otherwise the
edit could expose a hidden ordinary contribution in another Text. This is checked
against canonical neighboring syntax before source commit; it does not move input
across a formatting wrapper. Typing before the complete sequence remains admitted.
Style also preserves paragraph-wide collapse; this grants no cross-owner editing
permission. ExplicitSpace always survives and separates ordinary
sequences: `Hello\space\n    world` displays two spaces. Edge ordinary
sequences disappear while explicit units remain.

Unicode discovery streams each consecutive same-Text ordinary sequence as one
scalar with its complete source extent, retaining whole-domain validation and
existing survivor/ownership refusals. Source-level seam shields account for the
whole retained ordinary sequence. Generated-command boundary validation remains
mandatory; a suffix directly touching sibling Content or a literal group is refused
before commit.

## Executable contracts

Parser/lowering witnesses live in `test_parser.c` and `test_lowering.c`;
`test_authored_update.c` covers command transitions and reusable/fallback histories.
`test_editor_caret.c` independently asserts 1/9/17 source boundaries, 1/2/3 display
boundaries, atomic affinities, absence of interior stops and formatting provenance.
`test_paragraph_start.h` cover gap discovery,
exact Enter/materialization histories, separator composition and failure recovery.
`test_blankline.h` covers marker topology, source plans, malformed/opaque controls,
fragmented/compacted origins, canonical equality and detached/failing plans.
`test_editing.c` and `test_generated_space_boundaries.h` cover detached owned payloads,
exact safe transactions, pre-commit boundary refusals and retained CST/authored siblings. `test_editor_action.c`,
`deletion_publication_witness.h` and `test_editor_view_persistent.c` cover Unicode
refusals, exact edits, canonical oracles, genuine local publication, unchanged
neighbors, old snapshots and allocation/retain failures. `test_editor_view.c` keeps
recovery read-only. `test_editor_session.c` and the ordinary application browser tests exercise current
returned targets, actual pointer hit-testing and trusted input.
The independent full-pair Unicode adapter includes explicit-space survivors and
combining/seam controls. See [VALIDATION.md](VALIDATION.md) for acceptance gates.

## Fixed formatting and editing

Strong/Emphasis remain transparent to Paragraph whitespace normalization.
Leaf deletion uses that same projection for Unicode boundaries across scopes; it
does not trim each wrapper as a separate Paragraph. Proven empty canonical envelopes
may be removed, with surviving visible separators protected explicitly. Hidden
formatting and authored comments are not disposable whitespace. Enter can split
comment-free fixed scopes around an outer Paragraph separator, preserving marks.
See [the editing contract](EDITING_CONTRACT.md#fixed-format-paragraph-leaf-editing)
for the admitted domain, exact boundaries and retained refusals.

## Vacancies

Canonical gap facts do not create semantic Paragraphs. Raw blank source lines affect neither
visible blank paragraphs nor paragraph spacing.

## Derived line spacing

[Justification](JUSTIFICATION.md) consumes final composition display clusters and
traces ORIGINAL SPACE back to itemization's ordinary/explicit kind. At a soft-wrap
line edge it suppresses the maximal ordinary-space suffix by an explicit layout
advance adjustment, recomputing whole measurement fragments with exact rounding.
It preserves display bytes, source/provenance and glyphs. Explicit `\space` is
never automatically suppressed. Replacement/insertion SPACE is generated material
and follows caller spacing policy. Only whole-cluster U+0020 qualifies; no new
Unicode whitespace interpretation is introduced. Stretch/shrink is caller policy,
not a change to Paragraph whitespace normalization. Final/forced lines remain ragged.

## Explicit generated Content realization

Construction retains literal bytes. The bounded native consumer uses this same ordinary
collapse, first-contribution and edge-suppression policy. Generated LF/CRLF/CR supply
soft or real blank-line separation across adjacent Text runs and transparent wrappers;
newlines do not become HardBreak commands. Other C0 controls and DEL refuse in this
consumer. Command/comment/math-looking bytes remain literal. Authored inputs supply
already parsed atoms and paragraph events; source/header/comment gaps are not rescanned.
See [the realization contract](CONTENT_VALUES.md#generated-whitespace-and-paragraphs)
for occurrence mappings, explicit receiving context and finite expansion limits.

## Explicit document assembly

Returned command Content participates once in its receiving flow. An invocation
is neither a separator nor a box; empty output between ordinary spaces collapses
through to one separator. Native assembly preserves actual outside blank lines
and soft newlines across contextual standalone calls. Setup/configuration interiors
and comment interiors never supply invented blank lines. The shared reducer keeps
first-supplier context and suppressed mapping pieces across all these boundaries.
See [DOCUMENT_EVALUATION.md](DOCUMENT_EVALUATION.md).

## Native persistent empty Paragraphs

Canonical authored core `\blankline{}` is admitted through evaluated Content without
a Lua callback. Its PERSISTENT_EMPTY itemized Paragraph retains the authored marker,
occurrence, exact command WHOLE origin and inherited typography context. It contributes
zero logical bytes, items, mappings, shaping scalars and glyphs, while the ordinary
linebreak/composition/geometry path produces one normal strut-only line. Block spacing
and pagination apply; paint emits no draw or text. Consecutive markers are distinct
Paragraphs even at the same logical offset. Ordinary accidental empty text Paragraphs
are still discarded; arbitrary source blank lines remain separators, not markers.

Under unique `doc.forward` permission, the native editor exposes one blank stop at the body's left edge.
Edge Enter uses persistent markers. Marker
Enter/typing/directional correction reuse scoped source planners; LF/CRLF/CR belongs
to the native session. Empty supplied Content has a proved GAP target
([FORWARD_EDITING](FORWARD_EDITING.md#source-backed-vacant-supplied-content)) and an empty story has its transient caret line.
See [FORWARD_EDITING.md](FORWARD_EDITING.md) for authority and relocation.
