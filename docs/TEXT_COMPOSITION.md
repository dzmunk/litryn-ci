# Text composition

Text composition turns a story's resolved paragraphs into positioned glyphs: typography requests,
itemization, shaping, break and hyphenation opportunities, lines, justification and microtypography,
line and glyph geometry. Styles, local scopes and the editor share one native composition settings
record, and editing and output compose with the document's selected policy (no Writing/Optimize
split, quality upgrade, optimize-on-idle or typing-time downgrade). Line selection, its scoring and
reuse, with the kept search an edited paragraph's search resumes from, are
[PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#resumed-search); whitespace, forced breaks and empty
paragraphs [EDITING](EDITING.md#whitespace-and-line-breaks); block flow, pagination and paper
[PUBLISHING](PUBLISHING.md#placement-and-pagination); paint [OUTPUT](OUTPUT.md).

## Pipeline and build options

```text
authored → typography → itemization → typesetting → linebreak → hyphenation
  → paragraph selection → composition (lineflow, reconstruction, discretionaries)
  → justification → font expansion → tracking → margin protrusion → line geometry
  → pagination → glyph geometry → text display list
```

Each stage is a private C17 module whose result borrows the immutable chain below it
(`composition ≤ linebreak ≤ typesetting ≤ itemization ≤ typography ≤ authored`) and owns only its
dense vectors; source and syntax tree may go once itemization exists, a later source reader checking
SourceId, revision and length. Options default OFF; an inconsistent combination fails
configuration. No module depends upward or fetches or generates data at configure or build time; the
generic stack needs no font file, HarfBuzz or C++.

| Option | Requires | Module |
| --- | --- | --- |
| `LITRYN_BUILD_TYPESETTING` | — | Unicode analysis, font fallback, generic shaping |
| `LITRYN_BUILD_HARFBUZZ_ADAPTER` | TYPESETTING | HarfBuzz 14.5.0 shaper ([TYPESETTING](TYPESETTING.md)) |
| `LITRYN_BUILD_LINEBREAK` | TYPESETTING | UAX #14 and dictionary opportunities |
| `LITRYN_BUILD_LINEFLOW` | LINEBREAK | measurement, greedy flow, per-line bidi |
| `LITRYN_BUILD_LINE_RECONSTRUCT` | LINEFLOW | unsafe-boundary reshaping |
| `LITRYN_BUILD_LINE_DISCRETIONARY` | LINEFLOW | display-only discretionary shaping |
| `LITRYN_BUILD_LINE_COMPOSE` | LINE_RECONSTRUCT, LINE_DISCRETIONARY | complete line composition |
| `LITRYN_BUILD_JUSTIFICATION` | LINE_COMPOSE | word-space justification |
| `LITRYN_BUILD_FONT_EXPANSION` | JUSTIFICATION | glyph scaling |
| `LITRYN_BUILD_TRACKING` | FONT_EXPANSION | residual letter spacing |
| `LITRYN_BUILD_MARGIN_PROTRUSION` | TRACKING | optical edge allowances |
| `LITRYN_BUILD_LINE_GEOMETRY` | MARGIN_PROTRUSION | paragraph-local baselines |
| `LITRYN_BUILD_HYPHENATION` | LINEBREAK | provider-driven candidates |
| `LITRYN_BUILD_HYPHENATION_LIANG` | HYPHENATION | pattern provider and packs |
| `LITRYN_BUILD_PARAGRAPH_OPTIMIZER` | HYPHENATION, MARGIN_PROTRUSION | [paragraph selection](PARAGRAPH_OPTIMIZATION.md) |
| `LITRYN_BUILD_GLYPH_GEOMETRY` | PAGINATION (LINE_GEOMETRY) | page-local glyphs |

Native validation builds the generic stack with HarfBuzz OFF, and `tools/validate.py` has a profile
per module (`typesetting` … `glyph_geometry`, `harfbuzz`). In every module:

- Storage uses the caller's allocator; SheenBidi and HarfBuzz keep their own for temporary objects
  (Litryn never calls `SBAllocatorSetDefault`). No mutable global state; no cache outlives an
  operation unless a section names it.
- Callbacks (fonts, shaper, policies) are synchronous and deterministic, never mutate inputs,
  reenter or retain an emitter, and their tokens never enter a result.
- An operational error (allocation, callback, invariant, overflow as `LITRYN_ERROR_LIMIT`) leaves
  the caller's report untouched and frees staging; a semantic refusal publishes a located
  diagnostic and no partial result. Retry with the same input is supported.
- Arithmetic is exact and checked: no floating point, saturation or clamping. Lengths are Q31.32
  inches (`litryn_layout_unit`, `LITRYN_LAYOUT_ONE_INCH` = 2^32).
- Work is proportional to the selected material, counters expose it, and locality witnesses require
  equal work with 0, 100 and 1000 unrelated paragraphs.

## Itemization and typography requests

### Typography requests

The `typography` module derives immutable requests from the authored snapshot and a complete caller
baseline (the host's defaults, LANGUAGE "Root configuration and values"), consulting no OS locale or
font availability; a family is a request, not a file. The properties are LANGUAGE "Named styles"'
registry, one record per `litryn_typography_property` ([value matrix](VALUE_MATRIX.md)). Family names
keep their decoded bytes; empty names, invalid UTF-8, C0 controls and DEL refuse. A language is an
ASCII tag (a 1–8 letter subtag, then hyphenated 1–8 alphanumerics), lower-cased, with no registry,
alias or inference.

A property's winner has the highest rank: engine default (the baseline, 1), document default (3:
`\document`'s properties and its `style:`), named style (6), local override (8); 2, 4 and 5 are
reserved. Equal highest-ranked local contributions conflict even with equal values; source order
never breaks a tie. Inheritance is a fallback, not a candidate: an inner scope overrides without
conflict, and leaving an extent restores its parent. Strong is idempotent; Emphasis is
`italic: toggle`. Defaults resolve on the root before any selected subtree; only winners are
evaluated. A font size is a positive Length ([PUBLISHING](PUBLISHING.md#exact-values));
`litryn_quantity_resolve_em` gives `absolute + em × parent size` against the resolved parent, never
the root (`rem` is unsupported; LANGUAGE "Relative values").

The store (`litryn_typography_store`) interns each context's values, provenance and paragraph block,
equal records once (compared by bytes, padding zeroed), in blocks that never move (two, doubling to
256). Every context and text paragraph (`litryn_text_paragraph`) holds each of its records exactly
once, as the document oracle counts; `distinct_records` gives every context its own records, so an
address names a record, never a value: within one store a reader may remember what it derived from a
record by its address (shaping signs each values record once so), and across stores it compares
values. Every resolution builds its store afresh. Its strings (font family, language, features,
maths font, semantic text, labels) are interned (`src/typography_strings.c`): each distinct string
once, in the order the resolution first asked for it, so an offset is determined by content, and
where it stays, so a store derived from another shares its strings and only adds to them.
Resolutions asking for the same strings in the same order give each the same offset, and
`litryn_typography_store_strings` tells them in order as bytes a later reader compares
(`litryn_typography_store_same_strings`) to know its offsets still name the same bytes. A store's
identity (`litryn_typography_store_identity`) belongs to its holders, not the store: a reader holding
the identity it read a store with knows a later store to be that one, its contexts' numbers naming the
same contexts, when the store has that identity now, without keeping the store alive. A store has at
most one and an identity names at most one store; an identity's only holder moves it to the next
store it reads, so a reader taking one store after another, even from a failed build, keeps one. Provenance tags each property authored, generated or baseline, with its
route, rank and supplier; `litryn_typography_bases` finds an em size's basis. A requested subtree
supplies an indexed ownership path; unrelated siblings are never visited.

Outcomes (`litryn_typography_outcome`): RESOLVED; INVALID_PROPERTY_VALUE, PROPERTY_TYPE_ERROR,
AMBIGUOUS_CONTRIBUTION, UNSUPPORTED_PROPERTY_VALUE, QUANTITY_CONTEXT_ERROR, OVERFLOW;
INVALID_AUTHORED_STRUCTURE, UNKNOWN_STYLE; and the header's placement refusals. Native Content uses
the same machinery ([SCRIPTING](SCRIPTING.md#explicit-realization)): generated suppliers carry
occurrence and construction, forwarded content inherits its receiving context, and
`litryn_typography_source` refuses a generated-only result. No resolved choice becomes an editing
mark: a default weight never becomes a local Strong.

### Itemization

`litryn_text_itemize` turns resolved paragraphs into owned logical UTF-8, semantic items and
many-to-one mappings, reading no browser text, font or geometry. Coordinates are
result-global UTF-8 offsets; paragraph boundaries are records, not bytes.

| Item | Logical contribution |
| --- | --- |
| TEXT | Literal UTF-8, a single U+0020 between two words with them, or an escape's scalar |
| ORDINARY_SPACE | One U+0020 per other interior ordinary whitespace sequence |
| EXPLICIT_SPACE | One U+0020 per explicit-space command |
| HARD_BREAK | One U+000A per newline command or character that ends a line (U+0085, U+2028, U+2029) |
| SUPPRESSED_ORDINARY | Zero bytes at a paragraph edge or hard break |
| OBJECT | One U+FFFC per [inline object](#inline-objects) |

Whitespace collapses as [EDITING](EDITING.md#what-composition-receives) states (`a   \newline   b`
gives `a\nb`); comments contribute nothing. Words with single spaces between them collapse nothing,
so they stay one item and one mapping, byte for byte, wherever pieces of the source meet;
`litryn_text_item_kind_at` says which of its bytes are ordinary spaces, and
`litryn_text_mapping_word` gives the word or space a byte is of. Literal spans pass the strict UTF-8 decoder: each
maximal run that is not text is one U+FFFD of TEXT, a mapping of its own of role MALFORMED (LANGUAGE
"Problems and their stand-ins"); nothing else is replaced, normalized or segmented. Each item's
mapping pieces name its Text owner and fragment, source origin, context, range and role; no origin
is fabricated across formatting syntax. **Neither fragment nor context identity is a shaping
boundary.** Outcomes: ITEMIZED, INVALID_UTF8, INVALID_STRUCTURE, INLINE_ONLY (a paragraph boundary
in Content realized inline), INCOMPLETE_PARAGRAPH (part of a paragraph selected). Realized and
frozen contributions ([SCRIPTING](SCRIPTING.md#evaluation)) use the same reducer with owner-domain
and occurrence tags; `SOURCE_TRIVIA` marks proven exterior whitespace. `\blankline` is a
PERSISTENT_EMPTY paragraph: no bytes or glyphs, one strut-only line, block spacing, no paint.

Each paragraph record says whether it is `unindented`: the first of its text or of a footnote, or the
first after an element whose `indent-next` resolves false (a heading's default), walking back over
the paragraphs before it and passing figures, notes and anchored objects
([LANGUAGE](LANGUAGE.md#indents)). Typography resolves `indent-next` once per element context, from
its own option, its style chain and its `for:` styles; it is never inherited. A paragraph whose
scope writes its own first indent is never unindented, and presentation drops only a positive first
indent. The flag is part of the paragraph's first-line measure, so its plan key holds what precedes
it: changing a heading's `indent-next` or deleting the heading composes the paragraph after it
again and no other.

## Settings and defaults

A style, `\document` or `\block` writes composition properties flat among its options:
`\style(body, align: justify, scoring: (auto-hyphen-penalty: 50))`. An unknown field or value is
refused at its bytes; Open never rewrites files. Kinds and ranges are the
[value matrix](VALUE_MATRIX.md)'s, meanings LANGUAGE §6's.

| Field | Default |
| --- | --- |
| `align` | start |
| `composer`: paragraph, line | paragraph |
| `direction` | from the text ([Writing direction](#writing-direction)) |
| `hyphenate` and LANGUAGE "Hyphenation rules" | true where the language has patterns |
| `word-spacing`, `glyph-scaling`, `letter-spacing` | [Justification ranges](#justification-ranges) |
| `protrusion` | false |
| `scoring` (`line-penalty`, `auto-hyphen-penalty`) | 10; 100 justified, 5 otherwise ([Scoring](#scoring)) |

The optimizer is the one line breaker. Glyph scaling and letter spacing admit only proved original
Latin left-to-right clusters of a supplied face; other text is ineligible, which is not an error. No
search allowance refuses composition; memory bounds a document.

### Supplier order and the four states

A value comes, field by field, from the nearest supplier LANGUAGE "Resolution" names: the
paragraph's own option (`\block(hyphenate: false){…}`), its named or `for:` style and bases, each
enclosing paragraph scope outward (its options, then its style), the document, the engine default.
Placement fields follow the same chain, those that never inherit (`first-line-style`, `marker`,
`indent-next`) only the paragraph's own style chain and `for:` styles, and an item's and a quote's
indents are added to those they stand in ([LANGUAGE](LANGUAGE.md#indents);
`litryn_typography_indents_from` says which those are). The first indent gives the first line its
own measure. The paragraph box has no story or document supplier; its side insets narrow the measure
([PUBLISHING](PUBLISHING.md#the-paragraph-box)). `\format` refuses composition properties. A range
or `scoring` record merges by part; planners write one part, reset removes only that entry (the last
removing the record), and no planner copies an inherited value into a child. Parts are stored
exactly, so a finer value refuses, never rounds.

Source, the scope query and the inspector keep four states apart: **Inherited** (no local field; the
query names the supplier), **Explicit, equal value**, **Disabled** (`off` here) and **Reset** (the
field gone). The nonexecuting resolver returns each value, its record and scope (engine, document,
enclosing, a text owner's `text-style:` among them, paragraph style, local); an enclosing scope's
value is never the paragraph's own, so Reset stays off for it. Observations grant no edit authority.

### Source scopes and checked edits

**Paragraph style**, **Type → Edit Style…** and Properties for text each make one transaction
touching only the declaration ([operations](EDITOR_APP.md#composition-and-paragraph-settings), with
their refusals); cyclic styles and invalid combinations refuse. A caret stands for its whole
paragraph, one with nothing typed in it too
([settings before any text](EDITING.md#settings-before-any-text)). A heading's, item's, caption's or
cell's paragraph is its element's scope (`\item(align: center){…}`, a style as its `style:`), and one
among others there takes a `\block` of its own; a bare cell's first field writes
the `\cell` holding it (`\cell(align: center){Aa}`), Reset leaves `\cell{Aa}` and Undo restores the
bytes. A `\block` goes with its last option. Generated output and ambiguous forwarding refuse;
forwarded text has no scope of its own.

A paragraph's own fields change as one Undo step (`paragraph-fields`): one written or removed,
**Clear Overrides**, **Update Style from Selection** (merged by part) or **New Style from
Selection…** (a `\style(Lead, base: Body, …)` taking them). Only changed options' bytes change; a
comment in them, a library's or missing style refuses. **Type → New Style from Preset…** declares
Book body (11/14pt, word spacing 75%–150%) and Narrow column (10/13pt, 75%–175%), both justified,
hyphenated at penalty 100 ([hyphen frequency](PARAGRAPH_OPTIMIZATION.md#hyphen-frequency)), glyph
scaling 99%–101% and protruded, or Display heading (24/28pt, start, unhyphenated,
keep-with-next). The style writes only the values that change what it would have
without them, read from the document's style (`\document`'s options, then the style its `style:`
names) over the engine's defaults: under `\document(hyphenate: false)` Book body writes
`hyphenate: true`, and under none it leaves hyphenation, its language, weight, upright and every
other restated default out. A value one field resolves by another is compared as the style would
resolve it with the preset's other values: an unwritten hyphen penalty follows the style's own
alignment ([Scoring](#scoring)), so Book body's and Narrow column's penalty is left out where it
equals justified text's. Unwritten, leading is 1.2em and space after 6pt, so a preset's equal leading
or 6pt after is left out; space before is a heading's 12pt, so it is written unless the document's
style gives the same length. A length in em is compared at the style's own font size. Properties ›
Composition with nothing selected edits the document's defaults; a starting set there replaces
`\document`'s own composition options and writes only the fields that differ from what `\document`
then inherits (the style its `style:` names, else the engine's defaults).

### Scoring

Selection minimizes positive overflow, then demerits, then automatic and all discretionaries, lines
and predecessor order
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#overflow-first-selection)). `line-penalty` (10)
is squared with badness; `auto-hyphen-penalty` (100 in justified text, 5 otherwise: where no supplier
writes it, it follows the alignment the paragraph resolves, whichever supplier wrote that) is squared
at a selected automatic or authored (`\-`) discretionary; each is a whole number from 0 to 1,000,000 in
the plan key. A line ending in a hyphen (a discretionary, or a word's own `-`, U+2010 or en dash)
right after another such line adds four times the hyphen penalty squared, and a hyphen ending the
second-last line twice it, TeX's ratio of `\doublehyphendemerits` and `\finalhyphendemerits` to
`\hyphenpenalty`. There is no unhyphenated first pass like TeX's `\pretolerance` one: at 100 one
search sets the lines such a pass set at 50, with TeX's hyphens
([tolerance passes](PARAGRAPH_OPTIMIZATION.md#tolerance-passes)). These derive from the two named
coefficients and are not settings; fitness demerits, expansion and tracking cost are zero;
`src/paragraph_optimizer.h` keeps them for the numerical tests. The measured choices are in
[hyphen frequency](PARAGRAPH_OPTIMIZATION.md#hyphen-frequency). A break in inline maths costs its
[penalty](#maths) squared, counting as no discretionary. Badness (saturating from 10,000 to 100,000) and the ragged cost are
[integer scoring](PARAGRAPH_OPTIMIZATION.md#integer-scoring),
[ragged lines](PARAGRAPH_OPTIMIZATION.md#ragged-lines) and
[hyphen frequency](PARAGRAPH_OPTIMIZATION.md#hyphen-frequency); final and forced lines stay ragged
at zero badness. Overflow of any product or sum refuses without output.

### Layout explanations

**Why does this paragraph start here?**, at the foot of Properties' Keeps and breaks, and
`litryn compile --explain` report what composition recorded, never inferred from geometry: a keep
group moved by `keep-with-next`, `orphans` or `widows` (with the failing paragraph and minimum; a
widow mended by ending the column before it early moves no group and is not named); a
`break-before`; no room in the preceding region; overset as `region-ran-out` or `flow-limit`; each
value's suppliers, nearest first, with source links. A retained paragraph keeps its explanation
when text earlier in the document changes. The cause follows the paragraph that moved, even
when later pages finish composing. Answers observe the adopted publication and grant no edit.

### Private app protocol

`protocol/editor_app.json` names every response word; literal wire tests pin offsets, and native,
host and assets must agree on its version. Range parts carry min, desired and max as whole percents,
ppm and hundredths; the composer is 0 paragraph, 1 line; a field's scope is 0 engine, 1 document, 3
paragraph style, 4 local, 5 enclosing (a text owner's `text-style:` included), 2 naming none.
SET_COMPOSITION and STYLE_COMPOSITION IDs 16–17 are the scoring values, IDs 2, 6, 10 and 15
records; ID 20, `protrusion-amounts`, has no wire value: STYLE_COMPOSITION carries its entries in
its text (each a left and a right in thousandths, 0xffff for a side left out, then its characters'
length and bytes) and PARAGRAPH_FIELDS part 8 a paragraph's, which the session spells natively, and
its reading reports where the list is written (origin 20). SET_LANGUAGE carries a bounded tag. Operations bind document, lease, sequence, revision and
configuration and commit as [EDITOR_APP](EDITOR_APP.md#ownership-and-commit-boundary) states,
replacing only proved literal footprints. Controls defer during preedit; numbers commit on Apply or
Enter.

## Shaping and fonts

`litryn_typesetting` turns itemized paragraphs into scalars, graphemes, levels, scripts, shape runs
and validated glyphs with logical clusters through caller font and shaper callbacks; its Unicode
dependencies and pins are [TYPESETTING](TYPESETTING.md)'s.

### Paragraph analysis

AUTO (UAX #9, left to right without a strong character), LTR and RTL are operation policies; levels
are kept exactly. Only bidi scratch writes U+2028 for a hard break's U+000A; a hard break requests no
font, has no glyph and ends shaping context. No other character that ends a line or a paragraph is in
itemized text. Scripts come from
SheenBidi's UAX #24 locator as ISO 15924 bytes; utf8proc gives extended grapheme clusters (EGCs),
which are neither shaping clusters nor caret stops. Plain text needs neither algorithm
(`litryn_shape_plain`): with no character of a direction to the right, no embedding or isolate and
letters of one script, in a paragraph that is not itself right to left, all of it stands at level
zero in that script. An edit has the text round it analysed
([TYPESETTING](TYPESETTING.md#shaping-an-edited-paragraph-again)). An EGC crossing shape keys is set in its first
scalar's key (`e\emph{́b}` shapes the mark with its base); one crossing levels or scripts refuses
`UNSUPPORTED_CLUSTER_BOUNDARY`. Scalars per analysed paragraph are capped at
`min(UINT32_MAX, (SIZE_MAX - 65536) / 256)`.

### Shape keys and font selection

A key (`litryn_typesetting_key`) holds family, exact size, language, weight (0 meaning 400), width
(thousandths, 0 meaning 100%), style, OpenType bits, `features`' list (bytes on every route,
`litryn_typesetting_key_features`, compared by `litryn_typesetting_same_features`), fixed tracking,
a prose script's position and shift, and the character transforms
(`litryn_typesetting_same_transform`). Provenance never enters it, so `f\format{i}` can ligate. The
resolver runs once per non-hard-break EGC and returns FOUND with a face value and an operation-only
token, or NO_FACE; equal values promise interchangeable tokens. Adjacent EGCs with equal paragraph,
level, script, key and face coalesce.

The OpenType provider's face value holds the font resource's one-based ID in its low 32 bits and a
variable instance's coordinates above (weight bits 0–9, width bits 10–23), a pure function of face
and coordinates; `litryn_font_face_id` indexes faces and `litryn_font_opentype_instance` draws an
instance, embedded as its own static font. Selection follows LANGUAGE "Selection" over the family
list (joined by `LITRYN_FONT_FAMILY_SEPARATOR`), then `dependencies/fonts/fallback.json`, then the
default family. The provider keeps what the last request's key decides (its list's first family
there is and that family's face), so a cluster that face holds costs its characters' lookup alone.
The host loads fallback families before composition (`litryn_font_catalogue_fallback`).

The bits from 56 up are the face's role in its text (`LITRYN_TYPESETTING_FACE_STANDS_IN` and those
after it), which `litryn_font_face_outlines` leaves out: 56 a family that is not the first of its
list (its extents stay out of the line height), 57 Han in the default region's face (warning 4067),
58 its family's nearest face for one it has not, 59 a list naming a family there is not, 60
characters no font holds. A role follows from the cluster's own text, its key, the face before it in
its run and the fonts alone, so kept shaping keeps it. A run of role 60 is not shaped: it is its
face's glyph 0 for each EGC, half an em wide where that glyph has no width. A line's edge shaped
again asks for the face its run has, and a hyphen no font holds is not drawn as a box: no automatic
hyphen ends the line there.

Each row of a shaping says whether its paragraph has a drop cap or a styled first line, for whose
colours paint asks only where a text has one, and whether a run starting in it has a face layout
tells of (`LITRYN_TYPESETTING_FACE_TOLD`): `litryn_typesetting_next_told` goes from one such run to
the next and reads nothing between them. From them `litryn_layout_faces_told` tells warning 4067
and the characters no font holds for each group of such runs in a paragraph, those next to one
another or parted by spaces alone, with their origins from the current text; and once in a text each
face standing in for one its family has not (3421). A family there is not is told where a
`font-family` names it (`litryn_font_catalogue_unknown`); a list only Lua or a library states is
told with the text, once. A publication's problems keep one of each told once
(`litryn_publishing_problem.once`).

`font-weight` (1–1000) and `font-width` (1%–1000%) pick a declared face exactly, else a variable
face whose `wght` and `wdth` cover the request, else the nearest; a variable face is shaped,
measured and drawn at exactly its
coordinates; Dependencies lists each font file with the instances drawn. Refused: colour and bitmap
faces at their `\font` (3250), a weight or width off a variable axis (3251), a `\font`'s
`font-weight:` outside 100–900 (3252).

### Shaper contract

A shaper receives bytes, run and context ranges, key, script, language, direction, face and token;
beginning/end flags mark true text edges only, never style or font splits. It emits exactly once:
run-relative UTF-8 cluster starts (monotone, the least zero, on scalar boundaries), 32-bit glyph IDs,
signed design-unit advances and offsets, positive UPEM, flags and capabilities; all are checked, and
an ignored emitter error still fails. Clusters are normalized to increasing logical ranges and their
glyphs stored with them in that order, each cluster's own in backend order; a zero-glyph run has one
full-range cluster.
`LITRYN_TYPESETTING_UNSAFE_TO_BREAK` and UNSAFE_TO_CONCAT survive on glyphs and clusters; only the
capability CONCAT_SAFETY_VALID makes an absent concat flag a splice certificate. Requests name the
ITEMIZATION or DISPLAY byte domain; UTF-8 pre/post slices extend context. `litryn_shape_collect` is
every shaper's and reshape's one collection route. Refusals (`litryn_typesetting_outcome`): cluster
boundary, bidi paragraph boundary, font unavailable, shaper rejected, invalid output, and the maths
and prose-script size refusals.

### HarfBuzz adapter

The token is a borrowed `hb_font_t *`, shaped through a sub-font scaled to UPEM, never mutated. The
buffer carries itemization UTF-8 with five context scalars each side, direction, script, language,
the key's features over the face's defaults and `HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS`. A tab
shapes as a space. Of LANGUAGE "OpenType": `caps: all` (`LITRYN_TYPOGRAPHY_FEATURE_CAPITALS`) shapes
`litryn_typesetting_capital`'s uppercase, clusters keeping their bytes; a synthesized small capital
is `LITRYN_TYPESETTING_GLYPHS_SMCP`, which `rekey` restores for a kept paragraph.

HarfBuzz marks unsafe to concatenate every glyph a lookup examined with a neighbour. Where kerning is
local (`local_kerning`, defined and proved splice-exact in
[PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#reshaped-patches)), the adapter shapes again with
`kern` off and reports that shaping's marks plus each boundary before an invisible character or
within a contextual rule's reach (`kerning_hazards`), and in a right-to-left run every glyph unsafe
to break; if the shapings differ HarfBuzz's marks stand. A `litryn_typesetting_harfbuzz_cache` keeps
buffers, the last eight tokens' sub-fonts and, in one block of 640 KB, the glyphs of runs of at most
24 bytes that stand alone ([TYPESETTING](TYPESETTING.md#a-runs-context)): the letters beside a line's
break, which a book repeats throughout. Results never depend on it.

### Optical kerning

`kerning: optical` (`LITRYN_TYPOGRAPHY_FEATURE_OPTICAL`, `kern` off) is computed after shaping by
`optical_kerning.c`, in whole design units, from outlines read at one unit per design unit.

- **Profile**: horizontal extent at 32 rows, row k at (2k + 1)/64 em; rows 0–15 measured, 16–31
  guard. Curves are 16 chords on a 1/4096-unit grid; a row's left extent floors its leftmost
  crossing, its right ceils its rightmost. Coordinates beyond ±65536 or an em outside 16–16384 give
  none.
- **Pair**: neighbours of different clusters, advancing and unoffset, in a left-to-right run, each
  inked in at least eight band rows. Gap = floor((16 (advance − R + L) + both depths) / 16), R the
  first's rightmost band extent, L the second's leftmost, a row's depth its distance back from that
  extent capped at em/20. The move is floor(150 em / 1000) − gap, clamped to [−em/10, em/20], never
  nearer than em/50 at a shared band row or 3/4 of the target above; a nearer pair is not closed. It
  adds to the first glyph's advance and marks the second unsafe to break and concatenate. An
  invisible character between the two is passed over and unsafe to concatenate.
- **Cache**: profiles by instance and glyph (`litryn_optical_cache`) for one layout.

### Character transforms

The transforms (LANGUAGE "Character transforms") are exact values in the key. Only the horizontal
scale enters widths: `litryn_shape_collect` multiplies x advances and offsets once (nearest unit,
ties away from zero) before every width consumer, and glyph geometry multiplies it into the outline
scale; tracking is not scaled. Vertical scale and slant are paint: the draw's `lean` holds
(−tan(slant) × vertical scale, vertical scale) in Q31.32, the tangent exact
(`litryn_affine_tangent`). The baseline shift adds to a prose script's raise (`litryn_layout_raise`).
No transform changes ascent, descent, leading or caret stops. PDF keeps each contribution apart: a
glyph's horizontal scale is its `Tz`, spacing and tracking the moves that place it, and the lean
its text matrix ([OUTPUT](OUTPUT.md#pdf-fonts)).

### Inline objects

An inline object (a sized `\group` in its line, LANGUAGE §5) is one U+FFFC run: one object cluster
whose space glyph advances nothing, its advance exactly `object_width`, kept whole at a line end and
taking no spacing, tracking, justification or scaling; breaks at its edges are shape-safe. Its height
is above the baseline with no depth. The search index certifies its lines
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#interactive-safe-edge-engine)); size and picture
enter the plan key.

### Underlines and overlines skip ink

An underline or overline breaks round each glyph whose ink, its `text-stroke` included, meets its
band ([OUTPUT](OUTPUT.md#strike-rules)) unless `skip: false` (**Through descenders**) keeps it
whole. A piece that such a gap leaves shorter than 0.15 em would read as a full stop and is left out,
between two gaps and at the line's own start or end. It is paint only, alike in PDF, SVG and preview.

## Line breaking and hyphenation

### Opportunities

`litryn_linebreak_fill` finds each paragraph's Unicode 18 UAX #14 (revision 57) opportunities from stored
scalars in neutral `"-strict"` mode (LB1 CJ → NS), through patched libunibreak
([TYPESETTING](TYPESETTING.md)). Only OPTIONAL and MANDATORY records exist, each with paragraph,
shape safety, `hard_break` and `terminal` flags and the visible end. A hard break is one LF
in the itemized text. Its visible end precedes that byte, and its consumed boundary follows it.
Every paragraph, even empty, ends in a mandatory terminal, which a trailing hard break shares.
A break inside an EGC is suppressed (Litryn's restriction). An opportunity inside a shaping
cluster, or at a cluster start flagged
`LITRYN_TYPESETTING_UNSAFE_TO_BREAK`, is `REQUIRES_RESHAPE`, else `SHAPE_SAFE`; paragraph ends and
hard breaks are safe. Unsafe opportunities are kept, never deleted.

What the stages after shaping find is held by the
[rows of the shaping](TYPESETTING.md#shaping-an-edited-paragraph-again)
(`src/paragraph_results.h`): each row has the opportunities and the hyphenation candidates of its own
text and what a line search reads of it, and a paragraph's first row the paragraph's setup
([PUBLISHING](PUBLISHING.md#realization-by-chunk)) and the key its line search is known by
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)). They are immutable,
reference-counted records that count from where the row's text starts. A paragraph is one row, or
several when it is long. No rule of line breaking reads further than a row's cut, and no word goes on
over it (`litryn_shape_apart`), so a row's opportunities are found from its text and the next row's
first character, its candidates from its text alone, and both are those of the paragraph's whole
text. There is no list of any beside the shaping's rows, and nothing is numbered through the text: a
reader finds a record by its byte and goes on from it either way (`litryn_row_records_from`).

A shaping that keeps a row keeps what was found in it, wherever it stands then. What was made of a
paragraph stays only with the whole paragraph. So a letter in a long paragraph has the few rows
analysed that were made again. A row made again of the same characters in the same styles, but for
which digits they are, keeps the opportunities and candidates of the row in whose place it stands
(`litryn_shape_part.said_from`), unless a cluster can be parted elsewhere: a raised mark that counts
on in a face whose digits differ in width has its line searched again, and nothing of its
paragraph's words. A stage fills what is empty (`litryn_paragraphs_fill`), with the rows
that lacked a table which may be had now, and those whose settings may be other than their result's:
while what all paragraphs share is the same, those of the paragraphs an edit made again, and for a
stage that reads its result for the paragraph before, the one after each that has other records. It
knows a paragraph's settings by a key, or makes the result again and compares. A row whose records
are others loses what later stages made of them. The composer is told of each kept paragraph that
has other records, in one list with the shaping's own changes, as shaping signs neither word rules
nor the patterns at hand. Under verify each stage makes every result anew and compares it whole
(`litryn_paragraphs_filled`).

### Dictionary line breaking

Thai, Lao, Khmer and Burmese write no space between words (UAX #14 class SA). Litryn resolves SA as
AL, as libunibreak does, and a run also breaks between the words its script's list finds
(`src/line_dictionary.h`, from `src/linebreak.c`); the ICU lists and pins are
[TYPESETTING](TYPESETTING.md)'s.

**Domain.** A run is a maximal stretch of one paragraph's SA scalars whose script has a list, with
its joiners; formatting does not end it, and the script, not the language, chooses the list. SA
scripts without one (Tai Tham, Tai Viet, Tai Le, New Tai Lue, Ahom) keep UAX #14.

**Segmentation.** Positions are EGC boundaries; a piece is a word (scalar for scalar, unnormalized)
or one unknown grapheme. The fewest unknown graphemes win, then the fewest pieces, then the furthest
first differing boundary; adjacent unknowns merge. Dynamic programming takes O(n·L) trie steps.

**Opportunities.** Each piece boundary is OPTIONAL unless the next piece begins with U+0E2F, U+0E46,
U+0EAF or U+0EC6. Other boundaries keep libunibreak's answer; added ones are classified for shape
safety like any other and never hyphenated; justification stretches spaces only.

**Absent or unavailable.** A run without its list breaks by UAX #14, and its row's result names it
among the stretches it lacked a table for (`litryn_paragraph_lacked`). The row is analysed again
once the registry's generation is another; that generation keys the layout, and the document warns
once per script (4066). A flag of the shaping's rows finds such rows.

**Packs.** `tools/compile_line_dictionary.py` strictly decodes each list (one NFC word per row, of
its script or a joiner, none twice) into `dependencies/hyphenation/packs/<stem>.words` (`thai`,
`laoo`, `khmr`, `mymr`) in the [pack scheme](#pack-format): magic `LTRNWORD`, the stem for the tag,
only alphabet and trie (every leaf, never the root, ending a word), then the digest; the reader
checks the stem too. `--check` regenerates in memory; `--audit` checks pins and digests. They load
as [packs on first use](#packs-on-first-use).

### Automatic hyphenation

`litryn_hyphenation_fill` calls a provider (`litryn_hyphenation_provider_fn`) once per language
span: a maximal stretch of one [row](#opportunities) with one normalized language (equal values
coalesce across font, style, script, level and provenance; hard breaks are barriers; U+00AD is not).
The provider
owns words, patterns, case, minima and exceptions, emitting (word start, word length, candidate) in
itemization coordinates or reporting unavailable. Words must be nonempty, inside the span, on EGC
boundaries with `word_start < candidate < word_end`, in order, or the whole operation refuses
INVALID_PROVIDER_OUTPUT. The shared shaping index locates each boundary in its row. The same
grapheme index identifies the two neighbours checked for a shared `\nobreak` body. A candidate
equal to a UAX #14 opportunity is suppressed. A candidate only
authorizes a discretionary.

A grapheme takes its language from the item of its first scalar. The shaping row records
how many adjacent graphemes start in the same context. A hard break ends the group.
An edit rebuilds these lengths with the graphemes it makes or copies at a cut. Each read
stops at the current row boundary, even when a row moved or its neighbour changed.
Discovery compares the normalized languages at group boundaries and combines adjacent
groups with equal values before calling the provider. A mark styled apart from its base
belongs to the base's grapheme. A soft hyphen can take its preceding face while keeping
its own language. Providers still receive and may read the entire language span.

A row's candidates are offsets from its start; a span keeps no record. The result's key says whether
the paragraph hyphenates and by which rules. So a letter discovers the rows made again, a changed
setting the paragraphs that wear it, and patterns that have arrived only the rows that lacked them.
Layout visits the lacked stretches for warnings 4041 and 4042. It counts a span that goes on from one
row into the next as one, groups adjacent ones with the same reason within one paragraph, and
resolves language, pack state and location against the current document.

### Liang patterns

`litryn::hyphenation_liang` serves that boundary from pattern packs the binary never holds. The
release packs the 63 hyph-utf8 languages (CTAN-2026.02.21) its matcher can read and its licence
policy admits ([the audited resources](../dependencies/hyphenation/README.md)); each keeps its
`.tex` source (the licence and minima authority), plain files, LICENSE and NOTICE. A pack's licence
is the first offered of MIT, BSD-3-Clause, its own text, the Unlicense, public domain, LPPL 1.3c,
LGPL 2.1, LGPL 3 and GPL 2; Romanian offers none and is excluded.

#### Language tags

The `languages` table of `dependencies/hyphenation/manifest.json` has a row per language the
Language lists offer: tag, name, pack or none, and `lines: dictionary` for Thai, Lao, Khmer and
Burmese. A tag finds its pack by RFC 4647 §3.4 lookup, ignoring ASCII case: the whole tag's row,
else the tag less its last subtag (a single-letter subtag going with it), and so on (`de-AT` →
`de-1996`, `en-GB` → `en-gb`, `sr-Latn` → `sh-latn`, `la-x-classic` → `la`). A tag no row matches is
set unhyphenated and warns (4041), never replaced by another language. Arabic, Persian, Hebrew,
Vietnamese, Urdu, Romanian, Chinese, Japanese, Korean, the dictionary scripts and the
multi-code-point languages below have no pack. The compiler checks the table (sorted, unique, each
row finding exactly its pack, every pack offered) and writes `src/hyphenation_liang_languages.h`, so
every host finds the same pack.

#### Alphabets

A pack's alphabet is every scalar its patterns and exceptions use; its case map (in the manifest,
checked, never derived) takes each scalar whose lowercase is in the alphabet to it, and Turkish `I`
to `ı`, `İ` to `i`. An EGC is a word character only as exactly one mapped scalar; anything else ends
a word, except an EGC of one U+00AD, which is transparent: patterns see the same symbols with or
without it, and a break maps to the next real symbol. Apostrophes (U+0027, U+2019; U+02BC, U+1FBD,
U+1FBF in Greek) are letters only in the twelve languages whose patterns use them. Patterns over the
hyphen-minus are left out and counted (an explicit hyphen already breaks). Letters of more than one
code point (the resources' deferred languages: the Indic scripts, Sanskrit, Church Slavonic,
classical and liturgical Latin, Coptic, Thai) are not implemented.

#### Pack format

`tools/compile_hyphenation.py` strictly decodes plain rows (one token per LF-ended row; edge-only
`.`; single-digit weights), fails on conflicts, and writes `dependencies/hyphenation/packs/<tag>.hyph`;
its `pack_bytes` is the layout. Numbers are canonical unsigned LEB128 of at most 32 bits. After the
magic `LTRNHYPH` and version 1 come the tag (lower-case letters, digits, hyphens), licence, minima
(each 1 to 64), alphabet (symbol 0 the word boundary), case map, breadth-first trie (the root not
terminal, every leaf terminal) with weights 0 to 9, exceptions (ascending, unique, breaks strictly
increasing) and the SHA-256 of all before it. The reader checks the digest first, then every rule,
the tag and that nothing follows; any failure makes the pack unavailable, never partly read.
`--check` regenerates packs and counts in memory.

#### Packs on first use

`litryn_hyphenation_liang_registry_create` takes the host's loader; core does no I/O. A span whose
language finds a pack asks the registry, which asks the loader once by pack tag: LOADED (read at
once; a failing pack is UNAVAILABLE), ABSENT or UNAVAILABLE. Answers are kept and composition waits,
so output never depends on timing; a loader refusal fails that composition.
`litryn_hyphenation_liang_registry_retry` forgets UNAVAILABLE answers and advances the generation
(up to UINT32_MAX), which keys discovery, so only paragraphs that lacked a pack recompose. Word
lists come the same way (`litryn_hyphenation_liang_words`): the loader is asked for `<tag>.hyph` or
`<stem>.words`. `litryn_hyphenation_liang_registry_next` lists the files asked for by name, each
with its state and a read one with the digest it ends with, for the resources `litryn compile`
states (PUBLISHING_SDK `--expect-resources`). The hosts' loader (`app/native_policy.c`) accepts a
lower-case name with one dot, at most 80 bytes, from the release directory (`litryn compile
--hyphenation DIR`, the worker's argument, by default the build's packs); the browser
(`apps/editor/browser/engine.mjs`) fetches the manifest's content-named file through the service
worker, checks its SHA-256, and before composing fetches the packs of the languages the document
declares (`litryn_editor_session_languages`: the literal `language:` values of its files and of the
libraries it uses, which [its graph](PUBLISHING.md#what-the-host-is-asked-for) lists, never
evaluated). Unhyphenated text warns at each run: 4041 where no pack is found, 4042 where one could
not be had.

#### Rules and exceptions

Matching walks sorted trie edges from each start, overlaying weights by maximum; odd positions
within the minima survive; an exact folded exception overrides patterns, still bounded by the
minima. The context's `rules` (LANGUAGE "Hyphenation rules"; zero keeps the pack's) set the shortest
word, the minima and whether a capitalized word (its first letter one the pack's case map folds)
stays whole. A document's exceptions are one `litryn_hyphenation_liang_exceptions` per layout
(`litryn_hyphenation_liang_exceptions_create`, from the graph's canonical bytes), looked up before
the pack's and serving all text finding the same pack. Scratch is O(longest word); traversal
O(W·D·log A). Weights never become penalties.

### Generated marks and editing

A selected automatic break shows a shaped U+2010, changing no spelling or source byte. An authored
soft hyphen (`\-` or U+00AD) breaks with hyphenation on or off, shown as U+2010 only at a line end,
in the style of the grapheme before it; a word holding one takes no automatic breaks. Capture keeps
ORIGINAL, REPLACEMENT and INSERTION facts; reconstructed portions keep only proved endpoints; the
mark has no source range. Selection across the break replaces the logical word once; unproved
endpoints refuse locally. Width changes, settings, Undo and download never put the mark in source.

## Lines

### Flow

`litryn_lineflow_build` builds lines at one positive measure with greedy selection, forced and empty
lines and per-line UAX #9 L1/L2 order, without reshaping. `litryn_layout_from_length` converts an
absolute Length to Q31.32 inches, ties to even; `litryn_layout_scale_advance` scales a fragment's
summed signed design advances by size/UPEM once and takes the magnitude, a line summing its
fragments; nothing rounds per glyph, and offsets and y advances do not count.

Greedy selection takes a fitting mandatory endpoint, else the furthest fitting reusable (SHAPE_SAFE,
untransformed) boundary. If none fits before a deferred opportunity it publishes
`LITRYN_LINEFLOW_RESHAPE_REQUIRED` (`UNSAFE_SHAPING` or `SOFT_HYPHEN`); with none, the earliest
reusable boundary makes an overfull line, never a character break. End reasons are SOFT_WRAP,
HARD_BREAK and PARAGRAPH_END. A trailing hard break adds an empty line.
An empty paragraph has one line. A single `\newline` gives two. A line is ordered from its own
shaped runs, each at the level its paragraph's analysis gave it (`litryn_flow_bidi`): L1 gives what
ends the line, or stands before a tab, the paragraph's level, and L2 turns the runs round. Nothing
else of the paragraph is read or analysed again. A run edge inside a shaping cluster refuses with
`UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY`. `litryn_flow_measure_range` exposes indexed measurement.

### Unsafe-boundary reconstruction

`litryn_line_reconstruct_build` reshapes one unsafe boundary of the same logical text into LEFT and
RIGHT patches (a soft hyphen returns `DISCRETIONARY_TEXT_REQUIRED`), after checking the chain, EGC
boundaries, line start and that no mandatory separator is crossed. Without concat certification the
affected run fragments are replaced whole; with it the search walks outward, the left suffix shaped
with EOT certifying its splice to the prefix, the right prefix with BOT shaped through the next
cluster so the certificate is read inside it; failed proofs double the extent. Each face must keep
its value identity and UPEM (`FONT_UNAVAILABLE`, `FONT_IDENTITY_CHANGED`). `left_splice_floor` bounds
left expansion without moving the line start; an unprovable interior floor is SPLICE_UNSUPPORTED.

### Discretionaries

`litryn_line_discretionary_build` makes one display patch pair for a soft hyphen or an
optimizer-authorized automatic trigger. U+00AD is a trigger, not a prescription: a policy returns
`[left_start, break) → LEFT bytes` and `[break, right_end) → RIGHT bytes`; LEFT consumes the whole
soft hyphen, an automatic trigger may insert. Ranges stay EGC-aligned within the adjacent run and
after `left_transform_floor` (else `UNSUPPORTED_TRANSFORM_RANGE`). The result owns display UTF-8 with
ORIGINAL, REPLACEMENT and INSERTION mappings; an EGC holding an original scalar keeps its face.
Splices are certified as in reconstruction; transform reuse (`bounded_floor_valid` among it) is
[PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#certified-discretionary-preparation)'s.

### Composition

`litryn_line_compose_build` and `litryn_line_compose_build_plan` (a `line_plan.h` sequence) join flow,
reconstruction and discretionaries into one result: display UTF-8, mappings, lines, runs, glyphs,
clusters, bidi runs and visual references. Greedily a deferred opportunity is resolved exactly once
at its transformed width; safe selection makes no callback. A RIGHT patch is the next line's prefix;
a LEFT patch cannot overlap it and a direct join needs both certificates (PATCH_SPLICE_UNSUPPORTED).
Insertions keep a zero-length anchor with BEFORE or AFTER affinity. Widths come from the selected
fragments; a patch set beside its original run shares its `measurement_fragment`, so L1 subdivision
never changes a width. Prepared boundaries (`litryn_compose_prepared_boundary`) and compact prefixes
(`litryn_compose_prefix`) are search storage compared by normalized value; every uncertain case is
evaluated exactly.

### Line geometry

`litryn_line_geometry_line_at` measures how far a line stands above and below its baseline, where it
is read; nothing is kept of it but by a reader, the last line, strut and font's metrics. It asks two
required callbacks, and one for the [space round a
paragraph](PUBLISHING.md#the-space-between-paragraphs): `font_metrics` (nonnegative design ascent and
descent per key, face, script, direction and UPEM, asked again only where the next
`measurement_fragment` has another) and `strut` (materialized above and below lengths with a positive
sum, and the leading where it is in em). `litryn_layout_scale_design` scales once.

```text
above = max(strut_above, content_ascent)    below = max(strut_below, content_descent)
```

A line's strut is its `leading`, 10/13 of it above the baseline and 3/13 below. An absolute leading
is every line's of its paragraph. One in em, the default 1.2em among them, is that of the line's
largest text (LANGUAGE "Relative values"): each fragment whose text gives its line a leading
(`litryn_line_geometry_leads`: no prose script or note's mark, inline object or drop cap) states it
at its own size (`litryn_line_geometry_leading`; synthesized small capitals at their text's), a face
standing in as any other, and the line takes the largest. A line without such text takes the
strut its paragraph asked, at the paragraph's own font size, and so does a list's marker, the strut
of a line of its item. A paragraph's setup carries its leading (`litryn_paragraph_setup.leading`)
only where a size in its text gives a line another strut, so a paragraph of one size, whatever its
weights and styles, keeps one strut for all its lines and is searched as such.

A column's first line drops its own extra leading: its `above` is the smaller of the strut's and
the larger of the body text's leading share and the line's content ascent
(`litryn_paragraph_vertical.ascent`, kept apart from the strut), where the body text's leading is
the story's `leading`, else 1.2em, at the document's font size (LANGUAGE "Frame alignment",
`first_floors` in the flow). A line on a path, an object's or a note's line, and a frame's other
`first-baseline` kinds keep their own rules.

Ascent and descent are independent maxima; empty lines take the strut; boxes are typographic, not
ink. Negative metrics refuse `LITRYN_LINE_GEOMETRY_INVALID_METRICS`, a nonpositive strut
`LITRYN_LINE_GEOMETRY_INVALID_STRUT`. `litryn_line_geometry_measure` gives one candidate's facts, so
frame-aware selection uses native heights.

## Justification, tracking, expansion and protrusion

### Justification ranges

Every line is first set at the desired values. A justified line then takes the width it lacks or has
too much from three ranges, separate contributions: `word-spacing` (default 80%, 100%, 133% of the
space's natural advance), `glyph-scaling` (100%, off) and `letter-spacing` (0%, off). Glyph scaling
takes it first, up to its capacity, then word spacing, then letter spacing, and the line's fit and
badness are measured against all three capacities together
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#expansion-aware-fit-and-replay)): a small
adjustment keeps the spaces at their desired width, as TeX's font expansion does, and a line that
glyph scaling helps fill is a better line. min and max are inert unless justified, and bounds, steps
and bases are the [value matrix](VALUE_MATRIX.md)'s. min ≤ desired ≤ max is checked after each supplying record
merges: a breaking record refuses at the part it wrote, all merged parts in the explanation; a part
written twice conflicts.

Desired spacing is exact. A word space (one U+0020; not a tab or a space suppressed at a soft line's
end) takes round(natural × |desired − 100%|), signed, natural = round(design × size / upem).
Logically adjacent clusters of a line take desired letter spacing once, after the first, when both
are eligible (Latin, left to right, as written, not a space, tab or drop cap, positive advance) and
share face, UPEM, size and amount: round(round(space × size / upem) × |desired|), signed. Composition
adds both to natural width (`litryn_desired_line`), so breaking, tab stops and the prefix index
measure them; capacities are round(natural × (max − desired)) and round(natural × (desired − min)).
Width and flow retirement stay off where desired letter spacing is negative.

Inline maths' medium and thick spaces add their own capacity ([Maths](#maths)), recorded as
`math_stretch` and `math_shrink`; word and maths spaces take the adjustment at one ratio, maths'
share kept as `math_glue_delta` (split by `litryn_math_glue_shift`). Under `full-justify` the last
line and lines before a `\newline` take the ranges and, unfillable, stay at the start; elsewhere they
keep the desired values.

When a story has no adjustable letter spacing, tracking borrows the expansion segments.
They already hold each line's final advance, residual and overflow, with the same rule for
a justified final line. No pair moves. With a spacing policy the tracking records carry
the adjusted values. Both forms use the same line reader. Layout reports the count of
nonzero adjustments and the total of overfull lines held by the result.

### Fixed tracking

`tracking` (−0.1em to 1em) is round(size × em) per run, following each cluster LANGUAGE "Tracking"
admits, a cluster ending inside a grapheme being `LITRYN_TYPESETTING_CLUSTER_JOINED`. Composition
adds it to natural advance (`litryn_fixed_tracking_line`); glyph geometry keeps it as
`fixed_tracking` inside the cluster's extent. Width retirement holds with any tracking
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#width-retirement)); flow retirement stays off
where tracking is negative.

### Word-space justification

`litryn_justification_build` derives opportunities and deltas from composition, changing no line,
byte, metric or order. Only a cluster of exactly one U+0020 byte is an opportunity (not NBSP, ZWSP
or tab); mappings classify ordinary, explicit and generated spaces. A policy returns `adjustable`
and nonnegative stretch and shrink (NULL means zero; contradiction is INVALID_POLICY). Only SOFT_WRAP
lines suppress trailing ORIGINAL ordinary spaces, one LINE_END_SUPPRESSION per
`measurement_fragment` whose delta is the scaled retained width less the full width (UPEM 6, size 1:
20 units less a 10-unit suffix gives −1, not −2). Soft lines request `max_inline_advance −
effective_natural`; others stay ragged. For magnitude A, capacity C and cumulative C_i:

```text
q_i = floor(A × C_i / C)      delta_i = q_i − q_(i−1)   (negated for shrink)
```

Capacities 1, 2, 5 and magnitude 3 give 0, 1, 2; `final_advance` is checked against natural plus
deltas. A `fitting` callback widens the target ([Optical margin alignment](#optical-margin-alignment)).
The intrinsic certificates `unsuppressed_valid` and `suppressed_valid` let search use cached
capacities; uncertified states are evaluated exactly.

### Glyph scaling

`litryn_font_expansion_build` scales retained glyph geometry on SOFT_WRAP lines by what word spacing
leaves, one opportunity per `measurement_fragment`. For a line it sets, justification
reads the share the paragraph composer scored through `litryn_justification_request.scaled_first`.
Kept lines use their existing adjustments without reading the score again. The policy (`litryn_font_expansion_policy_fn`) returns
ppm stretch and shrink (shrink below 1,000,000); capacity = floor(W × ppm / 1,000,000) through
`litryn_integer_product_ratio`, distributed by cumulative floors. Each adjustment publishes the
reduced ratio (W + delta)/W (102/100 becomes 51/50), applied to x positions, advances, offsets and
outlines about the slice start; y, identity and mappings stay. It is not a variable-font axis.

### Letter spacing

`litryn_tracking_build` separates physical neighbours for residual after glyph scaling on nonempty
SOFT_WRAP lines: each consecutive nonempty pair of `visual_clusters` at one bidi level is one
opportunity, and a suppressed or empty cluster or a change of level breaks the chain. So the two of
a pair are neighbours in the text too, and a number after a right-to-left word in left-to-right
text, which stands at a level of its own, has none with the comma or the letter right behind it. The
policy (`litryn_tracking_policy_fn`) sees both sides' bytes, origins, key, face, script, direction
and advances (`litryn_tracking_describe`), and returns stretch and shrink
(`LITRYN_TRACKING_INVALID_POLICY`); NULL publishes no opportunities. The source policy admits
ORIGINAL Latin left-to-right neighbours of equal font and size; each side's capacity is the share of
the face's space, round(round(space × size / upem) × share); a face without one gives none.
Word-space deltas, expansion, fixed tracking, desired spacing and these deltas stay separate; none
is scaled by another.

### Optical margin alignment

`litryn_margin_protrusion_build` gives a nonnegative allowance at each physical edge of every line
with a displayed cluster, final lines included, from the outermost nonempty unsuppressed cluster. The
policy (`litryn_margin_protrusion_policy_fn`, `litryn_margin_protrusion_geometry`) returns at most
the expanded cluster bound floor(natural × n/d), both sides within the line
(`LITRYN_MARGIN_PROTRUSION_INVALID_POLICY`). `optical_advance` is a fitting descriptor, never an
advance. With `protrusion: true` the document supplies microtype's default protrusion, the amounts
LuaLaTeX and pdfLaTeX hang by, for all but digits: its `default` and `T1-default` lists, which a
Unicode font takes, in thousandths of the edge cluster's unexpanded advance, rounded down. Every
digit stands at the margin, where microtype hangs 1, 4 and 7 by 50, so numbers down an edge line up:

| Display scalar | Left | Right |
| --- | --- | --- |
| A, T, V, W, X, Y, v, w, x | 50 | 50 |
| F, K, L, k, r, y | 0 | 50 |
| J | 50 | 0 |
| U+2018, U+2019 (‘ ’) | 300 | 400 |
| U+201C, U+201D (“ ”) | 300 | 300 |
| U+201A, U+201E (‚ „) | 400 | 400 |
| U+2039, U+203A (‹ ›) | 400, 300 | 300, 400 |
| U+00AB, U+00BB (« ») | 200 | 200 |
| `.` | 0 | 700 |
| `,` `:` | 0 | 500 |
| `;` | 0 | 300 |
| `!` `?` | 0 | 100 |
| `(` | 100 | 0 |
| `)` | 0 | 200 |
| `-`, U+00AD, U+2010 | 500 | 500 |
| U+2013 (–) | 200 | 200 |
| U+2014 (—) | 150 | 150 |
| `/` | 100 | 200 |
| `{` `}` | 400, 200 | 200, 400 |
| `<` `>` | 200, 100 | 100, 200 |
| `*` | 200 | 200 |
| `+` | 250 | 250 |
| `~` | 200 | 250 |
| `@` `%` | 50 | 50 |
| `_` | 100 | 100 |
| `\` | 100 | 200 |
| ¡ ¿ | 100 | 0 |
| Æ | 50 | 0 |

An accented letter takes its base letter's amounts, as microtype's character inheritance gives them
(À to Å, Ă, Ą as A; Ý, Ÿ as Y; Ĺ, Ľ, Ł as L; Ţ, Ť as T; ý, ÿ as y; ŕ, ř as r); U+2010 and a hyphen
added at a discretionary break hang as a written hyphen does. Other letters, digits, straight
quotes and brackets do not protrude. On the [showcase](PARAGRAPH_OPTIMIZATION.md#expansion-aware-fit-and-replay),
of the 43 lines Litryn and LuaLaTeX 1.24 with microtype break alike, 25 agree at both edges within
0.05pt (14 with punctuation alone); the rest differ only by TeX's point, 1/72.27in, in an indent or a
ragged end, and in the bold heading, which that LuaLaTeX setting left at the margin. Microtype's
default set covers every weight and size: a bold `\section*` or bold paragraph protrudes by the same
amounts of the bold glyph's advance, and Litryn's bold lines match LuaLaTeX's with Tinos Bold within
0.05pt at 10pt and 17.28pt (`T` 0.32pt against 0.33pt, `“` 1.50pt against 1.49pt at 10pt). A
heading that should stand at the margin takes `\style(for: \heading, protrusion: false)`. A line
that opens a paragraph with a nonzero first-line indent does not protrude at its start: the indent
already sets that edge in, and its opening quote aligns at the indent as pdfTeX's does. A list's
marker, which ends its gap before its item's text, stands at no margin and does not protrude at
either edge. A drop cap does not protrude, and the lines
beside it after its first hang nothing toward it: they start at its edge, which a hanging letter
would cross (`line_in_paragraph` in the fitting and protrusion requests; the index's fitting
certificate is withheld there, so those lines are fitted one by one).

**The face's own margin data.** A face that carries the OpenType `lfbd` (left bounds) and `rtbd`
(right bounds) features sets its own amounts, as microtype's font-specific settings do. The provider
reads each face's two features once, the first time composition asks
(`litryn_typesetting_face_margins_fn`, `litryn_font_opentype_face_margins`), summing what each
feature's single adjustments move a glyph by into a sorted per-glyph list of hangs in design units,
held in the provider's allocator with the face; a glyph a feature moves inward is listed with no
hang. Composition only looks the edge glyph up: no layout table is read at a line's edge. An edge
whose outermost glyph (a cluster's first glyph in visual order at the left, its last at the right)
the face lists for that side hangs by the face's amount as a share of the cluster's design advance,
floor(natural × hang / design), in any script; a side the face does not list, or a face without the
features, takes microtype's table above, under its Latin and Common rule. `lfbd` and `rtbd` are the
visual left and right in either direction: in a right-to-left line `rtbd` hangs its start and `lfbd`
its end. Any hang keeps 2% of its cluster (what the narrowest glyph scaling leaves), and a line's only
cluster hangs at most its advance in all, its right edge taking what its left leaves. Each glyph
geometry line records which amounts set each edge (`left_source`, `right_source`:
`LITRYN_MARGIN_PROTRUSION_FONT`, `_DEFAULT` or none), and layout facts add the two to a line whose
face's data set one, so facts of faces without the features are unchanged
(`litryn.protrusion_font_margins` sets the fixture `tests/fonts/margin-bounds`, made by its
`make_font.py`). No property chooses the face's data: `protrusion: true` uses it where the face has it.

**A table of its own.** `protrusion-amounts` (LANGUAGE "Justification") sets an edge's hang for the
characters it lists before the face's data and microtype's: an edge cluster that displays one
scalar the table holds for that side hangs floor(natural × amount / 1000), in any script and in
either direction, its source `LITRYN_MARGIN_PROTRUSION_AMOUNTS`; a side the table leaves out falls
to the face and then to microtype as above, and the 2% and only-cluster caps hold. The document
reads each written list once into a table sorted by scalar (a later entry overriding an earlier one
side by side) and interns it by a digest of its contents, in the typography store for a document's
and a style's and in the document result for a paragraph's own (`litryn_protrusion_tables`). A
composition spec carries only the digest, as do shaping signatures and paragraphs' keys, so an
equal table takes stored plans and a changed one composes again
(`litryn.protrusion_font_margins`, `plan_reuse_amounts`). Properties › Composition, Edit Style and
document Composition show a list written as entries as rows of characters and left and right
percentages; a list written otherwise is shown for Source to edit.

When a paragraph with protrusion aligns to the inside or outside and its page side is
unknown, the first fit assumes a right page. For each later fit, the candidate line's
start takes the side it reached on the preceding pass. The layout records side changes
by paragraph and logical start, charged to frame storage. If any chosen line still lands
on the other side after four passes, warning 4069 marks the first affected paragraph.
Geometry uses each line's actual side throughout. Such a story currently recomposes in
full because its break decisions also depend on this page map.

Eligibility needs a cluster of one scalar the table holds, proved nonjoining Latin or Common, a
supplied face, physical order after bidi and suppression, positive advance and no backtracking;
glyph IDs never identify a character. A soft justified line of measure W fits to T = W + P_l + P_r for scoring
and replay alike, with origin −P_l; a ragged line aligns only its start (LTR −P_l, RTL W − L + P_r).
A line placed at its end or centre hangs at its aligned edges, as microtype's margin kerns place it
in LuaLaTeX's `flushright` and `center`: with S = W − L + P_l + P_r, an end-aligned line stands at
S − P_l left to right (its end hanging P_r past the measure) and at −P_l right to left, and a
centred line at floor(S / 2) − P_l, its optical width centred; each fits to W plus the allowances
of the edges it hangs at (P_r, P_l or both), and one with S below zero stays at its start.
On paper the body's edge is added to the origin once. With W = 100, P_l = 2 and P_r = 3
(`optical_origins` in `test_glyph_geometry.c`):

| Line | Fitted to | Origin | Result |
| --- | --- | --- | --- |
| Justified, filled | 105 | −2 | optical width 100 |
| Justified, space stretch limited | 105 | −2 | final 103, residual 2, optical width 98 |
| Overfull, W = 1 | W + P_l + P_r | −2 | residual −24 |
| Ragged, left to right | 102 | −2 | start aligned only |
| Ragged, right to left, L = 30 | 103 | 73 (W − L + P_r) | start aligned only |
| No allowance (P_l = P_r = 0) | 100 | 0 | |

A paragraph with protrusion selects its lines by width retirement, as one without does: no
allowance passes its edge cluster's advance, so splitting an overfull line still lowers a path's
overflow ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#width-retirement)), and the reference
build and complete traversal search it in full; a flow's search keeps its starts within a window
of lines. Open: a
letter typed near the start of a long one can still search the paragraph to its end, 0.3 s a
letter at 300 lines and 1.8 s at 3,000, 5.9 s in 1,300 repeated sentences (measured on a laptop;
see [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#resumed-search)).

## Glyph geometry

`litryn::glyph_geometry` positions glyphs page-locally (+x right, +y down; only this layer inverts
the shaper's y) from one pagination result or one checked frame flow, with no callback. A
`measurement_fragment` is one rounding domain: with cumulative design sums D_i, U_i the oriented
scale_design(D_i) and E_i = ties_even(U_i × n/d) for its expansion ratio
(`litryn_layout_scale_ratio`), a cluster's `shape_advance` is E_i − E_(i−1), the endpoint equal to
base plus delta. Suppression must be a retained prefix and suppressed suffix; suppressed clusters
emit no glyph and the delta is not applied twice.

Fragment measurement checks each cluster against its run once. For the rest of the line
the cluster's facts borrow that run and its glyph span from the immutable composition.
Placement reads them directly in visual order. Consecutive clusters of one run share the
same baseline, including the script shift, baseline shift and any drop cap descent.
Tracking uses the same facts to check that both neighbours have displayed bytes.
Each expansion or suppression adjustment must name the fragment whose retained prefix
or suppressed suffix it covers exactly. Geometry sums both signed advances while
checking each glyph's cluster number in the composition. The fragment uses
those sums to place its horizontal pen in logical order and its vertical pen in shaping order.
The retained prefix and whole fragment share the same width rule (`litryn_fragment_scale`).
During emission in visual order, each pen keeps both its design coordinate and its rounded
position. The inline pen starts at the measured boundary. The block pen starts at zero
and takes the entire accumulated vertical advance of the preceding clusters. A zero offset
or advance uses the current position. Any displacement scales the new coordinate as a whole.

Walking `visual_clusters` left to right, a cluster's `inline_end` is `inline_start` plus
`shape_advance`, `word_space_delta`, `tracking_delta` (on its pair's LEFT cluster), `fixed_tracking`,
`desired_word_space`, `desired_letter_spacing` and `math_glue_delta`, each its own field, none
scaled. Pens may move backward; nothing is clipped. A glyph's y origin is
`baseline − scale_design(Y + y_offset)`. Replay is exact:

```text
effective natural + word-space deltas = justification final
justification final + expansion deltas = expansion final
expansion final + tracking deltas = tracking final = final physical pen
```

`litryn_glyph_geometry_request.logical_start` sets right-to-left origins (`inline_origin`); an
explicit fitting record sets optical ones. Positions are body-local; display capture adds the offset
once. A frame flow emits placed lines in page, paint and column order, overset ones not at all.
The glyph builder checks the thread's columns against their frames and current pages.
If they already follow paint order it reads them directly. Otherwise it sorts an index
of just those columns by page, paint position, frame and original column index. A frame's
note areas and body columns keep their relative order. Invalid lower topology is
INVALID_ARGUMENT.

## Maths

LANGUAGE "Maths" owns the notation. Its layout derives from TeX's and the OpenType MATH table's
constants; this section, not those sources, defines it. A *constant* is the maths face's MATH
constant of that name at the size read; *em* is the face's em at the current size; lengths are exact.

**Styles and sizes.** Display (an `\equation`), text (inline), script and scriptscript, each plain
or cramped (superscripts lower). Script is at `ScriptPercentScaleDown` of the maths' size (70% where
the face gives none or more than 100%), scriptscript at `ScriptScriptPercentScaleDown` (50%). A
script or a fraction's part takes the next style down (scripts: script from display or text, else
scriptscript; parts: text from display, script from text, else scriptscript), cramped if its base or
fraction is, and subscripts and denominators always; a radical body or accented base keeps its
style, cramped; a radical degree is scriptscript; a matrix cell is text from display or text, else
its level's script style.

**Classes and spacing.** A binary operator is ordinary at its list's start or end, after a large
operator, binary operator, relation, opening or punctuation, and before a relation, closing or
punctuation; an alignment's later cell starts as if after an ordinary item. Spaces are in mu
(eighteenths of the em): **T** thin (3 mu) in every style; **t** thin, **m** medium (4 mu) and **k**
thick (5 mu) in display and text only.

| Left \ right | Ord | Op | Bin | Rel | Open | Close | Punct | Inner |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Ord | | T | m | k | | | | t |
| Op | T | T | | k | | | | t |
| Bin | m | m | | | m | | | m |
| Rel | k | k | | | k | | | k |
| Open | | | | | | | | |
| Close | | T | m | k | | | | t |
| Punct | t | t | | t | t | t | t | t |
| Inner | t | T | m | k | t | | t | t |

Written spaces: `\,` 3 mu, `\:` and `\>` 4 mu, `\;` 5 mu, `\!` −3 mu, `\quad` 18 mu, `\qquad`
36 mu; `\ ` and `~` the face's space, else a quarter em. A written space adds to the classes' space
and changes no class. Maths that sets nothing takes 3 mu.

**Large operators.** In display style a large operator is its first vertical variant at least
`DisplayOperatorMinHeight` tall, centred on `AxisHeight` in every style. With limits, operator and
limits centre on the widest; the upper limit's baseline is `max(UpperLimitGapMin + its depth,
UpperLimitBaselineRiseMin)` above the operator and half its italic correction right, the lower's
`max(LowerLimitGapMin + its height, LowerLimitBaselineDropMin)` below and half left.

**Scripts.** Shifts `u` up and `v` down start at zero for a one-glyph base (not a large or named
operator), else at the base's height less `SuperscriptBaselineDropMax` and its depth plus
`SubscriptBaselineDropMin`. `u` is at least `SuperscriptShiftUp` (`SuperscriptShiftUpCramped`
cramped) and the superscript's depth plus `SuperscriptBottomMin`; `v` at least `SubscriptShiftDown`
and the subscript's height less `SubscriptTopMax`. With both, a gap under `SubSuperscriptGapMin`
lowers the subscript by the shortfall, then a superscript bottom under
`SuperscriptBottomMaxWithSubscript` lifts both by the difference. The superscript stands at the
base's width plus italic correction, the subscript at its width, each plus a one-glyph base's
MathKernInfo cut-in (corner kerns summed at two heights, the lesser taken); `SpaceAfterScript`
follows. Primes are a superscript of U+2032 to U+2057 set before what `^` adds.

**Fractions.** The rule, `FractionRuleThickness` thick, centres on the axis, as wide as the wider
part plus 0.12 em each side; each part centres over it. The numerator's baseline is at least
`FractionNumeratorShiftUp` (display `FractionNumeratorDisplayStyleShiftUp`) up and its bottom
`FractionNumeratorGapMin` (`FractionNumDisplayStyleGapMin`) above the rule; the denominator's at
least `FractionDenominatorShiftDown` (`FractionDenominatorDisplayStyleShiftDown`) down and its top
`FractionDenominatorGapMin` (`FractionDenomDisplayStyleGapMin`) below. A binomial has no rule or side
space: parts start at `StackTopShiftUp` and `StackBottomShiftDown` (display variants), a gap under
`StackGapMin` (`StackDisplayStyleGapMin`) split between them, the upper taking the smaller half, in
parentheses as `\left( … \right)` sets them.

**Radicals.** The gap above the body is `RadicalVerticalGap` (`RadicalDisplayStyleVerticalGap`),
the rule `RadicalRuleThickness`. The sign (U+221A) grows to at least body, gap and rule, half any
excess widening the gap; `RadicalExtraAscender` stands above. A degree stands
`RadicalKernBeforeDegree` from the sign's left, raised `RadicalDegreeBottomRaisePercent` of the
sign's height; the sign follows after `RadicalKernAfterDegree`, never left of the degree.

**Accents.** The accent's attachment (its top accent attachment, else its ink's middle) sits over
the base's (a single glyph's attachment, else half its width), raised by the base's height less
`AccentBaseHeight` when positive. A hat or tilde over a wider multi-glyph base takes the widest
horizontal variant no wider than the base.

**Stretched glyphs.** A delimiter, radical sign or display operator takes its first vertical variant
reaching the size, else its assembly (each extender repeated the fewest times, at most 64, parts
overlapping by `MinConnectorOverlap`), else its largest variant. `\left`/`\right` around height h
and depth d, with δ = max(h − AxisHeight, d + AxisHeight), is `max(2δ × 901/1000, 2δ − em/2)` tall,
centred on the axis; `.` is a 0.12 em space.

**Matrices.** Rows are at least 0.84 em above and 0.36 em below their baseline and touch; cells
centre in columns one em apart; the whole centres on the axis in its delimiters.

**Equation lines.** `&` divides a line into cells, odd-numbered ones ending at their column's right,
even-numbered ones starting at its left, every second column followed by two ems. Each baseline is
`max(1.2 em, previous depth + this height + 0.1 em) + 0.3 em` below the last; several lines centre on
the axis. A trailing `\\` makes no line.

**Breaks and stretch.** Inline maths breaks where LANGUAGE "Maths" allows, after a binary operator
(penalty 700) or relation (500) of its outermost list, never inside a group, script, fraction,
radical, fence or matrix; the space after the operator is discarded at the line's end. In a
justified line each medium space of the outermost list (between items in text style, and `\:` or
`\>`) stretches by up to 2 mu and shrinks by up to 4 mu, each thick space (and `\;`) stretches by up
to 5 mu and never shrinks, each rounded once at the text's size; other spaces are rigid. At most 255
of a piece's spaces, and of the gap after it, take part. Each piece's
glyphs are placed from its own start, so a formula has no largest length; only a piece has ([LANGUAGE](LANGUAGE.md#limits) "Limits").

## Writing direction

A paragraph's base direction is its `direction` where written (inherited as `align` is), else UAX
#9's from its first strong character; there is no third value. Shaping and line order follow the
final levels. Properties for text's **Direction** writes `\block(direction: …)` round the paragraph
and **Reset** removes it; a changed direction reshapes only its paragraph. Text against its
paragraph's direction is embedded a level above
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#embedded-levels)).

- `start` and `end` are logical; `center` is symmetric; `justify` fills either way; an empty
  paragraph without `direction` is left to right.
- Caret, selection and hit regions use native edit geometry; PDF text runs left to right
  ([OUTPUT](OUTPUT.md#pdf-text-order)).
- Split lanes, spanning paragraphs (`span: 2`), a length `box-width`, tabs (`at: end` is the left in
  RTL) and leader grids measure from the column's start edge; a decimal stop puts the edge of its
  first full stop facing the tab at the stop; within one tab's segment runs take UAX #9 L2 order, the
  tab at the paragraph's level.
- The baseline grid is the same either way.

Not supported: vertical writing, right-side list markers in RTL items, mirrored insets. Optical
protrusion's table is Latin; Arabic joining is the shaper's. `litryn.composition_output` witnesses
Hebrew start, centre and end alignment and extraction order.

## Reuse

### Owned selected plans

The editor keeps one generation of paragraph-relative selected plans and one staging generation,
keyed and replayed as [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)
states, never the optimizer or its borrowed chain. Memory alone bounds the store. A new document or
font owner releases it; effectful Lua always runs. `LITRYN_NATIVE_PLAN_REUSE=off` is the uncached
control; Developer diagnostics → timing → frame → planReuse shows hits.

### Generated numbers

A number the document gives (a heading's, a caption's, an equation's or an item's, a note's mark,
and what a `\ref` or a contents entry shows of one) looks exactly as the same number typed there
does: the same glyphs in the same places, kerned with each other and with the characters beside
them, and hanging past a line's edge by the same amounts.

An edit that adds an item, a heading or a note moves the number of every later one. So that their
paragraphs stand, the text holds a 0 for each digit that is read where the text is shown, and which
element's label it is (`litryn_text_digits`). Itemization, shaping, line breaking, composition,
layout and a paragraph's key read the 0. What shows text (paint, PDF, SVG and HTML, the structure
tree, search and selection) reads the digit from the semantic index's numbers, which the text holds,
and its glyph from the ten its run has. A number that keeps how many digits it has and changes in
such digits alone changes what is drawn and nothing else.

A digit is read so only where it is set as the 0 is, by another glyph alone. The text holds any
other digit itself (`litryn_label_digits`), told by its value and its place in the number:

| A digit the text holds itself | For example |
| --- | --- |
| By itself it has another advance or offset than the 0, or is set by no glyph or several | a 1 and a 3 raised in EB Garamond |
| It is set otherwise beside another digit of the number than by itself | both digits of an 11 in Tinos, which sets two 1s closer |
| It is set otherwise than a 0 as the number's first or last, beside the characters there | a 7 after an f in Caladea |
| It ends a number, and beside another one there some pair of digits is not set as two 0s are | 4/5 with `fractions` in IBM Plex Mono, one glyph |
| It hangs otherwise than the 0 past a line's edge, by the font's margin data or a `protrusion-amounts` entry | under `protrusion` alone |

Where the 0 itself is set otherwise beside some digit, and where no other digit is set as it is, the
text holds all ten.

A list's marker is one line beside which nothing stands, and no width but its own follows from its
digits. Its text holds none of them where each is one glyph and every character's place follows from
what it takes by itself and beside the one right before and after it: an item that moves from 10 to
11 then changes what is drawn and nothing else, in Tinos and in old-style digits of any width. The
ten glyphs of the marker's run hold what each digit takes more than a 0, and the pairs of the
marker's characters that stand otherwise together (`litryn_typesetting_digit_glyphs`,
`litryn_typesetting_digit_pair`). Where it is shown, its characters move by those
(`litryn_run_shift`), so its gap ends at its item's text by the width it is shown with. A font that
sets another glyph beside a digit, as Inter raises the parentheses of `({n})`, has the text hold
the digits as above.

Which digits those are is asked when a paragraph that shows a label ends, or a chunk of a long one
(`litryn_typesetting_digits_own`): each of the ten is set by itself, beside each other, with each
other across what stands between two numbers, and as the number's first and last among as many as
four characters before and after it, in the face the text before it gives the digits and with a
script's own glyphs where the face has them. How a text falls into runs, and which face and which
glyphs a run takes, the question and the paragraph's shaping have from the same functions
(`typesetting_run_text.h`). Where the shaper lets the text be cut at both ends of the number, with
any digit there, only the one drawn character on each side counts. The answers are kept by style and
by the characters that count, so a list or a text full of notes asks once. What a paragraph's chunk
reads of a label holds which digits its text has itself
([PUBLISHING](PUBLISHING.md#realization-by-chunk)), so in Tinos an 11 that becomes a 12 makes its
paragraph again and a 12 that becomes a 13 does not.

The text holds every digit itself where they are not asked about: in a paragraph with a drop cap or
a first line's style, in text set to the left, in a script inside a script, with an object in it or
in several faces, beside an object, a soft hyphen, a mark of another style or a row of characters
that show nothing, in small capitals the face lacks, where the ten have several faces, in a run of
more than sixteen, and of an element with no number to be read by (`litryn_semantic_element`). In a
long paragraph that is in several chunks it also holds those near the end of one, where a character
past that could set them otherwise.

A number that is one whole shaping run (a raised mark, a note's label; not a number sharing its
text's run, nor one shaped with a margin note beside it) reaches composition, by the digits its text holds, only through its run's shaped glyphs and the hang
of its edge clusters (`litryn_paragraph_number`). Every digit has the same line-break, grapheme,
bidirectional, script and joining classes, so its digits change no break opportunity, no level, no
other run's glyphs ([TYPESETTING](TYPESETTING.md#a-runs-context)) and no word, hyphenation or space;
a number's digits read left to right in a line of either direction, so its first cluster meets a
line's left edge and its last the right. What different digits can change is the run's glyph
advances and offsets (its width, and how justification, expansion and tracking spread over it) and
what its edge digits hang by: under `protrusion`, a `protrusion-amounts` entry or the face's own
margin data, and nothing by default. A paragraph's key therefore writes the number's digits as zeros
and holds instead its run's face, units, script, direction, level and capabilities, each cluster's
place, length, glyph count and flags, and each glyph's advances, offsets and flags without its glyph
identity. Its plan's own part of the key adds the fitting policy's answer for its first cluster's
left edge and its last cluster's right, at an advance that names the share exactly. Equal keys
compose the same lines; the plan found shows its own identity only where its digits were these, and
a new one otherwise, so a display match cannot keep a page showing other digits. A fitting policy
that reads edges without a per-cluster answer
(`litryn_paragraph_interactive_options.fitting_intrinsic`) keys the digits themselves.

### Owned presentation reuse

The `owned-shell-v1` adapter keeps one iframe realm and its native paint, stages each publication
off-document as a new reader generation (retiring one is terminal) and checks associations before
adoption ([OUTPUT](OUTPUT.md#browser-and-live-lifecycle)); source commitment and stale-paint
retirement stay in the parent's ordered pump. Paint identity covers every paper and glyph element,
order, viewport, transform, metric, face, glyph, logical length, resource namespace and outline
bytes, not the page-relative diagnostics; hashes, glyph IDs or text alone never certify reuse. Only
listener-free paint survives: a kept page is not parsed again, its reader checks the section tag,
and adoption writes only differing attributes (`bindRetained`). Each [glyph run](OUTPUT.md#glyph-runs)
is a canvas layer; a run whose glyphs alone change keeps its equal ends and redraws the changed band
(`litrynGlyphPlan`, `litrynGlyphApply`), every outline still checked (`tests/native_paint_reuse.mjs`).
A layer draws at its shown scale, one canvas up to 8 Mi device pixels, else 512-pixel tiles near the
view (`litrynGlyphFollow`). `reusedPages`, `retainedRoots` and `reusedDraws` count the work;
`LITRYN_PUBLICATION_UPDATE=full` is the uncached comparison.

### Current metadata and resource binding

`nativePaintReuse: current-metadata-v1` and installer `visualMetadata: 1` identify the adapter. A
draw's outline is `g<face * 2^32 + glyph>` in the checked namespace; a missing path refuses the
publication. `litrynPreviewInstallation.diagnostic`, `outline` and `glyphs` return copied current
records and grant no authority; one side table and one candidate are bounded by the artifact's draws
(`diagnosticDraws`).

### Bounded installation sections

An update is a [`native-sections-v2`](PUBLISHING.md#update-transport) envelope whose headers bind
document, revision, publication, length and SHA256, verified before decoding; its snapshot is
admitted at staging, and the text it leaves out when somebody first looks into it. Installations are
serialized; an obsolete transfer drains (`queue.draining`) unstaged, so at most two exist, each with
a 15-second deadline. A failed import leaves earlier paint inert and source available for Retry.
Cold/full HTML is the reference route.

### Within-preparation reuse

Within one preparation, certified facts replace exact evaluation only where proved
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#original-identity-patch-reuse)); ordinary final
fitting and adjustment replay stay authoritative. Optical certificates need displayed bytes, physical
order, suppression, stable metrics and each edge's level, with nonbacktracking per glyph.
`litryn_compose_prefix_original` proves a RIGHT prefix identical to one original fragment and keeps
its real `logical_end` as the incoming floor. `fitting_glyph_visits`, `prefix_identity_queries` and
`patch_space_visits` count the work.

### Outgoing reconstruction equivalence

`reconstructed_spacing_intrinsic` admits prepared unsafe destinations (NULL keeps the exact route);
`litryn_line_reconstruct_can_reuse` reruns admission for the break, and for a selected line at its
actual start and incoming floor, both strictly before the retained LEFT start, so no probe or BOT/EOT
flag changes; LEFT may begin its run, where every such line's probes end. The admitted
subset is whole clusters (`litryn_typesetting_cluster_whole`) at any level, nonnegative advances, one
fragment per side and a trailing ordinary-space suffix inside LEFT. With `reuse_verify` a selected
one is rebuilt and every field of its `litryn_line_reconstruct_result` compared
(`paragraph_optimizer_outgoing`).

### Source scheduling and reader storage

An isolated acknowledgement requests rendering in the next task; further ones within 64 ms use a
16 ms trailing window under a 64 ms non-extending maximum, and the pump still drains source commands
first with one native request. History, visual commands and Retry schedule at once. Packets decode
through `atob` after alphabet, padding and size checks; retirement frees the reader, and
`litrynPreview.storage()` reports bounded counts only. SVG draw diagnostics use the version-3
`data-draw` tuple of `text_svg.h`, page-relative so unchanged pages keep their bytes. A boundary's
cluster is searched in the shaping row whose text holds its byte (`litryn_typesetting_cluster_lower`),
back from the farthest it can be: each cluster has a byte at least, and in most text it is there.
Gaps still yield the following cluster. Flow measures
runs and clusters where a query first reads them, a shaping row at a time. It keeps every run's
measure and those of the 16,384 clusters read last: an earlier row read again is measured again.
Whole-story measurement uses the same calculation across all paragraphs.

## Oracles

Each module keeps an independent full recomputation beside its incremental route:

- typography and itemization: complete-body queries, fixed text and paragraph counts (`test_text_itemize.c`),
  the document oracle's record counts;
- typesetting: fake font and shaper callbacks; the adapter with and without its cache; optical
  kerning against `tests/optical_kerning_oracle.h`;
- line breaking: all 19,346 LineBreakTest vectors (80,131 positions) with a mutated control;
  dictionary segmentation against the compiler's reference over `tests/line_dictionary_cases.json`;
- hyphenation: a reference matcher over source patterns, 866 fixtures across every pack, damaged
  and truncated packs (`cmake/HyphenationPacks.cmake`, `tests/hyphenation_packs.c`);
- flow and composition: the standalone greedy flow for safe lines and an independent rescan of
  signed prefixes;
- justification, expansion, tracking, protrusion: exact distribution fixtures and native/Wasm value
  fingerprints (never pointers or padding);
- glyph geometry: a small-integer oracle checking every position without production helpers;
- selection: the exact optimizer and exhaustive path oracle
  ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)); cold preparation and cold/full presentation
  stay required controls beside plan and paint reuse.

Every module sweeps allocation failure and retry, detaches source, and checks locality; platform
results are in [VALIDATION](VALIDATION.md).
