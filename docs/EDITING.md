# Editing

Editing turns a visual or source intention into one exact, owned transaction on the authored
source bytes. This document owns the source store and its transitions, the private planners' edit
contract, forwarded and native edit authority, whitespace and line-break
editing, and deletion with its Unicode boundaries. [LANGUAGE](LANGUAGE.md) owns what source means;
[FRONTEND](FRONTEND.md) lexing, parsing, lowering and their incremental replacement;
[EDITOR_APP](EDITOR_APP.md) the session, protocol, history and browser gestures; [OUTPUT](OUTPUT.md)
cells, stops, packets and their versions.

Every route keeps these invariants:

- Source bytes are the one authority. An edit proves an owner and a source mapping and emits exact
  byte edits; it never reserializes a model, invents an inverse, flattens content or guesses a
  selection. Unsupported structure is an explicit refusal, never permission to delete.
- An edit is staged completely and bounded before commitment; a refusal or failure before commit
  changes no source, revision, history, publication, selection or output. A real change is one
  source transaction, one revision and one Undo step.
- Stale or wrong-object requests refuse even when bytes and revision numbers match; revision
  wraparound refuses. Lost responses replay and changed payloads refuse as
  [EDITOR_APP](EDITOR_APP.md#source-replacements) states, and after commit a derived failure never
  rolls source back ([EDITOR_APP](EDITOR_APP.md#ownership-and-commit-boundary)).
- The caret relocates to the plan's exact finalized post-selection, or where nothing shows there to
  the stop beside it that [Relocation](#relocation) names; an old stop is never reused.
- Preedit and composition never mutate source. Geometry, hit regions, component ancestry,
  provenance and navigation groups grant no edit authority; generated content is edited only
  through an explicit forward.
- Full lexing, parsing and lowering, and a cold session compile after each
  committed test edit, are the oracles of every incremental path.

## Source and journal

### Bytes are authority

Editable source bytes are the persistent authored representation; syntax and semantic models
derive from them. New documents are UTF-8 without a BOM. The store keeps arbitrary bytes exactly
(BOMs, malformed UTF-8, NUL, high bytes, CRLF, LF, lone CR), with no normalization, repair,
newline conversion, terminator or C-string reading; encoding errors are diagnosed above it. Offsets
and lengths count bytes. A byte offset is a position in one revision, not an identity. No anchors or
public snapshots exist.

The editor opens any bytes. Each maximal run of bytes that are not text (no well-formed UTF-8 holds
them, or they are control characters other than a tab, a line ending and U+0085) stands in as one
U+FFFD on the page, marked wherever it is set (problem 3380, [LANGUAGE](LANGUAGE.md) "Problems and
their stand-ins"), one caret stop that Backspace or Delete takes whole. Source draws each malformed
run, each NUL and each run of other controls as a box of its bytes in hexadecimal
([EDITOR_APP](EDITOR_APP.md#source-projection)), one caret stop too. Typing beside them keeps them.
What is typed on the page is text throughout, without CR, so no edit there makes such bytes, and
those left alone are saved exactly.

[`include/litryn/source.h`](../include/litryn/source.h) declares an opaque `litryn_source` and
states each call's contract: `litryn_source_create` (initial revision 1), `litryn_source_destroy`,
`litryn_source_length`, `litryn_source_revision`, `litryn_source_copy` and `litryn_source_visit` at
an expected revision, `litryn_source_apply` (one atomic batch) and `litryn_source_compact`. Its
allocator owns all backing, its context borrowed until destruction; there is no global registry.
Invalid or stale copies leave the destination untouched. Traversal visits nonempty borrowed spans in
logical order without flattening or allocating, its chunk boundaries unspecified, and a callback
error stops it. Borrowed spans live until the next byte-changing commit, successful compaction or
destruction (across failed edits and no-ops); they are not snapshots, and a visitor must not mutate
its source. Insertion spans may alias each other or borrowed spans. Nothing public exposes a piece
index or backing tag.

### Batches and revisions

An edit is `(start, delete_length, insert_pointer, insert_length)` over the half-open pre-edit
range. All edits of a batch refer to the same revision; insertions do not shift later starts (in
`abcdef`, `[1,3)`→`X` and `[3,5)`→`Y` give `aXYf`). Starts strictly increase, each at or after the
previous deletion's end; adjacent edits are valid, duplicate starts and insertions inside a
deletion are not. Empty insertions and batches are valid; NULL only with zero counts.

Apply and range reads require the expected revision, else `LITRYN_ERROR_REVISION_MISMATCH`, even for
an identical batch. Each byte-changing transaction increments the revision once; zero is reserved.
At `UINT64_MAX` a change returns `LITRYN_ERROR_LIMIT` while a byte-identical batch still succeeds. A
result identical to the committed stream (edits cancelling at different offsets included) succeeds
with no allocation, backing change or revision. Revisions identify states of one source only. On
any failure bytes, length, revision and borrowed spans are unchanged. Hosts serialize access;
allocator callbacks must not reenter, and their side effects are not transactional.

### Piece tree

The private store has an immutable base backing, an append-only add buffer and a high-fanout piece
B-tree of dense piece descriptors (backing, offset, nonzero length) and checked child widths and
counts. Nodes (up to 32 records, half-full target; private tuning) come from fixed-capacity slabs by
integer index, so growth never relocates them; empty source has no root. Published nodes are
immutable: a transaction copies only mutated paths under checked reference counts; commit publishes
and releases the old root, abort rolls back new slots. Contiguous pieces of one backing coalesce,
so typing at one cursor stays compact.

A seek costs O(tree height + leaf capacity); copy and visit cost one seek plus what they visit. An
edit streams only the changed envelope when the length is equal, returning early when identical,
stages insertion bytes (so they may alias), applies edits from the highest offset down, and
reserves the add buffer last, after which nothing can fail. Edit work scales with tree height,
boundary leaves, affected regions, payload and nodes released, never the total piece count
([measurements](EDITOR_PERFORMANCE.md#source-storage)).

### Compaction

`litryn_source_compact(source, expected_revision)` is explicit maintenance, never run by edits. A
stale revision returns `LITRYN_ERROR_REVISION_MISMATCH`; success keeps bytes, length, identity and
revision (also at `UINT64_MAX`) and emits no transition, so token streams and trees stay current.
Canonical storage returns `LITRYN_OK` without allocating; otherwise a minimal replacement is staged,
validated and swapped in, failure destroying only the staged copy. Success invalidates borrowed
spans; peak memory briefly holds the old storage plus one copy.

### Transitions

`include/litryn/change.h` describes one committed byte-changing transition from revision R to R+1:
per change its old start, deleted and inserted lengths, starts strictly increasing, deletions
disjoint, lengths, arithmetic and consecutive nonzero revisions checked. The caller supplies the
transaction actually committed; the value cannot prove history. A no-op or compaction makes no
transition. Mapping helpers translate only wholly unchanged ranges; a zero-width position touching
a change is rejected. Every derived layer updates from it
([FRONTEND](FRONTEND.md#incremental-parsing-and-lowering)).

### One journal

Source editing (a revision-bound UTF-16/LF projection, independent of rendering), visual and
formatting commands share one source transaction participant and byte journal; source editing is
never a fallback for a refused visual command. Undo restores exact bytes as a new revision, also
while syntax is broken; no-op and refused commands keep redo
([typing and Undo](EDITOR_APP.md#typing-and-undo)).

An empty story shows one transient caret line without a marker. Typing there writes between its
braces [in the form of its body](#written-source). A paginate or story holding only directly
written free anchors, whitespace and comments keeps that first writing line. The one insertion
position follows the last anchor and stands below any later comments. The current paragraph
identifies the authored body. The general edit checks the commands with an explicit
`anchor: free` and the intervening bytes (`litryn_general_edit_empty_stop`). Indirect calls and
generated objects give no such authority. The anchor takes no blank hit region over the writing
line. Deleting a story's last `\blankline` or last text, leaving only whitespace, empties its
braces (comments keep the marker).
The caret line is no Paragraph: what is set there is written round what will be typed
([settings before any text](#settings-before-any-text)). A `\document` declaration is
protected non-rendering source; a document with no story has no editable target, and no clearing
removes metadata.

## The edit contract

### Planners and admission

[The general edit](#the-general-edit) plans prose at a caret and over a selection, [Enter](#enter),
Backspace, Delete and the first words in an [empty paragraph](#empty-paragraphs-and-blocks).
Text typed inside a literal body [is its bytes](#text-in-code).
Ordinary story text has DIRECT_STORY authority, supplied
Content FORWARD_INPUT ([below](#forwarded-editing)). Planners own no clipboard, history, IME or
shaping; each command proves its own interior domain, and arbitrary owner mutation is refused.

A limit or allocation error leaves all caller outputs untouched.

An intention names the exact source object, SourceId, revision, syntax/authored result and current
publication; handles and stops are snapshot-local. Payload pointer/length consistency is checked
before decoding (NULL with nonzero length is INVALID_ARGUMENT); NULL/zero is an empty payload,
refused as literal input. Outcomes are a prepared change, an approved no-op or an unsupported
capability (`litryn_authored_edit_capability`: UNSUPPORTED_TARGET, UNSUPPORTED_BODY,
UNSUPPORTED_SELECTION, UNSUPPORTED_REPLACEMENT, UNSUPPORTED_MALFORMED_TEXT,
UNSUPPORTED_STRUCTURED_BOUNDARY, UNSUPPORTED_BOUNDARY_TRIVIA,
UNSUPPORTED_SHARED_FORMAT, UNSUPPORTED_PROFILE, UNSUPPORTED_CREATION_BOUNDARY).
Invalid or stale associations and operational failures are errors. A refusal of structure, spacing
or an emptied side is a missing [general edit](#the-general-edit). The session locates a refusal at
the bytes it would have changed. The reasons are `profile` (PROFILE), `source` (MALFORMED_TEXT,
REPLACEMENT), `cell-boundary` for a range from a table's cell to text outside the table, `caption`
for Enter that would put a paragraph between a caption and its picture or table, and `problem`
for an edit beside a paragraph holding a problem, such as a command left open, which only
Source mends, or one that would make another in a document that holds some. A form the general edit
does not rewrite, or its check refusing in a document that holds none, is unnamed: an internal
error, a fault. The edit sweep (`litryn.edit_sweep.*`) counts one as a missing edit, and fails on
any key a paragraph's caret or text refuses with no name.

### Selection and mapping

A selected slice uses BEFORE_NEXT at its start and AFTER_PREVIOUS at its end; an empty slice at a
Paragraph edge keeps that endpoint's content-side affinity, a caret its own. Atoms map whole:

| Atom                 | Display              | Source                                             |
| -------------------- | -------------------- | -------------------------------------------------- |
| LiteralBytes         | its UTF-8 scalars    | exact bytes                                        |
| EscapedPunctuation   | one scalar           | the whole escape                                   |
| HorizontalWhitespace | one ordinary U+0020  | the whole ASCII space/tab run                      |
| SoftWhitespace       | one ordinary U+0020  | the whole LF, CR or CRLF                           |
| ExplicitSpace        | one preserved U+0020 | the whole command                                  |
| HardBreak            | one LF               | the whole command, with derived line-edge coverage |

No position inside a scalar, escape, command or CRLF is invented; empty blocks use their insertion
origin, never a fabricated Text; relied-on UTF-8 must be valid. Carets are the native stops. A
mapped range is a coordinate, not permission.

### Plans and finalization

A plan owns its bytes, the exact source-object/revision expectation and its post-selection (a
range for formatting, else a caret tagged POST_TEXT, POST_BLANKLINE or POST_PARAGRAPH_START),
keeps no borrowed span and may outlive its frontends; same-revision compaction keeps it valid. A
no-op emits zero edits and keeps the revision; satisfied formatting keeps its range, literal
replacement collapses to its caret. The coordinator checks the exact source object and revision
before borrowing the edits (`litryn_general_edit_batch`). The session checks every pointer, order,
disjointness, lengths and arithmetic before committing the batch. The current Text or object grants
only its admitted Content. The journal compares each replacement with the bytes it would remove.
When every one is unchanged, it takes no step. The inline format writer joins edits that touch,
trims matching prefixes and suffixes at UTF-8 boundaries and omits empty changes (`edits_join`).
The caret comes from the actual spelling, shields and headers included. Hosts never subtract guessed
lengths or try the other affinity.

### Literal input

Input is displayed text, never markup: typing `\format{hello}` inserts escaped source. Only `\`,
`{`, `}` and, directly in a row's body, `|` are escaped; hyphens are written as typed, and a `--`
an edit leaves at a line's start with a space, a tab, a line ending or nothing after it, where it
would open a comment, is written `\--`. A hyphen that an edit puts or brings right after a soft
hyphen stands in its place, and no soft hyphen is put in before one, since `\--` is two hyphens
(`ko\-ne` with one typed is `ko-ne`); one of a `\--` that an edit parts from the other is a plain
one (`litryn_general_edit_hyphens`, over what every planner writes). Other punctuation, at a line's
start too (`=`, `-`, `1.`, `//`), stays as typed. A name character typed after a bare atom gets
`()` at that seam; commands may begin intraword (`pre\format(font-weight: 700){fix}es`). No edit
makes a comment of text or text of a comment. Spellings are never normalized on load, save or
unrelated edits. Malformed UTF-8, CR, NUL and controls refuse; a tab is one intended space; LF
becomes `\newline`, U+2029 a paragraph break ([pasted text](#pasted-text)); spaces follow the
[literal encoder](#literal-spaces). An atom the editor writes (`\newline`, `\blankline`, `\space`,
`\tab`) is bare, its name ended by `()` only where what follows would continue it (a letter, a
digit, or a hyphen, which a letter typed after it would join), make it qualified (a dot with a
letter after it) or attach to it (`(`, `{`, `[`), never before a body. A sentence's dot keeps it
bare (`\tab.`); a letter later typed, pasted or brought by a deletion right after that dot ends the
name before the dot in the same edit (`\tab().x`): one rule, `litryn_edit_name_needs_end`, with the
terminator one constant (`LITRYN_EDIT_NAME_END`), which every planner applies to what it writes,
reading what follows through the rest of the edit. Typing or pasting over a selection what it
already shows (a space over `\space` or a run of spaces) keeps bytes, revision and publication, and
the caret goes after it, as it does after a paragraph break that Enter is pressed over. Only
necessary bytes change; newly exposed punctuation may need a shield or wider footprint, and line
endings, BOM and stored bytes are never repaired.

What stands beside an edit reads as it did, whether it types, deletes or formats: the bytes round
each of its changes are read through the whole batch by the parser's own rules (`seams_settle` in
`src/edit_general_write.c`, which the format writer calls as `litryn_general_edit_seams`). A name
that what follows would continue gets its `()` (Strong off in `a\space\strong{word}` gives
`a\space()word`; `a\newline\strong{word}` keeps its break). Brackets that would be a command's
literal body, and two hyphens that would open a comment, take a backslash (`a\tab\strong{[}[b`
gives `a\tab\[[b`). Nothing written keeps a group in braces from the command before it that has no
body: spaces, tabs and one line ending between them still let it attach, and a blank line, a comment
or other text does not. So where an edit would make a group (`BARE_GROUP`, a problem of its own) a
body, and its text with it leave the page, it refuses as `problem`, with Source available to mend
the group: the comma deleted from `a\tab,{b}`, X from `a X {b}`, whose space `\space` would write,
a space typed beside the one of `a {b}`. X deleted from `a X{b}` gives `a {b}`. `{}` is always its
command's one body, so a later `{` is a bare group.

### Text in code

Inside one `\verb` or `\verbatim` ([LANGUAGE](LANGUAGE.md#literal-text)), the general edit reads
the payload and writes the typed bytes without escaping them (`src/edit_general_code.c`).
When the delimiters would change the text on reading it back, the writer chooses a literal group.
It starts at level zero for braces or the existing level for a group, increasing it as needed.
Typing `{` after `a` in `\verb{a}` gives `\verb[[a{]]`, and cutting `\verb{a {b} c}` after its
`{` gives `\verb[[a {]]` (`litryn_general_respelled` in `src/edit_general_write.c`). New lines
use the document's line ending, including any needed beside the delimiters. Existing line endings
stay as written. A typed line break in a `\verb` displays as a space. The writer doubles it where
the closing delimiter would take it. At the end, where it shows nothing, the caret stays before
it. Enter parts a `\verb` as it parts any command in a line.
The lines of a `\verbatim` keep the indentation they share, which it does not show: a line that an
edit begins there takes it once it holds text, and one left with nothing loses it. A `\verb` left
with no text goes, and so does a `\verbatim`.

### Written source

What the editor writes reads as a person would write it, and the bytes already there are never
reformatted. One writer owns the form (`src/source_form.h`): the file's own line ending (its first
line's), the indentation of the place written at, and two spaces more for what a construct holds on
lines of its own.

The first text of an empty body, typed or pasted, stands on a line of its own where the body is a
`\paginate`'s or is written over several lines, the closing brace on the next line:
`\paginate(text){}` and `\paginate(text){⏎⏎}` both give `\paginate(text){⏎Typed⏎}`, and Enter and
more text `\paginate(text){⏎Typed⏎⏎Next⏎}`. It goes to the end of the first line there that holds
nothing, so none is added where one waits (`litryn_general_empty_paragraph`).
After free anchors, which take no room, it goes on the line after the last one's. A body written on
one line (`\footnote{}`, `\cell{}`, a frame's) takes it inline. Deleting the last text empties the
braces, or leaves those anchors alone, and the next is written in the same form.

An object standing free that is drawn, placed or moved to a text's line stands on a line of its own
before the paragraph that line opens, and before the commands opening with it (a `\strong`, a
`\heading`): `\paginate(text){⏎\ellipse(anchor: free, …)⏎First words.⏎}`. In a `\paginate`'s text
it always does, in an item, a `\block` or a `\quote` where that paragraph starts a line of the
source. Before a later line of a paragraph, and in the text of a cell, a caption, a note or a command
of the document's own, it stands in the text, as a line ending there would show a space. The page is
the same either way. Moved away or deleted, it takes its line with it
(`litryn_general_edit_object_place`, `litryn_form_line`, `litryn_form_own_line`).

A `\list` stands where its first paragraph stood, each `\item` on a line of its own two spaces
deeper, or as deep as the items of the list it joins, and its brace on a line at the list's own
indentation. A list in an item stands on lines two spaces deeper than that item, and an item that
goes [a level in or out](#levels) as deep as its new neighbours. Where an item leaves its list and
others follow, the list closes before it and opens again after it with the spaces it is written with
inside its braces, so both parts stand as the whole did.

An option is written `name: value` with `, ` between two, or `name:value` and `,` when compact source
is asked for (`source_format`). One written into a list that has options follows their spacing, the
list's first separator within a line deciding, for every part of a record too. After the last it
takes a line of its own where each option there has one, and goes on the last one's line in a list
wrapped by hand; before one that starts its line it takes a line of its own (`litryn_form_compact`,
`litryn_form_option`, `litryn_form_tight`). An option taken away takes its separator and its line
with it, so that one added and taken away leaves the bytes before. One given in place of another,
an image's height for its width, stands where that one stood.

A `\group` written round objects opens where the first starts its line and closes on a line of its
own at that indentation; the lines between go two spaces deeper, those of a declaration written over
several and of comments with them. Taken away, it gives them back its own indentation, so that Group
and Ungroup leave the bytes before. A line that starts inside a string, a literal group or a
`\verbatim` body is data and stays (`litryn_form_move_lines`).

A length is written in the unit its call uses. A new drawing takes the unit of the page's rulers.
A drag or a key gives a whole step of the unit
([PUBLISHING](PUBLISHING.md#source-ownership-and-editing) "Lengths written", `litryn_form_length`,
`litryn_form_settle`).

`litryn.written_source` holds each form to its bytes, key by key, and Undo to those before;
`litryn.gesture_lengths` a drag's, a resize's and an arrow key's in every unit.

### Prose in a literal group

A literal group takes no markup, so a change of prose written as one (`\strong[[…]]`, a heading's,
an item's, a cell's or a note's body) writes that body in braces, which show the same, in the same
edit and the same Undo step (`src/prose_group.h`): `\heading[[Why {a}]]` with `b` typed at its end is
`\heading{Why \{a\}b}`. In braces a `\`, `{` or `}` of the text takes a backslash, so do two
hyphens that would open a comment (`\--`), and a blank line in it, which shows a space, keeps its
first line ending alone, as it would part paragraphs. A `\verb`'s or `\verbatim`'s body is code and
stays what it is.

A change of the text is planned on the source so opened, as if it had been written in braces: the
groups its ends stand in are opened (`litryn_live_opened_start`), and what is planned is composed
with what opens them into edits of the source as it stands (`litryn_edits_compose`). A change that
only writes round a group, a format over all of `\emph[[…]]` say, leaves the group as it is, and one
that writes inside it or takes a delimiter of it opens it (`rounds_make`). A change that
leaves the text as it was opens nothing. `litryn.editor_session_groups` gives every command at every
caret of such texts, and over selections of them, to the text and to its twin in braces, and asks one
document and one caret of both.

### Formatting

One planner writes every change of how selected text looks: Strong, Emphasis, Strike, Underline, the
prose scripts (`^{…}`, `_{…}`), a named text style and every text property (LANGUAGE §6's text
class: font, size, colour, language, OpenType features, tracking), on the page and in Source. A
change is data (`litryn_format_change`: a property, its value, the mark that writes it), so one rule
serves them all. `src/edit_format_read.c` reads the selected words and the commands round and among
them, `src/edit_format.c` changes those, and `src/edit_format_write.c` writes what then differs, as
one transaction and one Undo step. What is written is what a person would write:

| Selected | Asked | Written |
| --- | --- | --- |
| `One [two] three` | Colour red | `One \color(red){two} three` |
| | then Size 20 | `One \format(color: red, font-size: 20pt){two} three` |
| | then Size 18 | `One \format(color: red, font-size: 18pt){two} three` |
| | then Strong | `One \strong{\format(color: red, font-size: 18pt){two}} three` |
| | Strong off, Size emptied | `One \color(red){two} three` |
| `\format(font-size: 20pt){one [two] three}` | Size 18 | `\format(font-size: 20pt){one \format(font-size: 18pt){two} three}` |
| | then Size emptied | the source before |
| `\strong{one [two] three}` | Strong off | `\strong{one }two\strong{ three}` |
| `[One \emph{two} three]` | Strong | `\strong{One \emph{two} three}` |
| `[One \format(font-size: 20pt, color: red){two} three]` | Size 18 | `\format(font-size: 18pt){One \color(red){two} three}` |
| `O[ne \emph{tw]o} three` | Strong | `O\strong{ne \emph{tw}}\emph{o} three` |
| `[One¶Two]¶Three` | Size 20 | `\block(font-size: 20pt){One¶Two}¶Three` |
| `O[ne¶Two¶Three¶Fo]ur` | Size 20 | `O\format(…){ne}¶\block(…){Two¶Three}¶\format(…){Fo}ur` |

- **One command holds the values of the same words.** A value set again changes in place; another
  property goes last among the options, a named style first. A colour alone is `\color(…)`, an
  underline alone `\underline`, and so is the one that stays when the others go. So is a
  paragraph's alignment `\align(…)`, a `\block` once it has another option. Strong, Emphasis,
  Strike and the scripts are commands of their own, outside the `\format`. A command that writes the
  property already keeps it (`\heading(font-size: 30pt){…}`, `\link(…, color: red){…}`,
  `\block(font-size: 18pt){…}` round all the words selected); a heading, an item, a cell, a quote or
  a `\link` that does not write it gets no option.
- **Part of a command's words** take a command inside it. Where the value is what they would have
  without the outer one, that is closed before them and opened again after them instead, unless
  options would be written twice: `\format(font-size: 20pt, color: red){one [two] three}` set to the
  12pt round it nests.
- **Round whole commands** one command stands round all of them, and the property goes out of those
  inside, one left with nothing gone. What gives itself the property by its style or its built-in
  look keeps its command and is told too (`\format(big, font-size: 18pt){two}`), but a `\verb` and a
  style's size in em, which go by the text round them, only where no other word shows the value.
- **A command the selection cuts** is parted at the edge, once, and only where its words need the
  change: words that show the value already stay in the command they stand in. A `\link`, a
  `\nobreak` and a document's own command are never parted: the words inside take the change there.
  A script in another takes its place round the words.
- **A comment in a command's options is never lost.** A value beside it changes in place, and a
  command that could only go with it stays: told the value asked, or, where none is asked, as it is.
  Its second part, where it is parted, is written without the comment.
- **Whole paragraphs**, several together, take a property as an option of the `\block` that holds
  just them, else in a new one round them, round their lists and tables too; one paragraph, and part
  of one, a `\format`. A mark and a text style are written in each paragraph. Rows, cells and items
  selected in part take it in each.
- **A command that goes leaves its words as they read**: a `|` that then stands in the braces of a
  `\row` itself is written `\|`, so that the cell stays one.
- **A field emptied** takes the property out of the words' own commands, or, where they have none,
  out of the nearest command round them, parted round the words; a `\block` or `\format` left
  without an option goes.
- **Neighbours the change leaves equal** become one, two parts of a `\verb` or two `\block`s as
  well, and two in a line with a line ending or a comment's line between them.
- What the selected words show already is written nowhere, so a change asked twice writes once. All
  other bytes stay, and a command that only stands beside the words its spelling.

Setting a value and emptying it gives the first bytes back, except that a colour or an underline
written `\format(color: red){…}`, and equal neighbours, come back in the shorter form.

**What words show** is read from the evaluated text (`app/live_session_text_shown.c`), so a value
that a style, a heading or the document gives counts like one written: Strong over a heading (bold
by its look) and plain text writes nothing in the heading; Strong again clears both, the heading's
by `\format(font-weight: 400){…}`, as Word writes direct formatting over a style. A mark is on or
off where every word is, otherwise mixed, and one command then sets it on all.

**A format applies to every part of the selection that can take it.** What cannot is passed over,
its bytes kept, and never a reason to refuse. A line's constructs are pieces of it, each whole:

| Piece | A mark | A style or property |
| --- | --- | --- |
| `\verb`, `\ref`, a field, a note's mark, a document command's use | taken | taken |
| maths | Strike taken, the others carried | taken |
| an inline object, `\newline`, a line-ending character (U+0085, U+2028, U+2029) | carried | carried |
| source with a problem | passed over | passed over |

A piece that takes the format stands in the wrapper, alone or with the text beside it
(`a[b \ref(x) c]d` gives `a\strong{b \ref(x) c}d`; a wrapper round a note's mark formats the mark,
the note's text being the note's own). A carried one stands inside where text on both sides takes
the format, and outside at the selection's edge. A wrapper closes before source with a problem and
opens again after it.

A line ending in the text is a space of it, with the spaces and the comment's line beside it:
selected with words on both sides, or alone, it takes the format as they do. Else no command the
change writes or parts starts or ends at it: `\strong{one [two]⏎three}` gives
`\strong{one }two⏎\strong{three}`. The spaces beside a `\newline`, a `\tab` or a fixed-width
`\space` show nothing and take nothing.

A selection ending inside a `\verb` parts it there, each part with its own header and delimiters:
`\verb{one [two] three}` gives `\verb{one }\strong{\verb{two}}\verb{ three}`. Where the parts would
not read as their bytes (`{` and `}` parted from each other, a literal group's closer made early, a
line ending at the parting), the whole `\verb` takes the format. A size or a family for code alone,
its pieces with nothing but spaces between them, is each `\verb`'s own option, and so is a mark
whose property the `\verb`'s style gives, its body being literal
(`\verb(style: plain, font-weight: 700){two}`). A `\verbatim` is a paragraph whose body is literal:
it takes a mark, a property and a style among its own options (`\verbatim(font-weight: 700){…}`),
all of its text at once. A `\contents` writes its own text: it takes a property in a `\block` round
it, and a mark is only taken off it, by `\block(font-weight: 400){\contents}`.

The change is refused, with the reason and nothing written, where no part takes it: only pictures
and breaks are selected (UNSUPPORTED_TARGET), text with a problem (UNSUPPORTED_MALFORMED_TEXT) or a
part of a `\verbatim` (UNSUPPORTED_PROFILE); a command that holds other words gives the value and
cannot be parted (UNSUPPORTED_SHARED_FORMAT), a comment would go or lose its line end
(UNSUPPORTED_BOUNDARY_TRIVIA), or no command can start or end there
(UNSUPPORTED_CREATION_BOUNDARY). The selection stays on its words, and on its bytes in code taken
whole or passed by. An end where the words have no stop that a selection of this text takes, at the
text a declared command was given, a soft hyphen or the spaces a paragraph ends with, stays where it
is, as one at another paragraph's does: `a ‹b \marking{c}› d` is then
`a \strong{‹b \marking{c}}› d`. An empty line after a final `\newline` has one stop. A selection
ending there stays on it, inside a block the format adds around the paragraph.

`litryn.edit_format` holds single changes to their bytes; `litryn.editor_session.formats.*` the
series of `tests/selected_formats.txt`, each asked twice, undone and redone, and random changes of
random texts to what every letter, space and tab shows, warm and cold.

#### Formats at a caret

With no text selected every text format (a mark, a text property, a text style) is chosen for the
text inserted next at the caret, as Word's Bold and Font Size are; nothing is written until then.
What is typed, composed, completed or pasted there takes it in the same transaction and Undo step,
and typing goes on in it (`litryn_live_typing_formats`, `app/live_session_typed_formats.c`). The
text is typed as it is without formats, and each one chosen, in its order, is changed of it as of
[selected text](#formatting): one planner writes both, as short.

| At the caret | Chosen | With `x` typed |
| --- | --- | --- |
| `a\|d` | Size 20, Colour red, Strong | `a\strong{\format(font-size: 20pt, color: red){x}}d` |
| `a\strong{bc}\|d` | Strong | `a\strong{bcx}d` |
| `a\strong{\emph{b\|c}}d` | Strong off | `a\strong{\emph{b}}\emph{x}\strong{\emph{c}}d` |
| `\heading{a\|b}` | Strong off | `\heading{a\format(font-weight: 400){x}b}` |
| `\format(font-size: 20pt){a\|b}` | Size 18 | `\format(font-size: 20pt){a\format(font-size: 18pt){x}b}` |
| `\color(red){a\|}` | Colour emptied | `\color(red){a}x` |
| `a^{b\|}d` | Subscript | `a^{b}_{x}d` |
| `\verb{a\|b}` | Strong | `\verb{a}\strong{\verb{x}}\verb{b}` |

To check a formatting choice the session inserts the words in a private copy of the
surrounding paragraphs. It applies [formats an edit left](#formats-an-edit-leaves) first,
then adjusts them according to the choices at the caret. If a format cannot apply, the
session still inserts the text. Examples include part of a `\verbatim`, a comment or link
that blocks the format, and a combining mark that takes the preceding letter's formatting.

The caret's reading says beforehand what text typed there will show, or why a format chosen cannot
be written (EDITOR_APP "Formats at a caret"). It types a letter without committing it; the commands
that letter would stand in and the source has not are evaluated alone (`litryn_source_trial_show`),
and the rest is read from the publication. While Lua awaits trust the reading uses the same
[stand-ins](SCRIPTING.md#lua-valued-options) as the page. The marks, properties and weight shown
before typing then agree with the inserted letter. `litryn.editor_session.formats.*` holds text typed with
formats, and its reading before, to the same text typed plain, selected and changed, in the texts of
`tests/selected_formats.txt` and in random ones; the matrix (`test_selection_matrix.c`) types with
two chosen at every caret of each construct.

#### Formats an edit leaves

When deletion removes the last text using a format, the next insertion at that caret
inherits it. Enter at the end of a paragraph also carries formatting into the new empty
paragraph. No formatting bytes appear until text arrives. The user can adjust the inherited
formats before typing.

| At the caret | The edit | Leaves | With `x` typed |
| --- | --- | --- | --- |
| `a\strong{b\|}d` | Backspace | `ad` | `a\strong{x}d` |
| `\strong{b\|}` | Backspace | an empty paragraph | `\strong{x}` |
| `\strong{\emph{One\|}}` | Enter | an empty paragraph after it | `\strong{\emph{x}}` |
| `\strong[[One\|]]` | Enter | the same | `\strong{x}`: typed text is spelled for braces |
| `\heading{\emph{One\|}}` | Enter | the same | `x` |

Deletion carries over inline commands except `\link`, which loses its target with its text.
Enter carries over marks, scripts, `\underline`, `\color` and `\format`. It leaves behind
`\link`, `\nobreak` and `\verb`. Headings, titles, authors and captions leave no formatting
on Enter. A second Enter keeps what the first left.

The session keeps the headers and closing delimiters together with the new revision. The
reply reports this through `litryn_live_formats_kept`. While the caret stays there, the
client sends that revision for the next text insertion and for queries about the caret
([Formats at a caret](EDITOR_APP.md#formats-at-a-caret)). A different revision, literal
text, a combining mark that joins the preceding letter and a paste with formatting of its
own all bypass the saved formats. See `litryn.editor_session.inline.*` and the `at once`
and `enter and type` rows of `tests/edited_texts.txt`.

### Links

A link in text is written, changed and taken away by the planner of [formats](#formatting), as a
change of its `target` (`litryn_live_link_edit`, `app/live_session_links.c`): one transaction and
one Undo step, alike from the page and from Source.

| Selected | Asked | Written |
| --- | --- | --- |
| `One [two] three` | Link intro | `One \link(intro){two} three` |
| `O[ne \emph{tw]o} three` | Link intro | `O\link(intro){ne \emph{tw}}\emph{o} three` |
| `One [two¶Three] four` | Link intro | `One \link(intro){two}¶\link(intro){Three} four` |
| `One \link(intro, color: red){t[w]o} three` | Link next | `One \link(next, color: red){two} three` |
| | then Remove Link | `One \color(red){two} three` |
| `One\| three` | Link intro | `One\link(intro){intro} three` |

- **Each paragraph gets one link** round its words selected, their marks and the pictures in their
  line inside it. A mark that the selection cuts is parted at the link's edge; a `\nobreak` and a
  document's own command are not, the link goes inside them.
- **A link is changed and taken away whole** wherever the selection reaches it or a caret stands in
  it, in Source in its name and options too. Links reached with the words between them become one.
  Its other options stay, those of one taken away in the shortest command for them.
- **At a caret in other text** a new link's text is its target.
- An id is written as a name; an address, which names its scheme, in quotes.
- **A new link leaves the caret behind it**, as Word does, so that what is typed next stands after
  it: in Source always, on the page where text of the paragraph follows. Where the link ends its
  paragraph the page has no place behind it, and the caret stays at the end of the link's text. A
  link changed or taken away leaves selected what was.

Refused, with nothing written: no link stands there to take away (`link-none`), the target is
neither an id nor an address (`link-target`), nothing there can stand in a link (`link-place`), or a
comment among a link's options would go with it (`link-comment`).

`litryn.edit_format` holds the planner to its bytes, `litryn.editor_session.formats.*` the command
from the page and from Source, `tests/editor_links_browser.mjs` its keys and its dialog.

### References at the caret

**Insert → Reference…**, **Page Reference…** and the **Outline** row menu use the same session
command. It takes a caret on the page or in Source outside the entry being named. For an
existing id the index must find one target, including an entry made by a command, whose
id carries the library's qualifier where it has one. A page, frame, story or paginate offers
its page.
For an unnamed heading, equation, figure or table the index must identify the exact call in
the open file. An entry made by a command or written in another file takes no new id here.

The editor suggests a name from the title, or the kind and number. The session checks it
against declared ids and existing references and links, including dangling ones. It adds
`-2`, `-3` and so on as needed. The options planner writes the first id, keeping the other
arguments and the body intact. Inserting `\ref` and giving the target its id are one edit.
The session accounts for the id when placing the caret after the reference. One Undo or
Redo covers both changes (`test_editor_session_inserts.c`).

### Blocks at the caret

The Insert menu and its keys use one session command (`litryn_live_insert` in
`app/live_session_insert.c`). It takes a place and source, literal text for Code or a reference target.
It checks what it will write as for [copied source](#copied-source). Each insertion takes one
transaction and one Undo step, from the page or from Source.

Image and Figure share the image tool’s file acquisition. The chosen bytes and their digest travel
with the selection. The session reserves the new file and its decoded image, then inserts the call
as `line` or the figure as `block`. A refusal keeps the files, revision and selection unchanged.
An existing path to those same bytes is reused. Undo takes away the call. Its file stays available
to Redo.

| Place | Selected | Put in | Written |
| --- | --- | --- | --- |
| `line` | `One [two] three` | `\(x\)` | `One \(x\)\| three` |
| `behind` | `One [two] three` | `\footnote{}` | `One two\footnote{\|} three` |
| `block` | `O\|ne.¶Two.` | `\contents` | `One.¶\contents¶\|Two.` |
| `first` | `One.¶T\|wo.` | `\title{}` | `\title{\|}¶One.¶Two.` |
| `break` | `One \strong{two \|three}` | `\break(page)` | `One \strong{two}¶\break(page)¶\strong{\|three}` |
| `code` on the page | `One [two \strong{more} words]` | | `One \verb{two more words\|}` |
| `code` in Source | `One [two \strong{more} words]` | | `One \verb{two \strong{more} words\|}` |
| `code` at a caret | `One \|word` | `x}` | `One \verb[[x}\|]]word` |

- **`line` and `behind`** are places in a line: over what is selected, as a paste goes, or at its
  end, where a note's mark goes and the selection stays.
- **Code** reads the selected words on the page. Pictures, formulas, generated words and
  stand-ins refuse the change. It writes one `\verb` within a line. Whole paragraphs with
  line or paragraph breaks become one `\verbatim`, with a line ending at each break. In Source
  it puts the delimiters round the exact selected bytes. Both ends must stand in the same
  body of prose. A whole command can become code. A delimiter would have no effect inside
  literal text or a comment, and cannot split a command, an escape or an option.
  A selection containing a line ending must take whole lines. A final selected line ending
  stays after the listing. At a bare caret
  the dialog asks for inline code, keeping leading and trailing spaces. New code uses braces
  where they balance, otherwise the smallest safe literal group. Typing in code uses the same
  rule starting with the existing delimiters (`litryn_literal_level`).
- **A block parts no paragraph.** It goes after the one the selection ends in, a blank line on
  either side: behind a heading, behind formatted words whole, behind the table of a bare cell, and
  behind a `\quote` or a `\block` that holds that paragraph alone. In an item, a `\cell{…}`, a
  note, a frame or a quote of several paragraphs it stands as deep as the lines there, or two spaces
  deeper than the command where that is written on one line, whose brace then takes a line of its
  own. The words given to a document's own command are a part of the line its call stands in, so the
  block goes behind the call.
- **An empty paragraph gives way** to a block. A comment below the paragraph stays with it.
- **Where a block may not stand** (a table in a cell, 3321, or in a footnote, 3418) it goes into
  the next body further out that may hold it, but never out of its text.
- **A break** parts the paragraph as [Enter](#enter) does, over what is selected, and at the
  paragraph's edge goes between the two. The id of a heading stays with its first half. An empty
  paragraph keeps its column, and one is written before a break that begins its text, which would
  move nothing.
- **The caret** selects the first text put in (a table's first heading, a figure's caption) or
  stands in it where it is empty; behind what holds none in its line, and behind an equation; else
  before the paragraph that follows, an empty one written where none does.
- **An endnote brings `\endnotes`** with it where none after it in its text collects it, at that
  text's end, a blank line apart, the caret in the note: `One.¶Two.` gives
  `One.\endnote{|}¶Two.¶\endnotes`. So does one that is pasted.
- Lines keep the indentation they have to each other, and those of literal text their own.

Refused, with nothing written: source that does not stand alone (`insert-source`), and a place that
cannot take it (`insert-place`), with the code of the problem it would have there.

`litryn.edit_insert` holds the planner (`src/edit_general_blocks.c`) to its bytes and to all or
nothing under failed allocations, `litryn.editor_session.inserts` the command from the page and
from Source, with one Undo and one Redo.

### Paragraph kinds

Heading 1 to 6, List, Numbered list, Quote and Body Text act on every paragraph [the selection
takes](#properties-over-a-selection), a caret's paragraph alone, on the page or in Source
(`litryn_live_paragraph_kind_apply` in `live_session_format.c`, op 119 `paragraph_kind`); a Source
caret on a construct's header, or right after it, reaches its body's first paragraph, and one in a
text written in the header, a page's `header:` say, that text (`litryn_authored_header_body`). Each
paragraph is proved as the selection's formats are, and its bytes stay exact, formatting, comments
and line breaks included; all of the changes commit together, one transaction and one Undo step,
and the selection stays on its words. A heading wraps each paragraph in its own `\heading{…}`,
level 1 unwritten, `level: N` otherwise (`level:N` in compact source); a heading already changes
only its `level:` and one already that level is left. A paragraph in a `\block` takes its heading
inside the block, which passes it its properties, and one that is all an item or a cell holds
inside that, so the item keeps its marker and the heading stands in the outline and the contents. A
bare cell gets its `\cell` for it: `\row{A | B}` gives `\row{A | \cell{\heading{B}}}`.

What a paragraph command writes round a paragraph, a kind, a style or a setting, opens and closes
where the paragraph begins and ends on the page (`litryn_general_edit_paragraph`): at a blank line,
at the body that holds it, at a cell's `|`, and at a block beside it with no blank line between,
under a heading or above a table (LANGUAGE "Blocks inside a paragraph"). The inline commands its
text starts or ends in stand inside, comments and objects that take no room before its text outside.
An object in the line alone is a paragraph, and a heading or a `\block` is one by itself; where a
list or a quote is written round one and another paragraph goes on right up to it, its text or a
table among its lines, a blank line keeps the two apart, since a paragraph goes on after a `\list`
or a `\quote`. In a [header or footer](#headers-and-footers-on-the-page) the value's own braces
bound the paragraph, including when a page key selects the value. List and Quote take the selected
story's Content as their outer limit, including on a page inside a paginate.
What stands right beside a change reads as it did (`litryn_general_edit_lines`): a comment keeps the
line it stands on, and text that comes to start one with two hyphens and a space is written `\--`.

What a declared command that returns inline text is given, and what it writes, is a part of the line
its call stands in (`litryn_live_words_round`, `litryn_live_call_in_line`). A paragraph command on
text in such a call, or on a paragraph the call starts or ends, changes the scope round the call or
is written round it: `\heading{\term{Two}}` centred is `\heading(align: center){\term{Two}}`, and
`\stamp Two.` is `\align(center){\stamp Two.}`. A command that is given more paragraphs than
that one, makes a note of them or `returns: blocks` keeps its words, and the change is made inside
its body.

A list makes all of them one `\list{…}` (`\list(kind: numbered){…}`), each paragraph, or its own
scope whole, one `\item{…}` on [a line of its own](#written-source); the spaces and line endings
between two paragraphs become one line ending, and a comment line there stays between their items.
The list closes before anything else that stands between (a figure, `\contents`) and opens again
after it. List and Numbered list are switches, as Word's buttons are. Over items and paragraphs
together, or items of the other kind, everything becomes that list: a list touched changes its
`kind:` whole, losing the options its new kind does not take (`start:` and `numbering:`, or
`marker:`), and the paragraphs beside it become its items under its own header; two lists of
different headers stay apart. The switch is ON where every paragraph is an item of that kind
already, itself or in a heading, a quote, a `\block`, code or an equation of the item's, and the
items from the first of them to the last then [leave their list](#an-item-leaves-its-list). A cell's
paragraphs become a list in the cell. Line endings follow the source's, and a closer after a comment
goes on a line of its own.

A quote is written round all of the paragraphs, what lies between them kept, in as few `\quote{…}`
as hold them, each in one body (`kind_quotes`): a list goes in whole where all of its items are
selected and it has more than one, and an item's own text, or a cell's, takes its quote inside.
Quote is a switch as the lists are. Where only some of the paragraphs stand in a quote, the first
press quotes the others and the next takes every quote away; it is ON where each stands in one, by
itself or through its lists, headings and `\block`s, code and an equation too, and the innermost
round each then goes, its options with it (`kind_unwrapped`). What stood in it stays as it was
written, its lines out as far as the quote stood in, with a blank line between it and what it would
be one paragraph with.

Body text is a paragraph that is no heading, `\title` or `\author` and stands in no quote; an item's
or a cell's is that too. Body Text takes away the heading, title or author each paragraph is, or
else the innermost quote it stands in, as Quote takes one (`kind_unwrapped`), and writes nothing
where they have none. A heading with a name (`\heading(intro)`, or `id:` anywhere among its options)
stays one, since references may use the name: it is passed over among others, and where nothing else
is to be taken away the refusal says so (`HEADING_NAMED`).

Paragraphs made into a list right beside one of the same kind, only spaces and line endings
between, become items of it under its header, and one between two such lists of the same header
joins them, as in Word (`kind_list_beside`).

A list is written round paragraphs of one flow: one that is all the body of a command that returns
blocks holds counts, with others selected beside its call, as the call (`kind_flows`). A `\verbatim`
is held whole by an item or a quote.

A paragraph that cannot take the kind is passed over and the others take it, a list closing before
it and opening again after it: a caption's, for a heading or body text a `\verbatim` or an
`\equation`, for a list one in a turned cell (LANGUAGE "Turned cells", 3155), and for each kind one
that starts or ends in text written by a command that keeps its words. The command refuses only
where no paragraph can (UNSUPPORTED_STRUCTURED_BOUNDARY, UNSUPPORTED_PROFILE,
UNSUPPORTED_SELECTION), or where the result would not parse as cleanly as the source (a heading
inside a `\emph` across paragraphs), nothing written. A caret in an empty paragraph makes it an
[empty one](#empty-paragraphs-and-blocks), the caret in it ([settings before any
text](#settings-before-any-text)). Source's caret on a line with nothing on it, where no paragraph
is yet, puts an empty one there as a [block at the caret](#blocks-at-the-caret) goes in
(`litryn_live_empty_kind`).

Which kinds every paragraph selected has already, which one of them at least can be made, the
problem a list would be where none can be one, and whether only names keep headings from being body
text, the reading of the selection says before any change (`litryn_live_paragraph_kinds_get`, op
57), by the functions the change itself plans with.

### Properties over a selection

Every command over paragraphs, and every reading of them for Properties, the toolbar and the menus,
goes by the same ones, those the selection takes (`litryn_live_paragraphs_taken_get`). It takes
each paragraph it reaches but these: a last one it only touches at its start is left alone, as in
Word, and so are the paragraphs of notes where it starts outside them, so that a heading over a
paragraph with a footnote leaves the note as it is, and one over the text round an `\endnotes` the
notes set there. A selection in Source that reaches any text outside the notes is of that text
alone, for a format too. A range that takes only an empty paragraph acts as a caret in it.

A field set in Properties for text acts on the selection it was set over
(`litryn_live_paragraph_fields_apply`, op `paragraph-fields`). A text property set on selected text
is planned as Strong is ([formatting](#formatting)). A text property from a caret, and every
paragraph field, composition field and box option, is written on each paragraph the selection
takes, among its own scope's options or in a new `\block` round it, as for one paragraph. A scope
is a paragraph's own where nothing else stands in it (`litryn_live_scope_shared`): in an item with
a list in it, a quote of two paragraphs or a cell with a heading, the `\block` goes round the
paragraph inside, and the rest keeps its settings. Every change is checked together: the result
must parse as cleanly as the source and a bound value must be of the field's kind, else nothing is
written; all of it is one transaction and one Undo step. Reset removes the field from each
paragraph taken; on a box it takes away only the part the paragraph writes (a line's paint or
width, an edge, a corner), its record with its last part, leaving what the style gives, while
`none` and `0` are written as values that stand over the style's. An alignment other than a
justified one is a figure's, a table's or an equation's own `align` where the selection holds all
of it, and an object's on lines of its own, its cells and caption left as they are; the text of a
table's one cell alone is the cell's (`litryn_live_placed_get`). A paragraph that cannot take the
change is passed over, and it refuses only where none can: a numbered equation takes no end (3345),
a `\verbatim` takes a text property and a style among its options, a paragraph field through its
style alone (LANGUAGE "\verb, \verbatim").
A new option list is spelled `(name: value)`, `(name:value)` in compact source, and an option added
to a list follows that list's spacing. The style bar's style, Clear Overrides and the removal of a
style act on every paragraph taken alike; a style is a `\block`'s subject and an element's `style:`
option (`\quote(style: lead)`, `\heading(place, style: lead)`), or a new `\block(style)` round a
paragraph with no scope of its own. Update Style from Selection and New Style from Selection read
one paragraph, and refuse a selection of several.

The **Paragraph rules and box** switch reads the resolved fill and strokes of one paragraph,
including the edges supplied by its style. Turning it off writes `stroke: none` and `fill: none`
together. Turning it on gives an unpainted paragraph a black stroke. Insets, corners, width and the
style keep their values. Undo restores the previous paint, including any edge records. The native
command rechecks the publication and the current paint before applying either change. A cell's
own paint belongs to the table and a selection spanning paragraphs has no single switch.

### An element's own style

Choose **Apply to Element** in a style's row menu in the Styles dock. The innermost heading, list,
table, figure, note or equation around both ends of the selection takes that `style:`. A caret in
an item styles the list. A selection in a heading inside an item styles the heading. A Source caret
in a command's name or options counts as a caret at the start of its body.

The session checks the [properties the element takes](LANGUAGE.md#what-a-style-applies). A style
that sets only colour can style a heading. A figure takes numbering and wrap options, so applying
the same colour alone there would give problem 3280. No bytes change on refusal.
**No style** › **Remove Element Style** takes the option away. The page and Source use the same
command, and Undo restores the previous bytes and selection (`litryn.editor_session.elements`).

### Ranges

`LITRYN_LIVE_EDIT_REPLACE_RANGE` replaces a range with a literal payload; with none it is the
range's [deletion](#range-deletion). Its ends are stops, so no part of a grapheme is replaced, and
the letters it brings together are read in the text it then shows
([displayed seams](#displayed-seams)). [The general edit](#the-general-edit) plans each from the
range's source, whatever that holds and in whichever direction it was selected: what is typed takes
the scopes the range starts in, and the caret stands behind it, AFTER_PREVIOUS. A refusal keeps the
range and its direction. Trusted plain-text paste uses this route.

### The general edit

Writing prose at a caret, including beside an object, takes the same planner as writing over a
selection. Enter, edits over selections (Delete, Backspace, Cut, typing and Paste) and
[Backspace and Delete at a caret](#keys-at-a-caret) also use `edit_general`. The plan comes from the
range's source and the syntax tree (`litryn_general_edit_plan`).
Its ends' scope paths (commands and wrappers whose bodies hold them) share a common prefix; below it
each side has blocks (a heading, `\block`, `\quote`, list, item, note, figure) and then inline
scopes (wrappers, `\format`, `\color`, `\link`, `\verb`):

- Replacing (Delete, Backspace, typing): the selection's bytes give way to the typed text, encoded
  as typing encodes it, then the start's inline closers and the end's inline headers, so the kept
  end's formatting opens again; a wrapper or `\verb` the selection empties goes with its header
  (Backspace or Delete emptying a `\verb`'s payload takes the command whole). Formats of one kind
  that the two ends stand in go on over the seam as at [a join](#joins). The start's blocks close
  after the joined paragraph's end instead, which keeps the earlier paragraph's kind and style
  (Word): `\heading{The fi[sh}⏎⏎The ma]rket opens.` → `\heading{The firket opens.}`. A block of the
  end's that keeps text after the paragraph opens again before it with its header; one keeping
  nothing goes, and the text behind it stays a paragraph of its own (`o[ne⏎\quote{t]wo}⏎three` →
  `owo⏎⏎three`). Two items of one list, or two headings, are one, which goes on with what the second
  holds besides. Every comment [stays](#comments-kept). Spacing at the edges stays, but for the one
  space that is [in the selection already](#the-space-beside-a-deletion). A line left blank goes
  where its paragraph goes on after it, so no blank line parts the text, and beside a comment's
  line; the caret stands at the text, past the comments beside it and before an object or a formula
  that begins it. All the text of a story, heading, `\block`, quote, item, caption, note or cell
  deleted leaves its braces empty, the caret in them ([empty blocks](#empty-paragraphs-and-blocks)).
  All that a declared command is given leaves its call: with nothing in its braces where more of the
  paragraph stands beside it (`one \marking{[two]} three` → `one \marking{} three`, the caret at the
  text beside the call), else with an empty line (`\marking{\blankline}`, the caret on it); one that
  is all a heading, a caption or a note holds goes with its text. All of a paragraph's among others,
  or beside an object [standing free](#objects-standing-free), leaves `\blankline`, the caret on it,
  also straight after a heading or an object with no blank line between, but with a break beside it
  selected too, the line ending before a heading, a table or displayed maths among them, the
  paragraph goes whole (`one⏎⏎[two⏎⏎]three` → `one⏎⏎three`). A `\verbatim` left with no text goes:
  `\blankline` stands in its place where it was its paragraph's only text; one that keeps some keeps
  the line its brace closes on, below an empty line it is left to end with. An empty line the
  selection ends at goes with the break before it, as the next paragraph's start joins
  (`al[pha⏎⏎]\blankline⏎⏎Last` → `al⏎⏎Last`), one it starts at with what follows
  (`[\blankline⏎⏎La]st` → `st`); with no text left either way, `\blankline` stays.
- Enter: the selection goes and each end keeps its scopes, the start's closed, a blank line, the
  end's opened again, as [Enter](#enter) says; a `\verb` whose whole text it takes goes too.
- A bare command's name the edit would extend gets `()`. Text that comes to stand where it would be
  read as something else takes a backslash and stays text (`shield_openers`): two hyphens first on
  their line that a blank follows, a comment's (`one¶\strong{[x}¶y]-- b` → `one¶\-- b`), and
  brackets right after a command, its literal body (`\page-number()[x][[two` →
  `\page-number()\[[two`). A typed line feed is a line break, `\newline` (Shift+Enter), as typing
  writes it, spaces written beside it `\space`; typed text holding a carriage return is not
  rewritten, a paragraph break being Enter, or U+2029 in [pasted text](#pasted-text). A combining
  mark the edit brings against the text before it joins it as written, one grapheme, the caret
  after it ([displayed seams](#displayed-seams)).

The plan is checked before it commits. What its edits make is read once, as the revision the commit
then takes (`litryn_live_planned_admits`), and it commits, as one transaction and one Undo
step through the journal and history, only when that holds no more problems than the revision before
and no text or comment has become the other. An incomplete prose escape left at a line's end
must keep a line ending or the end of the source after it. Joining `A \⏎⏎After.` would make
`After` a command name even though the problem count need not rise. The same holds for text
that an unfinished argument list would take as an argument. For instance, with `\heading(`
on a line before `\blankline`, the parser could read a word typed over the marker as a heading
option. A refusal leaves everything unchanged and reports `problem` where the document holds
problems already. Elsewhere it is an internal error.

Literal text joins as text. A `\verbatim` block's text a join brings into an ordinary paragraph is
written as typing writes it (escaped, its line endings `\newline`, its tabs `\tab`); prose in a
[literal group](#prose-in-a-literal-group) is written in braces and joins as any. A `\verbatim`
block takes literal text alone: a paragraph joining it whose text is words, escapes, spaces, line
breaks, tabs and `\verb` comes in as its displayed characters, and one holding anything else
(formatting, a field, a comment) is not joined, the two staying apart as Enter leaves them, the
selection deleted and the typed text at the first's end. When text replaces a selection starting
in the listing, the delimiters must hold the whole result, including any text that joins it.
An unmatched brace needs a literal group. An occurrence of its closer in the text needs a
higher level. Maths takes no text. An inline code command holds any text and changes its
delimiters as needed ([text in code](#text-in-code)).
A range from a table's cell or caption to text outside that table clears the
cells it holds as between two cells and deletes the text and blocks between as a range of their
own, without joining a paragraph to the table, one after it keeping its own blocks: what is typed
goes where the range starts, into its cell or its paragraph, and Enter there is a line break in a
cell and a paragraph break outside one.

#### Keys at a caret

Backspace and Delete at a caret take what stands beside it in its paragraph, whole: a grapheme, a
space, the one a line ending beside a call on its own line shows too, a line break, a formula, a
field, a note's mark with its note, an object in the line (`key_range` in `app/live_session.c`).
[Objects that take no room](#objects-standing-free) they pass, and what parts displayed maths from
the text of its paragraph, which shows nothing (`one⏎|\equation{x}` → `on|⏎\equation{x}`). At the
edge of its text a key goes by what the source has next (`litryn_general_edit_reach`):

- An empty paragraph, the caret's own or the one beside its text, [goes
  alone](#empty-paragraphs-and-blocks).
- Displayed maths, an object or a figure without a caption that has its paragraph to itself,
  `\contents` and `\endnotes` are selected first, and nothing changes
  (`litryn_general_edit_call_apart`); the next key takes them.
- Another call that holds no text goes whole, an unknown command's among them.
- The text of another paragraph [joins](#joins) the caret's.
- Beside anything else the key does nothing, as in Word: at its story's first or last place, at a
  table cell's edge (but for a `\newline` its caption begins with, which goes), beside a table or a
  figure with a caption, beside a call whose output needs its line to itself, as a declared
  command's that returns blocks.

The page shows what is selected first as a text selection where it can. A painted figure without a
caption and the direct calls `\contents` and `\endnotes` are chosen as objects. Their first key
returns the exact source range without a page target. The editor chooses the unique object at that
range in the same publication, then sends `text_object_delete` with that publication and the taking
flag for a second deletion. A caption remains editable text. Generated entries grant no right to
change the call, the headings they name or the note bodies. Choosing a collector never selects the
notes themselves.

Backspace or Delete next takes what that key chose: the call with the spacing between it and the
caret's text, or an object that takes no room before that; the text moves up to its place
(`Two.⏎⏎\equation(e){x}` → `Two.`), one Undo step, the caret where the key was pressed. This memory
lasts one key: the page sends that deletion as taking the selection (`litryn_live_apply_inputs`, bit
16 of the visual edit's action word) only while the selection is still the one shown, so any other
key, a press, a selection moved or a new publication ends it. The session checks the exact target
and the proven source range again and includes the choice in the replay receipt. A later deletion of
the selection, like deleting all of a paragraph's text, leaves its paragraph empty
(`\equation(e){x}⏎⏎Two.` → `\blankline⏎⏎Two.`), as a drag over the call and Delete do; a range
ending at displayed maths' end stop, past the line ending that ends its line, ends at the maths. A
selection that ends beside displayed maths ends with the text there: what parts the two shows
nothing and stays (`o[ne⏎]\equation{x}` → `o⏎\equation{x}`; `litryn_live_ends_in_text`), unless all
of that text goes.

#### Comments kept

An edit over a selection, a join and Enter keep every comment, in the block it stands in where that
stays: below the block's text where the block closes on a line of its own and still holds text, else
below the block. Those of a block that goes follow its words, below the paragraph that takes them.
One behind an item on its line stays behind the item, or goes with it. A comment on a line of its
own keeps its indentation there, and in another block takes the text's; one that text would read as
text (`--note`, a comment between two items) gets the blank that keeps it one
(`litryn_general_write_notes`).

#### Clearing cells

A range from one table cell to another of the same table clears them (Word): the text of each cell
it reaches goes, from the range's start to its end, and its caption's, while every `\table`, `\row`,
`\cell` and `\caption` header and closer, every `|`, and the spacing and comments between cells and
at a cell's edges stay; spacing the range reaches beside text of its cell that stays goes with it,
as does a wrapper whose text it holds whole. A bare cell left with no text is written `\cell{}`,
which keeps a caret. Typed text goes into the first cell, where the range starts, written as that
place takes it: a `|` in a bare cell escaped, a space that ends the cell `\space`, and in code as it
is, the code's delimiters written again where it holds them (`cells_typed`). Enter writes a line
break there, `\newline`, in code a line ending. The check covers the whole table.

### Enter

Enter, at a caret and over a selection, is [the general edit's](#the-general-edit) (`plan_break`). A
paragraph break is two of the session's line endings (LF by default, immutable; the session takes
the document's first), or one beside a line ending that ends a block's or a comment's line; existing
bytes are untouched. An edit that brings a lone CR against a lone LF makes one CRLF of them in the
session; a file Save writes without the session keeps them two line
endings, as Source shows them.

In the body of a command declared `takes: inline`, as in a table cell, Enter writes `\newline`:
that body holds no paragraphs, and a blank line in it would not lay out
(`litryn_authored_command_body`, `litryn_live_inline_call`). In a `\verb` there it is a line ending
of the code, a space.

| Target                                                    | Source effect                                                                                                                                                                 | Caret                              |
| --------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------- |
| MIDDLE `Hel\|lo`                                          | `Hel⏎⏎lo`                                                                                                                                                                     | the rest's first text, BEFORE_NEXT |
| on an indented line `  Hel\|lo`                           | `  Hel⏎⏎  lo`: the rest begins as its line does                                                                                                                               | the rest's first text              |
| beside spaces `Hello\| world`                             | `Hello⏎⏎ world`: a space/tab run stays where it is written, ending the paragraph before or starting the one after, where it shows nothing                                     | the rest's first text              |
| at a line ending of the text `one\|⏎  two`, `one⏎  \|two` | `one⏎⏎⏎  two`: it is a space there, and stays one for a [join](#joins)                                                                                                        | the rest's first text              |
| END `Hello\|`                                             | `Hello⏎⏎\blankline`, right after the text and before what is written after it: `for\|⏎⏎⏎each` → `for⏎⏎\blankline⏎⏎⏎each`, `Hello\|⏎\quote{…}` → `Hello⏎⏎\blankline⏎\quote{…}` | the new marker                     |
| START `\|Hello`                                           | `\blankline⏎⏎Hello`; `\quote{…}⏎\|Hello` → `\quote{…}⏎\blankline⏎⏎Hello`                                                                                                      | the text's start                   |
| END of a heading, a caption, a `\title` or an `\author`   | an empty plain paragraph after it, in the body style ([below](#enter-in-a-heading-or-a-list-item))                                                                            | the new marker                     |
| END of a list item                                        | a new empty item; on an empty item the list ends there                                                                                                                        | the new item                       |
| END in a `\block` (a named block style) or a `\quote`     | an empty paragraph in the block, its style continued                                                                                                                          | the new marker                     |
| a marker                                                  | one following marker                                                                                                                                                          | the new marker                     |
| a story, `\block`, `\quote` or note with no text          | two markers, the first for the empty line it showed                                                                                                                           | the second marker                  |

START and END are where the paragraph's text begins and ends, as LANGUAGE "Blocks inside a
paragraph" says it: at a blank line, and beside a heading, a list, a `\block`, a `\quote`, a figure,
a table, displayed maths or an object off its line with none between; what takes no room there (an
object standing free, a margin note) stays with the half it is written in
(`litryn_general_paragraph_edge`, `litryn_general_call_stand`). At displayed maths' own edge the
caret is of its line, and Enter there writes the marker beside it.

In a `\block`'s or `\quote`'s body Enter splits the paragraph within it, and both halves keep its
style, as Word continues a paragraph's style; the closing brace keeps its line. A second Enter at
the new marker writes another after it, before the line endings that followed the first (they set it
apart from what follows, so they set the second apart too); Backspace on each marker then takes back
exactly what each Enter wrote ([empty paragraphs](#empty-paragraphs-and-blocks)).

An inline command's body is inline text (LANGUAGE §12), so Enter inside one closes every one up to
the paragraph and opens it again, outer first, each spelled as it was: `\strong{Lit|ryn}` becomes
`\strong{Lit}⏎⏎\strong{|ryn}`, both halves of a `\link` keep its target, and those of a `\verb`
take the delimiters each needs (`\verb{a {b| c}}` → `\verb[[a {b]]⏎⏎\verb[[| c}]]`). At a command's
edge the cut goes outside it. Where commands part at a line ending of the text, one space ends the
first half in its place (`\heading{one⏎|two}` → `\heading{one }⏎⏎\heading{two}`). Beside a comment
line the paragraph parts there, and no comment becomes text (`one⏎-- note⏎|two` →
`one⏎-- note⏎⏎two`). Prose in a [literal group](#prose-in-a-literal-group) that parts is written in
braces, one that does not stays as it is.

Enter over a selection is one edit, never deletion then Enter: what is selected goes, and each end
keeps its scopes. A space beside the selection goes on showing at the new edge, where it is
`\space`: `one [two] three` gives `one\space⏎⏎\space()three`, also in a heading or an item, from one
paragraph into another, and beside an object or a `\verb` (`litryn_live_beside_kept`). In the text
of a declared command a space outside it is beside the selection only where none of that text stands
between. A half left with no text is an empty paragraph, `\blankline`, in the block that keeps more
on that side, so a whole paragraph selected gives two markers, the caret on the second
(POST_BLANKLINE); otherwise the caret is the rest's start. A heading, a list or a quote that keeps
nothing goes with the text. A block opened again is written as it was, on lines of its own where it
stood on such, and one that keeps its end keeps the line its closer stands on. Comments the
selection held [stay](#comments-kept) with the first half.

Enter with Ctrl, Alt or Cmd is no paragraph intention.
Shift+Enter writes a line break (`\newline`) at the caret or over the selection. Where the next
text would continue the name or attach to it, the writer adds `()` (LANGUAGE "Tokens").

#### Enter in a heading or a list item

Enter in a heading's or item's own text splits it, at a caret and over a selection:

- A heading splits in two, as Word keeps both halves' style: the rest becomes the next heading after
  a blank line, written with the same `level` and `style` and no id, as ids are unique
  (`\heading(intro, level: 2){Ti|tle}` →
  `\heading(intro, level: 2){Ti}⏎⏎\heading(level: 2){tle}`), over lines where the first is
  written so. At its text's end an empty plain paragraph in the body style follows and takes the
  caret; at its start one precedes and the caret stays in the heading.
- A `\title` and an `\author` are left at the ends of their text as a heading is; inside, their
  paragraph splits within them, both halves the title's.
- Enter over all the text of a heading, an item or a caption takes the text and the inline commands
  holding it alone, then does what Enter does at that text's end: the heading stays, empty, with its
  id, level and style, and a plain empty paragraph after it takes the caret
  (`\heading(level: 2){<Title>}` → `\heading(level: 2){}⏎⏎\blankline`); an item becomes two empty
  items, the caret in the second; a caption stays empty, the paragraph after its figure or table.
- A `\caption` holds one paragraph and a figure or table one caption: Enter in one standing last in
  its figure or table ends both there, the caption's rest a paragraph after it, an empty one at the
  caption's end (`\figure{…\caption{Cap.|}}⏎⏎ab` → `\figure{…\caption{Cap.}}⏎⏎\blankline⏎⏎ab`); a
  comment behind the caption stays in the figure. It is refused as `caption` where nothing at all
  stands before the caret in the caption, and anywhere in one written before its picture or rows:
  Word's new paragraph would stand between the caption and the picture, where a figure's body, its
  picture and one caption, holds none, and moving the rest after the figure or before it would put
  the picture between the halves or turn their order. Shift+Enter breaks the caption's line.
  Backspace or Delete on the empty paragraph after the figure takes it back: a paragraph holding
  only calls (a figure, a table, an equation) takes no caret, so the caret goes to the text on the
  other side.
- An item's rest becomes the next item, with the item's header (`\item(…){`). At its end an empty
  `\item{}` follows and takes the caret; at its start one precedes. An item of several paragraphs
  splits alike, those after the caret's going with the rest, a list it holds too; at the end of one
  of them the next item begins with an empty one, the others below it. Two items of one list that a
  selection ends in stay two, those between them gone. Enter on an empty item's caret line ends the
  list there: the item [leaves it](#an-item-leaves-its-list).
- A text's edges are where it stops showing. Whitespace, a `\space` of no kind and a line break
  show nothing at a heading's, an item's or a caption's edge, so Enter before only those is Enter at
  the end, and after only those Enter at the start; they stay as written
  (`\heading{Title|\space}` → `\heading{Title\space}⏎⏎\blankline`). A space typed at a
  heading's end is invisible, so Enter just before it is at the end the person sees. Word would
  split there and leave a second heading holding only the space.

Backspace and Delete at a caret follow Word. Backspace at the start of an item, or in an empty one,
[takes it out of its list](#an-item-leaves-its-list). A second Backspace joins the paragraph to the
list's last item, an empty one too, a list with the same header right after it joining this one, so
Enter then Backspace twice gives the bytes back. Delete at an item's end joins the next item, with
the line endings the braces between them stand on, or the paragraph after the list; Delete on an
empty item takes it, and at a list's end an empty paragraph after the list goes. An empty paragraph
that begins an item holding more text is that item's start: Backspace on it, or Delete at the end of
the item before, joins the two without it (`\item{A|⏎⏎\list{…}}` → Enter →
`\item{A}⏎\item{|\blankline⏎⏎\list{…}}` → Backspace gives the bytes back), and in a list's first
item it goes; Backspace at the start of the text after it takes that empty paragraph alone. Deleting
all of an item's text leaves `\item{}`. Backspace at the start of an ordinary paragraph after a
heading, or Delete at the heading's end, moves the heading's closing to the paragraph's end (inline
content only); Delete at the end of an ordinary paragraph before a heading or a list takes the
heading's or first item's text into it, the list opening again before its other items; Delete at a
heading's end before another heading, or Backspace at a heading's start after a heading of any
level, joins the two, the first's options kept (the inverse of Enter's split); Backspace at a
heading's start after an empty paragraph takes that paragraph, the inverse of Enter at the heading's
start; after an ordinary paragraph, written apart or on the line before, the heading's text joins it
as Word joins two paragraphs, the earlier one's kind kept: the heading goes, with the line endings
that keep text written after it apart, and one space or tab at the seam stays (Delete at the
paragraph's end gives the same bytes); after a block, the block's join below takes it. At the start
of a heading that begins its text nothing is before it, and the key changes nothing. Backspace never
takes a heading's kind away and leaves its text a paragraph of its own. Deleting all of a heading's
or caption's text leaves its braces empty. Keys in a block with no text are [the empty
block's](#empty-paragraphs-and-blocks).

#### An item leaves its list

Backspace at the start of an item, Enter or Backspace in one that shows nothing, and List or
Numbered list over items of that kind take items out of their list, as Word takes the bullet away
(`litryn_general_edit_leave_plan`). What each holds goes into the body that holds the list, for a
list in an item that item's, and the list closes before it and opens again after it, its header
copied, where other items stand on that side, a blank line between:
`\list{\item{A}⏎\item{|B}⏎\item{C}}` → `\list{\item{A}}⏎⏎B⏎⏎\list{\item{C}}`. A blank line also parts
it from text or a block, such as a table, written right beside the list, which would be one paragraph
with it. An item leaves whole, with all its paragraphs and the lists in it, the text of
[a literal group](#prose-in-a-literal-group) as the same words of prose; its own options, but its id,
its marker's and its start indent, its list's step, stay on its text in a `\block`, and one that
shows nothing becomes an empty paragraph, the caret on it. Where that is all the body around it
shows, a key leaves the body empty, and List off the blank lines it had, so that List on and off
again changes nothing.

Comments go with the item they stand with, each on a line of its own, as text has them only there:
one behind an item on its line, and those after the last item, below the words, one on a line above
it above them. One behind the list's opening brace is the list's, and stays with the part that goes
on. One an item begins with stays above its words, as far in as they stand. Words that would come to
open a comment at their line's start take a backslash.

#### Levels

Increase and Decrease List Level, and Tab and Shift+Tab, move every item a selection takes one level
in or out with all it holds, as one edit (`litryn_live_paragraph_level`, `litryn_list_level`). In, an
item goes into the list that ends the item before it, or into a new one there, of its own list's
kind: `\list{\item{A}\item{|B}}` → `\list{\item{A⏎  \list{⏎    \item{|B}⏎  }⏎}}`. Out, it follows the
item its list stands in. The items behind it in that list, and text behind the list, then go on in
it, so that the page's order stays: `\list{\item{A \list{\item{|B}\item{C}}}}` →
`\list{\item{A}\item{|B \list{\item{C}}}}`. An item that held nothing but the list goes with it.
Where a list comes to follow an item's marker with no text between, a `\blankline` keeps the item's
own line; [a literal group](#prose-in-a-literal-group) that comes to hold a list is written in braces
as the same words; comments stay beside what they stood beside.

The first item of a list has none above it to go under, one whose list stands directly in no item
has none to follow, and lists nest eight deep ([LANGUAGE](LANGUAGE.md#lists)): such an item stays
where others move, and where none can move the command is refused, by name. A heading that stands in
no item goes a level down or up instead, within 1 to 6, by the same command over the same selection,
but for Tab, which acts on items alone; Promote and Demote Heading act on headings alone, those in
items too.

### Empty paragraphs and blocks

A paragraph that shows nothing is written `\blankline`; a block that shows nothing is one empty line
of its kind ([LANGUAGE](LANGUAGE.md#empty-blocks)) with one caret stop, an EMPTY_STORY target and a
BLANK_PARAGRAPH cell whatever the kind: after its number, label or marker, else at the line's start.
Typing writes in the braces, on a line of its own or inline as the body is written ([written
source](#written-source)), the spaces they hold kept. One holding comments alone is such a block
too: its line is the one below them. The edits that empty a block (above) leave the caret at that
stop, and a selection may begin or end there as at any text.

| Empty                             | Enter                                                    | Backspace, Delete                                |
| --------------------------------- | -------------------------------------------------------- | ------------------------------------------------ |
| paragraph, `\blankline`           | another after it, with the caret                         | it goes                                          |
| heading, `\title`, `\author`      | an empty paragraph after it, with the caret              | it goes                                          |
| `\block`, `\quote`, story         | a second empty paragraph in it, with the caret           | the block goes; a story keeps its line           |
| item                              | the list ends there, an empty paragraph                  | [the item's](#enter-in-a-heading-or-a-list-item) |
| caption after its picture or rows | an empty paragraph after the figure or table             | nothing                                          |
| caption before them               | refused (`caption`): no paragraph can stand between them | nothing                                          |
| note                              | a second empty paragraph in it                           | nothing; its mark's deletion takes the note      |
| cell                              | `\newline`                                               | nothing                                          |

An empty paragraph goes alone, whatever makes it, by a key at it or at the edge of the text beside
it: a `\blankline`, a [`\break`](LANGUAGE.md#space-newline-tab-nobreak-blankline-break) with its
options, a heading, `\block`, quote or item that shows nothing (`litryn_general_edit_empty_plan`).
With it go the formats that hold it alone, the blocks around it that show no more, the call of a
declared command that does not either (`litryn_live_empty_call`), and a list with its only item. The
texts on its two sides stay apart, but for two lists of one header, which are one again. One key
takes one, and is one Undo step.

Of the white space round it, that on one side goes with it, and that on the other stays as written
where it sets the two sides apart: with two line endings between paragraphs, one beside a heading,
`\block`, quote, list, displayed maths or an object on lines of its own, none at the body's edge.
What stays is the side at the body's brace, else between two paragraphs the side with more line
endings, one past the blank line being a space written as one, elsewhere the side with fewer, else
the shorter. Where neither side has enough, they are written. So a key takes back exactly what Enter
wrote:

| Before (the caret at `\blankline`) | After               |
| ---------------------------------- | ------------------- |
| `A⏎⏎\blankline⏎⏎B`                 | `A⏎⏎B`              |
| `for⏎⏎⏎\blankline⏎⏎each`           | `for⏎⏎⏎each`        |
| `A⏎⏎\blankline⏎\quote{…}`          | `A⏎\quote{…}`       |
| `A.⏎⏎\blankline⏎}`                 | `A.⏎}`              |
| `\equation(e){x}⏎⏎\blankline⏎}`    | `\equation(e){x}⏎}` |
| `A⏎⏎-- c⏎\blankline⏎⏎B`            | `A⏎⏎-- c⏎B`         |
| `A\blankline()B`                   | `A⏎⏎B`              |

The comments in it and the objects that take no room stay in its place, on lines of their own. A
comment beside it keeps its line and counts as what sets the two sides apart. Backspace leaves the
caret at the stop before what went, Delete at the one after, each at the other where there is none,
and a key at the text beside leaves it there; in a body that then holds no text it stands on the
line left there (`\paginate(s){⏎\blankline⏎}`, `{|}`), and in the braces of a declared command that
writes text beside it (`\x{|}`). The key does nothing where the caret would have no place in the
text that is left: beside displayed objects, generated text, a `\break` or a margin note alone; nor
on the one line of a cell, a caption, a note or what a command that writes more is given as blocks.

A `\blankline` holds the caret in an item or a cell too; one standing first in an item or a labelled
block is its number's or label's line. On any of these lines the caret is as high as the line is
with a letter, also where the leading is less than the font's height. On a centred line, as a
figure's caption of one line is, the caret stands in the middle, and the first letter spreads both
ways from it.

A key held on a `\blankline` that ends its story takes several in one transaction
(`litryn_live_marker_inputs`). Each Enter there writes two of the session's line endings and another
bare marker at the same boundary; Backspace takes such a unit a key, each matched byte for byte,
while the stop before proves the marker that stays. The last marker, any other spelling and another
owner end the run, and the next key has a plan of its own on a fresh publication.

### Objects standing free
An object with `anchor: free` and a margin note (`anchor: outside` or `inside`) take no room in the
text they are written in ([LANGUAGE](LANGUAGE.md#anchored-objects)), so Enter, Backspace, Delete and
typing do there what they do without one, and none of them takes it away, but for a margin note
right beside the caret in its line, which is a character of that line to Backspace and Delete. It is
deleted so, as an object, or with a selection over it. It stays by the text it stands with. Below,
`@` is its call, in its text or on a line of its own before it, and `|` the caret:

| Key                                                     | Source effect                                                                                                                                                              |
| ------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Backspace or Delete joining two texts                   | `One.⏎⏎@⏎\|Two.` → `One.\|@Two.`: it stays between the two, which join with no space the writer did not type                                                               |
| The same, with a space of the texts beside it           | the space stays where it is written: `One⏎⏎@ \|two` → `One\|@ two`, `One⏎⏎⏎@⏎\|two` → `One⏎\|@⏎two` (as Enter writes `One\|⏎@⏎two`), and so does a comment's line          |
| Backspace or Delete beside it in a line                 | the caret passes it: `One@\|two` → `On\|@two`, `One\|@two` → `One@\|wo`; a margin note goes: `One@\|two` → `One\|two`                                                      |
| Backspace at a text's first word                        | nothing, though it stands before it                                                                                                                                        |
| Backspace at an item's start                            | the item leaves its list with it (`\item{@\|One}` → `@\|One` after the list), and again joins it to the item before                                                        |
| Enter at a paragraph's start                            | `@⏎\|One` → `@⏎\blankline⏎⏎\|One`: it stays by the empty paragraph, before the text                                                                                        |
| Enter in a paragraph                                    | it stays with the half it is written in: `@⏎On\|e` → `@⏎On⏎⏎\|e`, `One\|@two` → `One⏎⏎@\|two`, and at the paragraph's end with its text: `One\|@` → `One@⏎⏎\blankline`     |
| Enter before it and a line ending                       | the line ending, a space that would show nothing at the second text's start, goes before it: `One\|@⏎two` → `One⏎⏎⏎@\|two`                                                 |
| Enter before it in a heading                            | the second heading begins with its words, and it stands before them: `\heading{One\|@ two}` → `\heading{One }⏎⏎@⏎\heading{\|two}`                                          |
| Enter in an item                                        | the same for the two items, one it alone is left in keeping a line: `\item{@\|One}` → `\item{@\blankline}⏎\item{\|One}`                                                    |
| Enter or Backspace in such an item                      | the item leaves its list with it, each on a line of its own: `\item{@\|\blankline}` → `@⏎\|\blankline` after the list                                                      |
| Backspace or Delete taking an empty paragraph beside it | the paragraph goes alone, the caret at its text: `One⏎⏎@\blankline⏎⏎\|Two` → `One⏎⏎@\|Two`                                                                                 |
| All a text's paragraphs deleted but it                  | it stays alone, the caret behind it: `@⏎⏎[One⏎⏎Two]` → `@\|`                                                                                                               |
| The last letter deleted                                 | an empty paragraph beside it, in any body: `@O\|` → `@\|\blankline`, `O\|@` → `\|\blankline@`, and before a format it stays in: `\strong{O\|@}` → `\|\blankline\strong{@}` |
| A letter typed there                                    | it takes the marker's place, `@N`, a paragraph before an object that stood after it, `N\|⏎⏎@`, and before one in a bare cell, which holds one paragraph, `N\|@`            |

An object in the text's line is text: a join goes up to it (`One.@` with `@` in the line, and `Two.`
after a blank line, give `One.@|Two.`), and one on lines of its own is chosen by the first key ([The
general edit](#the-general-edit)), past those that take no room (`\equation{x}⏎⏎@⏎|two`). A key at a
list item's start or in one of its scopes finds the object past the braces between
(`\strong{One|}@two`), and blank bytes beside it that are no space of the texts are the join's
separator (`litryn_general_edit_free_within`, `litryn_live_free_round`, `litryn_live_join`). The
journal's cases hold every row to its bytes, to what the next letter typed at the caret left there
gives, and to the bytes before after Undo (`litryn.editor_session_journal`), and the table
`tests/edited_texts.txt` the spaces and the comments beside it.

### Settings before any text

A paragraph with nothing typed in it takes every setting that one with text takes, and what is typed
there next has it: its style, each paragraph, composition and text property, its box, and its kind
(a heading, a list, a quote). `empty_paragraph` (`app/live_session_format.c`) writes each at once,
as typing the words first and then setting it would. It goes among the options of what the paragraph
is already: a heading, an item, a caption, a cell, a quote or a `\block` of its own. Any other, a
text's first line, a note's, or one among others in an item, a `\cell` or a `\block`, takes a
`\block` in the place of its marker, which gets the blank lines its text will need beside other
text:

| Before (`<>` the caret) | Size 18 set                                      |
| ----------------------- | ------------------------------------------------ |
| `\paginate(text){<>}`   | `\paginate(text){⏎\block(font-size: 18pt){<>}⏎}` |
| `One⏎⏎<>\blankline`     | `One⏎⏎\block(font-size: 18pt){<>}`               |
| `\heading{<>}`          | `\heading(font-size: 18pt){<>}`                  |
| `\footnote{<>}`         | `\footnote{\block(font-size: 18pt){<>}}`         |

Further settings go on the same construct. Reset takes the option away, and a `\block` goes with its
last one; what is typed at the marker then left is a paragraph of its own, right beside a list too.
A setting refuses where it would for text, for the same reason.

A setting made on the page waits for its text. When the caret goes elsewhere, on the page or in
Source, or to no text, with nothing typed there, the setting is taken back: the bytes are those
before it, and its Undo steps go (`paragraph_leave` in `app/editor_session.c`,
`litryn_source_history_withdraw`). It stands as any edit does once something is typed there or
changed after it, and once the document is saved or exported. Some changes stand from the start, as
they show without text or are not the paragraph's alone:

- one to a paragraph that draws a box before or after it;
- one that takes away the paragraph's own `\block`, or takes the paragraph out of its list or its
  quote;
- the kind of a list that holds anything else;
- a style made or changed from the paragraph;
- a kind given at Source's caret.

`litryn.empty_paragraph` makes every setting at every empty place, alone and after others, and
compares each with typing first and setting then.

### Containers and cells

A `\quote` is a block. A row or item on its own lines is transparent to the edge scan, so a line
break typed there is `\newline`.

A bar typed or pasted as plain text directly inside a `\row` is written `\|` to keep the cell
whole. Inside a `\cell` or a formatting command the same bar stays `|`.

In a cell, Enter with both ends in it is a typed line break; a range into another cell [clears the
cells](#clearing-cells). Emptying a written `\cell(…){…}` leaves `{}`, a bare cell `\cell{}` taking
the caret; a deletion leaving a heading, an item or a caption with no text leaves its braces empty.
A cell turned by `rotation` (LANGUAGE §8) edits as upright; its source-break cell has no stops. An
empty line of a turned cell or on a path stands turned at the place its first letter takes
(`litryn_text_display_line_end`), and holds the caret there. An empty line's hard-line
stop starts a deletion as a cluster's does (`litryn_native_edit_adjacent`), so Backspace or Delete
there takes that `\newline`; on an empty first or last line they go collapsed
(`cell_empty_line_backspace`). The session tests `quote_editing`, `container_text_editing`,
`table_cell_deletion`, `turned_cell_deletion`, `cell_enter_and_empty` and `cell_edges_and_formats`
hold each placement to the bytes of the construct written inside a Paragraph.

### Publication and evidence

Every commit republishes the same way; the live session reuses unchanged paragraphs, and each
committed test edit equals a cold session. Admission implies no typography resolution. Witnesses:
`test_editing.c`; the editor session tests (`test_editor_session_*.c`, shared checks in
`test_editor_session.h`); `test_session_text_edits.c` (planner cases as hosts send them, the caret
checked, `--stops` maps every byte to whether a caret stands there) with
`test_blankline.h` and `test_generated_space_boundaries.h`; `litryn.session_text_edit_histories`
(200-step typing, deletion and Enter histories, each step equal to an independent byte model and
every fiftieth to a cold session); and `litryn.session_text_edit_allocation` (each allocation of an
edit failed in turn, bytes and revision kept, the edit then committing). Failure controls fail a
named assertion with an ordinary nonzero exit ([VALIDATION](VALIDATION.md)).

## Visual authority

### Presentation flow

The page takes its paragraphs, visible words and stops from [itemization](TEXT_COMPOSITION.md#itemization).
The mappings record the owners even where a space spans more than one or disappears
([normalization](#normalization)). A `\newline` contributes one line feed. A paragraph holding
just that command has two lines with a caret on each. An inline object, formula, note mark,
`\ref` or field takes the space of its own contents and the stops of one atom. Deleting its
command when that empties its paragraph leaves a [marker](#empty-paragraphs-and-blocks).
A note's body has stops of its own where the note is set.

[Capture](#forwarded-editing) admits each target from these mappings or from the paragraph's
marker and its authored owner. A generated mark or a repeated input offers no place to write.
The general edit reads the scope paths of the selected stops in the current syntax tree. A
join across formatting keeps both sides' formats, a join beside an object that takes no room
keeps that object, and the braces of a heading, item, caption or cell limit that body's text.

### Headers and footers on the page

A header's or footer's text ([LANGUAGE](LANGUAGE.md#headers-and-footers)) is one value repeated on
every page showing it, each page's copy an instance story. That copy takes the caret with
MARGIN_TEXT authority, beside DIRECT_STORY: its targets plan in the value's Content as story text
does, so an edit there changes the one `header:` or `footer:` value and every page showing it
follows. The admission (`litryn_visual_targets_create`) takes it only where
`litryn_publishing_margin_text_written` proves the page shows that value written as text at the
level and key it reads (`litryn_publishing_margin_shown`: the document, the paginate a page is
written in, or the page's owner; the value, `first`, `left`, `right` or `rest`), in the session's
own file. Paragraph commands act within one such value, including at a caret in an empty one.
Removing its last block leaves the caret inside those braces. Source follows the same Content through
the option and page key (`litryn_edit_content_at`). A range across two keys, between header and
footer or from either into body text has no single owner. Both ends in Source must stay inside the
same value even when another version has no page and hence no targets. For an end between
the words, the innermost written story in the current publication owns that position. This also
keeps a range from crossing into a frame in unused artwork. The relocated caret stays
on the page typed on (`typed_page` in `app/live_session.c`), the
copy there preferred among the copies of the same text. Properties resolves paragraph settings
for the selected copy on its page. The shared Content identifies the text to edit, while the
publication's story occurrence identifies which copy supplies the settings. The built-in
alignment reads Centre or, in a paragraph with a tab, Start. Properties takes that choice
from each published paragraph, even where two paragraphs share a scope.
A copy whose page is pending may have no text yet
([PUBLISHING](PUBLISHING.md#copies-of-repeated-texts)). The editor requests its page like any other.
Words of the value selected in Source are formatted in the first copy that has text
(`litryn_live_source_reach`), as every copy shows the same source. `\page-number`, `\page-count` and
running heads are fields ([Stops](#stops)). The page's target names its field (`header` or
`footer`), which the page uses to dim the rest of the page and to keep caret keys in that copy.

A copy is read-only, with no caret, where the value is another file's in a book, where it is not
text as written (a call or a name, `LITRYN_PUBLISHING_MARGIN_OTHER`), and on a blank page, which
shows none.

A selection across fields can replace an entire field with text. The general edit follows the
header or footer binding and, where present, its page key. The braces of that value bound a
separate story even on a page inside a paginate. The paragraph check encloses the rewritten
region in the same kind of binding.

Where a page shows none or empty text, the first committed text writes it
(`LITRYN_EDITOR_MARGIN_TYPED`, `litryn_publishing_margin_text_typed`), as typing writes text
(`litryn_authored_edit_encode_typed`): into the value the page shows, `none` or `{}` taking the
text; with none shown, into the document's, its key the page's kind (`first` on a page opening its
text or a break, else `rest`) where the document writes keys. It is one source edit and one Undo
step, with the caret after the text in that page's copy. It refuses a page showing text (typed
into in place), a blank page, a value another file writes or one written otherwise than as text or
`none`, and what is typed holding a line ending or bytes that are not text.

## Forwarded editing

### Forward lenses

A forward lens is permission, not an inferred inverse. `doc.forward(input.body)` accepts only the
direct native Content imported from a supplied field of the executing registered command binding;
the binding adapter and Content builder check the field, call, ordinal, source identity, revision,
length and authored reference. Generated Text, sequences, wrappers and an already forwarded value
refuse. A forward adds a transparent node and occurrence metadata, no whitespace, paragraph or
shaping boundary, and mutates nothing; a plain return of `input.body` grants nothing.

The realization checks each lens against what its call read and counts every placement of each
supplied root: one placed twice is read-only. `forward_targets` joins Text
mappings to unique lenses; capture combines them with every cluster contributor, and the query
returns none, one target, authored without permission, repeated input or mixed suppliers. A
generated ligature or combining cluster has no target. The application adds DIRECT_STORY targets
for story text and markers; story-to-forward and cross-forward ranges refuse. Wasm runs the
read-only query only.

### Scope and permission

The permission root is the exact supplied Content of one unique forward (or the story); a Text
target and stop name the site. Each intention revalidates epoch, generation, revision, attempt,
publication, evaluation, font namespace, forward declaration, Content reference and current
ownership (`litryn_authored_content_scope`), followed from the Content to the Text across native
wrappers, never another invocation. A native block that closes at its recovery point still owns
its Content. A literal code body needs both of its own delimiters. The finalized footprint and
every edit site lie inside the BODY interior from current delimiter origins, never its braces,
header, other arguments or outer prose. If the last paragraph takes the body's closing brace,
the body extends to its end and the earlier paragraphs remain editable. Only a
[literal group](#prose-in-a-literal-group) gives up its delimiters. The edits must replace both
with braces. Collected endnote text keeps the story's authority but plans in the note's body
(`litryn_forward_target.scope`). The page sends typed text as strict UTF-8 of at most 65,536
bytes without CR, LF or NUL (`payload` in `app/native_input.js`).

Before typing at a Text or object stop, `litryn_forward_typed_edits` checks the current view
and traces ownership again, including for a literal payload whose bytes need no escaping.
It checks each final edit against the Content that owns the stop and the delimiter rule above,
including where a format or a space changed the spelling. A collected note's object takes its
owner from the same occurrence as its neighbouring text. The session stages the batch within its
edit and storage limits and calls `litryn_live_apply` once. The ownership checks use the same
record and byte allowances as target capture. Even a local edit checks the current syntax and
source regardless of size. A session accepts 1,000,000 edit operations, no-ops included.
Planning and capture of targets, GAPs and stops have no fixed document ceiling
(`litryn_native_capture_default_limits`,
[DEVELOPMENT](DEVELOPMENT.md#no-artificial-limits)): counts are bounded by the memory they take,
debited and reported; one stop query is bounded at 8,000,000 visits. Planning work is reported apart
from evaluation and shaping.

### Stops

The `native_edit` owner copies cells in visual order with spatial and per-target logical indexes. A
stop stands only at a grapheme boundary of an eligible target's displayed text
([OUTPUT](OUTPUT.md#clusters-and-graphemes)); LTR left/right map to logical start/end, RTL
reverses. Generated, repeated, mixed and discretionary material has no stops; zero-width cells are
ambiguous; escapes expose only outer edges; collapsed whitespace maps to its group. Suppressed wrap
spaces and a cluster showing nothing of its own or only generated material (a soft hyphen) bridge a
range without stops; Backspace after or Delete before removes the whole `\-` or U+00AD. One that
opens its paragraph or a forced break's line has both its stops, as no text stands before it there.

An inline object, inline maths and each field (a note's mark, a `\ref`'s label, `\page-number`,
`\page-count`) is one OBJECT cell of its own target, its stops at the construct's ends
(`field_object` in `forward_targets.c`); a collected note's label has none. A space at a label's end
that the text's beside it joins is no part of its cell. Broken inline maths has
a continuation cell on each earlier line (packet flags 2048, 4096, 8192), outside cover and word
edges, its start stop on the opening one. Backspace after an object or Delete before it deletes the
construct, a note with its body; typing at its stops is the neighbouring Text's. Where no Text is
beside that end, typing and paste are written at the construct's end
(a bare name gains `()`, `\page-number()Next`), refusing where
they would join the source beside. Enter beside an object parts its paragraph as beside a character
([Enter](#enter)); Backspace before an object starting its paragraph or Delete after one ending it
[joins](#joins) as beside a character. A paragraph style at an object selects its paragraph by its
Texts (`paragraph_selection`).

The point query needs the region union to name one target, then takes the nearer cell edge;
midpoints and conflicts are ambiguous. Ranges normalize to logical order across reverse drags and
disconnected bidi or page coverage. Queries allocate nothing, never read source, have visit and
output limits and keep outputs on failure. Collapsed Backspace and Delete send the range to the
adjacent stop (`litryn_native_edit_adjacent`), or the key alone where there is none (NONE).

### Relocation

After commit the plan's caret relocates: source ID, new revision, position and affinity must match
exactly one new stop (POST_BLANKLINE a marker's start, BEFORE_NEXT; POST_PARAGRAPH_START a fresh
GAP or caret line; a collapsed POST_TEXT the caret line of the body it emptied). A collapsed
POST_TEXT at a place without any stop takes the first after it where it stands before text (a
paragraph Enter begins with a scope, whose header has none). A deletion's takes the stop beside its
place where none takes a caret (a format left with a comment alone, a text's end behind a soft
hyphen), the last before it or, where a space shows between the two and no text ends there, the
first after it, so that a deletion that leaves text leaves a caret. The end of an object on lines
of its own is the stop past them, which ends its cell. Typed text without a stop (past its last
frame) leaves none: what is typed next would go before it. No old index is reused; several matches
publish no selection, except for Undo and Redo, below. Evidence survives a derived failure for a
same-revision retry. The caret stands after typed text, at a deletion's start, at the new
paragraph's text after Enter (past whitespace and comment lines), on the new empty paragraph after
Enter at an end; a format keeps its selection.

The current capture's cells keep where their stops stand in the source, in the same chunks, counted
from the least place there. A segment of cells so has a closed source interval. A page
contributes a segment of its own or slices of earlier segments whose cells it took by proof.
A slice keeps the whole chunk's bounds translated by the same amount as its stops, including
a translation through zero. The index keeps the greatest end through each segment and
the least start from each segment onward. These stay ordered even when repeated text, notes
or moved slices overlap. The search uses the ends to find the first possible segment by
binary search and the starts to stop past the last. Each candidate interval is checked.
The position inside a segment can run in either direction.

`native_relocation.c` uses these bounds for each endpoint and for the ranges Undo and Redo
search. Only the actual stops decide the location. A missing affinity still requires checking
the other side, and an ambiguous position stays ambiguous. Verification repeats the search
over every stop and compares the target, both ends, rank and reveal decision.
`relocation_reads_its_page` checks the segment and stop counts for typing and Undo on fully
published documents of 8 and 64 pages.

### Undo and Redo

Undo returns the caret or the selection to where it was just before the step it undoes, and Redo to
where it was just after the step it makes again, visible, the view scrolled to it: for typing, Enter,
a deletion, a paste and a command alike, so a press made by mistake is taken back with the person
where they were. A run of typing or of a held deletion undone as one step returns to where the run
began. Each step holds both places, as source positions with their kind and sides
(`litryn_source_history_places`), within the history's byte budget: the one before is the visual
target the command was given (`litryn_live_before`), the one after what its planner left
(`litryn_live_post`). An edit in the source pane brings the pane's own caret or selection before and
after it. Both views take the one place, the source pane with its moving end where it was; the page's
caret for a place kept in the source pane is that of text restored there (below).

Where the step holds no place, or the place has no stop now, the caret stands at the restored text
instead (POST_RESTORED, AFTER_PREVIOUS): at its end; else, in order, at the stop past the whitespace
after it; the last stop inside it (a `\nobreak{…}` whose closing brace has none, or a restored
`\blankline`); the stop before the whitespace before it; the first text of a command standing
directly after it, whose text starts inside it (`\strong{…}`, `\heading{…}`, `\list{…}`); the last
text of a command ending directly before it (an `\item{…}`), which comes before that one where only
it touches the place. Across stories an earlier of these wins, and the step's own place before all;
of the last stops inside it in several texts, the later. A step restoring two places, as a join
across a block's edge (the seam, and the block's closing or header) or a text moved past others,
ends at the later one. Restored text with none of them, as a setting, a page box or a declaration,
moves no caret: the page keeps its selection, so Properties and Settings stay on what they show, and
only the source pane selects the restored range. An object's step reveals its object.

Undo and Redo keep the keyboard where the person was. Pressed on the page while it holds a caret
(its keys, or the Edit menu while the page last held the caret), also again while the page of the
step before is on its way, the page keeps the keyboard with its caret at that place; the source
pane's selection moves without taking focus. Pressed in
the source pane, or on a page holding no caret (a frame chosen with the selection tool, a setting
changed), the source pane takes the keyboard with that place selected, and the page's caret
moves too where the restored text has one, so switching views later shows the same place.

### Empty paragraphs and gaps

A [BLANK_PARAGRAPH](OUTPUT.md#explicit-editable-geometry) cell's one stop carries
marker-start/BEFORE_NEXT evidence, and a range may start or end at it
([below](#ranges-across-targets)). Enter writes a following marker, input replaces the marker,
Backspace and Delete [take it away](#empty-paragraphs-and-blocks), one per event.

A marker's owner must be the current authored command with that whole origin.
`litryn_forward_empty_place` proves that the owner belongs to the admitted Content, including
the text of a note. A blank marker stands outside inline formatting.
A block holding no text owns its caret in its own Content (EMPTY_STORY). The caret stands past
free objects and below comments. `litryn_general_edit_empty_stop` and the edit use the same
source walk to locate it.

A GAP is the supplied Content of a unique forward with no flags, issues or children and checked
OPEN/BODY/CLOSE origins. `{}` and blank-line trivia keep their bytes. `{ }` holds an authored
Paragraph and has no GAP. Placement uses final mappings. A GAP gets a cell only at one exact
`(page,line,x)` cluster edge between words of its own call, hit only in unoccupied line-edge space.
A line tells its own (`src/native_gap.c`): the targets where its text stands and what it shows
there, and at its start or end whether the text goes on there on another line, of a page made or
pending. So only the lines whose cells are made are asked. Input returns POST_TEXT, Enter writes a
marker, deletion is a no-op and movement returns NONE. Queries are paper-local. GAP and blank
intervals never enter margins. A GAP is numbered where it stands among its paragraph's targets, and
holds no text: two texts that meet there meet past it (`litryn_native_edit_beside`), a selection's
texts begin and end past those at its ends, and of a text's stop and a GAP's at one place the text's
comes first.

### Keyboard navigation

`litryn_native_edit_move` queries only the detached owner. Left/Right move in physical x order on a
line, then to the adjacent line holding the target, across pages; the two affinities of one
boundary (`same_boundary`) are one position, the `after` member when co-located, and each step
strictly changes rank. Where they stand on two lines (a soft wrap, or a word hyphenated there) the
position is the next line's start, where typing appears, as Word's caret is: Right onto it stands
there (downstream), Left onto it from that line stays there and the next Left leaves it, Home on
that line gives it; only End (`litryn_native_edit_line_edge`) or a click there gives the line
end's own place (upstream), the caret staying on the line clicked.

Where a line wraps softly at a space, its end is after the space hanging there, as in Word: the
space is a cell of no width with a stop after it (`litryn_native_edit_hanging`). Of places at one x
of a line that end comes first (`place_before` in `src/native_edit.c`), so End, a click past the
line's end (`litryn_native_edit_past_line_end`), Up, Down, Page Up and Page Down all put the caret
there, drawn at the line's end (upstream); Home on the next line gives the same byte offset at that
line's start (downstream). A click on the last letter's right half stands before the space.
Shift+End selects through the space, and Right from the upstream place moves past the next line's
first letter. Delete there takes that letter and the caret keeps its place while the line still
wraps there; so does any Delete from within a line whose caret it leaves at that line's wrap: held,
Delete takes word after word, and the caret leaves its line only with the letter before it
(`litryn_authored_edit_post_selection.upstream`). A caret after text typed there stands at the next
line's start, where the next letter appears. The paragraph composer breaks a paragraph's lines as a
whole, so an edit may also re-break lines before the caret; `composer: line` keeps those still, and
only the caret's own word may change lines, where the spaces after it no longer fit. A line ending
in a hard break ends before the break and a hyphenated one after its hyphen, where Delete leaves the
caret at the next line's start. A right-to-left or turned line's hanging space has no stop. A `\tab`
that a soft wrap follows has a place behind it in the same way. One that ends its paragraph, or a
line before `\newline`, takes no room in the line either (LANGUAGE "Tabs"), but the place behind it
stands at the tab's stop, or at the line's end before that, as in Word: what is typed there comes
where the caret stood, and the blank between is the tab's, for a point and a highlight
(`litryn_inspection_cluster`).

At a target's end a Text caret goes on into the next Text of its navigation group, the text it
stands in ([Ranges across targets](#ranges-across-targets)), past whatever is set between its
lines: a list's markers, a page's notes, the words given to a command. The arrows stay at a note's
end and go on to no other note. Where two Texts of one paragraph meet (a format, a link) the two
edges are one position, passed in one step. A paragraph's and a table cell's start and end are
places of their own, as in Word, though the end of one and the start of the next share a logical
offset (`paragraph_start`, `one_position` in `src/native_edit.c`): Right goes from one to the other
and Left back, and a letter typed goes to the side the caret stands on. Up/Down pick the nearest x
on the group's next line, in reading order through columns, lanes and bands; stretches of one row
beside a wrap are one row, so a both-sides wrap in a one-line column steps stretch by stretch and
one-line lanes of unequal heights can merge. Of two equally near places the left one is taken, and
of those at one x the line's end, then the first in the text: Up and Down always move where the
text has a line that way. A point or a word step whose meanings tie returns AMBIGUOUS; NONE,
AMBIGUOUS and failure keep the range and preferred x.

The shell keeps one signed i64 preferred x (BigInt), reset by pointer, horizontal moves and
relocation, cleared by Escape, retirement and pagehide. Shift moves the focus within its
navigation group. Only trusted noncomposing arrows are handled, sending no edit: plain, Shift, and Ctrl
(Option on macOS) by word or paragraph; other modified arrows do nothing. Moves use no browser
geometry, source, Lua or layout; vertical queries cost O(log stops-on-line + inspected records). The
index keeps cells in page chunks (`litryn_native_edit_reader`, `litryn_native_edit_assemble_pages`),
those of a page or line [proved moved](PUBLISHING.md#moved-pages-and-lines) taken by reference.
Queries go by target: where that is not the order the cells are painted in, as with a page's notes,
an empty input among a line's words or a line written from right to left, the index holds it too
([PUBLISHING](PUBLISHING.md#proportionate-updates)).
The worker builds its owners `without_movement` and `without_points`
(`LITRYN_PUBLICATION_QUERIES_ELSEWHERE`), where moves refuse; the inspection module builds
those indexes. `litryn compile`, which only makes files, makes no edit target, no gap and no editing
index at all (`LITRYN_PUBLICATION_QUERIES_NONE`).

### Ranges across targets

A caret stands in one text and so does a selection: a story's, without its notes; one note's; or the
words one argument is given, without the notes among them. Each is a navigation group
(`litryn_forward_target_group`), and its notes go with their marks. An argument given no words holds
one gap in its own group. Up and Down stay there. Ctrl+A takes that text alone, and Shift and the
keys stop at its ends. A drag or Shift+click from it over anything else, a note, another frame's
text or blank paper, holds its place nearest to the pointer on that page, and on a page with none of
it the focus stays where it was (`litryn_native_pointer_find` and `_focus` in
`src/native_pointer.c`). The session refuses a range whose ends stand in two texts as an invalid
argument. The anchor gives the range its target. C checks a range between two targets by its ends
alone and gives its highlight a page at a time ([OUTPUT](OUTPUT.md#explicit-editable-geometry)). An
end is a nonsuppressed Text stop or an empty line's, an empty paragraph's as one's between two line
breaks: the line a range starts at is in it, and the one it ends at is not, as the text of a
paragraph is. At one logical offset, a paragraph's end, the empty lines after it and the next one's
start stand in the order of their lines. Every Shift key and every press from any stop so leaves a
selection, or leaves the one there was where nothing lies further. An edit reads the two stops again
in the publication they name and hands [the general edit](#the-general-edit) the source between them
(`litryn_live_selection_get`).

### Word movement and committed input

Ctrl+Left/Right (Option on macOS) move by the pinned Unicode default word algorithm over final
target bytes, without dictionaries or `Intl.Segmenter`, to existing stops only: through the Texts of
a paragraph, then to its end or start, and from there to the next paragraph's or table cell's start,
or to the last word of the one before, an empty line, inside a paragraph too, being a place of its
own. Shift extends the selection there. Ctrl+Backspace and Ctrl+Delete delete to the word stop in
the target, one range deletion, or as plain keys at its edge; while an edit lands only plain
deletions continue. A
deletion the platform names no key for (an Android keyboard's `Unidentified`/229 with
`deleteContentBackward`, `deleteContentForward`, `deleteWordBackward` or `deleteWordForward`) is the
page's Backspace or Delete, by character or by word.

The IME adapter (IDLE, COMPOSING, FINALIZING, CANCELLED; one per page) keeps bounded transient
preedit and commits as [EDITOR_APP](EDITOR_APP.md#composition-and-platform-input) states: no
preedit, candidate key, sink diff or end event alone grants a commit, and the coordinator
revalidates the captured stops. Admitted terminal protocols: the textarea's (Firefox
157 / IBus Anthy: trusted nonempty `compositionend`, then trusted `input insertCompositionText`)
and EditContext's (Chrome 154 / IBus Anthy: a trusted `compositionend` whose data is the text its
`textupdate` events gave, [EDITOR_APP](EDITOR_APP.md#the-fields-text)). Unknown orders, untrusted
ends and legacy `textInput` refuse; pointer, focus and selection changes, and pointer movement
during preedit, give a composition up; empty, cancelled or invalid completion never deletes a
selection; duplicates cannot recommit; candidate Enter cannot split a Paragraph
([VALIDATION](VALIDATION.md)).

### Pasted text

A trusted paste reads the clipboard's `text/plain` synchronously in full. An empty paste deletes
nothing. Of `text/html` it reads one attribute,
`data-litryn`, in a document that loads and runs nothing: the source it carries is a proposal the
session admits, and it grants nothing ([copied source](#copied-source)). No other HTML, DOM text or
asynchronous read supplies a paste.

Both immediate and queued pastes use `pastedText` (`app/native_input.js`). LF, CR LF, CR and
U+000C (a page break in Word) become U+2029. U+000B (a manual line break in Word), U+2028 and
U+0085 become a line feed. Of the other control characters only the tab stays.

Several waiting pastes can share a single insertion at one current caret. The immediate
inverse of Cut takes priority. Each input passes through the ordinary planner at that
caret, with its own copied source and trust checks. Keep each exact source spelling and
its end. An input may join only if it inserts there and leaves a collapsed text caret
after a visible ending. A hidden character can have no stop. A trailing break can return
to the opposite side. Give such inputs their own turn.

For a literal insertion, the planner can prove that the bytes will only extend one
existing leaf of raw text. It checks the exact owner and both joins, including at a
body or line boundary. A change to syntax, a possible comment, an existing problem or
an uncertain join requires a planned revision for that input. Verification reads each
trial independently.

The combined plan must insert exactly the retained spellings in order. In that planned
syntax tree each end must still be prose in the original receiver. A paragraph may start
or end inside the insertion. An enclosing command or body must contain the entire
insertion. This lets Undo remove the last spelling without cutting through a command
or moving into a new owner. Reserve each [history step](#undo-and-redo) before committing.
With no proof for a joint edit, dispatch the first paste alone. Check the rest at the
fresh caret in [queue order](EDITOR_APP.md#typing-and-undo).

In the session U+2029 ends a paragraph (`app/live_session_breaks.h`). Blank lines between
paragraphs collapse and trailing blanks before a break drop out. The planner inserts the text
over the selection with the formatting in effect, then splits it as Enter would at each
paragraph break, starting with the last. For example, pasting `A¶B` at `On| two` gives
`OnA⏎⏎B two`. Pasting it at `\strong{One|}` gives `\strong{OneA}⏎⏎\strong{B}`. Within a heading
or list item each paragraph becomes a heading or item. The plan commits in one Undo step.
A paragraph break alone acts as Enter.

A cell, the body of a command that `takes: inline` and the start of a caption take a line
break where a second paragraph cannot stand. A `\verbatim` keeps every line ending, blank
line and trailing blank. This holds even when the selection ends outside the listing.
New lines use the document's line ending, including those needed beside delimiters and
those made from breaks in the paragraph that joins the listing. Existing lines outside
the replacement keep their endings. Each new line that holds text takes the listing's
shared indentation. At a join the rest of the other paragraph follows the caret. Another
listing contributes only the indentation it shows.
A single U+2029 still acts as Enter, leaving the two paragraphs apart.

### Copied source

A copy carries the selection's source beside its plain text, so a paste in Litryn brings its
formats, formulas, pictures, notes, lists and tables back, and a paste anywhere else is the text
(`src/edit_fragment.h`, `app/live_session_paste.c`). In that text a paragraph ends with a line's end
and a line break within one is U+000B, which Word reads as its manual line break, so that a paste of
it alone brings both back as they were; a listing's lines end as in any text (`litryn_live_extract`,
`core/copied_source.ts`).

**What a copy carries** (`litryn_general_edit_copy`) stands alone as text of a story: the selected
bytes inside the headers of the wrappers and blocks the selection crosses or takes whole, closed and
opened as Enter closes and opens them. Within one heading, item, cell or block it is the text without
them; a block it takes nothing of is left out, a cell of a row it does not reach is written empty so
that the others keep their columns, and comments are left out. Where the plain text says all of it
(one paragraph of plain characters, part of a listing), the copy is its plain text alone.
An object alone has no plain text and copies its command. A multi-page copy carries its source
in full. The same admission checks cover the whole proposal at any length.

**A proposal.** The clipboard's source is some page's, so the session admits it or pastes the plain
text in its place: one edit and one Undo step either way, and the reply names the reason. In order,
source is refused that

| Reason | It |
| --- | --- |
| `damaged` | is not well-formed UTF-8, holds a NUL or a comment, or does not stand alone as text |
| `declaration` | holds what only the root declares (`\command`, `\style`, `\include`, `\paginate`) or only Source writes |
| `lua` | holds Lua, in a `\lua` or a value, or calls a command that runs Lua itself or through another |
| `file`, `address` | names a file the project does not hold, or an address that runs a script |
| `command` | calls a command the document does not declare |
| `target` | refers to an id that neither it nor the document has once pasted |
| `place` | cannot be placed, as with a display equation in a heading or formatting in literal text or maths |
| `problem` | would still have a problem here, such as an `\endnote` that no `\endnotes` collects. The reply includes its code. |

The first four are read from the source alone, before anything of the document. The last is found by a
trial: the document's declarations and one text holding the source inside the headers of its place are
lowered and evaluated with no Lua run, and any problem within the source refuses it. Nothing pasted
runs and no grant of trust changes ([SCRIPTING](SCRIPTING.md#trust)).

**Keeping what fits.** A heading, caption, table cell or inline receiver takes a single
paragraph. If a copy needs several, the session tries its paragraphs, list items and table
cells in reading order with `\newline` between them. The destination must be one paragraph
throughout. A selection that crosses cells or leaves a table cannot take that conversion.
The text keeps its inline formats, links and objects. A later list item keeps the displayed
marker only when the corresponding line of plain text includes one before the tab. The
marker is escaped as typed text. The session never invents a number. A blank paragraph
leaves an empty line. A listing keeps its displayed lines as escaped text.
When the lines cannot be matched or a block has no supported
representation there, the plain fallback explains why.

A trial that finds an unavailable style or named color can leave out the affected option
alone. A `\format` or `\color` that loses its only setting leaves its text and all formatting
inside it. A missing style can hide another inside it. Each pass removes the diagnosed
options together and must shorten the fragment. The result is a fresh proposal with all
the same checks, including names, targets, the destination and an evaluation without Lua.
Only a successful proposal can write. If none fits, the ordinary plain paste reports the
original refusal at the original bytes.

**Ids.** An id the document already has is left out of the pasted copy; one it has not stays. So an
element cut and pasted keeps its id and what refers to it, a copy never makes a second element of one
id, a reference pasted with it reaches the first, and no id is invented.

**Pasted back.** What was copied and then deleted, pasted at the caret that left with nothing done
since, is that deletion's inverse, a step of its own: the bytes stand as they did, the
[space](#the-space-beside-a-deletion) and the comments that went with it too (`put_back` in
`app/editor_session.c`). The [formats Cut left](#formats-an-edit-leaves) are already in those
bytes. The session keeps a hash of the newest copy to know it by. After choosing a format, another
edit, Undo or Redo, or at another caret, it goes in as any paste does.

**Where it goes** (`litryn_general_edit_paste_plan`). Text goes in at the caret, inside the wrappers
there and without those it repeats: `\strong{a}` pasted in `\strong{b}` is `\strong{ba}`. The first of
several paragraphs joins the text before the caret and the last goes on before the text after it,
each half keeping its own kind; blocks stand between them, a blank line apart, and a heading or a
block in an empty paragraph takes its place. Items pasted in an item, or over several, are items of
its list; over several items one paragraph's text or two join those at the ends, and what stands
between more parts the list. A list, quote or `\block` at the edge of the paste goes on, with all it
holds, in one of the same kind it meets. What is [chosen at the caret](#formats-at-a-caret) is
changed of all that is pasted. The caret stands after the last character pasted, or on the empty
paragraph after a block that ends it.

Witnesses: `test_copied_source.c` (copies, pastes, names, each allocation failed in turn),
`test_editor_session_paste.c` (what is copied in one document pasted in another, crafted source, the
bounds, replay), the matrix's `paste-over` and `paste-below` (`test_selection_matrix.c`) and
`tests/editor_copied_source_browser.mjs`.

## Whitespace and line breaks

[LANGUAGE](LANGUAGE.md#prose-and-formatting) states the language: blank lines separate paragraphs;
`\space`, `\space(kind)`, `\tab`, `\newline` and `\blankline`; ordinary spaces merging into them and
`()` ending a name (§12 "Tokens"); literal groups' whitespace
([Literal text](LANGUAGE.md#literal-text)); the blocks that end a paragraph (§12 "Paragraphs"); an
inline body ending before a blank line. This section owns the exact normalization, the projection
and how edits spell whitespace. Witnesses sit inside a `\story(...){...}`; `⏎` is a source line
ending.

### Normalization

A maximal run of ASCII spaces and tabs in prose is one ordinary U+0020; SoftWhitespace keeps a
continuation newline's spelling. In a semantic Paragraph ordinary contributions form maximal
sequences: one separator inside, nothing at the true start or end, collapsing across
Strong/Emphasis/Style but never through ExplicitSpace, escapes or opaque owners. Braces never trim
(`a \format{ b} c` is `a b c`, `a\format{}b` is `ab`). Comments contribute nothing but begin only at
a line's start, so the line ending before separates (`a⏎-- note⏎b` is `a b`); comment-only lines
make no Paragraph. Non-ASCII whitespace is outside the rule. Lone spaces stay inside LiteralBytes;
longer runs and lone tabs lower to HorizontalWhitespace with one origin.

| Source                                                 | Logical spaces |
| ------------------------------------------------------ | -------------: |
| `a b`, `a      b`, `a<TAB><SPACE><TAB>b`, `a\space()b` |              1 |
| `a\space b`, `a \space()b`, `a\space\space()b`         |              2 |
| `a \space b`                                           |              3 |

`\space` is exact unqualified core identity with no options or body (`\space(3)` is no count): one
ExplicitSpace U+0020 with its command origin, present content, neither measured nor non-breaking.
Malformed forms keep `SPACE` syntax and lower to InvalidContent; a kind other than thin, hair, em,
en or digit is problem 19. `a\space\space()b` shows `a  b`, source boundaries 1, 7, 15 mapping to
display 1, 2, 3.

### Content-side carets

Suppression walks the whole Paragraph (`Hello \strong{ world } tail` shows `Hello world tail`); the
first ordinary separator supplies the survivor's marks. For `   test` display 0 is source
3/BEFORE_NEXT; for `test   ` the end is 4/AFTER_PREVIOUS. Typing X gives `   Xtest` or `testX   `;
Space gives `   \space()test` (11) or `test\space   ` (10). Outward Backspace/Delete there cannot
consume hidden bytes. In `Hello   ⏎    world` the sequence [5,13) is display [5,6): BEFORE 5, AFTER
13, 6 to 12 misses; typing X gives `HelloX   ⏎    world` (6) or `Hello   ⏎    Xworld` (14), and
Backspace after it removes [5,13). A space supplied by two Texts has one stop on each side.
In `Hello⏎\strong{ world}` these are 5 and 15. Neither the newline's end at 6 nor the space's start
at 14 has a stop. A line break at 5 writes `Hello\newline\space\strong{world}`. At 15 it writes
`Hello\strong{\space\newline()world}`.

### Literal spaces

The encoder writes N typed spaces or tabs as one raw space and N−1 `\space`; against retained
ordinary whitespace, beside an explicit space or at a Paragraph edge all N are explicit (a space at
5 in `test1      test2` gives `test1\space      test2`, 11). What stands beside a Text is read
through formats (`\strong`, `\format`, `\link`…); what shows as a word does (`\verb`, `\ref`, a
note's mark, maths) counts as one, and beside any other command all N are explicit. A body other
than a format's (an `\item`'s, a `\quote`'s, a `\caption`'s, a `\cell`'s) has Paragraph edges of its
own, wherever it stands on its line. An insertion starting with visible content converts the first
of an immediately preceding run of canonical `\space` commands to a raw space (`test\space` + t
gives `test t`, `test\space\space` gives `test \space()t`, `test\strong{\space}` gives
`test\strong{ t}`), so a word typed key by key is written as one typed at once. It keeps explicit
spelling where no visible content of its Paragraph stands straight before the run and for
non-canonical or comment-bearing commands, and is not done for selection replacement. When a
key's deletion brings two ordinary separators together, the right one is re-spelled: deleting X
from `a X b` gives `a \space()b` (caret 2), from `a X` gives `a\space` (7), from `   X a` gives
`   \space()a` (3/BEFORE_NEXT); a selection's takes one of them
[along](#the-space-beside-a-deletion). Hidden formatting never counts as an intended space.

### Forced line breaks

`\newline` lowers to one `HardBreak` atom (U+000A, its command origin); adjacent breaks stay
separate, break-only content is populated, `\br` is an unknown name. Ordinary sequences touching a
break contribute nothing (`a\space\newline\space()b` shows `a ⏎ b`). In `a\newline()b` the origin is
[1,11) and display 1, 2 map to 1, 11. Same-Text formatting beside a break is its editing coverage:
in `a   \newline()   b` the sides are 1 and 17; between breaks it belongs to the earlier; true edge
formatting stays outside (`   \newline()   ` exposes 3 and 13); coverage never crosses owners.

A typed line break (an LF payload, as paste sends it) is `\newline`: `ab` at 1 gives
`a\newline()b`, 11/AFTER_PREVIOUS, and at 2 `ab\newline`. At either boundary of one visible
same-Text separator it survives on its side: in `a b`, [1,2) becomes `\newline\space()` (9) or
`\space\newline()` (17). Hidden
indentation is not materialized, nor the line break after a heading, `\block`, `\contents` or
`\endnotes`, nor a separator merged into a tab or `\space(kind)` (`a\space(thin) \newline()b`,
`a\newline \tab b`). Partial edits beside retained same-Text horizontal break formatting are
admitted after the planner proves coverage:

| Edit                                          | Result                         | POST_TEXT         |
| --------------------------------------------- | ------------------------------ | ----------------- |
| Delete a from `a   \newline()   b`            | `   \newline()   b`            | 3/BEFORE_NEXT     |
| Delete b from the same                        | `a   \newline()   `            | 14/AFTER_PREVIOUS |
| Delete X from `a\newline()   X   \newline()b` | `a\newline()      \newline()b` | 17/AFTER_PREVIOUS |

Retained physical-newline seams refuse here; [the general edit](#the-general-edit) removes X from
`a\newline⏎X⏎\newline()b` with one of its line endings, as a blank line would part the paragraph.
Cross-owner sequences and comment-bearing commands refuse. A composed empty hard line keeps
its box, its caret from the adjoining break.

### Empty paragraphs

`\blankline` is exact, unqualified and self-delimiting (`\blankline\blankline` is two); a
`CORE_BLANKLINE` invocation with no Content child, its malformed arguments, bodies and InlineFlow
placement diagnosed in place. Raw blank lines stay separators. Its one target is the command start,
never inside the spelling. Typing or pasting replaces the envelope. A space by itself is
`\space`. `litryn_general_stand_alone` writes the line endings the new paragraph needs,
preserving indentation. Beside ordinary text it needs a blank line on each side, so
`First. \blankline Last.` and `First.\blankline()Last.` both give `First.⏎⏎New⏎⏎Last.`
when the user types `New`. Beside a heading, a block, another marker or a page command one
line ending suffices. A bare table cell stays on one line. The first letter begins the
[typing run](EDITOR_APP.md#typing-and-undo). A gap has no Paragraph or Text, and there is no
caret between paragraphs. See [empty paragraphs and gaps](#empty-paragraphs-and-gaps).

### Comment lines in text

A paragraph's text may hold comment lines (`A⏎-- c⏎B` reads `A B`): its Text has a hole of
whitespace and whole comment lines, stops on both sides. No plan writes onto a comment's line or
takes its line ending:

- Typing and Enter work in each half; a marker Enter writes goes outside the comment lines
  (`A⏎-- c⏎⏎B` → `A⏎⏎\blankline⏎-- c⏎⏎B`); a join, and the deletion of just what stands between two
  paragraphs, keep each comment on its line, Backspace's caret at the text it stood before
  (`A⏎⏎-- c⏎⏎|B` → `A⏎-- c⏎|B`).
- A deletion, or typing, over a selection holds on to the comments in it, within a paragraph as over
  several: they stand below the text (`o[ne⏎-- c⏎t]wo` → `o|wo⏎-- c`, [comments
  kept](#comments-kept)).
- One beside what is deleted stays on its line, and the line the deletion leaves blank goes
  (`A⏎-- c⏎[B]` → `A⏎-- c`).
- So does the deletion of only the space its line endings read as, by a key too, and the words it
  parted join above it (`Ax[⏎-- c⏎]yB more` → `Ax|yB more⏎-- c`,
  `a\strong{b[⏎-- c⏎]c}d` → `a\strong{b|c}d⏎-- c`). Typing over that space writes between the
  joined words; Enter over it breaks after the comment lines (`Ax⏎-- c⏎yB more` →
  `Ax⏎-- c⏎⏎yB more`).
- Re-spelt whitespace goes on the text's line (`⏎-- c⏎\space()B`, `A\space⏎-- c⏎`,
  `litryn_live_beside_kept`), as does a typed break
  (`A⏎-- c⏎\newline\space()B`).
- A format over a range holding a comment line leaves the line as it is
  ([Formatting](#formatting)); one over only the space the comment stands in refuses.

### What composition receives

Composition consumes this projection unchanged
([TEXT_COMPOSITION](TEXT_COMPOSITION.md#itemization)). `\space(kind)` is a fixed-width space from
the font (U+2009, U+200A, U+2003, U+2002, U+2007) that never stretches or shrinks; breaking around
it follows Unicode, so a figure space never breaks. Justification suppresses a soft-wrap edge's
ordinary spaces by an advance adjustment, never an explicit `\space`, keeping bytes, provenance and
glyphs ([word-space justification](TEXT_COMPOSITION.md#word-space-justification)). Generated Content
uses the same collapse and edge suppression; its LF/CRLF/CR give soft or blank-line separation,
never HardBreak, and other C0 controls and DEL refuse
([SCRIPTING](SCRIPTING.md#generated-whitespace-and-paragraphs)). Returned Content joins its
receiving flow once; an empty call between spaces collapses to one, and setup or comment interiors
supply no blank lines ([SCRIPTING](SCRIPTING.md#frozen-source-assembly)). Consecutive
`\blankline` markers are distinct PERSISTENT_EMPTY paragraphs at one logical offset; accidental
empty paragraphs are discarded.

## Deletion

### From stops to source

Backspace and Delete arrive as the range from the caret's stop to its adjacent stop, or collapsed
where none stands in its text (a paragraph's edge, beside an object, an empty line). A key held, or
pressed before the page has caught up, arrives collapsed wherever it is; the session steps to that
stop itself (`key_range` in `app/live_session.c`), so it deletes what the key pressed once does.
Stops stand at grapheme boundaries, so a key's range covers whole default extended grapheme clusters
in logical order and never snaps. A range's deletion (`LITRYN_LIVE_EDIT_REPLACE_RANGE` with no
payload) is one operation with the keys, independent of direction. [The general
edit](#the-general-edit) plans it, punctuation it exposes shielded, and leaves the caret where what
is typed next has the formats of what was deleted: AFTER_PREVIOUS behind the text that stays before
it (`a[b]c` → `a|c`), BEFORE_NEXT at the text after it where that alone has them (`a\strong{[b]c}d`
→ `a\strong{|c}d`, `\strong{ko}[n]e` → `\strong{ko}|e`) or alone stays, and on the new marker
(POST_BLANKLINE) where neither does. Where a line wraps there without a break, in a hyphenated word
too, the caret stands at the next line's start, where what is typed appears ([keyboard
navigation](#keyboard-navigation)).

### Range deletion

A range may hold anything between its two ends, and each scope an end stands in goes on beyond it.
Two surviving sides become one Paragraph with their own paths (`x \underline{a[b}⏎⏎\emph{c]d} y` →
`x \underline{a}\emph{d} y`), inventing no separator or mark. A formula, code, a field, a note's
mark or an object in the line survives beside the range as text does (`\(a\)b⏎⏎c`, b through c, →
`\(a\)`), and so does an object standing free; where no text reaches the deletion's place the caret
takes the stop beside it. Exterior bytes are unchanged (`1X⏎⏎Y. item`, X through Y, → `1. item`). A
range from one Paragraph's end to another's start, holding only separators and empty lines, joins
the two, text typed over it going between them.

| Source, range                | Result       | Caret                  |
| ---------------------------- | ------------ | ---------------------- |
| `abcdef`, [2,4)              | `abef`       | 2/AFTER_PREVIOUS       |
| `abcdef`, [0,2)              | `cdef`       | 0/BEFORE_NEXT          |
| `a\space()\space()b`, [1,17) | `ab`         | 1/AFTER_PREVIOUS       |
| a story's `Hello world`      | nothing      | the story's empty line |
| one of several paragraphs    | `\blankline` | the marker             |

### The space beside a deletion

A deleted selection (Delete, Backspace, Cut) takes along at most one space: the one that parted what
was deleted from its neighbours and now parts nothing.

- With a space on both sides the one after goes; the one before where the one after is a line ending
  of the source, which stays, or where the one before would end a command's text.
- With a space on one side alone, that one goes where the other side is an edge: of a paragraph, an
  item, a cell, a caption or a note, or a `\newline`, a `\tab` or a `\space` of a fixed width. One
  before goes, too, where a closing mark or a note's mark follows, one after where an opening mark
  stands before.

| Selection                     | Leaves                   |
| ----------------------------- | ------------------------ |
| `one [two] three`             | `one three`              |
| `one [two]⏎three`             | `one⏎three`              |
| `one [two]`                   | `one`                    |
| `\underline{one [two]} three` | `\underline{one} three`  |
| `one [two], three`            | `one, three`             |
| `one ([two] three)`           | `one (three)`            |
| `Est-ce que [tu] ?`           | `Est-ce que ?`           |
| `»Ja«[, sagde hun] og gik`    | `»Ja« og gik`            |
| `one [two]'s three`           | `one 's three`           |

Closing marks are the closing brackets and `, . ; : ! ? …`, opening marks the opening brackets. A
quotation mark closes where a space, an edge or a closing mark follows it and opens where a space,
an edge or an opening mark stands before it, as languages set the same marks on either side.
Everything else counts as a word: a dash, `¿`, an object, a formula, a reference, a field, code
(`src/deleted_space.c`).

The rule parts the words of a text. Code shows exactly the characters it holds, so from a `\verb` or
`\verbatim` only what was selected goes. Spaces deleted alone take none. A space a `\tab` or a line
break hid counts once that is deleted, and goes with it, by a key too. Where the ends stay apart, in
two cells, each loses at most a space at its own edge. A space in whose source a comment's line
stands stays.

The selection is widened over that space before it is planned, as if it had been selected too
(`litryn_live_space_along` in `app/live_session_space.c`), so nothing the editor deletes leaves a
`\space` behind; Undo gives the bytes back with the selection as it was made. Typing, Enter and
Paste over a selection take none.

A key at a caret takes only what it deletes, never a space that showed, beside a formula, an object,
a reference and a note's mark too; a space that would no longer show is written `\space` ([literal
spaces](#literal-spaces), `litryn_live_beside_kept`). A `[[` of the text would be that command's
body: the space before the deleted one is written so instead, or, where there is none, the bracket
is escaped (`X [[two` gives `\space\[[two`).

`tests/deleted_spaces.txt` holds the cases of both and `tests/edited_texts.txt` those of whole
texts, what each command leaves of several blocks, items and cells, each undone and redone; the
selection matrix holds the rule against every construct's start, middle, end and edges.

### Clearing

Deleting all the text of a Paragraph among others writes one `\blankline` for it and the scopes it
empties, the spaces outside those kept (` \strong{Hello} \emph{world} ` → ` \blankline `, the caret
on the marker); a story's or a block's only text empties its braces ([empty
blocks](#empty-paragraphs-and-blocks)). Whatever still shows beside the deletion prevents clearing
(a key deleting X in `a X` keeps `a\space`).

### Inside fixed formatting

Validation runs over the whole Paragraph; wrapper boundaries are no grapheme boundaries. The two
source representatives of a transparent boundary reach the same grapheme
(`litryn_native_edit_beside`): Delete after `a` in `a\strong{bc}d` deletes `b`, the caret never
moving. A grapheme across owners is deleted as a range. A whole leaf beside other text goes with
its scopes kept (`a\strong{bc}`). Deleting all of a wrapper's text deletes the wrapper (`ad`) and
any scope it empties, the caret where it stood, in one transaction that Undo restores whole, for
every inline format (`\strong`, `\emph`, `\strike`, `\underline`, `\color`, `\format`, `\nobreak`, a
prose script), so editing leaves no empty one (LANGUAGE warns of one written by hand, 4600); typing
over it keeps the wrapper (`a\strong{x}d`, a space as `a\strong{ }d`, `\strong{\space}` at a
paragraph's start). A `\link` behaves alike, deleted with its target (`a\link(intro){bc}d` →
`ad`). The spaces beside it go or stay as beside [any deletion](#the-space-beside-a-deletion), and a
wrapper left holding only spaces that no longer show goes with its last word: a key that deletes the
only word of `a \strong{ X}b` leaves `a b` (`litryn_live_blank_along`).

The wrappers it takes away stay [with the caret](#formats-an-edit-leaves) for what is typed next.

### Joins

Backspace at a paragraph's first stop or Delete at its last joins it to the paragraph beside it in
the source (`litryn_live_join` in `app/live_session_joins.c`), as Word joins two paragraphs: the
earlier one keeps its kind and style, and the [general edit](#the-general-edit) writes the two as
over a selection from the one's end to the other's start. What stands between them goes, the closers
of blocks written on lines of their own with it (`\heading{⏎  one⏎}⏎⏎\heading{⏎  two⏎}` →
`\heading{⏎  onetwo⏎}`), but for comments ([kept](#comment-lines-in-text)), [what takes no
room](#objects-standing-free) and one space. A scope of either paragraph closing before the left
one's end or opening after the right one's start, as a `\quote` written in the same source paragraph
with no blank line between, is not at the seam: the join leaves it as it is.

The space is the one Enter leaves beside a caret, so that a join just after Enter gives back the
bytes before it exactly (`corner. ⏎⏎Yet` → `corner. Yet`). One rule says which that is, in text of
every kind (`litryn_general_edit_seam`), the first of these there is:

1. the spaces and tabs that end the first text, or stand behind the formats that end it (`a ⏎⏎ b` →
   `a b`, `a  ⏎⏎b` → `a  b`, `\emph{a} ⏎⏎b` → `\emph{a} b`);
2. a line ending past the blank line, a space written as one, with the indentation after it
   (`for⏎⏎⏎each` → `for⏎each`, as Enter writes `for⏎⏎⏎each` in `for⏎each`);
3. the spaces and tabs the second begins with, past the indentation its line has as the first's
   (`a⏎⏎ b` → `a b`, `  on⏎⏎  e` → `  one`), which has none on the line of its `\block`'s,
   `\quote`'s or note's opener, and behind a list as the list's (`  \list{…\item{one}…}⏎⏎   two` →
   `\item{one two}`). In an item or a cell whose text begins on its opener's line they only set the
   second's line in, and go (`\item{one⏎⏎    two}` → `\item{onetwo}`).

With none, nothing is added (`Hel⏎⏎lo` → `Hello`). Text that joins displayed maths goes on below
its line, as far in as it stood (`\equation{x}⏎|⏎two` → `\equation{x}⏎|two`). A scope holding only
spaces (`\nobreak{ }`), delimiters, explicit spaces and breaks stay. Wrappers of one kind (prose
scripts too) closing the earlier and opening the later paragraph join outermost first
(`\strong{A}⏎⏎\strong{B}` → `\strong{AB}`, `\strong{a }⏎⏎\strong{b}` → `\strong{a b}`), spans and
code while their headers are the same bytes, code in the plainer of their delimiters that holds it,
in braces where a break can have made both groups (`\verb[[a {]]⏎⏎\verb[[} b]]` → `\verb{a {} b}`;
`litryn_general_codes_joined`); other kinds, headers and links stay apart, and so do two with a
space of their own between (`\emph{a}⏎⏎ \emph{b}` → `\emph{a} \emph{b}`). `1⏎⏎. item` joins to
`1. item`. The caret stays at the text it stood beside: Backspace's after the kept spaces
(`corner. |Yet`), Delete's before them (`corner.| Yet`), as Word keeps it. Before a `\newline` or a
call on lines of its own the kept spaces show nothing, and both are before them.

Where a block parts the two, the joined paragraph is the earlier one's: the later one's block opens
again before the paragraphs it keeps, else goes with its header, and what the source goes on with
stays a paragraph of its own (`a⏎\quote{b⏎⏎c}` → `ab⏎⏎\quote{c}`, `a⏎\quote{b}⏎c` → `ab⏎⏎c`,
`\quote{a}⏎b` → `\quote{ab}`). An empty paragraph between the two [goes
alone](#empty-paragraphs-and-blocks), and so does a
[`\break`](LANGUAGE.md#space-newline-tab-nobreak-blankline-break), with its options, the paragraphs
staying apart, as Word removes a page break: one event removes one, one Undo step.

### Forced breaks

A `\newline` is one line feed of the text shown. Deleting it in `a\newline()b` removes [1,11),
returns 1/AFTER_PREVIOUS and gives `ab`, joining lines, never Paragraphs; where it was all that its
paragraph showed, an empty one stays (POST_BLANKLINE).

### Unicode boundaries

Segmentation lives in the optional editing library; the core has none. `litryn_editing` links one
pinned utf8proc 2.12.0 (Unicode 18.0.0, UAX #29 revision 49, `dependencies/utf8proc/`) privately;
no platform text API, locale or normalization participates. GB9c follows that revision: the
Balinese, Bengali and Zanabazar witnesses at `GraphemeBreakTest.txt` lines 871, 875 and 879 are one
cluster each, deleted whole. Typesetting uses the same pin and never calls editing; an upgrade moves
both together ([TYPESETTING](TYPESETTING.md)). Shaping clusters are not grapheme clusters.

Stops stand at the boundaries of the text the page shows ([stops](#stops)), so a key and a selection
take whole graphemes, over the edges of texts and formats too, and an edit reads where the text it
leaves has boundaries at its seams ([displayed seams](#displayed-seams)).

The spaces of a run read as one U+0020, and a cluster may hold an escape or a space followed by
combining marks. A grapheme shaped as several clusters, or lying across texts (`a\emph{́}`), keeps a
cell per cluster and text, joined (`litryn_native_edit_cell.joined_before`) with no stop inside,
each stop's source in its own text; Backspace or Delete beside it takes it whole, with a span it
empties. A joiner opening a paragraph and a line or paragraph separator are graphemes of their own;
letters a face draws as one glyph (a ligature) each keep their stops
([OUTPUT](OUTPUT.md#clusters-and-graphemes)); a grapheme not only of texts (a `\verb`'s, a generated
reference's) has no joining cell: a key beside a `\verb` takes one scalar of its payload, and the
grapheme whole when it spans the text and the payload (the general edit's), a payload left empty
going with its command.

#### Displayed seams

A native edit that writes text at a caret or over a range, or joins text across a paragraph break,
reads its seams in the evaluated text it shows (`litryn_text_seam` in `src/text_seam.c`, called by
the live session before commit): the kept text of the first paragraph before it (none at a caret,
which stands at a boundary), the typed text and the kept text after stream through one grapheme
context. The stream begins at the last scalar before the edit that is no extender, joiner or
regional indicator, as what stands before such a one decides no boundary after it, and ends at the
first boundary after the edit, so no paragraph is read further than that. Every scalar joins as
written, as Word joins it; a typed tab streams as a space. Where the seam is no boundary (a
combining mark, ZWJ continuation, Hangul jamo continuation or regional-indicator pair after it), the
kept bytes continuing the grapheme are mapped through the edit and the caret lands after them, at
the grapheme's end, as a caret stands only at boundaries; bytes not written byte for byte leave the
planned caret. Root text, a `\block`'s body and an inline scope read it the same way.

#### Conformance and evidence

The official `GraphemeBreakTest` data (853 vectors, 3061 boundary positions, 661 non-breaks, the
manifest, runtime and native and Wasm probes agreeing), allocation traps and negative controls run
on GCC, Clang, sanitizer and wasm32 builds ([the Unicode README](../tests/unicode/README.md)). Tests
cover multilingual, combining, ZWJ, Indic and emoji clusters, escapes and SoftWhitespace, invalid
UTF-8, fragmented and compacted source, exact patches and carets, direction symmetry, edge no-ops,
refusal matrices, stale associations, detached lifetime, allocation sweeps and equality of every
session commit with a cold session (`litryn.session_text_edits`).
