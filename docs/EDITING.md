# Editing

Editing turns a visual or source intention into one exact, owned transaction on the authored
source bytes. This document owns the source store and its transitions, the private planners' edit
contract, the editing profiles, forwarded and native edit authority, whitespace and line-break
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
- Full lexing, parsing, lowering and profile construction, and a cold session compile after each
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
U+FFFD on the page, problem 3380 marking it ([LANGUAGE](LANGUAGE.md) "Problems and their
stand-ins"), one caret stop that Backspace or Delete takes whole. Source draws each malformed run,
each NUL and each run of other controls as a box of its bytes in hexadecimal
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

A story with no Content has one transient caret line and no marker; typing there inserts between its
braces through the gap planner, [on a line of its own](#written-source). A paginate or story holding
only directly written free anchors and whitespace keeps that first writing line. The one insertion
position follows the last anchor, before trailing whitespace. The planner checks each complete
anchored command, in a line with others or on its own (`litryn_authored_free_run`), its explicit
`anchor: free` and every intervening byte. Comments, indirect calls and generated objects give no
such authority. The anchor takes no blank hit region over the writing line. Deleting a story's last
`\blankline` or last text, leaving only whitespace, empties its braces (comments keep the marker).
The caret line is no Paragraph: what is set there is written round what will be typed
([settings before any text](#settings-before-any-text)). A `\document` declaration is
protected non-rendering source; a document with no story has no editable target, and no clearing
removes metadata.

## The edit contract

### Planners and admission

The private planners cover literal input, Backspace and Delete at a caret or over a range,
formatting ranges, paragraph styles, joins and blank-marker and gap correction; Enter is [the
general edit's](#enter) alone. The editor session plans each through its scoped Content entry points
and the range, flow, container and anchored planners: the one product route. Ordinary story text has
DIRECT_STORY authority, supplied Content FORWARD_INPUT ([below](#forwarded-editing)). Planners own
no clipboard, history, IME or shaping; each command proves its own interior domain, and arbitrary
owner mutation is refused.

A limit or allocation error leaves all caller outputs untouched.

An intention names the exact source object, SourceId, revision, syntax/authored result and current
publication; handles and stops are snapshot-local. Payload pointer/length consistency is checked
before decoding (NULL with nonzero length is INVALID_ARGUMENT); NULL/zero is an empty payload,
refused as literal input. Outcomes are a prepared change, an approved no-op or an unsupported
capability (`litryn_authored_edit_capability`: UNSUPPORTED_TARGET, UNSUPPORTED_BODY,
UNSUPPORTED_SELECTION, UNSUPPORTED_REPLACEMENT, UNSUPPORTED_MALFORMED_TEXT,
UNSUPPORTED_STRUCTURED_BOUNDARY, UNSUPPORTED_EMPTY_BLOCK, UNSUPPORTED_PARAGRAPH,
UNSUPPORTED_EMPTY_SIDE, UNSUPPORTED_BOUNDARY_TRIVIA, UNSUPPORTED_SHARED_FORMAT, UNSUPPORTED_PROFILE,
UNSUPPORTED_CREATION_BOUNDARY, UNSUPPORTED_PROBLEM); invalid or stale associations and operational
failures are errors. An edit the planners refuse, or whose form they cannot read, is [the general
edit's](#the-general-edit): a refusal of structure, spacing, an emptied side or what a selection
spans is a missing edit, not a rule. The session names what remains to the person, located at the
bytes it would have changed: `profile` (PROFILE), `source` (MALFORMED_TEXT, REPLACEMENT),
`cell-boundary` for a range from a table's cell to text outside the table, `caption` for Enter that
would put a paragraph between a caption and its picture or table, and `problem` (PROBLEM) for an
edit beside a paragraph holding a problem, such as a command left open, which only Source mends, or
one that would make another in a document that holds some. A form the general edit does not rewrite,
or its check refusing in a document that holds none, is unnamed: an internal error, a fault. The
edit sweep (`litryn.edit_sweep.*`) counts one as a missing edit, and fails on any key a paragraph's
caret or text refuses with no name.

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
replacement collapses to its caret. The shared finalizer checks revision, length, every edit's
pointer, bounds, order, disjointness and arithmetic, footprint bounds and endpoint roles (a
zero-byte Text caret needs matching affinities; before-block and empty-marker roles BEFORE_NEXT,
after-block AFTER_PREVIOUS); planners separately prove SourceId, publication and admission.
Per-edit no-op filtering compares exact spans in constant state, never recognising global
cancellation. The finalizer takes edits in strictly increasing order; the format planner sorts its
own in place in O(E log E) (`format_edits_order`), equal positions keeping every record for the
conflict checks. The caret comes from the actual spelling, shields and headers included; hosts
never subtract guessed lengths or try the other affinity. A private raw-batch seam tests
finalization alone and is no command entry.

### Literal input

Input is displayed text, never markup: typing `\format{hello}` inserts escaped source. Only `\`,
`{`, `}` and, directly in a row's body, `|` are escaped; hyphens are written as typed, and a `--`
an edit leaves at a line's start with a space, a tab, a line ending or nothing after it, where it
would open a comment, is written `\--`. A hyphen that an edit puts or brings right after a soft
hyphen stands in its place, since `\--` is two hyphens (`ko\-ne` with one typed is `ko-ne`), and
one of a `\--` that an edit parts from the other is a plain one (`litryn_general_edit_hyphens`,
over what every planner writes). Other punctuation, at a line's start too (`=`, `-`, `1.`, `//`),
stays as typed. A name character typed after a bare atom gets `()` at that seam; commands may begin
intraword (`pre\format(font-weight: 700){fix}es`). No edit makes a comment of text or text of a
comment. Spellings are never normalized on load, save or unrelated edits. Malformed UTF-8, CR, NUL
and controls refuse; a tab is one intended space; LF becomes `\newline`, U+2029 a paragraph break
([pasted text](#pasted-text)); spaces follow the [literal encoder](#literal-spaces). An atom the
editor writes (`\newline`, `\blankline`, `\space`, `\tab`) is bare, its name ended by `()` only
where what follows would continue it (a letter, a digit, or a hyphen, which a letter typed after it
would join), make it qualified (a dot with a letter after it) or attach to it (`(`, `{`, `[`),
never before a body. A sentence's dot keeps it bare (`\tab.`); a letter later typed, pasted or
brought by a deletion right after that dot ends the name before the dot in the same edit
(`\tab().x`): one rule, `litryn_edit_name_needs_end`, with the terminator one constant
(`LITRYN_EDIT_NAME_END`), which every planner, the general planner and the Source commands'
`atomSource` (`\tab`, an empty paragraph's `\blankline`) apply to what they write, reading what
follows through the rest of the edit. Typing or pasting over a selection what it already shows (a
space over `\space` or a run of spaces) keeps bytes, revision and publication, and the caret goes
after it, as it does after a paragraph break that Enter is pressed over. Only necessary bytes
change; newly exposed punctuation may need a shield or wider footprint, and line endings, BOM and
stored bytes are never repaired.

Retained command boundaries are checked against the whole proposed batch by CST atom identity and
the parser's attachment rules: unwrapping `a\space\strong{word}` gives `a\space()word`, and
`a\newline\strong{word}` keeps its break. A shield goes only at a retained atom's end; attaching a
body or literal group, or losing argument-list comments, refuses. An exposed `{` or literal opener
at a command's end refuses as UNSUPPORTED_STRUCTURED_BOUNDARY unless a source-preserving route
proves it; `{}` is always its command's one body, so a later `{` is a bare group (`BARE_GROUP`):
Strong ON for `A` in `A[[B]]` refuses, in `A [[B]]` gives `\strong{A} [[B]]`. A generated
`\space` suffix, shields included, must not attach a surviving Content sibling or literal group:
in `a {b}` a space at 2/AFTER_PREVIOUS or 1/BEFORE_NEXT refuses. Spaces, tabs and one
physical line ending still allow a brace to attach. A gap before a literal opener, a blank
line or a comment prevents attachment. Deleting X from `a X {b}` refuses, from `a X{b}`
gives `a {b}`. Text, formatting commands, escaped braces, opaque owners and EOF are safe.

### Written source

What the editor writes reads as a person would write it, and the bytes already there are never
reformatted. One writer owns the form (`src/source_form.h`): the file's own line ending (its first
line's), the indentation of the place written at, and two spaces more for what a construct holds on
lines of its own.

The first text of an empty body, typed or pasted, stands on a line of its own where the body is a
`\paginate`'s or is written over several lines, the closing brace on the next line:
`\paginate(text){}` and `\paginate(text){⏎⏎}` both give `\paginate(text){⏎Typed⏎}`, and Enter and
more text `\paginate(text){⏎Typed⏎⏎Next⏎}`. It goes to the end of the first line there that holds
nothing, so none is added where one waits (`litryn_general_edit_vacant`, `litryn_live_first_text`).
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
indentation. An item made deeper goes into a `\list` that ends the item before it, on lines two
spaces deeper than that item, and brought back up leaves the bytes before (`list_level.ts`). Where an
item leaves its list and others follow, the list closes before it and opens again after it with the
spaces it is written with inside its braces, so both parts stand as the whole did.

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

A length is written in the unit its call uses, and a drag or a key gives a whole step of it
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
that writes inside it or takes a delimiter of it opens it (`litryn_live_rounds_make`). A change that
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
  underline alone `\underline`, and so is the one that stays when the others go. Strong, Emphasis,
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
| an inline object, `\newline` | carried | carried |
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
whole or passed by.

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

The publication has not the typed words yet, so the paragraphs round the caret are read again as a
private text with them in it, never the document. What a deletion just took away
([below](#inside-fixed-formatting)) stands round the text before the formats chosen are changed of
it. A format never keeps text from being typed: where the text there cannot take it (part of a
`\verbatim`; a comment or a `\link` in the way; a letter's mark, which is that letter's) it goes in
without.

The caret's reading says beforehand what text typed there will show, or why a format chosen cannot
be written (EDITOR_APP "Formats at a caret"). It types a letter without committing it; the commands
that letter would stand in and the source has not are evaluated alone (`litryn_source_trial_show`),
and the rest is read from the publication. `litryn.editor_session.formats.*` holds text typed with
formats, and its reading before, to the same text typed plain, selected and changed, in the texts of
`tests/selected_formats.txt` and in random ones; the matrix (`test_selection_matrix.c`) types with
two chosen at every caret of each construct.

### Paragraph kinds

Heading 1 to 6, List, Numbered list and Quote act on every paragraph [the selection
takes](#properties-over-a-selection), a caret's paragraph alone, on the page or in Source
(`litryn_live_paragraph_kind_apply` in `live_session_format.c`, op 119 `paragraph_kind`); a Source
caret on a construct's header reaches its body's first paragraph (`litryn_authored_header_body`).
Each paragraph is proved as the selection's formats are, and its bytes stay exact, formatting,
comments and line breaks included; all of the changes commit together, one transaction and one Undo
step, and the selection stays on its words. A heading wraps each paragraph in its own `\heading{…}`,
level 1 unwritten, `level: N` otherwise (`level:N` in compact source); a heading already changes
only its `level:` and one already that level is left. A paragraph in a `\block` takes its heading
inside the block, which passes it its properties, and one that is all an item or a cell holds inside
that, so the item keeps its marker and the heading stands in the outline and the contents. A bare
cell gets its `\cell` for it: `\row{A | B}` gives `\row{A | \cell{\heading{B}}}`.

What a paragraph command writes round a paragraph, a kind, a style or a setting, opens and closes
where the paragraph begins and ends on the page (`litryn_general_edit_paragraph`): at a blank line,
at the body that holds it, at a cell's `|`, and at a block beside it with no blank line between,
under a heading or above a table (LANGUAGE "Blocks inside a paragraph"). The inline commands its
text starts or ends in stand inside, comments and objects that take no room before its text outside.
An object in the line alone is a paragraph, and a heading or a `\block` is one by itself; where a
list or a quote is written round one and another paragraph goes on right up to it, its text or a
table among its lines, a blank line keeps the two apart, since a paragraph goes on after a `\list`
or a `\quote`. A header's or a footer's text holds no blocks, and such a command refuses there.
What stands right beside a change reads as it did (`litryn_general_edit_lines`): a comment keeps the
line it stands on, and text that comes to start one with two hyphens and a space is written `\--`.

What a declared command that returns inline text is given, and what it writes, is a part of the line
its call stands in (`litryn_live_words_round`, `litryn_live_call_in_line`). A paragraph command on
text in such a call, or on a paragraph the call starts or ends, changes the scope round the call or
is written round it: `\heading{\term{Two}}` centred is `\heading(align: center){\term{Two}}`, and
`\stamp Two.` is `\block(align: center){\stamp Two.}`. A command that is given more paragraphs than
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
already, itself or in a heading, a quote or a `\block` of the item's, and the items from the first
of them to the last then [leave their list](#an-item-leaves-its-list). A cell's paragraphs become a
list in the cell. Line endings follow the source's, and a closer after a comment goes on a line of
its own.

A quote is written round all of the paragraphs, what lies between them kept, in as few `\quote{…}`
as hold them, each in one body (`kind_quotes`): a list goes in whole where all of its items are
selected and it has more than one, and an item's own text, or a cell's, takes its quote inside.
Quote is a switch as the lists are. Where only some of the paragraphs stand in a quote, the first
press quotes the others and the next takes every quote away; it is ON where each stands in one, by
itself or through its lists, headings and `\block`s, and the innermost round each then goes, its
options with it (`kind_unwrapped`). What stood in it stays as it was written, its lines out as far
as the quote stood in, with a blank line between it and what it would be one paragraph with.

Paragraphs made into a list right beside one of the same kind, only spaces and line endings
between, become items of it under its header, and one between two such lists of the same header
joins them, as in Word (`kind_list_beside`).

A list is written round paragraphs of one flow: one that is all the body of a command that returns
blocks holds counts, with others selected beside its call, as the call (`kind_flows`). A `\verbatim`
is held whole by an item or a quote.

A paragraph that cannot take the kind is passed over and the others take it, a list closing before
it and opening again after it: a caption's, for a heading a `\verbatim` or an `\equation`, for a
list one in a turned cell (LANGUAGE "Turned cells", 3155), and for each kind one that starts or ends
in text written by a command that keeps its words. The command refuses only where no paragraph can
(UNSUPPORTED_STRUCTURED_BOUNDARY, UNSUPPORTED_PROFILE, UNSUPPORTED_SELECTION), or where the result
would not parse as cleanly as the source (a heading inside a `\emph` across paragraphs), nothing
written. A caret in an empty paragraph makes it an [empty one](#empty-blocks), the caret in it
([settings before any text](#settings-before-any-text)); so does Source's on a blank line, which is
no paragraph yet (`emptyKind` in `vocabulary_source.ts`).

Which kinds every paragraph selected has already, which one of them at least can be made, and the
problem a list would be where none can be one, the reading of the selection says before any change
(`litryn_live_paragraph_kinds_get`, op 57), by the functions the change itself plans with.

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
`none` and `0` are written as values that stand over the style's. A paragraph that cannot take the
change is passed over, and it refuses only where none can: a `\verbatim` takes a text property and
a style among its options, a paragraph field through its style alone (LANGUAGE "\verb, \verbatim").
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

### Ranges

`LITRYN_LIVE_EDIT_REPLACE_RANGE` replaces a range with a literal payload; with none it is the
range's [deletion](#range-deletion). Its ends are stops at grapheme boundaries, certified across
Text owners over whole Paragraph projections, every seam checked in the displayed text
([displayed seams](#displayed-seams)), so no combining mark alone is replaced. In one Paragraph the
first selected content's scope path supplies the marks, whatever the direction; the start path
closes after the payload and only the suffix path reopens; a span or link on an edge's path
reopens with its header copied once (`splice_headers`). Across Paragraphs, splice facts
(`document_splice_facts`) derive edge paths and envelopes once and one batch removes edge content,
middle Paragraphs and markers, leaving one populated Paragraph streamed as kept prefix, payload and
kept suffix in one state. The caret lands after the payload, AFTER_PREVIOUS. Comments (but a
comment line held whole), configured, malformed, opaque and recovery content, Style, structural
endpoints and block structure refuse, keeping the range and direction. Trusted plain-text paste
uses this route.

### The general edit

Enter, a typed edit over a selection that the planners refuse (Delete, Backspace, Cut, typing and
Paste over it), and typing at a caret they refuse, are planned by `edit_general`
(`litryn_general_edit_plan`) from the selection's source range and the syntax tree. Its ends' scope
paths (commands and wrappers whose bodies hold them) share a common prefix; below it each side has
blocks (a heading, `\block`, `\quote`, list, item, note, figure) and then inline scopes (wrappers,
`\format`, `\color`, `\link`, `\verb`):

- Replacing (Delete, Backspace, typing): the selection's bytes give way to the typed text, encoded
  as typing encodes it, then the start's inline closers and the end's inline headers, so the kept
  end's formatting opens again; a wrapper or `\verb` the selection empties goes with its header
  (Backspace or Delete emptying a `\verb`'s payload takes the command whole). The start's blocks
  close after the joined paragraph's end instead, which keeps the earlier paragraph's kind and style
  (Word): `\heading{The fi[sh}⏎⏎The ma]rket opens.` → `\heading{The firket opens.}`. A block of the
  end's that keeps text after the paragraph opens again before it with its header; one keeping
  nothing goes. Two items of one list, or two headings, are one, which goes on with what the second
  holds besides. Every comment [stays](#comments-kept). Spacing at the edges stays, but for the one
  space that is [in the selection already](#the-space-beside-a-deletion). A line left blank goes
  where its paragraph goes on after it, so no blank line parts the text, and beside a comment's
  line; the caret stands at the text, past the comments beside it and before an object or a formula
  that begins it. All the text of a story, heading, `\block`, quote, item, caption, note or cell
  deleted leaves its braces empty, the caret in them ([empty blocks](#empty-blocks)); all of a
  paragraph's among others, or beside an object [standing free](#objects-standing-free), leaves
  `\blankline`, the caret on it, also straight after a heading or an object with no blank line
  between (`empty_line_left` in `app/live_session.c`), but with a break beside it selected too, the
  line ending before a heading, a table or displayed maths among them, the paragraph goes whole
  (`one⏎⏎[two⏎⏎]three` → `one⏎⏎three`). A `\verbatim` left with no text goes: `\blankline` stands in
  its place where it was its paragraph's only text; one that keeps some keeps the line its brace
  closes on, below an empty line it is left to end with. An empty line the selection ends at goes
  with the break before it, as the next paragraph's start joins (`al[pha⏎⏎]\blankline⏎⏎Last` →
  `al⏎⏎Last`), one it starts at with what follows (`[\blankline⏎⏎La]st` → `st`); with no text left
  either way, `\blankline` stays.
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
and no text or comment has become the other. Otherwise nothing changes, and the edit is refused as
`problem` where the document holds problems already; elsewhere it is an internal error.

Literal text joins as text. A `\verbatim` block's text a join brings into an ordinary paragraph is
written as typing writes it (escaped, its line endings `\newline`, its tabs `\tab`); prose in a
[literal group](#prose-in-a-literal-group) is written in braces and joins as any. A `\verbatim`
block takes literal text alone: a paragraph joining it whose text is words, escapes, spaces, line
breaks, tabs and `\verb` comes in as its displayed characters, and one holding anything else
(formatting, a field, a comment) is not joined, the two staying apart as Enter leaves them, the
selection deleted and the typed text at the first's end. Typed text a literal body cannot hold (a
brace in a brace-literal body, `]` in a literal group) is not rewritten; maths takes no text. A
`\verb` holds any: where its delimiters would not read back the text an edit leaves in it, it is
written as a literal group that does (`\verb{a {b} c}` cut after its `{` gives `\verb[[a {]]`;
`literal_respelled` in `src/edit_general_write.c`). A line ending typed in one is a space, written
twice where the closer after it would take it; at the end of its text, where it shows nothing, the
caret stays before it. A range from a table's cell or caption to text outside that table clears the
cells it holds as between two cells and deletes the text and blocks between as a range of their
own, without joining a paragraph to the table, one after it keeping its own blocks: what is typed
goes where the range starts, into its cell or its paragraph, and Enter there is a line break in a
cell and a paragraph break outside one.

Backspace at a text's start after displayed maths or an object standing apart on lines of its own, a
line ending between, or Delete at a text's end before one, also past [objects that take no
room](#objects-standing-free), selects it first and changes nothing
(`litryn_general_edit_call_apart`). The page shows a text selection where it can. A painted figure
without a caption and the direct calls `\contents` and `\endnotes` are chosen as objects. Their
first key returns the exact source range without a page target. The editor chooses the unique object
at that range in the same publication, then sends `text_object_delete` with that publication and the
taking flag for a second deletion. A caption remains editable text. Generated entries grant no right
to change the call, the headings they name or the note bodies. Choosing a collector never selects
the notes themselves. Backspace or Delete next takes what that key chose: the call with the spacing
between it and the caret's text, or an object that takes no room before that; the text moves up to
its place (`Two.⏎⏎\equation(e){x}` → `Two.`), one Undo step, the caret where the key was pressed.
This memory lasts one key: the page sends that deletion as taking the selection
(`litryn_live_key_options`, bit 16 of the visual edit's action word) only while the selection is
still the one shown, so any other key, a press, a selection moved or a new publication ends it. The
session checks the exact target and the proven source range again and includes the choice in the
replay receipt. A later deletion of the selection, like deleting all of a paragraph's text, leaves
its paragraph empty (`\equation(e){x}⏎⏎Two.` → `\blankline⏎⏎Two.`), as a drag over the call and
Delete do; a range ending at displayed maths' end stop, past the line ending that ends its line,
ends at the maths. An empty paragraph's marker beside the call still goes by itself. Backspace at a
text's start after another call standing apart from it with only spacing between (a call with no
painted object or selectable text, a generated block; a field is text, and joins), or Delete at a
text's end before one, takes that call whole with the spacing after it, the text moving up to its
place (`litryn_general_edit_lone_call`). A call holding text of its own (a spread or a page written
in the text, a figure with its caption, a table) is never taken so. Otherwise Backspace or Delete at
a caret the planners refuse reaches the nearest stop before (after) it in its story's reading order
whose range holds source, and deletes that range as a selection: an object, field or note's mark
beside the caret goes whole, and a paragraph's edge joins through the general edit. At its story's
first (last) place, at a table cell's edge (but for a `\newline` its caption begins with, which
goes), or where the join would reach across a call that is a thing of its own (a figure, a table, a
spread, a block, an object anchored off its line, but for [one that takes no
room](#objects-standing-free); not a text atom, an inline scope, a `\verb`, a field or a note's
mark), through a figure's, a table's or a spread's edge (a paragraph after a figure into its
caption), or would take text besides the character beside the caret (words after a brace left open),
the key does nothing, as in Word (`litryn_general_edit_held_call`).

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
it reaches goes, from the range's start to its end, and its caption's, while every `\table`,
`\row`, `\cell` and `\caption` header and closer, every `|`, and the spacing and comments between
cells stay; a wrapper whose text the range holds whole goes with it. A bare cell left with no text
is written `\cell{}`, which keeps a caret. Typed text goes into the first cell, where the range
starts, written as that place takes it: a `|` in a bare cell escaped, a space that ends the cell
`\space`, and in code as it is, the code's delimiters written again where it holds them
(`cells_typed`). Enter writes a line break there, `\newline`, in code a line ending. The check
covers the whole table.

### Enter

Enter, at a caret and over a selection, is [the general edit's](#the-general-edit) (`plan_break`);
Backspace or Delete at a paragraph's edge is planned by
`litryn_authored_content_structure_plan_create` (DELETE_BACKWARD, DELETE_FORWARD) under the supplied
scope ([joins](#joins)). A paragraph break is two of the session's line endings (LF by default,
immutable; the session takes the document's first), or one beside a line ending that ends a block's
or a comment's line; existing bytes are untouched. An edit that brings a lone CR against a lone LF
makes one CRLF of them in the session; a file Save writes without the session keeps them two line
endings, as Source shows them.

In the body of a command declared `takes: inline`, as in a table cell, Enter writes `\newline`:
that body holds no paragraphs, and a blank line in it would not lay out
(`litryn_authored_command_body`, `litryn_live_inline_body`). In a `\verb` there it is a line ending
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
exactly what each Enter wrote ([marker correction](#marker-correction)), and Backspace or Delete on
a marker in a block's body is planned in that body when the story's Content cannot (another marker
or the body's edge beside it).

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
paragraph into another, and beside an object or a `\verb` (`litryn_live_beside_kept`). A half left
with no text is an empty paragraph, `\blankline`, in the block that keeps more on that side, so a
whole paragraph selected gives two markers, the caret on the second (POST_BLANKLINE); otherwise the
caret is the rest's start. A heading, a list or a quote that keeps nothing goes with the text. A
block opened again is written as it was, on lines of its own where it stood on such, and one that
keeps its end keeps the line its closer stands on. Comments the selection held
[stay](#comments-kept) with the first half.

Enter with Ctrl, Alt or Cmd is no paragraph intention.
Shift+Enter is none either: it is a typed line break, which the literal planner writes
`\newline` at the caret or over the selection, `\newline` only where what follows would continue
or attach to the name (LANGUAGE "Tokens").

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

Backspace and Delete at a caret follow Word (`litryn_authored_container_join_plan`). Backspace at
the start of an item, or in an empty one, [takes it out of its list](#an-item-leaves-its-list). A
second Backspace joins the paragraph to the list's last item, a list with the same header right
after it joining this one, so Enter then Backspace twice gives the bytes back. Delete at an item's
end joins the next item, with the line endings the braces between them stand on, or the paragraph
after the list; Delete on an empty item takes it, and at a list's end an empty paragraph after the
list goes. An empty paragraph that begins an item holding more text is that item's start
(`litryn_general_edit_vacant_item`): Backspace on it, or Delete at the end of the item before, joins
the two without it (`\item{A|⏎⏎\list{…}}` → Enter → `\item{A}⏎\item{|\blankline⏎⏎\list{…}}` →
Backspace gives the bytes back), and in a list's first item it goes; Backspace at the start of the
text after it takes that empty paragraph alone. Deleting all of an item's text leaves `\item{}`.
Backspace at the start of an ordinary paragraph after a heading, or Delete at the heading's end,
moves the heading's closing to the paragraph's end (inline content only); Delete at the end of an
ordinary paragraph before a heading or a list takes the heading's or first item's text into it, the
list opening again before its other items; Delete at a heading's end before another heading, or
Backspace at a heading's start after a heading of any level, joins the two, the first's options kept
(the inverse of Enter's split); Backspace at a heading's start after an empty paragraph takes that
paragraph, the inverse of Enter at the heading's start; after an ordinary paragraph, written apart
or on the line before, the heading's text joins it as Word joins two paragraphs, the earlier one's
kind kept: the heading goes, with the line endings that keep text written after it apart, and one
space or tab at the seam stays (Delete at the paragraph's end gives the same bytes); after a block,
the block's join below takes it. At the start of a heading that begins its text nothing is before
it, and the key changes nothing. Backspace never takes a heading's kind away and leaves its text a
paragraph of its own. Deleting all of a heading's or caption's text leaves its braces empty. Scopes
stay as written; bytes the join would fuse refuse. Keys in a block with no text are [empty
blocks'](#empty-blocks).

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

### Empty blocks

A block that shows nothing is one empty line ([LANGUAGE](LANGUAGE.md#empty-blocks)) with one caret
stop, an EMPTY_STORY target and a BLANK_PARAGRAPH cell whatever the kind: after its number, label or
marker, else at the line's start. Typing writes in the braces, on a line of its own or inline as the
body is written ([written source](#written-source)), the spaces they hold kept. One holding comments
alone is such a block too: its line is the one below them. The edits that empty a block (above)
leave the caret at that stop, and a selection may begin or end there as at any text.

| Empty                             | Enter                                                    | Backspace, Delete                                |
| --------------------------------- | -------------------------------------------------------- | ------------------------------------------------ |
| heading, `\title`, `\author`      | an empty paragraph after it, with the caret              | it goes                                          |
| `\block`, `\quote`, story         | a second empty paragraph in it, with the caret           | the block goes; a story keeps its line           |
| item                              | the list ends there, an empty paragraph                  | [the item's](#enter-in-a-heading-or-a-list-item) |
| caption after its picture or rows | an empty paragraph after the figure or table             | nothing                                          |
| caption before them               | refused (`caption`): no paragraph can stand between them | nothing                                          |
| note                              | a second empty paragraph in it                           | nothing; its mark's deletion takes the note      |
| cell                              | `\newline`                                               | nothing                                          |

A heading, `\block` or quote that goes takes with it the blocks around it holding nothing else, and
one blank line stays between the text on either side: the one after it, else the one before, else
one is written. Its comments stay, on lines of their own in its place. Backspace puts the caret at
the stop before it, Delete at the stop after; with no such stop the key does nothing
(`empty_block_delete` in `app/live_session.c`, `litryn_general_edit_empty_block`).

A `\blankline` holds the caret in an item or a cell too; one standing first in an item or a labelled
block is its number's or label's line. All a `\block` or quote holds, it goes with that block, as an
empty one's line does. Taken away, whatever stands beside it (a break, a table, a figure), it puts
the caret at the stop before it for Backspace, after it for Delete, else at the one on the other
side (`landing_beside`). On any of these lines the caret is as high as the line is with a letter,
also where the leading is less than the font's height. On a centred line, as a figure's caption of
one line is, the caret stands in the middle, and the first letter spreads both ways from it.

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
separator (`litryn_live_free_within`, `litryn_live_free_round`, `litryn_live_join_beside_free`,
`litryn_general_edit_plan`, `litryn_general_edit_marker_beside`). The journal's cases hold every row
to its bytes, to what the next letter typed at the caret left there gives, and to the bytes before
after Undo (`litryn.editor_session_journal`), and the table `tests/edited_texts.txt` the spaces and
the comments beside it.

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

### Fixed-format leaves

An ordinary Paragraph may hold several Text leaves under valid Strong/Emphasis scopes.
`litryn_authored_formatted_text_query` (its scope required) acquires the canonical Paragraph
projection in the Content the session names, with wrapper ancestry, origins and Paragraph-wide
whitespace; it rejects Style, opaque and malformed content. Comments outside the edit are kept,
edits spanning them refuse, and envelope changes need comment-free headers. The caller destroys the
projection; plans never borrow it. [Leaf deletion](#inside-fixed-formatting) is deletion's.

### Containers and cells

A range takes, for each end, the supplied Content's child holding its Text as its Paragraph. A
table, list or figure on its own lines is a standalone construct, so the range looks through core
scopes (table, row, cell, list, item, figure, caption, block) to the Paragraph of their body
holding the Text, both ends in one body; a Paragraph refused for holding such a container is
looked through alike, so formats over a cell's or item's text write there in either placement. A
caption's Text stands beside its picture: Format retries once with a deletion's window, where only a
container (row, cell, item, caption) is a boundary. This serves wrappers and named formats only
(`litryn_authored_content_scope.containers`), each after the plain attempt refused; paragraph styles
and composition in a container refuse. A `\quote` is a block. A row or item on its own lines is
transparent to the edge scan, so a line break typed there is `\newline`.

In a cell, Enter with both ends in it is a typed line break; a range into another cell [clears the
cells](#clearing-cells). Emptying a written `\cell(…){…}` leaves `{}`, a bare cell `\cell{}` taking
the caret; a deletion leaving a heading, an item or a caption with no text leaves its braces empty
(`litryn_authored_container_delete_plan`). A cell turned by `rotation` (LANGUAGE §8) edits as
upright; its source-break cell has no stops. An empty line of a turned cell or on a path stands
turned at the place its first letter takes (`litryn_glyph_geometry_view.empty_turns`), and holds the
caret there. An empty line's hard-line stop starts a deletion as a cluster's does
(`litryn_native_edit_adjacent`), so Backspace or Delete there takes that `\newline`; on an empty
first or last line they go collapsed (`cell_empty_line_backspace`). The session tests
`quote_editing`, `container_text_editing`, `table_cell_deletion`, `turned_cell_deletion`,
`cell_enter_and_empty` and `cell_edges_and_formats` hold each placement to the bytes of the
construct written inside a Paragraph.

### Publication and evidence

Every commit republishes the same way; the live session reuses unchanged paragraphs, and each
committed test edit equals a cold session. Admission implies no typography resolution. Witnesses:
`test_editing.c`; the editor session tests (`test_editor_session_*.c`, shared checks in
`test_editor_session.h`); `test_session_text_edits.c` (planner cases as hosts send them, the caret
checked; `--stops` maps every byte to whether a caret stands there) with `test_paragraph_start.h`,
`test_blankline.h` and `test_generated_space_boundaries.h`; `litryn.session_text_edit_histories`
(200-step typing, deletion and Enter histories, each step equal to an independent byte model and
every fiftieth to a cold session); and `litryn.session_text_edit_allocation` (each allocation of an
edit failed in turn, bytes and revision kept, the edit then committing). Failure controls fail a
named assertion with an ordinary nonzero exit ([VALIDATION](VALIDATION.md)).

## Profiles

A profile decides which authored shapes project into the editor and which transformations are safe
for them. It is derived, never rewrites source, and is no serialization authority; rejection is
not deletion. Unsupported shapes (a Paragraph in inline Content, configured or unknown wrapper
variants, malformed or missing bodies, unknown invocations) stay preserved and noninteractive. The
source planner may admit a Text beside Content that the visual profile cannot.

### Presentation flow

One root Content child projects at a time: ordinary Paragraphs and valid `\blankline` markers,
several logical blocks through transparent wrappers sharing the real owner. Strong/Emphasis and
exact local Style share Text, whitespace and separator traversal; Style is read only for
`font-weight` (1 to 1000, strong from 700) and Boolean `italic`, by exact spelling. The selected
Style profile needs its complete owner. Wrappers on their own line add no boundary.

A windowed projection (`windowed` in the profile request: deletion and typing over a range, and
collapsed Backspace or Delete, windowed at the caret) also reads `\underline`, `\color(…)`,
`\nobreak{…}`, a `\format`'s other properties and named style as Style scopes setting no mark, so
text kept on one line (`Mrs.\nobreak{ }Halvorsen`) deletes and splits like any other, and a `\link`
as a span whose header never splits: an edit reopens the part it leaves with its header and deletes
it with its target when it takes all its text, joins pair it with nothing, and formatting treats it
as a container (`container` in `litryn_edit_format_scope`). Block structure a separator (a blank
line, or a row's `|`) parts from the range (heading, list, figure, table, `\verbatim`, note,
`\endnotes`, nested block, anchored object, `\blankline`) is an opaque neighbour; so is an object
anchored off its line outside the window with no separator after it
(`\ellipse(anchor: free, …)Words`), since the text after it is a paragraph of its own: an empty
paragraph beside that text goes as beside any other, and a join keeps the object. Structure the
range reaches stays unsupported, never entered or deleted. Headings, items, captions and cells (and
their list, figure, table and row) contain their text: only the paragraph holding the window
projects, and a flow separator reads as its paragraph's edge, so an emptied side takes `\blankline`.
Formatting and other caret projections are not windowed.

An inline object (a sized `\group` in its line, LANGUAGE §5), inline maths, a note's mark, a `\ref`,
a field and a `\verb` beside a window are each one ATOM event: owned by its construct, visible,
never text, no paragraph edge. A range holding a whole one is the anchored planner's
(`litryn_authored_anchored_delete_plan`): everything between the ends deleted as written, a whole
paragraph leaving `\blankline` (never the story's only text). Typing over such a range, or a range
ending inside one, refuses. A window in a note's body plans there.

### Markers and whitespace

A valid `\blankline` projects a BLANKLINE block with no runs; its command-start target authorizes
whole-marker replacement. Malformed or misplaced markers are unsupported; a comment in its argument
list projects but refuses expansion. A marker is never a range endpoint; markers between the ends
go with the range. Projection keeps whole fragment events with suppressed prefix/suffix lengths
and same-Text suffix extents, folding ordinary whitespace through Strong/Emphasis and Style
([normalization](#normalization)). A whitespace-only Paragraph is unsupported, with no target.
HardBreak projects one LF and ends an ordinary sequence at each line edge; break-only content is
populated.

### Headers and footers on the page

A header's or footer's text ([LANGUAGE](LANGUAGE.md#headers-and-footers)) is one value repeated on
every page showing it, each page's copy an instance story. That copy takes the caret with
MARGIN_TEXT authority, beside DIRECT_STORY: its targets plan in the value's Content as story text
does, so an edit there changes the one `header:` or `footer:` value and every page showing it
follows. The admission (`litryn_visual_targets_create`) takes it only where
`litryn_publishing_margin_text_written` proves the page shows that value written as text at the
level and key it reads (`litryn_publishing_margin_shown`: the document, the paginate a page is
written in, or the page's owner; the value, `first`, `left`, `right` or `rest`), in the session's
own file. The relocated caret stays on the page typed on (`typed_page` in `app/live_session.c`), the
copy there preferred among the copies of the same text. A copy whose page is pending may have no
text yet ([PUBLISHING](PUBLISHING.md#copies-of-repeated-texts)); its page is asked for as any other's.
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
wrappers, never another invocation. The finalized footprint and every edit site lie inside the
BODY interior from current delimiter origins, never its braces, header, other arguments or outer
prose. Collected endnote text keeps the story's authority but plans in the note's body
(`litryn_forward_target.scope`). The page sends
typed text as strict UTF-8 of at most 65,536 bytes without CR, LF or NUL (`payload` in
`app/native_input.js`).

The coordinator stages a plan's edits within the session policy's edit and storage limits and calls
`litryn_live_apply` once. The single-target and range planners use the same record and byte
allowances as target capture. Even a local edit checks the current syntax and source, whose
size is independent of the edit. A session accepts 1,000,000 edit operations, no-ops included.
Planning and capture of targets, GAPs and stops have no fixed document ceiling (`litryn_native_capture_default_limits`,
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
range without stops; Backspace after or Delete before removes the whole `\-` or U+00AD.

An inline object, inline maths and each field (a note's mark, a `\ref`'s label, `\page-number`,
`\page-count`) is one OBJECT cell of its own target, its stops at the construct's ends
(`field_object` in `forward_targets.c`); a collected note's label has none. Broken inline maths has
a continuation cell on each earlier line (packet flags 2048, 4096, 8192), outside cover and word
edges, its start stop on the opening one. Backspace after an object or Delete before it deletes the
construct through the anchored planner (a note with its body); other edits at
its stops are the neighbouring Text's. Where no Text is beside that end, typing and paste are
written at the construct's end (`litryn_authored_anchored_type_plan`; a bare name gains `()`,
`\page-number()Next`), refusing where they would join the source beside. Enter beside an object
parts its paragraph as beside a character ([Enter](#enter)); Backspace before an object starting its
paragraph or Delete after one ending it joins (`litryn_authored_anchored_join_plan`,
`litryn_authored_flow_join_plan` in a `\block`). A paragraph style at an object selects its
paragraph by its Texts (`paragraph_selection`).

The point query needs the region union to name one target, then takes the nearer cell edge;
midpoints and conflicts are ambiguous. Ranges normalize to logical order across reverse drags and
disconnected bidi or page coverage. Queries allocate nothing, never read source, have visit and
output limits and keep outputs on failure. Collapsed Backspace and Delete send the range to the
adjacent stop (`litryn_native_edit_adjacent`), or the key alone where there is none (NONE).

### Relocation

After commit the plan's caret relocates: source ID, new revision, position and affinity must match
exactly one new stop (POST_BLANKLINE a marker's start, BEFORE_NEXT; POST_PARAGRAPH_START a fresh GAP
or caret line; a collapsed POST_TEXT the caret line of the body it emptied). A collapsed POST_TEXT
at a place without any stop takes the first after it where it stands before text (a paragraph Enter
begins with a scope, whose header has none). A deletion's takes the stop beside its place where none
takes a caret (a format left with a comment alone, a text's end behind a soft hyphen), the last
before it or, where a space shows between the two and no text ends there, the first after it, so
that a deletion that leaves text leaves a caret. Typed text without a stop (past its last frame)
leaves none: what is typed next would go before it. No old index is reused; several matches publish
no selection, except for Undo and Redo, below. Evidence survives a derived failure for a
same-revision retry. The caret stands after typed text, at a deletion's start, at the new
paragraph's text after Enter (past whitespace and comment lines), on the new empty paragraph after
Enter at an end; a format keeps its selection.

The current capture keeps a closed source interval for each segment of stops. A page
contributes a segment of its own or slices of earlier segments whose cells it took by proof.
A slice keeps the whole chunk's bounds translated by the same amount as its stops, including
a translation through zero. The capture keeps the greatest end through each segment and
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
it touches the place. Across stories an earlier of these wins, and the step's own place before all. A
step restoring two places, as a join across a block's edge (the seam, and the block's closing or
header), ends at the later one. Restored text with none of them, as a setting, a page box or a
declaration, moves no caret: the page keeps its selection, so Properties and Settings stay on what
they show, and only the source pane selects the restored range. An object's step reveals its object.

Undo and Redo keep the keyboard where the person was. Pressed on the page while it holds a caret
(its keys, or the Edit menu while the page last held the caret), also again while the page of the
step before is on its way, the page keeps the keyboard with its caret at that place; the source
pane's selection moves without taking focus. Pressed in
the source pane, or on a page holding no caret (a frame chosen with the selection tool, a setting
changed), the source pane takes the keyboard with that place selected, and the page's caret
moves too where the restored text has one, so switching views later shows the same place.

### Empty paragraphs and gaps

A [BLANK_PARAGRAPH](OUTPUT.md#explicit-editable-geometry) cell's one stop carries
marker-start/BEFORE_NEXT evidence, and a range may start or end at it ([below](#ranges-across-targets)). Enter writes a following marker, input replaces the marker, Backspace and
Delete remove it ([marker correction](#marker-correction)), one per event.

GAP is a third target kind: the supplied Content of a unique forward with no flags, issues or
children and checked OPEN/BODY/CLOSE origins. `{}` and blank-line trivia keep their bytes; `{ }`
holds an authored Paragraph and is no GAP. Placement uses final mappings, O(C log C + C log I +
inspected mapping pieces + F log C). A GAP gets a cell only at one exact `(page,line,x)` cluster
edge, hit only in unoccupied line-edge space; nothing is manufactured. Input returns POST_TEXT, Enter writes a marker, deletion is a no-op, movement returns NONE. Queries are paper-local; GAP and blank
intervals never enter margins.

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
relocation, cleared by Escape, retirement and pagehide. Shift moves only the focus within its
target. Only trusted noncomposing arrows are handled, sending no edit: plain, Shift, and Ctrl
(Option on macOS) by word or paragraph; other modified arrows do nothing. Moves use no browser
geometry, source, Lua or layout; vertical queries cost O(log stops-on-line + inspected records). The
index keeps cells in page chunks (`litryn_native_edit_reader`, `litryn_native_edit_adopt`,
`litryn_native_edit_assemble`), reusing a matched page's chunk only when every cell equals it.
Queries go by target or by navigation group: where that is not the order the cells are painted
in, as with a page's notes or an empty line, the index holds it as pieces of consecutive cells
([PUBLISHING](PUBLISHING.md#proportionate-updates)).
The worker builds its owners `without_movement` and `without_points`
(`litryn_live_native_policy.queries_elsewhere`), where moves refuse; the inspection module builds
those indexes. `litryn compile`, which makes files alone, builds none either.

### Ranges across targets

A caret stands in one text and so does a selection: a story's, without its notes; one note's; or
the words one argument is given, without the notes among them. Each is a navigation group
(`litryn_forward_target_group`), and its notes go with their marks. Ctrl+A takes that text alone,
and Shift and the keys stop at its ends. A drag or Shift+click from it over anything else, a note,
another frame's text or blank paper, holds its place nearest to the pointer on that page, and on a
page with none of it the focus stays where it was (`litryn_native_pointer_find` and `_focus` in
`src/native_pointer.c`). The session refuses a range whose ends stand in two texts as an invalid
argument. C validates the range, whose target is its anchor's. The index by group yields
disconnected highlights and interior blanks in O(log N + selected records). An end is a
nonsuppressed Text stop or an empty line's: the line a range starts at is in it, and the one it
ends at is not, as the text of a paragraph is. At one logical offset, a paragraph's end, the empty
lines after it and the next one's start stand in the order of their lines. Every Shift key from any
stop so leaves a selection, or leaves the one there was where nothing lies further. At mutation
`forward_range` revalidates and `litryn_editor_range_certify` certifies endpoints, survivors and
seams (core has no utf8proc); container Enter and joins are tried first.

### Word movement and committed input

Ctrl+Left/Right (Option on macOS) move by the pinned Unicode default word algorithm over final
target bytes, without dictionaries or `Intl.Segmenter`, to existing stops only: through the Texts of
a paragraph, then to its end or start, and from there to the next paragraph's or table cell's start,
or to the last word of the one before, an empty line being a place of its own. Shift extends the
selection there. Ctrl+Backspace and Ctrl+Delete delete to the word stop in the target, one range
deletion, or as plain keys at its edge; while an edit lands only plain deletions continue. A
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

A trusted paste reads the clipboard's `text/plain` synchronously, at most 65,536 UTF-16 units and
65,536 UTF-8 bytes, and an empty one deletes nothing. Of `text/html` it reads one attribute,
`data-litryn`, in a document that loads and runs nothing: the source it carries is a proposal the
session admits, and it grants nothing ([copied source](#copied-source)). No other HTML, DOM text or
asynchronous read supplies a paste.

What a program writes for its breaks is read in one place, for a paste at once and for one that
waits for an edit to land (`pastedText`, `app/native_input.js`): CR LF, CR, U+2028, U+0085 and
U+000B, Word's manual line break, are a line feed, and U+000C, Word's page break, is U+2029. Of the
other control characters only the tab stays, and one left out takes nothing else with it.

In text that an edit types U+2029 is a paragraph break (`app/live_session_breaks.h`). The text goes
in as one text, over the selection and in the formats that stand or are chosen there, and is then
parted as Enter over each of its breaks parts it, the last first: with `A¶B` pasted `On| two` is
`OnA⏎⏎B two`, `\strong{One|}` is `\strong{OneA}⏎⏎\strong{B}`, and pasted in a heading or an item
each of its paragraphs is one. Breaks that begin it are made from the first where they stand before
all the text of a heading or a title, whose paragraph so stays whole after the empty ones. That is
planned before anything is made and admitted as one edit, one Undo step. A break alone is Enter.
Where no second paragraph stands, in a cell, in the body of a command that `takes: inline`, in a
`\verbatim` or before the text of a caption, each break is a line break.

### Copied source

A copy carries the selection's source beside its plain text, so a paste in Litryn brings its
formats, formulas, pictures, notes, lists and tables back, and a paste anywhere else is the text
(`src/edit_fragment.h`, `app/live_session_paste.c`).

**What a copy carries** (`litryn_general_edit_copy`) stands alone as text of a story: the selected
bytes inside the headers of the wrappers and blocks the selection crosses or takes whole, closed and
opened as Enter closes and opens them. Within one heading, item, cell or block it is the text without
them; a block it takes nothing of is left out, a cell of a row it does not reach is written empty so
that the others keep their columns, and comments are left out. Where the plain text says all of it
(one paragraph of plain characters, part of a listing) or the source would pass 65,536 bytes, the
copy is its plain text alone. An object alone has no plain text and copies its command.

**A proposal.** The clipboard's source is some page's, so the session admits it or pastes the plain
text in its place: one edit and one Undo step either way, and the reply names the reason. In order,
source is refused that

| Reason | It |
| --- | --- |
| `limit` | is longer than 65,536 bytes, of which nothing is parsed |
| `damaged` | is not well-formed UTF-8, holds a NUL or a comment, or does not stand alone as text |
| `declaration` | holds what only the root declares (`\command`, `\style`, `\include`, `\paginate`) or only Source writes |
| `lua` | holds Lua, in a `\lua` or a value, or calls a command that runs Lua itself or through another |
| `file`, `address` | names a file the project does not hold, or an address that runs a script |
| `command` | calls a command the document does not declare |
| `target` | refers to an id that neither it nor the document has once pasted |
| `place` | does not fit where it goes: a block in a heading, caption or cell, formatting in literal text or maths |
| `problem` | would have a problem here (a style the document has not, an `\endnote` that no `\endnotes` collects), whose code goes with it |

The first four are read from the source alone, before anything of the document. The last is found by a
trial: the document's declarations and one text holding the source inside the headers of its place are
lowered and evaluated with no Lua run, and any problem within the source refuses it. Nothing pasted
runs and no grant of trust changes ([SCRIPTING](SCRIPTING.md#trust)).

**Ids.** An id the document already has is left out of the pasted copy; one it has not stays. So an
element cut and pasted keeps its id and what refers to it, a copy never makes a second element of one
id, a reference pasted with it reaches the first, and no id is invented.

**Pasted back.** What was copied and then deleted, pasted at the caret that left with nothing done
since, is that deletion's inverse, a step of its own: the bytes stand as they did, the
[space](#the-space-beside-a-deletion) and the comments that went with it too (`put_back` in
`app/editor_session.c`). The session keeps a hash of the newest copy to know it by. After any other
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
en or figure is problem 19. `a\space\space()b` shows `a  b`, source boundaries 1, 7, 15 mapping to
display 1, 2, 3.

### Content-side carets

Suppression walks the whole Paragraph (`Hello \strong{ world } tail` shows `Hello world tail`); the
first ordinary separator supplies the survivor's marks. For `   test` display 0 is source
3/BEFORE_NEXT; for `test   ` the end is 4/AFTER_PREVIOUS. Typing X gives `   Xtest` or `testX   `;
Space gives `   \space()test` (11) or `test\space   ` (10). Outward Backspace/Delete there cannot
consume hidden bytes. In `Hello   ⏎    world` the sequence [5,13) is display [5,6): BEFORE 5, AFTER
13, 6 to 12 misses; typing X gives `HelloX   ⏎    world` (6) or `Hello   ⏎    Xworld` (14), and
Backspace after it removes [5,13). A sequence never crosses Text ownership (in
`Hello⏎\strong{ world}` the outside AFTER is 6, the word's BEFORE 15); a Text-only edit cutting a
shared sequence at its owner's edge refuses (UNSUPPORTED_STRUCTURED_BOUNDARY).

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
never inside the spelling. Typing replaces the envelope (`First.⏎⏎\blankline⏎⏎Last.` + `New` →
`First.⏎⏎New⏎⏎Last.`, 11), Space as `\space`, adding only missing line endings
(`First.\blankline()Last.` + `New` gives the same). Comment-bearing markers, unsafe neighbours and
Content capture refuse. A gap has no Paragraph or Text, addressed only in an empty supplied Content
or a story with no text (empty or only direct free anchors as above). There is no caret between paragraphs. Typing in a gap writes implicit
prose; empty input, formatting and ranges refuse.

### Comment lines in text

A paragraph's text may hold comment lines (`A⏎-- c⏎B` reads `A B`): its Text has a hole of
whitespace and whole comment lines, stops on both sides. No plan writes onto a comment's line or
takes its line ending (`litryn_forward_comments_kept`):

- Typing and Enter work in each half; a marker Enter writes goes outside the comment lines
  (`A⏎-- c⏎⏎B` → `A⏎⏎\blankline⏎-- c⏎⏎B`); a join, and the deletion of just what stands between two
  paragraphs, keep each comment on its line, Backspace's caret at the text it stood before
  (`A⏎⏎-- c⏎⏎|B` → `A⏎-- c⏎|B`).
- Within a paragraph, a deletion or typing over a selection holding a comment's whole line and line
  endings, with text, deletes it (`litryn_edit_comment_cover_of`); part of a line, or an end inside
  it, refuses. Over several paragraphs, and at Enter, it is [kept](#comments-kept).
- One beside what is deleted stays on its line, and the line the deletion leaves blank goes
  (`A⏎-- c⏎[B]` → `A⏎-- c`).
- Deleting only the space the line endings read as moves a word, never the comment
  (`litryn_authored_comment_space_plan`): the word after goes before the lines
  (`Ax⏎-- c⏎yB more` → `AxyB⏎-- c⏎more`), else the word before after them. In a wrapper the word
  moves past the closing braces to the next whitespace or the paragraph's end
  (`a\strong{b⏎-- c⏎c}d` → `a\strong{bc}d⏎-- c⏎`); a word running into anything else refuses.
  Typing over that space writes between the joined words; Enter over it breaks after the comment
  lines (`Ax⏎-- c⏎yB more` → `Ax⏎-- c⏎⏎yB more`).
- Re-spelt whitespace goes on the text's line (`⏎-- c⏎\space()B`, `A\space⏎-- c⏎`,
  `keep_comment_lines` in `litryn_authored_plan_batch`), as does a typed break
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
payload) is one operation with the keys, independent of direction. Unicode deletion is admitted for
an ordinary Paragraph of one direct Text and for Text leaves of a fixed-format Paragraph, with or
without root configuration (never a target); unsupported owners and unproved interiors refuse;
suppressed edge whitespace is validated but no target. The planner proves a representable result,
shielding exposed punctuation, and finalizes the caret: a surviving prefix AFTER_PREVIOUS, only a
suffix BEFORE_NEXT, nothing POST_BLANKLINE at the new marker.

### Range deletion

In one Paragraph a range may cross Text owners under fixed scopes, spans and links: it borrows one
projection, shares replacement's scope paths and trims consumed envelopes. A HardBreak in one Text
is admitted; a range across scopes holding one refuses. A command's comment lines go with it where
the selection holds each whole. A document range covers Paragraphs and markers of one Content: both
slots are found by identity and their interval walked; Style, generic, opaque or configured owners,
declarations, comments, recovery and invisible empty scopes are barriers that cannot be skipped. Two
surviving sides become one Paragraph with their own paths (`x \underline{a[b}⏎⏎\emph{c]d} y` → `x
\underline{a}\emph{d} y`), inventing no separator or mark; one survivor pass streams kept prefix and
suffix in one state. A formula, code, a field, a note's mark or an object in the line survives
beside the range as text does (`\(a\)b⏎⏎c`, b through c, → `\(a\)`), and so does an object standing
free; where no text reaches the deletion's place the caret takes the stop beside it. Exterior bytes
are unchanged (`1X⏎⏎Y. item`, X through Y, → `1. item`). A range from one Paragraph's end to
another's start, holding only separators and empty lines, joins the two, text typed over it going
between them.

| Source, range                | Result             | Caret            |
| ---------------------------- | ------------------ | ---------------- |
| `abcdef`, [2,4)              | `abef`             | 2/AFTER_PREVIOUS |
| `abcdef`, [0,2)              | `cdef`             | 0/BEFORE_NEXT    |
| `a\space()\space()b`, [1,17) | `ab`               | 1/AFTER_PREVIOUS |
| `Hello world`, [0,11)        | `\blankline`       | marker 0         |
| `   Hello   `, [3,8)         | `   \blankline   ` | marker 3         |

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
break hid counts once that is deleted. Where the ends stay apart, in two cells, each loses at most a
space at its own edge. A space in whose source a comment's line stands stays.

The selection is widened over that space before any planner sees it, as if it had been selected too
(`litryn_live_space_along` in `app/live_session_space.c`), so nothing the editor deletes leaves a
`\space` behind; Undo gives the bytes back with the selection as it was made. Typing, Enter and
Paste over a selection take none.

A key at a caret takes only what it deletes, never a space, beside a formula, an object, a reference
and a note's mark too; a space that would no longer show is written `\space`
([literal spaces](#literal-spaces), `litryn_live_beside_kept`). A `[[` of the text would be that
command's body: the space before the deleted one is written so instead, or, where there is none, the
bracket is escaped (`X [[two` gives `\space\[[two`).

`tests/deleted_spaces.txt` holds the cases of both and `tests/edited_texts.txt` those of whole
texts, what each command leaves of several blocks, items and cells, each undone and redone; the
selection matrix holds the rule against every construct's start, middle, end and edges.

### Clearing

Deleting all visible text of a Paragraph among others writes one `\blankline` for its text and the
scopes it empties, keeping suppressed exterior bytes; a story's or a block's only text empties its
braces ([empty blocks](#empty-blocks)). The range must be exactly the visible extent; it skips the
survivor pass. It is one structural transaction expanding only through whole comment-free fixed
scopes: ` \strong{Hello} \emph{world} ` → ` \blankline ` (marker 2); with a leading CRLF or CR the
marker follows it. Visible survivors prevent clearing (a key deleting X in `a X` keeps `a\space`); a
canonical single marker may clear as a no-op.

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
only word of `a \strong{ X}b` leaves `a b` (`litryn_live_blank_along`). A line end left before a
forced break, or hidden trivia preventing exact envelope removal, refuses.

The caret keeps the wrappers such a deletion took away, a link's apart: text typed at once, in the
deletion's typing run with nothing between (EDITOR_APP "Typing and Undo"), is written in them again
(`ad`, then `a\strong{x}d`), the caret going on inside them, and typing on there joins that Undo
step. What is [chosen at the caret](#formats-at-a-caret) is changed of that. A caret move, any other
change or typing in Source drops them; nothing is written into the source until text is typed.

### Joins

Backspace at a paragraph's first stop or Delete at its last joins two immediate ordinary siblings of
one body: CST separator ownership and indexed adjacency are proved, both sides need supported
content, and unsupported or declaration owners are never skipped (comment lines are kept,
[above](#comment-lines-in-text)). A scope of either paragraph closing before the left one's end or
opening after the right one's start, as a `\quote` written in the same source paragraph with no
blank line between, is not at the seam: the join leaves it as it is (a join at the quote's own edge
is below). The white space between them goes, the closers of blocks written on lines of their own
with it (`\heading{⏎  one⏎}⏎⏎\heading{⏎  two⏎}` → `\heading{⏎  onetwo⏎}`), but for the space Enter
leaves beside a caret, so that a join just after Enter gives back the bytes before it exactly
(`corner. ⏎⏎Yet` → `corner. Yet`). One rule says which that is, in text of every kind
(`litryn_general_edit_seam`), the first of these there is:

1. the spaces and tabs that end the first text (`a ⏎⏎ b` → `a b`, `a  ⏎⏎b` → `a  b`);
2. a line ending past the blank line, a space written as one, with the indentation after it
   (`for⏎⏎⏎each` → `for⏎each`, as Enter writes `for⏎⏎⏎each` in `for⏎each`);
3. the spaces and tabs the second begins with, past the indentation its line has as the first's
   (`a⏎⏎ b` → `a b`, `  on⏎⏎  e` → `  one`), which has none on the line of its `\block`'s, `\quote`'s
   or note's opener. In an item or a cell whose text begins on its opener's line they only set the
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

A [`\break`](LANGUAGE.md#space-newline-tab-nobreak-blankline-break) between the two is a marker,
as an empty paragraph's `\blankline` is (`litryn_edit_position_child`): Backspace at the next
paragraph's first stop, or Delete at the previous one's last, removes the whole break, its options
with it, through [marker correction](#marker-correction), and the paragraphs stay apart, as Word
removes a page break. One event removes one break, one Undo step.

A `\block`'s paragraphs are flow, served through nested scopes by `litryn_authored_flow_delete_plan`
(`flow_remove_nested`: ranges between paragraphs, deleted or typed over, and whole paragraphs),
`litryn_authored_flow_join_plan` (joins and empty markers) and `litryn_authored_flow_blank_plan` (a
marker with its blank line: one, two line endings, towards the paragraph beside, as Enter writes it,
past ones staying as written, so `\block{⏎a}` → Enter → `\block{\blankline⏎⏎⏎a}` → Backspace gives
the bytes back; the paragraph beside may start or end with a scope or a script). A `\block`'s braces
are paragraph edges; inline scopes are read past (`\block{a⏎⏎\strong{b}}` → `\block{a\strong{b}}`;
`\strong{a}⏎⏎\emph{b}` → `\strong{a}\emph{b}`), and a range ending in a scope keeps it with its
remaining text. Everything between must be clean Text, separators or such scopes; the result is the
written bytes, refusing where two ordinary spaces meet, an ordinary space is left at an edge, `-`
meets `-`, or a scope keeps only spaces. A join with something kept at its seam, a space or a
comment, is the [general edit](#the-general-edit)'s.

Across a `\block`'s or `\quote`'s own edge, whether it shares a source paragraph with the text
beside it or stands after a blank line, the paragraphs join as Word joins paragraphs of two styles,
the earlier one's kept (`litryn_authored_block_join_plan`, tried where the planners above refuse).
Backspace at the block's first text, or Delete at the end of the text before it, joins that first
paragraph to the text: the seam and the block's header go, and the header opens the block again
before the paragraphs it keeps, else its closing goes, with the line endings that keep text
written after it a paragraph of its own (`a⏎\quote{b⏎⏎c}` → `ab⏎⏎\quote{c}`,
`a⏎\quote{b}⏎c` → `ab⏎⏎c`). Backspace at the start of the text after the block, or Delete at its
last text's end, joins that text into its last paragraph: the seam goes and the closing moves to
the end of the text's run (`\quote{a}⏎b` → `\quote{ab}`). One space or tab written at the seam
stays, as above. An empty paragraph at that edge of the block (its marker) goes instead with the
blank line beside it, as the inverse of Enter; at the story's edge the key is a no-op.

At a proved outer Content edge (the first or last child, only whitespace to the boundary) the key
is an owned zero-edit no-op; configuration and unsupported owners are boundaries, never skipped,
and a join across configuration refuses.

### Marker correction

`LITRYN_LIVE_EDIT_DELETE_BACKWARD` and `LITRYN_LIVE_EDIT_DELETE_FORWARD` at a marker, gap or Text
edge use one private entry with a checked direction and no payload; a correction deletes no
grapheme.

| Target                                                                            | Backspace                                                          | Delete                                                               |
| --------------------------------------------------------------------------------- | ------------------------------------------------------------------ | -------------------------------------------------------------------- |
| a marker                                                                          | remove it; caret to the previous Text end or marker, else the next | remove it; caret to the next Text start or marker, else the previous |
| a marker leaving nothing                                                          | the caret line or the GAP (POST_PARAGRAPH_START)                   | the same                                                             |
| the body's one place to type, beside objects, generated text, a declared command's output or a `\break` alone | no-op | no-op |
| a GAP                                                                             | no-op                                                              | no-op                                                                |
| a Text's first stop, marker before                                                | remove it; the Text's start, BEFORE_NEXT                           | —                                                                    |
| a Text's last stop, marker after                                                  | —                                                                  | remove it; the Text's end, AFTER_PREVIOUS                            |

In `A\blankline()B` Backspace on the marker gives `A⏎⏎B` at 1, Delete at 3. A marker standing
apart from both neighbours goes with the line endings on one side only, the other side's staying
as written when they set the neighbours apart (two line endings, one beside a `\block`, `\quote`
or heading, none at the body's edge): the side with fewer, else the shorter; between two
paragraphs the side with more, a line ending past the blank line being a space written as one. So
it takes back exactly the empty paragraph Enter wrote: `A⏎⏎\blankline⏎⏎B` → `A⏎⏎B`,
`for⏎⏎⏎\blankline⏎⏎each` → `for⏎⏎⏎each`,
`A⏎⏎\blankline⏎\quote{…}` → `A⏎\quote{…}`, `A.⏎⏎\blankline⏎}` → `A.⏎}`. Which constructs written
apart hold a caret, so that a marker beside them is not the body's one place to type, is one rule
(`litryn_authored_block_neighbour`): a construct holding text, an empty paragraph's marker and
displayed maths, whose line takes a caret at its edges, do; generated text (the contents, the
endnotes, a note's mark, a field), an object, a declared command's output and a `\break` do not.
Beside displayed maths the marker goes as beside a heading, the line ending ending the maths' line
kept (`\equation(e){x}⏎⏎\blankline⏎}` → `\equation(e){x}⏎}`), and Enter before maths or an object
standing apart at its body's start writes the marker before it (`\equation(e){x}` →
`\blankline⏎⏎\equation(e){x}`). One marker per event, never with a grapheme or a join.

A transaction can take several identical events at the end of a direct story
(`app/live_session_keys.c`). The first key must have a complete ordinary plan at a
collapsed caret on a bare `\blankline` owned directly by that story. At its closing brace,
an Enter inserting two configured line endings and another bare marker leaves the
same boundary for each following Enter. Backspace can take consecutive such units
only when the first plan removes exactly one and each preceding native stop in that
story proves the surviving marker at the exact byte position. Each removed unit must
match byte for byte. The last marker, any other spelling, a different owner or missing
evidence ends the run. The next key then needs its own plan on a fresh publication.

Otherwise
removal normalizes only the comment-free boundary
it touches (the envelope, adjoining ASCII space/tab and line-ending trivia, a neighbour's
terminating line ending its CST proves): two populated Paragraphs keep two line endings, markers
need none, CRLF is never split. Both survivors must be markers or
supported Paragraphs. A comment line beside the marker keeps its side's trivia whole
(`A⏎⏎-- c⏎\blankline⏎⏎B` → `A⏎⏎-- c⏎B`) and, being no blank line, counts as separation on either
side; a comment in the marker's own spelling refuses.

### Forced breaks

HardBreak contributes one U+000A with its coverage to the one stream of the original, range and
survivor passes. Deleting the break in `a\newline()b` removes [1,11), returns 1/AFTER_PREVIOUS and
gives `ab`, joining lines, never Paragraphs; break-only clearing uses POST_BLANKLINE.

### Unicode boundaries

Segmentation lives in the optional editing library; the core has none. `litryn_editing` links one
pinned utf8proc 2.12.0 (Unicode 18.0.0, UAX #29 revision 49, `dependencies/utf8proc/`) privately;
no platform text API, locale or normalization participates. GB9c follows that revision: the
Balinese, Bengali and Zanabazar witnesses at `GraphemeBreakTest.txt` lines 871, 875 and 879 are one
cluster each, deleted whole. Typesetting uses the same pin and never calls editing; an upgrade moves
both together ([TYPESETTING](TYPESETTING.md)). Shaping clusters are not grapheme clusters.

`litryn_editor_range_certify` (called by `forward_range`) validates a range against the source,
revision, authored result, domain or projections; it never searches, mutates or owns a plan.
`litryn_editor_delete_validate_range` proves both endpoints in one streaming pass and validates
every relied-on literal byte. The collapsed selector `litryn_editor_delete_select()` (driven by
`tests/unicode/work_sharing.c`) and its `discover` and `survivors` passes stream spans with bounded
state, build no buffer or caret map, reject invalid UTF-8 and keep exact intervals; `survivors`
accepts only an extent `discover` or `validate_range` certified on unchanged inputs. Outcomes are
semantic: selected cluster, edge, noninteractive representation, non-boundary caret,
unrepresentable edit, merged seam. A fixed-format logical boundary is consumed once (Backspace at
its after-previous representative, Delete at its before-next one).

Consecutive same-Text ordinary contributions stream as one U+0020; grapheme state crosses fragments,
so a cluster may hold an escape or space followed by combining marks; unsupported fragments stop the
command. A grapheme shaped as several clusters, or lying across texts (`a\emph{́}`), keeps a cell
per cluster and text, joined (`litryn_native_edit_cell.joined_before`) with no stop inside, each
stop's source in its own text; Backspace or Delete beside it takes it whole, with a span it empties.
A joiner opening a paragraph and a line or paragraph separator are graphemes of their own; letters a
face draws as one glyph (a ligature) each keep their stops
([OUTPUT](OUTPUT.md#clusters-and-graphemes)); a grapheme not only of texts (a `\verb`'s, a generated
reference's) has no joining cell: a key beside a `\verb` takes one scalar of its payload, and the
grapheme whole when it spans the text and the payload (the general edit's), a payload left empty
going with its command.

#### Displayed seams

A native edit that writes text at a caret or over a range, or joins text across a paragraph break,
reads its seams in the evaluated text it shows (`litryn_editor_delete_validate_text_seam`, called
by the live session before commit): the kept text from the first paragraph's start (none at a
caret, which stands at a boundary), the typed text and the kept text after stream through one
grapheme context, the last to its first boundary. Backspace at a paragraph's start and Delete at
its end stream both whole paragraphs. Every scalar joins as written, as Word joins it; a typed tab
streams as a space. Where the seam is no boundary (a combining mark, ZWJ continuation, Hangul jamo
continuation or regional-indicator pair after it), the kept bytes continuing the grapheme are
mapped through the edit and the caret lands after them, at the grapheme's end, as a caret stands
only at boundaries; bytes not written byte for byte leave the planned caret. Root text, a
`\block`'s body and an inline scope read it the same way.

#### Conformance and evidence

The official `GraphemeBreakTest` data (853 vectors, 3061 boundary positions, 661 non-breaks, the
manifest, runtime and native and Wasm probes agreeing), allocation traps and negative controls run
on GCC, Clang, sanitizer and wasm32 builds ([the Unicode README](../tests/unicode/README.md)).
Regression tooling compares production with a test-only full-pair reference, requiring identical
results and non-increasing boundary work; symbol and link-map checks isolate the ten stream entry
points. Tests cover multilingual, combining, ZWJ, Indic and emoji clusters, escapes and
SoftWhitespace, invalid UTF-8, fragmented and compacted source, exact patches and carets, direction
symmetry, edge no-ops, refusal matrices, stale associations, detached lifetime, allocation sweeps
and equality of every session commit with a cold session (`litryn.session_text_edits`).
