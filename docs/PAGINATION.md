# Fixed-extent logical pagination

`litryn::pagination` is an optional private immutable service above
`litryn::block_layout`, its only direct target dependency. Enable
`LITRYN_BUILD_PAGINATION=ON` (default OFF), BLOCK_LAYOUT and its required lower
stack. No optimizer, backend, editing, filesystem, C++ or resource discovery is
required by pagination.

```text
paragraph selection → composition → justification → font expansion → tracking
→ margin protrusion → Paragraph-local line geometry → continuous Paragraph flow
→ fixed-extent pagination → page-local glyph geometry → future platform-neutral display list
```

**Pagination partitions the complete block-layout interval. Paragraph spacing is
not trimmed or collapsed at page boundaries. As a consequence, explicit spacing
may generate blank pages.**

This fixed-extent partition is not where a document's text is set. Every document's text, a
paginate's continuation pages included, is placed in frame columns by the frame flow
([LIVE_PUBLISHING](LIVE_PUBLISHING.md)), which follows LANGUAGE_12 §7: before-space is dropped
at a column's top except after an explicit page break or at a paginate's opening top, and
spacing is cut at a column's end. A frame or paginate with `column-balance: true` sets its last frame's
columns to an even height there too, and a split paragraph (`split`) sets its lines in lanes side by
side in its column, to the least height holding them, the rest split again in the next column, and a
spanning paragraph (`span`) stands across columns in a band of its own, the columns above it
balanced, and an aligned paragraph's lines stand on the document's baseline grid
(`baseline-grid`); this partition has no columns, never balances, refuses a split or spanning
paragraph, located at it, and places no line on a grid.
This service is reached only by `litryn_text_layout` without frames, which no document route
takes; its tests keep it as the continuous-flow partition below.

**A physical line box is indivisible. Nominal boundaries that cross a line move to
its start; a line taller than an empty page produces one overfull page.**

## Authority, request and lifetime

`litryn_pagination_build(allocator, request, report)` borrows the ordinary immutable
`request.layout` and requires `page_block_extent > 0`. The extent is already the
usable logical block capacity. Coordinates are signed Q31.32 inches, positive
downward, with each page's local origin zero. There is no page width, paper size,
margin, device coordinate or page-box policy.

Pagination consumes only published block Paragraph/line records. It does not query
lower metrics, struts or spacing policies, revisit source/CST, reshape, rerun bidi,
rejustify, re-expand or re-track. Source, tokens and syntax can already be destroyed.
Greedy and optimized completed chains are equally valid input.

The result owns its object, a geometrically growing page vector and one exactly
sized dense line array. It borrows layout and the full lower chain; destroy it first.
No callback is accepted or retained. Lower Paragraphs, glyphs, mappings and geometry
are not copied or modified.

The view exposes layout, requested nominal capacity, pages and pagination lines.
Each page contains its contiguous line range, `flow_start`, `flow_end`, their
nonnegative difference `block_extent`, `blank` and `overfull`. Each line stores its
input block-line index, page index, unchanged Paragraph ordinal, and page-local
start/baseline/end. No new semantic Paragraph or Paragraph-fragment object exists.

## Complete input validation

Before output allocation, validate:

- Nonnegative root extent and a complete, ordered Paragraph partition of lines.
- Outer intervals beginning at zero and continuous through the root extent.
- Nonnegative before/after spacing, checked `content_start = outer_start + before`
  and `outer_end = content_end + after`, and ordered content/outer endpoints.
- Each positive-height line's matching Paragraph ordinal, baseline within its box,
  box within Paragraph content, and no overlap with its preceding global line.
- Nonempty Paragraph content starts at its first line and ends at its last line;
  zero-line Paragraph content has zero extent. Its spacing may still be positive.

Malformed topology or nonpositive capacity returns `LITRYN_ERROR_INVALID_ARGUMENT`.
Coordinate/count/byte-size arithmetic overflow returns `LITRYN_ERROR_LIMIT`.
Allocation failures propagate normally. Every failure preserves the complete caller
report and releases all staging. There is no partial or semantic-refusal artifact.

## Boundary scanner

For current flow start S and root extent E, compute:

```text
amount = min(page_block_extent, E - S)
N = S + amount
```

Subtraction bounds the addition, including E near INT64_MAX. The nominal end N is
legal unless `L < N < R` for one physical line `[L,R)`. Strict comparison matters:
an exact line start belongs to the next page; an exact line end belongs to this one.

If N cuts a line and L > S, end the page at L. Previously completed lines stay on
that page and unused capacity is not redistributed. If L == S, end at R instead:
this single atomic line produces an overfull page. Such a page contains exactly one
line, beginning at flow start, whose own height exceeds nominal capacity. Spacing
never produces an overfull page because it can be split at nominal boundaries.

Advance S to the chosen end. The page flow intervals continuously partition
`[0,E)` without loss, duplication, padding, trimming or collapse. The final page may
be partial. Zero extent yields zero pages and zero lines. Positive spacing without
lines yields blank pages, where `blank` means exactly `line_count == 0`.

For each included input line:

```text
local.block_start = input.block_start - page.flow_start
local.baseline    = input.baseline    - page.flow_start
local.block_end   = input.block_end   - page.flow_start
```

These are nonnegative exact translations. Every line appears once in input order.
Empty strut-only, HardBreak and generated display-only lines are ordinary atoms.
A Paragraph can span pages with its original ordinal; no spacing is added at an
internal page boundary. Horizontal widths, optical allowances and microtype
adjustments do not enter the algorithm.

Examples (numbers are exact layout units, not default typography):

| Input | Capacity | Page flow intervals |
| --- | ---: | --- |
| Lines [0,20), [20,50) | 50 | [0,50), two lines |
| Lines [0,30), [30,70) | 50 | [0,30), [30,70) |
| Line [0,60) | 40 | [0,60), one overfull line |
| Spacing-only [0,23) | 10 | [0,10), [10,20), [20,23), all blank |

## Work and output bounds

Validation is O(Paragraphs + lines). Pagination uses one monotone cursor, caching
one current input line by value. Each line is loaded once after validation, including
when many spacing pages precede it. Runtime is O(Paragraphs + lines + pages); no
per-page restart or Paragraph-owner search occurs.

Counters expose pages, lines, blank/overfull pages, nominal boundaries, backward
snaps, exact line-start/end boundaries, lines examined by the cursor and peak lines
per page. Exact start/end counters describe the nominal boundary independently:
a shared end/start can increment both. Final clipped nominal boundaries count too.
An oversized extension is not a backward snap. Validation's separate linear pass
is not included in `lines_examined`.

Known line storage is allocated at exactly `line_count * sizeof(line)` bytes.
Page storage grows geometrically with checked count/byte limits. Before allocation,
the total spacing extent divided by nominal capacity gives a minimum page count;
an impossible output byte size is rejected immediately. Every actual page append
is also guarded. Genuinely enormous representable outputs may fail allocation;
blank pages are never silently coalesced and their output cost remains explicit.

## Validation and downstream handoff

Run `python3 tools/validate.py pagination`. Synthetic published-value tests use a
getter double to exercise zero-line whitespace and malformed storage that normal
builders do not publish. A separate integration executable links the real complete
chain. An independent oracle inspects every line interval at each page boundary,
rather than sharing the production cursor algorithm.

Coverage includes exact fit/start/end, snaps, oversized lines surrounded by content,
leading/inter/trailing spacing, zero extent, positive pure whitespace, Paragraph
splits, empty/HardBreak/display-only lines, horizontal independence, detached source,
all allocator failure points, overflow and lower/optimizer immutability. Locality at
0/100/1000 unrelated Paragraphs is identical. A real 4096-line flow produces 1024
pages, 4096 cursor loads, 1023 exact-start and 1024 exact-end boundaries, peak four
lines per page, and 13 allocations. A 1,000,000-unit spacing interval at capacity 37
produces 27,028 blank pages, zero line loads and 17 allocations.

The page and line records supply ownership, local baseline/interval and lower
identities to [page-local glyph geometry](GLYPH_GEOMETRY.md) without repagination. That layer
positions final visual clusters and glyphs through exact lower adjustments. Widows/orphans, keep
rules, forced breaks and spacing at column tops and ends belong to the frame flow, not here. Columns, floats, footnotes, page margins,
headers/footers, non-text block kinds, vertical justification, authored page breaks,
rendering, hit testing, carets and syntax changes are outside this contract.

## Higher-level paper policy

This module still partitions body-local continuous flow only. Source-authored page
configuration resolves before layout and supplies usable body height as capacity.
Display capture subsequently translates copied positions onto fixed paper; the final
partly consumed page does not shrink that paper. Overfull lines, complete spacing
intervals and zero-flow behavior above remain unchanged. See [PAGE_LAYOUT](PAGE_LAYOUT.md).
