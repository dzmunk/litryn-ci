# Source-authored page layout

Pages are explicit `\page` records or the generated occurrences of a `\paginate`
([AUTHORING](AUTHORING.md)); a document with neither has no pages. This is the current
ownership contract; STATUS and VALIDATION record acceptance.

Paint order on a page is the [page tree](AUTHORING.md#the-page-tree): sibling order, with
each leaf's flattened position derived once per graph build and carried on its row.

## Ownership and resolution

The publishing graph owns paper and body geometry: it validates a paginate's exact
absolute lengths and resolves occurrences; `document_config` dispatches only `style`,
`composition` and `reading-order`. Neither uses fonts, layout, editing, Lua execution or browser
state. Native hosts consume the graph's values rather than reparsing configuration.

A paginate takes width, height, four margins, gutter and columns; every omitted field is
the language default and both exact body dimensions must be positive. Contextual
units, ratios, references, Lua and unknown names refuse. Invalid explicit geometry
never selects a fallback. The source schema is:

```litryn
\paginate(report,width:6in,height:9in,margin:0.75in){...}
```

Absolute expressions such as `3in*2`, points and mm reuse the exact quantity evaluator;
even zero/cancelled contextual units refuse. Page is not a local Style property.
Existing command placement and input arity apply. Below the graph, `litryn_page_spec`
and `litryn_page_box` describe one page's exact values and native box; the text layout
page route takes a caller-supplied box.

## Native materialization and the single translation

At the native length boundary, materialize the six values once with the existing
Q31.32 nearest/ties-even conversion. Derive body endpoints and capacities from those
integers with checked arithmetic. Degenerate native rectangles refuse even when the
exact values were positive. The layout request uses body width/height before shaping
and pagination. Low-level pagination and glyph geometry remain body-local.

Display capture owns a source-free page descriptor per emitted page. After validating
the borrowed lower chain it translates only its copied positional coordinates by
body_left/body_top, once. Advances, deltas, ratios, logical/source identities and lower
owners remain unchanged. Source pages retain fixed paper dimensions; consumed flow,
blank/overfull status and body capacity are separate. Overflow remains visible; zero
flow emits zero pages.

A frame's `vertical-align` (LANGUAGE "Frame alignment") moves its placed lines once, in finite
flow placement (`litryn_publishing_flow_build`) after every placement check: their block
positions and a lane's box move, the column boxes stay the frame's, and a column's used extent
reaches the moved lines. Glyph geometry, carets, hit regions and paint read the moved lines; no
consumer moves them again.

A frame's `first-baseline` is composition: a column's first line may stand above the column's top
(its block start below zero in column coordinates, its baseline in the column). Pagination's
check accepts that line only there; hit regions, edit cells and gap placements stop at the
column's top, and paint draws its ink where it stands.

## Detached readers and admission

Inspection and editable owners copy the same page descriptors with their existing
publication identity. Blank hit cells span the body and stop at body_left. GAP free
intervals are bounded by body_left/body_right; a positive margin is never free body
space. Text overhang is not clipped. Geometry never creates source/edit permission.

Flat packet v12 (the import form of publication packet v13) contains a checked 64-byte descriptor per page after the 136-byte header;
component/region/cell formats remain unchanged. ABI 11 supplies read-only page queries.
Descriptors contain paper width/height, four body endpoints, consumed extent and
SOURCE_PAGE/blank/overfull flags. Reject invalid rectangles, reserved flags, overflow,
inconsistent page/cell associations and old packet/ABI versions atomically. All page copies count toward existing owner/packet
limits; no source offsets or planners enter the detached reader.

The snapshot's measure/pageExtent are a host diagnostic baseline, not page geometry.
Effective dimensions are reported by the packet page table and native SVG page attributes.
A changed source page specification creates a fresh complete publication. No old stop
or CSS transform is reused as a substitute for rebuilding the native layout.

## Independent validation

Independent rational/native expectations, equal-body translation
and changed-body reflow oracles cover semantic and physical ownership. Real native
frames exercise asymmetric margins, pages, blanks/GAPs, bidi/clusters and source-first
recovery. Native/two-Wasm parity, corruption, allocation/limit boundaries and trusted
Chrome EditContext/Firefox textarea histories are required acceptance gates. CSS and
screenshots are never the layout or source authority.

Maths is set within its text's lines ([LANGUAGE](LANGUAGE.md#maths)); synthetic empty-document
pages remain outside this contract; empty source has no pages.
