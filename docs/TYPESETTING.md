# Typesetting providers and conformance

This document pins the third-party providers of [text composition](TEXT_COMPOSITION.md): their
versions, build isolation, data and conformance evidence. What each stage does with them is
TEXT_COMPOSITION's.

## Targets and Unicode compatibility

~~~text
litryn_typesetting_harfbuzz -> litryn_typesetting -> litryn_core
                |                    |      |
        optional HarfBuzz       SheenBidi  utf8proc <- litryn_editing
~~~

`LITRYN_BUILD_TYPESETTING` and `LITRYN_BUILD_HARFBUZZ_ADAPTER` both default OFF.
The adapter requires typesetting explicitly; an inconsistent configuration fails.
Core has no third-party dependency. Typesetting can build with editing OFF and
never calls editing. Its tests exist only when its target does.
Litryn remains C17. Generic builds use committed Unicode C tables and require no
C++ compiler. Only the optional vendored HarfBuzz provider enables C++ for its
upstream library. Neither provider downloads anything during configure/build.
A separate opt-in dependency-maintenance script uses the retained SheenBidi C++
generator; ordinary Unicode builds use committed C tables.

**Litryn Unicode generation: 18.0.0**. Every Unicode-sensitive production
dependency in a build targets this generation:

| Consumer | Dependency | Exact upstream commit |
| --- | --- | --- |
| Graphemes (editing and typesetting) | utf8proc 2.12.0 | `79cdd5ab40c79afa559f689ffc13b76812dee1ac` |
| UAX #9 and #24 | SheenBidi 3.0.0 + Litryn Unicode-18 data/runtime patch | `cfe430e7375a7845b679adae9d51dac6deaa8858` |
| UAX #14 | libunibreak 8.0.1 + Litryn Unicode-18 / revision-57 patch | `ff24f284a567a006c183b3507b6c650d6ec68b94` |
| Optional shaping adapter | HarfBuzz 14.5.0 | `863d3f7787c6df18d20e4535c5906bf3eb803bd5` |

SheenBidi's retained C unity runtime and notices are under
[dependencies/sheenbidi](../dependencies/sheenbidi/README.md). `modules` checks its
file hashes and the final UCD input hashes. Upstream SheenBidi remains version
3.0.0 (originally Unicode 17); Litryn regenerates its bidi/category/bracket/mirror/
script tables from final Unicode 18 data and appends Jurc, Pcun and Seal script
identities/tag conversion. See its [patch manifest](../dependencies/sheenbidi/LITRYN_PATCHES.md).
UAX #29 revision 49 and UAX #9 revision 52 conformance use final Unicode 18 corpora; an isolated
probe tests SheenBidi's official L1/L2 expectations.
[libunibreak](../dependencies/libunibreak/README.md) is not an upstream Unicode 18 release: three
tables are regenerated from final Unicode 18 inputs, and the LB12a BA/GL pair and the faults of its
rules that text can meet are repaired
([patches](../dependencies/libunibreak/LITRYN_PATCHES.md)); only line breaking and its lookup
primitives are retained, with their zlib/libpng notices. Its independent C probe checks all
**19,346 final LineBreakTest vectors, 80,131 positions, 32,021 allowed**, before Litryn's grapheme
and shape restrictions, with no skips, a mutated-expectation control and named revision-57 FIGURE
DASH, EN DASH, SOFT HYPHEN, BA/GL and lookahead controls; `tests/unicode/audit.py` checks corpus,
input and runtime hashes. Dependency maintenance is offline and opt-in.
HarfBuzz is optional and exactly pinned. Adapter ON defaults to
`LITRYN_HARFBUZZ_PROVIDER=vendored`, building the unmodified upstream snapshot in
[dependencies/harfbuzz](../dependencies/harfbuzz/LITRYN_PROVENANCE.md) offline.
The optional `system` provider requires exactly `harfbuzz=14.5.0` and `harfbuzz-subset=14.5.0`
through pkg-config.
Unknown providers fail configuration. Compile-time and runtime version guards
remain authoritative for both providers; no other release is substituted.
A Unicode upgrade must coordinate all these dependencies, notices/manifests,
conformance data, typesetting fixtures and editing Unicode fixtures.

## HarfBuzz build isolation

The full unmodified 14.5.0 commit snapshot and per-file hashes are committed under
`dependencies/harfbuzz`. Litryn-owned `cmake/harfbuzz/CMakeLists.txt` invokes the
upstream multi-source CMake library build in a separate directory scope. A private
`litryn_harfbuzz_dependency` interface connects either provider to the adapter, and
`litryn_harfbuzz_subset_dependency` the subsetter to the PDF writer (`text_svg`) alone;
generic typesetting and every downstream layout target remain backend-neutral.
No fetch, generated amalgamation, global compiler flags or upstream installation
is involved. Litryn stays C17; only vendored-adapter configurations enable C++.

The shaping library retains font/face/buffer/shape APIs, glyph flags, monotone
clusters and BOT/EOT. The subset library writes the PDF's embedded fonts
([OUTPUT](OUTPUT.md#pdf-fonts)): its plan, glyph set, table drop list, flags and variation pinning,
nothing else. Utilities, raster/vector/GPU libraries and demos,
Cairo, FreeType, Graphite2, GLib/GObject, ICU, CoreText, Uniscribe/GDI/DirectWrite
and introspection are disabled. Upstream's CMake frontend defines no tests,
documentation or benchmark targets. Python/pkg-config discovery is disabled in
this scope. A parent `freetype` target is rejected because this upstream frontend
would otherwise enable FreeType implicitly. Upstream headers are system includes
for Litryn warning checks; upstream source is not formatted or tidied by Litryn.
One limit is Litryn's: HarfBuzz allows a run 4,096 operations for each character, against fonts that
would keep it busy, and its `int` has no room for those of 524,288 characters, so it refused such
runs. From there on a run has as many as an `int` holds. A `system` HarfBuzz keeps its own bound.

An upgrade is an explicit pin/provenance/Unicode compatibility change, never an
automatic latest-version update. Revalidate generic publication, cluster
monotonicity, BOT/EOT, UNSAFE_TO_BREAK, UNSAFE_TO_CONCAT and its capability,
a run's context, reconstruction, discretionary transformation, composition, optimizer evaluation
and replay, and native/Wasm determinism. Keep the exact compile/runtime guards.

### A run's context

Each run is shaped in a buffer of its own text, the paragraph around it given as the buffer's
context (`litryn_typesetting_shape_request`). HarfBuzz 14.5.0 reads that context only for the
joining type of the characters beside the run (Arabic and the other joining scripts) and to decide
whether a mark that begins the run needs a dotted circle; no GSUB or GPOS lookup, in any face,
matches a glyph outside the buffer. So a run's glyphs depend on its neighbours' text only through
those joining types, including whether the context is empty, and of each side only up to its nearest
character that is no mark or format character. The adapter test uses Amiri to check that the beh
after a fatha changes form when the preceding letter changes its joining type. A provider must
observe this context contract.

The default shaper reads no joining types. So a run of a script HarfBuzz sets with it (Latin, Greek,
Cyrillic, Armenian, Georgian) whose first character is no mark stands alone: its glyphs follow from
its own text and the request's other fields, and the adapter's cache may keep them.

Every ASCII digit is non-joining. Adding or removing digits within a nonempty number
therefore leaves a non-joining character on both edges
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#generated-numbers)). A digit read where the text is shown is
shaped as a 0 in the run it would stand in if it were typed, and that run has the glyphs of all ten
(`litryn_typesetting_digits_of`). The adapter test shapes the
[digit context fixture](../tests/fonts/digit-context/README.md), whose `calt` substitutes x after a
digit and y before one: in one buffer they fire, and with the digit outside the run, as context,
they do not, whichever digit it is.

### Shaping an edited paragraph again

A paragraph made again is compared with the one it replaces: the text they have in common from its
start and to its end, of the same characters, styles, scripts, objects and tab stops, at the same
embedding levels and with the same bracket pairs (`litryn_shape_text_common`, `keep_analysed`). At
each end it keeps the records of that text up to an edge (`typesetting_window.h`), and only the text
between the two edges is decoded, given its fonts and shaped. This holds wherever the change is and
in either direction. A drop cap's letters have one size and end where the paragraph says. So they
are kept only whole, with an edge past them, and only where the two paragraphs state the same cap;
the text after a cap can be kept without it. A [styled first line](#first-lines) is kept as far as
both set it in that style.

Where other paragraphs than before stand in a place, as after an Enter, each is compared at each of
its ends with up to three that stood there: the one as far from the first, the one as far from the
last and the one it was. The one it has most in common with at that end is taken. A list's item is
two paragraphs, its marker and its words, so a paragraph made one is its second and still last.
White space taken away before a paragraph's end is an item without a byte. Where one of the two
texts has such items alone at its end, they are no part of what is compared.

An edge lies before a cluster that starts a grapheme and is no mark, in text set at its own size on
its line, or at the start of a script after ordinary text when the whole script is shaped again.
Each script, even one of several made by a single call, chooses its glyphs as a whole. No edge
lies inside one or before an object, which could be a margin note its text joins. Either a run
starts there or the cut is inside one:

- Where a run starts, only the joining context reaches across. Keep the nearest character on the
  other side that is no mark. At a script's start, or just before a kept run, one printable ASCII
  character may replace another there. Both are nonjoining with the same grapheme break property.
  The script must still start there. A character of no script may have taken its face from changed
  text further back, so that no run starts there any more, and then the edge does not hold.
- Inside a run the provider must return `CONCAT_SAFETY_VALID` for both shapes. The cluster after
  the cut must be clear of both hazards in both. A kerned pair can be safe to concatenate and still
  mark its second glyph unsafe to break, which says something of the glyph before it. The new text
  is shaped through the cluster after the cut, rounded out to a grapheme, since the end of a buffer
  carries no flags. Those glyphs are then left out.

A margin note shaped in one buffer with its text has no edge at its own run. Where the shaper would
not set the two apart, the note and the text on either side are shaped alone, and no edge lies in
that text. An edge that does not hold is looked for again 16 bytes further on, then twice as far each
time, so at worst the whole paragraph is shaped.

Levels, scripts and bracket pairs are matters of the whole text, but a letter with a direction and a
script of its own settles what is read on each side of it. So an edit has only a window analysed, as
if it were a paragraph: from the last such letter before the change to the first one after it
(`litryn_shape_settles`, `changed_window`). The two stand in the same bracket pairs. In a pair they
stand at the paragraph's own level, which the pair then has too, whatever else is in it. The records
say which brackets have a partner (`litryn_typesetting_scalar.paired`), and each row how many pairs
are open at its start. The window's result stands if nothing loose on one side of such a letter can
join something on its other side (`window_stands`): a bracket without a partner, an embedding, an
override or an isolate, or more open brackets than the algorithm has room for. Otherwise the whole
text is analysed. A text joined to one of the other direction is analysed to its end. The text
between a bracket typed or taken out and its partner is shaped again.

Verification compares the result with a fresh shape. `litryn.typesetting_window` does so for random
edits against a shaper that joins, kerns, ligates and refuses, and fails each allocation in turn.
`litryn.typesetting` compares parts of texts with the whole, for every letter and every character
that reaches no further than to the letters beside it, and the bracket pairs with SheenBidi's levels.

Shaping cuts [rows](PUBLISHING.md#realization-by-chunk) where the text on either side can be read
alone (`litryn_shape_apart`): before a letter or an ideograph after a space or a tab, or before an
ideograph after another. There no rule of [line breaking](TEXT_COMPOSITION.md#opportunities) reads
across, and no word goes on. So what an analysis finds in a row stands wherever the row does. A
digit starts no row, since a number is read from what comes before it, and a letter of a script
whose letters can wait for the next does not either. A paragraph is cut at the first such place 512
clusters or more into a row, as long as more than 1,024 are left; text without one, as one endless
word, stays one row.

Each row owns its scalars, graphemes, glyphs and clusters in one allocation. Keeping a row holds
only that row's arrays. Runs can cross rows and have a separate shared block. A cluster and its
glyphs always stay together. The rows before the one the first edge is in and after the one the last
is in are shared. The records between are made or copied, with a neighbouring row's where they
would make a small one. A line crossing a cut still measures a single run, and reads its clusters
and glyphs in place.

With the session's record counter a retained paragraph names its shaping. Keeping the same
records under a new signature preserves the name. A new shaping names the earlier shaping at
each certified edge and counts the records taken from it, including those copied at a row cut.
A split can take two ranges from one paragraph and a join can take them from different
paragraphs. A missing counter or an unrepresentable count supplies no evidence. The numbers
hold no reference to the earlier shaping, its text or its source.

What a paragraph is shaped from is signed for each [chunk](PUBLISHING.md#realization-by-chunk) of
its text on its own. A changed paragraph takes that of every chunk it still has, in the same styles,
from the paragraphs it stands in the place of (`take_piece`). So an edit in a long styled paragraph
signs the chunks it made again (`tests/test_parted_paragraphs.c`).

### First lines

A first-line style ([LANGUAGE](LANGUAGE.md) §4) covers its paragraph's text up to the end of the first
line, and that end is chosen in shaped text ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md),
`litryn_paragraph_optimizer_first_lines`). So the paragraph is shaped as a probe first, only its
opening in the style: 1,024 bytes or a few more, to a letter after a space or another place where
neither shaping, a word nor a line break reads across (`litryn_shape_apart`), or all of it up to its
first line break. A probe whose opening gives out before the line is known is made again with four
times as much. Then the paragraph is shaped with the style up to the chosen end
(`litryn_typesetting_choose`); of the probe it keeps all but the rest of the opening.

The choice reads the text up to the last break it tries. What decides the records and the breaks up
to there is that text, an edge past it and a place where nothing reads across
(`litryn_shape_decided`); the paragraph's mark holds how far that is. While so much of the text, its
styles and what else the choice reads (the measure, the hyphenation) are as they were, the end stands,
and an edit after them is shaped as in any other paragraph. An edit among them has a new probe made,
which keeps the text past its opening.

An automatic hyphen may end the line only where the style leaves every letter up to the first line
break the face it has in its own style. A style of the same family, language, weight, width and slant
always does. For any other a probe is made longer until it holds a letter with another face, so a
paragraph with none is read to its first line break.

## Line-breaking word lists

The word lists of [dictionary line breaking](TEXT_COMPOSITION.md#dictionary-line-breaking) are
ICU's at tag `release-78.3` (commit `21d1eb0f306e1141c10931e914dfc038c06121da`),
`icu4c/source/data/brkitr/dictionaries/`, vendored
unmodified under `dependencies/line-dictionaries/` with ICU's `LICENSE` at that commit and a
manifest (`manifest.json`) pinning each file's SHA-256:

| File | Script | Words | Longest | Bytes | SHA-256 |
| --- | --- | ---: | ---: | ---: | --- |
| `thaidict.txt` | Thai | 26,383 | 20 | 493,054 | `3166abde40c0f44ab91c28f5ce96d7d1472cb7882e1c0bda0a72f8f69dba4274` |
| `laodict.txt` | Lao | 30,550 | 32 | 673,894 | `3c876934a3fa81031d2333525eafaca6a7c9f842e3b98f18c38880420afb5d36` |
| `khmerdict.txt` | Khmer | 81,028 | 19 | 2,031,114 | `87bee2d17cd5148aa36957eb05409eefc124de8ad519b81b789298ef3e60b5d9` |
| `burmesedict.txt` | Myanmar | 41,120 | 33 | 1,164,408 | `61d8abc3d9102b2f9bf0c9f44db0d7ab89b18172d8cd26832e4c83174bd8673b` |

(Longest is in scalars; every word is already NFC; Khmer and Burmese words may hold U+200C ZERO
WIDTH NON-JOINER and U+200D ZERO WIDTH JOINER.) All four are under the Unicode License v3
(`Unicode-3.0`), the notice each file's header names; the Lao list is also under Brian Eugene
Wilson and Robert Martin Campbell's two-clause BSD licence and the Burmese list under LeRoy
Benjamin Sharon's three-clause BSD licence, both reproduced in ICU's `LICENSE` and in the files'
headers, which stay with the bytes. All permit redistribution with the notice; the release ships
`LICENSE` beside the packs (the browser app's `LICENSES.txt`). The compiled packs are `thai`
144,175 bytes, `laoo` 196,245, `khmr` 568,723 and `mymr` 341,710.

## Validation

Normal `python3 tools/validate.py native` enables generic typesetting with HarfBuzz OFF;
`python3 tools/validate.py typesetting` is the focused loop. Unicode 18 grapheme, bidi and line-break
conformance are separate pinned-dependency proofs ([Unicode witnesses](../tests/unicode/README.md)).
The optional `litryn.typesetting_harfbuzz` smoke uses an empty face, not a system font;
`python3 tools/validate.py harfbuzz` builds the vendored provider and runs its version, trace,
reconstruction, discretionary, composition and optimizer tests. See [VALIDATION](VALIDATION.md) for
configuration gates.
