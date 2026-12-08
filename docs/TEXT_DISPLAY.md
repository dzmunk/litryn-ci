# Native text display and outline paint

`LITRYN_BUILD_TEXT_DISPLAY` adds the private portable `font_resources`, `text_display`,
`text_layout` and `render_frame` services. They require the existing glyph-geometry
chain, not Lua, HarfBuzz, a filesystem or a renderer. `LITRYN_BUILD_NATIVE_PUBLICATION`
additionally requires the admitted LuaJIT runtime and pinned HarfBuzz adapter. There
is no implicit backend selection or browser-layout fallback.

## Capture and resources

A byte-backed font bundle owns copied immutable bytes and face descriptors. The caller
issues a nonzero, nonreused namespace; entries have dense one-based IDs, collection
index, UPEM and glyph count. Only default instances are represented. Generic callers
attest that their shaping provider used these bytes/instances; numerical face IDs are
not content hashes. The OpenType adapter validates descriptors against the actual bytes
and supplies both shaping faces and metrics from that bundle. Four explicit files map
normal/bold/italic/bold-italic for one exact family. Missing family or scalar coverage
refuses through the native per-grapheme resolver. No system discovery or paint fallback
occurs. Variable, color, bitmap and SVG-in-font resources are refused; monochrome glyf
and CFF1 are admitted. Size remains an exact per-run Length.

Capture consumes completed page-local glyph geometry and checks its page/line/cluster/
glyph topology against the retained composition, run bases and supplied resources.
It copies pages, lines, clusters, glyph draws, composition mappings and display bytes,
and retains the resource bundle. Clusters, draws and their styles are kept in one chunk per page
(LIVE_PUBLISHING, native records by page): each number in them relative to the page, the bases in
the view's `page_records`, read through `litryn_text_display_page_cluster`, `_page_draw`, a
`litryn_text_display_seek` cursor or a global `_cluster_at`, `_draw_at` and `_style_at`. A page's
styles are the range of the display's style numbers its draws use, so style numbers are those of
the whole display. A merged multi-story paint view has page records over its own global arrays,
every base zero. A page taken whole from the previous display (a matched page) references that
display's chunk when what copying it would give, checked as the copy checks it (each glyph
against the new shaping), equals the chunk's records once made relative to this page (one
difference per base for the whole page), and the chunk was made by this display's records
allocator; such a page is never written into the capture's arrays, and its styles are numbered
from the chunk's style table. Otherwise it is copied, and still shared if the copy equals the
chunk. The records allocator is `litryn_text_display_request.records`, which must outlive every
display referencing it (zero shares nothing). Verify composes cold, sharing nothing, and compares
the displays record by record. It never calls font selection, shaping, metrics,
struts, line selection, Lua or parsing. Each dense draw is an ordered opaque-black
operation; resource reuse does not reorder overlapping glyphs. A separate recording
sink exercises replay without SVG. Replay stops on, and returns, the sink's failure.

Coordinates are signed Q31.32 inches, +x right/+y down. Each draw keeps its already
positioned origin, actual face/glyph, exact semantic size, native materialized size,
UPEM and canonical horizontal outline ratio. A positive semantic size may materialize
to zero; capture preserves it. Signed/backtracking positions are not sorted or clamped.
The horizontal ratio scales outline x around its origin, never the origin, word-space
or tracking deltas. Protrusion alone remains metadata. With an explicit fitting policy, native glyph
geometry applies one line-origin offset before this layer adds paper/body translation.
Without a source page, page width is the caller's checked native line measure; height is
each pagination page's consumed block extent, including blank/overfull pages.
Source-page mode instead retains fixed paper dimensions and a separate body rectangle;
consumed flow and ink never redefine paper size. Empty lines retain their geometry without invented glyphs.

`render_frame` takes the display and detached evaluated-view owners on success only.
Their common live materialized-input producer, publication, paragraph/range associations
and original display bytes are checked; the caller must supply both from the same materialized document. The companion retains
reading order, source/generated/trivia mappings, call inputs and component occurrences,
including empty calls. Cluster logical ranges index that companion; neither a glyph nor
a union of contributors is an editable source span. Display-only composition mappings
remain separately tagged. No pointer into the old geometry, VM or source survives.
Copied source positions are metadata: the paint-only snapshot host does not retain
source excerpts. Interactive native publications separately own exact source bytes.

After capture the caller may destroy the entire borrowed layout chain and font provider.
After frame construction the source, tokens, syntax, authored/evaluated results and
caller font buffers may all die. The frame owns both snapshots and retains font bytes
until destruction. Caller allocators must outlive all owners; resource reference counts
are serialized, not atomic thread synchronization. Repaint uses only that frame.

## Physical-line route

`text_layout` consumes the evaluator’s native itemization and follows the source
composition policy. Without a composition record, optimizer builds compose with
fit-first paragraph-wide optimization, start-aligned, without automatic hyphenation.
All routes use native shaping, line breaking, reconstruction, metrics, pagination
and glyph geometry. Supported hyphenation, expansion, tracking and optical fitting
are governed by the current composition profile. Missing engines and unsupported
properties refuse rather than producing substitute geometry. See [EDITOR_PROSE](EDITOR_PROSE.md).

## Outline backend

The optional `text_svg` adapter uses the retained HarfBuzz 14.5 draw interface. It opens
immutable design-unit fonts from the frame's bytes and requests each unique face/glyph
once in a bounded artifact-local index. No glyph ID is interpreted as Unicode. Move,
line, quadratic, cubic and close callbacks emit validated numeric path data with nonzero
fill. Repeated sizes share an outline definition but retain separate transforms.

The pinned TrueType drawer can return true with no callbacks after scratch allocation
failure. Therefore zero callbacks require independent empty-glyph evidence: checked
head/loca/glyf intervals/contour counts for TrueType, or successful zero-size glyph
extents for CFF1. A false draw, invalid glyph, missing capability, nonempty zero-callback
draw, exceeded provider budget or sticky callback failure refuses the entire artifact.
A legitimate empty space succeeds without a visible path. Provider allocation and font
parsing are separate from project-owned allocation accounting; this is not a hostile-font
sandbox. Use approved fonts. A cumulative draw budget uses the pin's supported budget
callback and does not reset for each glyph.

SVG applies `translate(origin) * scale(size/UPEM * horizontal_ratio, -size/UPEM)`.
The origin is already positive-down and is not inverted again. The exact integer/ratio
facts are retained in native records and the explicit `data-draw="3 …"` tuple. A
publication's editor page section also has `data-frames="paint:glyphs:rules …"`, one run per
frame painting there, so Layers can hide one frame's text exactly: no proof carries it.
Its fourteen exact decimal integers are line, face, glyph, x, y, size, size numerator,
size denominator, UPEM, expansion numerator, expansion denominator, cluster, logical
start and logical length; a glyph turned on a path (LANGUAGE "Text on a path") adds its unit
direction x and y, Q31.32, and SVG applies `matrix(s·h·tx, s·h·ty, s·ty, −s·tx, x, y)` for it
(s = size/UPEM, h the expansion ratio) where an upright glyph's matrix has zeros. Only x/y/size
and the direction are signed. Line, cluster and logical start
are relative to the smallest such value among the draws of their run: in a publication, the
consecutive draws of one frame on the page; otherwise the whole page. Outline resources are
named `g` followed by face × 2³² + glyph rather than by first use. An insertion earlier in
any story therefore leaves an unchanged page's SVG byte-identical, also when that page paints
furniture or other stories whose positions did not move, which lets the editor keep its
prepared paint without re-parsing it. The tuple replaces repeated attribute names; href, transform, draw order and
path content are unchanged.
It is diagnostic metadata, never inspection or mutation authority. Downstream SVG
numbers use a locale-independent nine-decimal approximation, after binary64 conversion,
with absolute coefficient/coordinate magnitude at most 1e6. Outside that range or a
nonfinite value refuses; there is no saturation. The formatter multiplies the magnitude
by 1e9, adds 0.5 and truncates to an integer, then writes decimal digits. Binary64
round-to-nearest arithmetic can double-round, so this is not necessarily the nearest
decimal to its input. Both intermediate magnitudes are below 2^50: each arithmetic
rounding contributes at most 1/16 in scaled units, and truncation after adding 0.5
contributes at most 1/2. Thus the absolute serialization error is at most
**0.625e-9 relative to the binary64 input** under round-to-nearest arithmetic.
Negative magnitudes use the same rule; a rounded zero has no minus sign. This bound
does not include conversion to binary64 or earlier transform arithmetic. Subsequent
point error also depends on outline magnitude and products of serialized transform
coefficients and coordinates. None of these paint approximations feeds layout,
line/page membership or fingerprints.

The self-contained script-free HTML contains local path definitions and uses, no SVG
text, foreignObject, webfont or document-layout CSS. UI labels are separate normal HTML.
Restrictive CSP permits only the fixed inline stylesheet; no external resource is used.
Logical content pages have 24 CSS-pixel host padding and a white background. Overflow
is visible, never automatically clipped to typographic boxes. Native overfull pages are
labelled. Zero flow shows a non-document message; actual blank pages remain panels.
Resizing/browser font changes cannot reflow glyphs. This is a reference inspection
artifact, not a production export format, paper design or pixel-identity guarantee.

### Glyph runs

The editor's publications (every artifact the editor worker writes: complete HTML and
sections alike) use one more form; proofs, PDF and standalone HTML keep one `<use>` per
glyph. Each maximal run of consecutive glyphs on a page, ended by a graphic, a scope boundary,
a strike rule or the page's end, is one `<g data-lines="…" data-glyphs="…"/>` element, its lines
whole. `data-lines` holds per line, separated by `;`, its header: its line, its smallest x and y,
and its smallest cluster and logical start, line, cluster and logical start relative to the smallest
of its frame's run (the page's consecutive lines of one paint position), which can change within an
element.
`data-glyphs` holds the lines' records, separated by `|`, each line's glyphs in paint order
separated by `;`: the tuple-v3 fields then the draw's color (zero is black, otherwise COLOR_SET |
0xRRGGBB), separated by `,`, with line, x, y, cluster and logical start relative to the line's
header. A field equal to the previous glyph's in the same line is left empty, and trailing empty
fields are omitted, so a line's first glyph writes all fifteen and a glyph usually costs its glyph,
x, cluster and logical start. A turned glyph (on a path, in a turned table cell) has two more
fields, the image (a, b) of its inline axis, and where its block axis (c, d) is not that axis's
rotation (-b, a) (a path's skew and ribbon) two more again, the shear (c + b, d - a); each pair is
zero when not written on a line's first glyph: a line's first glyph writes the axis when turned
and the shear when it has one, a later one writes them where they change (so the next upright or
rotated glyph writes zeros), and a record of more than fifteen fields ends in a written one;
upright and rotated pages' bytes and page keys are unchanged by the shear (a turned glyph's key
marks its colour word's top bit and adds its axis, a sheared one's the next bit and its shear).
A stroked glyph ([text strokes](#text-strokes)) has three more fields after those four, its
stroke's width in layout units, its colour (COLOR_SET | 0xRRGGBB) and its join (0 mitred, 1
round, 2 bevelled), all zero for none: a line's first glyph writes all twenty-two when it is
stroked, and a later one writes them where they change; colour and join are zero without a width.
Unstroked pages' bytes are unchanged; a stroked glyph's key marks its colour word's third bit and
adds its stroke. A glyph in a gradient ([gradient text](#gradient-text)) has one more field after
those seven, its shade's place in its element's `data-gradients` (one based, zero for none): a line's
first glyph then writes all twenty-three, a later one where it changes. That attribute, written
between `data-lines` and `data-glyphs` only when a glyph of the run names one, lists each shade
once in first-use order, `;` between them: its form (0 linear, 1 radial), its geometry in page
inches as the standalone SVG's definition has it (x1 y1 x2 y2, or cx cy r), its stop count and
each stop's offset and `#rrggbb`, space-separated. A line holding gradient text names its run's
shades by place, so it is always formatted, never copied from where it stood, and verify does not
compare it; its key marks the colour word's fourth bit and adds the gradient's form and stops, and
the page key adds each line's frame box when the view has any gradient. Pages without gradient
text are unchanged.
Its matrix is `matrix(sx a, sx b, -sy c, -sy d, x, y)`. The editor keeps a draw's fifteen fields
as its diagnostic fields and its axes apart, painting the full matrix. A line's records therefore
do not depend on where the line stands:
a line an edit moved has the same text under another header, the worker writes it as it was
(the display's proof that the line's draws are the earlier line's, moved; verify formats it again
and refuses a difference), its part of the page's paint key likewise, and the editor parses a line
once by its text. Href and transform are not written: the outline is `g` followed by face × 2³² +
glyph, and the matrix is the same
`translate(origin) * scale(size/UPEM * horizontal_ratio, -size/UPEM)`, computed by the
reader from the integers, which stay the identity. The writer still computes and bounds that
transform, so the same glyphs refuse in both forms. On the 110-page report the page paint
falls from 44.2 to 8.2 MB per publication.

The editor paints each run on one canvas ([EDITOR_PROSE](EDITOR_PROSE.md)). The independent
decoders in `tests/native_paint_reuse.mjs` and `tests/native_svg_oracle.mjs` admit exactly the
grammar above. No draw record is mutation authority. See EDITOR_PROSE for the independent
current-data oracle.

## Strike rules

Layout resolves typography once: it merges struck itemized pieces into sorted,
disjoint logical byte intervals and passes them in the capture request. Capture
reads no typography. A display cluster is struck when one interval covers all of
its logical bytes, so a partly struck grapheme is not struck; a generated insertion
(a discretionary hyphen) follows the original byte before its break. Suppressed and
display-empty clusters are skipped. Visually adjacent struck clusters on one line
that share face, materialized size and UPEM become one `litryn_text_rule` with
page-local inline extent and the line baseline. Shaping keys exclude decoration, so
glyph draws are identical with and without Strike, including kerning and ligatures
across its edges.

The backend derives the stroke from the face: OS/2 `yStrikeoutPosition` is the
stroke top above the baseline and `yStrikeoutSize` its thickness, in design units.
A missing offset or a missing/zero size uses HarfBuzz's documented fallback (half the
ascender; one eighteenth of an em). Scaling by materialized size/UPEM floors the
position and rounds the thickness up, so a stroke never vanishes. SVG writes
`<path data-rule="1 line face left top right bottom" d="M … Z" pointer-events="none"/>`
in black after the last glyph of its line; PDF writes `left top width height re f`
at the same point, so text and strokes share one position relative to graphics.
The browser validator accepts only that closed form and keeps rules in the visual key; a
rule ends a glyph run, so a changed rule is a changed skeleton and repaints its page.

An underline, an overline or a strike written as a line (LANGUAGE_12 §5) reaches capture as a
second, optional span list of its kind (`rule_lines[kind]`) beside that kind's intervals: sorted,
non-overlapping logical bytes, each with its paint (COLOR_SET | 0xRRGGBB, or zero for the text's
colour) and its width, offset and dash where written. Only lines other than the face's in the
text's colour have a span, so `underline: true`, `overline: true` and `\strike` capture exactly as
before. A rule takes its cluster's line: its paint replaces the text's colour, its width
(materialized once) replaces the face's thickness, about the face's centre or, with an offset,
about the point that far below the baseline (above it when negative); the top rounds toward the
page's top. A dashed line's run becomes one rule per dash: from the run's left edge, the dash
lengths (materialized once) on and off alternately, an odd list read twice, the last dash cut at
the run's end; dashes beyond one rule per run are bounded (2^20 a display, gaps counted too, else
a limit). Rules with different lines do not merge, and a page's and a line's signatures include
the line spans, dashes too, so a changed line is never taken from a previous display. Rule
equality and the paint key compare the line too. The SVG and PDF forms are unchanged: a filled
rectangle in its colour, one per dash, so an effect's raster and a hard shade's copy read dashes
as they read any rule.

## Text strokes

A `text-stroke` (LANGUAGE_12 §5) reaches capture as one more optional span list, `strokes`, of
the shape of the text lines' (sorted, non-overlapping logical bytes), each span's colour resolved
by layout (its own paint, else the text's; never zero), its ink saying how it prints (it
overprints where `overprint` is `stroke` or `both` and knocks out otherwise), its width where
written and its join. Capture puts each glyph's stroke into its draw style: the width
materialized once (1pt where not written), the colour, the ink and the join, all zero for an
unstroked glyph; draw-style equality, the page and line signatures and the paint key include it,
so a changed stroke is never taken from a previous display. The pen is a page-space width whatever
the glyph's own horizontal scale (expansion) or turn, as InDesign and Illustrator stroke text
(the coordinator's decision, STATUS "Paint round three (G4-3)"): every writer strokes the glyph's
outline through the glyph's matrix, written in page coordinates, never the outline in its own
scaled space. PDF writes, after the glyph's `/gN Do`, `q` and the stroke colour (`RG`, `K`, `G`
or a separation's `SCN`), the outline in page inches, then `w j 4 M S Q` (the width, the join
and SVG's miter limit of 4), inside the run's overprint state when the stroke overprints;
standalone SVG writes after the glyph's `<use>` a `<path data-text-stroke="" d="…" fill="none"
stroke="#rrggbb" stroke-width="…"/>` in page coordinates with its join where not mitred and its
ink and overprint marks; the editor's canvas strokes `Path2D.addPath(outline, matrix)` under the
page's transform alone, and grows each glyph's ink box by its pen (twice its half width for a
mitre) for its repaint bands. A space has no outline and strokes nothing. A shadow, a glow or a
feather over stroked text is refused at the effect (problem 3131): the raster and a hard shade's
vector copy take glyph fills only. Bounds and selection read the glyph's outline, not its stroke.

## Gradient text

Text's colour may be a gradient (LANGUAGE "Prose and formatting"). Typography resolves it once per
style into the result's table of distinct gradients (`litryn_typography_gradient_at`), giving the
value its index and, as its colour and ink, the first stop's, so whatever reads one colour (a
selection, a hard shadow's copy) reads that; a black first stop does not overprint. Layout's colour
spans carry the index, merging only equal ones; capture copies the table into the display's view
(`gradients`), each draw style naming its index, and draw-style equality, the page and line
signatures compare the gradients by content, so a changed stop or angle is never taken from a
previous display. A publication's paint projection concatenates its parts' tables and moves each
style's index past the earlier parts'. The span is LANGUAGE_12 §12's "a gradient spans its object's bounding box", the
object being the frame the line stands in (a shaped frame's outline bounds where they stand), the
box its own `fill:` rectangle materializes, which the scene gives each line
(`litryn_text_svg_line.box`, a repeated row its anchor's): the frame's gradient fill and its text's
share one span to the unit, upright or in a moved, rotated group, where both paint under the same
transform. Each gradient and box is one shade, found once per writer in first-use order. PDF
names each `/tgN` in the shared resources' `/Shading` (an axial or radial shading as a filled
shape's, written before the pages, its stops' inks counted with the document's) and paints each
inked glyph as `q`, its outline through its matrix in page inches, `W n /tgN sh Q`, in place of
its form; standalone SVG writes the glyph's `<use … fill="none"/>`, the gradient's definition the
first time a page names it, then `<path data-text-gradient="" d="…" fill="url(#…)"/>` with the
outline in page coordinates; the editor's canvas fills `Path2D.addPath(outline, matrix)` with a
`CanvasGradient` of the run's shade under the page's transform. A space has no outline and paints
nothing. A text-stroke over gradient text is drawn after it as over any fill.

## Bounds and failures

Resource creation checks face count, aggregate copied bytes and owner/descriptor/byte
storage before allocation. Display capture separately bounds pages, lines, clusters,
glyphs, mappings, display bytes and exact retained storage. It uses fixed-count dense
allocations. The layout coordinator also admits input paragraph/item/mapping/byte
counts under the corresponding limits before shaping, and bounds nominal page-span
stepping before pagination. The latter conservatively uses ceil(block extent/capacity);
an atomic overfull line can make actual page count lower. The pages allowance bounds
both that work domain and captured actual pages. The editor's capture passes no fixed allowance for these counts
(ROADMAP D11): they are debited and reported, and a document is bounded by the memory it takes,
which refuses cleanly when an allocation really fails. Callers may still pass finite allowances. SVG bounds faces/font bytes, unique outlines, contour segments (including
move/close), provider work, output bytes and temporary/live growth overlap. Its index
capacity is bounded by the lesser of draw and outline limits. No hidden libc sort,
input-sized stack allocation, full ancestry copies or per-glyph source scan is used.

The host has one project-allocation owner covering input, frontend, evaluation, font bytes, all
simultaneous layout intermediates, detached frame and SVG output; it counts them and has no fixed
allowance ([ROADMAP D11](ROADMAP.md#d11-size-no-artificial-ceiling--accepted-3-november-being-implemented)).
Provider-owned and browser memory are not part of that counter. Source, fonts, HTML, outlines,
segments and provider draw work have no cap. Evaluator limits on one call remain in force. This is full native recomputation, not dependency-local rendering. The separate
[live native inspection](NATIVE_INSPECTION.md) consumer retains exact source bytes and
query regions alongside these paint resources. It grants no caret or editing authority.

All owning APIs stage publication. Operational failure leaves caller outputs untouched;
semantic layout refusal supplies copied phase/location facts without a usable list.
Previously retained frames remain usable after a failed replacement. The CLI writes a
complete temporary file and atomically renames only on success, reusing the existing
host publication helper and source-alias checks. It never edits source or reopens fonts
for paint. Its random nonzero 64-bit publication/resource tokens identify this static
invocation; library clients must issue nonreused identities within their owner domain.

## Running the standalone publisher

From the repository root, this offline build selects the entire existing native chain
and both optional providers explicitly:

```sh
python3 tools/validate.py --jobs 12 native_publication --build-dir build-native-publication
./build-native-publication/litryn compile examples/native-text-preview.litryn \
  -o /tmp/litryn-native-text.pdf --font-dir tests/fonts/tinos --evaluate
```

[Standalone compile](EDITOR_QUICKSTART.md#standalone-compile) is the walkthrough and
lists the options and exit codes. The host baseline is 12pt, the specified family and
en-US; document defaults resolve normally. Strut minima are 10pt above/3pt below,
paragraph-after spacing 6pt. Font ascender/descent metrics come from the same supplied
instances, with descent converted to a positive magnitude. These are host policies, not
language defaults. `--evaluate` explicitly authorizes native Lua execution. Opening the
output executes neither Lua nor JavaScript. Output is paint only, with no source
excerpts or component selection. The separate [live native host](EDITOR_QUICKSTART.md)
adds native rectangular component queries, source/input inspection and editing.

Audited OFL fixture manifests under `tests/fonts` identify exact upstream revisions,
bytes, licenses and coverage. They are test/demo resources, not built-in font defaults.
The Tinos family supplies four real style files; Source Serif supplies independent
TrueType/CFF default-fi/combining evidence. Normal configure/build never downloads them.

Final composition bidi level/direction is retained on detached display clusters before
the borrowed layout chain dies. This is a layout fact, not source/edit authority; it
changes no glyph placement or paint ordering. The separate optional editable geometry
owner consumes it with checked forward-target semantics. Source positions, mutation
requests and edit capabilities remain outside neutral paint records.

## Native persistent empty Paragraphs

Canonical authored core `\blankline` is admitted through evaluated Content without
a Lua callback. Its PERSISTENT_EMPTY itemized Paragraph retains the authored marker,
occurrence, exact command WHOLE origin and inherited typography context. It contributes
zero logical bytes, items, mappings, shaping scalars and glyphs, while the ordinary
linebreak/composition/geometry path produces one normal strut-only line. Block spacing
and pagination apply; paint emits no draw or text. Consecutive markers are distinct
Paragraphs even at the same logical offset. Ordinary accidental empty text Paragraphs
are still discarded; arbitrary source blank lines remain separators, not markers.

Under unique `doc.forward` permission, the native editor exposes one x=0 blank stop.
Edge Enter uses persistent markers instead of root EditorView transient gaps. Marker
Enter/typing/directional correction reuse scoped source planners; LF/CRLF/CR belongs
to the native session. An empty story has a transient caret line; vacant-gap carets remain unsupported.
See [FORWARD_EDITING.md](FORWARD_EDITING.md) for authority and relocation.

## Source-authored page capture

With an authored page Record, native layout uses body width and height; capture owns
a page_box per emitted page and translates copied positions by body_left/top once.
All pages retain fixed paper dimensions, including partial/overfull pages. SVG paints a fixed white paper rectangle with
visible overflow; host gutters are outside document coordinates. The input lower
geometry remains unchanged. See [PAGE_LAYOUT](PAGE_LAYOUT.md).

## Configured document composition route

The common native document coordinator consumes copied `composition` values resolved
once during document preparation. Line breaking is always paragraph-wide
optimized; `score-only` requires justify and `fit-first` admits start or justify. Both
activate bounded native word spacing, Latin glyph scaling and letter spacing, optical fitting
and audited automatic hyphenation as configured. Without a composition record,
optimizer builds compose with fit-first, start-aligned, without automatic
hyphenation; a build without the optimizer keeps the line composer for unframed
text and refuses frame flow.
Unsupported combinations and missing requested engines refuse before shaping. Used counters exclude
suppression and identity analyses. See [EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md) for exact
policies. Packet v12/ABI14 already express the resulting
positioned cells; no source/configuration authority is added to detached inspection.

## Finite-frame capture

A checked frame-flow geometry input requires zero uniform `inline_measure` and
no uniform page prototype. The captured display records `framed` and `overset`,
a source-order-to-paint-line permutation, each line's exact column bounds and
reading ordinal, and each authored page's materialized
paper/margin box. Already absolute frame coordinates receive no second body
translation. Blank pages remain; bleed extends proof boxes only
([proof contract](LIVE_PUBLISHING.md#native-preflight-and-proof-services)).

Only placed-prefix composition mappings are captured. Their publication-local
line indices are remapped to paint order; logical ranges, display ranges, origin,
affinity and cluster mapping indices stay unchanged. Complete composed display
bytes remain bounded detached data, including any unplaced suffix; no glyph,
region or authority is invented for that suffix. Complete mapping partitions and
the unique source-line permutation are checked before returning the staged result.
The captured resource bytes and all copied values outlive graph and layout owners.

Consumers must use the explicit overset fact and reading-order permutation. The
native inspection/caret capture admits these columns and preserves reading order.

For a framed display, `line_frames` retains the original native publishing frame
index for each paint line. It is captured from the checked flow placement, not
inferred from intersecting rectangles. It has the display lifetime and grants no
source authority. This lets the complete-publication query owner interleave stories
in page and page tree order while keeping their independent semantic owners.

The complete-publication SVG entry accepts a checked full permutation of framed
child lines. It validates one shared publication/resource owner and common authored
pages before building a bounded temporary paint-only projection. Source logical
ranges stay local to their original child; global line/cluster diagnostics follow
the supplied paint order. It emits each page once with shared outline resources,
using the same decimal/tuple writer as a single display. No combined itemization or
semantic owner is constructed, and this operation grants no editing authority.
