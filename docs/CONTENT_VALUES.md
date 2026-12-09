# Immutable native Content values

The private [content_value.h](../src/content_value.h) interface constructs and
inspects native values without Lua, authored source fabrication, parsing or layout.
The optional [Lua adapter](LUA_RUNTIME.md) uses these same constructors. The
authored store is not a generated-value store.

## Structure and publication

A builder appends generated Text, ordered Sequence, Strong, Emphasis, Strike,
local Style, native Heading, Forward and opaque authored Content reference nodes. Children must already
belong to that builder. Handles contain owner identity and a checked index; they
are valid only during that owner's lifetime, not across destruction/address reuse.
Append validates before publishing a node. A refusal can retain staging capacity
and accounted work but cannot expose partial children, bytes or properties.

Nodes, ordered edges, property records and bytes occupy dense growable arrays.
There is no per-node native heap allocation. An edge ordinal, extended to an edge
path, identifies an occurrence. Two edges may reference the same immutable value;
this sharing does not give authored nodes additional owning parents. Sequences
retain nesting and never copy their accumulated prefixes when appended again.

Finalization marks reachable nodes in reverse postorder, assigns compact indexes
and copies their unique storage. This is linear in constructed nodes plus reachable
edges/properties/bytes, including construction history being discarded. It does not
recurse or expand occurrences. Construction identities survive compaction; result
handles use the result owner. The builder remains separately usable. Result queries
return real nodes, ordered children, exact Text bytes, typed properties, provenance
and reference metadata. Bad handles/indexes leave output sentinels unchanged.
Destruction releases a fixed number of arrays, independently of depth.

A compact DAG may describe exponentially many expanded occurrences. Unique-node,
edge and depth quotas do not bound hypothetical rendered output. Construction/inspection does not expand occurrences. The explicit realization
consumer below has a separate checked expansion policy; construction quotas alone
do not admit it.

## Text and local presentation

Generated Text stores the supplied length-counted UTF-8 bytes exactly. Empty Text
is valid. Invalid UTF-8 and U+0000 refuse. Other Unicode scalars, including tabs,
LF/CR and other controls, remain data at this value layer; later consumers must
specify their presentation/admission policy. Primitive Lua Bytes exports remain
unrestricted, including NUL and invalid UTF-8.

There is no second escape decoding, trimming, normalization, whitespace collapse,
comment recognition or markup parsing. `\\strong{literal} -- note` is literal text.
Text and presentation constructors do not themselves create Paragraphs; native
[Heading](#native-heading-content) adds a block boundary during realization.
Presentation wrappers accept
one general Content value, including a reference to several authored paragraphs.
Later generated-flow consumers must honor the shared presentation-flow policy.

Style accepts only font-family, font-size, language, strong and emphasis. The
source-independent property-name, UTF-8/family and language services are shared
with authored typography. Family is nonempty UTF-8 without ASCII controls/DEL,
without trimming or case normalization. Language uses the existing ASCII subtag
validation and lowercase normalization. Font size is a canonical native Length,
with its exact absolute/em coefficients retained. This value layer does not resolve
or certify positivity against a parent; later resolution must apply the ordinary
positive-size policy. Booleans retain explicit false. C property arrays reject
duplicate identifiers. No property resolution, ranks, parent context, settings
mutation, named style/rule installation or definition registration occurs.

## Provenance and authored references

Each generated node retains the builder's generation-site descriptor and its own
construction ordinal. C construction supplies a native identity; Lua construction
records the actual selected site, SourceId, revision, source length and whole/payload
origins. Generated-byte offsets are never source offsets or guessed Lua string-literal
origins.

A checked reference binding supplies a live immutable authored snapshot and matching
source, SourceId, revision, length and actual Content handle. ContentValue is not
implicitly unwrapped. This profile accepts one SourceSet entry; foreign, stale or
wrong-kind descriptors fail operationally. Validation queries metadata only, not the
Content's descendants. Unknown calls, comments and nested Lua stay opaque.

The leaf copies source metadata, snapshot-local Content handle, input ordinal and
caller identity/version claims. It retains **neither snapshot nor source bytes**.
After those inputs die, metadata remains inspectable but cannot be expanded. There
is no registry, lookup against the latest snapshot, hidden empty subtree or source
copy. Expansion is deferred to an explicitly associated evaluated-content consumer.
Duplicating or moving a reference leaves its supplier intact; ordered generated
edges distinguish occurrences. Generation/presentation provenance never replaces
lexical/reference ownership.

Lua results also own all declared input dependencies, including unused ones. These
are conservative caller claims, not dynamic reads, per-character lineage or inverse
edit mappings. Generated Content has no admitted EditorView edit route.

## Resource and failure policy

All builder limits are positive: native storage bytes, nodes, edges, text bytes
and depth. Builder creation below its fixed header cost returns LIMIT. Append and
finish distinguish semantic storage/node/edge/text/depth refusals from operational
invalid descriptors, allocator failure and checked arithmetic failures. Operational
failures leave outputs untouched; semantic refusal writes only its outcome. The
caller allocator outlives every builder/value. No allocator callback may reenter
or mutate construction inputs.

Storage charge includes the builder header, all retained array capacity, old/new
growth overlap, finalization map, result header and output arrays during copying.
After transfer, the immutable result belongs to the caller; later builder operations
do not charge independently owned earlier results. Text quota counts admitted
validation bytes, even if validation refuses. Actual UTF-8-decoder visits, construction copied bytes and final
reachable bytes are separately reported. Published storage bytes, peak native charge,
allocations, nodes, edges, references and depth are inspectable work facts.

The Lua operation owns its builder across every protected callback and longjmp.
Sequence staging uses quota-charged VM userdata; no callback-local native allocation
is abandoned by an error. VM and native graph memory have separate caps. Raw table
visits have their own cumulative allowance (including sequence validation and its
ordered second pass), and every constructor/kind call consumes a native-operation
allowance. A large String/table cannot bypass byte/entry/edge limits with one call.
These limits are not process isolation, a wall-clock guarantee or a security audit.

## Explicit realization

`content_realize.h` consumes a checked native root, complete caller baseline,
positive finite policy and explicit authored bindings. It never executes Lua.
`typography_build.h` is operation-local staging shared with the authored resolver:
collection differs by input, while winner selection, immutable inheritance,
property application, exact parent-em materialization and positive-size validation
have one owner. `text_flow.h` supplies the common paragraph/ordinary-space reducer;
authored and generated adapters supply contributions and real boundary evidence.
No authored Document, syntax, source file or markup round trip is fabricated.

Realization admits native Text/Sequence/presentation/reference and authored
Content, source-flow Paragraphs, ParagraphSeparator, Text atoms and the same four
presentation wrappers. A canonical `\blankline` realizes as a
persistent empty Paragraph. Unknown calls, Lua, malformed or unsupported structures refuse the
complete operation. No successful
prefix is published. An inline-only receiving slot rejects real paragraph separation.

The optional document context explicitly identifies one live source/snapshot and
applies its validated sole `style` Record once, before selected expansion. It uses
the indexed configuration summary, not a scan of root siblings. Missing/empty
configuration inherits baseline. Unsupported metadata and invalid defaults refuse,
even under a local override. A reached root configuration requires that matching
explicit context; only its checked root declaration is non-rendering.

Bindings are copied/indexed once by input ordinal; duplicates are invalid. The
shared in-place iterative heapsort uses fixed single-record stack scratch and no
libc/hidden heap workspace. Validation charges binding visits; the admitted count
bounds O(N log N) sorting without claiming each comparison is separately charged. Each
reached reference must match ordinal, caller identity/version, SourceId, revision,
length and Content handle. Missing entries give UNAVAILABLE_REFERENCE. All supplied
bindings are validated, but unused subtrees are not visited. This profile permits
one immutable snapshot/source association; it rejects cross-source composition.
Nominal identity/revision/length are not content hashes: callers must preserve the
established SourceId-to-object contract. There is no global identity registry.

Forwarded Content inherits the explicit receiving context and enclosing generated
presentation. Its own local presentation then applies normally. External formatting
ancestors are not transplanted and source defaults are not reapplied per occurrence.
Lexical/reference provenance stays with the actual authored supplier. This is not
semantic paste or an edit lens.

### Generated whitespace and paragraphs

Construction still retains bytes unchanged. Realization treats ASCII space/tab as
ordinary contributions; one LF, CRLF or CR supplies soft separation, and a real blank
line supplies paragraph separation. Recognition spans adjacent generated Text runs
and transparent presentation entry/exit, including split CRLF. Authored events stay
parsed: command/header/comment bytes are never rescanned as generated whitespace.
At authored/generated seams ordinary contributions collapse together, while real
authored paragraph events remain authoritative. Adjacent source-flow Paragraph
children supply structural boundary evidence; braces/argument boundaries add none.

Ordinary collapse and true-edge/HardBreak suppression use the shared first-supplier
rule and retain every mapping piece. ExplicitSpace/HardBreak remain distinct atoms.
Empty/whitespace-only flow produces no persistent empty Paragraph. Other C0 controls
and DEL give UNSUPPORTED_TEXT; Unicode scalars otherwise retain their meaning.
Markup-looking text is literal. No new grammar, Unicode whitespace category,
normalization, paragraph constructor or renderer is introduced.

### Occurrences, ownership and lifetime

Every expanded node has a result-local occurrence with parent/edge ordinal. Shared
nodes and repeated authored inputs have separate occurrences; no resolution cache
is keyed only by node identity. Context/provenance tags distinguish authored,
generated and baseline contributions. Mappings retain authored Text/fragment and
actual source ranges, or generated construction identity and Text-relative ranges.
A generated range is never an editable source range. The occurrence holds the copied
generator and reference descriptor without copying a full ancestry path per character.

Logical paragraphs have derived indexes and item/mapping ranges. Mixed/native flow
has no fabricated sole authored owner. Boundary records retain generated newline
ranges, explicit authored separator origins or adjacent-Paragraph structural evidence.
Repeated source ranges are meaningful separate occurrences, not duplicate mappings
to discard. Equal effective properties can still shape together across origin domains.

```text
immutable native value + request bindings/source/snapshot
                    | borrowed during explicit realization
                    v
realization owns typography strings/contexts + logical bytes/items/mappings
            + parent-linked occurrences + boundary evidence
                    | borrowed by ordinary typesetting/layout
                    v
             downstream result (destroy first)
```

After materialization the native value, Lua result, source and request arrays can be
destroyed. Copied authored handles/source metadata remain inspectable but never retain
or reopen a snapshot. Embedded typography retains copied source association metadata
but no snapshot pointer; authored-only traversal APIs decline it. Explicit inspection
of an authored handle needs the caller's original live snapshot. No source cursor,
snapshot/native graph pointer or VM-managed bytes survive.
All other strings/records are result-owned. The caller allocator outlives the result.

### Consumer budgets and outcomes

Authored String properties share the native decoder's per-fragment byte charge:
`max(source spelling length, decoded UTF-8 length)`, before append/validation.
Escape admission does not fabricate source reads; decoded output and actual copies
remain separate work facts. Both local properties and explicit document defaults
use this policy under the realization's inspected-byte allowance.

All limits are positive: visits, inspected/admitted byte work, produced records,
logical bytes, depth and peak allocated storage. Visits include native/authored
occurrences, fragments, binding validation, property/name inspection and quantity
expression nodes. Byte work charges generated runs, source literal/property spelling,
baseline strings and typed property strings before reading/copying them. Admission
may charge a complete bounded run before a semantic error stops partway through it;
these are work allowances, not a claim that every admitted byte reached the decoder.

The shared record allowance bounds contexts, property candidates, occurrences,
paragraphs, items, mappings and boundary records cumulatively, including staging
records later discarded. Storage charges result headers, retained vector capacities,
temporary indexes/stacks and simultaneous old/new growth. Quantity expression depth
uses the same finite depth policy. Final results retain only live result arrays;
operation-local candidate/index/stack storage is released.

Empty and nonempty exponential DAGs stop at the visit limit. No occurrence expansion
is deduplicated. Full work is proportional to actually requested occurrences/bytes;
no unrelated owner scan, whole-source copy, persistent cache or local-layout claim
is implied. These are not process-isolation or wall-clock guarantees.

Semantic outcomes distinguish unavailable reference, required document context,
unsupported content/text, inline-only violation, invalid presentation and named
resource limits. Presentation reports preserve the typography/quantity outcome and
actual authored supplier or generated occurrence. Operational allocation/association/
overflow errors leave the entire caller output unchanged. All refused staging is
released; previously published results remain immutable.

## Remaining consumers

Explicit realization delivers ordinary typography and itemization. [Document
evaluation](DOCUMENT_EVALUATION.md) drives it after explicit trust. Controlled modules,
persistent caching and inverse editing of generated output are absent; opening executes nothing.

## Registered-command provenance

An explicit command operation may attach one copied execution descriptor to its
staged builder before callback construction. Published graphs own the selected
invocation origins, evaluation identity, the selected declaration's ordinal and the copied
declared names. Each node distinguishes setup-time construction
from callback-time construction. Neither tag implies a Lua AST or writable literal
origin. Ordinary native and single-value Lua graphs have no command descriptor.

Realization copies the descriptor once and occurrence queries borrow that owned
copy. Refusal diagnostics retain scalar call/definition identities but no pointer
into destroyed staging. Source handles remain metadata. Binding fields supply the
explicit Content input ordinal needed to pair live references; no name search or
implicit snapshot retention is used.

## Frozen source assembly

`content_assembly.h` supplies the VM-independent document assembly boundary. It
borrows one checked source/snapshot and completed native values, walks reached
source/value occurrences iteratively, and suspends at an actual generic invocation.
The host supplies that invocation's completed Content and checked binding set.
No executable function is stored. A completed assembly is immutable and can be
passed to the ordinary Content realizer; both input adapters share context/property
application and the text-flow reducer.

Call values are indexed by their authored handle within this one association.
Each value owns a separate binding namespace before the local input ordinal is
looked up. References validate their entire supplier descriptor. Repeated visits
reuse the value but retain separate occurrences and receiving contexts. An active
call reentry refuses; merely seeing a previously completed call does not form a
cycle. The C supply seam can create reentry; ordinary source-descendant forwarding
cannot refer to an ancestor call without such an explicit external association.

The assembly proves exterior flow gaps between immediate authored children using
checked BODY/WHOLE extents. It streams only those gaps through the shared bounded
comment automaton and ordinary document whitespace rules. Headers, options, Text
origins and opaque payloads are excluded. Actual outside blank lines remain breaks;
a contextual call's standalone source classification is not a visual block. A
non-rendering metadata owner does not join its interior newlines to exterior bytes.
`SOURCE_TRIVIA` mappings retain actual exterior origins without fabricating a Text
handle. Generated ranges remain a separate origin domain.

Assembly charges root/child queries, binding validation/indexing, every occurrence,
exterior bytes, at most three root-preamble inspection bytes, and retained
event/index/stack capacity. An exact initial source BOM stays in root WHOLE but
outside flow/mappings; U+FEFF elsewhere is retained. `preamble_bytes` counts actual
source copies separately from exterior `gap_bytes`. Binding slots sort once and
use indexed lookup. The frozen forest deliberately stores expanded occurrences,
including empty ones, under visit/record/depth limits. It does not flatten graphs
or deduplicate output. All borrowed values and source remain alive until realization;
the detached realized result then owns its text, contexts, occurrences and per-call
generator descriptors. An operational staging failure requires destroying/rebuilding
the assembly; no partly completed assembly can be consumed as a successful result.

The optional [document coordinator](DOCUMENT_EVALUATION.md) drives this assembly with
prepared isolated command values. Final realization still executes no Lua. Whole-source
requests legitimately traverse reached source; selected-value realization retains its
existing targeted-work contract.

Detached realization occurrences explicitly mark authored invocation placements and
carry the separate call namespace that introduced an inherited Content reference.
Entering a nested call does not overwrite that supplier namespace. The optional
[evaluated preview](EVALUATED_PREVIEW.md) copies these facts into an owned inspection
snapshot without executing Lua, re-expanding graphs or granting editing permission.

## Explicit forwarding declarations

`doc.forward` imports no new visible text. It accepts only the current registered
call's direct supplied native Content value, through the checked command-binding
adapter. Its native FORWARD node has one authored child and a copied exact input
reference. Nodes, edges, visits and forward operations are charged before publication;
compaction preserves the declaration. A sequence, generated Text, presentation or
already-forwarded value refuses. Plain authored returns remain read-only. Realization
propagates forwarding occurrence metadata without a typography or shaping boundary.
The detached view counts actual supplied-root placements, including unmarked reuse,
before granting a unique lens. See [FORWARD_EDITING.md](FORWARD_EDITING.md) for the
same-Text cluster-edge scope, live revalidation and source-first edit contract.

## Generated native vocabulary

Generated Content has the structure vocabulary authored Content has: the same forms and value types,
the same declared styles and defaults, and the same layout. Each constructor takes one plain table,
with option names spelled with underscores for hyphens (`font_size = 12 * pt`).

| Lua | Fields | Source form |
| --- | --- | --- |
| `doc.heading` | `body`, optional `level` (a number, 1 by default), `id`, `numbering`, `start` | [`\heading`](LANGUAGE.md#native-headings) |
| `doc.list` | `body`, a dense sequence of `item` values; optional `kind` (`bulleted` or `numbered`), `start` (a number), `numbering` (a style's name or a format of `{n}` and `{p}`, the enclosing item's label, generated or authored; its items stand outside the index, so no heading number); else a `for: \list(kind: numbered)` style's numbering | [`\list`](LANGUAGE.md#lists) |
| `doc.item` | `body` | `\item` |
| `doc.link` | `body` and `to`: an address when it holds a colon (`'https://…'`), otherwise an id | [`\link`](LANGUAGE.md#links-and-references) |
| `doc.ref` | `to`, optional `show` (`label`, the default, `number` or `title`) | `\ref` |
| `doc.figure` | `width`, `height` (absolute Lengths), exactly one of `file` (a String: the path of an image file one of the document's `\image` pictures names) and `artwork`; optional `alt` (String), `id`, `numbering`, `start`, `caption` (a `caption` value) | [`\figure`](LANGUAGE.md#figures) |
| `doc.caption` | `body` | `\caption` |
| `doc.verb`, `doc.verbatim` | its text, a string, alone (`doc.verb('x')`), first or as `body`; never Content. Literal as a literal group is: each space exact, and in `doc.verbatim` each tab a tab and each line ending a break. A Lua string has no closer, so every byte shows: no shared indentation is left unshown | `\verb`, `\verbatim` |
| `doc.space`, `doc.newline` | `doc.space()` or `doc.space(kind)`, a name of `\space(kind)` (`thin`, `hair`, `em`, `en`, `figure`); `doc.newline()` nothing. Ordinary spaces beside them merge into them as in source | `\space`, `\newline` |
| `doc.math` | its notation, a string, alone (`doc.math('\\pi r^2')`), first or as `body`; never Content. Parsed as `\( … \)`'s, so a name maths does not have, an unclosed group or `&` outside a matrix refuses the call. One object of its line, set in the maths face; refused inside a generated heading or caption, where authored inline maths is admitted | [`\( … \)`](LANGUAGE.md#maths) |
| `doc.equation` | its notation, a string, first or as `body`, its `\\` lines and `&` alignment as in source; optional `id`, `style`, `numbering` (a format such as `'arabic'`), `start`. A block, numbered among the document's equations, authored and generated alike, and a `\ref` target | [`\equation`](LANGUAGE.md#maths) |
| `doc.nobreak` | `body`, or its body as its list (`doc.nobreak{'10', ' mm'}`) | [`\nobreak`](LANGUAGE.md#inline-and-paragraph-scope) |
| `doc.table` | `body`, a list of `row` values and at most one `caption`, first (set above the rows) or last; optional `id`, `column_widths` (a list of lengths, `doc.percent` values and `doc.fr(n)` shares), `width`, `header_rows`, `footer_rows`, `cell_inset`, `fill`, `stroke`, `corner`, `alternate_fill`, `row_rule`, `column_rule`, `header_style`, `align`, `span` (`'all'` or a number), `anchor` (`'above'`), `style`, `numbering`, `start` | [`\table`](LANGUAGE.md#tables) |
| `doc.row` | `body`, a list of its cells, each a `cell` value or the inline Content of a bare cell (a String is its text); optional `fill`, `stroke`, `min_height`, `style` | `\row` |
| `doc.cell` | `body` (Content, which may hold lists and blocks); optional `span`, `row_span`, `fill`, `stroke`, `corner`, `inset`, `vertical_align`, `rotation` (a Lua number of degrees: 0, 90, 180 or 270), `style` | `\cell` |
| `doc.block` | `body` and at least one of `style` and its composition properties, flat | [`\block`](LANGUAGE.md#inline-and-paragraph-scope) |

A table's, row's or cell's record and list values are Lua tables, read as source reads the record
or list: a paint is a colour record, `{r = 250, g = 245, b = 230}` as for `doc.format`'s `color`
(each channel a whole number from 0 to 255, as source's `(r:, g:, b:)`), or a name (`fill = 'sand'`,
`'none'`): a declared colour, gradient for a fill, or a built-in; a line is a paint's or a `\let` line's name, or a record of its parts (`{paint = 'ink',
width = 0.5 * pt, dash = {2 * pt, 1 * pt}, cap = 'round'}`); a stroke is a line or a record of edges
(`{top = 'ink', bottom = 'hairline'}`); an inset, cell inset or corner is a length or a record of its
parts (`{top_left = 2 * pt}`). Each value is kept flat, at a dotted key (`stroke.top.width`,
`column-widths.2`), so an unknown part refuses at construction and every value has the source's
admission at realization. CMYK, Lab and spot colours, tints and `dash = {}` are not spelled in Lua
(nothing in Lua spells them): name such a colour with `\let`, and leave a line solid by writing no
dash. A row's values are its cells in order: a bare
cell (a String or inline Content, never a forwarded input or a block) is set as source sets a bare
cell, an empty one as one read-only no-break space line; a `doc.cell` as a written `\cell`, except
that an empty one is that same line, where source's `\cell{}` offers a caret. A generated table counts
as a table in the evaluated index (`Table {n}`, its caption's title, listed by `\contents(\table)`),
takes the numbering, references, tags, header and footer repetition and every refusal of its source
form, located at its call ([test_generated_tables](../tests/test_generated_tables.c) compares the
PDF and facts of each against the same table written in source).

`id`, `to`, `show`, `artwork` and `style` name things, so each is the source's Symbol: a
Lua String holding that name, under the same spelling rules, since Lua has no Symbol type. In a
library, `id`, `to`, `artwork` and `style` get the qualifier its document chose, so its
Lua never spells it and its names cannot collide. A figure's `file` is a project path, the same in
a library's Lua as in the document's; nothing runs while files are located, so it names a file an
authored `\image` picture already names. Booleans are Lua booleans, numbers Lua numbers
(the nearest nine-digit decimal, as where a number meets a length), lengths exact native values,
and a string is plain text wherever Content goes (`body = "Method"`). An unknown field, a wrong value type or a form source
refuses fails at construction with its Content outcome. A declared name that does not resolve refuses
at realization.

A block's composition properties are its own keys, flat as in source (`doc.block{hyphenate = false,
word_spacing = {max = doc.percent(120)}, body = …}`): `composer`, `align`, `hyphenate`,
`objective`, `protrusion` (a Lua Boolean), and `word_spacing`, `glyph_scaling`,
`letter_spacing` (tables of `min`, `desired` and `max`) and `scoring` as nested tables. They have the source's admission
through one shared reader: an exact value outside a field's range, an unknown field or a combination
that cannot compose refuses at realization, and the value inherits exactly as a local record does.

Structure carries no edit authority. Markers, numbers and generated text are read-only, a generated
figure takes no caret and no selection, and only a body passed through `doc.forward` from an input
the current call was given stays editable, on its own proof
([FORWARD_EDITING](FORWARD_EDITING.md)). A generated list nests at most eight levels and refuses past
that. A generated heading takes an enclosing block's paragraph scope rather than a second one, and
cannot stand inside an item.

## Native heading Content

`doc.heading{level = 1, body = content}` constructs a native block
heading at exact integer level 1–6 in generated Lua Content. Source documents use
the native reserved `\heading` command instead ([LANGUAGE](LANGUAGE.md#native-headings));
the name cannot be declared. A heading owns one nonempty paragraph;
soft line breaks and inline formatting are allowed. Empty/whitespace-only,
multiple-paragraph, nested and inline-only heading realization refuse. Ordinary
limits also bound body size and wrapped lines.

The native heading paragraph has block boundaries before and after, a `for: \heading` style
when the document has one, and otherwise bold weight, the same exact size factors as source headings
(2, 3/2, 5/4, 9/8, 1, 1 of the inherited size for levels 1–6), keep-with-next and native 12pt space
before and 6pt after (through the ordinary block-spacing policy). Existing pagination can split wrapped
headings. Its `id` and `numbered` take part in the [logical order](LANGUAGE.md#generated-structure).
Generated text is read-only.
An explicitly forwarded input retains only its independently proved editing rights.
