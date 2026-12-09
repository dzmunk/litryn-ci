# Unicode deletion

[WHITESPACE.md](WHITESPACE.md) owns explicit-space behavior, including ordinary Paragraph whitespace normalization
and source-aware literal input.

Collapsed backward/forward deletion is implemented in the optional editing library.
The dependency-free core remains independent of Unicode segmentation libraries.

Production editing links one pinned utf8proc snapshot privately through
`litryn_editing`. The exact import and Unicode conformance corpus are recorded under
`dependencies/utf8proc/` and `tests/unicode/`.

## Command boundary

The editor action layer resolves one exact current visual target to a source caret and
an authored deletion domain. Unicode selection then receives:

- the authoritative source and exact revision;
- the current authored result;
- the selected Text handle/domain, optionally with a borrowed validated fixed-format
  Paragraph projection;
- an exact source caret; and
- direction.

The Unicode backend does not search for another visual target, mutate source, or own
the edit plan.

The same backend serves admitted ordinary Paragraphs with or without root
configuration. Configuration headers and non-Paragraph source stay outside the
Unicode domain. Root context does not relax whole-domain UTF-8 validation, scalar/grapheme boundaries,
fragment/CRLF atomicity or surviving-seam checks. After authentic discovery, one
cluster covering the complete visible ordinary domain can take the separate
[blank-marker clearing route](WHITESPACE.md#clearing-the-final-visible-grapheme).
It skips the survivor pass only because no logical survivor remains. The generic
selector/survivor API keeps its empty/horizontal-only refusal.

## Grapheme selection

`litryn_editor_delete_select()` selects one extended grapheme cluster using two
streaming source passes:

1. discovery over the original authored Text representation;
2. survivor/seam validation after removing the candidate cluster.

The split `discover` / `survivors` entry points expose the same passes for
measurement and tests.

Both passes:

- stream source spans; they do not flatten the Text;
- keep bounded segmentation/UTF-8 state;
- allocate no segmentation buffer;
- build no dense caret map;
- reject invalid literal UTF-8 rather than repairing it;
- preserve exact source byte intervals.

The implementation may skip grapheme-pair calls where BOF/EOF survivor seams are
already proved, but it keeps the same strict decoding and stream-state semantics.

## Range endpoint validation

`litryn_editor_delete_validate_range` uses the same pinned segmenter and source
fragment stream as collapsed discovery. One streaming pass proves both ordered
endpoints are grapheme boundaries and validates every relied-on literal byte,
including bytes after the range. Atomic and folded-whitespace interiors are exact
misses. Pair calls can stop once both boundaries are proved; UTF-8 validation cannot.
No repeated per-grapheme discovery, flattened Text or boundary array is constructed.

`survivors` accepts a SELECTED extent only from authentic `discover` or
`validate_range` on the same unchanged source/result/domain. The former certifies one
grapheme; the latter certifies a possibly multi-grapheme interval. Partial selections
retain the existing seam and representability checks. Complete visible selections
skip survivors because no logical content survives and use structural blank-marker
clearing. They do not relax generic empty/horizontal-only survivor refusals.

## Authored fragment mapping

Deletion is defined over displayed grapheme semantics while edits remain exact source
byte ranges.

Current fragment mapping includes:

- LiteralBytes: strict UTF-8 scalars with exact source bytes;
- EscapedPunctuation: one displayed punctuation scalar mapped to the complete source
  escape;
- HorizontalWhitespace: one ordinary U+0020 mapped to the complete ASCII space/tab run;
  no interior source boundary, ordinary-horizontal survivor classification;
- ExplicitSpace: one preserved U+0020 mapped to the complete command spelling;
- HardBreak: one LF retaining the complete command origin; the stream includes
  adjacent suppressed ordinary formatting in its derived editing extent;
- SoftWhitespace: an ordinary contribution retaining complete LF/CRLF/CR spelling.
  Consecutive same-Text ordinary contributions stream as one U+0020 whose source
  extent covers the entire sequence, including adjacent horizontal whitespace.

Grapheme state may cross fragment boundaries, so a cluster can include an escape or
SoftWhitespace or ExplicitSpace followed by literal combining marks. Unsupported/noninteractive
fragments stop the command rather than being guessed through.

## Outcomes

The selector distinguishes:

- selected cluster;
- Paragraph/Text edge;
- noninteractive representation;
- caret that is not a grapheme boundary;
- unrepresentable source edit;
- merged survivor seam.

These are semantic command outcomes, not operational errors.

After selection, the authored planner owns source shielding, blank-marker
clearing, structural correction and exact post-selection finalization.

## Structural marker correction

A genuine outward EDGE at an eligible ordinary or fixed-format Paragraph boundary can also remove
one adjacent blankline marker. The original domain is completely validated before
neighbor lookup; the shared correction adapter then validates both surviving Texts.
These are separately measured passes, including repeated validation of the originating
Text. SELECTED and non-grapheme-boundary outcomes never enter marker correction.
General Paragraph joins remain outside this bounded correction.

## Conformance and portability

The production dependency is pinned; the repository includes official Unicode
GraphemeBreakTest data and test-only allocation traps/negative controls. Native GCC,
Clang, sanitizer and wasm32 proof builds use the same segmentation backend and corpus.

No platform text API, locale, normalization or system grapheme service participates in
the command.

See [the Unicode proof README](../tests/unicode/README.md) for current conformance
commands and [DELETION.md](DELETION.md) for the complete editor/planner contract.

## Performance

The production path materializes neither a segmentation array nor a caret map.
Regression tooling compares production against a test-only full-pair reference and
requires identical defined non-time command/source results with non-increasing deletion
boundary work. Navigation currently evaluates every pair in both copies. The reference
removes only the consecutive-pair gate and endpoint-seam shortcut; it preserves full
suffix decoding and is not an independently authored Unicode algorithm. Object-export
and link-map checks isolate all six stream entry points from normal production targets.
Hand-specified projected/range/navigation witnesses and six semantic mutation controls
supplement the mandatory pinned official conformance tests.

Current performance gates are summarized in
[VALIDATION.md](VALIDATION.md).

Suppressed Paragraph-edge horizontal bytes remain inside the validated source
domain but outside its logical scalar stream. Discovery cannot target them, and
survivor validation cannot treat them as displayed graphemes. Whole-domain UTF-8
validation remains mandatory. The profile supplies exact prefix/suffix extents;
source planning protects surviving separators and owns the finalized caret. An
otherwise display-empty whitespace-only survivor is unsupported.

Gap/blank-marker directional correction likewise uses structural staging followed by
the existing outward boundary discovery on both surviving Paragraph domains, including the
complete canonical fixed-format projection where needed.
Each side must report an exact EDGE after complete UTF-8 validation. It does not
delete that boundary's grapheme or fabricate a survivor stream. Per-side discovery
work is recorded separately from ordinary deletion's original/survivor passes.

## Forced-break deletion

HardBreak contributes one U+000A to the existing pinned Unicode stream, with its
complete same-Text line-edge whitespace coverage. Original, range and survivor
passes share this representation; no second segmenter is used. Deleting the break
in `a\newline{}b` removes [1,11), returns 1/AFTER_PREVIOUS and yields `ab`.
A grapheme-merging survivor seam still refuses. Complete break-only clearing uses
POST_BLANKLINE. Comment-bearing removals, cross-owner coverage and partial edits
beside retained physical-newline formatting are refused before source mutation.
Horizontal retained formatting permits partial edits after the source planner proves
resulting coverage. Unicode validation still certifies the original selected content
and logical survivor seam; it does not infer the resulting source caret from the
old selection start. A surviving HardBreak remains visible content and prevents
whole-Paragraph clearing.

## Fixed-format Paragraph validation

For the bounded formatted-leaf route, the same segmenter streams the canonical
Paragraph projection. It decodes every relied-on literal fragment, including hidden
source formatting, and emits only the projected scalar/atom contributions. Source
wrappers are not characters or segmentation resets. A genuine boundary between
leaves can have two distinct source-side representations; neither authorizes
removing the intervening wrapper syntax. Discovery consumes each logical boundary
once: Backspace ends at its after-previous representative, while Delete starts at
its before-next representative. Either exact representative selects the same adjacent
grapheme; the original current caret is never moved or snapped. Navigation keeps its
separate landing/affinity policy, and checked ranges keep their endpoint contract.

The action resolves the entire discovered extent to one Text owner through the same
current projection. The owner can differ from the initiating caret's Text. Its exact
fragment origin, context and visible leaf bounds replace the initiating leaf facts
before existing source planning; no additional projection or persistent context is
acquired. A cluster spanning multiple Text owners still refuses without mutation.
Complete leaf loss is distinct from complete Paragraph loss.
The original and survivor passes allocate no character/boundary arrays. Projection
construction and source planning are measured separately.

## Document survivor seams

Checked document deletion validates each affected Paragraph's exact clipped range
over its complete projection. Only retained edge Paragraphs enter the survivor pass.
The shared scalar stream omits the selected original-coordinate interval while
keeping one pinned grapheme state across both projections. No synthetic Paragraph
boundary or fabricated single-Paragraph deletion candidate is introduced. Complete
interior removal has no survivor segmentation cost. Combining, ZWJ and odd/even RI
seams are independently tested, along with invalid suffixes and exact atomic edges.

## Displayed seams

A native edit that joins text across a paragraph break, or types over a range ending in another
paragraph, proves its seams in the evaluated text it shows, apart from the authored planner that
wrote its bytes (`litryn_editor_delete_validate_text_seam`, called by the live session before
commit). The kept text from the first paragraph's start to the range, the typed text, and the first
scalar kept after the range stream through one stateful grapheme context; every seam between two
nonempty parts must be a boundary. Backspace at a paragraph's start and Delete at its end stream the
two whole paragraphs. A combining mark, a ZWJ continuation, a Hangul jamo continuation or a regional
indicator pairing across the seam refuses with the bytes kept; any other scalar, non-ASCII included,
joins as written. A typed tab streams as a space. Only the first kept scalar after the seam is read.
Root text, a `\block`'s body and an inline scope's flow use the same proof.

## Shared Unicode dependency

Optional typesetting independently consumes the same utf8proc 2.12.0 / Unicode 18
pin for EGC fallback atomicity. It never calls editing. Its SheenBidi 3.0.0 + Litryn Unicode-18 data/runtime patch and
optional HarfBuzz 14.5.0 pins are coordinated with this version; see
[TYPESETTING.md](TYPESETTING.md). A Unicode upgrade must update both consumers,
conformance data, manifests and fixtures together. Editing's mutation/segmentation
contract remains unchanged.

## Unicode generation and GB9c

The current Unicode generation is **18.0.0**, UAX #29 revision 49, implemented by
released utf8proc 2.12.0. GB9c follows that revision. The Balinese, Bengali and Zanabazar
witnesses at `GraphemeBreakTest.txt` lines 871, 875 and 879 are one EGC each, and
forward and backward deletion consume the whole EGC, including across fragmented source
storage. No Litryn exception exists. Source spelling, whitespace, source mapping and transport are unchanged.

The full final corpus contains 853 vectors / 3061 boundary positions / 661
nonbreaks. The offline manifest, runtime version assertions and native/Wasm probes
must agree. Bidi/script and optional shaping migrate with editing; this does not
make shaping clusters or source caret stops equivalent to EGCs.
