# Continuous Paragraph block flow

`litryn::block_layout` is a private immutable placement service. Enable
`LITRYN_BUILD_BLOCK_LAYOUT=ON` (default OFF) with LINE_GEOMETRY and its required
lower targets. Its only direct target dependency is `litryn::line_geometry`.
It needs no optimizer, HarfBuzz, editing, filesystem, C++ compiler or resource
loading. Both greedy and optimizer-selected completed lines are supported.

```text
paragraph selection → composition → word-space justification → font expansion
→ tracking → margin protrusion → Paragraph-local line geometry → block flow
→ fixed-extent pagination → page-local glyph geometry → text display list
```

## Authority and ownership

`litryn_block_layout_build(allocator, request, report)` borrows
`request.geometry`, an ordinary immutable `litryn_line_geometry_result`.
Source, tokens and CST may already be destroyed. The result owns only its object
and two dense vectors: Paragraph placements and line placements. It copies no
font metrics, glyphs, clusters, mappings or display bytes. Destroy it before the
borrowed geometry/lower chain. No font-metrics or strut callback is repeated.

The optional synchronous deterministic `spacing` callback receives geometry,
its Paragraph ordinal, the lower `input_paragraph` identity, line count and final
content extent. It returns nonnegative Q31.32-inch `before` and `after` lengths.
It may use content height as caller policy; the engine supplies no implicit rule.
The callback must not mutate or reenter the lower chain. Neither callback nor
user pointer survives the operation. There is one call per Paragraph; NULL means
exactly zero spacing and zero calls.

## Placement and coordinates

Block coordinates are signed Q31.32 inches, positive downward from zero. One
continuous axis spans all Paragraphs in geometry order. These are not pixels or
page coordinates. Starting with `cursor = 0`, for each Paragraph:

```text
outer_start   = cursor
content_start = outer_start + before
content_end   = content_start + geometry.paragraph.block_extent
outer_end     = content_end + after
cursor        = outer_end
```

The root `block_extent` is the final cursor, including the first before spacing
and last after spacing. **No margin collapse or outer trimming exists.** The gap
between neighboring content boxes is exactly `previous.after + next.before`,
never their maximum. Empty text Paragraphs retain their positive strut-only line
boxes. Consecutive empties remain distinct. HardBreak and generated display-only
lines stay inside their existing Paragraph.

For every physical line:

```text
block_start = content_start + local.block_start
baseline    = content_start + local.baseline
block_end   = content_start + local.block_end
```

Line records store only these three translated coordinates, `paragraph` (result
ordinal) and `input_line` (index into geometry.lines). Paragraph records retain
lower `input_paragraph`, the contiguous line range, spacing and all four placement
coordinates. The view borrows geometry and exposes root extent and both arrays.

Inline origin is implicitly zero. The referenced lower line remains authority
for ascent/descent, logical/optical inline advances, protrusion and fragment
metrics. Block flow performs no horizontal alignment or positioning and receives
no container width. Horizontal changes cannot affect placement unless the input
Paragraph extent changes. No reflow, new line breaks or adjustment replay occurs.

For content extents 20 and 30, zero spacing yields `[0,20]`, `[20,50]`, root 50.
With before/after 3/5 and 7/11:

| Paragraph | outer_start | content_start | content_end | outer_end |
| --- | ---: | ---: | ---: | ---: |
| A | 0 | 3 | 23 | 28 |
| B | 28 | 35 | 65 | 76 |

The content gap is 12 and the root extent 76, retaining both outer spacings.
Numbers here are exact layout units; no physical default spacing is implied.

## Validation, errors and work

Before callbacks, validate the complete lower partition: contiguous in-order
Paragraph line ranges covering every line, matching line Paragraph ordinals,
local `block_start <= baseline <= block_end`, first start zero, consecutive
end/start equality and final end equal to Paragraph extent. A zero-line record
requires extent zero. Malformed topology returns `LITRYN_ERROR_INVALID_ARGUMENT`;
it is never repaired. Coordinates/extent must be nonnegative.

Negative callback spacing publishes `LITRYN_BLOCK_LAYOUT_INVALID_SPACING`, NULL
result and the offending Paragraph ordinal. Otherwise diagnostic Paragraph is
SIZE_MAX. Callback operational errors, allocation failures and topology errors
leave the entire report unchanged. Every coordinate addition is checked;
overflow returns `LITRYN_ERROR_LIMIT`, with no saturation or partial publication.
Retry is safe and staged storage is always released.

Topology validation and placement are two linear passes, O(Paragraphs + lines).
There is no scan of preceding blocks or unrelated document nodes. Known vector
sizes are reserved once: nonempty flows require three allocator attempts, including
the result object. Counters record Paragraphs, lines, spacing calls, zero-spacing
Paragraphs, nonzero-before/after counts, zero-line records (`empty_paragraphs`),
and maximum lines per Paragraph. A strut-only empty text Paragraph has a line and
therefore is not counted as a zero-line record.

Run `python3 tools/validate.py block_layout`. Tests cover the placement examples,
outer spacing, empty/HardBreak/display-only lines, mixed font sizes/faces/struts,
horizontal independence, malformed topology, overflow, callback and allocation
failure/retry, source-detached construction and lower immutability. Optimizer
regressions construct this downstream chain without changing its value hashes.
Selected-subtree locality at 0/100/1000 unrelated Paragraphs has identical records,
work and three allocations. The 4,096-Paragraph fixture uses 4,096 line placements,
4,096 spacing calls and three allocations; no timing threshold is used.

## Pagination handoff and limits

The optional [pagination service](PAGINATION.md) consumes ordered line intervals
`[block_start, block_end)`, baselines and Paragraph/line identities, plus Paragraph
outer/content intervals and line ranges. It never queries metrics or repeats spacing
policy. It partitions the full flow, preserving spacing even as blank pages and
keeping physical lines atomic. Block layout itself does not paginate or provide
page-policy flags.

Columns, floats, footnotes, page sizes, keep/widow/orphan rules, indentation,
alignment, padding, general non-text block kinds, glyph positioning, rendering,
carets and syntax changes remain outside this contract.

## Positioned text downstream

[Glyph geometry](GLYPH_GEOMETRY.md) resolves each pagination line through this
layer's `input_line` to line geometry and final composition. It checks the exact
baseline/interval translations and copies the completed logical/optical widths.
No Paragraph spacing, metric callback, reflow or horizontal alignment is repeated.
The block stream remains immutable through positioned-text construction/destruction.
