# Semantic Paragraph itemization

The private core `text_itemize` module materializes supported resolved Paragraphs
into owned logical UTF-8, semantic items and many-to-one provenance mappings.
The same operation-local reducer serves explicit native Content realization;
its adapters provide generated contributions and checked authored references. It reads
immutable typography/authored queries and current source spans. It never consumes
the editing profile, EditorView, browser text, font resources or layout geometry.

## Input and Paragraph ownership

`litryn_text_itemize` accepts a caller allocator, source, SourceId and immutable
`litryn_typography_result`. SourceId/revision/length are checked against the authored
association before source reading. As in typography and authored queries, the caller
owns the SourceId-to-object binding: nominally identical metadata is not a content
hash or independent source-object identity. Rebinding a live SourceId to unrelated
bytes violates that contract. Changed revisions and wrong IDs/lengths reject;
same-revision source compaction is valid.

The resolver's context graph supplies checked semantic ancestry. The itemizer walks
its ordered contexts with an explicit stack and consumes the corresponding fragment
stream once. It never searches unrelated body owners or constructs a document-wide
parent map. An authored Paragraph is a source flow owner, not necessarily one
logical Paragraph. The common traversal consumes presentation context entry/exit,
Text and ParagraphSeparator events. Separators close the current logical record
without closing presentation contexts; later text opens the next. Empty flow
creates no persistent empty Paragraph. Multiple records may reference one source
owner, with independent item/mapping ranges, never fabricated contiguous origins.
Supported document defaults arrive through the root typography context. Configuration
and its property Record contribute no logical bytes, items or source mappings.
All four wrappers are transparent to whitespace collapse. Context child counts
verify complete flow coverage.
A typography projection containing only part of a Paragraph returns
`INCOMPLETE_PARAGRAPH`; its selection boundary cannot become a false Paragraph edge.
A targeted complete Paragraph and the complete supported body both work. An empty
body produces an empty result. Typography's existing owner admission remains intact;
this does not add marker, generic construct or other typography support.

## Logical bytes and semantic items

All logical coordinates are **result-global UTF-8 byte offsets**. Each Paragraph
records its byte, item and mapping ranges and actual authored owner/context identity.
Paragraph boundaries are records, not inserted separator bytes between Paragraphs.

| Item | Logical contribution |
| --- | --- |
| TEXT | Valid literal UTF-8 or the encoded scalar of an authored escape |
| ORDINARY_SPACE | One U+0020 for an interior ordinary sequence |
| EXPLICIT_SPACE | One U+0020 for each valid explicit-space command |
| HARD_BREAK | One U+000A for each valid newline command |
| SUPPRESSED_ORDINARY | Zero bytes at the recorded logical boundary |

[WHITESPACE.md](WHITESPACE.md) remains the semantic authority. Ordinary ASCII spaces
and tabs inside LiteralBytes are scanned, not assumed to be plain text. They join
HorizontalWhitespace and SoftWhitespace into ordinary sequences. A Verbatim
literal-group fragment is scanned the same way, except that its LF and CR bytes also
join ordinary sequences. LF, CRLF and CR
soft continuations become separators, never forced breaks. Strong/Emphasis
are transparent to collapse. Style entry/exit preserves ordinary sequences without
creating a new edge inside an enclosing Paragraph. Sequences touching a true
Paragraph edge or HardBreak are suppressed, including across fixed formatting.
Suppression records distinguish Paragraph start/end and HardBreak; when both ends
apply, the preceding edge is recorded. Explicit spaces survive all these edges and
separate ordinary sequences. Consecutive HardBreaks remain distinct.

For example, `Hello \strong{ world}` emits `Hello world`; the outside ordinary
space supplies the emitted separator's typography. `a \format{ b} c` emits `a b c`:
Style preserves the collapsed sequence and all its mapping pieces. `a   \newline   b` emits
`a\nb`, retaining two suppressed ordinary items and a distinct break item.
Structural trivia outside authored Text is not promoted into a mapping contribution.
Comments contribute neither bytes nor mappings. A comment opens only at a line
prefix, so the preceding line ending still separates words: `some` + newline +
`-- note` + newline + `thing` emits `some thing`, with the fragments on either side keeping
distinct source origins. Hidden source that joins one grapheme, such as
`e\format{}́`, keeps one downstream grapheme with two source mappings; no fabricated
contiguous origin spans the hidden bytes. A short comment leaves its outside
newline to supply normal soft separation.

Literal source spans pass through the shared strict UTF-8 decoder, including bytes
split across source pieces. Invalid, overlong, surrogate or incomplete sequences
refuse without replacement characters. Authored scalar atoms must be legal Unicode
scalars and match their fixed space/break kind. No NFC/NFD normalization, case folding,
bidi reordering, script classification or grapheme segmentation takes place. Logical
combining sequences, emoji and mixed-direction text retain their actual scalar order.

## Mapping and typography

Every item owns an ordered range of mapping pieces. Every piece identifies:

- actual authored Text owner and fragment index;
- actual source origin, clipped to the consumed subrange for LiteralBytes;
- that contribution's resolved typography context;
- logical byte range and semantic role.

Multiple pieces can map to the same emitted one-byte ordinary separator. No fabricated
origin bridges formatting syntax. Suppressed pieces map to a zero-length boundary.
An escape maps its complete source spelling to its actual scalar's UTF-8 encoding.
Every authored Text fragment's bytes are covered once; source trivia/envelopes outside
those fragments are not Text. The result's SourceId/revision/length gives source
association, and the borrowed typography/authored identity gives handle association.

The first ordinary contribution supplies its group's item context; subsequent pieces
retain their own contexts. TEXT pieces are coalesced only within a contiguous part of
the same fragment so source storage fragmentation does not change item/mapping shape.
No mappings define visual caret stops, hit testing or editing admission.

**Neither authored-fragment nor typography-context identity is a shaping boundary.**
The continuous owned Paragraph bytes allow shaping across compatible properties
while retaining separate provenance. Family, size, language, weight and style may
affect shaping/font selection. Provenance-only
context changes must not force separate shaping calls.

## Ownership, failures and work

The opaque result owns its UTF-8 buffer and dense Paragraph/item/mapping vectors.
Its query returns borrowed read-only arrays valid until result destruction. It borrows
only typography, which borrows authored identity:

```text
itemization lifetime ≤ typography lifetime ≤ authored lifetime
```

Source, token stream and CST can be destroyed after construction. No cursor, piece,
input-path or temporary-stack pointer survives. All allocation is caller controlled.
No cache, interning, process initialization, source mutation or source-edit plan exists.

`ITEMIZED` publishes a complete result. Semantic `INVALID_UTF8`, `INVALID_STRUCTURE`
and `INCOMPLETE_PARAGRAPH` publish a diagnostic and no result. Operational errors leave
the complete caller output untouched. All failed staging storage is freed.

Work is O(selected resolved contexts/fragments + materialized literal bytes + mapping
pieces). Counters expose Paragraphs, contexts, fragments, actual source spans/bytes,
logical bytes, items, mapping pieces and stack peak. Atom origins are metadata, not
copied command spellings. Full-body queries naturally scale with the requested body;
targeted queries do not inspect unrelated Paragraphs. The maintained canonical/reusable
witness with 0/100/1000 unrelated Paragraphs on each side inspects 6 contexts and 7
fragments, reads 7 literal bytes, emits 7 logical bytes, 8 items and 9 pieces, uses
stack peak 4 and 18 allocation attempts. Source fragmentation may increase span visits,
never semantic output. No wall-clock timing guarantee is made.

## Consumer: Unicode, font fallback and shaping

No fonts, glyphs, bidi/script analysis, shaping or layout are implemented here. The
[optional typesetting service](TYPESETTING.md) receives continuous logical Paragraph UTF-8, item/mapping ranges,
resolved typography/language requests, and caller font/shaper callbacks. It performs
Unicode bidi/script/grapheme analysis and produces glyph IDs, advances, offsets, font identity and clusters
referencing **logical itemization UTF-8 ranges**, not source byte guesses:

```text
glyph cluster → logical itemization range → mapping pieces → occurrence → authored/generated supplier
```

Mapping pieces retain the path through typography contexts to winning property
provenance. Geometry and fixed-point layout rounding belong to later layers. The
current EditorView remains an independent editing presentation and a test-only
logical-text oracle over their overlapping domain.

## Explicit native realization input

[Content realization](CONTENT_VALUES.md#explicit-realization) supplies transparent
entry/exit contexts, literal/atom contributions and real paragraph boundary evidence
to the same paragraph and whitespace reducer. Generated text recognition handles
soft/blank LF/CRLF/CR across Text and wrapper boundaries; it never scans markup.
Authored paragraph topology and atoms remain authoritative at input seams.

Mappings have explicit owner-domain/occurrence tags. Authored origin fields apply
only to authored contributions; generated Text-relative ranges apply only to generated
ones. Every repeated occurrence preserves its mappings, including suppressed spaces.
Boundary evidence is separate from logical bytes. Native/mixed logical paragraphs are
derived records without a fabricated sole source owner. `has_source` describes an
optional bound source association, not the provenance of every byte.

The realized result owns the itemization and typography; typesetting borrows them.
Source/native graph/request arrays may die after materialization. Authored handles
remain metadata and require a live matching snapshot for explicit source inspection.
No edit planner consumes generated offsets. The restricted EditorView is unchanged.

## Frozen document contributions

The shared flow reducer accepts a frozen source/value occurrence forest from the
[explicit document service](DOCUMENT_EVALUATION.md). `SOURCE_TRIVIA` identifies proven
exterior source whitespace with actual origin ranges and no fabricated Text handle.
Generated offsets retain their separate domain. A mixed paragraph has a derived
identity, not one guessed authored owner; repeated supplier ranges retain distinct
occurrences. Per-call namespaces survive in realization provenance. Font shaping
still groups by effective typography, never merely by call or origin boundary.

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
Edge Enter uses persistent markers. Marker
Enter/typing/directional correction reuse scoped source planners; LF/CRLF/CR belongs
to the native session. Initially empty `{}` and vacant-gap carets remain unsupported.
See [FORWARD_EDITING.md](FORWARD_EDITING.md) for authority and relocation.
