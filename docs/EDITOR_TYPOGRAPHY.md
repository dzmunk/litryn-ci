# Source-owned typography

The document, story and paragraph styles, local scopes and editor use one native composition settings
record. The editor composes with the selected settings during input and proof;
there is no separate quality upgrade. Source bytes and the shared journal own
all changes. Parsing and nonexecuting settings queries never evaluate Lua.

## Settings and defaults

A style, the document's style or a `\block` writes composition properties flat among its
options: `\style(body, objective: fit-first, align: justify, scoring: (auto-hyphen-penalty: 50))`
requests behavior explicitly. The objective is optional and defaults to fit-first. An
unknown field or value is refused at its own bytes, and Open does not rewrite files. Field
names and units are below; [writing direction](#writing-direction)
says how alignment follows the text.

| Field | Values | Default |
| --- | --- | --- |
| objective | fit-first, score-only | fit-first |
| alignment | start, justify, center, end | start |
| hyphenate | false, true | false (decided: true where the language has patterns, pending; [ROADMAP](ROADMAP.md#open-decisions)) |
| word-spacing | (min, desired, max): whole-percent Ratios of the natural space, each 50%–200%, min ≤ desired ≤ max | 80% / 100% / 133% |
| glyph-scaling | (min, desired, max): Ratios of the natural glyph advance, to 0.0001%, each 98%–102%, min ≤ desired ≤ max; desired only 100% | 100% throughout (off) |
| letter-spacing | (min, desired, max): signed Ratios of the face's own space, to 0.01%, each -5%–5%, min ≤ desired ≤ max | 0% throughout (off) |
| protrusion | false, true | false |
| scoring | closed record below | line penalty 10, other coefficients 0 |

There is no line-breaking field: optimized is the only line breaker, so a field whose one
value offers no author choice was removed, and spelling it receives a located refusal. Every
remaining field offers more than one value.

Every value's kind, range and basis is in the [value matrix](VALUE_MATRIX.md). Optical margin
alignment (`protrusion`) uses the punctuation table below.

### Justification ranges

Every line is first set at the desired values (InDesign's model): each word space at its desired
word spacing and each pair of eligible letters with its desired letter spacing, in justified,
ragged, centred and end-aligned paragraphs alike, on soft and final lines. A justified line then
takes the width it still lacks or has too much from three ranges (LANGUAGE_12 §6), each its own
contribution in this order: word spacing, then glyph scaling, then letter spacing in the width still
left, each from its desired value toward its max or min.

```
word-spacing:(min:75%,max:150%),
glyph-scaling:(min:99%,max:101%),
letter-spacing:(min:-0.4%,max:0.8%)
```

- `word-spacing` is a share of each eligible space's native original advance.
- `glyph-scaling` widens or narrows each eligible glyph's advance; it is not a variable-font axis.
- `letter-spacing` is a share of the face's own U+0020 advance at the run's size, unexpanded
  (InDesign's basis), added between each eligible pair of clusters of one face and size. Each
  side's capacity is rounded once from the rounded space: round(round(space × size / upem) ×
  share). A face without U+0020, or a host that supplies no face metrics, gives no capacity. It is
  not fixed letter spacing, which is the text property `tracking` below.
- A range whose min and max equal its desired value adjusts nothing: glyph scaling and letter
  spacing are off by default.

Each range is a record of `min`, `desired` and `max`, and every record merges by name with the
one it overrides: a part writes only itself, and an unlisted part keeps the value it inherits from
the next supplier (local, paragraph style, story style, document, then the engine default above).
Each part lies within its range's bounds (word spacing 50% to 200%, glyph scaling 98% to 102%,
letter spacing -5% to 5%), and the merged record keeps min ≤ desired ≤ max. That order is checked
after each supplying record merges, so every style along a cascade is itself a valid record: a
record that leaves it broken is refused, located at the part it wrote (its min or max past the
desired value, else its desired value), with every part of the merged record in the explanation:
`composition `word-spacing.desired` must keep min <= desired <= max; here min is 80%, desired 140%
and max 133%`. A record that moves desired past an inherited bound writes that bound too:
`word-spacing: (desired: 150%, max: 200%)`. A part written twice in one record is a conflict.
Desired glyph scaling other than 100% is not built: any other value is refused, located at the
value, as `the Ratio 100%: desired glyph scaling other than 100% is not available yet`.

Desired spacing is exact and its own term. A word space (a cluster displaying one U+0020, not a
tab) takes its desired word spacing less 100% of its natural advance, round(natural × |desired −
100%|), signed, where natural = round(design × size / upem), except a space suppressed at the end
of a soft-wrapped line. A cluster and the next of its line, in logical order, take the desired
letter spacing once, after the first, when both are eligible (Latin, shaped left to right, from the
source as written, not a word space, a tab or a drop cap's letter, with a positive advance) and
share face, units per em, size and amount; the amount is round(round(space × size / upem) ×
|desired|), signed, from the face's own space as for the range. Composition adds both to each
line's natural width, so line breaking, tab stops, the optimizer's line index (prefix sums in the
flow engine, constant time per line) and every service measure them; justification, glyph scaling
and residual letter spacing work on the width they leave, with capacities measured from the
desired value: round(natural × (max − desired)) and round(natural × (desired − min)). Glyph geometry
keeps them apart as each cluster's `desired_word_space` and `desired_letter_spacing`, and checks
their sum against the line's. A reshaped piece (either side of a hyphenated word) carries its own
desired sum and its first and last clusters' letter classes, so the index joins it to the original
text around it, a pair across each seam, as composition does; width and flow retirement stay off
where some desired letter spacing is negative, as with negative tracking, and the retirement gain of
a prepared piece is not used where desired spacing is set (that segment searches completely).

Inline maths (LANGUAGE "Maths") adds its own term to a justified line's capacity: each cluster
of a formula holding stretchable spaces (TeX's medium and thick spaces of its outermost list) is
one opportunity of its own kind, whose stretch and shrink are TeX's (`\medmuskip` 2mu and 4mu,
`\thickmuskip` 5mu and none, each space's rounded once at the text's size), never the spacing
policy's. The line's `math_stretch` and `math_shrink` record that part of its totals; badness,
the optimizer and the line composer read the totals, so a line of maths is as adjustable as TeX
makes it. Word spaces and maths spaces take the width the line lacks or has too much in one pass,
each in proportion to its capacity (TeX's one glue ratio), and glyph geometry keeps the maths'
share as its cluster's `math_glue_delta`, apart from `word_space_delta`; within a cluster the
share is split among its spaces the same way (`litryn_math_glue_shift`), and its glyphs and rules
after each space move by what the spaces before them took. Glyph scaling and letter spacing never
reach a maths cluster. A space a break discards is never adjusted.

Min and max do nothing in a paragraph that is not justified: under `align: start`, `center` or
`end` they are accepted and inert, and changing them changes no line; the desired values set every
line of every paragraph.

### Fixed tracking

`tracking` is a text property, not a range: fixed letter spacing as an em length of the text's
own size, from -0.1em to 1em (LANGUAGE "Named styles" and the value matrix). Each run resolves it
once, round(materialized size × em), and it follows each tracked cluster: one with a glyph
advance, other than a word space (U+0020), a tab or a drop cap's letter, and other than its line's
last tracked cluster in logical order. Composition adds it to each line's natural advance, so line
breaking measures it, and justification, glyph scaling and letter spacing work on the width it
leaves: word spaces stretch around it, glyph scaling never scales it, and residual letter spacing
adds its own term beside it. Glyph geometry keeps it as each cluster's `fixed_tracking`, after a
left-to-right cluster's glyphs and before a right-to-left one's, apart from `shape_advance`,
`word_space_delta` and `tracking_delta` (the residual letter spacing). A cluster's extent
includes it, so carets, hit regions, selection and underlines treat it as the letter's own space.
The optimizer's line index adds it in constant time per line from prefix sums of the amounts and
the last tracked cluster before each cluster, and reshaped patches (a hyphenated word's parts)
carry their own sums, so tracked lines take the same index routes as untracked ones. Width
retirement and fit-first's flow retirement assume that lengthening a line only widens it, which
negative tracking breaks (the line's last letter gives its spacing back as the line grows): where
any text asks for negative tracking they stay off and the search is complete, as with glyph
scaling, so very long hyphenated paragraphs with negative tracking can exhaust the search
allowance.

Planners write one part at a time. Setting a part writes it in the scope's own record, adding the
record with that one part when the scope has none; resetting a part removes only that entry (the
last one leaves the empty record `()`, and a comment-bearing record keeps its comments). No planner
copies an inherited value into the child. Glyph-scaling parts are exact Ratios stored natively in
parts per million, letter-spacing parts in hundredths of a percent and word-spacing parts in whole
percents, so a finer value refuses, never rounds.

Eligibility is independent of spelling: glyph scaling and letter spacing admit only proved
compatible original Latin left-to-right
clusters with supplied static fonts in justified soft lines; optical margin
alignment admits only the fixed punctuation table. Other scripts and edges are
ineligible (not adjusted), which is distinct from an operational callback error. Hyphenation requires an audited
resource for the actual language (currently en-us and da); unavailable resources
are reported without substitution. Language remains a text style property.

Composer is the paragraph or line-oriented choice in story/paragraph defaults.
Placement constraints (keeps, widows/orphans and explicit transitions) remain in
the paragraph record. Runtime allowances are separate safety policy, per sizing or composition
operation and cumulative across its paragraphs: 16,384 candidates, 65,536 states, 262,144 edges and
4,096 materializations, plus 2, 4, 32 and one quarter of those for each source byte. Search work
grows with the text, so a fixed total refused any long enough document whatever its typography; the
worst measured ordinary work is about 0.3, 0.7, 4 and 0.04 per byte, so the proportional part leaves
about eight times that and still bounds the whole publication. Settings never expand or reset these
bounds. In unequal measures, fit-first stops extending a line once it overflows at a shape-safe
break, while a path without overflow exists; otherwise the complete traversal runs. An article four
times over through 3in and 5in frames takes 6,806 edges instead of 285,602, with the same selection
as the complete search.

### Inline objects

An inline object (a sized `\group` in its line, LANGUAGE_12 §5) is one item of its paragraph's
text, U+FFFC, shaped as a run of its own: one cluster flagged as an object, a space's glyph of its
text's font that advances nothing. Its advance is its width, exactly (each width sum reads its
run's `object_width`: the line search's index counts its run one unit of that magnitude, the
composer and glyph geometry take it as a tab's stop advance is taken), kept whole at a line's end;
it takes no word spacing, fixed or desired letter spacing, justification stretch or glyph scaling
(inline maths' own spaces stretch: "Justification ranges"),
and a break is shape-safe at both its edges. Line geometry gives its fragment its height above the
baseline and no depth, so its line is as tall as the larger of the strut and the object. The
search's index certifies a line holding one as any other: its width from the object's advance, its
height from the object's box (maths' depth too), so beside a wrap or in columns its lines are not
composed for each place the search reaches ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#interactive-safe-edge-engine)). Its size and picture are in
the shaping signature and the plan's input key, so plans and shaped paragraphs are reused only
while they are the same. Right-to-left objects are refused where they stand.


## Writing direction

The maintainer decided on 29 November 2026 that direction is authored, `direction: ltr | rtl`, as
LANGUAGE_12 §6 says; that supersedes this section's former decision that it has none, and is
pending ([ROADMAP](ROADMAP.md#open-decisions)). Today direction comes from the text and has no
authored setting. A paragraph's base direction is the
Unicode bidi algorithm's, from its first strong character; shaping and line order follow the same
final levels, so a right-to-left paragraph with embedded Latin reads correctly.

- `start` and `end` are logical: `start` is the right edge of a right-to-left paragraph and `end`
  its left edge. `center` is symmetric. `justify` fills the measure in either direction.
- An empty paragraph has no strong character, so it is left-to-right: its `start` caret is at the
  left edge, and center and end place it as they place any line.
- The caret, selection and hit regions use native edit geometry in both directions.
- PDF text in a line runs left to right as PDF text does, and readers apply bidi to it.
- A split paragraph's lanes (`split`, LANGUAGE "Split paragraphs") follow its direction: the first
  lane is at the column's left in a left-to-right paragraph and at its right in a right-to-left
  one; each lane sets its lines as a column of its width, `start` at that lane's start edge.
- A paragraph spanning fewer columns than its frame has (`span: 2`, LANGUAGE "Spanning
  paragraphs") stands from its start edge: across the first columns in a left-to-right paragraph
  and the last in a right-to-left one. Its lines are as wide as the span.
- The baseline grid (`baseline-grid`, LANGUAGE "Baseline grid") is the same in either direction:
  grid lines run down each frame from its columns' top, and an aligned line's baseline stands on one.
  **View → Baseline grid lines** draws them in the editor, across each frame's inset box (none on a
  frame set along a path): screen-only, no hit surface, never in Source, history, the PDF or the
  proof.

Not supported: an explicit `dir:` or overriding base direction, vertical writing, list markers on the
right of a right-to-left item, and mirrored page or frame insets. Optical protrusion's fixed table is
Latin. `litryn.composition_output` witnesses Hebrew start, center and end against left-to-right text,
and extraction order. Arabic joining is the shaper's and has no bundled test font.
## Which choices stay

Ordinary documents set none of these. `objective` stays because its two values are different
intents: `fit-first`, the default, ranks overflow first and is what a report wants; `score-only`
minimizes classic demerits alone, for a setter comparing against that tradition. It still can exhaust
the allowance on long text, because nothing lets it stop extending an overfull line, and it refuses
with that named. The glyph-scaling and letter-spacing ranges stay because they state a real press
decision in units a setter already uses (InDesign's), and each has an effect a witness can see. Neither appears in an
introductory form, and neither needs knowledge of search allowances.

## Supplier order and the four states

A composition value comes from the nearest of, in order: a `\\block`'s own option (`\\block(hyphenate: false){…}`),
the paragraph's named style and its bases, the story style and its bases, the document, then
the engine default. The native heading look and the `for:` styles of headings, captions, lists and contents
apply when no such style is declared. Placement fields (`leading`, `before`, `after`, `break-before`,
`keep-with-next`, `orphans`, `widows`) follow the same named-style then story-style chain; the
indents (`start-indent`, `first-indent`, `end-indent`) come from the paragraph's own style chain
and its `for:` styles only, as does `first-line-style`, whose named style's text properties set the
first line as composition breaks it (first-fit at its own measure; the line's break enters the
shaping's signature and the plan's key, and the source holds no formatting). The first indent gives a paragraph's first line its own
measure (the indent's plus the first indent's, signed); every later line shares the other, so a
paragraph's breaks still depend on its measure alone and its plan moves with it, unchanged, in a
uniform story ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#width-retirement)). A relative text size resolves against its actual enclosing context, never
against the root. The paragraph box (`fill`, `stroke`, `corner`, `inset`, `box-width`) has no
story or document supplier: a `\block`'s own option, its named style chain, then its `for:`
styles, and a block's box encloses the paragraphs inside it. Its left and right insets narrow
the paragraph's measure and enter its plan's key apart, its top and bottom insets are spacing
inside the box, and its paint is derived at every composition
([AUTHORING](AUTHORING.md#the-paragraph-box)).

These states are distinct in source, in the scope query and in the inspector:

- **Inherited**: no local field; the query names the supplying scope and its record.
- **Explicit, equal value**: a local field equal to its parent stays that scope's own record.
- **Disabled**: `off` at this scope, with that scope as supplier.
- **Reset**: the local field is gone, so the next supplier answers again.

Applying a style, editing a shared definition and overriding one paragraph are separate
actions: **Apply a style...** changes which style a paragraph names; **Shared style** in the
paragraph editor changes the declaration for every paragraph using it; **This paragraph only**
writes a local override.

## Layout explanations

**Why here?** and `litryn compile --explain` report what composition recorded, on explicit
query. Nothing is inferred from final geometry, and a keystroke records only the composer's
own floors. For a paragraph they name:

- a keep group moved by `keep-with-next`, `orphans` or `widows`, with the paragraph whose
  constraint failed and its line minimum;
- a declared `break-before` transition;
- the preceding region having no room for this line;
- overset, as `region-ran-out` (the story's frames ended and it has no flow),
  `line-taller-than-region`, `flow-limit` or `search-exhausted`, from the flow outcome;
- every record that supplied each composition value, nearest first, and which style or role
  default supplied each placement field, with source links.

Each answer is detached observation over the current adopted publication and grants no edit.
A search-exhausted composition produces no publication, so its explanation is the existing
located refusal rather than a list of events.

## Objectives, scoring and deterministic selection

Fit-first minimizes total positive horizontal overflow lexicographically before
summed demerits. Score-only compares summed demerits without the leading overflow
criterion and currently requires Justify. Both then compare automatic discretionary
count, all discretionary count, line count and predecessor order. Fit-first does
not guarantee a fitting result. Horizontal overflow is distinct from story overset
and continuation-page count. Neither objective bypasses constraints or preflight.

The two authored scoring coefficients are exact nonnegative integers from 0 through
1,000,000. Unknown fields, duplicate fields, fractional/unit-bearing values and
out-of-range values produce located diagnostics. The record is immutable after
resolution and both coefficients participate in selected-plan reuse identity.

| Scoring field | Default | Native contribution |
| --- | ---: | --- |
| `line-penalty` | 10 | Squared together with line badness |
| `auto-hyphen-penalty` | 0 | Squared at a selected automatic discretionary, and at a selected authored one (`\-`), as in TeX |

A break inside inline maths (LANGUAGE "Maths") carries TeX's own penalty, which no field spells:
700 after a binary operator, 500 after a relation, squared at a selected break there as a
discretionary's penalty is; it is no discretionary (it counts in neither discretionary count nor
in the double- and final-discretionary terms). The first-fit composer breaks there as at any
opportunity; the space after the operator is suppressed at the line's end as trailing word spaces
are, and is then never stretched or shrunk (unbroken, it stretches as the maths' other spaces do:
"Justification ranges").

The formula's other terms have no spelling. The engine fixes each at zero, so naming one in
`scoring` is a located refusal:

| Term | Value | What it would contribute |
| --- | ---: | --- |
| `fitness-demerits` | 0 | Added when adjacent fitness classes differ by more than one |
| `consecutive-hyphen-demerits` | 0 | Added for adjacent discretionary endings |
| `final-hyphen-demerits` | 0 | Added when the terminal candidate follows a discretionary |
| `expansion-cost` | 0 | Multiplies separately computed expansion badness |
| `tracking-cost` | 0 | Multiplies separately computed residual-tracking badness |

`src/paragraph_optimizer.h` keeps them as request fields: its numerical tests prove the formula's
terms directly, and no source reaches them.

Line badness is the existing capped integer cubic of required adjustment divided
by available capacity, using a floored 16-bit fractional ratio, capped at 10,000.
For start alignment, soft-line shortfall uses the fitting measure as denominator.
Underfull final/forced lines have zero shortfall badness and remain ragged.
Overfull terminal lines do not acquire fictitious adjustment capacity. All squares,
products, cumulative scores and overflow sums are checked; arithmetic overflow
refuses the operation without publishing partial output. A penalty discourages a
choice; none of these fields establishes a hard consecutive-hyphen maximum.


## Source scopes and checked edits

Document defaults are overlaid by a story's named style chain, base to leaf.
The resolver retains each field's exact source supplier; a local off is distinct
from an absent override. Named declaration set/reset operations change only the
actual declaration, preserve unrelated bytes/comments/endings, and use one native
transaction. Reset removes the local field; deliberate equal-to-parent values stay
explicit. Cyclic styles and invalid combinations refuse.

Paragraph scopes now resolve the same immutable composition record before search:
engine defaults → document → story style chain → paragraph style chain → explicit
local composition. `\block(Body,hyphenate:false){...}` sets a
local override; `\block(...){...}` is an anonymous paragraph scope.
A block without composition options inherits while retaining paragraph boundaries. Character
`\format(name)` scopes never change paragraph composition and refuse a composition property. Nested paragraph scopes retain their explicit refusal.

The nonexecuting native scope resolver returns each effective value, its supplying
record and its engine/document/story/paragraph/local scope. Equal explicit values
retain their supplier. These observations grant no edit authority. Search, ordinary
replay, adjustments and selected-plan reuse consume the effective paragraph values;
no source offset or old reader is retained by reuse.

Generated Content mirrors the source surface: `doc.block({style='Body',body=...})`
is the paragraph scope and `doc.format({style='Lead',body=...})` applies text
style only; `paragraph=` on `style` refuses. Names must resolve to current declarations.
A generated block's `composition=` is a table of the same record, with the same admission
([generated vocabulary](CONTENT_VALUES.md#generated-native-vocabulary)).
The constructor only copies bounded names, values and Content; realization performs the
same native resolution. Source-backed forwarding retains its proof, while generated
text has no invented inverse edit.

The contextual paragraph inspector shows the effective named style, alignment and
hyphenation at a native caret, with supplying scopes and explicit inheritance reset.
A caret or partial selection expands only after the native owner proves the full
nonempty paragraph. One local override changes that paragraph's header; it never
changes the story defaults. Multi-paragraph queries show mixed values/suppliers;
local mutation currently requires one paragraph. Blank markers, generated output,
multiple paragraphs inside one Style scope and ambiguous forwarding remain refused.

Styles separates Apply style from Edit shared style. The advanced typography editor
selects a paragraph or named declaration and exposes labelled adjustment/scoring
fields, effective suppliers, inheritance reset and invalid combinations. Shared-style
queries use document defaults; selected-paragraph queries include the actual story
context. Inherited base-style values are distinguished from local declaration values. The ordinary
inspector stays compact. Queries use the existing session read barrier, preventing
an observation from racing a source change or publication request.

**Create an editable document preset** initializes Book body, Narrow column or
Display heading as an ordinary `\style` declaration in one Undo step.
An existing name refuses. Font family inherits the document's exact resource choice;
font size, language, paragraph constraints and composition/scoring values are explicit.
No preset ID or algorithm mode is stored. Edit its fields, then apply the named style
to a paragraph or story. Book body uses 11/14pt size/leading, word spacing 75% to 150% and
hyphen penalty 50; Narrow column uses 10/13pt, 75% to 175% and 25. Both justify, automatically
hyphenate, scale glyphs from 99% to 101%, set letter spacing off (0% to 0%) and use optical
alignment. Display heading uses
24/28pt, Start, hyphenation off and keep-with-next. All use fit-first.

Document Typography remains the document-default editor. Its advanced section
contains objective/scoring; literal document initializers and record reset remain
separate from named presets. A failed layout preserves source, Undo and Save.
Comment-bearing whole-record replacements refuse rather than flattening source.

The exact optimizer and exhaustive numerical/flow oracles remain independent of
the interactive path. Native setting queries and the checked SDK use the same
source planners. The current wire carries both scoring values and the source
origins of the 16 composition fields (named by `compositionFields` in
`protocol/editor_app.json`); matching worker/app assets are mandatory. Neither geometry nor queried
values grant mutation authority.

## Optical fitting decision

Optical fitting belongs to a shared per-line native fit analysis used by exact
candidate evaluation and selected replay, before word spacing, glyph scaling and letter spacing. It
must not be implemented as a post-SVG correction. Composition retains the body measure; justification owns each line fitting target,
paragraph scoring consumes that target, and glyph geometry owns physical origin. Legacy NULL behavior remains independently tested.

Implemented stable Latin edge table (fractions of the actual unexpanded native
edge cluster advance, rounded down in Q31.32):

| Display scalar | Physical left allowance | Physical right allowance |
| --- | --- | --- |
| U+0022, U+0027 | 1/4 | 1/4 |
| U+0028, U+005B, U+007B, U+2018, U+201C | 1/4 | 0 |
| U+0029, U+005D, U+007D, U+2019, U+201D | 0 | 1/4 |
| U+002C, U+002E | 0 | 1/2 |
| U+003A, U+003B, U+0021, U+003F | 0 | 1/4 |

These are the implemented table values. Independent integer table and line-origin
tests pin them. They are part of the current layout rules identified by the layout
inputs of the portable layout profile; changing stored appearance changes that
identity and requires reviewed typography evidence, not a source selector.
Eligibility requires actual composed display bytes, one complete scalar/cluster,
proved nonjoining Latin/Common punctuation, supplied static font identity, physical
edge order after bidi and suppression, positive unexpanded advance, and no signed
backtracking geometry. Glyph IDs never identify punctuation. Unsupported edges
have explicit ineligibility; an admitted callback's operational error is fatal.

For a soft justified candidate with body measure W, derive P_l/P_r from those
stable pre-adjustment facts once. Use T = W + P_l + P_r for both score demand and
ordinary spacing replay. Glyph scaling and letter spacing consume that same residual in order.
Validate final edge bounds against the stable allowances without iteration or
reoptimization. The versioned fractions leave headroom under the maximum 2%
contraction, including a single cluster with both allowances. Any unproved bound
refuses; it cannot silently zero an admitted allowance.

Publish distinct immutable facts: body measure W, fitting target T, logical final
advance L, optical advance L - P_l - P_r, residual T - L, and physical origin.
For a justified soft line the origin is -P_l. Capacity exhaustion retains a real
residual/overflow; no exact fill is fabricated. Ragged final/forced/start lines
align only the Paragraph's base-direction start edge: LTR origin -P_l; RTL origin
W - L + P_r. Their opposite edge has no flush-fitting claim. Empty/blank lines
have no punctuation allowances and retain their existing marker placement.

Apply physical origin exactly once in glyph geometry to positional fields; then
existing display capture adds body/paper translation exactly once. Advances,
ratios, metrics, mappings and borrowed lower owners remain unchanged. Inspection
cells, stops, selections, overflow and input-interface positioning must derive
from the same translated geometry. Packet v12/ABI11 retains its field meanings: copied positions already express the
new geometry, and fitting diagnostics belong only to the private app protocol.

Independent numerical oracles include W=100, P_l=2, P_r=3: a filled logical
advance 105 has origin -2 and optical width 100; a capacity-limited advance 103
has residual 2 and optical width 98. With body_left=7 the paper origin is 5.
A ragged L=60 RTL line with P_r=3 has origin 43 and optical right edge 100.
Independent tests also cover zero allowances, one cluster, overflow, asymmetric
margins, final lines, real RTL physical edges and candidate/replay equality.

## Generated marks and editing

Automatic discovery uses the existing audited Liang packs. The selected display
policy inserts U+2010 only after checked supplied-font shaping; it changes no
spelling and inserts no source byte. Candidate/replay measurement uses actual
shaped transforms. An authored soft hyphen (`\-`, or U+00AD in the source) is a break with
hyphenation on or off: the same callback, installed whenever the text holds one, replaces its
U+00AD with U+2010 when a line ends there and shows nothing otherwise. A word holding one takes
no automatic breaks: the product's provider drops them, as CSS Text 3, InDesign and TeX do.

Capture retains ORIGINAL/REPLACEMENT/INSERTION facts. Unchanged reconstructed
word portions retain only exactly proved source endpoints. The inserted mark has
no source range or mutation target. Different physical affinities at the same
source boundary remain distinct. Selection across the break replaces the logical
word once; word movement uses original logical text. Unproved mixed endpoints
refuse locally, without disabling other supported text. Width changes, settings,
Undo/Redo and download must never materialize the display hyphen in source.

## Work limits

Allocation quotas alone do not bound search: interactive safe edges allocate no
candidate artifacts. Optional caller-owned budgets must charge candidate admission,
new retained states including mandatory-segment roots, every predecessor edge
before cache/refusal/pruning, and exact materialization or canonical preparation
attempts before callbacks. Consumption is cumulative across Paragraphs. No budget
means the existing generic behavior. Zero remaining allowance refuses the next
unit with LIMIT, preserves the result output and frees staging; it never selects
a greedy result. Consumed work is diagnostic state and is not rolled back.

These counts bound search units, not elapsed time inside arbitrary user callbacks.
Source/glyph/provider sizes and retained allocations still require their existing
independent limits. App limits must be selected from measurements, not guessed or
raised to hide failures. Source commits/acknowledgements precede derived work;
Retry never repeats the settings/text command. The existing 16 MiB serialization
limit stays unchanged and is measured separately from optimization.

## Settings, application and acceptance

The editor app protocol carries the language query state and actual automatic-break
counters; a bounded language byte payload accompanies the query. SET_LANGUAGE is
a distinct typed operation, not a browser source patch. All native/host/assets must
agree on the app wire version; older assets fail startup rather than misreading an
enlarged response. Focused protocol and application journeys exercise these operations;
current release results and platform qualifications are recorded in VALIDATION.

The closed native query/typed settings operations are bound to
document, lease, sequence, source revision and configuration association. Native planning reacquires CST
and semantic ownership, replaces only intended proved literal/value footprints,
and preserves unrelated bytes/comments/BOM/endings. Unsafe computed/malformed or
comment-bearing replacement/removal refuses with source reveal. Reserve inverse,
history, receipt and projection before one atomic commit; no-op preserves revision.
Reset removes composition only through proved safe trivia boundaries.

Controls use the existing ordered queue, defer/refuse during preedit, and refresh
from acknowledged source. Fresh selection restoration needs exact source bookmarks
and current geometry. Stale caret outlines remain inert paint. The panel separates
requested, applicable and actually used policy, including unavailable languages,
zero residual and final-ragged reasons. Numeric edits commit on Apply/Enter.

The same application includes the six required Example categories with dirty-replacement protection:
plain editing, English typography, Danish typography, glyph scaling and letter spacing, optical
edges, and mixed formatting/authority. Each has a Try this walkthrough and actual
native effect witnesses. About identifies build/worker/resource/profile versions.
No inactive switches or separate laboratory host substitute for integration.

Independent source/history, optical geometry, allocation and two-instance Wasm
tests pass, alongside the ordinary Chrome/Firefox journeys and measured 1/10/100-
Paragraph and long-Paragraph/provider cases. Limits are explicit in VALIDATION.
OS IME is BLOCKED/UNRUN without fresh operator consent. Real Save As picker
completion and browser UI 200% zoom retain their baseline qualifications. The current
finite responsiveness campaign includes the four-page publication, a substantial
automatic report, the two newly admitted capacity inputs, and small controls with
mixed paragraph styles. Functional success does not imply that latency targets pass.

## Private app protocol

The app wire has 248 u64 response words (1,984 bytes). Words 66–74 carry the three ranges' min,
desired and max as absolute signed parts (whole percents, parts per million, hundredths of a
percent), words 81–112 the field origins in `compositionFields` order, and 210–211 the resolved
scoring values. The canonical
schema is `protocol/editor_app.json`; independent literal wire tests pin offsets.
Words 218–222 carry paragraph count, mixed-value/supplier masks and named-style
selection; words 223–238 carry the 16 supplying scopes. Scoped queries distinguish
local fields from inherited effective values without granting mutation authority.
SET_COMPOSITION and STYLE_COMPOSITION field IDs 14–15 name the scoring coefficients
in table order. IDs 3, 6, 9 and 13 are records and are not scalar mutations. Numeric values
are bounded before native planning and every operation retains revision/receipt
and source/history ownership.
