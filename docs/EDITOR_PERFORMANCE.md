# Editor performance

The requirements below bind every change to the engine and the editor. The sections after them
define the endpoints, say how each measurement is taken and reproduced, and give the current result
of each against its target. A target that is not met is stated as unmet; STATUS "Performance and
capacity" summarizes them.

## Requirements

### Incremental work at semantic boundaries

An edit does work in proportion to what it changes. Permanent behaviour-named tests hold
identical local edits while unrelated stories grow, with meaningful work counters and an
independent full oracle, for insertion, deletion, Enter, formatting and nested inline and block
receivers; deliberate fallbacks remain for malformed and recovering input. A test asserts the
work actually avoided, not which top-level API was called. Locality allows necessary
persistent-index updates, fresh source bindings and genuinely global dependencies; it never
trades away correct diagnostics or recovery.

`litryn.publication_counted_work.1` to `.4`, each with every fourth document, count what each stage
of a publication made, copied, compared, encoded and walked (`src/stage_work.h`, added up through
`litryn_live_native_policy.work`) for a letter, an Enter and a Backspace near the start of plain
prose, of prose with a note on every third paragraph and of prose with a mistake in every one, at
17, 103 and 264 pages, with two pages in view and with every page exact, each told to a host that
holds the document's [problems](EDITOR_APP.md#problems). A
letter and an Enter are counted near the end too, where work for the text before an edit shows: in
plain prose, with one blank line near its start, with notes, endnotes, headings and contents,
tables, lists or a declared command's calls all through it, in balanced columns, set as a book is,
and under headers. In the same
documents a changed style that one paragraph wears and an added footnote are counted near the
start, and in four of them a frame moved to one side: one the text runs through, whose lines stay,
and one of a page with no text of theirs. `litryn.publication_counted_work_worn` counts the letter near the start of plain prose once
more after one was typed into every second paragraph, where a cost that grows with the places a text
was edited in shows; the session may then hold a third more than one that opens the text as it
stands. Every stage's counts must be equal at every length but two: pagination makes the columns
whose lines it looks for and walks every column and footnote area, at most two a page added, and the
scene places every page's runs, at most four records a page added.
`tests/counted_work.txt` lists the stages that still grow, at counts a run may not exceed. A
separate publication test
appends, removes and edits among 40, 400 and 800 consecutive blank paragraphs. At each length
it allows three realization records and two rows of targets made per edit, none of them copied,
checks fresh output and counts the realization's growing copies separately. At the end with the
same region count, the composer compares at most two plans. Adding or removing 40 paragraphs at the end of
the two longer documents changes the region count and compares at most 110 plans. An
edit in either paragraph of a keep pair compares at most two. A middle edit that moves
later lines can still place later paragraphs again. The layout-inputs
stage includes both paragraph inputs and setup. Of the inputs it counts new records after exact
comparisons, the comparisons themselves, neighbours visited and runs taken by reference, and of the
setup each result made and each compared with the one the paragraph had.
A complete rebuild counts both. An edit that triggers further sizing passes
can cost more even in a shorter document. The realization counts per chunk made, per entry
written again where it takes a run of chunks or contexts by reference (copied), the view per chunk made, the
graph its collector visits, authored comparisons, source locations, missing-node scans,
placement checks and layer rows read for off-page warnings (walked), text items built, charged graph
records, semantic entries, insertion positions, page boundaries and extra layer
runs where instances or selectors change (made), the source projection
the bytes it scans (made), copies
from the previous projection (zero for shared text) and compares in the patch, line breaks the
rows of text analyzed for them and for hyphenation (made), the paragraphs whose settings it asked
for (compared) and the stretches of a language without patterns visited for warnings (walked), line
geometry the adjustments checked for alignment outside matching plan ranges (walked).
Glyph geometry counts each run and line comparison, including the comparison of a held name
or a complete line record when checking a producer origin or a pair from the row walk.
The problems count those read where they are found (made), those taken over into the list of them
all (copied), those compared with what the host has, and those it is told of (encoded): none for a
letter, an Enter or a Backspace, however many there are.
For editing targets the driver counts
one row per chunk made, the reads and equality checks for those rows (compared) and runs of
unchanged rows it takes by reference (walked).
For [page and line moves](PUBLISHING.md#moved-pages-and-lines), the driver counts runs of pages
and individual line moves (made), lines whose items it compares (compared) and exact pages
it reads (walked).
The decorations stage counts each paragraph read (made) and its pieces (walked) for the
colours and strokes of painted lines. This includes checking the paint of a run the
glyph walk reaches on a held page, even when it can keep that run's records.
The display counts placed lines built (made), rows matched (copied), composition lines checked
for their bytes and mappings (compared), and the entries in the page and line directories
it visits (walked). The page-pieces stage counts new ranges of a run
(made), earlier lines compared by value (compared) and placed lines visited (walked).
For [what stands behind a column's lines](PUBLISHING.md#proportionate-updates) the driver counts
the columns it paints (made), those it checks for standing as they did (compared), those it puts
into the publication's lists (copied), and the columns, ranges and lines it visits (walked). The row
writer counts the visits of a build even if the driver finds that its result is unchanged.
Independent verification adds no visits. A column of a page left pending is neither painted nor
visited.
The inspection counts each line whose regions
it builds, each moved region it copies into fresh storage and each visit of its capture. The scene counts each run
of lines it places, each segment of its texts' indexes it moves there and each page of theirs it walks, never a
line. Serialization counts
each packet unit it encodes (the packet's first, a text, a page's, a run's, a line's),
each page's own unit it compares and each page, run, line or unit left out it reads past. HTML counts
directory entries encoded, segments and row blocks walked, retained row entries copied across cuts,
and rows, and in each row its edit targets and calls, written. A kept
row needs no comparison. Verification counts its independent cold write too.

**Reading the exceptions.** Sums of rows in `tests/counted_work.txt` omit flat
stages. The five fields have different costs. Compare like fields with the same
instrumentation and use instruction counts and browser time to judge cost.

For a prose letter in the viewport the growing rows total 396, 1,075 and 2,324.
The graph visits 85, 94 and 97 records. The HTML writer copies two retained
entries and visits 63, 354 and 891 segments and blocks.

A letter in prose or in a story with notes makes one row of editing targets, copies none,
compares two and takes two unchanged runs at each size, in both scopes. Replace All can
affect 200 distinct rows. The driver checks these and a neighbour, once per capture.
In the list document a Backspace writes one owner, one row and one tuple at every
length. The new block keeps 127 other rows by reference. In the overset document
with every page exact a Backspace builds six inspection lines. At the smallest
size three of these lines have just come into the frames and three belong to
the edited paragraph.

Two more documents are counted for what a story's text names elsewhere: one with an
endnote on every third paragraph and one whose every paragraph shows one shared text
value. An edit of the shared-value story makes and copies as few records as one of plain
prose. In another every paragraph has a word in a colour, one underlined, and one struck and
stroked. To draw the changed lines the painter reads the same number of paragraphs at
every length. Four are edited in the middle of what is open: prose that is the
items of one list, that is lists inside the items of another, that one `\block` holds, and
that stands in the cells of one table.
A letter, an Enter and a Backspace there make as many records of the realization, the
view, the inputs of layout and the semantic index at every length; the graph makes the
whole list's piece again, one record an item, and visits each paragraph of the block.

Two documents hold more than one text, and `litryn.publication_counted_work_texts` counts them
by the same rules: prose under a header on every page, whose copies are a text each, and prose
with a heading before every twentieth paragraph that a contents in a paginate of its own lists.

The same test puts a numbered list in the header and another in the footer. The two items
are the only semantic entries. Opening at 17, 103 and 264 pages numbers two entries each time.
Each of two letters typed in body prose numbers zero, both in the viewport and when every page
is exact. The count of entries numbered includes every graph build and sizing retry.
The semantic index test also checks that a body heading which changes a counter retains the
entries for the headings and lists in both margins.

**By depth.** Documents of many lengths do not show work that is done more than once for each
level of what stands in itself, and which so doubles with every level.
`litryn.publication_counted_depth` opens, and types a letter in the innermost of, everything that
can hold itself, at 2, 4, 8 and 16 levels: each command of the catalogue whose body can hold it
again, directly or through others (a list by its items), and groups, artworks, styles, shared
values, values and maths written in one another. It counts the process's instructions, or where
the system does not let it, its processor time. A level from the eighth on may cost at most half as
much again as one before it; the most is now a third, in quotes, titles, lists, arranged groups and
styles of styles, since a paragraph's rows and its semantics read the commands round it. Work done
twice for each level would make one cost sixteen times as much. The depths end at fewer levels
where the language allows fewer: lists eight, groups fifteen, a shape made of shapes seven. A command
that is added is tested without a word there. `--counted-depth-table` prints every cost, and
`--counted-depth-profile NAME LEVELS OPENS LETTERS` repeats one for a profiler.

The graph counts visits and records across all its builds
([PUBLISHING](PUBLISHING.md#the-graphs-builds)). For a letter in prose or in the notes story
the graph visits 85, 94 and 97 records at 17, 103 and 264 pages. It makes one text
item each time. The page and frame definitions and the layer row stand. In the overset
story each written page has its own locations to check and move. The graph makes one record
and visits 660, 3,780 and 9,558.

An Enter visits 123, 126 and 135 records in prose, 131, 134 and 143 where it splits a
paragraph that shows a shared value, and 152, 164 and 176 in one that a `\block` holds: the
declarations [stand](PUBLISHING.md#the-graphs-text-chunks) in each. They stand in the two
documents with mistakes as well. One is set as a book is and its `\document` writes an option
twice. A letter visits 114, 123 and 126 records there. In the other a tenth of the paragraphs
have a `\block` with an option in error. A letter visits 181, 710 and 1,677, about four for each
mistake, whose places in the source move, and makes one record.

The layer count measures stored rows. Each page still binds and outputs its own
rows. Collector visits exclude work inside other readers such as semantic
indexing. Count their outputs separately and keep checking instructions.

In a thread of 17, 103 or 264 generated pages, placing one anchored wrap
on the last page adds one visit and two records at every size. The
`litryn.page_geometry` test subtracts the same graph with no anchor and
checks the last page's wrap and the preceding range. It also checks that the graph without an
anchor makes the same number of records at all three sizes. A running
head on the first page with one graphic on the rest takes the same
visits and records at every size and produces one off-page warning.
A separate case checks text placed on pages 57 and 101 of a run of
otherwise empty cycles, with two copies on page 57.

The column input test repeats an alternating pattern, changes phase and
restores it at the next boundary. Eight samples suffice at every size,
including 100,000,001 logical columns. It checks the retained representation.
The editor shares page and body frame definitions by side. Resolving their
positions in placement, glyph geometry and scene assembly still costs more
as the document grows.

At `7dc4ab53b`, on the letter workload below, frame setup cost 0.045, 0.049
and 0.049 million instructions in prose. With notes it cost 0.170, 0.815 and
2.011 million. Column setup and staging the retained regions took about
0.002 and 0.001 million respectively at all sizes in both stories. Finding
and pairing marks with bodies still took 0.125, 0.767 and 1.960 million with
notes. Splits in the shortest notes story averaged three frame setup calls
per edit (ten in the three-edit run, four in the one-edit run), against one
at each larger size (six and four). Count the passes as well as work per pass, including the cost of placing retained
lines at their new columns.

Enter and Backspace still work after 10,500 blanks. At 40, 400 and 800
blanks, inserting one at the end writes two target tuples and three row
headers, removing it writes one tuple and two headers. Each writes one owner.
All targets share one logical offset. Check directory work independently. Follow the
[dependency order](ROADMAP.md#one-incremental-design) and check the writer
and installation timings at each handoff.

**Planning an edit**

What an edit made on the page reads before it commits follows the edit, not the text round it.
`litryn.planning_reads` counts the records of the syntax tree, of the authored result and of the
caret geometry, and the bytes of the source, read to plan a letter, an Enter, Backspace inside a
word and at the edge of a paragraph, a heading, a list item and a quote, Delete before a heading, a
letter, a brace and Backspace in a `\verb`, a letter and Enter in a `\verbatim`, a deleted and a
replaced word, a paste, a mark, and a size, list or heading set on a word or a paragraph. It does so
near the start and near the end of texts of 17, 104 and 265 pages, with 4 and with 20 pages in view:
in prose, and at the first two lengths in one `\block`, in a `\block` within it and in one list. The
syntax records must be equal, and so must the bytes but for the digits of the paragraphs' own
numbers; the other records may differ by the steps of a search by halves. The bytes leave out the
one copy of the whole document that the commit makes as the new revision's text.
At a caret inside a word, the check for an empty paragraph reads the same number of syntax
records and source bytes with 1, 8 or 64 comments before the word (`litryn.editing`).

In one paragraph with 64 inline commands, typing before or after them must read the same
number of syntax records. Inserting text as four [separate inputs](EDITING.md#pasted-text)
must read fewer authored records than making the whole edit twice. The test covers both
ends of the paragraph, ordinary prose and a block, with and without copied source. Each
input keeps its own Undo step. A trial whose joins need a fresh parse can still read the
paragraph again.

What is declared before a text is no part of typing in it, whether the text calls it or not. After
4 and after 400 `\command` declarations a letter's commitment and the publication that follows read
as many records and look at as much of the graph kept over the edit, and so do 30 and 900 paragraphs
that call one each: that graph holds the declarations and the place of the document's `\lua`, one
search passes all that is written before the edit, and the calls of the paragraphs the edit left
alone are not run.

A plan therefore never reads a body's children, a story's stops or a paragraph's neighbours from
the first. It asks the tree which child holds a byte (`litryn_syntax_child_reaching`), the order of
a story's stops which comes next (`litryn_native_edit_stop_beside`) and a paragraph's own targets
where it starts and ends.
`litryn.live_lookups` compares these with a reading of every child and every stop. What the edits
make is parsed once, for the plan and its commit together (`litryn_planned_revision`).

Million instructions of the whole command before layout, in prose near the end of the text at 17,
104 and 265 pages:

| Edit | 17 | 104 | 265 |
| --- | ---: | ---: | ---: |
| A letter | 0.60 | 0.68 | 0.81 |
| Enter in a word | 0.95 | 1.05 | 1.21 |
| Enter at a paragraph's end | 1.04 | 1.16 | 1.29 |
| Backspace inside a word | 0.88 | 0.98 | 1.15 |
| A selected word deleted | 0.97 | 1.07 | 1.16 |
| A letter over a selected word | 0.66 | 0.73 | 0.82 |
| Backspace joining two paragraphs | 1.42 | 1.52 | 1.78 |
| Delete joining two paragraphs | 1.43 | 1.56 | 1.66 |
| Backspace joining a heading | 1.81 | 2.00 | 2.07 |
| Backspace joining a list item | 1.48 | 1.65 | 1.69 |
| Backspace joining a quote | 2.01 | 2.17 | 2.21 |
| A word's size | 0.83 | 0.98 | 1.14 |
| A list made of a paragraph | 1.62 | 1.72 | 1.93 |
| A paragraph's space before | 3.4 | 9.9 | 21.8 |

The last builds the document's graph whole to read a length in force, as object and style commands
do, and is not among those counted. In one list as long as the text, Backspace at an item's start
ends the list there and begins another after it: 3.0, 3.8 and 4.5 million at the same lengths.
Pressed again it joins the text and the two lists, 3.6, 4.5 and 5.6, and Delete joining two items
takes 3.5, 4.4 and 5.0. The items such an edit leaves go on in the new list, neither read nor
lowered.

**Instructions outside the record counts**

Steady Callgrind instructions in millions with page ranges and thread-local column order, GCC 13.3 Release, near
the start with every page exact. Subtract the one-edit run from the three-edit run
and divide by two. Each cell gives the whole profile followed by the part in
`litryn_vector_append`, including its callees. The sizes use 247, 1,545 and 3,955
paragraphs. Check every size independently.

| Edit | 17 pages | 103 pages | 264 pages |
| --- | ---: | ---: | ---: |
| Prose letter | 18.54 / 1.95 | 37.97 / 4.47 | 73.56 / 8.72 |
| Notes letter | 23.80 / 2.63 | 70.98 / 8.06 | 158.84 / 18.76 |
| Prose split | 36.74 / 1.99 | 142.13 / 6.24 | 338.15 / 13.46 |
| Notes split | 63.01 / 4.22 | 217.11 / 10.71 | 517.51 / 25.55 |
| Prose join | 36.42 / 2.25 | 59.07 / 4.52 | 99.92 / 7.93 |
| Notes join | 42.32 / 3.27 | 94.64 / 8.00 | 191.44 / 17.49 |

Direct caller edges assign the cost to the code requesting the append. Selected
edges for a letter at 264 pages on `032df3e86` follow, in millions. The vector function itself
uses 2.69 and 6.51 million excluding descendants. Count each call once, including
the ones in shared helpers under the stage requesting them.

| Step | Caller | Prose | Notes |
| --- | --- | ---: | ---: |
| 2 | Realization | 2.41 | 3.81 |
| 2 | Reading order | 0.005 | 1.02 |
| 2 | Taking places | 0.38 | 0.63 |
| 2 | Flow suffix | 0.35 | 0.53 |
| 4 | Optimizer inputs | 0.89 | 1.55 |
| 5 | Box collection | 0 | 1.62 |
| 5 | Story capture key | <0.001 | 1.63 |
| 5 | Page capture key | 0.008 | 0.008 |
| 5 | Scene stream | 0 | 0.80 |
| 6 | Visual targets | 0.001 | 0.65 |
| 6 | Edit capture | 0.58 | 0.57 |
| 7 | Snapshot source cuts | 0.44 | 0.44 |

The column headings give prose pages. With notes the same inputs open at
19, 119 and 305 pages. Split before the numbers 2, 5 and 8 in turn. On the second
split the short story places 740 lines, all body text. The 909 selected lines
include deferred notes. The body rate projects 20 pages and placement must prove
that count on the next attempt. Both larger stories keep their original count
on all three edits. Check the stopped attempt separately from the work of
placing retained lines and compare the resulting pages with cold composition.

**Largest individual costs at 264 pages**

| Workload | Growing rows combined | Dominant records | Next comparison |
| --- | ---: | --- | --- |
| Prose Replace All, 200 matches, viewport | 1,925,272 | Projection 1,855,920 | Hold match count fixed and grow the intervening source |
| Long words, letter, viewport | 11,302 | Composer 7,353 and line geometry 2,530 | Take runs of kept lines instead of each line |
| Single paragraph, letter, whole | 366,322 | Inspection 322,042 and composer 34,088 | Count retained lines and regions across a shifted break |

The composer's make column counts a paragraph searched and composed, each edge its searches try and
each line composed, justified, scaled or spaced by letters. Its copy column counts the states and
lines taken from earlier searches, and one per range of justification, glyph scaling and letter
spacing taken as it stands. Its walk column counts the runs of lines the composition takes and the
rows whose spacing it checks. For a letter in plain prose and in the notes fixture the composer
makes 76 records, copies or holds four, checks one plan and reads two runs at every length in both
scopes. In plain prose a split makes 109 records and reads nine, and a join makes 261 and reads
five. These counts describe the records built or taken. They omit the cost of reading the result,
checking note groups and assigning lines to note areas.

For a letter in plain prose, line breaking and hyphenation each analyse one row of text at all
three sizes and copy nothing: what they found in the other rows stays with those
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#opportunities)). `litryn.paragraph_results` types letters
into paragraphs of 400 to 40,000 words and allows 4,096 bytes read an edit, whatever the length.
`litryn.linebreak` and `litryn.hyphenation` keep random edits of random texts within the same bound.
For a split or join with notes, the number of layout passes still varies.

`shaper_bytes` counts bytes submitted to the paragraph shaper, including probes and
retries, excluding surrounding context and line reconstruction. In each of the two
long single-paragraph fixtures the letter near the start must submit at most 64 bytes
at every length. The end of the plain single paragraph has a separate test. Type
three letters, each with its own publication, at 2, 8 and 20 pages. Check both the
last two pages in view and every page exact. For each letter require at most 64
shaper bytes, 96 glyph records built (including those copied by replay) and 400
shaping record pairs individually compared to resume the search. The shaping names the
input that supplied its unchanged records on each side, including those copied at row
boundaries. These bounds cover the fixture's certified leading run. The comparison count includes scalars, graphemes,
glyphs and clusters. It excludes the separate checks of break opportunities and
hyphenation, which remain in the composer totals.

For the same letter count every spacing check (`spacing_clusters`) and each
original cluster record filled for fitting, tracking or a prepared space
(`edge_clusters`). This fixture needs at most 768 such records. The search reads
its items from the paragraph's key. Count each paragraph's key once across
passes (`resume_inputs`) and the bytes of its item names and dictionary
(`resume_item_bytes`). This input still grows with the paragraph.
On a 20-page paragraph the test inserts a letter, splits and joins near
each end and in the middle, with and without adjustable letter spacing.
Each edit checks at most 2,048 clusters for spacing. Count every intrinsic call
on an original tracking pair, including the joins between rows (`tracking_pairs`).
There are at most 2,048 such calls per edit with tracking and none without.
Language discovery compares the groups of one format within each shaping row it
makes again (`language_comparisons`): none here, where one row holds one format.
Provider work remains separate.
Each edit compares the editing cells and source with a fresh session.

For a letter, split and join near the start of plain prose, shaping makes
1, 2 and 1 paragraphs and visits 2, 6 and 8 pieces at each size in either
scope. Matching stamps let shaping skip the paragraphs between changes.
The edit map also relates sizing passes derived from a common capture.
On Backspace in the note story shaping compares 4, 2 and 2 paragraphs
across the three sizes. Without a compatible predecessor or common capture
the whole input still needs validation.

The margin count comes from the same pieces as the lines. For a letter,
split or join in plain prose, line geometry stays within the constant-work test
at all three sizes for both publication scopes. With notes, Enter and Backspace
still exceed it.

For a letter near the start of plain prose the display makes the 45 line boxes of the page
it changed, at every size and in either scope. The other exact pages are taken from the
last display, each as one reference: one with two pages in view, and 16, 102 and 263 with
every page exact. A split or join makes the 89 line boxes of two pages. In the notes
fixture a letter makes 49. Glyph geometry makes 48 records for the letter in plain prose
and 52 in the notes fixture, and takes the same pages. These references and the line
numbering still grow with the document.

The composer places whole paragraphs. When a paragraph continues onto the next page,
the display can build that page's pieces before it finds the page unchanged. At the
shortest length with every page exact, that page accounts for 15 pieces on a split in
`block`, 30 on a split in `listed` and 117 on Replace All in `table`. Matching pages
can still share their storage.

With every page exact, Replace All at 264 pages reaches 14 runs on held pages
in `dressed` and 11 in `coloured`. All those runs keep their records. Checking their
paint accounts for 14 paragraph reads and 37 pieces in the first case, 11 reads
and 1,067 pieces in the second.

With endnotes and every page exact, Backspace builds pieces on the first two pages
and on the page where the notes begin. Only the first page changes. The first pair
accounts for 29 pieces and 89 lines at each length. The page starting the notes has
28, 67 and 62 pieces over 52, 73 and 70 lines. Its mix of prose and note lines
accounts for the variation in the `endnotes backspace whole page-pieces` row.

On the laptop at `16d505d49`, with two pages in view, publication preparation
for the 264-page plain story took 54.35 million retired user instructions per letter
in the middle, 141.54 million on a split near the start and 75.62 million on a join
there. Against `19d95b314` the letter and join fell by 4.30% and 3.10%. The split
rose by 0.55%. Each figure is the median of the last four of five edits.

For the 1,545-paragraph fixture with a note every third paragraph and two pages
in view, the letter took 122.24 million retired user instructions, the split
250.59 million and the join 425.37 million. The letter fell by 0.19% and the split
and join rose by 1.01% and 0.93%. Fewer copies have not removed the placement walks.
Those measurements count the worker's preparation, excluding the command and browser.

- Dependencies are classified by content and semantics, text metrics, region and flow geometry,
  paint and effects, resources and fonts, and page-dependent generated fields. A local edit
  reflows its story from the right point until a proved convergence boundary; nothing assumes
  every edit is local or invalidates everything by default.
- Reuse comes before final page-byte comparison: proven unchanged semantic, layout and capture
  fragments and page, object and effect results are kept. A page-count change does not discard
  unrelated stories' or objects' results; affected folios, mappings and reference dependents are
  updated. Cache keys and lookups are measured before they change, and exact equality checks stay
  where they prove reuse.
- Inspection transport reuses immutable segments with current publication-bound authority,
  without rebuilding every index to rebind identities. Obsolete work stays bounded and unable to
  install; replay, queues, cancellation, history and the current caret stay correct.
- Paint-only changes do no typography or layout work. Geometry, Boolean results, assets and
  effects are cached by their actual dependencies; GUI serialization is not document-wide where a
  smaller revision key and kept rows suffice; neutral visual properties cause no offscreen work.

| Edit | Expected affected work |
| --- | --- |
| Image opacity or sample correction | Its paint result and effect ancestors |
| Object translation | Its geometry, paint and hit testing; layout only where explicitly dependent |
| Text spelling or local formatting | Changed semantic content and metrics, and downstream layout until convergence |
| Frame width | Its story or thread and dependent placements |
| Shared style or value | The actual consumers of the changed properties or values |
| Asset or font replacement | Its users and their dependent layout and paint results |
| An earlier flow gains a page | The changed flow, and genuinely page-dependent downstream values and bindings |

Warm and incremental results equal cold and full results for layout, paint, semantics, source
mappings and edit authority. Retained-memory peaks, cache eviction, failure cleanup and Wasm
budgets are accounted for. Reuse is an optimization, never a distinct document semantics or a
prerequisite for correctness.

### Capacity

Representative targets and resource profiles are published before tuning: a long ordinary report
of at least 100 resolved pages, and a mixed publication with designed pages, several flows,
unequal measures, images, artwork uses and ordinary typography. Page, nesting, frame and story
counts are never language laws: an implementation limit is redesigned, and only the platform's
memory bounds a document ([DEVELOPMENT](DEVELOPMENT.md#no-artificial-limits)). Precise bounded
failures and low-budget negative controls remain, and per-host support is recorded honestly.

Capacity improves through algorithms, locality and storage. Weakening a fixture, removing text,
changing fonts or geometry, disabling advanced typography or selecting the line composer is not
evidence of an optimization.

One editor session holds at most about 500 KB a page idle, so 400 pages stay near 200 MB and a
1,000-page book near 500 MB. An edit's peak above idle is bounded independently of the document's
length, under 100 MB, and so are Open's and the completion's: they build pages a window at a time,
so their high-water is bounded by the window, not by the document. Both routes meet it: on the
browser-owned Wasm worker, whose heap only grows and is at most 4 GiB, a 1,000-page book opens and
edits. The bound keeps every paragraph's shaping and itemization resident. Re-shaping unedited
paragraphs on demand would save about 80 MB at 400 pages, but a style or width change would then
shape the whole affected story again (about 300 ms at 400 pages, against about 100 ms to compose
it again), and that is the worse product. A derived fact is held once and shared by reference between
display, capture, inspection and sections; one cheap to recompute is recomputed when asked for,
and a transient one is sized to the work at hand, not to the document. [Session
memory](#session-memory) records the owners and the current measurement.

### Responsiveness

The [endpoint definitions](#visual-first-endpoint-definitions) and the
[frozen schedule](#frozen-schedule) are fixed; a five-sample summary is not acceptance.

| Endpoint | Required target |
| --- | --- |
| Usable visual caret, a character in an ordinary paragraph of a 100-page document, line count unchanged | per route below |
| Usable visual caret, any other edit | 100 ms median / 200 ms nearest-rank p95 per session |
| Source acknowledgement | 100 ms median / 200 ms p95 |
| Current source preview | 250 ms median / 500 ms p95 |
| Reveal to usable caret | 100 ms median / 200 ms p95 |
| Sustained typing drain | At most 1000 ms after the last of 80 events at 125 ms cadence |
| Rapid Undo drain | At most 1000 ms after the last of 10 Undo clicks, each at least 125 ms apart and only once Undo is enabled |

Typing aims at one display frame: 16 ms median and 33 ms p95 from the key to the caret's frame on
every route. The binding targets for a character typed in an ordinary paragraph of a 100-page
story (`numbered-prose-1545`) whose line count stays the same are, median / p95 in ms:

| Route | Chrome | Firefox |
| --- | ---: | ---: |
| Native host | 16 / 33 | 20 / 40 |
| Browser-owned Wasm worker | 25 / 50 | 30 / 60 |

They need the edit's work to follow the paragraph and the page it changes: the paragraph composed
again, a proof that every later line keeps its place, only that page captured, serialized, sent
and installed, and one exchange carrying the command and its publication. An edit that moves later
lines publishes the pages up to the edited one first, exact and editable, and the rest after it
([ROADMAP](ROADMAP.md#proportionate-publication)). On a display synchronized to
60 Hz the endpoint includes the wait for the next frame, up to 16.7 ms, so a 16 ms median needs
about 8 ms of work.

Both routes, the native host and the browser-owned Wasm worker, are measured in Chrome and
Firefox with matched fixtures in current source. The measurements cover frame resize, group
transforms, opacity and mask edits, shared style and resource edits, and page-count changes. A new
endpoint's definition and target are frozen before it is measured; acknowledgement is never
relabelled as a usable caret or preview.

A measurement records the exact commit, build, provider and font identities, browser versions,
hardware, power state, background load, sample schedule, every sample, memory, wire size, work
counters and the first functional or performance failure. Incompatible sessions are not pooled,
retries are not selected, tail latency is not extrapolated from small samples, and no speed claim
against another product is made without a controlled comparison. No target is relaxed to
manufacture completion: an unavailable lane or a missed target stays recorded as unmet.

### Correctness and release validation

The smallest owning subsystem is run while iterating, and the complete gates of
[VALIDATION](VALIDATION.md) before acceptance: native GCC and Clang, native and Wasm, provider
lanes, source and allocation-failure tests, numerical and independent layout and output oracles,
stale-edit, transport and history witnesses, and cross-host comparisons. Desktop IME tests need
the operator's separate consent (AGENTS). Intentional language changes update fixtures offline
and deliberately; performance comparisons keep a stable workload and typography; changed
semantics get their own specification and oracle, and no golden refresh hides an unexplained
change.

## Visual-first endpoint definitions

Visual editing is the primary latency path. Source input must be acknowledged promptly and
exactly; its typeset preview and the explicit Reveal action are separate endpoints with their own
targets. All times use the top window's `performance.now()`; iframe marks, native CPU and host
times keep their own origins and are reported nested, never added to top-window intervals. These
definitions are frozen: a changed definition is a new endpoint, frozen before it is measured.

| Endpoint | Starts | Ends | Target, median / nearest-rank p95 per session |
| --- | --- | --- | --- |
| Visual usable caret | page time immediately before the key is dispatched | first animation-frame callback in which the exact current owner has a usable native caret | [Responsiveness](#responsiveness) |
| Source acknowledgement | same | the native command response whose projection equals the expected source is consumed | 100 / 200 ms |
| Source preview current | same | the installation of a publication for that acknowledged revision is adopted | 250 / 500 ms |
| Reveal usable caret | page time immediately before the Reveal click | first animation-frame callback with a usable caret for the revealed owner | 100 / 200 ms |
| Sustained typing drain | final dispatch of 80 events at 125 ms cadence | queue drained with exact source/history and a current usable caret | 1,000 ms |
| Rapid Undo drain | final of 10 Undo clicks, each at least 125 ms after the previous and once Undo is enabled | queue drained, exact original source/history, current publication | 1,000 ms |

The frame observer receives the expected document before the input clock starts. Its last
page-clock read immediately precedes the driver's key or Reveal dispatch. Driver delivery,
engine work, adoption and the frame check all remain inside that interval. Each frame record
also gives the time to install the observer (`observerSetupMs`) and the full interval from
before that setup to the usable frame (`includingObserverMs`). The observer setup includes
sending the expected document across the driver connection. Measurements on builds through
`c339a1864` include that setup in the visual and Reveal times. Source acknowledgement and
preview start at the key as before.

"Exact current owner" means one animation-frame predicate evaluated in the page: the editor model
equals the expected source, the active reader's revision differs from the pre-edit revision, the
command selection names that reader's document, revision, publication and generation, a native
selection exists, the native caret has a nonzero rectangle, and the typed character is painted:
the page holding the caret shows that publication's paint and each glyph run shown over the caret
is drawn (`litrynPreviewInstallation.painted`), so the installed unit carries the new revision's
glyph run for the edited line and it is on the page. The caret is placed in the task that installs
its page and is never drawn ahead of the text it follows. The predicate records the identity it
observed. After the sample, the driver independently requires that identity to equal the settled
acknowledged revision and publication, with exact source and history; otherwise the sample fails.
The frame callback approximates the frame that presents the caret; it is not key-to-photon
latency. Polling (25 ms) remains only for drain and completion checks.

Each passing visual sample is also partitioned into consecutive top-window intervals whose sum
equals its usable-caret latency: dispatch (start to command request), commit (command round trip),
schedule (command response to render request), layout and capture (render round trip), handoff
(render response to installation start), queue (installation start to entry), transfer, staging,
install-commit (staged to committed), adopt (committed to adopted) and caret (adopted to the usable
frame). A run's last record (`summary`) holds its visual samples' caret median and p95 and each
interval's median. The order `visual-only` measures the visual edit alone (the other orders pair
each with a Source edit), and a warm-up count after the extras runs that many untimed samples
first, each checked as a measured one. Each sample records its journey's own reads and checks
around it by kind (`checks`), what a lane spends besides typing. Reflow is observed only where it
is checked, in the editorial samples and the layout controls: the observation fetches and decodes
the whole current artifact, on the 1,545-paragraph story about 4 s a read natively and 12 to 55 s
on the browser engine. Native CPU phases, host encoding, reader marks and secondary requests (every other POST route, with
start and end) are reported inside or beside those intervals without being added to them. The
nested `phases` name an installation's milliseconds: the host's own account of the render and of
the transfer (its `Server-Timing` header, below), the transfer's steps (until its headers, the
body, rebuilding the delta, verifying the digest, decoding), the reader's marks from the
installation's start (reading the body, preparing changed pages' paint, parsing, loading the
packet's changed pages into the reader, adopting, placing the caret), and the usable frame's own
(from the frame's time to its callback, the probe's style and layout, and until the frame's paint
lets the next task run). A sample whose boundaries are missing, out of order or associated with
more than one render or installation remains a latency sample but is reported as unpartitioned; it
is never forced into a table.

## Frozen schedule

The finite schedule is visual-first. Per route (native host, Wasm browser engine) and browser
(Chrome, Firefox): two Field Notes sessions (`field-notes`) of 25 visual and 25 source samples
rotating the first, middle and end article paragraphs; the first session adds one sustained typing
burst (deletion and trusted paste included) and one rapid Undo sequence over ten separately
acknowledged visual characters; the single-frame and mixed paragraph-typography controls
(`single-frame`, `paragraph-typography`) with five samples; the uniform report and the long
paragraph (`uniform-report`, `long-paragraph`, `tests/fixtures/flow/`) with three samples. No
retries, no concurrent builds or tests, and every failed cell stays failed; a capacity refusal
stays a refusal, never an invented timing. Five or fewer samples give no meaningful p95: their p95
is only the largest sample. The summary uses the observed usable frame time. Polls check
the settled result independently. The opt-in exchange log holds up to 1,024 replies per sample,
including property queries. Overflow fails the sample so a truncated log cannot certify the
last receipt.

**All 24 sessions passed at commit `26a364ee8` on 20 December 2026.** The 264 visual edits
and 264 Source edits met every scheduled endpoint. The table gives the highest session median
and highest session p95 independently, in milliseconds, across each lane's six sessions. Drains
are single observations from the first Field Notes session. The [100-page typing
test](#typing-latency) has separate, tighter targets.

| Route, browser | Caret | Acknowledgement | Preview | Reveal | Burst drain | Undo drain |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Native, Chrome | 41.5 / 58.8 | 13.8 / 15.7 | 27.3 / 28.5 | 46.4 / 52.5 | 126.4 | 72.8 |
| Native, Firefox | 44.0 / 53.0 | 15.0 / 15.0 | 27.0 / 31.0 | 19.0 / 28.0 | 127.0 | 36.0 |
| Wasm, Chrome | 41.5 / 79.1 | 12.2 / 14.2 | 30.8 / 34.4 | 49.1 / 52.6 | 126.5 | 68.5 |
| Wasm, Firefox | 51.0 / 67.0 | 13.0 / 14.0 | 34.0 / 43.0 | 20.0 / 28.0 | 127.0 | 60.0 |

The second machine ran one session at a time (Ryzen 5 5600X, Linux, `powersave`, one-minute
load 1.00 to 2.10 at launch, native GCC Release and Wasm, Tinos, headless Chrome 159 and
Firefox 162 on an isolated display). Two separate schedules remain failed. At `277f5921a`,
eight Field Notes sessions failed Show on Page and one typography session failed authorization
(15/24 completed). At `00915593a` the exchange log overflowed in the four bursts (20/24
completed). Their samples are excluded from the table.

## Running the measurements

Two machines take the measurements: the laptop (i7-9750H, 15 GiB) and a second machine with 12
threads shared with other runs. Their load moves every stage together, so a comparison is paired
and alternated in one session, and instruction counts (`perf stat`) stand beside times where load
varies. Medians of ten keystrokes move with the second machine's load as much as with a change.

**Two faces.** Tinos has no ligatures, so a text in it never shows what they cost. Typing, the
counted work and the time to a PDF are measured in EB Garamond too, with protrusion and in words
whose letters it joins (fi, ff, fl, ffi): `joined-prose-1337` (103 pages), the documents `joined`
and `joined-paragraph`, and a sample book. A claim that nothing got slower gives both.

**The responsiveness runner** is an opt-in measurement, not a timing threshold:

```sh
node tests/editor_responsiveness_browser.mjs ROUTE ASSETS WORKER INSPECTION BROWSER \
  CASE COUNT OUTPUT.jsonl DETAIL "" ORDER [COLD] [live-burst,rapid-undo]
```

`ROUTE` is `native` or `wasm` (the Wasm route takes `-` for worker and inspection), `BROWSER`
`google-chrome` or `firefox`, `CASE` one of `field-notes`, `single-frame`, `paragraph-typography`,
`uniform-report`, `long-paragraph`, `numbered-prose-N` (one story of N numbered paragraphs, edited
at its middle one: on A4 with Tinos, 1,545 is 100 pages), `joined-prose-N` (the same in EB
Garamond), `varied-prose-1`, `varied-prose-100` or `repeated-words-512-auto`. `DETAIL` `frame-endpoints` measures the endpoints defined above;
`ORDER` is `source-first`, `visual-first` or `layout-controls`; the extras add the burst and rapid
Undo sequences. Typing latency is

```sh
node tests/editor_responsiveness_browser.mjs native ASSETS WORKER INSPECTION google-chrome \
  numbered-prose-1545 10 OUT.jsonl frame-endpoints "" visual-first
```

with `LITRYN_MEASURE_VISUAL_EDIT=split` for the line-adding edit (Enter at a paragraph start),
`LITRYN_MEASURE_CPU_PROFILE` and `LITRYN_MEASURE_TRACE` for Chrome CPU profiles (100 µs sampling)
and performance traces of each keystroke's window, and `LITRYN_MEASURE_BROWSER_METRICS=1` for
Chrome's cumulative metrics per sample. Timed one by one (`checks`), the reflow observation took
55 to 110 s of a Wasm Firefox sample and every other check together 2 to 5 s; with reflow observed
only where it is checked, that lane runs ten keystrokes in 72 s and Wasm Chrome in 61 s (from 720).

**Clocks.** The worker's `usage.cpuUs` stages and its command's CPU are the worker thread's CPU
time (`CLOCK_THREAD_CPUTIME_ID`), which other processes' load moves only through the caches and
the clock frequency. In the Emscripten build musl's
`clock()` reads `emscripten_get_now()`, so Wasm `cpuUs` values are monotonic elapsed
microseconds. The native host's `Server-Timing` (`apps/editor/host/protocol_stream.mjs`) names a
reply's milliseconds: `worker` until the worker's response begins, `stream` until it ends, `read`
decoding it and resolving its sections, `source` the reply's
[source delta](PUBLISHING.md#update-transport), `json` the reply's encoding and `host` the
rest.

**Opt-in observers.** `serialization` (and `serialization-off`, `serialization-parent`) records
the worker's serialization slots: natively `LITRYN_SERIALIZATION_PROFILE=1` before the worker
starts, which writes bounded `LITRYN_SERIALIZATION` JSON lines to its stderr, and on the Wasm route
`#serialization-profile=1` on a fresh launch URL, which writes them to the page console;
`node tests/editor_serialization.mjs NEW_WORKER PARENT_WORKER` compares two workers. `adoption`
(and `adoption-off`) records up to 64 installation attempts with their queue, transfer, staging,
commit and adoption boundaries (`tests/editor_adoption_observation.mjs`). Neither is a document
setting; default launches read no extra clocks, and recording stops after its bound without
changing editing. No source, packet contents or capability URLs are logged.

**Controls and oracles.** Every reuse has an off switch and a cold equality oracle, and every
optimization leaves every bundled example's PDF byte-identical:

- `LITRYN_PARAGRAPH_EDITS=full` turns off the paragraph-local fast path
  ([PUBLISHING](PUBLISHING.md#proportionate-updates)), the control each typing
  measurement alternates with; `tests/editor_paragraph_edits.mjs` holds it.
- `LITRYN_PUBLICATION_REUSE` (`on`, `off`, `verify`) and `LITRYN_PUBLICATION_SEGMENTS` (`off`) turn
  off page retention and publication segments. `tests/editor_publication_reuse.mjs` compares warm
  against cold on paint, packet, reusable units, snapshot, what the publication answers for the rest
  of it and reader point queries, for one-character, Undo, placement and line-adding edits, on
  stories, keeps, generated pages, images and headings; under `verify` the worker serializes cold
  within each publication, composes again cold any story whose pages were taken from its last
  display, and refuses any difference. `tests/editor_retained_bytes.mjs` and the session case
  `packet_units_are_made_as_read` hold the default's sections, and what they refer to, equal to
  those under `verify`.
- `LITRYN_NATIVE_PLAN_REUSE=off` is the cold composition route: `tests/editor_flow_plan_reuse.mjs`
  requires equal packet, SVG, layout facts and search admission with it.
- Sizing builds one capacity graph a pass (`litryn_native_flow_report.graphs`, checked against
  `passes` by `native_flow_sizing_graphs`). Each pass still builds the whole graph, so a document of
  P paginates builds P graphs of P paginates each: 301 one-page paginates compile in 1.9 s of CPU
  (8.3 s when each paginate built a graph to count its pages too, with lengths summed through a
  128-bit bit division).
- Sizing tries the last ready flows first, their counts, opened and blank pages and written pages'
  places, then what the placement of each try shows ([PUBLISHING](PUBLISHING.md#continuation));
  `report.flow_speculation` (none, exact, rejected or estimated) records which happened,
  `report.flow_speculation_stops` the compositions stopped at placement, and
  `flow_counts_tried_first` in `tests/test_editor_session_publication.c` and
  `breaks_are_counted_from_the_lines` in `tests/page_pass_checks.h` prove each case. An Enter
  that moves the last line onto a new page (numbered-prose-1545, 103 to 104 pages) spends 19 ms of
  CPU on the stopped composition instead of 36 ms on a whole one. A page break put into prose costs
  17, 63 and 160 million instructions at 17, 103 and 264 pages, where drawing the pages to count them
  cost 182, 712 and 1,711 million.
- Inserting a paragraph writes no typography contexts into the update. The page asks
  for the [inspection data](PUBLISHING.md#update-transport) when the transcript,
  a command's contributors or a source excerpt is opened. One answer serves all
  three for that publication. Of the calls an update names those of the paragraphs whose rows it
  writes again.
- SVG and PDF paint the stories' run records by reference. The merged view orders ranges of
  those records and places them on the page (`src/text_svg_publication.c`). The editor checks
  the resulting bytes against a fresh paint without any earlier page or line text.

`tests/editor_typing_feel_browser.mjs` holds key-to-caret over bursts of keys to
`apps/editor/typing-budget.json` ([EDITOR_APP](EDITOR_APP.md#the-caret)).

### Held paste

An additional measurement for step 7. The frozen typing burst has one paste among 80 inputs
at 125 ms intervals. It cannot say whether holding Ctrl+V keeps up. Use a fresh browser on
an idle machine with an isolated clipboard and the route's editor assets as above. Run each
case once in Chrome and Firefox, both native and Wasm.

```
node tests/editor_paste_response_browser.mjs WORKER BROWSER native|wasm repeated|varied|paragraph|plain
```

Each case requests 330 presses at 33 ms intervals at the end of **Copying and pasting**.
`repeated` uses one formatted two-paragraph copy. `varied` changes its identifier and length
on every event. `paragraph` grows one paragraph with varying prose and its Litryn source.
`plain` uses that prose alone. Each press delivers a trusted paste event. A test listener
substitutes the varying identifiers in the clipboard representations used by each case.
`repeated` uses the clipboard unchanged.

Record delivery through the final key and final paste event separately. A slow driver can
stretch the interval between presses. Report the time from the final key to the first
[usable frame](#visual-first-endpoint-definitions) with all copies in order. Match its publication
to its render receipt and the final revision. A later completion of that revision must have
its own receipt. Count commands, renders and publishing graph reads. Require the exact source,
one Undo step per paste, a letter at the resulting caret and two Undos taking back the letter
and the last paste. The working goal is the sustained typing drain of one second at the requested
cadence. This measurement supplements the frozen schedule.

On the native route it meets that goal. Measured on 1 January 2027 on the second Linux machine,
headless and under a load of 12 to 17, one run per case: the time from the final key to the frame
with every copy in order, and how long the presses took to deliver. Chrome's came at the requested
33 ms; Firefox's driver stretched them to 47 to 54 ms. The Wasm route has not been measured.

| Case | Chrome, ms | Presses, s | Renders | Firefox, ms | Presses, s | Renders |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `repeated` | 32 | 10.9 | 330 | 59 | 16.7 | 318 |
| `varied` | 62 | 10.9 | 328 | 75 | 15.5 | 324 |
| `paragraph` | 93 | 10.9 | 265 | 151 | 17.8 | 230 |
| `plain` | 127 | 10.9 | 270 | 196 | 17.1 | 221 |

Two independent tests keep the cost of the backlog visible. In
`tests/editor_paste_burst_browser.mjs` hold the first receipt while 329 different copies
arrive. Require fewer than ten commits for the 330 copies, one Undo step each, a usable
final caret and a click on an earlier pending page. In the counted work tests compare
four different inputs with one equivalent insertion in prose at 17, 103 and 264 pages
and inside a growing paragraph, both with two pages in view and with every page exact.
Require equal counts at every publication stage. Charge each input's text and source
once to individual trials. These checks cover sharing and payload size. Keep measuring
the cost of admission and the cost of one publication as the paragraph grows.

## Load

`tests/editor_load_browser.mjs` loads the built app, a first visit in a fresh profile and a repeat
visit in the same tab, and fails when a number exceeds `apps/editor/load-budget.json` (`--write`
lowers the budgets to the measured numbers with headroom, never raising one). The gate runs it
on both routes in both browsers: the native route in the acceptance lane, the browser-engine route
in the browser-engine lane (`tests/journeys.json`). Bytes are the app's
own assets fetched before the first publication is shown, the same in both browsers; the native
route serves them plain, the browser-engine route in Brotli. Measured on 1 January 2027; the byte
counts are the same in every first visit of a route, on any machine.

| Bytes | Native | Budget | Browser engine | Budget |
| --- | --- | --- | --- | --- |
| Page | 48,731 | 64,512 | 6,549 | 8,192 |
| Scripts | 895,065 | 906,240 | 253,135 | 258,048 |
| Stylesheet | 43,808 | 47,104 | 8,074 | 8,192 |
| Preloaded faces | 93,556 | 96,256 | 93,556 | 96,256 |
| All | 1,081,160 | 1,094,656 | 361,314 | 368,640 |

The scripts are two requests, `app.js` and the first view's one chunk, which the budget holds on
both routes. A part's styles are in `style.css` only where the first view shows the part: one that
loads later brings its own ([EDITOR_APP](EDITOR_APP.md)).

Median times in ms from navigation, three runs per lane on the second machine on 16 December 2026.

| Lane | First paint | First editable | Repeat paint | Repeat editable |
| --- | --- | --- | --- | --- |
| Native, Chrome | 24 | 146 | 20 | 79 |
| Native, Firefox | 94 | 252 | 54 | 203 |
| Browser engine, Chrome | 20 | 322 | 20 | 249 |
| Browser engine, Firefox | 36 | 268 | 19 | 226 |

The native host serves every asset `no-store`, so its repeat visit fetches the same bytes; the app
starts compiling the page frame's geometry reader as it composes, which Firefox's repeat visit
otherwise spent 180 to 220 ms on after the frame asked for it. The browser-engine app is served
content-named, compressed and held by its service worker
([Load on a slow link](#load-on-a-slow-link)).

The font catalogue adds no start-up cost: its faces and licences are fetched only when a document
names a family, and none before the first publication is shown. With and without the catalogue's
families in the manifest, alternated, unthrottled on the browser-engine route on the laptop
(5 December 2026), the bytes before first editable were the same (346,424 in Chrome, 321,972 in
Firefox) and first editable 496 against 481 ms in Chrome (5 runs each, 410 to 620) and 1,247
against 1,267 ms in Firefox (4 runs each, 1,162 to 1,437), within the run-to-run spread.

### Load on a slow link

How the browser-engine app loads over a slow link, measured with
`node benchmarks/editor_load.mjs <browser-app> <google-chrome|firefox> --runs 3` on the second
machine, 5 December 2026. Every request goes through `tests/throttled_link.mjs`, one shared
10 Mbit/s downlink with 40 ms before each response, and the browser runs held to a quarter of one
CPU (`systemd-run --user --scope -p CPUQuota=25%`, Chrome and Firefox headless). A visit is timed
from navigation until the first publication is shown and editable (the preview frame active, its
pane not busy, the source editor present), the page's redirect to its own session included. A
repeat visit is a second navigation in the same profile, after a first visit that let the service
worker hold the whole release. Bytes are those the link carried. Medians of three, ms:

| Browser | First paint | First editable | First bytes | Repeat paint | Repeat editable | Repeat bytes |
| --- | --- | --- | --- | --- | --- | --- |
| Chrome | 1,009 | 5,015 | 3,181,605 | 332 | 2,828 | 0 |
| Firefox | 5,295 | 15,898 | 3,181,605 | 2,096 | 9,109 | 0 |

The served form: Brotli copies (on the wire the engine module is 1,776,041 bytes, the four Tinos
faces 924,043), content-named files at the origin's root so the redirect to the session's page
fetches nothing again, a service worker holding the release, the engine worker started while the
service worker installs, the app's minified split bundle loaded while the engine starts, and the
maths face (838,652 bytes) fetched only when a document first holds maths. A repeat visit moves
nothing but revalidations: Chrome reuses the module it compiled, Firefox compiles it again. The
engine's module and faces are 2.7 of a first visit's 3.2 MB. `tests/editor_load_browser.mjs
--throttled` holds these numbers for the browser-engine route (lanes `wasm-chrome-throttled` and
`wasm-firefox-throttled`); its times run from the session page's own navigation, after the
redirect, so they are lower than the benchmark's.

**Firefox's time to editable**, by the engine worker's own timeline (medians of six, from the
navigation). A repeat visit spends 3.3 s before its engine worker starts (Chrome 0.6 s), 3.5 s
from the module's response until it is compiled (Chrome 0.45 s), 0.3 s in `main` and the first
publication (Chrome 0.75 s) and 2.1 s from the engine's readiness until the first publication is
editable (Chrome 0.5 s). A first visit starts its engine at 7 s (Chrome 1.3 s): Firefox asks for
the page's head files 2 s after the navigation, though the page arrived by 0.3 s, parses the page
twice (before and after the redirect to the session's path), and its app needs 4.1 s after the
engine is ready (Chrome 0.7 s). Every phase is the browser's main thread or compiler starved of
its quarter of one CPU, and the compiler is the largest part: `WebAssembly.compileStreaming` in a
worker takes Firefox 50 to 100 ms unthrottled and 1.4 to 3.2 s at a quarter of one CPU, from the
HTTP cache and the service worker's cache alike, because Firefox compiles every function at once
on all cores and keeps no compiled code between visits. Chrome compiles lazily (180 to 300 ms at a
quarter of one CPU) and keeps the code of a cached response.

**Optimization level.** Release builds are `-O3` with link-time optimization and carry no names or
debug sections (`apps/editor/served_form.mjs` refuses a module with a custom section). By level:
the module's size raw and after Brotli, the cold time to open, trust and publish all 106 bundled
examples in Node (the harness of `tests/browser_engine_examples.mjs`, median of five interleaved
rounds), and Firefox's compile at a quarter of one CPU (median of ten):

| Level | Module | Brotli | Examples | Functions | Code | Firefox compile |
| --- | --- | --- | --- | --- | --- | --- |
| `-O3` | 6,096,745 | 1,776,041 | 1,847 ms | 2,933 | 4,841,811 | 1,954 ms |
| `-O2` | 5,849,890 | 1,743,254 | 1,883 ms | 2,950 | 4,594,022 | 1,896 ms |
| `-Os` | 4,784,220 | 1,507,058 | 1,991 ms | 3,497 | 3,524,958 | 1,605 ms |
| `-Oz` | 4,509,437 | 1,436,115 | 2,085 ms | | | |

`-Os` would save 269 KB on a first visit (about 0.2 s at 10 Mbit/s) and about 0.35 s of Firefox's
compile, for publication 8 % slower at every later edit; the Wasm caret misses its target
([Typing latency](#typing-latency)), so the engine stays `-O3`.

**Kept in the engine.** Code shares from a build with function names and without link-time
optimization (3,464,808 bytes of code): HarfBuzz 21 %, PUC Lua 5.1 about 3 % (89 KB), PNG with
zlib 2.2 % (zlib also writes PDF streams), JPEG and TIFF 0.4 %, hyphenation code 0.1 %; the
patterns are packs outside the engine, fetched on first use (TEXT_COMPOSITION "Packs on first
use"). Fetching Lua or the image codecs on first use would need a dynamically linked side module,
which makes every call across it indirect and the whole engine position-independent, for under
6 % of the code; they stay in. The engine has one colour profile of its own (sRGB, 2.5 KB); the
CMYK output profiles are the app's.

## Typing latency

On 22 December 2026 the Linux desktop ran the 103-page `numbered-prose-1545`
story (A4, Tinos) in Firefox 162.0 and Chrome 159.0.8154.58. Four rounds per lane
alternated which build ran first. Each session typed ten characters one at a time
into the middle paragraph. All 32 sessions passed the source, history and caret checks.
Each cell gives the median and nearest-rank p95 of 40 keys in ms. The candidate
code matches `f12e83d3b` and the baseline matches `1452cff57`. Setup installs
the observer before dispatch. Inclusive includes that setup.

| Lane | Target | Baseline caret | Candidate caret | Setup | Inclusive |
| --- | --- | --- | --- | --- | --- |
| Wasm, Firefox | 30 / 60 | 38.5 / 45 | 38 / 52 | 8 / 10 | 47 / 61 |
| Wasm, Chrome | 25 / 50 | 24.6 / 55.4 | 24.2 / 52.6 | 6.8 / 7.8 | 30.75 / 62.3 |
| Native, Firefox | 20 / 40 | 32.5 / 41 | 33 / 41 | 8 / 10 | 42 / 50 |
| Native, Chrome | 16 / 33 | 20.25 / 32.3 | 19.8 / 31.3 | 7.7 / 9.3 | 27.85 / 40.3 |

**Only Wasm Chrome meets its median target. Wasm Chrome and native Firefox miss p95.**
The paired sessions
do not establish a consistent latency improvement. These are typing measurements
only. The [frozen schedule](#frozen-schedule) also covers other actions and fixtures.

Step 7 tracks fixed cost on both routes. On this fixture the working median goals
are at most 5 ms through scheduling and 8 ms for transfer plus staging in Firefox,
3 ms and 4 ms respectively in Chrome. Take the sum per key before finding its
median. Report each interval separately too. Check handoff, installation and the
usable caret frame for displaced work. The end-to-end median and p95 targets above
remain binding.

All 160 candidate keys have a complete timing partition. Columns below are
medians in ms. The first includes dispatch, commit and scheduling. Handoff includes
the queue. The last includes adoption and the wait for the usable caret frame.
Medians of intervals need not add to the median total.

| Lane | Through scheduling | Layout and capture | Handoff | Transfer | Staging | Install commit | To caret |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Wasm, Firefox | 9 | 13.5 | 0 | 5.5 | 5 | 1 | 2 |
| Wasm, Chrome | 3.7 | 10.35 | 0.6 | 1.6 | 3 | 0.5 | 1.9 |
| Native, Firefox | 9 | 8 | 1 | 4 | 5 | 1 | 2 |
| Native, Chrome | 4.85 | 7.6 | 0.4 | 1.5 | 2.8 | 0.5 | 1.85 |

Transfer plus staging took a median 12 ms in Wasm Firefox, 4.7 in Wasm Chrome,
9 in native Firefox and 4.4 in native Chrome. Both phase goals are unmet in every lane.

A separate session per lane on `5704d39a2` measured ten Enter edits
(`numbered-prose-1544`, visual split).
All four passed the same checks. Dispatch to usable frame took 38.7 / 53 ms in native
Chrome, 56.5 / 76 in native Firefox, 48.2 / 85.2 in Wasm Chrome and 80.5 / 94 in Wasm
Firefox. With ten samples p95 is the slowest edit.

The [caret search](EDITING.md#relocation) checks the source intervals of the existing
segments. With all pages exact, typing in the middle of the eight-line pages in
`relocation_reads_its_page` checks 146 positions and Undo checks 144, on both 8 and 64 pages.
The search checks 13 and 15 segment records respectively, including binary search.

With a [destination viewport](PUBLISHING.md#pending-pages), Show on Page requests the
sheets its scroll may expose in the same request as the target page. A separate comparison
with `a82bef37f` showed all four native first keys overlapping a render of the previous
revision there. With the destination viewport each key had a single render. All first
keys count in the table.

A typed command is one exchange carrying its reply, its render and the render's update, streamed as
each is ready ([EDITOR_APP](EDITOR_APP.md#rendering-ahead)). The rest of the caret is the page's.

### The worker's part of a keystroke

The driver follows [paragraph edits](PUBLISHING.md#the-paragraph-local-edit).
The following bounds apply to groups of the worker's `usage.cpuUs` stages in ms.

| Worker stage | Work | Bound |
| --- | --- | ---: |
| Semantic | Semantic preview | 0.3 |
| Shape | Shaping, line analyses | 0.2 |
| Line break, discovery, replay | Composition, justification, expansion, tracking, protrusion | 0.4 |
| Geometry | Line and glyph geometry | 0.6 |
| Capture, inspection | Display capture, page moves, inspection, visual targets | 1.5 |
| Outlines, serialization | Presentation lists, scene, serialization | 1.7 |
| Sum | | 4.7 |

The same 40 candidate keys per lane give these stage medians. Sum is the median
of per-key sums. The stage clocks start after story evaluation and cover only
part of the interval to the usable caret. Native uses thread CPU time. The Wasm
clock has coarse resolution in Firefox. A zero can include work. Serialization
is included in the preceding column. Do not add it again.

| Lane | Semantic | Shape | Line break through replay | Geometry | Capture and inspection | Outlines and serialization | Serialization alone | Sum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Wasm, Firefox | 0 | 0 | 1 | 1 | 2 | 2 | 2 | 6 |
| Wasm, Chrome | 0.10 | 0.15 | 0.90 | 0.70 | 1.20 | 1.30 | 1.30 | 4.50 |
| Native, Firefox | 0.117 | 0.110 | 0.635 | 0.645 | 1.363 | 1.282 | 1.281 | 4.286 |
| Native, Chrome | 0.123 | 0.110 | 0.666 | 0.696 | 0.986 | 0.992 | 0.990 | 3.634 |

Wasm Firefox exceeded the median sum bound. Every lane exceeded the composition
bound. Whole publication on the 3,955-paragraph prose fixture takes 83.82 million
instructions for a letter and 352.16 million for an early split. With notes the
figures are 171.93 and 531.14 million. Both split ratios exceed the 1.5 goal.
These worker measurements use the [instruction protocol](ROADMAP.md#one-incremental-design).
They have different scope from the browser timings.

### The page's part of a keystroke

Each candidate sample parsed at most one page. In Wasm Firefox the median
verification inside transfer was 3 ms and installation keys inside staging took
2 ms. The install commit includes page replacement. The frame endpoint does
not isolate SVG insertion, browser style, layout or paint. Use a separate browser
trace to attribute those costs. Keep trace overhead out of acceptance samples.

**What the background completes.** Only the pages at most four from the view are made exact once
typing rests ([PUBLISHING](PUBLISHING.md#pending-pages)), so neither that batch nor the typing after
it follows the document's length. Million instructions in the native engine at 17, 103 and 264 pages
with two pages in view, 2 January 2027: an edit at the top of the text, and the same edit with the
batch after it; each of ten edits follows the completion of the one before.

| Text | Edit | Edit alone | With its completion | The completion |
| --- | --- | ---: | ---: | ---: |
| Prose | letter | 7.1 / 7.9 / 9.4 | 7.6 / 8.7 / 10.6 | 0.5 / 0.8 / 1.2 |
| Prose | Enter | 4.9 / 11.3 / 23.2 | 106.0 / 113.2 / 126.2 | 101 / 102 / 103 |
| Footnotes | letter | 15.4 / 16.6 / 18.6 | 20.6 / 21.9 / 24.7 | 5.2 / 5.2 / 6.1 |
| Footnotes | Enter | 16.0 / 22.4 / 34.9 | 72.8 / 80.3 / 94.2 | 57 / 58 / 59 |

An Enter moves the lines of every page after it, so its completion lays out four pages anew, at
every length the same work. Keep the [update transport](PUBLISHING.md#update-transport) and
installation proportional to what changed in either state.

### Line-adding edits

Enter at a paragraph start of `numbered-prose-1544` (`LITRYN_MEASURE_VISUAL_EDIT=split`), which
moves every later line, measured 5 December 2026 on the second machine shared with another
journey: 337 / 1,038 ms native Chrome, 535 / 1,659 native Firefox and 482 / 1,707 Wasm Chrome,
missing the 100 / 200 ms target. Staging (about 100 ms: every later page's units change and are
decoded), inspection (50 ms) and capture (26 ms) dominate it. It has not been measured again since.

Through the native worker alone on the same story, in one process over ten pairs of keystrokes in
the middle paragraph (medians, a loaded machine, so the ratios are the evidence): a character that
keeps its paragraph's lines costs the worker 90 ms of CPU and sends a 338 KB update; a word that
adds a line costs 350 ms and sends 5.9 MB, because every later page is composed, captured and sent
again. Leaving the pages past the viewport pending ([ROADMAP](ROADMAP.md#proportionate-publication))
does the first case's work plus the edited pages' composition, and sends those pages alone.

### A letter in a header

The document's written header or footer text is an input of the copies that show that slot
([EDITING](EDITING.md#headers-and-footers-on-the-page)). A letter there reuses the body and other
margin stories, and composes the slot for the pages in view alone; the other pages are pending until
they are asked for ([PUBLISHING](PUBLISHING.md#copies-of-repeated-texts)). A shared page can keep
the editing and inspection chunks of each story whose lines stay together. Page pieces supply the
glyphs of their runs in order of first appearance, even when a changed header shares their page. The
editing index merges the segments' runs into its order by target and reads no cell of a page it
keeps ([PUBLISHING](PUBLISHING.md#proportionate-updates)). For a header before
a root paginate, a probe ending at the start of the paginate allows the parser to rebind the
incoming checkpoint. When the writer sends references to unchanged body lines, it restores only the
needed units.

On prose of 247, 1,545 and 3,955 paragraphs (17, 103 and 264 pages) under a header of a word and the
page number, with two pages in view and every page completed before, a letter in the header takes
12, 35 and 78 million instructions in the native engine and one in the middle of the text 17, 25 and
39 (`perf stat`, the difference of a run of twelve edits and one of two, on the second Linux
machine). One copy is composed at every length. What grows is that the header is written in
`\document`, whose settings every text takes: each text is evaluated and laid out again, its lines
taken from the last composition.

A problem in text stands in where it is and the document composes ([LANGUAGE](LANGUAGE.md)
"Problems and their stand-ins"); only the paragraph holding it is shaped again, its stand-in a run
of its own. Measured on `examples/editor-prose-100.litryn` through the publishing SDK's native
worker (Release, editor profile, Tinos), on the laptop at load 4 to 8: each keystroke is one source
edit and its composition to a current publication, 30 in the middle of the document after 5 to
warm up; the median of four runs' medians, with their range:

| Keystroke | Time | Shaper calls |
| --- | --- | --- |
| Problem-free | 15.9 ms (15.0 to 16.2) | 17 |
| Beside a call to no command (`\nosuch`), same paragraph | 18.5 ms (17.8 to 19.6) | 35 |

## Capacity in the running editor

`tests/editor_capacity_browser.mjs` (part of the editor-browser gate) opens the 110-page report
(660 paragraphs by default, `LITRYN_CAPACITY_PARAGRAPHS`) and the bundled "Mixed publication and
its closure" in the real editor, makes three edits in each and requires exact source and a current
preview after each; a refusal is recorded with its diagnostic, never as a timing. Its last timed
run (commit `02884158`, 2 November 2026, the laptop), acknowledgement and preview ranges, process
RSS from the same memory census:

| Route, browser | Report open | Report ack | Report preview | Worker live / peak | Browser RSS | Mixed open | Mixed ack | Mixed preview |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Native, Chrome | 12.5 s | 249 to 277 ms | 4.8 to 5.2 s | 672 / 896 MiB | 2.70 GiB | 1.53 s | 28 to 95 ms | 65 to 250 ms |
| Native, Firefox | 19.6 s | 148 to 524 ms | 5.1 to 6.2 s | 672 / 896 MiB | 4.58 GiB | 1.69 s | 92 to 196 ms | 172 to 358 ms |
| Wasm, Chrome | not remeasured | | | | 1.45 GiB | 758 ms | 47 to 229 ms | 153 to 510 ms |
| Wasm, Firefox | not remeasured | | | | 1.99 GiB | 1.01 s | 54 to 138 ms | 172 to 460 ms |

The report's preview misses its 250 ms target on both native lanes. The Wasm route has no fixed
heap cap (its 32-bit 4 GiB heap is the platform width); the report on that route has not been
timed without one. Larger documents are in STATUS "Large documents".

## Session memory

`tests/editor_session_memory.mjs` opens numbered prose in one session on either route, shows its
first 52 pages, types a burst at its middle paragraph (a paragraph broken, then five letters), makes
its e-book and its PDF and loads the document in another tab, printing after each step the native worker's resident
set and high-water mark, or the Wasm module's heap, which only grows, so its size is its high-water
mark. The native route on 1 January 2027, the Release build on the second machine; the Wasm route
has not been measured since pages far from the view stopped holding records:

| Pages | Open and six keys, resident | A page | Its e-book made | Its PDF made |
| ---: | ---: | ---: | ---: | ---: |
| 103 | 124 MB | 1.20 MB | 138 MB | 141 MB |
| 264 | 186 MB | 0.70 MB | 225 MB | 233 MB |
| 406 | 287 MB | 0.71 MB | 306 MB | 319 MB |

No key raised the high-water mark that opening left. A counting allocator by call site gives what
the session holds: with the first 17 of 264 pages exact, 101 MB after a letter, 383 KB a page, within
the 500 KB [required](#capacity). The rest of the resident set is what opening used and let go. By
owner, in KB a page: the persistent sequences' blocks 49, the composition's lists 35, shaping 33, the
paragraphs' results 25, the four stages' records of each line 21, the optimizer's state 19, the text
itself 18, the lines' own records 16, and the records of the exact pages, sections and sources the
rest.

An output composes the pages still pending [a few at a time](PUBLISHING.md#pending-pages), so it
adds little to what the session holds. A tab that loads asks for its first page alone: at 264 pages
its publication takes 6 ms and no more memory. Only a client that reads whole pages has every page
written at once: 2.5 s and 463 MB. Opening is bounded too: it packs the records it shapes every
16,384 characters, its line engine holds the measures of as many clusters, and what the line search
works out of a broken word goes with its paragraph. Its highest point stands 10 MB above what it
keeps at 103 pages, and 12 MB at 264.

## Direct calls

A page of N direct `\rectangle` calls, compiled to PDF by the CLI on the laptop (`--check` for
time, `/usr/bin/time -v` for peak RSS, a counting allocator by call site for each phase's peak):

| Calls | Time | Peak RSS | Parse | Lowering | Graph and setup | Composing and writing |
| --- | --- | --- | --- | --- | --- | --- |
| 1,000 | 0.09 s | 24.1 MB | 10.6 MB | 16.4 MB | 16.6 MB | 15.9 MB |
| 10,000 | 0.74 s | 159.1 MB | 104.9 MB | 158.1 MB | 120.7 MB | 142.4 MB |
| 50,000 | 3.6 s | 811.0 MB | 523.5 MB | 885.7 MB | 565.8 MB | 682.0 MB |

Time is linear, about 0.07 ms a call, and memory about 16 KB a call: one publication graph whose
nodes share rows for effects and wraps (376 bytes a node), a graphic's rare parts shared (1,056
bytes), and builders writing into blocks. Lowering's peak is the process's at every size: its
syntax cache (about 5 KB a call) and scratch vectors (about 4 KB) are live while it builds.
Constructs nested `d` deep parse in about `d²/2` steps (16 nested groups in 0.03 s).

## Native builds

**Link-time optimization.** CPU of the CLI's cold compile of `numbered-prose-1545` and of a
1,200-paragraph document (400 sections of a heading and three long paragraphs), and of the native
worker typing 30 characters (20 on the laptop) into `numbered-prose-1545`, each arm alternated with the other over
ten rounds (eight on the laptop) in one session, editor profile, commit `aa95137c4`; the paired
difference of link-time optimization against none, median and range:

| Build | Machine | 1,545 paragraphs | 1,200 paragraphs | Typing |
| --- | --- | --- | --- | --- |
| Clang 21 ThinLTO | aarch64 VM, CPU time | −4.2 % (−4.7 to −3.5) | −4.7 % (−5.4 to −3.9) | −4.1 % (−6.6 to −2.2) |
| Clang 23 ThinLTO | laptop, user cycles | −4.4 % (−5.9 to −3.1) | −4.9 % (−5.7 to −4.5) | −5.7 % (−9.9 to −4.0) |
| GCC 15 LTO | aarch64 VM, CPU time | +4.4 % (+3.6 to +5.6) | +4.9 % (+4.4 to +5.4) | +5.3 % (+3.7 to +7.6) |
| GCC 16 LTO | laptop, user instructions | −1.1 % | −0.4 % | +22.0 % |
| Clang 21 ThinLTO programs against GCC 15 | aarch64 VM, CPU time, commit `941b8fe42`, 60 keys | −7.8 % (−8.6 to −7.2) | −10.3 % (−10.7 to −9.9) | −2.7 % (−3.1 to −1.1) |

Every Clang round was faster and every GCC round on the VM slower, so a native Clang Release
build links with ThinLTO (`LITRYN_NATIVE_LTO`, on by default; off links as before) and a GCC build
does not. The last row is the documented editor and product build against the GCC build with
tests (3.48 to 3.21 s, 14.20 to 12.73 s, 2.61 to 2.55 s), every round faster. Every PDF is byte-identical. ThinLTO needs Clang for C++ too (`CXX=clang++`, for the
vendored HarfBuzz) and `llvm-ar`; without them the build links as before and says so at configure.
It applies only to a build of the programs alone: built with ThinLTO on the VM's four cores, the CLI
and the worker took 188 s against 127 s and their code is 7 % smaller (8.05 to 7.52 MB for the
CLI), but the editor profile's every target, tests included, took 1,811 s against 184 s, and a change
to one source file 1,373 s against 5 s, each test program linking the whole engine again, so
builds with tests or benchmarks link without it. The programs' link keeps a ThinLTO cache in the
build tree (the linker's cache directory option, for the GNU linkers, LLD and Apple's): on the
laptop a change to `src/linebreak.c` then relinks both programs in 7 s and one to `src/vector.c`,
which the whole engine imports, in 32 s, against 38 s for any change without the cache.

**Appends.** A vector's append checks its capacity before calling growth, and the hottest
single-element appends (shaping's scalars, glyphs and clusters, line composition's runs, clusters,
mappings and bidi records, the composition signature) use `litryn_vector_push`,
whose copy has the element's size where it is called. Profiled with call graphs on the VM, the
appends' own work and copies fell from 4.5 to 1.8 % of the 1,200-paragraph compile and from 6.4 to
2.1 % of `numbered-prose-1545`'s; paired as above (GCC 15, VM CPU time; laptop instructions):

| Change | 1,545 paragraphs | 1,200 paragraphs | Typing |
| --- | --- | --- | --- |
| Capacity checked before growth | −1.4 % (−2.5 to −0.3) | −1.3 % (−2.5 to −0.5) | −1.9 % (−5.1 to 0) |
| Inline single-element copies | −1.8 % (−2.5 to −1.1) | −1.0 % (−1.9 to −0.1) | none (−0.4 %, −2.3 to +3.8) |
| Both, laptop user cycles | −1.7 % (−3.1 to −0.3) | −1.7 % (−2.7 to −0.6) | none (+0.1 %, −6.4 to +7.8) |
| Both, laptop user instructions | −3.6 % | −2.7 % | −3.6 % |

In the editor on the second machine (`numbered-prose-1545`, native route, four alternated rounds,
GCC build of commit `b1c4d5b0e` against `aa95137c4`), the caret's paired difference was −1.2 ms
(−4.5 to +0.8) in Chrome and +1.5 ms (−3.0 to +4.0) in Firefox, and the worker's render CPU −0.4
and 0.0 ms: within the noise of a 55 to 63 ms caret.

A keystroke's copies are a different matter: 9 % of the typing worker's samples are whole-array
appends of the story's kept results (the paragraph optimizer's splice, kept line-break analyses,
realization splices, the publication's serialization), copies at memory speed
whose size follows the story rather than the edit. Sorting is under 0.1 % of a compile.

**Candidate lines and glyph placement.** The varied prose below tries 1.66 million lines
left-aligned and 428 thousand justified for the same 252,212 ends. A candidate takes its
measurements from its two ends ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)).
Placement checks each expansion or suppression against its fragment and uses the run and
glyph span already read for each cluster. A run's clusters share a baseline. Each pen keeps
its rounded position until a displacement changes it ([TEXT_COMPOSITION](TEXT_COMPOSITION.md)).

Each column pairs two cold PDF builds on the second machine (GCC 16 release) that differ
only in the named work. The numbers are billions of user instructions for the whole compile.
Both placement builds use the two ends of each candidate, shared shaping rows and the same
packed display records. Each pair produces identical PDF bytes.

| Text | Alignment | Pages | Measuring candidates | Placing glyphs |
| --- | --- | ---: | ---: | ---: |
| 3,955 numbered paragraphs | Left | 264 | 33.39 to 31.91 | 17.14 to 16.89 |
| 3,955 numbered paragraphs | Justified | 264 | 30.30 to 30.02 | 15.39 to 15.07 |
| 185,000 words of varied prose | Left | 276 | 49.88 to 42.43 | 24.57 to 24.28 |
| 185,000 words of varied prose | Justified | 271 | 42.60 to 39.82 | 21.94 to 21.54 |

With the prose cut to 264 pages for each alignment, the placement pair takes 23.52 to 23.25
and 21.43 to 21.06 billion instructions. `litryn.glyph_geometry` checks that fragment
measurement and glyph placement together read 12,288 clusters for 12,288 emitted clusters
and calculate one baseline for each of 4,096 runs. It checks that measurement reads each of
the 24,576 glyphs once and that placement scales one position per glyph when each glyph
advances only in x. The position check includes the initial vertical pen and every offset
and advance.

**Plans between a compile's passes.** `litryn compile` sizes a text, then sets it on the pages it needs;
the second pass takes the first one's line plans. Numbered prose on the laptop, GCC release build,
against every pass searching for itself, the PDFs equal:

| Pages | Instructions | Peak resident | Peak allocated |
| ---: | ---: | ---: | ---: |
| 5 | 1.30 to 1.01 G | 32 to 32 MiB | 20.5 to 21.0 MiB |
| 64 | 20.5 to 12.1 G | 221 to 245 MiB | 211 to 216 MiB |
| 256 | 80.5 to 47.0 G | 839 to 862 MiB | 831 to 854 MiB |

At 64 pages most of the rise in resident memory is freed blocks the C library keeps (measured with
glibc). `examples/tables.litryn` takes 22 % fewer instructions, `examples/editor-prose-100.litryn` 16 %
fewer.

A search with a store holding plans measures a paragraph's clusters only when it comes to the
paragraph, and finds a byte's cluster by its paragraph, since most paragraphs take their plans and
are never read; it builds the byte directory an eager search starts with once it has come to half
its paragraphs. An empty store (a compile's first pass, a session's opening) gives no plan, and its
search is eager from the start. So a text whose lines depend on their place on the page, which finds
few plans again, costs what it costs without plans (`examples/text-wrap.litryn`, 0.4 % fewer
instructions); opening numbered prose costs 3 to 4 % less at 16 to 256 pages, and a key the same.

**What only makes a file.** Nobody asks queries of what `litryn compile` makes, so it makes no edit
target, gap, editing index or region (`LITRYN_PUBLICATION_QUERIES_NONE`, [OUTPUT](OUTPUT.md)), and
every format's bytes stay the same. The goal is a 264-page PDF in under 3 s on the maintainer's
laptop; on 1 January 2027 283 pages took 1.6 s there justified and 2.2 s left-aligned (Typst 0.15.1
took 1.7 s for a text of 264 pages). Numbered prose in Tinos 12.1pt, hyphenated, with protrusion
and glyph scaling of 99 to 101%, GCC 16 release build on the second machine:

| Text | Pages | PDF | PDF, peak resident | `--check` |
| --- | ---: | ---: | ---: | ---: |
| Justified | 111 | 5.38 G | 102 MB | 4.50 G |
| Justified | 283 | 13.54 G | 231 MB | 11.31 G |
| Left-aligned | 111 | 6.15 G | 139 MB | 5.30 G |
| Left-aligned | 283 | 15.54 G | 324 MB | 13.37 G |

G is a thousand million user instructions.

**From the display to the file.** The writer reads a line's records together, orders its
glyphs once and uses the display's line and cluster ranges directly. The font plan takes each
cluster's text and width together. A page already in reading order needs no glyph boxes for
page order. With these changes and inline rounding for small products, against the compile
that already omitted editing data, on the same GCC release build setup:

| Text | Alignment | Pages | PDF | Peak resident (MiB) |
| --- | --- | ---: | ---: | ---: |
| 3,955 numbered paragraphs | Left | 264 | 33.64 to 29.25 G | 454 to 453 |
| 3,955 numbered paragraphs | Justified | 264 | 23.52 to 19.23 G | 394 to 374 |
| 185,000 words of varied prose | Left | 276 | 62.65 to 56.89 G | 517 to 516 |
| 185,000 words of varied prose | Justified | 271 | 40.37 to 34.92 G | 503 to 485 |

The varied prose uses paragraphs from the project documents in the same style as the numbered
text. All four PDFs and the bundled examples are byte-identical across the two builds.
`litryn.native_scene` checks the writer's storage for a page of 180 short lines (9,180 glyphs)
against a 2 MiB bound. The order scratch holds a line of glyphs and a page of line and graphic
units. Writing the `TJ` delimiters only at transitions reduced the number of appends to the
writer's buffer on that page from 39,181 to 20,101. The same test bounds the whole page to
fewer than three appends per glyph.

**Letters that join, and text of two directions.** A line that hangs its edges was composed
wherever it held a ligature, a letter with its marks or text against its paragraph's direction,
and one such line made its whole paragraph search every start again. The search now works those
lines out from their two ends as it does plain text
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#embedded-levels)). User instructions for a PDF, set as
above on the same machine:

| Text | Pages | Before | Now | `ligatures: false` |
| --- | ---: | ---: | ---: | ---: |
| One paragraph of 24 sentences rich in ligatures, EB Garamond | 2 | 500.63 G | 0.42 G | 0.41 G |
| 3,423 paragraphs rich in ligatures, EB Garamond | 264 | 21.68 G | 12.56 G | 13.03 G |
| 185,000 words of varied prose, EB Garamond | 279 | 757.19 G | 22.42 G | 22.41 G |
| The same prose, Tinos | 271 | 21.70 G | 21.65 G | |
| 1,000 paragraphs of Hebrew with numbers and English words, Tinos | 87 | 29.63 G | 6.97 G | |

Every PDF is the same file as before. `exact_lines` (`src/stage_work.h`) counts the lines that a
publication's searches composed to know them, `height_lines` the chosen ones composed once more for
their heights alone.

**One long paragraph.** User instructions of one letter typed in the middle of one paragraph, up to
the finished publication, in million: Tinos 12 pt, justified and hyphenated, with protrusion and
glyph scaling of 99 to 101 %, on the x86-64 GCC release build. The text is one sentence repeated,
each time with its number:

| Text | 40 sentences | 120 | 400 | 4,000 |
| --- | ---: | ---: | ---: | ---: |
| Latin | 53 | 49 | 53 | 124 |
| Latin with many ligatures, EB Garamond | 131 | 163 | 321 | 133 |
| Latin, four stretches of each sentence strong or emphasised | 74 | 74 | 102 | 212 |
| Hebrew with numbers | 89 | 163 | 34 | 97 |
| Hebrew | 41 | 48 | 57 | 100 |
| Latin with Hebrew words | 65 | 149 | 354 | 148 |
| Latin with a drop cap | 60 | 54 | 56 | 119 |
| Latin with a first-line style | 62 | 56 | 58 | 100 |
| Latin, `composer: line` | 95 | 182 | 48 | 84 |
| Latin, `letter-spacing: (min: -1%, max: 1%)` | 73 | 71 | 77 | 218 |
| The same with one Hebrew word in the middle | 73 | 71 | 79 | 202 |
| Hebrew with numbers, `letter-spacing: (min: -1%, max: 1%)` | 104 | 193 | 45 | 152 |
| Latin, `tracking: 0.02em` | 62 | 69 | 67 | 113 |
| Latin, `word-spacing: (min: 80%, desired: 95%, max: 133%)` | 73 | 68 | 72 | 147 |
| Latin, a column 45 mm wide | 43 | 45 | 48 | 169 |
| The same, `letter-spacing: (min: -1%, max: 1%)` | 50 | 53 | 58 | 229 |

One paragraph with forced breaks, in parentheses when an edit searched all of its parts again:

| Text | 40 lines | 120 | 400 | 1,200 |
| --- | ---: | ---: | ---: | ---: |
| A listing, a break after each line | 12 (14) | 22 (32) | 33 (69) | 63 (181) |
| A verse, a break after every third line | 18 (34) | 28 (87) | 36 (229) | 56 (607) |

A document that is one `\verbatim`, a letter near its start, in its middle and near its end:

| Lines | 247 | 1,545 | 3,955 |
| --- | ---: | ---: | ---: |
| Before each line was read by itself | 92, 96, 95 | 448, 453, 455 | 1,113, 1,121, 1,121 |
| Now | 33, 35, 38 | 45, 53, 52 | 77, 78, 71 |

The search resumes near the letter in all of them
([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#resumed-search)), and composition,
justification, glyph scaling and letter spacing make the lines that the letter changed. All lines
are placed as they were chosen, the kept ones in runs with their plan's values and the others with
what the search worked out ([Kept lines](PARAGRAPH_OPTIMIZATION.md#kept-lines)). Words with single
spaces between them are one item and one mapping ([Itemization](TEXT_COMPOSITION.md#itemization)),
so the stages that read these do as much for a long text as for a short one. The places where a line
can end are made, and the text there measured with its letter spacing, desired spacing and glyph
scaling, where a search reads them, and the paragraph's key is made of its rows'. Text composed line
by line measures the ends that its next line can have. A paragraph whose first passes fail, as many
do in a narrow column, ends each of them near where it fails ([Dead
starts](PARAGRAPH_OPTIMIZATION.md#dead-starts)). The parser and the authored update take over the
styled stretches that an edit leaves alone ([Incremental parsing and
lowering](FRONTEND.md#incremental-parsing-and-lowering)), and realization and the edit targets the
parts of the paragraph that hold them ([Realization by chunk](PUBLISHING.md#realization-by-chunk)).
What still grows with the paragraph is what reads each of its lines, to place it and to find the
lines of its pages, and each of its styled stretches: their line height and the count of the graph's
nodes. The loops over the text itself take eight bytes at a time where none of them needs a look
(`src/eight_bytes.h`), in ASCII and in scripts of two bytes a character, as Hebrew, Greek and
Cyrillic. Some of these letters give nearly every line past them another break: at 400 sentences in
the texts with many ligatures and with Hebrew words, at 40 and 120 in the one composed line by line.

Each kind of edit in the middle, where the words of every sentence are drawn at random:

| Edit | 40 sentences | 120 | 400 | 4,000 |
| --- | ---: | ---: | ---: | ---: |
| A letter | 131 | 52 | 155 | 128 |
| Backspace over it | 131 | 53 | 155 | 129 |
| Enter | 180 | 125 | 253 | 183 |
| Backspace that joins the two paragraphs again | 211 | 148 | 282 | 198 |
| Twenty characters at once | 99 | 156 | 216 | 205 |

And where four words of every sentence are strong or emphasised:

| Edit | 40 sentences | 120 | 400 | 4,000 |
| --- | ---: | ---: | ---: | ---: |
| A letter | 172 | 63 | 80 | 199 |
| Backspace over it | 171 | 63 | 80 | 199 |
| Enter | 158 | 139 | 138 | 333 |
| Backspace that joins the two paragraphs again | 185 | 166 | 167 | 347 |
| Twenty characters at once | 147 | 153 | 205 | 325 |

In that paragraph where all of it stands in the body of a command, at 40, 400 and 4,000 sentences
(commit `14ac1b8dc`):

| Command | A letter | An Enter | The Backspace after it |
| --- | ---: | ---: | ---: |
| `\item` | 64, 66, 161 | 172, 249, 650 | 168, 1,340, 14,537 |
| `\quote` | 53, 86, 109 | 99, 247, 388 | 107, 280, 341 |
| `\footnote` | 199, 82, 172 | 250, 327, 462 | 282, 352, 419 |
| `\format(font-size: 11pt)` | 92, 66, 95 | 195, 294, 671 | 228, 308, 626 |
| `\underline` | 216, 104, 189 | 202, 188, 491 | 230, 217, 436 |
| `\cell` | 192, 102, 580 | 194, 637, 1,341 | 221, 663, 1,362 |
| `\heading` | 59, 149, 327 | 158, 164, 599 | 161, 187, 623 |

A heading's text is read whole for its title: about half of those 327 million. A cell stands on one
page with all of its lines, and each line of a page shown costs about 50,000 instructions however
little of it changed. A Backspace at an item's start takes the words out of the list, to another
measure, so that all their lines are other ones.

They follow how many lines get another break before the rest stands as it did, and how many of those
are in view. Where one sentence repeats, an Enter can give every later line another break: with
5,000 lines after it that is 1,135 million instructions.

A line under text is [cut round the letters](OUTPUT.md#strike-rules) that reach into it, and a
letter's outline is read once for all of its kind on the pages drawn: with those words underlined one
by one a letter typed costs 154, 180 and 190 at 40, 400 and 4,000 sentences.

A stored deflate stream (`--pdf-uncompressed` samples) allocates only its block, framing and
state. On the x86-64 GCC build this reduced the smallest and largest allocations from 21,336
and 86,807 bytes to 368 and 65,839 bytes. Compressing states still use 22,168 to 348,888
bytes. `litryn.deflate` checks the stored block plus 1 KiB bound and the allocation sizes
against the allocator's records.

## Artwork instances

Each use of an artwork whose inputs differ from its defaults draws a hidden instance, one per
distinct set of values, shared by every use giving the same values
([PUBLISHING](PUBLISHING.md#reusable-compositions)). Instances are lowered once per set, so their cost does not grow with the
number of uses. With the CLI (`litryn compile`, Clang release build, Tinos) on the laptop, time the
mean of 20 runs (`perf stat`) for the first and the median of seven for the second, memory the peak
resident size:

| Document | Time | Memory |
| --- | --- | --- |
| 200 uses of one artwork, 20 distinct sets of a length, a colour and an angle (10 pages) | 101 ms | 21.0 MB |
| 2,000 uses of the same 20 sets (100 pages) | 0.53 s | 103 MB |

## PDF file size

A PDF's objects that are not streams go into object streams indexed by a cross-reference stream
([OUTPUT](OUTPUT.md#pdf-file-structure)), and a structure element names its first page once and
holds that page's content as bare MCIDs ([OUTPUT](OUTPUT.md#tagged-pdf-profile)). On the aarch64
VM, editor profile, GCC 15 Release, against the classic cross-reference table (commit `fd68dc7da`):
the bytes `litryn compile` writes, and the CPU time of the writer alone
(of a scene composed once, the median of five writes), eight rounds alternating the two builds:

| Document | PDF bytes | Write CPU |
| --- | --- | --- |
| `numbered-prose-1545` (103 pages) | 530,338 to 157,281 (−70.3 %) | 189.8 to 192.8 ms (+1.6 %, +1.1 to +2.1) |
| 1,200 paragraphs (160 pages) | 806,950 to 260,503 (−67.7 %) | 281.0 to 285.4 ms (+1.5 %, +0.7 to +1.8) |
| The 99 bundled examples that write | 2,828,835 to 2,031,821 (−28.2 %; each −1 % to −73 %) | 255 ms summed over the 91 set in Tinos, +4.2 % (+3.9 to +4.4) |

Every PDF is smaller and reads the same: `pdftotext` and Poppler's structure tree (`pdfinfo
-struct-text`) give identical output for all 101 documents. The write's extra time is deflating the
object streams' text, about 8 µs for every kilobyte the file loses on a long document (up to 25 on a
short one), so it grows with the saving; the whole compile's CPU stays within its noise (−0.2 % to
+0.1 %, three rounds of the CLI on every document, measured with the object streams alone). Packing
64 objects to a stream instead of 128 writes 0.6 % more over these documents and 256 only 0.2 %
less. A compressor fills its distance codes by range rather than walking 32,768 distances, which
halves a blank page's write (72 to 38 µs on the laptop) and keeps the small documents' added cost
proportional to their structure.

## Measured limits

The cases [STATUS](STATUS.md) lists as broken or partial, as last measured.

**Held keys.** `tests/editor_typing_feel_browser.mjs`: 60 keys at 33 ms intervals, a letter held and
then Backspace, median / p95 in ms from each key to the caret's move, in a document of 2 paragraphs
and in one of 700 (over 100 pages), against the engine's per-key target of 16 / 33:

| Route, browser | Letter, 2 paragraphs | Backspace, 2 paragraphs | Letter, 700 | Backspace, 700 |
| --- | --- | --- | --- | --- |
| Native, Firefox | 55 / 71 | 46 / 57 | 418 / 525 | 418 / 554 |
| Native, Chrome | 82 / 110 | 77 / 111 | 444 / 618 | 371 / 470 |
| Wasm, Firefox | 52 / 107 | 77 / 104 | 539 / 685 | 481 / 611 |
| Wasm, Chrome | 107 / 155 | 71 / 111 | 692 / 865 | 644 / 833 |

A key's request leaves before the page's refresh: isolated keys on the native route take 0 to
1.5 ms median from key to request, 2.4 ms at worst, in Firefox and Chrome on both documents. Every
lane loses no key, draws no backward or hidden caret frame and makes one Undo step a burst.

**Longer documents and edits.**

- A keystroke that moves lines to later pages of a 50-page story reaches the caret in about 184 ms.
- Typing at 550 pages reaches the visible page in about 0.6 s, its round trip about 275 ms.
- An edit moving pages at 550 pages takes about 1.4 s of worker and 1.45 s of installation; each
  moved page's paint unit, about 67 KB, is sent, hashed and staged whole.
- 550 pages open cold in about 12.5 s, idle at about 1.32 GB and peaking at 2.19 GB over 40 edits;
  1,000 pages open in 42 s, an edit's render takes 21 to 25 s and the worker peaks at 6.64 GB.
- On the browser-owned Wasm route Field Notes reaches the caret after idle in about 158 ms against
  100 ms.
- `report_capacity` (110 pages) compiles natively in 5.2 s at 711 MiB.
- A 2000-word justified paragraph crossing measures composes in about 1.7 s, and a keystroke inside
  it takes about 1.4 s, the paragraph composed again.
- A document using a library's artwork (19 pages) types as one with the artwork written in it:
  176.9 ms against 175.5 ms a keystroke, median of 80.
- PDF output deflates a large smooth PNG with alpha at level 6 in about 4 s at 3000×2000.
- A hard shade copies text as glyph outlines, about 1.4 KB a glyph in PDF.

## A project of faces in the browser engine

Writing and opening a `.litryn-project` that carries the Font catalogue example's faces (11.9 MB),
timed by `tests/editor_font_catalogue_browser.mjs` on the browser engine on the second machine,
unthrottled, 6 December 2026, one write and one open each: written from the press of **Save
project** until the download is on disk and decoded by the journey; opened from the file's choice
until its document is published in the carried faces.

| Browser | Written | Opened and composed |
| --- | --- | --- |
| Chrome | 1,033 ms | 424 ms |
| Firefox | 1,676 ms | 390 ms |

The project's JSON is encoded by `TextEncoder`, its base64 by `Uint8Array.toBase64` and
`fromBase64` (the strict decoder proves it canonical), its entries hashed side by side; the host
and the editor pass project, file, proof and source bytes through the same coders
(`apps/editor/host/project.mjs`).

## Source storage

The source store's piece tree ([EDITING](EDITING.md#piece-tree)) bounds a local edit by tree height,
the boundary leaves and subtrees it touches, its payload bytes, local rebalancing and the nodes a
covered deletion actually releases; an edit in the middle of a large source never rebuilds every
live piece. Range traversal is one seek and then the visited pieces, never a prefix scan or a
flattened copy. Sequential typing at one cursor coalesces into one added-backing piece; random
edits may add pieces, but height and local work stay bounded by the tree. A deletion covering whole
subtrees prunes them without enumerating their pieces, and releasing them is counted work. A
byte-identical transaction (cancelling multi-edit batches included) makes no revision, root
publication or backing change and allocates nothing after validation. Compaction is explicit
whole-state maintenance outside the edit latency contract; already canonical storage compacts as
an allocation-free no-op.

With `LITRYN_BUILD_BENCHMARKS=ON`, `litryn_source_bench` measures source editing and traversal,
`litryn_edit_bench` reports source work for edit cases, and the lexer, parser and authored
benchmarks consume heavily fragmented source, so frontend cost is never inferred from contiguous
input alone. Timings are local observations, not cross-machine thresholds; the regression contract
is exact bytes and revisions with bounded local structural work, and regression tests cover
cancelling batches as well as identical replacement. Comparison rules are in
[VALIDATION](VALIDATION.md).
