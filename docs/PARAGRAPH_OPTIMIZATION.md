# Paragraph optimization

`litryn::paragraph_optimizer` is an optional private C17 service above hyphenation
and margin protrusion. `LITRYN_BUILD_PARAGRAPH_OPTIMIZER` defaults OFF and requires both
HYPHENATION and MARGIN_PROTRUSION (which requires TRACKING, FONT_EXPANSION and JUSTIFICATION). Generic use needs no font files, HarfBuzz, dictionary
pack or new Unicode engine.

The request supplies a positive default Q31.32-inch measure, immutable linebreak and
hyphenation results from the same chain, the existing font/shaper/discretionary/
spacing callbacks, and explicit nonnegative scoring parameters. The result owns
selected line/score records and ordinary `litryn_line_compose_result` and
`litryn_justification_result` children, plus an ordinary `litryn_font_expansion_result`
when either expansion or tracking is enabled, and an ordinary `litryn_tracking_result`
when tracking is enabled. Tracking is destroyed before expansion, then justification.
With tracking alone the expansion child has NULL policy and identity geometry; with
neither policy there is no expansion/tracking child or corresponding search index. It borrows hyphenation and linebreak through
its lifetime. Source/CST may already have been destroyed. Destroying the optimizer
also destroys its children; their ordinary getters remain the downstream API.

Replay reads the selected break and origin from each optimizer line in place. A plan
specifies the spacing of its records and the offset of the origin when present.
Standalone plans can supply contiguous breaks alone. Fitting verification reads the
selection flag on the same line. Restored lines clear it because their selection
belongs to an earlier search.

An optional immutable `line_measures` prefix supplies positive measures by physical
line ordinal across the complete result, including forced/display-only continuation
lines. Beyond that prefix the default measure applies. Zero count preserves uniform
search. These are search inputs, not clipping widths applied after composition.
Variable-measure search retains distinct cumulative line counts at otherwise equal
states: they can face different future measures. It searches across mandatory
boundaries while forbidding edges that cross them, resetting adjacency/prefix state
there but retaining alternatives with different line counts. Uniform search keeps
its independent mandatory-segment traversal. The interactive path uses exact
traversal for a width prefix; it does not apply uniform-width index bounds. This
service does not choose frame membership or derive measures from line heights.

An optional `flow` request instead supplies finite positive-width/height regions,
a deterministic vertical-measure callback over each actually composed line, and
optional per-paragraph before/after spacing. It is mutually exclusive with a width
prefix. A flow can supply explicit columns or ordered ranges of repeating
columns. The first range starts at zero. Each stores one nonempty cycle
in order and ends at the next range or the logical region count. Width,
height, page and frame starts, balance flags and first baselines share a
sample index. Positions, wraps and shaped rooms use the logical index.
Spanning bands derive their own columns and read first baselines from
their first physical column. They still expand the continuation.

The retained placement inputs own their samples and boundaries
(`src/paragraph_region_store.c`). Reuse compares the logical prefix and,
for equal counts, the suffix, even if the boundaries moved. One cycle
suffices for matching periods. For periods p and q, agreement over p+q
positions proves the q-cycle agrees with its shift by p. Shorter overlaps
are checked in full. Placement keys start at the cursor's actual phase.
They own the wraps' blocks and the regions' shapes too. How they differ from
a flow's is one stretch of regions (`litryn_optimizer_rooms_changed`): from the
one before the first whose column is other, as a keep asks the next region's
extent, to the last whose column, wrap or shape is. Past it an equal cursor
places text as before.

The exact search state retains both region and used
height, as well as line count and the existing fitness/prefix state. A candidate is
recomposed at each attempted region's real width before its height can establish
fit. Forced/display-only continuations consume their own region width and height.
All ordinary typography policies still run; see
[certified vertical metrics](#certified-vertical-metrics) for the interactive route that
composes no line per edge.

The first paragraph starts at the first region. Exact non-collapsing spacing consumes
capacity across regions; later paragraphs begin at the preceding selected flow end.
After the finite thread ends, the result retains a virtual overset suffix at the
last region's width, or the explicit default for an empty thread. It never discards
source or pretends an overflowing line was painted. The objective remains
paragraph-local, not a global minimization of story overset. With `reuse_verify`, replay
checks vertical metrics against selected facts. These are private composition
primitives; the editor uses this route for every story placed in frames.

Private finite-flow keep inputs may supply minimum physical line counts before and after a paragraph
split (0/1 unrestricted, maximum 8) and a keep-with-next chain. The composer first uses its ordinary
selected policy at the current start floor. A widow is mended by a cut (`litryn_optimizer_cut`): the
paragraph's line that leaves the widow's run its lines starts that run's region, every route's
placement honouring it, within a row beside a wrap too (`litryn_optimizer_cut_cursor`, in
`flow_evaluate` and a balancing trial's `place_line`), and the group is set again; the run before
must keep its own rule, a drop cap's lines and those the paragraph above keeps with it
(`litryn_optimizer_may_part`), and a paragraph's cut only moves earlier. Otherwise, if the complete
chain violates a painted finite-region constraint, the whole chain advances monotonically, clearing
its cuts, and recomposes at the real new widths. A starting explicit frame/page transition also
restricts subsequent trial starts to matching boundaries. Whole paragraphs inside one region are
exempt; so are orphans and widows in a region that holds fewer lines than they ask
(`litryn_optimizer_region_holds`, a path's one), the widow after such a region's run, and any run of
a group that opens at its region's top with the next region no taller, which would stand so again
wherever the group went on to (`short_stands`; in a balancing trial, which has other extents to try,
a run in that region alone), each recorded on the paragraph (`unkept`); virtual overset is never
painted. This bounded policy does not redistribute an already selected line plan or promise a global
optimum over alternate paragraph placements. A constrained group that opens its region and that no
later one is tall enough for gives up one thing it asks there (`litryn_optimizer_group_gives`): a
table part's repeated rows, then the keep before the paragraph or row that does not fit, then a drop
cap's lines; a line or a row that alone does not fit stands past the region's end. Each is part of
the plan's cut and recorded on the paragraph (`gave`).

Rejected value plans and staged reuse entries are rolled back, while work counters
remain. Warm runs still reject the same earlier proposals; reuse accelerates matching
final paragraphs. What placing moves on or cuts is a list by paragraph
(`litryn_optimizer_moved`): one that is not in it starts where the caller says (`start_regions`, a
list too) and is uncut, so that a build pays for those it moved, not for every paragraph. Floors and
actual incoming flow are exact dependencies. The final result reports resolved floors. The native publisher supplies source-owned paragraph keeps through this interface;
the declaration controls and admission are documented in [PUBLISHING](PUBLISHING.md#paragraph-flow).

Greedy lineflow, composition and justification remain independently callable
library services with their existing selection/distribution behavior. They are not
a source policy: every authored paragraph-wide composition uses this optimizer (see
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#settings-and-defaults)).

### Free breaks kept

A paragraph set free ([below](#free-and-beside)), or with no regions to place it in, has its breaks
selected alone (`free_breaks`), which reads neither its cursor, its floor nor its cut. The uniform
search selects them, in lanes and across columns too, from one mandatory break to the next, or,
where the paragraph has [first lines of its own](#first-lines) or lines of unequal measures, whole.
The lines selected are the paragraph's path, each with all that setting it takes: the values its
search gave it, or those of the plan it is kept from ([Kept lines](#kept-lines)), and its heights.
Placing them (`litryn_optimizer_place_path`) composes nothing. It gives each line its region and its
place there, from where the one before ended, and the totals up to it. A keep group set again, for a
widow's cut or a higher floor, therefore keeps each of its paragraphs' searches from its first
placement in this build, one for each measure it was tried at, their paths and kept records
(`group_free_breaks`), and places them again; it searches none again. The count is
`free_breaks_kept`. A paragraph barring a hyphen from a column's end searches again, its search
reading the bars; one set beside what it meets takes the exact search, which reads the placement,
and searches again. A paragraph's work counts its kept search once. With `reuse_verify` each kept
search is made again and must find the same path, so a cut group places as cold.

### Tables

A table's rows (`litryn_paragraph_flow.cells`, LANGUAGE §8; `src/paragraph_tables.c`) are keep
groups of their own and move as chains do. A row stands in one region: one that opens its group
opens in the last region a cell of it began in, placed again from a floor there, so every row's move
is a floor. A table's space above (`table_spaces`) is spent before its first row opens, none at a
region's top, and its space below after its last row closes, cut as paragraph spacing is. With
header and footer rows (`row_roles`) a body row continuing the table in another region starts below
the header rows' extent, and body rows end the footer rows' extent above their regions' ends, unless
the table opens in the last region, past which no part of it can stand. The footer rows come last,
below others, so that extent is the same wherever they stand: it is learnt when the table closes,
and the table's keep group is then placed again holding it back (`table_redo`), once. A part whose
first row no region from there on has room for with them stands without both
(`LITRYN_PARAGRAPH_GAVE_ROWS`, `litryn_optimizer_cut.bare`), and the extent counts its rows one
below another, however they part themselves.

A table that asks to stand whole (`litryn_paragraph_keep.together` of its cells' paragraphs) is one
keep group with what keeps with it, and so are the two rows of a pair (`pair`), until placing shows
that no region holds them. No heights are added up: the group is placed where it stands, then in the
next region, and where that breaks it too, or it opened its region at first, its rows part where it
stood (`litryn_optimizer_table_gives`). What was learnt holds until the text is placed again from
before the table. While it is whole, nothing is held back for footer rows. The rows up to the
one that told that it parts stay `open` in their plans: an edit of any of them places all of them
again, as it may stand whole now, and a row below them is a keep group of its own, so an edit far
down a long table reads no more than its column.

The plan of a paragraph that closes a cell says where the next one starts, that of a row's last
where the row ended too, so an edit's walk ([below](#owned-selected-plan-reuse)) holds and moves
rows as other keep groups. The plan of a table's first paragraph holds its header rows' extent and
what its body rows held back. A walk that comes to rows inside a table reads both there. It takes
the second for good where no edit touched the rows that close the table nor opened or closed
another before them; else it is learnt again at the close, and the table is placed again only where
it is another.

## Free and beside

A paragraph in a flow is set *free* where it stands so: as if every region had one measure and
nothing stood in any. Its breaks then read no placement. They are the uniform search's, which width
retirement bounds and the next edit resumes; its plan holds wherever the paragraph goes.
Only a paragraph whose lines meet something is set *beside* it, by the exact search, whose states
hold where they stand. The rule is the layout's own, the same in the reference build, an
interactive one and a warm one (`set_paragraph_where` in `paragraph_optimizer_internal.c`):

1. The paragraph is set free at the measure of the region its first line would start in, a
   footnote's body at the notes', a table's cell at the narrowest region's, and placed.
2. It stands free where each of its lines is in a region of that measure, a cell's in any, no wrap's
   block meets the line's band, and a shaped region leaves it that whole measure
   (`litryn_optimizer_line_free`). It is then set.
3. Where a line is not, and its first line went on to a region of another measure, it is set free
   once more, at that one.
4. Otherwise it is set beside: each line asks for the measure its place leaves (`region_measure`).

So a wrap, a shape or a column of another width changes the breaks of the paragraphs that meet it
and of no other, and an object that moves past text it does not meet moves none of that text's
breaks. A choice between equal paths of a paragraph set free never reads where they stand
(`litryn_optimizer_better`): the paragraph would else depend on its place. In a flow of one measure
with no wrap and no shaped region (`uniform_flow`) every paragraph stands free as it is set. Lanes
and spans, which text layout admits in such a flow alone, have a measure of their own.

A paragraph that does not stand free costs its uniform search more, counted in
`unfree_paragraphs`, and none where the store holds the plan that set it beside: its key holds what
the regions from its cursor on hold, so an equal key meets it again, and it is taken before any try
(`litryn_optimizer_reuse_load`). Plans found and missed count a paragraph as it is set at last.

`tests/paragraph_optimizer_free_cases.h` draws flows of regions of up to three widths, wraps' blocks
and shapes, or of drop caps, forced first lines, split paragraphs and tables, which no wrap or shape
accompanies, with spacing, indents, keeps, footnotes and both composers, and edits their text, in up
to four places a step and in a note's own words, their blocks and regions. Its tables have header
and footer rows, least heights, spaces around them, and cells of several paragraphs, aligned,
spanning rows and turned; where one's repeated rows leave no room, every build refuses it at the
same row, and it goes on with body rows alone. After each step the reference, the interactive build, the
complete traversal, a warm build, an edit's walk and both of these verified set the same lines at the
same places and end each row where the others do, and an independent reading of the
rule above (`free_rule`) finds the same paragraphs free and beside. In the flows without keeps,
footnotes and text of several sizes another (`free_places`) finds each line in the first place with
room for it. Where a word cannot fit, the
search beside takes the window of lines and the reference does not; there the warm builds are
compared with the interactive one. The suite runs a list of such flows, of 12 steps each, that
between them hold every kind of case (`--free-and-beside FROM COUNT` others). A paragraph of a few
words beside a block or two (`few_words_beside`, `--few-words FROM COUNT`) is the best of every way
to break it, each line of which stands where that second reading puts it.

`tests/paragraph_optimizer_walk_cases.h` holds the rules of an edit's walk one by one, in texts of a
few lines worked out by hand, each before a change and after it: what stands, what moves with its
region's end, wraps, line grid, notes, keeps and repeated rows below it, and what is placed again.

## Objects with a wrap

A text and its own objects that it goes around depend on each other: an object stands by a line, and
its wrap moves lines. The composer places them as it sets the text (`src/paragraph_objects.c`), so a
text is composed once whatever objects it holds. The rule is LANGUAGE's "Objects in text":

1. The text is set in order. Once a keep group is placed, each object it holds is placed where its
   line stands (`litryn_paragraph_objects.place`, for text layout `composed_place` in
   `src/text_frame_objects.c`), and its wrap's blocks join the flow's.
2. Where a block reaches text already set, that text is set again from the first keep group that
   could have met it. Each group is marked with how far into the regions the text up to it asked;
   one that ends before the block is never set again. The object keeps its place wherever its line
   goes then.
3. An object at its column's top or foot is an outer level: it stands for good. The objects placed by
   their lines that it moves, because those lines are set again or were placed by text it reaches,
   are taken out, and the text is set again from the first of what stood around them.
4. An object above its line that does not fit its column goes on with its keep group to the next
   region, as a keep does, and leaves the group that floor. A group that opens its region stays.

The result is that of setting the text anew around each object in turn. No object waits for another
to settle: each is placed once, and once more for each object at a column's edge that moves it.
`objects_placed` and `objects_around` count the placings and the times text was set again.

A walk over the last generation asks the flow for each object as it is now, since a size or a gap
may change with nothing of the text (`src/paragraph_objects_walk.c`). One that comes to the place it
had leaves its text standing; the text of any other is a stop of the walk. So is the keep group of
one that no region had room for, at every edit while it stands so: it has no place to compare. Text
with an object at a column's top or foot does not stand where text the walk placed had asked for
that block's place when it placed an object by its line: that one goes out and is placed again
(rule 3), so the text is set in order from there.

The blocks of one region stand in the order of their owners, those given first and then the objects'
as written, whatever order they were placed in: the search and the plan keys read them so. An object
of the text that already has its place, as one whose wrap reaches another text has in the next
composition, is none of these: its blocks are given ones and its group's floor is the caller's
(`start_regions`).

`tests/paragraph_optimizer_object_cases.h` puts objects of every anchor into the flows of the free
cases, columns side by side on pages, and edits text, in up to four places a step, objects and
regions. An independent reading of the rule composes the text anew around the objects placed so far
for each next one, and the builds, cold, interactive and warm, have the same objects at the same
places and the same lines. The suite
runs 60 flows (`--objects-in-text FROM COUNT` others).

## Equal-measure inline reuse during finite flow

The interactive finite-flow search retains its full ordered state traversal. For
one predecessor/destination pair, a single-line exact inline result can serve
another predecessor with equal reconstruction prefix and actual measure, even
when the physical cursor or preceding line count differs. Vertical policy runs
again at the actual cursor. The pair keeps its result at each of the last four
measures it was asked at, each holding a reference to its prefix, so beside a wrap,
where a pair's states stand at a few alternating measures, a line is composed once
a measure rather than once a state; another measure reevaluates the line, and the
pair's results go when the search moves to the next pair or a different prefix.
Two-line display-only continuations retain exact evaluation. The borrowed inline
view never survives the evaluator's next invocation; no page authority is reused.

The cold reference route materializes independently: the complete traversal keeps
no result past the state it was composed for. Bounded differential cases
compare complete breaks, geometry, flow and scores.

## Certified vertical metrics

An optional `flow.vertical_intrinsic` certifies a line's exact vertical extents without
a composition: the floor of the paragraph (fragment NULL, also an empty line's extents)
and each fragment's value, which says whether its text gives the line a leading (`leads`).
Certifying promises the ordinary callback returns their componentwise maximum for every line
of that paragraph at every measure, joined on a line none of whose fragments leads by the
floor's `unled`, the strut of a line without text. The values are
exact rather than bounds, because they decide which region a line fits.

Interactive search over unequal measures then uses the indexed edge facts at each
attempted region's measure and composes no line per pair. A paragraph whose runs resolve
to one value answers in constant time; a mixed paragraph answers from a range-maximum
table over its runs' certificates, built when the paragraph first searches (about
n log2 n values for n runs), in two reads, so a line's run count costs nothing beyond its
edge. Withheld certificates and two-line terminals compose
exactly, counted in `vertical_exact_edges`. A paragraph set free is searched without them: they are
asked for the runs of the lines it chose, once it chose them ([Kept lines](#kept-lines)). With
`reuse_verify`, replay asks the ordinary callback about every selected line and refuses atomically
on a false certificate.
The native adapter mirrors line geometry: the strut, or each fragment's own leading where the
paragraph's lines follow their text ([Line geometry](TEXT_COMPOSITION.md#line-geometry)), and
scaled font metrics per fragment, none for a face standing in for its text's first family; all
zero for a hanging marker.

An inline object's run (LANGUAGE §5, maths' pieces and gaps among them) has no font's
extents: the request says so (`object`) and carries its box's (`object_extents`: its
height above the baseline and maths' depth below it, as composition rounds them into
`object_ascent` and `object_descent`); the native adapter certifies them as given, zero
for a hanging marker, as line geometry measures an object's fragment. A length
composition would refuse is left uncertified, so such a line is composed and refused there.

## What a paragraph set beside looks at

The search of a paragraph set beside what its lines meet keeps a state for each place the paths to a
break stand at, since another place can give the next line another measure. It reads the flow only as
far as its lines are tried (`look` and `exact_search` in `paragraph_optimizer.c`):

- **Seen.** It begins from the regions its lines have been tried in so far. The last of them that are
  alike (one measure, no wrap's block, no shape) form its stable region: a state's future there
  depends on neither its line count nor its cursor, because the objective is paragraph-local, so
  states merge by fitness, discretionary bit and RIGHT patch. Regions past those seen are taken for
  alike.
- **The furthest merged path.** A path merged into a better one that stands elsewhere goes on with the
  same lines. The state keeps the furthest place such a path could stand at, and every later line is
  placed from there too, as a line that nothing parts is (`merged_on`).
- **Looking again.** Where a line, or a merged path's, is tried past the regions seen in one that is
  not alike them, the search looks up to there and begins again (`looked_again`).
- **Room for a line.** A stretch beside a wrap or in a shape is no place for a line that holds no
  part of a word there (LANGUAGE "Text wrap"). What the least line from a state needs is known in
  part from each line tried (`litryn_optimizer_line_least`), and where that passes a stretch by, in
  full from those that end in the first word and at two word ends (`least_whole`). The state keeps
  it, so every line of one height from it goes to one place. A region's first line comes back to the
  first stretch it passed when it finds no other there (`line_seek`), so no line looks further than
  the region after the one it is met in.
- **Footnotes.** They stand where their lines do, so a merged path's area is taken as the most it can
  hold while the paragraph is placed. Where not even an empty region holds a line beside that much,
  the path's place is unknown, and the search begins again and merges none (`kept_apart`).

The lines are those of the complete search, which merges nothing. The paragraph depends on the regions
up to the last one reached and on nothing past it, whatever a wrap further on is. Its plan says how
many it reads (`reach`), and a walk sets it again only where one of those changed; a warm build, a
walk and a cold build look equally far, since what those regions hold decides every step. Which lines
are tried follows from the flow's widest measure as well (`flow_widest`): with another one the text is
placed whole.

A relaxed search, every state merged wherever it stands, runs first and bounds the search in full:
a state worse in overflow, or equal in it and worse in score, than that real path is on no better
path, since both only grow along a path. Lines of many heights (inline objects) otherwise keep a
state for each place they reach, however many short lines got it there: a paragraph holding a formula
of a dozen terms beside a 1.2in square kept 22,669 states, 285,446 edges in all; bounded, 271 states
and 7,686 edges, the same lines as the complete search. Where retirement finds that every path
overflows, a word being wider than any room, a relaxed search bounds the one that follows as well.
Before the stable region a break keeps a bounded number of placements ("Window of lines"): text of
many sizes stands at as many places as its lines' heights have sums, and no path bounds those where
the relaxed search finds none without overflow (`placements_are_bounded` in
`tests/paragraph_optimizer_free_cases.h`).

Measured (24 December 2026, the whole command, Tinos 10pt, justified, hyphenated, a 4in and a 3in
frame side by side): a 250-word paragraph composes in 0.6 billion instructions, a 750-word one in a
29in frame in 1.5, 2000 words in twenty paragraphs in 3.6, and a 2000-word paragraph crossing from a
2in frame into one of the other measure in 7.4 to 7.7 (`tests/unequal_capacity.mjs`).

## Line by line

`composer: line` (`line_oriented` of the request or, with `composer_count`, of each paragraph)
chooses a paragraph's lines one after another, and none looks at those after it. Every break from
the last line's end up to the next mandatory one can end the next line. Each such end is measured as
the paragraph search measures an edge: shaped, hyphenated, spaced, scaled, tracked, fitted and, in a
flow, placed. The best by itself is taken: the least overflow, then the score, then the ties. Of
equal ends the earlier is taken, in ragged text the later, which fills the line
([Ragged lines](#ragged-lines)). A continuation that only display adds belongs to its line's end. A
mandatory break resets what a line reads of the one before, not its place in the flow. Where a line
can end nowhere the paragraph has no sequence of breaks: the paragraph search is not tried instead.

Both searches choose an end by `litryn_optimizer_next_line`. It takes the ends in order, up to the
first that overflows by more than the best one does and by the widest measure a line can have there
besides. For a later end to be better, the text between the two would have to take back more than a
whole line. So a line costs the breaks that could end it and those of about one line more, however
long its paragraph is. The complete traversal looks at every end up to the mandatory one and is the
control.

The index's search (`line_search`) has one start open, the last line's end, and one pass that admits
every line. It selects the breaks of a paragraph set [free](#free-and-beside), and it is kept,
resumed before an edit and left after it as the search of whole paragraphs is
([Resumed search](#resumed-search)): a line that starts where a kept one did, in the same state, is
followed by the same lines. What the lines of a kept chunk looked at can lie past the next
checkpoint, so the chunk's furthest byte is that of the last end looked at (`looked`). The exact
search (`line_segment`) composes the lines set beside what they meet and those without an index; in
a flow it reads the index's facts where a place's measure and the line's vertical metrics are
certified (`flow_measure`).

A flow can give each paragraph its composer. The vector is borrowed while composing and refused if
it does not have an entry for each paragraph. A paragraph's composer is in its plan's key, and the
composer of the next paragraph is its own. Without a vector the request's is every paragraph's.

An oracle over finite texts lists all plans and compares the first line in which they differ, not
the paragraph's score. Its texts have a possible rest after each line; the two composers need not
choose the same lines.

## Logical-start composition

The private `start_aligned` request uses the fit-first objective with no spacing, expansion or
tracking callbacks. Suppression and optical fitting still run; only the logical starting edge
enlarges the fitted measure (left for LTR, right for RTL). No line stretches or shrinks. Overflow is
ranked before demerits, as in justified fit-first composition. A soft line's nonnegative shortfall
uses its fitted measure as the badness denominator; forced and paragraph-final underfull lines
receive no shortfall penalty. Overfull lines retain overflow and capped badness. The existing line,
discretionary and fitness penalties still apply. Every alignment but the justified ones composes
this way (start, end and centre alike: `!policy.justify`). Both composers use this rule. Final
replay and selected-plan reuse include the alignment, actual frame measures and all ordinary
resource/style inputs. The complete-path oracle scores shortfall independently; real-font and
logical-start optical fixtures check unchanged final advances.

### Ragged lines

A ragged soft line with shortfall S (0 < S <= M, its fitted measure M) costs
`(line_penalty + b)²` with `b = 100 (S/M)³` not floored to a whole badness: the
score keeps whole demerits and 65536ths of one beyond them (`parts`, carried into the
whole; `litryn_paragraph_ragged_demerits`). `q = ceil(65536 S / M)`, `b` in 65536ths
is `ceil(100 q³ / 2^32)`, and `(p + b)² = p² + 2pb + b²` with `b²` rounded up to a
65536th: every step rounds up, so any shortfall costs more than none and a larger
one never less. A floored integer badness is 0 below about a fifth of the measure,
so the fuller and the shorter break tied there and the earlier won: a line was left
a fifth short with the next word fitting, under either composer. Every other line,
and so every justified paragraph, scores as before with zero parts, so justified
output is unchanged. The record keeps the floored integer `badness` and its fitness
class; `line_demerit_parts`, `cumulative_demerit_parts` and the paragraph's
`demerit_parts` carry the fraction. States compare parts after whole demerits, and the
search's bounds compare both (`bound_parts`).

The weighting is the justified formula's own, kept to a 65536th, for one scoring
model at every alignment. Its cube over the measure makes the paragraph composer an
even-rag composer, as InDesign's paragraph composer is with ragged text: it fills a
line with the words that fit unless a fuller line costs a worse rag below it (a
line short by a fifth and one by a tenth cost less than a full one beside one short
by a third), or more lines. A hyphen weighs what `auto-hyphen-penalty` says, squared, as at
every alignment (its default is chosen below, "Hyphen frequency"). The line composer fills
each line with the words that fit, hyphenating where the line it gains outweighs the penalty.

Ties go to the fuller line. In the line composer the candidates share their start,
so the later end wins. In the paragraph search, states at one break that tie in
every rank (overflow, demerits and parts, hyphen counts, lines, placement) prefer
the later start of their last line, the lines before it having set more of the
text, and then the earlier predecessor state. The exhaustive oracle checks both: the
line composer's first different decision, and among a paragraph's equal best plans
the latest start of the last line. `ragged_lines_fill` (`tests/composition_pipeline_checks.h`)
reads composed widths over 49 frame widths at start, end and centre, hyphenated and
in a right-to-left paragraph: the line composer leaves no line short where the next
word fits, and the paragraph composer's layout never costs more, in floating point
from its widths, than the line composer's, which is why it may leave such a line
(each counted).

**Balanced lines.** A paragraph with `balance-lines` (`litryn_paragraph_scoring.balance`), set
ragged, scores its last and forced lines' shortfall as its soft lines', and each of its lines
costs `LITRYN_PARAGRAPH_BALANCE_DEMERITS` (2^32) more: above any line's demerits within the
tolerance, so the fewest lines win, and among them the cube over the measure makes the most even
lines cheapest. A line ending at an automatic hyphen costs
`LITRYN_PARAGRAPH_BALANCE_HYPHEN_DEMERITS` (2^30) more, above any evenness gained, so it moves
words rather than break one, unless the break saves a line. Its soft lines are not held to the rag
zone's tolerance, which would refuse the short lines evenness makes. It is one search with other
weights, not a second one. A one-line paragraph has no other plan. A justified paragraph ignores it.

**Hyphens across regions.** Under `hyphenate-across` (`litryn_paragraph_scoring.across`), once a
flow paragraph is composed and placed, in its lanes too, a line ending at an automatic hyphen whose
next line stands in a later region (for `false`), or past a region that starts a page that is not a
right page (for `spread`, a page turn, from `region_starts`), bars that hyphen: the paragraph is set
again without it (`litryn_optimizer_break`), at most `LITRYN_OPTIMIZER_ACROSS_BARS` (4) times. One
that selects a later tolerance pass, sets more lines beyond tolerance or splits short of the
paragraph's orphans or widows, where the first did not, is dropped for the one before it, so the
hyphen stays (`across_again`). A paragraph with no such hyphen is composed once, and one without the
setting pays nothing; `work.across_recompositions` counts the extra compositions. Scoring the hyphen
inside the search would key its states by their cursor and lose the uniform route's position-free
merging, a hundredfold slower on long paragraphs. A table's header and footer rows are not looked at:
each stands whole in a column, with the same lines in all. Balancing and a note's area take lines
already selected: there a hyphen may end a column.

The setting does not make a plan any less position-free. Its key names the hyphens its search
barred, by their places in the paragraph, so a plan that bars none serves wherever its paragraph
goes, where its lines, once placed, are looked at anew; its placement holds the rule it was looked
at with (`litryn_optimizer_across`). A plan that bars one does so for the region's end it stood at:
where its paragraph stands elsewhere it does not move with those around it but is set again.

### Hyphen frequency

`auto-hyphen-penalty` defaults to 5 in ragged text and 100 in justified text. A line ending in a
hyphen after another adds four times the penalty squared and a hyphenated second-last line twice
it; there are no fitness demerits and no unhyphenated pass ([tolerance passes](#tolerance-passes)).
All follow from the one penalty, so an author who writes it moves them together.

**Ragged text.** Measured on six paragraphs of English prose and three of Danish, in Tinos and
Source Serif 4 at 10pt, 2.2in to 5in, under both composers (lines ending in a hyphen, lines left
more than a fifth short, mean shortfall): at penalty 0 ragged text took a hyphen at about one
line in six to eight (English Tinos at 2.2in, 16 of 78; at 4in, 10 of 43), mostly where the rag
gained little; from 20 up it takes none, exactly as `hyphenate: false` (byte for byte), leaving
up to three lines a fifth short at 2.2in. Between 4 and 6 every case sits on one plateau: English
Tinos at 2.2in takes 2 hyphens (8.0% mean shortfall, none past a fifth, against 10.1% and three
without hyphens), Source Serif 1, Danish 2; at 3in 1 to 4; at 4in and 5in 0 or 1. The threshold
follows `p² ≈ 2000 (S/M)³` for a line left short by S of its measure M: 5 hyphenates where that
saves a line about 23% short (3 about 17%, 8 about 32%), which is the evenness a ragged column
keeps without a hyphenation zone. The line composer, which sees no line below, reads the same
weights. TeX's 50 would turn hyphenation off in ragged text, whose shortfall is measured against
the whole measure: in the same corpus (paragraph composer, 698 lines) it leaves 33 lines a fifth
short against 5. The consecutive and final costs at 5 (100 and 50) take consecutive hyphens from
7 to 1 and hyphens from 55 to 47 for one more line a fifth short (6 of 701) and 0.2 points of
mean shortfall; TeX's absolute 10,000 and 5,000 take them to 0 and 44 for 8 lines a fifth short.

**Justified text** is where the penalty and the hyphen costs act together
with [glyph scaling's fit](#expansion-aware-fit-and-replay). In the same corpus at 12pt, justified
with protrusion and glyph scaling 98% to 102% (paragraph composer, about 670 lines; mean distance
of word spacing from its desired value, lines within 5% of it, lines at a range limit, and the
mean difference between adjacent lines' spacing):

| Composer | Hyphens | Consecutive | Mean | Within 5% | At a limit | Adjacent |
| --- | --- | --- | --- | --- | --- | --- |
| Glyph scaling shared after word spacing, penalty 5 | 263 | 92 | 26.1% | 68 | 228 | 30.6% |
| Glyph scaling first | 255 | 84 | 11.6% | 383 | 55 | 15.7% |
| and an unhyphenated first pass | 221 | 77 | 12.6% | 358 | 57 | 16.9% |
| and consecutive, final and fitness demerits 10,000, 5,000, 10,000 | 202 | 55 | 13.3% | 340 | 60 | 17.6% |
| and penalty 50 | 195 | 54 | 13.6% | 333 | 61 | 18.1% |
| and no fitness demerits | 189 | 51 | 13.6% | 334 | 60 | 18.6% |
| and hyphens and dashes protruding | 195 | 53 | 13.8% | 327 | 58 | 18.8% |
| and letters and quotes protruding (then 1, 4 and 7 too) | 196 | 54 | 13.8% | 329 | 58 | 18.6% |
| without the unhyphenated pass, penalty 100 (the defaults) | 178 | 46 | 14.2% | 327 | 65 | 19.1% |

Fitness demerits barely lower the contrast between adjacent lines' spacing (18.1% against 18.6%)
and cost the [showcase](#expansion-aware-fit-and-replay) a third hyphen, `vis-`, which
TeX does not take; so they are zero. Each later row trades a little spacing for fewer hyphens, as
TeX's defaults do: against glyph scaling first alone, nearly a third fewer hyphens and almost half
the consecutive ones for 2.6 points of mean spacing.

An unhyphenated first pass at penalty 50, as TeX's `\pretolerance` pass is, and one search at
penalty 100 choose alike where it matters. On the showcase they set the same lines, with TeX's
two hyphens (`Noth-`, `apolo-`); the editor's measured prose (300 three-line paragraphs, Tinos
12pt, glyph scaling 99% to 101%) byte for byte: against penalty 5, from 600 hyphens, 300 of them
consecutive, at a mean 3.4% from the desired spacing (690 of 900 lines within 5%, none past 25%)
to 100 hyphens, none consecutive, at 10.0% (390 within 5%, 100 past 25%, the widest at 129% of a
133% maximum). On the corpus the one search takes 18 fewer hyphens and 8 fewer consecutive ones
for 0.4 points of mean spacing; penalty 50 without the pass would hyphenate more than either (the
showcase 4 times in 36 lines). So there is one search, and justified text's penalty is 100. The
line composer, which never had the pass, goes from 231 hyphens and 65 consecutive at 50 to 203
and 53. Without
glyph scaling, justified text barely depends on any of these: fit-first ranks overflow first and a
line stretched past its range saturates (10,000 and more, 10⁸ demerits), so with word spacing
alone hyphens are what keep lines within range (268 hyphens and 95 consecutive at penalty 5, 264
and 89 at the defaults, in 688 lines), and justified frequency follows the ranges and `hyphenate-limit` (any by
default: Danish Tinos at 2.2in ends six lines running in a hyphen, and with a limit of 3 takes 8
hyphens instead of 12). An authored `\-` costs the same as an automatic break (as in TeX).

**Narrow columns** keep the same penalty. Measured with the Narrow column preset (10/13pt,
justified, word spacing 75% to 175%, glyph scaling 99% to 101%, protrusion) on the same corpus at
2.2in and 3in, both fonts, paragraph composer, against lualatex with microtype (protrusion and 1%
expansion) at the same font, size, width and spacing range and TeX's default penalties and
tolerance (English only; that TeX has no Danish patterns), with the measures above (at a limit:
within 2% of 75% or 175%):

| Penalty | Hyphens | Consecutive | Mean | Within 5% | Past 25% | At a limit | Adjacent |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 25, English and Danish (448 lines) | 179 | 62 | 33.5% | 108 | 229 | 94 | 31.9% |
| 50 | 163 | 51 | 34.2% | 111 | 232 | 98 | 32.3% |
| 75 | 160 | 50 | 34.3% | 109 | 232 | 98 | 32.8% |
| 100 | 155 | 46 | 34.4% | 109 | 231 | 98 | 32.7% |
| 25, English (305 lines) | 112 | 35 | 36.5% | 59 | 167 | 72 | 34.2% |
| 50 | 106 | 30 | 36.6% | 64 | 164 | 75 | 33.9% |
| 75 | 105 | 30 | 36.8% | 63 | 165 | 75 | 34.0% |
| 100 | 102 | 28 | 36.9% | 63 | 165 | 75 | 33.6% |
| TeX (294 lines, 38 overfull) | 102 | 29 | 30.2% | 63 | 138 | 62 | 38.8% |
| TeX, `\emergencystretch=3em` (307 lines) | 61 | 11 | 80.3% | 44 | 210 | 127 | 71.3% |

As in wider text, each step up trades a few tenths of a point of mean spacing for fewer hyphens
and fewer consecutive ones, and no penalty changes how many lines are far from their spacing; 100
takes TeX's number of hyphens at the same width without its overfull lines, so the preset leaves
the justified default in place. Source Serif at 2.2in sets five paragraphs past twice their ranges
at every penalty (warning 4040) where TeX overfills 30 lines; TeX's emergency stretch removes the
overfull lines by spacing loose paragraphs far past the range instead of hyphenating them.

### Justified last lines

Under `align: center-justify` or `end-justify` a justified paragraph's last line and each line
before a `\newline` are set ragged, centred or at the end.

Under `align: full-justify` a paragraph's last line and each line before a `\newline` are
justified (`justify_last` on the request, or each paragraph's own by `own_lines`). The search
scores such a nonempty line as a soft line: it takes word spacing, glyph scaling and letter
spacing within their ranges, its badness and fitness are a soft line's, and its overflow
subtracts its shrink capacities. So the breaks are chosen with the last line in view: a
paragraph whose ragged last line would be short may take other breaks so that it fills (the
Hyphenation rules example's winter note). A last line the ranges cannot fill (a short final word,
a short paragraph) is set at the ranges' max at the start; it costs 10,000, one saturated line,
however short it stops, so the shortness stays on the last line instead of moving to an earlier
line, where the saturated band would cost more. The justification, glyph scaling and letter
spacing services read the same flag (`litryn_justification_request.justify_last`), and plan
reuse compares it.

The interactive route reads a justified last line from the index as it reads a soft line: its
word spacing's capacities, and glyph scaling's, letter spacing's and optical justification's
where they apply. Width and flow retirement hold unchanged: a justified last line's overflow
subtracts its capacities as a soft line's does, so the exchange's parts and the widening a
longer line brings are a soft destination's. The exhaustive oracle builds the justification
with the same flag and scores the last line independently; `justified_last_lines`
(`tests/test_paragraph_optimizer.c`) compares it, the complete traversal and the retirement
oracle with the search at 21 measures under both objectives, and requires that some measures
take other breaks than with a ragged last line and that a last line the ranges can fill is set
exactly to the measure. The retirement-oracle corpus has a `full-justify` pass
(`tests/paragraph_optimizer_capacity_cases.h`): 216 seeded cases on one measure and on unequal
ones, with each adjustment resource, select the complete search's lines, the exhaustive
oracle's where small enough, and every exchange the oracle composes holds; the composition
profiles check (`tests/composition_pipeline_checks.h`) composes real Tinos under `full-justify`
with glyph scaling, letter spacing and optical margins, exact, interactive and through text
layout alike, every last line justified.

## Owned selected-plan reuse

An explicit `request.reuse` optionally retains value-only selected paragraph plans.
Generic NULL callers and exact/reference search are unchanged. The store is not an
optimizer result: it owns key bytes, selected scalar records, expansion/tracking
line facts and logical admission costs, and holds one result of each plan's paragraph, its key
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#opportunities)). It retains no shaping, itemization,
source, font token, prefix, prepared patch, composition or geometry pointer. The
cache allocator outlives the store; staged and retained vectors use that allocator.

This is only valid when the caller certifies deterministic callbacks across builds
with complete `reuse_identity` bytes. Mutable/effectful callbacks leave reuse NULL.
The native product adapter uses pinned immutable fonts/backend/resources and the
versioned pure prose policy. Current evaluation, itemization, shaping, linebreak,
Liang discovery and intrinsic indexing run before lookup. Provider/shaper failures
in those stages still propagate. No Lua result or source evaluation is memoized.

What the request says to every paragraph alike stands once in the generation, in no key
(`request_say`): the callback-environment bytes, the default measure, whether lines have measures of
their own, whether a flow opens a page and whether the search has its index. A generation whose
request said anything else lends no plan and no kept search, and no walk starts from it.

A plan is known by two things. What its paragraph's text gives is one of the paragraph's results,
which the plan holds: its key (`src/paragraph_key.h`). It is made of its rows' (each [row of the
shaping](TEXT_COMPOSITION.md#opportunities) has a result that says what a search reads there) and
holds them, with how the paragraph is set beside them: its kind and base direction, a composition of
its own, its drop cap and how far its first line's style reaches. A row's result has its text, its
pieces, and the breaks and hyphenation points found in it, so nothing need be said of the rules,
word lists and exceptions these were found with. A piece is the text of one item in one shaping run,
or a hard break, which is in none. It has a length and a value: the item's kind, with an object's
box, the run's resolved style (family, language, size, weight, style) and each supplier's decoration.

An edit leaves every other paragraph that very result, so one pointer tells that its plan was made
for it, and in its own paragraph it makes the results of the few rows it changes
(`key_of_a_long_paragraph` in `tests/test_paragraph_results.c`). Two keys are compared row by row: a
row that both hold is not read, any other is compared whole. The same text cut into other rows has
another key, which costs a search and no more. The rest is written for the paragraph a build asks
for: the remaining width suffix, selection and scoring, what its setup says, whether it is set free
or else where it is set, and what its numbers' edges hang by.

The fonts' identity is in the environment bytes. Shaping, bidi and script analysis, glyphs and
clusters are not keyed: they follow from the paragraph's text and styles, the fonts and the policy
(a paragraph is its runs' whole shaping context). Keying them as well cost about 52 bytes per
glyph. A generated number's digits that are read where the text is shown are zeros in the text itself
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#generated-numbers)). Those the text holds are keyed another
way where the number is a run of its own: as zeros, with the run's glyphs' advances, offsets and
flags and what its edge digits hang by, so a renumber that keeps those finds its plan, shown under a
new identity.
Integer fields are appended separately, in a fixed order, as self-delimiting unsigned
LEB128 values, so equal key bytes mean equal values; C padding and pool offsets are
not keys.
`tests/editor_reuse_oracle.mjs` (`litryn.editor_reuse_oracle`) is the oracle for any change to
the key: the same open and edits with plan reuse off and on must give byte-identical body and
packet sections, and one edit replaces a letter without moving any break, which only a key that
holds the paragraph's text tells apart.
Positions and array references are paragraph/run relative. Hash equality only
selects a comparison: complete key bytes must also match. No paragraph ordinal,
source handle, source offset, occurrence permission or publication is cached as
identity. Those values are deliberately reacquired by ordinary current-owner replay.
What only other paragraphs bring the text is in no key either. Whether any paragraph may scale its
glyphs or space its letters is such a fact: a plan's lines record what they leave after both either
way (`litryn_optimizer_line_left`), so the first or last such range of a text leaves the other
paragraphs' plans as they are.

A paragraph set [free](#free-and-beside), paragraph-wide or line by line, has breaks
independent of its placement: it is position-free. Its key names the composer, the measure it is
set at, the paragraph's transition, spacing and environment words, but not the incoming cursor,
the regions, what stands in them, its keep floor or its widow cut. A plan
says how its paragraph is set and what it adds to the cursor it starts from
(`litryn_optimizer_cursor_step`), never where it stands: its start is derived from its generation's
starts (`src/paragraph_starts.h`). A keep that moves a group starts a run there. The run names
the constraint and the distance to the paragraph that caused the move. An insertion earlier
in the text shifts both ends together. Only the run's first paragraph has that move. A
balanced column supplies its own final moves. The publication holds these starts and columns
for [layout explanations](TEXT_COMPOSITION.md#layout-explanations), including when a later
capture completes a page. With reuse off, moves come directly from fresh placements.

Beside the key it keeps what its placement reads that is its own (its first line's metrics and
floor, its notes), its floor and its cut; a keep that moves it finds its plan, replayed at the move.
A paragraph that starts at the cursor it started from, with those equal, the regions from there on
equal and any carried note lines as high, stands as it stood (`stands` in `paragraph_reuse.c`). The
plan tried first is the one where the paragraph may have stood in the store's last generation or its
partner's, then any other with its key. In a flow with wraps, shaped regions or two measures it is
kept or moved only where its lines, at their new places, stand free there too (`stays_free`). A plan
whose placement stayed inside its start region, with no break before it, no start floor that moves
it, both starts region tops or neither (a top drops the before-space), and its whole extent (spacing
included) ending strictly inside a region of the same width and height from the current cursor too,
is restored moved, wherever in the text it stood: each line by the difference of the two starts, the
outgoing cursor likewise (`shifts` in `paragraph_reuse.c`; `moved` in `paragraph_walk.c` holds whole
runs of them unread). Every placement decision compares a used height with its region's (spacing cut
at a region's end, a full region skipped, a line that does not fit), so from both starts each
decision is to stay, and the breaks' vertical metrics do not depend on the cursor. Otherwise the
stored lines become the paragraph's path, placed without its candidates or their index, which only
the search reads: one run of [kept lines](#kept-lines). A line of a path meets nothing beside it, so
`litryn_optimizer_place_free_line` places it from its heights alone, with the widow cut, full-region
skip, first baseline and grid of the exact search. The same fit and placement step (`try_line`)
handles the line of an edge and that of a path. It finds the notes in the line's current consumed
interval, waits for unfinished carries and accounts for the required note area before placing the
line. A kept line uses the plan's offsets relative to the paragraph's current start. Restoring and
placing a plan write the same reserved result arrays. `reuse_restacked` counts the plans placed so.
So a paragraph that gains a line leaves
every later paragraph's plan reusable: moved, and placed again only where a region boundary falls
inside it (at 50 pages 37 of 218 later paragraphs, composition on such an edit 18-21 to 7-15 ms; the
opening's final pass places 132 fewer). The key of a paragraph set beside what its lines meet, and
of one that is not position-free for another reason, includes the incoming region/used-height
cursor, region count, the wraps' blocks and shapes from there on and exact remaining widths/heights
(including the virtual suffix's width), paragraph spacing, and optional exact per-paragraph
environment words, and a changed earlier paragraph invalidates successors until both their inputs
and incoming flow state converge exactly. The native frame producer supplies the resolved strut's
above, below and ascent, the last being all that a line without text shows of its font under a fixed
leading; the global identity still certifies font/metric and policy behavior. With
`reuse_verify`, the callback receives the current composition to check the selected vertical facts.
No owner pointer or page editing permission is retained.

Within that pure contract the exact same ordered candidate graph, legal transforms,
metrics, capacities, objective and deterministic ties have the same selected path.
All mandatory segments are retained in that path. An unchanged input's previously
successful losing candidates cannot acquire new operational policy failures under
this contract; arbitrary callbacks cannot claim it merely by returning equal text.
A stored line names its break by its kind and the byte it ends at, counted from its
paragraph's start (`consumed_boundary`). Selected logical boundaries and
word positions are restored against the current paragraph. No old source range or
page coordinate enters that conversion.

Ordinary plan composition reconstructs LEFT/RIGHT from current owners and runs the
normal spacing, expansion, tracking and fitting callbacks. Selected natural/effective/
final advances, suppression, capacities, residuals, allowances, origins and overflow
are checked by the existing optimizer replay. Cached lines do not masquerade as
fresh intrinsic certificates. Geometry, pagination, mapping capture and every native
edit target/stop are rebuilt, including later pages moved by an earlier edit. Width
changes miss. A paragraph set free keeps its inline plan after a height changes; one set beside
what its lines meet also keys height and incoming vertical state, because these can
change the available line widths and selected breaks.
A font owner's plans serve that owner alone; policy/capacity/language/style/face
changes are exact-key misses. New/Open destroys the live session and its stores.
A source error publishes no geometry; recovery still evaluates current input before
any lookup. Supplier changes never reuse permission, even when inline values match.

What a store holds, its plans, its shaping and its line records, is never changed once made: a
layout puts new ones in their place, sharing what they keep. A store branched from another
(`litryn_paragraph_reuse_branch`) therefore begins with all that one holds, and each goes on alone;
the two number their paragraphs and generations together. A store is held by reference
(`litryn_paragraph_reuse_hold`) by whatever a later layout or answer may set out from.

Each layout of a story takes a store of its own, branched from what the story's layout in the same
composition of the last kept publication left
([PUBLISHING](PUBLISHING.md#what-each-composition-sets-out-from)). Continuing-flow sizing composes
against the capacity graph and the final pass against the resolved graph: a paragraph that is not
position-free keys its region inventory, which differs between the two. What the last layout of the
story in this compile left is therefore lent to the next (`litryn_paragraph_reuse_partner`): a miss
in the store's own last generation probes the lent one, read-only, and saves only to its own. An
edit is stated against what the kept publication's layout left, which both begin with. Where the
last layout made most of the text anew, as sizing does at the opening, the next goes
on from what it left (`litryn_paragraph_reuse_renewed`): a position-free paragraph's key has no
region inventory, so it keeps every plan sizing searched instead of searching the document a second
time. The search counters a sized composition reports (optimizer states,
edges, certified and exact edges, and the fitting and prepared-boundary details the Typography
usage shows) add the sizing passes' work to the final pass's, so an opening reports the search
its replayed plans came from rather than a replay that searched nothing; a paragraph that is not
position-free is searched in both passes and counted in each (`opening_reports_its_search`). An
edit that composes once at the last page counts reports its own search. `tests/editor_flow_plan_reuse.mjs`
requires all 86 of the 14-page report's paragraphs to hit on the opening's final pass,
85 after a one-letter edit, an added line or their Undo, and packet, SVG, layout facts and search
admission equal to reuse off.

`litryn compile` lends plans so between the passes of its one compile: sizing, production, and each
again for the pages shown in text, a file or a wrap found. It keeps no publication, so every pass
begins with what the one before left, and all are released before the output is written. Its PDF must
equal the one with every pass composed cold: `litryn.pdf_writer_fuzz` requires it of the bundled examples its fonts
and resources compose, and the fuzz target of every source it makes.

A split paragraph's lines (`split`, LANGUAGE §4) have its lane's measure, as a spanning one's have
its span's, and it is set free at that one. The measure is the same wherever it stands (its identity
holds its lanes, gutter and lane width), so its plan is position-free: found elsewhere, its lines
are its path at that measure and its lanes are placed afresh from the cursor
(`litryn_optimizer_place_lanes`); kept in place or moved within one region as any other plan. A
keystroke that adds a line before the split paragraphs of `split-paragraphs.litryn` reuses 8 of
its 11 plans, against 5 when a split paragraph keyed its cursor.

With footnotes (LANGUAGE §8) the breaks are still the measure's, so a footnoted paragraph set
free is position-free: its key holds its content and measure, a body's the notes' measure,
and its plan keeps its own notes' mark offsets and line heights beside it. Where the marks stand,
and with which paragraph each body begins, is the text's own list
([PUBLISHING](PUBLISHING.md#realization-by-chunk), "The text's chunks"), of which a plan's own notes
and the line search ask how many marks stand before a byte. A plan placed elsewhere replays there
through the exact placement, notes and all; one is kept in place only when the area and carry it
starts with, held back or not, the carried lines' heights, its own notes, the keeps that tell
where a column may end and its cut, which names the region where its keep group's notes give way,
are equal, and never shifted. The text's lines are placed by the heights of its notes' lines, so
each body is composed before it, alone, from the virtual suffix's top, and set in its place, which
is that top too, by the same plan. An edit composes the bodies it changes; the others' lines are as
the last generation measured them (`litryn_note_measurements_keep`), and the text is placed from
the mark of a note whose lines are other than they were, or that is new, to where the rest stands
again. Where a paragraph within a note takes other lines, those after it in that note move, and the
next note, whose body starts at its own top, stands with all after it (`may_move`). A note added or
deleted numbers the later marks again; their paragraphs compose again only where a digit the text
holds itself becomes one of another width or hang.
`footnote_areas` (optimizer: warm plans, the misses of an edit outside and inside a note, every
allocation failure through a warm store), `note_edited` (optimizer: a note's words with as many
lines, more and fewer, alone and with the text above, every allocation failed),
`footnoted_pages_follow_edits` and `notes_stand_after_a_longer_one` (sessions) hold this to cold.
`notes_below_text`
(`tests/paragraph_optimizer_area_cases.h`) sets text beside a wrap, tables, bands of columns and
lines that must share a column, the mark on each line in turn, in regions of every extent from low
to high: no area reaches above the foot of its region's text, no line or group leaves a region that
had room for it, and no text or note line is left out. Its `rests_give_way` holds what a line and
its keep group do where no region holds them with their notes to places worked out by hand.

One previous successful search and one replacement generation are kept. A generation is two of the
driver's sequences (`src/chunk_driver.h`). The plans have one chunk per paragraph, its record the
paragraph's plan, and hand nothing on. The starts (`src/paragraph_starts.h`) have one chunk per run
of paragraphs that start in one region one after another, handed the cursor its first paragraph
starts from. Any start is its run's and the steps of the plans before it there, so an edit that moves
every later paragraph writes a start a region and no plan. A plan is an immutable reference-counted record
of how the paragraph is set (what it adds to its start, its own placement inputs, floor and cut, its
lines' origins and its numbers' digits) holding its
body, an immutable reference-counted record of its key bytes and its lines, positions relative to
the paragraph and places relative to the cursor it started from (a line's region counted from the
start's and, in the start's region, its block start from the start's). A paragraph kept in place and
one moved inside a region (an edit that adds a line moves every later paragraph by a line) hold the
plan they had; one whose digits or origins changed, and one an equal key found elsewhere, take a
plan of their own that shares the body;
a body is made only by the search, or the exact placement replay, of its paragraph. A paragraph-local edit (PUBLISHING "The paragraph-local edit") is a walk over the last
generation (`src/paragraph_walk.c`), told by the shaping's report every run of paragraphs that may
be others (`litryn_paragraph_optimizer_request.shaped`): it places those paragraphs alone, searches
the ones whose inputs are others, and the replacement
generation takes every plan it does not replace by reference, so where a plan's lines start in the
story is the sum of the line counts before it, never stored. The edit is taken only when the
last generation holds a plan for every paragraph.
A change of the regions alone (an object with a wrap moved, a frame sized) is the same walk with no
paragraph edited. A plan keeps how many regions past its start its lines were tried in (`reach`), a
generation how many a keep group read (`reads_on`). So the first group that read a region that changed
is placed again, and those from the first one past them all that starts from the cursor it started
from stand: it costs the text those regions hold, whatever stands before and after. A plan also
keeps whether its paragraph was placed with the next one (`next`): one that it was is not taken to
stand by its cursor once the paragraph before it changed, as it may have been split only because the
two fit no region together.

Balanced columns (PUBLISHING "Balanced columns") are no plan's. A generation's plans and starts
say where the paragraph loop placed the text, and beside them a record says how the columns that a
text or a run of it ended in balance (`litryn_balanced_frame`): the columns, the paragraphs from the
keep group on that holds their first line, and, where they end above their own foot, those paragraphs'
floors and where their lines stand, which the result reader gives instead of the plans' places. They
are balanced once the text before their end is placed, from its own paragraphs alone, and the text's
last frame before the bodies of its notes are. So a walk takes the last record by reference where
those paragraphs stand as they stood, in columns that do (`run_ends`). Else it places them again, each
by the plan it has, and with them those of the columns the text ended in before, which no longer stand
where that balanced them; then it balances the columns it ends in now.

Paragraphs across columns (`span`, LANGUAGE §4) part a text into runs, each of paragraphs of one span
class one after another, and its regions are the bands those runs open as they are placed
(`src/paragraph_bands.c`): below the foot of the run before in its frame, then in every later frame.
How many regions stand before a paragraph and how high its own is thus follow from every run before
it. No plan knows of them. A paragraph is set free at its run's width wherever its band is, and a
generation keeps the list of its runs beside its plans (`litryn_optimizer_bands`): the paragraph, line
and cursor each opens at, where it ended, and how the columns it ended in balance. A text without such
paragraphs is one run. A walk places or moves the paragraphs up to a run's end, closes it there and
opens the next below it. The text stands as it stood once a keep group starts from the cursor it
started from in a region that is the same column of the same frame at the same height
(`rooms_stand`); the runs up to the next stop then stand with it, and their bands are the last
generation's. A heading that takes a line more so sets no paragraph past its frame again but those
that go on into the next one, wherever it stands in the text. With footnotes a run also hands on the
note lines still owed where it ends, which the next one opens with: the columns it ends in take what
fits below its text, and end where that does. What each region's footnote area holds is not kept. It
is the note lines that stood as the text left the region, less those that did as it left the one
before: the plan of the paragraph that went on from a region says how many, from where that paragraph
starts, and the run does of the columns it balanced or closed after its last paragraph
(`litryn_optimizer_taken_by`).

The store has no bound of entries, lines or key bytes (DEVELOPMENT "No artificial limits"): it is
charged to the caller's allocator, inside its quota.

The composer borrows the ordered paragraph changes from shaping and hyphenation, and takes the
caller's as the runs its walk places again. One
offset per changed run maps old paragraph numbers to new ones and back through the
[edit map](../src/edit_map.h). A single change of shaping stores its offset in the builder. The
index checks the old and new counts before borrowing any plan. A split or join uses
both ends of the replaced run to find the previous searches it can resume. Looking up
an old paragraph takes at most a binary search of the changes, even for Replace All.

The [driver's sequence](PUBLISHING.md#realization-by-chunk) indexes each ready plan
with a nonempty key by its input hash. The paragraph at the same place from the front or the
back is tried first, for one that stands as it stood. Otherwise an input match supplies the
selected lines for replay: the previous occurrence first on a local
walk, then other candidates in paragraph order. The composer compares complete inputs
even when hashes agree.
There is no historical document or VM per entry and no process-global cache. Search
failure destroys staging and preserves the prior valid store. Downstream failure
may retain a valid value-only search result but never interaction authority.

The optimizer makes one ordered list of the runs of lines taken from the previous result: whole
paragraphs, and lines of a paragraph searched again ([Kept lines](#kept-lines)). Composition takes
them and composes the lines between. Justification, font expansion, tracking and margin protrusion
have no list: what each made of the lines one build composed stands with those lines
(`src/line_records.h`), in one slot of the composition a stage, which goes when the last result that
takes any of the lines does. A stage's build makes the records of the lines its composition composed
and no other. Its readers find a line in the composition's pieces and read the stage's slot there;
the piece says by how much the line, its clusters and its measurement fragments moved. A line's
opportunities and adjustments are read while the line is at hand, by the numbers it gives. Counts over
all lines are sums over the pieces. A composition is taken from only when it has the slots the build
at hand will read. A build without a store, a candidate line and a check made afresh hold their
records themselves.

The optimizer result and the plan store name what a walk holds by the same ranges
(`src/paragraph_plan_stage.h`): which paragraphs, and in the result which lines, are the last
generation's and which are fresh, dense in arrays of their own. Once the walk has made its generation
the result holds that generation's two sequences and reads a held paragraph or line there by its own
number. Their sums give its line, automatic hyphen and tolerance counts and the
storage charge for the held keys. Flags find the first tolerance diagnostics and
every overflowing plan for the wide sum including carries. A rewind truncates the fresh
selections, expansion and tracking scores and the ranges together. An object placed after a held
range and reaching into it cuts the range at the keep group it reaches, and the paragraphs from there
on are placed. While the walk places, the
region of the last held line is kept beside the ranges for the keep group after it.

The result reader (`src/paragraph_plan_read.c`) projects a retained break and origin
together. It takes placement relative to the paragraph's starting cursor, with final
note positions supplied by the note areas. The selected line and its scores use
the same plan and current line number. Sequential placement readers can advance by
paragraph without loading demerits or origins. These reads remain valid after the store
has moved on or been destroyed, while the result and its inputs are live. The whole
replay checks the same selections against a fresh composition under verify.

The plan store retains the immutable justification, expansion and tracking results beside their
composition, provided the records are shareable and use its allocator. A record names lines,
clusters and fragments by number and no text, so it outlives the build that made it. How a taken
line's paragraph is set (its alignment, its last line, its optical fitting, its three ranges) is an
input of the plan the line was taken with. Dropping the store drops the results in reverse
dependency order.

On a hit, collection is still performed. Physical counters retain their meaning;
separate reuse counters expose hits, misses, probes and key/comparison bytes. The ordinary final replay runs on every hit unless the store retains a composition
holding the same plan: each store keeps the composition of its last successful search, with each
paragraph's plan identity, and a paragraph whose plan identity it holds takes that paragraph's
runs, clusters, glyphs, mappings, visual order, bytes,
lines, bidi runs and paragraph record by reference, as a piece read through the composition's
accessors with its indexes, offsets and paragraph numbers moved (`litryn_line_compose_reuse`);
its lines must match the plan's in count, extent, end and measure, or the build refuses. The
reuse identity's promise that the callbacks are deterministic is what makes the copy the replay's
result; composing without the store still meets every callback. Allocation failure propagates
without partial output; no silent greedy fallback.

The product's diagnostic `planReuse` tuple is additive HTML metadata, version 3:
`[version, hits, misses, keyBytes, comparisonBytes, probes, restacked]`, restacked counting the
plans found elsewhere that were placed without their search. Beside it, `shapeReuse`, version 1:
`[version, shaped, signed]`, the paragraphs shaped and those whose shaping signatures were made
(`litryn_typesetting_work`). Neither carries any source or edit authority and adds no wire, packet or ABI field. `LITRYN_NATIVE_PLAN_REUSE=off` selects the identical
uncached worker pipeline for correctness/performance controls; only `on`/`off` are
admitted. The editor manifest names `selected-plan-v1` and diagnostics remain bound
to the activated publication.

## Reshaped patches

A patch is reshaped from a line's boundary to the first boundary its shaping
marks safe to concatenate (`line_discretionary.c` `side`, `line_reconstruct.c`), and a
line must hold the whole patch it starts with. HarfBuzz 14.5 marks a glyph unsafe to
concatenate over every range a lookup examined, a failed match and a zero-valued
kerning pair included (`PairSet.hh`: "Even a zero-valued pair record is a concat
hazard"), and marks the range's first glyph as well. Source Serif 4 (the variable
TrueType in `examples/resources`) kerns by class pairs covering every glyph, the space
too, so with `kerning: metrics` every boundary was marked: a hyphenated line's next
part was reshaped to its paragraph's end and its next line had to hold the rest of the
paragraph, and a LEFT patch reached back to its line's start, so no prepared boundary
served another line start. Without kerning its `ccmp` contextual lookup still marks
about two thirds of its glyphs, some boundaries in every few words left clear; Tinos
marks some boundaries with kerning on.

Kerning is local where every lookup of every `kern` feature (feature variations included) is pair
positioning with an empty second value format, single positioning, or a contextual rule of format 3
(chained or not) whose input is one glyph and whose nested lookups are local pair or single
positioning applied to that glyph, each lookup skipping at most marks, and the face has no `kern`,
`kerx`, `morx` or `mort` table (`local_kerning` in `typesetting_harfbuzz.c`). Such kerning changes
no glyph and moves no lookup's position in the buffer past the glyph it adjusts, so the glyph
adjustments of the rest of shaping are those of the same text shaped without `kern`, and a glyph's
kerning depends on its own glyph, on the next glyph a pair reads, and, for a contextual rule, on the
glyphs within the rule's reach (its backtrack, its lookahead plus one where it applies a pair;
counted over glyphs other than marks where it or its nested lookup skips them). An invisible
character (a soft hyphen, a word joiner), set as an empty glyph, is skipped: the next glyph a pair
reads is the one after it, and no reach counts it. The HarfBuzz adapter then reports a boundary
unsafe to concatenate where (a) the shaping without `kern` marks it, (b) it lies within the reach of
a glyph a contextual rule's input covers, either way in buffer order, or (c) an invisible character
follows it; in a right-to-left run, which HarfBuzz may reverse before positioning, also where the
kerned shaping marks it unsafe to break. Splicing at a boundary neither marks is exact: by (a) both
sides' glyphs and their other adjustments are those of the whole text; by (c) a pair across the
boundary reads the glyph right after it, and moves its first glyph alone, from the two glyphs, and
that glyph is shaped beside the same second glyph (before a LEFT patch, in the paragraph's shaping;
a RIGHT patch is shaped through the cluster after its end, `line_discretionary.c` `side`); and by
(b) no contextual rule's context crosses it, so each side's contextual kerning reads only glyphs
equal to the whole text's. HarfBuzz's own mark that a kerned pair is unsafe to break is therefore
not needed: it guards a line ending between the pair, which reshapes the glyph before the break, not
a splice that keeps both (in a left-to-right run, where the first glyph is the logically earlier
one).

A run's edge is a shaping edge, except where a margin note in its line joins the text either
side (`litryn_typesetting_run.joined`, LANGUAGE "Anchored objects"): there text, note and
text were shaped as one buffer, the note as U+2060, and a probe reaching the edge reads on across
the note (`line_reconstruct.c` and `line_discretionary.c`, both sides), the note as U+2060
again; a probe that would end on the note is shaped through the grapheme after it, the glyph a
pair across the note meets, and a part it sets beyond its own run is kept only where it equals
the original shaping. A left side's probe starts no nearer than its run's first concat-safe
cluster, the run's start included only where the shaper certifies it; before that it reads
back across the note, and a part before its run that differs from the original shaping is
refused (`LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED`) unless a probe from further back
agrees. Tinos and Source Serif 4 leave the glyph after a note in their kerned pairs safe to
concatenate, so their outputs take the run's own start (`kern_across_notes`). Typesetting joins a note only where no line can break at either of
its edges, so no patch starts or ends at one.

A right-to-left run keeps (c). Its pair would move its logically first glyph too where the
script runs right to left natively (Hebrew, Arabic: HarfBuzz reverses only a script set
against its native direction), but no bundled face kerns a right-to-left script: every pair of
Hebrew letters in Tinos shapes alike with `kern` on and off and carries no mark, and Source
Serif has no Hebrew. The right-to-left whole-line oracle (`--patch-extents`' Hebrew paragraph
in Tinos, its word starts marked unsafe to break and to concatenate so its lines reshape, each
line compared with its text shaped right to left as one buffer, in logical order) therefore
sees no kerned pair, and dropping the marks would change no bundled output while no oracle
could check it. Where kerning is not local
HarfBuzz's marks stand, those unsafe to break included.
The local route is taken where the `kerning` property leaves `kern` on; a `features` list
that turns it off as well only repeats the same shaping, and one that turns it on under
`kerning: none` keeps HarfBuzz's marks. `kerning: optical` shapes with `kern` off, so its runs
take HarfBuzz's marks of that shaping, those unsafe to break included, and optical kerning
(`optical_kerning`, left to right only) then marks the second glyph of each pair it moves
unsafe to break and to concatenate: a pair's move depends on its two glyphs alone, and a
range's last glyph, which shaping pairs with nothing after it, is unmoved exactly where the
paragraph's pair across that boundary is (else the boundary is marked).
Comparing a reshaped window with the original and stopping
where they first agree is not exact by itself: a rule reading back over a glyph that differs
can adjust the next one. Tinos and the variable Source Serif kern by pairs alone; the static
Source Serif 4 faces add one chained rule (one glyph back and ahead of one input glyph,
skipping marks), and all qualify. The whole-line oracle (`paragraph_optimizer_whole_lines`)
composes hyphenated paragraphs in the four faces and requires every line's glyphs, clusters,
advances and offsets to equal its text (the hyphen and the whitespace it consumes included)
shaped as one buffer, and the lines to equal the complete search's; it also runs the fast
route with each adjustment resource, each line it takes composed exactly beside it. Its
reference shapes as the text asks: with a `features` list (`case` and `zero`) it passes the
list to HarfBuzz, and with `kerning: optical` it shapes with `kern` off and moves each pair
by the independent slow reference's adjustment (`optical_kerning_oracle.h`), the line's last
glyph pairing with nothing. A text of parentheses, hyphen-minus and zeros with the list
(which changes 37 to 41 of its lines in the Source Serif faces; Tinos has neither feature),
and the seeded paragraph and kerned capitals with optical kerning, equal it in each face, the
optical pairs marked unsafe at their boundary reshaping where a line splits them. It runs
as nineteen shards of its 92 units (a face's text at a measure, with one resource), each
requiring its own witnesses (fast lines from the index, prepared boundaries, reconstructed
spaces and original prefixes; lines ending in a reconstructed space alone and lines after a
prefix ending in a space wherever its face has them), and a check that the shards take every
unit once; `paragraph_optimizer_patch_extents` likewise runs one shard per face or text, the
capacity corpus (`--capacity`) one per round of its plain corpus, adjustment resource, widened
patches and its bounds, and the retirement oracle (`--retirement-oracle`) a round of a pass per
unit, so each shard fits a sanitized Debug run and each unit requires its own witnesses.

### Measurement groups

A line's natural width is the sum of its measurement groups, each rounded once to layout
units: the glyphs of one original typesetting run on that line, however they were shaped.
A reshaped patch's run joins the original text beside it, and the patch run beside that,
where it is ordinary text set as that original run is (the same key, face, level,
direction, script, units per em and capabilities); a tab, an inline object or a drop cap
stands alone (`group_assign`, `joinable` in `line_compose_internal.c`; the runs of a group
share a `measurement_fragment`). So where a patch ends never moves a line: a glyph's
advances are the same in the patch and in the paragraph's shaping, and the run's slice is
measured from their sum. `paragraph_optimizer_patch_extents` composes paragraphs in the
three qualifying faces with patches forced to reach one, two and more boundaries further
(the paragraph's own shaping marked unsafe to concatenate at chosen boundaries), sets them
through glyph scaling, line geometry, pagination and glyph positions, and requires every
glyph to be placed at the same layout unit whatever its patch's reach; the whole-line
oracle requires each line's width to be its glyphs' advances summed and rounded once.

The flow index measures the original text alone, so a group that a patch joins is
measured with the patch's glyphs. `litryn_flow_join` carries the original run, its design sum
and the width the patch counts for it. `litryn_flow_between` measures the run's slice as
the rounded sum of its own and the patch's design advances less the patch's part.
Greedy selection after a RIGHT patch measures its first slice so, reading the prefix index
about the start less the patch's design (`fitting`; `line_compose`'s `joined_selection`
compares every choice with each candidate measured joined).
The fast route measures the RIGHT prefix's and the LEFT patch's edge groups the same way,
the LEFT patch's suppressed line-end spaces taken from the group they end
(`left_head_retained`). Its glyph-scaling opportunities are the groups: one of original
text alone has its run's intrinsic certificate, one with a patch's generated glyphs asks
the policy.

Where a patch still reaches far (a face that does not qualify), it is work and memory
in proportion to its length. `tests/reshaping_memory.mjs` runs single paragraphs of Source
Serif under a 1 GiB address-space limit.

## Selected plans and exact candidate lines

`line_plan.h` is a private value-only plan: Paragraph, physical logical start,
visible end, consumed boundary, end reason and exact break source/index. Base
records refer to the original linebreak array. Automatic records refer to the
borrowed hyphenation array by their boundary. The word that one breaks is no part of
the line, so a line kept past an edit later in that word stays as it was. Required terminal
empty/display-only lines have an explicit continuation record sharing the terminal
base opportunity. Each record may carry a positive physical measure; zero uses the
replay request default and negative values refuse. Continuations have their own
measure. Plans contain no glyph pointers or font tokens.

`litryn_line_compose_build_plan` replays a complete authorized plan into the normal
composition representation. It verifies logical continuity, exact base indices,
end reasons, terminal continuation records and mandatory barriers. Automatic
records are authorized by the optimizer against its supplied hyphenation result;
they are not fabricated UAX opportunities.

The composition-owned private evaluator uses the same fragment copying, patch
chaining, Q31.32 measurement and logical per-line bidi machinery as final replay.
One candidate line may reuse shaping, reconstruct an unsafe edge, or apply a
caller discretionary transform. No estimated hyphen width or separate glyph model
exists. Incoming RIGHT patches override original shaping and remain atomic through
their certified suffix. New LEFT transforms respect that splice floor without
turning the floor into BOT. Patch-to-patch joins require the existing two-sided
concat proof. Forced separator bytes stay outside visible display text.

Discretionary policy requests distinguish authored SOFT_HYPHEN (a real nonempty
trigger range which LEFT must consume) and AUTOMATIC_HYPHENATION (a zero-length
anchor inside a validated word, whose extent the policy is not given). Automatic
transforms can insert a mark, change spelling on either side, or emit no mark. The generic service chooses no
hyphen character and inserts no logical SHY. Its automatic mechanism is private to
the composition engine; the standalone SHY entry remains tied to a real handoff.

Shared justification analysis accepts a transient composition view. Space
classification, complete measurement-fragment suffix suppression, capacities and
rounding are identical to ordinary final justification. A spacing-policy request
carries linebreak authority, logical Paragraph/line range and a line-local cluster
index, rather than a persistent composition pointer or provisional global index.
It also carries the existing complete mapping/run/font/metric facts.

During one operation all callbacks must return equivalent values for equivalent
requests. Interchangeable font tokens may differ; face identities, glyph values,
transforms and spacing capacities must not. Candidate scratch views expire at the
next evaluation. Callback arrays/tokens are copied or consumed synchronously.

## Expansion-aware fit and replay

`expansion_policy` / `expansion_user` enable the same intrinsic geometry policy as
standalone fixed-line expansion. No policy means no expansion index, records or child
allocation; the pre-expansion value projection and search counters remain unchanged.
Only nonempty soft lines have expansion fragments. Final/forced lines retain their
existing ragged scoring, including shrink-based overfull badness, with zero expansion.

For required adjustment magnitude R, matching word-space capacity S and expansion
capacity E:

```text
expansion_applied = min(R, E)
space_applied = min(R - expansion_applied, S)
post_residual = R - expansion_applied - space_applied
fit_capacity = S + E
badness = existing_cubic(R, fit_capacity)
fitness = existing_thresholds(R, fit_capacity)
expansion_badness = existing_cubic(expansion_applied, E)  # zero if unused
expansion_demerits = expansion_badness * font_expansion_badness_demerits
```

Signed applied/residual values follow stretch/contraction. The checked expansion
component is added to line demerits; all prior penalties and tie ordering are unchanged.
Capacity remains a hard applied limit. Glyph scaling's capacity counts in every soft
line's fit, as a font's stretch counts in TeX's, so a loose line that scaling helps fill
scores better than without it; and scaling takes each adjustment first, so a small one
leaves the spaces at their desired width. Final replay passes each line's scored
`expansion_applied` to justification (`scaled_first`), which spaces only the rest, and the
expansion child then takes exactly that share as its residual.

The rule was chosen by measurement against LuaLaTeX 1.24 with microtype, on a showcase (a
heading and five paragraphs of English prose over two 6 × 9in pages: Tinos 12/14.4pt, 4.5in,
justified, hyphenated, word spacing 67/100/150%, glyph scaling 98–102%, protrusion, widows and
orphans 2) and on the corpus of [hyphen frequency](#hyphen-frequency) (six English and three
Danish paragraphs in Tinos and Source Serif 4 at 10pt, 2.2in to 5in, under both composers, with
the same ranges). Counting E only once S ran out (before) set the showcase's
spaces at a mean 17.4% from their natural width, 7 lines within 5%, 9 past 25% and 5 at the
range's limits, with 10 hyphens; counting it always selected one set of breaks (9 hyphens, none
consecutive), which the three sharing rules then spaced: spaces first 18.6% (4 within 5%, 12
past 25%, 3 at the limits), both at one ratio of their capacities 13.4% (8, 3, 0), glyph scaling
first 6.5% (21, 1, 0; spaces 80–139%). LuaLaTeX with microtype's ±2% expansion, which also
scales first, sets 12.5% (13 of 33 within 5%). In the corpus, counting E always and scaling first
took the paragraph composer from 26.1% to 11.6% (68 to 383 of 671 lines within 5%, 228 to 55 at
the limits, 263 to 255 hyphens) and the line composer from 27.2% to 13.4%. With the hyphen
choices of [hyphen frequency](#hyphen-frequency) and hyphens and dashes protruding, the showcase
measures (justified lines; word spacing against its desired width):

| | Before | Now | LuaLaTeX + microtype |
| --- | --- | --- | --- |
| Lines | 36 | 33 | 33 |
| Hyphens | 10 | 2 | 2 |
| Consecutive hyphens | 2 | 0 | 0 |
| Word spacing | 66–151% | 68–134% | 72–139% |
| Mean distance from desired | 17.4% | 11.9% | 12.5% |
| Within 5% | 7 | 15 | 13 |
| Past 25% | 9 | 7 | 8 |
| At a range limit | 5 | 0 | 0 |

Both set the same two hyphens (`Noth-`, `apolo-`); a line's hyphen ends 380pt from the page's
edge, against TeX's 379.99pt, and an opening quotation mark after the indent stands at it (72pt,
TeX 71.93pt).

Scaling first also distorts glyphs as TeX does. A line's glyph scale, measured from each word's
width in the PDF against its width shaped by HarfBuzz at the natural size (TeX's 12pt being
11.955 PDF points), is in LuaLaTeX exactly ±2.0% on every line whose spaces leave their natural
width, and within 2.2% of natural spacing on the other 13 of 32: TeX scales first. Sharing each
adjustment between the ranges in proportion to their capacities instead halves the distortion but
moves the spaces (justified lines; mean |scale|, lines at the 2% limit, mean change of scale
between adjacent lines, then word spacing):

| | Scaling first | Shared by capacity | LuaLaTeX + microtype |
| --- | --- | --- | --- |
| Mean glyph scale | 1.60% | 0.84% | 1.64% |
| Lines at the scaling limit | 20 of 32 | 0 | 19 of 32 |
| Adjacent lines' change of scale | 1.65% | 1.00% | 1.42% |
| Word spacing, mean distance from desired | 11.9% | 18.5% | 12.5% |
| Within 5% | 15 of 33 | 5 | 13 |

In the corpus (paragraph composer, glyph scaling 98% to 102%) sharing takes the mean from 13.8%
to 21.5% and the lines within 5% from 327 to 77, and on the editor's numbered prose (justified
lines) from 15.1% to 18.2%; the breaks are the same, since the fit counts both capacities either way.
`font_expansion_internal` owns effective-fragment discovery, policy validity and ppm
conversion. Exact candidates use its allocation-free visitor over transient composition
and spacing views. Invalid expansion limits make that edge unusable; alternate complete
paths continue. Operational policy/overflow errors are fatal, including losing candidates.
Required policy inspection precedes the existing endpoint score bound.

Interactive lines preserve `[RIGHT] + original middle + [LEFT]` grouping. The flow
fragment visitor queries signed indexed cluster sums and scales each partial original
run once, excluding the same suppressed suffix as spacing. Prepared patch runs cache
signed sums, exact widths and unioned mapping-origin masks once on explicit expansion
setup; no expansion cache allocation occurs when disabled. Patch fragments remain
separate even when their font identity matches the original middle. Their ordinary
expansion policy is called per query; only geometry is cached.

`options.expansion_intrinsic` can certify exact valid adjustable/ppm limits for every
ORIGINAL slice of one shaping identity, independent of width/design sum. Its request
contains no slice width or publication index. A build asks it once for each original run that
starts in a row of the shaping, when it first reads one of them (`litryn_optimizer_scaling_of`), so
a search near an edit asks for the runs there (`scaling_asked_near_an_edit` in
`tests/paragraph_optimizer_free_cases.h`). Whether every run of the paragraph is certified, and the
widest of their limits, is said by the certificates of its rows' spaces, which stay with the rows.
Withheld certification uses ordinary per-slice policy inspection, still without a
candidate line artifact. Successful valid ordinary-policy behavior is part of the
certificate; errors may never be hidden. `reuse_verify` compares adjustability and both
ppm limits per selected ORIGINAL opportunity, even when rounded capacities coincide.
Patch opportunities never require intrinsic support.

Composition stores `shaping_direction` before per-line L1 subdivision. Every final
run belonging to one measurement fragment retains the same shaping identity, even
when final `direction` changes. Expansion policy authority contains no line/fragment/
cluster publication ordinals, so transient and selected fragment requests agree.

Selected expansion facts are exposed separately as `expansion_lines`: stretch, shrink,
signed applied amount, post residual, expansion badness and demerits. NULL policy
publishes NULL/count-zero and no expansion child. Final ordinary composition and spacing
replay is followed by ordinary fixed-line expansion. `reuse_verify` checks all scored
capacities, applied amounts and residuals. Distribution and reduced rational scales belong
exclusively to that child service. When verification finds a mismatch it returns
INVALID_ARGUMENT with the caller's report unchanged.

The exact optimizer and independent exhaustive path oracle remain permanent. Compact
search can still visit O(C²) candidate pairs and O(fragments per pair) geometry facts.
No linear-complexity or approximate path selection claim is made.

## Dynamic program and state equality

Candidates merge base opportunities and automatic candidates in increasing logical
order. Hyphenation has already suppressed base collisions. The rows of the paragraph's
text hold both, so their counts give each candidate its number, and it is made only when
a search first asks for it, with the sixty-four it stands among (`paragraph_candidates.c`):
a resumed search makes those around its edit. What it asks of the others, their rows tell by
their counts and marks (`litryn_linebreak_mark`): where the next mandatory break is, whether
an automatic hyphen is among them, and up to where all are plain breaks. Mandatory boundaries
partition independently optimized segments; no edge crosses a separator. Each
segment starts with DECENT fitness, no preceding discretionary, and no active
patch. Scores and selected records accumulate into one coherent Paragraph result.

Each destination considers all earlier surviving states. State includes predecessor,
fitness, preceding-hyphen bit (its line ends in a hyphen), cumulative score, automatic/discretionary/line
counts, and the owned future RIGHT patch. Candidate semantic refusal discards that
edge while alternatives remain available. Operational callback/allocation/overflow
errors abort the entire operation. If an endpoint has no viable state, the semantic
outcome is `NO_FEASIBLE_BREAK_SEQUENCE`, with no partial result or greedy fallback.

At one destination, states merge only for equal fitness, discretionary bit and
exact future RIGHT-patch values. Safe states have no patch and compact to at most
four fitness states per boundary. Patch equality compares normalized owned values:
logical extent, display bytes/mappings, run keys/face/levels/capabilities, glyphs,
clusters, width and splice certificates. No pointer or hash alone proves equality.
A policy depending on the predecessor line start can produce different states at
the same boundary; those states are retained.

Whether a line may end at a candidate at all is decided in one place, `litryn_optimizer_break`,
which each search asks before it measures the edge: the exact and the uniform one, a kept
completion, the line composer and the probe for a first line's end. It reads the incoming prefix, a
given first line's end, whether a quarter-turned cell leaves the line whole, a drop cap and, for an
automatic hyphen, the pass, the word's segment and the hyphenation settings.

A paragraph's hyphenate limit (`litryn_paragraph_scoring.hyphenate_limit`, LANGUAGE §6) adds
to each state the run of lines ending at it in a hyphen (automatic or authored), saturated at the
limit, and to equality and value order; it is zero, and states merge as without it, where no
limit is set. An edge to an automatic hyphenation candidate from a state whose run has reached
the limit is refused before it is evaluated, and the active frontier folds no group whose
states' runs differ. An authored break is never barred.
The plan-reuse key holds the limit. `tests/test_paragraph_optimizer.c` (`hyphenate_limits`, and
the oracle matrix under a limit of one) compares the exact build, the interactive route with and
without retirement and its oracle, complete traversal and the exhaustive objective, which skips
every path past the limit; the capacity corpus has a unit for each of the limits one and two.

A paragraph's hyphenate zone (`litryn_paragraph_scoring.hyphenate_zone`, LANGUAGE §6, layout
units) bars an edge to an automatic hyphenation candidate whose line, ended instead at the soft
base break at its word's start, leaves the zone or less of its measure empty: its measure less its
natural width (`litryn_optimizer_zone_barred`). The zone does not apply where the word starts the
line, no such break precedes it, or the incoming prefix reaches past that break. Each search
measures that shorter line as it measures any line, from the same state and cursor, before the
hyphen's own edge. A composed evaluation's view lives until the next composition, so the exact
segment evaluates its kept edge afresh after a zone's line (flow evaluation reads a kept edge's
view again at another cursor). Width retirement keeps its
exchange: the split path's line from m to the hyphen ends at the same place, and its shorter line
to the word's start is part of the joined one's, so it leaves at least as much empty and is
barred only where the joined edge is; and an edge from the midpoint group that the zone bars needs
no discharge, since then the word starts past m and the retired group's line to it runs on over
its overfull m, leaving less than nothing empty, so the zone bars that edge too. The plan-reuse
key holds the zone. `hyphenate_limits` compares the routes and the exhaustive objective (which
composes each hyphen's shorter line in its path's plan) under zones too, and the capacity corpus
has a zone unit.

Equal-score paths prefer fewer automatic breaks, fewer discretionary breaks, fewer
physical lines, the earlier flow cursor, then the earlier predecessor state. Candidate
traversal is logical and deterministic. Replacing a dominated destination state happens
before that destination is used as a predecessor.

Since a route may leave edges uninspected (width retirement, and all flow search), every
route puts a finished destination's states in value
order: fitness, discretionary bit, line count, cursor, then admission. "Earlier
predecessor" therefore means earlier candidate, then this order, in every route, so
selection does not depend on which edge first reached a state.

Safe candidate assembly invokes no font, shaping or discretionary callbacks.
Spacing callbacks remain necessary for exact capacities. Equivalent incoming prefix
states at one source/destination pair reuse candidate facts.

## Width retirement

Interactive fit-first search with one measure retires a predecessor
group once an edge from it to a shape-safe soft base break overflows. Overflow ranks first, adds
across lines and is independent of adjustment history: a nonempty soft line's (or `full-justify` last line's)
is what its width exceeds the measure by after word spacing's, glyph scaling's and letter
spacing's whole shrink, any other line's what its width alone exceeds it by. Call a line's width less the
capacities its overflow subtracts its compressed width c. Take any later destination d and a
path using that group's line to d: splitting it at the break m keeps the prefix, suffix and
future state, replaces one overflow c(i,d)-T by c(i,m)-T plus at most c(m,d)-T, and is strictly
smaller because the parts' compressed widths sum to at most c(i,d) and T is positive. No path
through a retired edge can be selected, so capacities need no monotonicity assumption; the
inequality is what is checked. A test-only oracle (`retirement_oracle`) composes each exchange a discharge relies on, and
every line the search takes from the index or a compact prefix, exactly, and requires the
inequality, estimates no larger than the exact quantities (within the one unit by which parts
measured apart may exceed their whole) and identical facts (`--retirement-oracle`), as does
the real-face whole-line suite. A LEFT patch's discharge counts the original text between the
shorter line's end and the patch: the shorter line ends at the midpoint less the spaces it
suppresses there, only after an ordinary or discarded space, as a line's measurement suppresses
them; after a hard hyphen it keeps its last cluster. The midpoint's estimate assumes the indexed width of the line from m;
where a destination's LEFT patch reaches back over m that line is reshaped, so the estimate does
not bound it, and the patch discharge decides there by composing it. It does assume that a line's width is the sum of its parts', which
a cluster that advances backward breaks (a range's width is the magnitude of its signed sum): a
paragraph with one (`litryn_flow_spacing.backward`) retires no start, and the
[window of lines](#window-of-lines) bounds its search.

- At m: the edge is indexed, or composed for its [tabs](#tabs) alone, and overfull for every state in
  the group. What the line from i gains by
  running on past m is m's suppressed suffix at its width less every capacity it brings there (its
  word spacing's shrink, its glyph scaling's at the largest certified limit of its runs, the letter
  spacing of the pairs it closes), less the rounding of joining two scaled slices, its desired word
  spacing and the desired pair after it (exactly, from the index), and the fixed tracking the part's
  last tracked cluster takes again, counted at the least amount any cluster takes. A break after a
  letter, an ideograph, a hyphen or a space of `\verb` suppresses nothing: its line keeps that
  cluster with its capacities, so only the last terms count. The sum is read once for m
  (`retirement_point_at`) and may be negative: its amount below zero is m's shortfall s, by which
  c(i,d) may be less than c(i,m) + c(m,d). A tracked suppressed cluster is not a midpoint, nor is
  a break whose shortfall passes the measure.
- At every d: the still-active midpoint's own edge discharges the exchange. An indexed
  edge must be refused by certificate (the longer line is too) or have compressed width
  of at least s and 4 layout units, above the rounding of joining measured ranges (splitting a line
  at m splits one measurement group, a patch at its start or end joined on both sides, so the
  parts are within one unit of the whole), and s must leave as much of the measure: then
  c(i,m)-T plus the split's second overflow stays below c(i,d)-T. A refusal by a
  patch's glyph scaling does not discharge: the longer line has another prefix. A line
  starting inside a certified LEFT patch is composed exactly, because that start lacks
  splice context, yet each retired start precedes the patch and reuses it. Its line must
  fit and the patch must be strictly wider than the midpoint's tail it replaces, counting
  against the patch everything that can shrink it in the longer line: its glyph scaling (its
  fragments' policy), its letter spacing and the pair joining it, an added original piece's
  glyph scaling and pairs, the desired spacing the longer line has beyond the shorter (exactly),
  and fixed tracking at its least.
- Otherwise, and where an overfull line holds text that is not certified and so retires no start,
  the segment is searched again: where the midpoint had a shortfall, with only the
  breaks that have none as midpoints; where it had none, or that search fails too, in the
  [window of lines](#window-of-lines) (`litryn_optimizer_bound`).

A hyphenate limit keeps the route. The midpoint m is a soft base break, which ends every run of
hyphenated lines, so the split path reaches m with a run of zero; its line from m to d is barred
by no limit, and it reaches d with a run no longer than the joined path's, so every later edge the
joined path takes is open to it.
  A restart keeps its prepared boundaries.

Glyph scaling retires only where every run of the paragraph has a certified limit: a withheld
run's policy answers each slice, and those answers need not add up along a line.

A first indent and a drop cap (LANGUAGE §4) keep this route, though some lines then have a measure
of their own ([First lines](#first-lines)). The retired group's lines to m and to d start at one
byte and stand in one place, so they share a measure T; the split's second part stands in the next
place, with a measure T' > 0. The split has one line more, so every line after d comes one later:
from a paragraph's second line on no place is narrower than the one before it, so a line there
overflows no more, and a hyphenate zone bars no more of them. The inequality therefore holds with T
on the retired line and its head and T' on the second part, whose own measure bounds its allowances
and the midpoint's shortfall. A paragraph one of whose places leaves a measure at the margin or
below keeps complete traversal.

Protrusion ([optical margin alignment](TEXT_COMPOSITION.md#optical-margin-alignment)) keeps this
route. A line's target is its measure plus the allowances it counts (both edges' on an optically
justified line, otherwise its placement's), and an allowance is at least 0 and at most its edge
cluster's natural advance: the search refuses a certificate that gives more as an invalid policy,
and `allowances_within_advance` (`tests/test_composition_policy.c`) checks every amount. Let e(X)
be what line X's target adds to its measure, W the retired line from i to d, A its head from i
to m and B the line from m to d. Which of two clusters of a line stands left of the other follows
from the least level between them (UAX #9, rule L2), so A and B are each ordered as W orders them,
and each edge of W is the edge that A or B has on that side. A paragraph sets placement and
justification (a page side's placement follows a line's start), and A is soft: what W counts at an
edge of A's, A counts too, so e(W) - e(A) is at most what W hangs at edges of B's. Where B has two
clusters that is B's own. Where it has one, W has one edge there, whose allowance is B's or, at the
right where B's left leaves less, at most the rest of the cluster's advance, so B's two allowances
h together are at least W's. With c(W) ≥ c(A) + c(B) - 1, the split's overflows sum to less than
W's where c(B) - h ≥ 2 (B fits) and h ≤ T - 2 (B overflows). So:

- A midpoint's line holds more than one cluster: a line's only cluster may hang less at the
  right than a longer line, so a head of one cluster could count less than W.
- What a line drops or resets at a midpoint, rule L1, leaves the order of the rest as W has it: no
  cluster it keeps is reset there but one at the paragraph's level already, and the spaces it
  drops stand at one level, above neither neighbour's (`retirement_edges`).
- A discharge's estimate is less h, and h and s together are at most the measure less the margin. A line from
  the midpoint whose allowances are not known (no fitting ran) discharges nothing.
- A line beside a drop cap hangs nothing at the cap's side. W and A stand in one place and do so
  alike; for B, h counts what its clusters hang in any other place (`litryn_optimizer_evaluated.hang`),
  which is never less than what W hangs there.

The oracle composes each such exchange with its allowances: the parts' overflows must not exceed
the retired line's by more than a unit, an estimate must not exceed the width less what the
retired line hangs beyond its head, and a fast line's allowances and target must equal the exact
ones (`fitting_retirement`, `tests/paragraph_optimizer_quality_cases.h`). Over the bundled
examples and long corpora it composed 201,813 exchanges and 3.3 million fast lines and found no
failure (19 December 2026). Over 120 documents it selects the lines the window of lines selects,
byte for byte; a 3000-line paragraph set with protrusion composes cold in 5.0 s, against 24.5 s in
the window.

A first-line style (LANGUAGE §4) forces its paragraph's first break instead
(`litryn_paragraph_flow.first_line_ends`): the edge from the paragraph's start goes to that
candidate alone, overfull or not, and every later line is searched as usual. Text layout chooses
the break before the search, in a shaping made for it, a probe with the paragraph's opening in the
style ([TYPESETTING](TYPESETTING.md#first-lines)). There `litryn_paragraph_optimizer_first_lines`
evaluates each word end in order with the search's own edge evaluation at the first measure, scored
fit-first, and takes the last whose line has no overflow (the first when none fits). Fit is not
monotone in the break: a hyphen wider than a word's rest, a last letter's protrusion and
negative tracking give width back at a line's end, so the scan goes past every fitting candidate
until two word ends in a row overflow (an automatic hyphen that overflows is no miss), and asks for a
longer opening where this one gives out before that. An
automatic hyphenation break ends a first line only where the probe's shaping reports that the
style keeps the face (`first_line_face_kept`: each letter up to the first hard break resolves in it
the face its plain text resolves), asked as `hyphenated`: the prose policy hyphenates within
one face, and the word's rest after the first line takes the plain text's face, which the probe
does not shape. Its zone bars it as the search's would, its line before the word evaluated at the
first measure; none fitting, the first line ends at the first word end, never inside the first
word. An authored discretionary break ends a first line either way. The next shaping styles
the text to that break and patches the probe. Shaping signs what chooses the break (the measure,
the paragraph's indents, its composition, its hyphenation word rules and zone, and the reuse
identity), so a paragraph unchanged as far as the scan read keeps its break with
no probe, and an edit asks only the paragraphs it changed while what every first line reads (that
identity, the frames' narrowest measures, soft hyphens anywhere) is what it was
(`same_first_lines` in `src/text_layout.c`). The breaks after the given one are selected as any
other paragraph's ([First lines](#first-lines)), and it is position-free. Where the
regions' measures differ (columns can differ by a layout unit's rounding), the break is chosen at
the narrowest, as split's lanes and span's regions are measured, so the line fits wherever the
paragraph lands.
`tests/test_paragraph_optimizer.c` (`first_line_breaks`) forces every word end in turn over many
widths and checks the chosen one is the last without overflow.

An operational failure or checked-arithmetic overflow that only an
uninspected, provably losing edge could raise is not observed. Any input the
reference route composes selects identical lines, and required policy inspection still
precedes every inspected edge. A paragraph set beside a wrap or across two measures takes no width
retirement, because an extra line can move later lines to a narrower measure.

`tests/paragraph_optimizer_capacity_cases.h` compares this route, the reference build and
complete traversal over a seeded corpus (widths, unequal measures, indents, hyphenation,
keeps, justified and start, and each adjustment resource alone and all
together: glyph scaling, letter spacing, negative fixed tracking, desired word and letter
spacing), with the exhaustive oracle and warm reuse where applicable. `tests/flow_capacity.mjs` requires equal painted bytes on real fonts.

For safe prose there are O(C) retained states and O(C²) candidate materializations,
where C is candidate count. Each materialization traverses its actual line material;
with bounded word lengths aggregate work can be O(C³). This is an exact reference
optimizer, not a linear-time interactive algorithm. Transformed states can grow
further when policies produce distinct future patch values; no unsound merging or
arbitrary truncation hides that cost. Counters expose states, merges, edges,
materializations, refusals, callbacks and peak retained states. The 1024-word witness
has 4,083 states and 524,800 materialized edges; it has no shaping/font callbacks.

### Tabs

A line that holds a tab is composed, as is one with a cluster of a space and another character. It
takes part in the exchange as an indexed one does (`tabs_read`, `src/paragraph_optimizer_fast.c`)
unless it keeps a space whose capacity is not certified. Such a cluster is as wide on every line. A
tab goes from where the text before it ends to the next stop. So at m the tabs of the line from i
advance as they do on every longer line from i. Only the last may not, where the stop it goes to
sets the text after it, which goes on, to its end, its middle or its first full stop. The composer
says so on the tab's run (`tab_open`, `src/line_compose.h`), and the line retires nothing until that
text has taken all of the tab's advance, as it has before it passes the line's end but at a centre
stop in the line's second half or a stop past that end, or until no more of it comes between the tab
and the full stop: on the page, more may, where the full stop is in text against the paragraph's
direction. Nor does a line retire whose letter spacing finds a pair at another level at its end than
in a longer line. At d the tabs of the line from m advance otherwise on the longer line, by nothing
at least: all they advance is added to s. Spaces and letters give the capacities beside a tab that
they give elsewhere, so those still add up. The oracle composes these exchanges too
(`tabs_of_longer_lines` and the mixed texts). `tabs_close_starts`
(`tests/paragraph_optimizer_capacity_cases.h`) counts the lines composed at 100 and 200 words, with
stops of each kind: no more in the longer text with a tab in its first line, and in proportion with
a tab after each word.

### First lines

What a line's measure is in a paragraph set free follows from its place
(`litryn_optimizer_line_place`): the paragraph's first line, one beside its drop cap, or any other.
Each place has one measure (`litryn_optimizer_place_measure`): the region's, the lane's or the
span's, less the paragraph's indent, for the first line less the first indent too, which may be
negative, and beside the cap less the cap's width. The end of a first line may be given as well
(`litryn_paragraph_flow.first_line_ends`). The uniform search takes all of them as it takes any
other line:

- **States.** Two states at one break part where their line counts differ and a line after one of
  them still stands beside the cap (`litryn_optimizer_counts_apart`). Past the cap they merge
  whatever their counts, so a cap adds states for its own lines only.
- **One search.** The lines before a mandatory break choose the place, and so the measure, of those
  after it. A paragraph with a cap or a given first line is therefore searched whole. No line
  crosses a mandatory break: every group before it closes there, and the lines after it start from
  its states as the exact search's do (`litryn_optimizer_line_from`).
- **A given end.** From the paragraph's start only the line to that end is looked at, overfull or
  not, and it retires nothing. It is composed and never read of the index: its styled text may end
  inside its run's word at a discretionary break, which the prepared boundaries do not join.
- **What a line hangs.** The certificate of an edge ([the interactive engine's](#interactive-safe-edge-engine))
  is the edge's own in every place. Beside the cap the search leaves out the allowance at the cap's
  side, as the line's own fitting does.

`tests/paragraph_optimizer_own_line_cases.h` draws paragraphs with caps, given first lines, lanes,
indents, line breaks, text of both directions and every adjustment (`own_lines_random`,
`--own-lines FROM COUNT` others). The reference build, the uniform search with and without its
retirement oracle, the complete traversal and a store's cold and warm builds set the same lines.
`own_lines_follow_the_text` counts the lines measured at 200 and 400 words: with a cap, a given
first line, line breaks beside a cap or lanes no more than a tenth above those of the plain
paragraph, and none composed but the given first line.

## Interactive safe-edge engine

`litryn_paragraph_optimizer_build` remains the exact reference algorithm.
`litryn_paragraph_optimizer_build_interactive` uses the same request/result and adds
an optional intrinsic spacing callback/context. The two traversals share immutable
candidate topology, scoring/tie arithmetic, state value equality and final publication;
the exact traversal and independent exhaustive small oracle remain regression controls.
The interactive traversal maintains explicit predecessor groups per mandatory segment.

A fast edge must select a shape-safe base opportunity, not SHY, with no incoming
RIGHT patch and original cluster-aligned endpoints. Every cluster in the range is one
character, or several of text (`litryn_typesetting_cluster_whole`): a ligature or a letter with its
marks, which no line's end or level (L1, L2) cuts. A cluster of a space and a mark on it, or of a
control among others, is composed. A space
embedded at another level than its Paragraph's is indexed only as
[embedded levels](#embedded-levels) allow. A tab's advance
depends on where its line starts, so a line holding one is composed ([tabs](#tabs)). These restrictions
are proofs of eligibility, not changes to candidate topology or admissible paths.

An inline object (LANGUAGE §5) is indexed as its box. Its width is the line index's
unit for its run (`object_width`, or a maths piece's rounded span), the advance
composition gives it; it is no word space, so the spacing policy gives it no capacity,
and it takes no glyph scaling: its run's expansion
certificate is a zero limit. `reuse_verify` checks it against ordinary analysis,
which asks no policy for it. Its height is its run's vertical certificate
([certified vertical metrics](#certified-vertical-metrics)). A space between two pieces of
inline maths (`math_gap`) is discarded by a soft break after it, as composition and
justification discard it: the index takes it as the line's suppressed suffix, apart from
ordinary spaces. A maths cluster holding stretchable spaces (`litryn_math_glue`) is, in
a justified paragraph, a capacity of its own at its cluster, TeX's
(`litryn_math_glue_capacity` at its run's size), as justification makes it an opportunity
of kind `LITRYN_SPACING_MATH_GLUE`, beside, never among, word spaces; a discarded gap's
goes with the suffix, as justification suppresses it. `reuse_verify` checks each selected
opportunity's capacity, maths' included, against the index's.

The private `litryn_flow_measure_range` query uses indexed signed run-fragment design sums and
ties-even Q31.32 scaling. It copies no display/glyph data, allocates nothing and runs no bidi. Each
row of the shaping holds what the clusters of each run in it advance together, summed when the row
is made (`litryn_shape_row_advances`), and what the runs that start in it are wide together, with
the letter spacing they ask for (`row_runs` in `lineflow_internal.c`), made when it is first read
and kept with the row. From these the engine places the rows of a paragraph when a query first
reaches it. It measures the runs that start in a row, and the clusters of a row, when one of them is
first read. So a search that resumes near an edit measures the rows beside it, however long the
paragraph is and however many runs it has (`measured_where_read` in `tests/test_lineflow.c`). A
cluster index stores the maximal ordinary U+0020 suffix; measuring the retained prefix reproduces
complete-fragment suppression, including signed/backtracking advances and size/font boundaries.
Explicit spaces, NBSP and wider clusters never become ordinary suffix spaces by inference.

`litryn_spacing_intrinsic_policy_fn` inspects only fast-indexed ORIGINAL spaces,
using immutable lower authority and space/logical/font/script/level/direction/metric
facts. It has no line identity or local ordinal. Its result is an independent pair
of certificates:

- `unsuppressed_valid`: for every candidate where this original space is internal
  or otherwise unsuppressed, ordinary policy succeeds and returns the same valid
  `capacity`, independent of candidate identity. If false, capacity must be all zero.
- `suppressed_valid`: for every candidate where this ordinary space belongs to the
  suppressed trailing suffix, ordinary policy succeeds and returns valid data.
  Numerical suppressed capacity is irrelevant, since it is never applied.

Neither certificate is inferred from the other. A line-dependent ordinary policy
must withhold the relevant certificate. Prefix counts locate uncertified internal
spaces and uncertified suppressed suffix spaces without scanning each line; an
affected edge uses exact evaluation while other eligible edges remain fast. Explicit
spaces are never suppressed. NULL ordinary policy has no callbacks or policy refusals,
so zero-capacity fast evaluation needs no intrinsic callback. A non-NULL policy with
no intrinsic callback uses whole-request exact fallback.

Each eligible original space is indexed once; checked capacity/certificate prefixes
reset at mandatory/Paragraph barriers. No candidate opportunity array is built. Per-
Paragraph mode reports FAST, MIXED_FAST_EXACT or EXACT_FALLBACK (the reference entry
reports EXACT_REFERENCE). Counters distinguish index calls, state certificates,
uncertified-edge fallbacks, fact queries and full materializations.

Unsafe, active-patch and uncertified edges use the shared exact composer and ordinary
spacing analyzer. Authored/automatic edges may use the certified preparation path below. The intrinsic callback is never
required to understand generated INSERTION/REPLACEMENT spaces or changed metrics on
selected exact fragments. No intrinsic replay callback exists for those fragments.
Their scoring and final replay already use authoritative ordinary policy.

Final plans always use normal composition/bidi and justification. `reuse_verify` checks
aggregate score facts and each unsuppressed original space on a selected fast line
against its cached capacity, including adjustability. Equal totals cannot conceal
swapped individual capacities. Ordinary final justification calls and validates the
policy for selected suppressed spaces, providing concrete verification of their
certificate; no numerical equality with intrinsic capacity is required. For unselected
fast candidates, the explicit certificates authorize omitting those ordinary calls.

Malformed certificates produce INVALID_INTRINSIC_POLICY with no result. Ordinary
INVALID_POLICY makes an exactly evaluated candidate unusable; alternate paths remain
available. Operational errors from either callback are fatal and preserve the caller
report. Claiming certification without satisfying its guarantee violates the callback
contract. In verification a selected capacity mismatch returns operational INVALID_ARGUMENT.

Unequal-measure search retires no predecessor merely because minimum width exceeds the
measure: overfull edges are still legal and badness is capped, so even positive monotone width
cannot establish score dominance. Signed advances and suffix suppression add
further obstacles. [Width retirement](#width-retirement) states the fit-first exception.
Transformed endpoints retain all relevant predecessors. At a mandatory segment endpoint, the first feasible
complete path supplies a score bound. A predecessor with strictly greater cumulative
score can skip further scoring because all additions are nonnegative. Required
ordinary-policy edge evaluation still happens first: even a losing candidate can
produce an operational failure. Equal-score states remain, preserving every tie rule.
Earlier destinations are not pruned, which
also preserves reference state-creation ordering.

Safe prose retains O(C²) lightweight candidate queries (O(log N) range endpoint
lookup), O(N) cluster/space indexing and O(C) compact safe states. It eliminates
O(C²) transient artifacts and their approximately O(C³) material traversal. There
is no per-safe-query allocation, copying or bidi. Counters distinguish fact queries
from full materializations, intrinsic calls, bound pruning and final replay.
Difficult Liang edges still require exact transformed evaluation; there is no
width approximation, beam search or claim of linear overall optimization.

### A line from its two ends

A search tries a line from every open start to every end it reaches: in prose some fifteen starts an
end. All that the index and the prepared patches tell of a line follows from its two ends. So each
open start keeps what all its lines have in common (`line_start` in `paragraph_optimizer_fast.c`)
and each end what all the lines to it have (`line_end`), read when the first line asks for it, and
`line_between` works a line out from the two. It is the one such calculation, whatever stands at
either end: the text itself, or the patches of a break in it.

- **A start** follows the rest of a broken word or none. The rest is a
  [compact RIGHT patch](#compact-incoming-right-prefixes), or is
  [proved to be the text itself](#original-identity-patch-reuse): its lines then are the text's own
  from where the rest starts.
- **An end** has its break's LEFT patch, prepared when the first line asks for it, or none; without
  one a soft break drops the spaces before it.
- **Width.** One side of a stretch of text (`litryn_flow_side`) is the run there, the run's design
  units up to it with a joined patch's glyphs among them, what the run has beyond it, and the width
  of the whole runs. The width between two sides (`litryn_flow_between`) is one rounding where they
  are in one run, and otherwise two rounded parts and the whole runs between: the flow index's own
  range queries are that difference too. Capacities and certificates are the difference of the space
  points at the two ends.
- **Policies.** What an edge hangs is asked once a start and once an end, for it follows from that
  edge's cluster alone; only where one cluster is both edges is it asked with both, and once a line
  where [embedded text](#embedded-levels) at an end leaves its edge to the whole line. What glyph
  scaling gives a patch's groups is asked once too, but for the group that the patch shares with the
  text beside it, which is another on each line. Between its first and its last run a line's runs are
  whole, and what scaling gives them is the difference of two sums (`scaled_run`), so the work of a
  line does not follow how many runs it holds.
- **Whether a line has these ends** (`sides_meet`). A break's patch is the same on every line of its
  segment that starts before it. After the rest of a word it is so where shaping it anew reaches back
  as far as it did: to its run's start (`left_floor`), where the rest ends there or earlier; else to
  the rest's end, where that is its line's start or a place the text may be shaped apart. A line that
  has not these ends is composed.

What is kept is the search's own and goes with it. The retirement oracle composes each line worked
out so and finds the same facts; `lines_from_two_ends` holds that, and that what an edge hangs is
asked once a side in each pass.

## Embedded levels

Text against its Paragraph's direction (Latin in a `direction: rtl` Paragraph, Hebrew
in an `ltr` one) is embedded one level above the Paragraph. Each run of its shaping has one level,
by which a line is ordered (`litryn_flow_bidi`); the only line-dependent rule, L1, resets
whitespace ending a line (or before a segment separator) to the Paragraph's level. So:

- an original space at another level stands at its own level inside a line and at the
  Paragraph's at a line end. The index asks its intrinsic spacing certificate at both
  and certifies it only when the two are equal; otherwise lines holding it are composed;
- a prepared patch at one level other than the Paragraph's is indexed as a base-level
  one, its clusters ordered by its own level's direction, and an original-identity RIGHT
  prefix may hold such a level;
- a line hangs what stands at its two sides, which with embedded text at an end need not be
  its first and last cluster. `line_edge` finds each from the levels, a run at a time: the last
  piece in the Paragraph's direction, where that is embedded the first of the stretch around it
  above the Paragraph's level, and so on up. Where a cluster at the Paragraph's level parts the
  line, each side's edge follows from that side alone; else the edges are read for that line. L1
  resets what ends a line, and what only invisible controls part from its end, and stops at a
  letter, so a line whose embedded end is the rest of a word alone, or a patch with a space or a
  control last, is composed;
- desired spacing follows the text's own order at any level, and so does adjustable letter spacing:
  it joins neighbours of one level, in that level's physical order, and a change of level parts them
  ([Letter spacing](TEXT_COMPOSITION.md#letter-spacing)). A line where L1 gives an embedded cluster
  that it keeps (an explicit space at its end) the Paragraph's level is composed. A patch at an odd
  level (Hebrew set right to left included) holds its clusters in physical order, its dropped spaces
  first; both read its first and last logically, as they read the original text beside it.

A patch stays within one typesetting run (its floor and ceiling are its run's bounds), and
typesetting ends a run at every level change; a replacement is shaped at that run's level too. So
a patch stands at one level, which `one_level` asks of its display's runs.

Measured (2 December 2026, Tinos 10pt, 4in, justified or start-aligned, hyphenated):
2000 words of long-word Latin prose set `rtl` compose in 0.9 s, as `ltr` does; a story of ten 100-word such paragraphs
in 0.3 s; 2000 words of Hebrew with a Latin word or two-word phrase in every ten in
0.2 s in either direction. Before, `rtl` Latin refused at about 40 words and the mixed
text at 1000 (`tests/direction_capacity.mjs`; `embedded_level_spaces` and the prefix
matrix's right-to-left Latin case in the optimizer tests compare with exact search).

## Certified discretionary preparation

`litryn_paragraph_optimizer_build_interactive(allocator, request, options, report)`
accepts optional `litryn_paragraph_interactive_options`. Its independent callback/context
pairs are `spacing_intrinsic` and `discretionary_intrinsic`; NULL options certify nothing.
The private value-only `discretionary_certificate.h` defines candidate-invariant facts
and three results: UNCERTIFIED, CERTIFIED_UNAVAILABLE and CERTIFIED_TRANSFORM. It exposes
Paragraph/boundary/trigger/word identity, immutable logical text, adjacent runs and
languages, never physical start, floor or incoming prefix. No language-specific mark
is built into the engine.

A certified transform promises ordinary-policy success, availability and identical
logical ranges/display bytes for every covered compatible no-prefix request in the
mandatory segment. Unavailability promises successful `available=false`; its strict
applicability bound is `line_start < trigger_start`, since there is no shaped LEFT
splice. Uncertified candidates remain exact. Returned transform bytes are copied
immediately, before resolver/shaper callbacks. Invalid certificate enum values are
operational INVALID_ARGUMENT; operational certificate errors are fatal. Malformed
transform ranges or bytes receive the same semantic validation as ordinary transforms
and cause exact per-edge fallback after canonical refusal.

A boundary's admission (`admission` in `line_discretionary.c`) reads no opportunity but its
own and the one its line starts at. No mandatory break stands between the two and none before the
text the patch reads on into, since a run's context ends at a hard break. Each candidate's
preparation starts at its segment's start, so a scan there would make a paragraph's preparations grow
with the square of its length.

Composition owns each opaque operation-local prepared boundary. At most one canonical
preparation is attempted per reached certified candidate, using segment start and no
incoming prefix. It shares all ordinary discretionary transform/EGC/font/shaper/splice
validation. Canonical semantic refusal does not prove another predecessor unusable:
those edges use exact evaluation. Only explicit certified unavailability is reused
as semantic refusal.

Storage follows the search one paragraph at a time. The fast index holds the
current paragraph's single cluster interval. One walk records space certificates,
mandatory boundaries, the last cluster with a negative glyph, the last that is embedded or not
whole, the last at the Paragraph's level and what a line ending there would reset. A range
therefore needs only its end to check these conditions. A query that includes
suppressed spaces in the glyph check uses the end before suppression.

Fitting, tracking and prepared spaces share the original cluster records. The
first reader fills a record in storage reserved for that paragraph. Only adjustable
tracking needs the totals for adjacent pairs. The bound for retiring a start needs
the widest original cluster even when the search resumes near the end. Each run
has one scale, so its largest absolute design advance gives that width with the
ordinary measurement and rounding. An inline object has its own run.

The next paragraph reuses the storage blocks. Leaving a paragraph keeps the
prepared boundaries its selected path uses and each adjustable space's capacity
for the final check (`points_release` in `paragraph_optimizer_fast.c`).
A rewind into an earlier paragraph builds its points again.

The flow engine sums the fixed letter spacing and the desired spacing of the clusters that the
search reads (`spacing_of` in `lineflow_internal.c`). Each of its points holds the sums from the
first of them on, so what a line takes is a difference of two. The points go on with the search and
begin again where it goes on elsewhere. Whether a run asks for letter spacing is read from the
paragraph's rows when a query first reaches it. One where none does, without desired spacing, has no
points and reads none of its runs. Every discretionary build of one composition
evaluator stages in one working storage (`litryn_line_discretionary_scratch`), and each result and
each prefix signature is one allocation.

A transformed edge uses compact facts only when:

- it is the same authored-SHY or automatic candidate, within its mandatory segment;
- `line_start < prepared_left_start`; incoming prepared prefixes additionally
  require the independent bounded-floor certificate and `prefix_end < LEFT_start`;
- the LEFT prefix splice and RIGHT splices are certified;
- the LEFT patch has visible clusters and nonempty replacement text, its spaces (if any)
  proved original (below);
- original middle endpoints, whole clusters and unsuppressed original-space capacity
  certificates satisfy the existing safe index.

Absent certification, unsafe UAX, equal/later start, canonical refusal, empty
LEFT/replacement, any LEFT U+0020, uncertain splice topology or uncertified middle
spacing all use exact evaluation. No BOT-equal-start variant, generated-space compact
scoring, direct patch joining or unsafe-prefix cache exists.

The strict start rule preserves BOT and retry/context requests; see
[discretionary shaping](TEXT_COMPOSITION.md#discretionaries). Floor is
`max(line_start, adjacent_run_start)` with no incoming prefix, and cannot pass the
prepared splice. A prepared patch stands at [one level](#embedded-levels), so L1/L2
cannot split a patch cluster; candidate bidi remains unnecessary.

Natural width is exactly `measure_range(line_start, LEFT_start) + LEFT_advance`,
with the existing independent fragment rounding. Effective natural equals natural:
the visible non-space LEFT patch prevents original-middle suffix suppression, and
contains no spacing opportunity itself. Only **unsuppressed** original-space
certificates are needed for middle capacities. There are no per-edge policy calls,
allocations, glyph/display copies or bidi calculations on this path.

The immutable RIGHT prefix is retained into destination states. Its reference-counted
owner also keeps the patch pair alive; future equality compares the existing normalized
value signature, with pointer identity only a fast path. Simple prepared prefixes
can use the compact incoming path below; what an exactly composed line leaves is its break's
prepared prefix where the two are equal, and remains exact elsewhere.
Prepared boundaries last for their paragraph's search and are no part of a result.

The final composition calls ordinary policy and shaping for each selected line that ends at one.
Justification supplies ordinary spacing. `reuse_verify` compares the widths, capacities and
suppression, including each original space. It also asks for the break of each line that a search of
this build found, while its boundary stands (`litryn_optimizer_break_verify`): the ordinary policy
request is made through the shared discretionary inspector, for the line's start and its actual
floor, and its availability, both logical ranges and both byte sequences are compared. A mismatch
returns INVALID_ARGUMENT atomically.
No intrinsic spacing request is made for generated spaces on exact lines.

## Compact incoming RIGHT prefixes

Composition caches prefix facts once: explicit origin, range/width, visible/run/cluster
counts, suffix safety, any U+0020, mapping topology and constant-level bidi
association (the Paragraph's level, or an [embedded](#embedded-levels) one). Only
**prepared discretionary** origin is eligible; exact discretionary and reconstruction prefixes
remain exact. A line that had to be composed (one holding the ends of two broken words and nothing
between, say) ends as any other line at its break does: its RIGHT is that break's prepared one, made
for it where no other line asked for it, wherever the two are equal by value
(`litryn_optimizer_own_rest`). So paths that merge at a break, which compare by that value, have one
RIGHT among them, and whether the lines after it are indexed does not depend on which of them is
best. A value equal to no prepared one stays exact.

[One calculation](#a-line-from-its-two-ends) combines optional prefix width, exact original
middle range and optional prepared LEFT width. For safe base endpoints:

```
natural = RIGHT_width + measure_range(RIGHT_end, visible_end)
effective = RIGHT_width + measure_range(RIGHT_end, retained_middle_end)
```

Only soft wraps suppress an ordinary-space suffix. Original unsuppressed capacity
and suppressed-policy-validity certificates apply to the appropriate middle ranges.
HardBreak, Unicode forced and Paragraph-end lines retain existing ragged semantics;
terminal forced separators also publish their required empty continuation record.

For prepared destinations:

```
natural = effective = RIGHT_width + measure_range(RIGHT_end, LEFT_start) + LEFT_width
```

The middle must be strictly nonempty. The non-space-ending LEFT prevents trailing
suppression, so only unsuppressed middle certificates are needed. A patch's spaces
(an incoming RIGHT one can end in a space where its run does, as a space between Latin
and Hebrew text in a left-to-right Paragraph ends the Latin run) each lend their
original unsuppressed certificate when proved the original request (Original-identity
patch reuse); a RIGHT patch holding one also needs its line to keep text after it. Incoming storage is borrowed; the next boundary's RIGHT
is retained normally. Search can therefore consume A.RIGHT into B, then B.RIGHT
into C without constructing intermediate candidate lines.

`bounded_floor_valid` is independent of no-prefix certification. It promises ordinary
successful availability and identical transform bytes/ranges for every covered
admissible floor strictly before LEFT (trigger start for certified unavailable).
Composition's shared helper uses discretionary admission to validate candidate scope,
EGC/concat floor, mandatory barriers and BOT equivalence. After a rest that ends before
LEFT's run, its shaping reads back to that run's start, as on any line that starts earlier. An
equal/later floor, direct patch joins or missing certification remain exact. With
`reuse_verify` each selected prepared line's break is compared with ordinary policy's at its
actual explicit floor. Equal-width but different-byte lies fail atomically.

Other exact fallbacks: prefix origin not prepared, no visible prefix, a U+0020 not
proved original or ending its line, unsafe suffix, invalid start/end/cluster topology, empty logical
line, unsafe destination, uncertified destination, LEFT empty/space restriction, and
missing middle cluster/capacity/suppression certificates. Generated spaces never
reach intrinsic spacing. No candidate bidi, glyph/display copying, per-query allocation
or callback occurs on an eligible compact edge.

There are still O(C²) candidate fact pairs in ordinary fixtures. Shared admission
also validates the bounded base-opportunity interval; no linear-time or strict
constant-time total edge-processing claim is made. No path is dropped heuristically.

Current reproducible real `en-us` work ("full" means transient whole candidate line):

| Fixture | Candidates | Uncertified full | No-floor-certificate full | Bounded full | Preparations | Prefix safe / prepared | Bounded allocations |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordinary 64 | 64 | 0 | 0 | 0 | 0 | 0 / 0 | 187 |
| Ordinary 256 | 256 | 0 | 0 | 0 | 0 | 0 / 0 | 239 |
| Ordinary 1024 | 1024 | 0 | 0 | 0 | 0 | 0 / 0 | 291 |
| English prose 64 | 76 | 846 | 66 | 0 | 12 | 360 / 66 | 635 |
| English prose 256 | 306 | 14,075 | 1,225 | 0 | 50 | 6,350 / 1,225 | 1,902 |
| Dense English 64 | 192 | 16,448 | 11,912 | 0 | 128 | 4,160 / 8,128 | 4,321 |
| Dense English 256 | 768 | 262,400 | 195,080 | 0 | 512 | 65,792 / 130,816 | 16,663 |

Dense 256 bounded search makes zero ordinary discretionary-policy calls, 1,024 shaper
calls and 2,048 resolver calls, all for canonical preparations. Prose 256 uses
zero / 100 / 200 respectively. Final ordinary replay is separate. Exact reference
materializations remain 295,296 and 46,971. Ordinary 1024 retains 524,800 safe queries,
1,023 intrinsic calls, 4,083 states and no incoming queries or candidate artifacts.
Example GCC Release dense-256 times are 9.97 / 8.90 / 8.73 / 0.25 seconds for exact,
uncertified, no-floor-certificate and bounded paths; prose-256 times are
1.12 / 0.33 / 0.06 / 0.04 seconds. Timings are informational only.

## Integer scoring

All lengths/capacities remain Q31.32 inches. For a soft line, demand is measure minus
effective natural width. Positive demand uses stretch; negative demand uses shrink.
For a final/forced line, nonnegative unused space has zero badness and DECENT
fitness. Excess width is still scored against shrink capacity. Final justification
retains its existing ragged final/forced policy; this scoring capacity does not
silently apply variable adjustment to those lines.

With nonzero demand magnitude R and matching capacity K, compute
`q = floor(R * 65536 / K)` using the portable product/divisor helper, then
`badness = floor(100 * q³ / 2^48)` while that is below 10000.
Zero demand gives zero. Below five, q is below 327680 and `100*q³` is below 2^64.

**Saturated lines.** The cubic reaches 10000 first at q = 304192
(`LITRYN_PARAGRAPH_SATURATION_RATIO`, a ratio of about 4.6416). A line at or past it, or with zero capacity, is saturated. Its
saturation demand is `S = ceil(K * 304192 / 65536)` (zero when K is zero), the least demand at
which the cubic saturates, and its badness is

    10000 + min(90000, floor((R - S) * 90000 / T))

where T is the line's fitting target (90000 added when T is zero or less), so
`LITRYN_PARAGRAPH_BADNESS_MAX` is 100000, reached by a line whose demand beyond saturation is
its whole target. Why this band:

- **Continuous.** At R = S it is 10000, where the cubic ends, and it rises with every unit of
  demand: no layout jumps in cost as a line crosses saturation, and no two saturated lines that
  leave different amounts of their measure empty tie (TeX's flat 10000 ties them all, and the
  search then took the earliest break among equals: "The hyphenated style" alone above a full
  last line).
- **Steep.** A line's demerits are `(line penalty + badness)²`, so a line left half empty beyond
  saturation (badness 55000) costs about thirty lines barely past saturation, and one left all
  but empty about a hundred. A paragraph that no layout sets within its tolerance therefore
  spreads its shortfall over several loose lines instead of leaving one line holding a fragment.
  A narrower band (10000 to 10999, once) let one line of `wa-` in 33mm lanes of 8pt Tinos cost
  less than two slightly loose lines, and the search, exact under it, chose it; the top is set
  where three lanes of about 15mm of the same text hold no fragment line either
  (`tests/composition_pipeline_checks.h` `saturated_lines_spread`).
- **Bounded.** The badness fits 32 bits and a line's demerits about 10^10, so the sums stay far
  from 2^64 and are checked.

A break penalty weighs against the band as against any demerits: one that outweighed a line
barely past saturation need not outweigh a line left mostly empty. No floating point, compiler-wide integer or saturating score arithmetic is used.

Fitness is DECENT through half capacity; larger shrink is TIGHT; stretch through
capacity is LOOSE and beyond it VERY_LOOSE. Zero matching capacity with nonzero
demand gives TIGHT or VERY_LOOSE. Caller parameters determine:

- `(line_penalty + badness)²`;
- squared authored or automatic discretionary penalty (ordinary/unsafe/mandatory
  endpoints have zero break penalty);
- adjacent-fitness demerits when fitness differs by more than one;
- double-discretionary demerits when a line and the one before it both end in a hyphen
  (an authored or automatic discretionary, or a written `-`, U+2010 or en dash at a soft wrap);
- final-discretionary demerits when the second-last line ends in such a hyphen.

The state's discretionary bit is that hyphen ending, set by the break alone.

Every addition/square is checked u64 arithmetic; overflow returns LIMIT. Actual
justification stays within hard capacities. Selected score records expose natural
and effective widths, stretch/shrink, suppression, residual at capacity, fitness,
badness and line/cumulative demerits. The residual is a scoring fact; ragged final
justification remains separately available in the ordinary child result.

## Replay, ownership and proof

After choosing predecessor chains, the optimizer replays the complete plan once,
then calls ordinary justification. The child services check their inputs and the optimizer
checks their line counts. A certificate promises the ordinary policy's answer throughout the
search. Only `reuse_verify` compares the two. This control also works without a reuse store. It
compares every selected line's vertical metrics, widths, stretch, shrink, suppression, adjustments,
final advance and overflow with the search. Of each line that a search of this build gave its values
(`fast_selection`), in regions or not, it checks individual certified opportunities too: its spaces,
the glyph scaling of the text it keeps as it was shaped, the letter spacing of its pairs and the
break it ends at. A mismatch fails atomically with INVALID_ARGUMENT. Glyphs, clusters,
display bytes and mappings use the existing composition-owned representation.
Automatic INSERTION retains a zero-length logical anchor; REPLACEMENT identifies
real consumed word bytes. Provenance continues through itemization mappings.

All owned state, candidate patches and partial children use the caller allocator.
Operational failure leaves the complete report untouched. Semantic failure publishes
no result. Intermediate patches do not become a final lifetime dependency. No lower
result, glyph metric, logical text or authored source is mutated.

Tests include exhaustive small complete-path enumeration against planned composition,
greedy differential output, global-vs-greedy selection, penalties, portable badness,
unsafe width changes, RIGHT insertion spacing, exact prefix equality, terminal
synthetic lines, malformed plans, semantic refusals, nondeterministic replay,
allocation failures, detached source/CST, locality and canonical native/Wasm values.
See [VALIDATION.md](VALIDATION.md).

The optional [compiled Liang provider](TEXT_COMPOSITION.md#liang-patterns) now supplies audited
US English/Danish candidates through the existing generic provider boundary. Its
real-data integration uses the same unchanged scoring and discretionary machinery.
The exact implementation remains the correctness oracle. The editor always uses
interactive optimization; Liang runs only when the document's `hyphenation` selects it. Real-data
work counters isolate remaining incoming-prefix, BOT-sensitive, unsafe and spacing-complex
costs. Further optimization needs separate proofs. Synthetic expansion is independently available above justification and explicitly available to paragraph scoring. Fixed-line tracking and protrusion remain independently available above expansion. Tracking-aware scoring consumes the same fixed-line semantics; Paragraph-local baseline geometry and continuous Paragraph block flow are available downstream; fixed-extent pagination is available downstream.

The standalone [font-expansion layer](TEXT_COMPOSITION.md#glyph-scaling) derives bounded synthetic horizontal
scales from immutable fixed-line justification. It consumes the residual word
spacing leaves, groups retained measurement fragments across final bidi runs, excludes
suppressed clusters and publishes exact rational transforms without glyph mutation.
The paragraph optimizer can explicitly consume the same capacities and owns an ordinary
final expansion child when its expansion policy is supplied. Expansion takes each
adjustment first and counts in every line's fit ("Expansion-aware fit and replay"), with
an explicit caller-controlled expansion demerit multiplier. NULL policy retains previous selection,
scoring and compact-search behavior. The optional [margin-protrusion layer](TEXT_COMPOSITION.md#optical-margin-alignment) consumes tracked lines as
physical-edge optical metadata. Protrusion preserves logical advances; paragraph scoring
remains unchanged. The fitting allowance a line's target gains is its edges' hangs: both on a
justified line, otherwise those of the edge it is aligned to (`litryn_optical_fitting_edge`: its
start, its end, or both of a centred line), the same in a line's own fitting and in the index's
fitting certificate. An edge's amount comes from the paragraph's `protrusion-amounts` table where it
lists the edge cluster's one scalar for that side, then from its face's own `lfbd`/`rtbd` data for
its outermost glyph where the face lists it, read once per face before composition, otherwise from
microtype's table; the certificate's edge clusters carry their outermost glyphs, so the index asks
nothing more of the font. First-line words and paragraphs' keys carry the table's digest, so a
changed table never takes a stored plan.

`LITRYN_BUILD_TRACKING=ON` requires FONT_EXPANSION and links only
`litryn::font_expansion`. [Tracking](TEXT_COMPOSITION.md#letter-spacing) consumes post-expansion
residual through additive physical-neighbor adjustments on soft lines. Suppressed
clusters break adjacency; unsuppressed spaces remain policy-controlled neighbors.
Tracking deltas, word-space deltas and expansion scales are separate geometry.
`LITRYN_BUILD_MARGIN_PROTRUSION=ON` requires TRACKING and links only
`litryn::tracking`. Its logical advance is the post-tracking width; its glyph bound
remains expansion-only. Final bidi visual order supplies physical
LEFT/RIGHT edges; suppressed spaces are excluded, while final/forced lines remain
eligible. Caller allowances are absolute Q31.32 values bounded by expanded edge
geometry. Optical advance never replaces logical advance; this service performs no positioning.
Run `python3 tools/validate.py tracking` and `python3 tools/validate.py margin_protrusion`
for focused validation. Protrusion never changes paragraph break selection.

## Tracking-aware fit and replay

`tracking_policy` / `tracking_user` use the ordinary fixed-line tracking callback.
NULL preserves expansion-only and legacy behavior, work and allocation structure;
no tracking index or selected tracking records are created. The exact optimizer
remains exhaustive. Its tracking-enabled candidate path builds ordinary expansion
through a private view builder, including proportional distribution and exact scales,
then ordinary tracking over the candidate's final visual clusters. Expansion policy
is called once per fragment, not once for scoring and again for tracking. Tracking
policy semantic refusal discards the candidate, allowing another complete path.
Operational callback, allocation and arithmetic errors abort atomically, including
errors from candidates that would lose on score. Expansion-only evaluation retains
its allocation-free fragment visitor when tracking is disabled.

For demand magnitude R and matching word-space, expansion and tracking capacities
S, E and T, consume E, then S, then T. Fit capacity is S+E+T. Checked sums feed the
existing integer cubic badness and fitness thresholds.
If tracking applies A, its badness is `badness(abs(A), T)` and its additional cost
is that value times caller `tracking_badness_demerits`, with checked multiplication.
Unused tracking costs zero. Existing expansion/discretionary/fitness costs are
independent. Final/forced lines have no expansion or tracking capacity and retain
ragged semantics.

`expansion_lines.post_residual` remains the residual before tracking. Parallel
`tracking_lines` publish capacity, applied amount, post-tracking residual, badness
and demerits. Final replay owns ordinary composition, justification, expansion and
tracking children, destroyed in reverse order. Search never duplicates final tracking
distribution. `reuse_verify` checks widths, spacing adjustment/residual, expansion capacity/
applied/residual and tracking capacity/applied/residual. Downstream protrusion can
consume the owned tracking child directly; optical allowances never enter scoring.

## Certified physical tracking pairs

Interactive options optionally supply `tracking_intrinsic` and its user pointer.
Without it, a tracking-enabled request uses exact reference traversal. The intrinsic
pair request includes immutable display/provenance/font/shaping facts and the level and
direction at which both clusters stand, but no expansion scale or expanded width. Certification
promises ordinary policy success and identical valid capacities for those physical
identities under **every valid expansion scale**. An uncertified response must have
zero, nonadjustable capacity; it means exact evaluation, never zero flexibility.
Malformed certificates are INVALID_INTRINSIC_POLICY; operational errors are fatal.

Original cluster eligibility additionally requires whole clusters
(`litryn_typesetting_cluster_whole`) and exact cluster boundaries. A pair is of two neighbours in the
text at one level: in physical order the first stands left at an even level and right at an odd one.
Two at different levels are no pair, add nothing and need no certificate. Rule L1 can give two
neighbours the Paragraph's level at a line's end ([Embedded levels](#embedded-levels)). A policy lets
them shrink by no more there than at their own, so a pair's shrink bounds that of every line that
holds it.
A Paragraph-local adjacent-boundary prefix index certifies original pairs once and
answers retained-range totals/uncertified counts without pair scans. Portable two-limb
unsigned prefix sums may exceed one layout unit: only the actual queried line total
is narrowed with overflow checking. Ragged suffixes and mandatory segments cannot
create a setup-only capacity overflow. Mandatory
separators and unsupported clusters are barriers. The existing retained suffix proof
excludes suppressed clusters; no adjacency bridges across them.

Only tracking-enabled preparations lazily cache neutral cluster descriptors and
proved physical sequences in composition-owned immutable patch storage. Internal
LEFT/RIGHT pairs are certified once and aggregate capacities cached. The optimizer
combines optional RIGHT prefix, original middle and optional LEFT patch in the text's
order, adding at most two cross-pair certificates per
query. Those calls are counted separately from original-index and internal-patch
calls. Empty clusters, embedded ones that L1 gives the Paragraph's level in that line, any
uncertified internal/cross pair and all prior
compact ineligibility rules fall back exactly. Direct patch joins remain exact.
There is no candidate glyph/display copying, allocation or bidi on certified queries.
O(C²) lightweight queries remain; no linear-breaking claim is made.

After ordinary final tracking, `reuse_verify` compares the physical pairs on each
newly selected compact line in published order. Reconstructed intrinsic requests must certify and
match adjustable/stretch/shrink individually. Swapping capacities while preserving
totals still fails with INVALID_ARGUMENT and unchanged caller report. Ordinary
fixed-line policy remains final authority.

The optional [line baseline geometry](TEXT_COMPOSITION.md#line-geometry) service consumes completed margin
protrusion. The current geometry order is composition → word-space justification →
font expansion → tracking → margin protrusion → line baseline geometry. Required
caller font ascent/descent and Paragraph struts determine typographic boxes in
Q31.32 inches, positive downward from a separate zero origin for each Paragraph.
Horizontal logical/optical advances, glyph geometry and paragraph scoring stay
unchanged. Empty lines retain positive strut boxes. It keeps the
[space before and after a paragraph](PUBLISHING.md#the-space-between-paragraphs) with its lines.
Enable `LITRYN_BUILD_LINE_GEOMETRY=ON` with MARGIN_PROTRUSION and its lower chain; the target links
only margin protrusion.

The optional [fixed-extent pagination service](PUBLISHING.md#fixed-extent-pagination) consumes line geometry only.
`LITRYN_BUILD_PAGINATION=ON` requires LINE_GEOMETRY; no optimizer or backend dependency
is introduced. It losslessly partitions the complete flow into positive-down,
page-local Q31.32-inch logical content frames. Spacing is retained even when it
creates blank pages. Physical lines remain atomic: cutting nominal boundaries snap
to the line start, and oversized lines receive one overfull page. Baselines and
line intervals are translated, never recomputed. No reflow, page margins, keep or
widow/orphan rules, horizontal scoring changes or glyph positioning occurs.

## Source-owned editor policy

The common text-layout coordinator calls the interactive service for every
paragraph-wide composition, including documents without a
composition record (start, no automatic hyphenation), and selects fit-first (overflow first,
then demerits, in tolerance passes) for every paragraph on every host. Its spacing
callback and intrinsic certificate share actual natural-advance percentage arithmetic.
It borrows optimizer-owned composition/justification; no operational failure selects
greedy output. The exact entry remains
the independent oracle. See [TEXT_COMPOSITION](TEXT_COMPOSITION.md#scoring) for the current
scoring constants, overfull limitation, ownership, limits and unfinished mechanisms.

## Document policy integration

An optional per-line fitting callback is shared by exact candidate justification and
selected replay. Scoring consumes that line's target; selected records retain target,
left/right allowances and fitting flags, checked by `reuse_verify`. NULL fitting
retains the request-wide scoring contract. An optional fitting intrinsic certificate
admits a line's two edge clusters, at any level, after suppression, in a nonbacktracking line whose
order is proved ([embedded levels](#embedded-levels)).
Original ranges and compact prepared LEFT/RIGHT clusters share that index.
Nonbacktracking means every glyph's x advance is nonnegative, not merely a
nonnegative cluster sum. Prefix counts include the suppressed suffix because
ordinary fitting inspects it too; optical edges still exclude suppressed clusters.
Prepared pieces retain the same glyph-level predicate. Unproved candidates run
ordinary fitting even when they would lose; selected replay cannot replace this
operational-error obligation. Unknown
or withheld cases remain exact.
The product callback uses the same immutable punctuation table as ordinary fitting. Optimizer-owned
expansion/tracking children remain the final adjustment authority in the editor route.

The owning source/profile contract and remaining acceptance are in
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#settings-and-defaults).

## Original-identity patch reuse

The interactive coordinator may retain an operation-local ORIGINAL identity proof
on a RIGHT prefix. It proves exact bytes, one shaping/measurement fragment,
cluster/glyph geometry, one native level and unchanged source-independent policy
requests. It keeps the real prefix and future floor; a line after it is measured from
the prefix's start, one group with the text after it. Prepared LEFT spaces require exact original request identity
and the original unsuppressed spacing certificate; generated/changed or trailing
patch spaces stay exact (a RIGHT patch's last space is admitted where its line keeps
text after it). This proof runs for every prepared patch that carries a space, including spacing-only requests without tracking or optical fitting. Ordinary replay remains authoritative. See
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#within-preparation-reuse) for the finite proof and
outgoing reconstruction contract. This is not cross-revision caching.

The separately optional `reconstructed_spacing_intrinsic` entry admits actual
shaped ORIGINAL-space metrics, including changed suppressed suffixes. A retained
ordinary reconstruction owns both patches. Reuse holds a line's actual start and
incoming floor to the admission's rules: both must precede its LEFT start, and canonical
success must have required a concat-safe join above its original line floor or have reached its
run's start, where the probes of every such line end (a space after a bold word or an inline
object begins a run).
This preserves retry probes and BOT/EOT flags without normalizing floors. With `reuse_verify` the
selected request reconstructs again and every patch, cluster and glyph field is compared. Each
preparation and verification consumes a materialization. NULL preserves the old generic route. The
text layout gives it for every
paragraph, ragged or justified (a ragged paragraph's spaces certified fixed): width retirement
discharges an exchange at such a break only through its prepared patch and otherwise searches
again without retirement, evaluating each such break from every earlier start, so a ragged
paragraph of 200 words whose spaces kern with the next letter (Tinos kerns " W") ran out of
materializations while only documents holding a justified paragraph prepared them
(`tests/kerned_space_capacity.mjs`: 200 to 2000 words, 1.5in to 4in, start, centred and
justified, with and without hyphens). The implementation proof,
callback guarantees, local fallbacks and independent oracles are in
[TEXT_COMPOSITION](TEXT_COMPOSITION.md#outgoing-reconstruction-equivalence).

## Overflow-first selection

Selection is fit-first, the one ranking: it compares checked total positive actual inline overflow before the existing demerit, automatic
break, discretionary break, line-count and deterministic tie ordering. Overflow uses
ordinary spacing/expansion/tracking and optical targets; unused final/forced shrink
does not reduce it. Roots, mandatory summaries, state dominance and endpoint bounds
retain both objective components. The strict endpoint bound runs after required
candidate policy work, preserving failures on losing candidates. `reuse_verify`
checks final advance and overflow. No width cutoff, beam search or greedy fallback
is introduced. `litryn.paragraph_optimizer_quality` uses an independent exhaustive
path oracle.
See [TEXT_COMPOSITION](TEXT_COMPOSITION.md#reuse) for the reuse bounds and controls.

## Tolerance passes

The optimizer totals overflow, automatic hyphens and paragraphs beyond tolerance as it outputs
each paragraph, including one restored from its plan. A group retry removes that suffix's
contributions, including overflow carries. Only the final total can exceed the reporting range.
The first paragraphs beyond tolerance are indexed up to the diagnostic limit. Layout uses a line
of each to find its current origin: its first that overflows, for warning 4043, or else its first
beyond tolerance, for 4040.

A paragraph is never refused for the work its search takes. Feasibility is a tolerance taken
from settings the document already has (`litryn_paragraph_tolerance`, scored by
`litryn_optimizer_score_line`):

- A justified soft line (and a `full-justify` last line) is WITHIN when the stretch it needs is
  at most what its ranges give (word spacing to its maximum, then glyph scaling and letter
  spacing where set), WIDENED when at most twice that, else BEYOND. Shrinking within the ranges
  is WITHIN; past them the line overflows.
- A ragged soft line is WITHIN when it leaves at most its rag zone empty, WIDENED within twice
  it, else BEYOND. The zone is `hyphenate-zone` where set, else a quarter of the line's measure.
- A line that overflows is BEYOND. A ragged last or forced line, and an empty line, are WITHIN.

Each mandatory segment (a flow's whole paragraph) is searched by one composer in up to three
passes (`passes` in `paragraph_optimizer_internal.c`, the same while typing and at export): the
first admits only WITHIN edges, the next WIDENED ones too (TeX's emergency stretch as a fixed
factor), the last every edge. Every pass admits automatic hyphenation breaks; their penalty alone
decides where a hyphen is worth taking ([hyphen frequency](#hyphen-frequency)), so there is no
unhyphenated pass like TeX's `\pretolerance` one, whose result stands whenever it finds one.

The first pass is searched first without automatic hyphenation breaks where that may prove its
result (`hyphen_free_first`): the segment has one and the automatic hyphenation penalty exceeds the
line penalty. A path with such a break adds at least the penalty's square to the segment's
entry score, and never less overflow, while every line adds at least the line penalty's square;
so where the hyphen-free search's best path adds no overflow and less than the penalty's square,
it is the full pass's best path too, and selects (`litryn_optimizer_stands`). Totals only grow along
a path, so one past either bound proves nothing, however it goes on: an end that only such paths
reach counts as none, and the search stops where no open start is left on another. Otherwise the
passes run as below, with hyphenation. Where the window of lines bounds the search, the selected
path still costs less than every hyphenated path; it is the best path without a hyphen that the
window keeps. The search without hyphens prepares no hyphenation candidate (neither side of a
hyphen is shaped, and no letter-spacing facts are taken for one), which is most of a justified
paragraph's composition, and in most justified paragraphs a path without one proves best. It
keeps its own resumed search. The report counts both
(`hyphen_free_segments`, `hyphen_free_selected`); a ragged default penalty (5, below the line
penalty 10) never runs it. The complete traversal, the search's control, runs every segment in
the passes alone and so checks it.

The first pass that reaches the segment's end selects, ranked fit-first as above; a pass that does
not costs only its own refused edges, few, since tolerance leaves few edges from each start. The
line composer has one pass, any line admitted, and a path being placed is not searched ([Free breaks
kept](#free-breaks-kept)). The paragraph record holds the pass that selected (`pass`, 1 to 3 for the
WITHIN, WIDENED and last pass) and its BEYOND lines (`beyond_tolerance`), those only the last pass
admits, which are set and reported (4040, 4043), never refused; a WIDENED line is set without a
warning. Width retirement stays exact extra pruning; in every pass before the last a search whose
retirement left the end unreached is not repeated without it, since retirement stops only lines that
overflow, which those passes refuse. Those passes refuse the overfull line that retires a group too,
so the uniform route's midpoint (whose own lines discharge the exchange, "Width retirement") may
have no state: where no other line reaches it, the retirements at it are withdrawn and their groups
stay active (`width_unreached_midpoints`), as a widening line's width need not rise.

### Dead starts

A group kept that way may reach no later base end in such a pass. A base end is a
shape-safe soft base break or the paragraph's end, ending with an original cluster and
holding no patch. Let W be a line from one of the group's states to any such later end
and A its head to the midpoint. A overflowed by at least o. W contains that head and
then an interval of original clusters, including any spaces A suppressed.

For each cluster, take its design advance scaled to layout units and rounded down, then take the
fraction remaining after its run's maximum certified glyph shrink and round down again. A fixed box
contributes its measured width. A slice of any run is at least the sum of those floors before
spacing takes from it. A tab's floor is nothing. All advances are nonnegative here, the measured
slice rounds its sum once, and rounding down a sum is at least as large as summing the floors.
Against its floor each cluster is charged with what spacing can take by it: its word shrink, the
certified shrink of the pair it ends under a letter-spacing range, a fixed letter spacing below zero
and a desired spacing below its own, the word's or that of the pair it may end. Thus the compressed
width of **any** interval is bounded below by minus the sum of the positive excesses of those
charges over the floors. Include all the paragraph's excesses, and allow two units of rounding and
one scaling join margin per run and for the join to A, and the least fixed letter spacing, which A's
last cluster takes again where the line goes on after it. Call that sum D. A last line without
shrink is no shorter.

A and W have the same start and measure, so the extra allowance W can take is at most
its end cluster's natural advance (the width retirement argument). Thus

  overflow(W) ≥ o − D − widest.

Where that bound is at least the retirement margin, the group is parked (`dead_starts`), unless an
older group retired against its start and its head holds a tab, whose text beside is too narrow: the
older group's line to a later end holds its own overfull head and then the text of this one, whose
tabs may advance by nothing there, so it overflows where that text is wider than twice D and three
of the widest clusters. At each later base end the parked groups are taken after the others. Where
none of those reaches the end, a parked group's lines there would overflow, retire it at that end
and be restored with it, so it composes none (`dead_skipped_edges`). Where one does, it composes its
lines and retires as any group. Nor does it compose one to an end with a patch that is proved to add
no less than it takes (below; `dead_from`). At every other end (any other patch, a forced end) it
composes its lines, except where the pass admits no line at all (an automatic hyphenation break in
the pass without hyphenation). The search keeps the states and groups it kept before; only the edges
it composes change. When every group is parked, the candidate holds no state, and every later end is
a base end or one the pass admits no line to, no later destination is reached: the pass ends failed
there (`dead_passes`), and the next pass begins. The pass without hyphenation ends as soon as no
open start is left whose path may still select, whatever ends follow: the next pass admits every
line it does, so giving it up changes no result (`dead_pass_without_hyphens_ends`). Past its end a
pass reads no candidate, nor does the search kept of it. The spacing pass accumulates D and the
widest eligible cluster. The bound is unavailable on overflow or where it would miss an input: with
backward advances, with a space, a pair or a glyph scaling run that is not certified, and, under a
letter-spacing range, for a head that keeps no cluster past the RIGHT patch it starts with, whose
pair with the text after it is none of the text's own. The retirement oracle composes every line a
parked group skips at a later end and requires overflow by at least the bound.

A line from a parked start to a hyphenation break, or to one after a space that the next letter
kerns with, ends with a LEFT patch, which that bound leaves out: it covers the original text up to
the patch, and what one more cluster hangs at its end. The patch adds its advance, its fixed letter
spacing and its desired spacing, less what its end suppresses, its spaces' certified shrink, that of
its pairs and of the one it forms with the text before it, the most that glyph scaling takes from it
and the least fixed letter spacing, which the text's last cluster takes again. Where that is no less
than the rounding of one join, and with glyph scaling the scaling margin of one, the whole line
overflows as the original text does and no such line is admitted, provided that the patch's own
cluster at the line's end is no wider than the paragraph's widest (`litryn_optimizer_patch_hang`). A
patch whose spaces are all suppressed keeps nothing, adds nothing and has no join. The patch must be
certified with a bounded floor, serve every line from the paragraph's start on and begin no earlier
than the end where the start was parked, in a search that settles a kept chunk the last of them: one
from before it sets part of the parked head anew, which may then be narrower
(`patch_from_before_a_dead_start`). A RIGHT patch that the start's lines begin with must be the same
for each of them and end before the end where it was parked, where the text may be shaped apart. So
after a tab, where each such line is composed, a word that fits no line costs no more in a longer
paragraph (`tabs_close_starts`). Other groups left when the pass without hyphenation ends may still
have lines that fit. Their paths have lost on score, which the exhaustive search checks
(`hyphen_free_first`). A word wider than the measure early in a long paragraph ends the first pass
there (`dead_starts_end_a_failed_pass`). In the counted table's paragraph of long words
(`tests/counted_work.txt`), whose tolerance passes die near its start, a letter composes 3,402 edges
and lines at each of its three lengths.

Every pass, the last included, is bounded where width retirement applies, and by the window of
lines where it does not (next section), so a paragraph's work grows with its length.

In a flow, an overfull line retires its start's state (`flow_retirement_applies`): no path with
no overflow goes through it, and none through a longer line from it, which is no narrower. Lines
of one height fall where the overfull one fell, beside a wrap and in a shape too, so its overflow
decides. A paragraph whose lines have other heights (inline objects of other sizes, a footnote's
mark) may set a longer line elsewhere, so its state retires only where the line overflows the
widest measure any region gives it (`flow_widest`; a flow with no region gives every line the
text's measure). A wrap's stretch and a shape's room are part of their region's measure. Without
that bound every start would stay open to the paragraph's end and each pair of its breaks be
composed: a page's worth of text round an outlined ellipse, one footnote in it, took 17 s, and takes
0.4 s. `tests/flow_capacity.mjs` holds it (`objects-unplaced`, `objects-unequal`,
`objects-outlined`), and the optimizer suite in a flow with no region.

### Short lines

Most lines such a pass refuses are too short: a start reaches every break of its line's first
part, a ragged line's first three quarters, before one the pass admits. Each such line is told
from where [its two ends](#a-line-from-its-two-ends) stand, and refused without being worked out
or composed (`too_short`, `short_skipped_edges`).

- **Places.** An end's place is the width of its paragraph's text up to the last its lines keep,
  with its patch's; a start's is the width up to its text, less its patch's (`side_place`). A
  line's natural width is its end's place less its start's, within two units: in one run the line
  rounds its slice once, and the two places their own parts of the run and the whole of it; across
  runs the two are equal.
- **The least width.** A line's target is its measure or, with protrusion, more. So the pass admits
  no ragged line narrower than the measure less the rag it allows. A justified side counts each
  space's stretch too, twice in the second pass, and the pass admits no line whose side falls short
  of the measure by more than glyph scaling's largest certified stretch of it
  (`litryn_optimizer_shortest`). A line more than the two units below that is refused.
- **Retirement.** A line to or from a midpoint may discharge an exchange ("Width retirement"). One
  told short is refused unseen only where its compressed width, less what scaling may shrink it and
  its two edges may hang, exceeds the shortfall by the retirement margin, so it discharges too
  (`short_discharged`); otherwise it is worked out.

Whether a line is told short follows from its two ends alone, whichever start is asked first, and
one told so is never scored: a search taken up again after an edit refuses and scores the lines that
one from the paragraph's start does. It holds where the two ends meet and the index measures every
cluster between them (no tab, no uncertified space). It does not apply with letter spacing, fixed or
desired, where a cluster advances backward, or in the complete traversal; nor, in justified text,
with a tracking policy, an uncertified glyph-scaling run, or glyph scaling at a patch, whose policy
answers for each line's own slice. The retirement oracle composes each line refused so, and its pass
must refuse it (`retirement_oracle_short_lines`), in `lines_from_two_ends` beside lines that a tab,
spaces that are not certified or a hyphen's glyph scaling widen.

## Window of lines

Width retirement keeps each start's lines within one measure. Where it does not apply, a search
keeps each start within a window of lines instead (`LITRYN_OPTIMIZER_LINE_WINDOW`, 8 lines, in
`paragraph_optimizer_internal.h`):

- **Starts.** Each break's states are ranked as the selection ranks them, and its best state's
  line count (`best_lines`) is kept. A start stays open while its best line count is at most 8
  below that of the latest break reached; past that it is closed and takes no later line
  (`line_window_closed_starts`). This applies to protrusion in the search of a paragraph set beside
  what its lines meet, its reference included, and of one set free, or without a flow, that width
  retirement does not cover (a measure at the margin or below, glyph scaling not certified, a
  cluster that advances backward); the reference build and the complete traversal of such a one
  search it in full, the definition width retirement must equal; to glyph
  scaling or letter
  spacing with lines of unequal measures (per-line measures, or a paragraph set beside a wrap, a
  shaped frame or frames of other measures), which flow retirement does not bound, decided from the
  request and how the paragraph is set alone so every route keeps the same states
  (`scaled_unequal`); and to a search
  repeated without retirement: the uniform route's restart where retirement's exchange is not
  discharged, and a flow's last pass where retirement found overflow unavoidable.
- **Open starts.** The flow search visits only open starts: one whose every state retired, or
  that the window closed, leaves the list (`builder.starts`), so retirement's pruning costs no
  scan of closed starts.
- **Placements.** A flow of unequal measures keeps a state per placement (line count and
  cursor) before its last measure change. A break keeps those within 32 lines of its best
  state's line count (`LITRYN_OPTIMIZER_PLACEMENT_LINES`, `line_window_dropped_states`); states
  in the stable region merge anyway. Of those that differ in nothing but where in one region they
  stand it keeps the best eight (`LITRYN_OPTIMIZER_PLACEMENTS`, `placements_dropped`). Every route
  keeps the same: what one leaves out, states past the bound or with an overflow, ranks after all
  it keeps.
  A full search bounded by the relaxed search's best path that drops the placements every
  path as good as that bound needed runs again without the bound. Merging placements that
  leave some lines of room before their measure changes was tried and refused: their futures
  part once a path runs past that room, and 2000-word paragraphs crossing measures selected
  other lines.

Cost: a break takes lines from open starts only, those whose best paths lie within 8 lines of
the latest break's, about nine lines' worth of breaks, and keeps at most 65 line counts of
placements, each at a few places in a region, so each break's work is bounded by the window and a
paragraph's work grows with its length. Completion: the latest break reached is always open, and the
last pass admits every edge from it, so the last pass always reaches the segment's end; the window
can never leave a paragraph uncomposed. In the earlier passes a window that leaves the end unreached
moves to the next pass, as a tolerance does.

Measured (3 December 2026, Tinos 10pt, justified, hyphenated, glyph scaling 98 to 102%,
protrusion, one 4in measure): a 500-word paragraph composes in 0.30 s (0.70 s without the
window), 1000 words in 0.76 s (3.99 s), 2000 words in 1.94 s (21.8 s), each byte-identical to
the search without it. A 2000-word justified paragraph crossing from a 4in frame into a 3in one
composes in 1.7 s (8.0 s; 9.4 billion instructions instead of 50.5), byte-identical. Over the
625 documents of the capacity corpus, the bundled examples and the 5000-word paragraphs, every
PDF is byte-identical to the search without the window.
The same crossing paragraph with glyph scaling 98 to 102% composes in 5.9 s (144 s before the
window applied to it), with letter spacing of -1 to 1% in 7.2 s (181 s), both byte-identical.
Of the placements (25 December 2026): 1,200 random documents with objects, footnotes and words of
many sizes, and 300 with maths and small objects of many heights in their lines, give byte-identical
PDFs with eight kept, or four, as with every one; with two one differs, with one 54. The six slowest
compile in 0.6 to 2.8 s instead of 6.0 to 17.8.

Wherever the search before these passes selected lines all WITHIN tolerance, the first pass
selects the same lines: it searches a subset of the paths holding that optimum. Elsewhere a
path WITHIN tolerance now wins over one with a line past it at lower demerits, and the
exhaustive oracle (`tests/test_paragraph_optimizer.c` `exhaustive`) ranks a path by the sum of
its segments' furthest line from tolerance before fit-first.

## Resumed search

A search's states at a candidate follow from the edges ending there, and an edge reads only its
line's text and shaping, the patches at its two ends and its break's admission. Of a hyphenated
word it reads where the line breaks and, for `hyphenate-zone`, where the word starts within the
line, never how far the word runs: a discretionary transform is decided by its boundary, trigger
and runs alone, and a state's line takes its word from the search it is taken into. A paragraph
searched again after an edit therefore takes its last search's frontier at a checkpoint before the
edit, searches from there, and takes the last search's selection past the point where its
frontier is the kept one's (`paragraph_record.c`, `paragraph_resume.c`; `resumed_search` and
`search_segment` in `paragraph_optimizer_fast.c`):

- **Parts.** A mandatory break ends a part of its paragraph, and nothing a line reads crosses it, so
  each part of a paragraph set free is searched by itself and the paragraph's path is its parts' one
  after another (`free_breaks`). A paragraph with [first lines of its own](#first-lines) or lines of
  unequal measures is one part. After an edit the parts that end before the first changed input and
  those that start past the edit's inputs are not searched: their lines are those of the plan the
  paragraph had, up to the mandatory break before the parts between and from the one after them on
  (`litryn_optimizer_record_take`), unless that plan was searched whole, for its first lines. A letter in a listing searches the line it is in, and in a verse
  its stanza. Each part between them resumes from the kept searches of the part that started where
  it does and of the one that ended where it does.
- **Kept.** Each search of a part in the interactive index is kept: the setting pass, every
  tolerance pass and hyphen-free pass that failed before it, and a search with retirement that
  restarted (kept up to its restart, with no selection). They form a list for each part that keeps
  any, and the lists the paragraph's kept record (`litryn_optimizer_record`), which a paragraph that
  keeps none has too: its plan may lend its lines. The record is held by reference with
  its plan in the plan store; it goes wherever the plan goes. What a plan lends by:
  - The paragraph's text, which is in no plan: the store's generation holds the rows of the shaping
    it followed (`litryn_typesetting_hold`), which have its line breaks,
    its hyphenation and what its key says of each (`src/paragraph_key.h`). Rows that both texts hold
    are in the same styles, and past them the pieces are compared by value from either end
    (`litryn_paragraph_key_common`), the rest of a longer piece with the next one of the other text,
    for a row may end inside a piece. A row's pieces name repeats of its first 64 distinct values
    after exact comparison. The shaping records still have to match.
  - What its searches read beside the text, in two pieces of the plan's key and of its paragraph's:
    what every line
    reads (the environment, measure, indent, scoring and policies), and what only the paragraph's
    [first lines](#first-lines) read (its first indent, a given end and its drop cap). The second is
    not asked of a plan taken from its end, so the second half of a paragraph with a drop cap,
    which Enter leaves without one, resumes from the searches it had. What the searches read that no
    key says, which certificates they had and the base level, is the record's.
  - Each search, with its pass, whether it barred automatic hyphens and its bound, in chunks, one
    at each checkpoint: checkpoints stand at least 16 lines apart
    (`KEPT_LINES`), and further where the frontier kept at one would cost more than 1,024 bytes
    a line (`KEPT_LINE_BYTES`; a window of lines keeps some 400 states, so it still keeps one
    every 16 lines: typing latency comes before the kept bytes). A pass with every start parked
    reaches no more lines, so there they stand 1,024 candidates apart, or one a byte of a larger
    frontier. One due just before a settled checkpoint of the tail waits for it, by one interval
    at most, and one that both the head and the tail offer is kept once: letters typed at one
    place add none. At each, the frontier
    before it (the open starts with their states, the latest line count reached and retirement's
    start), the selected states from there to the next checkpoint, the [way](#ways) of each state
    of that one's frontier, the least and furthest bytes
    their edges read and the greatest totals they scored. A chunk is immutable and reference
    counted, so a search that takes the kept selection past its convergence holds the kept
    chunks past it, each with the offset that moves it. A search that selected nothing has no
    selected states, though a chunk it shares holds those of the search that made it. A chunk
    holds every candidate and byte in 32 bits and each state's totals and counts above the
    chunk's least (a state in 32 bytes, an open start in 8, a selected state in 36); a search
    with a value that does not fit keeps nothing.
  No edge, no candidate's states and no copy of the shaping is kept; candidates are derived again
  from the held break opportunities.

  A part that reaches fewer than two checkpoints keeps no search. A plan replayed from
  another (equal inputs, breaks and measures) searches nothing and carries that plan's kept record,
  so the first letter after Open resumes too.
- **Compared.** A later setting of the paragraph finds the plans that lend to it
  (`litryn_optimizer_reuse_lenders`): its own paragraph's, or, for a paragraph the edit made again,
  those of the paragraphs the change run's first and last were matched to from the ends (the head
  and the tail, so Enter and Backspace at a paragraph's start resume on both sides). Where the
  shaping states no runs, as where it shaped again a document whose only paragraph the edit split
  or joined, they are the last generation's paragraph at its place from the start and the one at
  its place from the end, as one edit leaves them. It compares
  the text with the head's from the start and the tail's from the end,
  moving the latter's places and indices by the difference of the lengths and counts.
  Compare each kind of shaping record, break opportunities, hyphenation points and
  items. Compare the values of items from the two dictionaries, since the same
  offset can name different values and the same value can have different offsets.
  The shaping's [record identity](TYPESETTING.md#shaping-an-edited-paragraph-again) proves
  how many records at either end came from the search's input, even at a cut through a row, and
  how many whole rows. The break opportunities and hyphenation points in those are the same too
  (`shared_results`), unless a row lacked a table that can have come since or the paragraph is
  hyphenated by other rules now.
  Without that proof the comparison starts at the first record on that side. The search
  never needs to match rows by position. Records of every kind follow logical order. Stop once neither side
  can extend the changed interval. A change that reaches the last character leaves no tail to take.
  The shaping of a patch reads how its ends join to the next character past each that is no mark or
  format character ([A run's context](TYPESETTING.md#a-runs-context)). So the last such character
  before the first difference is the first changed input, and the edit's inputs end after the first
  such character past the last difference (`edge_byte`). The text is compared once
  for the paragraph, whatever its parts and their searches.
- **Spacing.** What a search certifies of a paragraph's spaces stays with the rows of its
  shaping, one record a row, if there are more than four (`litryn_row_read` in
  `src/paragraph_results.h`). A search makes the records it does not find, so they are there for
  every later text that has the rows: after a letter, an Enter, a join or a move, and for every pass.
  A record stands while what every line reads (the context's first part, with the base level and
  the certificate requirements) is the same, in every pass. `reuse_verify` makes each again and
  compares them. The same certifier builds a record and the points of a paragraph searched without
  them.
  A row starts with a letter or an ideograph after a space, a tab or another ideograph, so its
  record says nothing of the text before it. It holds the cluster flags and nonzero capacities,
  its sums on each side of a mandatory break, and its contribution to the dead-start bound. A walk
  of the rows places the sums. A search expands the points it reads a row at a time.
  With adjustable tracking the row also holds the totals of its interior pairs,
  a flag per uncertified pair and the changes in capacity. The pair across a row
  boundary depends on both neighbours. Placement measures it in the current text
  before adding the row's totals, in the physical order of the paragraph, and charges
  it to the dead-start bound against what the row's first cluster has left of its floor. This
  gives each row its base for line queries without reading the interior of a kept row.
  `reuse_verify` asks once more for the certificates of the spaces in the selected lines, also of
  a line restored from a checkpoint outside the new search, and compares them with ordinary
  policy. With and without adjustable tracking, `paragraph_piece_inputs` checks a
  letter, Enter and Backspace near both ends and the middle of a 20-page paragraph,
  each against a fresh session.
- **Resumed.** The search loads the head's frontier at the last checkpoint whose edges read only
  bytes before the first changed input. One state stands for all of the kept selection before it,
  that selection's last there (`take_prefix`): its lines are a run of the head's plan's in the
  paragraph's path (`litryn_optimizer_resume_found`), counted copied as they are placed.
  A loaded state that holds the rest of a broken word takes
  it from its break's prepared boundary, made again, where it was that boundary's ("Compact
  incoming RIGHT prefixes"). Any other rest is what the line ending there leaves, composed once
  more; where that line read the patch before it, which that patch reaches or whose line it begins
  inside a cluster (a ligature its hyphen parts), it reads the rest of the state before it, whose
  place in the frontier is kept. The search goes on from there exactly as from the
  paragraph's start, keeping its own checkpoints. Where the selection leaves the loaded frontier
  by another state than the kept selection does, the lines before it are not the kept
  selection's but those of that state's [way](#ways).
- **Converged.** At each of the tail record's checkpoints after the edit's inputs end, the search
  compares its frontier with the kept one moved (`litryn_optimizer_resume_converges`). The open
  starts must be the kept ones, state for state, in all an edge reads of them (fitness, hyphen
  run, flags, prior and retirement), each past the first lines of its paragraph, whose measures
  read its line count. Their totals must
  differ by one offset: overflow, score with its parts as one fixed-point value, automatic
  hyphens, discretionaries and lines. Every open start and every edge from it must read only
  bytes past the edit's inputs. And no total the kept search scored from there on may overflow by
  the offset (the headroom). Every later decision is then the kept one's, since the search
  compares only states that descend from one frontier and no decision reads an absolute total
  or a bound from outside that set (the invariant written at `better` in `paragraph_score.h` and
  at the end-bound pruning). The search stops there and takes the tail's selection past the
  checkpoint, its totals moved by the offset, sharing its chunks. Again one state stands for all of
  it, the selection's last (`take_suffix`), its lines a run of the tail's plan's. A kept search that
  reached no end (a tolerance pass that failed) concludes so again where it converges, and one that
  restarted restarts. The pass without hyphenation alone reads its totals themselves, against what
  proves its path ("Tolerance passes"): a kept selection is taken only where it still proves its
  path with its totals moved, and a kept search that proved nothing only where none moved.

  Offsets that differ by state leave the search to the cost-to-go rule below. An edit near a
  paragraph's start can move families of paths apart (those that set one more line before the
  checkpoint, say, by tens of thousands of demerits), and a decision between two of them past the
  checkpoint can then go the other way, as far as the paragraph's end. A letter typed in the third
  of 130 repeated sentences set justified with glyph scaling and protrusion leaves the frontier at
  every checkpoint from the fourth on (some 64 lines in) the kept one's state for state, 29 to 35
  states holding 5 to 10 offsets among them, to the paragraph's end. A rule accepting offsets
  that differ by less than each later decision's margin was measured too, and converged no
  earlier than equal offsets in any paragraph tried.
- **Covered.** A failed pass may examine tens of thousands of ends past the last line it reaches.
  Where all its starts are parked at a checkpoint of the tail whose chunk holds no state, reads
  only settled bytes and has patches that all add width ("Dead starts"), every line to an end in
  the chunk overflows, and the search goes on after it (`parked_interval`). A midpoint's shortfall
  must also leave the measure room for the two hangs its line may have, the widest original
  cluster's and the chunk's greatest. The pass is still asked to admit each hyphen, so the
  checkpoint records the bytes a search from the paragraph's start reads. It keeps the tail's
  interval and greatest hang, with no headroom for totals. Where anything is not known, every end
  is taken as before (`parked_hyphen_intervals`).
- **Not kept.** A paragraph in a turned cell, one that bars a hyphen from a column's end, one whose
  drop cap has no width (no line then
  tells where its letters end), the exact flow search, the reference and complete traversals and the
  retirement oracle keep and
  resume nothing. An inline object's box, maths' notation and face and a tab's stops are in the
  plan's items and policy, so a paragraph holding them is kept and resumed as one of text
  alone (`boxes_resume_search`, `tests/test_editor_session_maths.c`).

With `reuse_verify` (the publication's verify control) a resumed search is also run from its
part's start: its checkpoints, selected states and lines must all equal the resumed
search's, or the build is refused. The parts whose lines a plan gave are searched too, and must
have those lines. Only a checkpoint's greatest totals, which bound an offset, may
be the resumed search's greater ones: a frontier does not keep which starts are parked ("Dead
starts"), and a resumed search scores a line from each before it parks it again. A pass that fails
may so end sooner from the start than resumed, even before the checkpoint resumed at: the
checkpoints before that end are compared, and neither selects anything
(`dead_starts_retire_alike_when_resumed`, `tests/resumed_search_session_checks.h`). Plan reuse off
(`LITRYN_NATIVE_PLAN_REUSE=off`) keeps no store and so resumes nothing. The tests in
`tests/test_paragraph_optimizer.c` exercise this under that control:
- `resumed_search` edits a paragraph in its middle, near its end, at its start and by a deletion,
  each converging a few candidates after the edit.
- `converges_past_the_edit` replaces a letter by a wider one at places through two checkpoints of a
  paragraph after another one: each sets the lines of a build with no store, without the control.
- `resumed_long_word` types into a word hyphenated over ten lines.
- `a_search_that_selects_nothing_keeps_no_steps` types a word wider than the measure near the end
  of a long paragraph, whose first tolerance pass then fails, letters around it, and deletes it.
- `resumed_large_offset` prepends a long word to a paragraph of more than 48 lines, so that the
  frontier converges with an offset larger than any total the first lines score, with every
  allocation failure along the way unobservable.
- `resumed_random_paragraphs` edits eight paragraphs at random: long ones of few words, with many
  ways alike to break them, and narrow ones whose words break every letter or two and are shaped
  apart, some after another paragraph. Each needs one part of a resumed search (a way, a shaped
  prefix's origin, a line composed exactly), and each sets the lines a build with no store sets,
  under the control and without it.
- `lines_that_came_another_way` cuts a paragraph after each of its words over some two checkpoints:
  the selections that cross the checkpoint from another state than the kept one compose no more
  lines for their ways than the paragraph has, and set the lines a build with no store sets.
- `resumed_proofs` types a letter at twelve places of a paragraph of some 45 lines, at hyphenation
  penalties at which the pass without hyphenation proves its path always, never, and after some of
  the letters: it selects where a cold build's does.
- `paths_moved_apart_converge_by_cost_to_go` (`tests/resumed_search_session_checks.h`) types a
  letter near the start of five 40-line paragraphs set with protrusion: in one the letter moves
  the paths apart for good and the search goes on to the end, in one it moves them alike and the
  search converges by one offset, and in three it moves them apart, line counts too in two of them,
  and the search converges by cost to go or, past a drop cap's lines, by the least completion. A
  second letter near the paragraph's end resumes from no checkpoint past a convergence by cost to
  go. Each lays the paragraph out as a cold build does.
- `paragraphs_with_first_lines_resume` (the same file) types letters into long paragraphs with a drop
  cap, a first-line style, both, lanes or a span, and edits short ones at random, one place in two
  among the first lines.
- `parts_between_forced_breaks_keep_their_lines` (the same file) edits paragraphs with a forced break
  after every 6, 40 or 400 words, where three times the parts measure no more lines, and edits
  short ones at random.
- `equal_lengths_converge_past_their_change` (the same file) opens a document with a page count in
  a long paragraph after another one, whose digit changes between two page passes, and makes a word
  there strong: changes that leave the paragraph as long as it was.

The counted rows of `paragraph` in `tests/counted_work.txt` count, for one letter, Enter and
Backspace near the start of one paragraph of 24, 154 and 395 sentences, the edges composed
(made), the states loaded and the lines set from a taken selection's plan (copied), and the kept
records compared.

Two parts of this work still grow with the paragraph:
- A kept search's list of chunk entries is written again with each search, and with each setting
  of the paragraph its record's list of the parts that keep one.
- The lines of a taken selection are written into the result line by line, since the result
  holds every line of the paragraph.
All are counted in that row.

### Cost to go

Where the frontier at a tail checkpoint holds the kept one's states key for key, the structural
checks above hold and the offsets differ by state, the search may still converge there by cost to
go (`ahead_least` and `litryn_optimizer_resume_converges` in `paragraph_resume.c`):

- **Route.** The search must decide past the checkpoint from its states' keys alone: width
  retirement, protrusion included, and no window of lines (`key_local`, part of the resume key, so
  the kept search was the same route). Width retirement closes a start by the widths of the
  lines the index holds, and which lines it holds follows from where they start and end, not from
  the paths there (`litryn_optimizer_own_rest`); a folded
  group's members share the future of the state it expands (`frontier_folds` admits no adjacent
  fitness demerits, expansion, tracking or fitting). So the edges past the checkpoint each state's
  slot (candidate and key) expands, and what each adds to the totals, are the kept search's,
  whatever the totals.
- **Cost to go.** A kept search logs every edge it admits (the state it leaves, the slot it
  reaches, and the overflow, score with its parts, automatic hyphens, discretionaries and lines
  it adds), and each folded member's group (`litryn_optimizer_resume_log`, `_alias`, `_slots`,
  `_ordered`). Before it keeps its chunks it finds, by one pass back over that log
  (`onward_find`), each frontier state's cost to go: the least it adds on the way to the
  paragraph's end, by the order `better` compares totals in. The log is transient: it is
  released before the kept record is published (`release_log`); its peak is
  `resume_log_bytes`. Each chunk holds its frontier's costs to go, 32 bytes a state, above the
  least of them. A kept search runs without the end bound (`bounded`, which prunes a predecessor
  by another family's total), so every edge into the paragraph's end is logged; those edges are
  counted in the counted rows. A state's cost is that of the lines that cross its checkpoint, all
  of which this search composed, so a frontier with states taken from the head has them too.
- **Rule.** Let r be the state the tail's selection crosses the checkpoint from. Every total is
  a tuple compared in a fixed order, and adding one tuple to two keeps their order, so the best
  path through state i ends at its live total plus its cost to go, and the search's best path
  goes through the state least by that sum, of several alike the one the order of their
  completions names ([Least completions](#least-completions)). Where that state is r, the search's
  selection past the checkpoint is the tail's from r, moved by r's offset (its live total less
  its kept one): the tail's selection from r is its least completion from r, since the tail's
  selection went through r. The headroom check then reads r's offset.
- **Line counts.** A state's line count is a total like its score. On this route no line's width
  or cost reads it but the [first lines'](#first-lines) measures, so states are compared only past
  the first lines of both paragraphs. Unequal measures keep no search
  (`litryn_optimizer_fast_create`); placement in a flow, with its widows, orphans and keeps, takes
  the exact traversal
  (`segment`); the window of lines is not key-local. Admission merges a slot's states whatever
  their counts, so counts that move apart by state are offsets that differ by state, which this
  rule decides; the selection moves by r's count. The order of a candidate's states
  (`litryn_optimizer_order_states`) reaches counts only between states alike in fitness,
  discretionary and hyphens, which on this route admission has merged. Verification treats a
  frontier's counts, and its best count, as its other totals: the selection's always, the others
  where both records are exact. Which of the lines ending alike in a state it keeps follows the
  totals, so where that line started is compared only there too.
- **What is kept after it.** The search's own checkpoints before the convergence are exact; the
  tail's past it are the tail search's, moved by r's offset, which for every state but the
  selection's is not this search's total. Such a record still describes a real search, the
  tail's moved by one offset over the same text ahead, so a later search converges against it
  soundly by either rule: by one offset, each later decision compares two totals that moved
  alike, which that search made alike; by cost to go, it reads only the selection state's total
  and the costs to go, which the text ahead fixes. But its totals are not live predecessors. Each
  kept checkpoint is marked exact or not (`ENTRY_EXACT`) and holding costs to go or not
  (`ENTRY_AHEAD`; a head's checkpoints copied lose it, since the text ahead of them changed). Only
  an exact checkpoint is loaded as a head (`resume_at`), and verification
  compares the totals of a frontier's states but the selection's only where both records are
  exact. A letter typed past a convergence by cost to go therefore resumes from the last exact
  checkpoint, before the earlier edit, once.
- **Rejected.** Converging where every state's offset is at least r's, component by component,
  is sound too, and was measured with the log above: it held at none of 54 checkpoints in 130
  repeated sentences and none of 27 in a 300-line paragraph, where the cost-to-go rule held at
  the first checkpoint checked.

### Least completions

A letter after which the paragraph is better set otherwise to its end (a phase shift) leaves
another state than r least at every checkpoint, by one gap (4,077 demerits at every one of 37
checkpoints in 130 repeated sentences). Where a state a is least by its total plus its cost to
go, the search's best path goes through a, and from a it is a's least completion: the search
converges there and composes that completion as far as it is not the tail's selection
(`ahead_least`, `completion_of` in `paragraph_resume.c`, `take_tail` in
`paragraph_optimizer_fast.c`).

- **Kept.** The pass back over the log (`onward_find`) keeps, for each state, the state its least
  completion goes to next. Each chunk keeps for each frontier state a link, 4 bytes, and the
  completions' states at its candidates as nodes, 8 bytes each, a candidate and the link from it,
  shared where completions meet (`chunk_links`): a link names a node, the place in the next
  checkpoint's frontier the completion crosses it from, or the paragraph's end. A folded group's
  member goes on as its expanded state does, whose cost to go it has. Only breaks are kept: a
  phase shift's lines differ from the kept selection's and are composed anyway. The edge log's
  peak includes these.
- **Paths alike.** Among equal sentences many paths end alike in every total, since what one
  sentence gives another gives too. Where two such paths meet, the search keeps the one whose line
  there starts at the state `litryn_optimizer_precedes` names: in a ragged paragraph the later
  start, else the lower state, which is the earlier candidate or the lower key at one candidate
  (states are appended at each candidate in value order, `litryn_optimizer_order_states`). That
  reads no total. So of a frontier's completions that end alike, the search keeps the one whose
  line starts there where two of them first meet, as they do at the paragraph's end at the latest,
  whatever totals the frontier has. This puts the states of a frontier in one order. The same pass
  finds each state's place in it (`rank`, held with its cost), from the last checkpoint back: two
  completions are followed until they meet or cross the next checkpoint, where the places of the
  states they cross it from decide (`onward_before`). A kept search picks each state's completion
  among several alike by the same rule.
- **Joined.** The tail's selection is the completion of each state it crosses a checkpoint from.
  From the first checkpoint that a's completion crosses from the same state as the tail's selection,
  the two are one. The search composes the completion as far as that checkpoint and takes the
  tail's selection from there, moved by that state's offset (`litryn_optimizer_resume_join`).
- **Composed.** From the live state a the search composes the completion's lines, one edge each,
  and admits them as it admits any (`path_lines`); the kept search admitted each from the
  same slot over the same text, so a refusal is an error.
- **What is kept after it.** The tail's frontiers past the checkpoint, as by cost to go, each
  as far as the two are apart with this search's selection in place of the tail's: its steps, the
  frontier state it crosses the checkpoint from and that state's totals (an entry's `selection`,
  `chosen_selection`). Such
  an entry describes no single search: its frontier moved by one offset selects the tail's
  selection, so no search converges on it by one offset; by cost to go a search reads only the
  selection state's total, the costs to go and the completions, which the text ahead fixes.
  Which member of a folded group a search expands follows its totals, so verification compares
  two records' completions as far as both hold them.
- **Rejected.** A search from the frontier guided by the kept costs to go (A*) keeps no
  completion but walks every edge from the states of the best path, some 22 a line (10,000 to
  152,000 edges a phase shift where a completion composes 3,100 to 6,100), and its states' keys
  and costs take 15 to 30 times the bytes of completions' 79 to 123 a line.

Measured (20 December 2026, laptop, release build, three letters typed before the 21st word of a
justified, hyphenated Tinos paragraph with glyph scaling and protrusion; edges composed a letter
across every pass, the rule the setting pass converged by, mean time a letter):

| Paragraph | Letter 1 | Letter 2 | Letter 3 | Mean |
| --- | --- | --- | --- | --- |
| 130 repeated sentences | 3,400, cost to go | 31,000, cost to go | 3,500, least completion | 0.10 s |
| 390 repeated sentences | 5,000, cost to go | 32,000, cost to go | 4,200, least completion | 0.28 s |
| 1300 repeated sentences | 10,000, cost to go | 38,000, cost to go | 6,400, least completion | 1.3 s |
| 300 lines | 88,000, cost to go | 70,000, least completion | 8,800, one offset | 0.14 s |

Before the rule the same letters took 0.30 s, 0.89 s, 5.9 s and 0.30 s. In repeated
sentences the hyphen-free pass ends where its parked starts die ("Dead starts"), a few thousand
edges a letter where at 1300 sentences it composed some 230,000. At 1300 sentences the
paragraph's group is set again for a widow's cut with each letter and keeps its search ("Uniform
breaks kept"), which ran twice before (1.6 s a letter). At 3000 lines the first tolerance pass
fails after 12 lines, with 82,148 ends in the paragraph. Without covered intervals each letter
composed a line from its parked starts to every hyphenation break. Three letters typed at the
start, in the middle and at the end (28 December 2026, another host) compose 885 to 4,383 edges
in that pass where they composed 223,000 to 298,000, and prepare 109 to 464 patches where they
prepared 37,148. An edit and its preparation take 2.36 to 2.46 billion instructions where they
took 4.92 to 5.05, and the checkpoints 52 to 58 KB more. At 300 lines they take 427 to 443
million where they took 508 to 677. Letter 2 sets five lines otherwise in
repeated sentences and moves its states' line counts apart by more than one offset; cost to go
converges at the checkpoint after them (some 29,000 edges), where with line counts held to one
offset the search went on to the end at 130 sentences and 20 checkpoints on at 390 and 1300
(216,000, 236,000 and 242,000 edges). A phase shift's letter sets every line otherwise (326, 976
and 3,251 lines in repeated sentences, 307 at 300 lines); its search converges by the least
completion, and composes those lines, where it searched on
to the end (215,000, 678,000 and 2.3 million edges, 539,000 at 300 lines). The edge log's peak,
with the costs and completions being found, is that of a search of the whole paragraph: 1.4 MB
in 130 repeated sentences, 14.2 MB in 1300, 2.8 MB at 300 lines and 28 MB at 3000 (edges a
search admits, not every edge it composes: 145,000 of 2.3 million in 1300 sentences); a letter's
is at most 0.18, 0.54, 0.45 and 0.30 MB.

### Ways

A letter can also change which path is best up to the edit: the search's selection then crosses the
checkpoint it resumed at from another state than the kept selection does. The frontier holds that
state's totals, and no line it came by. Which lines those are follows from the text before the edit
alone, so the kept search keeps them (`litryn_optimizer_resume_way` in `paragraph_resume.c`,
`way_lines` in `paragraph_optimizer_fast.c`).

- **Kept.** Each chunk keeps, for each state of the next checkpoint's frontier, the breaks its path
  passes in the chunk (`chunk_ways`), as a completion's: a link of 4 bytes, to a node or to the
  place in the chunk's own frontier it came from, and nodes of 8 bytes, a candidate and the link
  before it, shared where paths meet. Every open start at a checkpoint stands in its frontier, so
  every path past it came from there. The chunk before a checkpoint and the frontier at it are
  always one search's or alike state for state, however often either is shared.
- **Followed.** From the state the selection crosses from, back from checkpoint to checkpoint, to the
  last that the kept selection crosses from the same state: the paragraph's start at the latest.
  There the lines before are the kept selection's own. A state whose rest of a broken word takes
  the rest of the state before it is passed too, to one whose own line gives it.
- **Composed.** From there the search composes the way's lines, one edge each, as a completion's.
  The last sets the totals the frontier holds.
- **What is kept after it.** The checkpoints before the one resumed at, each it came another way
  through with this search's selection in place of its chunk's (an entry's `selection`). Their
  frontiers are this text's, so they stay exact, and a later search converges on them by one offset
  too: a frontier moved alike selects what this one selected. Verification compares the ways of two
  exact records break for break.

Hyphenation is on by default and `hyphenate-limit` is 3 when absent (LANGUAGE §6). Measured
(4 December 2026, laptop, `litryn compile` cold, median of three, A4 pages): 100, 400 and 1000
varied Tinos paragraphs writing neither, justified and ragged, compose 20–37% slower than with
hyphenation off (1000 justified: 1.89 s to 2.59 s; peak memory 248 to 290 MB; 1000 ragged 2.34
s to 3.07 s, 267 to 287 MB) and to the same page counts. The limit of 3 costs nothing measurable
(within ±7%). The cost is the hyphen candidates: each automatic break shapes its pre-break and
post-break runs (`line_discretionary.c`). Their storage is reused (the paragraph-at-a-time fast
index, one working storage per evaluator, one allocation per result, the shaping cache of
TEXT_COMPOSITION "HarfBuzz adapter"). On a corpus of long justified Tinos paragraphs (40 to 120
words; 4 December 2026, laptop, best of three, user time), 1000 paragraphs compose in 8.6 s with
hyphenation against 6.8 s without (+27%; instructions +41%), at the same peak of 632 MB, in 1.52
million allocations against 0.23 million; 70 paragraphs in 0.53 s against 0.37 s, in 71,800
allocations against 13,200.

## Kept lines

A line a paragraph's search sets again unchanged keeps where it came from, so the records later
stages made from it may be kept with it ([PUBLISHING](PUBLISHING.md#line-origins)). Each line of
a result names its origin (`litryn_paragraph_optimizer_line.origin`): the paragraph's composition
that made it, a number from the request's `ids`, and its place among that composition's lines.
After a search selects, it finds for each line it selected the plan and line it keeps
(`litryn_optimizer_resume_found`), as runs of consecutive lines of one plan, whether or not it
resumed from a kept search: a paragraph of a few lines keeps none, and is searched from its start.
The plan is the one the paragraph's text was compared with ([Resumed search](#resumed-search)): the
head's before the edit, the tail's past it. A line is found in these cases:

- **Before the checkpoint.** The line is one of the head's selection before the checkpoint the
  search resumed at.
- **Taken.** The line is one of the tail's selection that the search took past its convergence,
  moved by the offset's lines and the edit's bytes. The convergence is past the
  [first lines](#first-lines) of both paragraphs and proved the rest of the two searches one.
- **Found again.** The line ends at a state loaded from the head's frontier, or the search set it
  again between two candidates whose edges read only bytes before the change, or only bytes past the
  edit's inputs, and the plan has a line from
  the same byte on (`plan_line_of`). It must have the held line's breaks, moved, and stand
  past the first lines of both paragraphs or in one place among equal first lines. It is its
  paragraph's last line exactly when the held one is (a last line is set unjustified), for the texts
  are compared to their ends.

A line that spans from before the edit to past it is never kept, though the state it ends at may
be taken. The store then keeps a found line's origin. A line the search set again must have been set
with every value the held line was set with (`same_line`): measure, fitness, badness, advances,
stretch and shrink, fitting, expansion and tracking. Its demerits are not compared, since they read
the line before it and set nothing.

A replayed plan whose lines are the plan's it replayed (it keeps that plan's identity: equal
inputs, breaks and measures) keeps their origins where it owns them, compared line by line
under `reuse_verify`. In a local walk a plan found at another occurrence supplies breaks
and measures only ([PUBLISHING](PUBLISHING.md#line-origins)). A placement from the
sizing store may use the displayed occurrence's origins when the plan identity and line
count agree. The display store still checks that occurrence's ownership and single claim. Its
other lines, and the lines of the runs a kept stretch only partly covers, take new origins, one
composition's for each stretch of them that stand together, so that a run's lines always do
(`litryn_optimizer_reuse_origins`). Under `reuse_verify` a line found kept but set
otherwise refuses the build. So another number at a footnote's mark makes again the line it stands
in, and the paragraph's others only where their breaks are others.

Of a paragraph set free the runs are its path ([Free breaks kept](#free-breaks-kept)), and hold all
that placing its lines takes, so that no line is composed because it was chosen. A run of a plan's
lines is read from the plan, what composing, justifying, scaling and tracking them gave and their
heights too. Of every other line the path has the record the search made when it scored it. Where
such a line is a plan's that now follows another line than it did, only its demerits differ, and its
heights are the plan's. A new line's heights are the join of the [certificates](#certified-vertical-metrics)
of its paragraph, of its runs and of what its breaks shape otherwise, which are asked as it is
chosen (`litryn_optimizer_fast_heights`). Where they are withheld, or the search composed the line
because its index does not hold it, it is composed once more for its heights alone
(`litryn_stage_work.height_lines`). A line's demerits read the line before it, and no record a later
stage keeps by a line's origin reads them (line composition, justification, geometry and the display
read none). Under `reuse_verify` the final composition of every line is compared with all that the
search, the plan or the certificates gave for it (`verify_replay`), and a line that differs refuses
the build.

The stages after it take a kept line's records too: composition, justification, glyph scaling and
letter spacing make those of the lines the paragraph does not keep and no others (`take_lines` in
`paragraph_reuse.c`). A line is found by its origin among the last plans of the paragraphs its own
was made from, two at most: the one it was, or where an edit joined or split paragraphs one from
either end of what the edit replaced. A line made again because its run was partly kept is found by
the origin it had. A line that holds a generated number with other digits than before is found
nowhere.

Measured (19 December 2026, laptop, editor worker, one 3000-word justified, hyphenated Tinos
paragraph of 213 lines between markers, one letter at each of 50 places through it in turn): a
resumed search finds a median 212 lines kept, and the lines made again are a median 54 (one run);
in 43 of the 49 letters one run, in two of them two or three. In four the paragraph took another
family of breaks from its fourth line to its end, so no line past the fourth stands as it stood
and none is found. Under the verify control every build compared equal.

## History-independent active frontier

The uniform fast search can fold the active states at one finalized break when
adjacent-fitness demerits are zero, every incoming reconstruction prefix is absent
and the states agree in their run of hyphenated lines and whether their line ends in
a hyphen, all that the consecutive- and final-hyphen demerits and `hyphenate-limit`
read of a state's history. Every outgoing edge then has the same facts, new
fitness/prefix key and score increments for those states.
The representative minimizes overflow, score, automatic/discretionary counts,
line count and original state index. All stored states and their indices remain;
groups retain source order, so ordinary state creation/replacement and final ties
remain the reference traversal's ties. Variable placement and transformed prefixes
are excluded. Nonzero fitness demerits and expansion/tracking/optical-fitting paths
retain the full active frontier and their existing work controls.

A componentwise maximum of the cumulative counters certifies arithmetic for losing
paths; that additional scoring check is counted as an edge. The terminal endpoint keeps
its original traversal and bound-pruning order. Group finalization scans only its
already admitted states once, invokes no callbacks and materializes no candidates.
No widths, penalties or selected typography are changed.
The separate exhaustive search and independent numerical enumerator remain controls.

`tests/fixtures/flow` retains current-input regression witnesses for uniform report,
long paragraph and automatic discretionary capacity. The trusted-fixture test tool
`litryn_native_paint_tests --evaluate-flow-capacity FILE` reports sizing and final
composition separately, each with its edges and the complete search's, with no persistent
reuse.
