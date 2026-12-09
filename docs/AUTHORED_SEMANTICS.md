# Authored semantic model

The public inspection contract is **22**, declared in
[authored.h](../include/litryn/authored.h). It describes the current model, not a
serialized compatibility format. Clients rebuild against current declarations and
reconstruct derived objects; result checks reject a different contract identity.
Source revision does not identify grammar or ABI compatibility.

[GRAMMAR](GRAMMAR.md) owns syntax; [FRONTEND](FRONTEND.md) owns deterministic
lowering. [AUTHORED_STORAGE](AUTHORED_STORAGE.md) and
[INCREMENTAL_AUTHORED](INCREMENTAL_AUTHORED.md) own storage and selected reuse.

## Meaning and ownership

A result has one Document with root Content, Paragraphs, Text fragments, fixed
presentation nodes, ordinary invocations, values and diagnosed recovery. The native
core forms are root document configuration, Style, Block, Heading, Code, Listing, Link, Ref,
Page-number, List, Item, Figure, Caption, Outline, Blankline, Note (`\footnote` and `\endnote`,
told apart by name), Endnotes and Anchored (an `\image`, `\group`, `\rectangle`, `\ellipse` or
`\path` written in a story's text outside a figure; written `anchor: above` it must stand alone
on its lines, else it stands in its line), all ordinary invocations with a core tag. An `\image` or `\group` written directly in a figure's body is tagged as that figure's
picture: its figure reads it, and nothing calls it or places it in a page tree. Unknown names
remain ordinary invocations. There are no quote/math, source
constructor or module payload families. A literal group input
is ordinary Content whose single Text has one `VERBATIM` fragment over the exact
payload; a literal value is a String with one literal-bytes fragment.

Values are String, Number, Boolean, Sentinel, Symbol, Record, Sequence, Content,
Unary/Binary numeric expression and Lua. Value syntax is shared; consumers admit
only their actual schema types. A Symbol is not a context lookup. Lua payload
inspection reports completeness and source origins; it has no redundant language
name or generic raw-container metadata. Explicit runtime operations are defined in
[LUA_RUNTIME](LUA_RUNTIME.md), [COMMANDS](COMMANDS.md) and
[DOCUMENT_EVALUATION](DOCUMENT_EVALUATION.md).

Entries preserve ordered positional arguments, named bindings and Content inputs.
One argument is never silently substituted for another. The Document retains all
configuration declarations and conflict diagnostics without replacing root Content.
Strong, Emphasis and Style are transparent flow owners: braces do not create
paragraph boundaries. Blankline is one explicit empty paragraph position.

Text fragments retain literal bytes, escaped punctuation, horizontal/soft whitespace,
explicit space and forced line breaks. Their source and display lengths need not
match. [WHITESPACE](WHITESPACE.md) defines normalization and exact editing rules.
Strings retain original spelling and independently validated escape/scalar information;
semantic decoding is performed by a current consumer, not by serializing the model.

## Identity and origins

SourceId is supplied by the caller for one logical source. A source association
records revision and length, not a content hash. Equal numbers alone cannot prove
that a caller supplied the correct Source object. Source compaction preserves the
association; an edit makes the old result stale for source access and editing.

Authored handles and interned-name indexes are local to a result lifetime. Reused
immutable records do not grant persistent public identity. Result metadata can
outlive its CST and Source; reading source-backed values requires the matching live
Source. No borrowed piece pointers or implicitly retained source snapshots exist.

Origins record source entry, byte range, role and optional ordered occurrence.
Whole envelopes can overlap descendant origins; only lexical/CST leaves partition
source. Noncontiguous text meaning uses ordered fragments, never invented payload
ranges. Empty Content/payloads and missing syntax retain distinct zero-width origins.
Names, operators, values, arguments, bodies, payloads, delimiters, grouping and
insertion locations identify actual bytes. Generated content has runtime provenance,
not fake authored origins or inverse-edit permission.

## Errors and commitment

Malformed source normally lowers successfully into a diagnosed result. Missing
nodes, invalid values and issues preserve ownership and source editability. Missing
syntax is distinct from an invalid but closed descendant. Operational failure
(allocation, overflow, stale association or internal bounds) publishes no partial
result. The caller allocator remains valid through destruction.

Model inspection grants no permission to edit. Source planning validates exact
current ownership, schema and Unicode boundaries. The native session reserves
history/projection before an atomic source commit; rendering can fail independently.
Full lowering and full reconstruction remain independent references for incremental
storage and selected publication paths.
