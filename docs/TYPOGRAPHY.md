# Resolved typography requests

The private core `typography` module derives immutable typography requests from a
current authored snapshot and an explicit complete caller baseline. Explicit native
Content realization uses the same property application/inheritance machinery through
its typed input adapter; see [CONTENT_VALUES.md](CONTENT_VALUES.md#explicit-realization). It is the first
resolved property layer, independent of the restricted editing profile/EditorView.
It chooses no fonts, shapes no text and produces no layout coordinates.

## Closed schema

All six properties inherit through semantic containment. Authored document fields
are inside the configuration's `style` Record, never direct document options:

| Property | Resolved request | Authored source |
| --- | --- | --- |
| FONT_FAMILY | Nonempty decoded UTF-8 family name | Style option / document style field `font-family: String` |
| FONT_SIZE | Positive exact absolute Length, em zero | Style option / document style field `font-size: quantity-expression` |
| LANGUAGE | ASCII language request | Style option / document style field `language: String` or unqualified Symbol |
| FONT_WEIGHT | NORMAL or BOLD | Strong; Style option / document style field `font-weight: 400` or `700` |
| FONT_STYLE | NORMAL or ITALIC | Emphasis; Style option / document style field `italic: Boolean` |

The baseline supplies all six values plus a caller-defined baseline identity. There
is no built-in aesthetic family, size or language. The core never consults OS locale,
font availability or global defaults. A family is a request, not a font-file handle.

Family names preserve decoded bytes without trimming, case folding or Unicode
normalization. Empty names, invalid UTF-8, invalid Unicode scalar escapes, C0 controls
and DEL refuse. String decoding uses the existing authored literal/known-escape/
Unicode-escape fragments and retains their supplying expression provenance.

Language accepts an initial ASCII alphabetic subtag of 1–8 characters followed
by zero or more hyphen-separated ASCII alphanumeric subtags of 1–8 characters.
It lowercases ASCII letters deterministically; it does not implement full BCP-47,
registry validation, alias substitution, OS lookup or language inference. Thus
`en-US` becomes the request `en-us` while its original spelling remains inspectable.
The caller may explicitly choose `und` as baseline; Litryn does not invent it.

## Authored scope and admission

Supported extents are the root Content, ordinary Paragraphs, Text,
canonical unconfigured Strong/Emphasis/Strike, and unqualified core Style. Style must
have exactly one complete Content input, plus only
the direct bindings in the table. Its `font-weight` (400 or 700) and `italic` fields use the
existing formatting contract.

Unknown Style bindings (including future properties) return UNSUPPORTED_PROPERTY_VALUE.
Positional, qualified, missing-body, malformed or otherwise unproved
Style shapes refuse. Duplicate contributions to the same property are ambiguous even
when their values are equal. All four presentation wrappers support several logical
Paragraphs, including crossings with surrounding prose. Contexts follow authored
ownership and remain active across ParagraphSeparator nodes; no sibling state leaks. Unsupported
selected owners such as generic constructs and declarations
return INVALID_AUTHORED_STRUCTURE. The projection does not skip them or fabricate
font requests. Existing authored Text atoms, including explicit/folded spaces,
escaped punctuation and HardBreak, retain their atom/origin relationships.

The resolver starts at the selected story's body, or the root Content when no graph is
supplied. It queries the root configuration
summary and checked reference once, independently of the declaration's source
position. Absent/empty configuration and an empty `style: ()` Record inherit the
caller baseline. The shared outer configuration collector accepts `style`, `composition` and `reading-order`.
Typography consumes only `style`. Its FIELD Bindings use the
same property collector and evaluator as local Style's ARGUMENT Bindings. Other
outer options return UNSUPPORTED_PROPERTY_VALUE;
they are retained by lowering but are not silently skipped by this consumer.
A Sequence (`style: ()`), String or Content has the wrong type. Lua, references and
Lua values are not admitted by these literal schemas. Invalid/conflicting root
configuration returns a structural refusal; no partial result is published.

Defaults are resolved on the actual root Content context, with baseline context
zero as parent. They apply before walking any selected ancestry or content, even
when the selected subtree overrides them. Configuration contributes no Text,
fragments or extra context edges. Neither document position nor traversal order
changes defaults. Themes, rules and token resolution remain pending.

## Collection, precedence and inheritance

Collection reads current semantic owner shape, direct binding names and supplying
handles into a temporary candidate list. It does not evaluate property values or
select fonts. Winner selection separately compares explicit ranks for each property:

1. engine defaults;
2. theme defaults;
3. document defaults;
4. enclosing style scopes;
5. semantic target rules;
6. named styles;
8. local explicit overrides.

Caller baseline rank 1, document-default rank 3, named style rank 6 and local presentation
rank 8 supply values. Other ranks remain reserved semantic positions, not implemented contribution
sources or an extension callback mechanism. Equal highest-ranked local contributions
conflict; source order and CSS specificity never break ties.

Each extent first receives its immutable parent request. Its local winner, if any,
replaces that property's inherited value. Inheritance is a fallback relationship,
not a second local rank-8 candidate: an inner explicit scope can override its parent
without conflicting. Omitted properties retain the parent supplier/rank and an
explicit inherited link. Nested Strong/Emphasis are idempotent; leaving an
extent uses the parent's context, so sibling formatting cannot leak. Boolean false
can reset Strong/Emphasis in a Style.

Only winning values are decoded/evaluated. Losers are not permanently stored;
current source-backed owner/binding identities support later explanation queries.

## Font size and exact context

An authored font size must evaluate to Length using [QUANTITIES.md](QUANTITIES.md).
Scalar, Ratio and Relative are type errors. Reference candidates and Lua remain
unsupported; unknown units remain unsupported, and unsupported contextual units or
context-dependent quotients produce QUANTITY_CONTEXT_ERROR with the quantity outcome.

`litryn_quantity_resolve_em` is the narrow private materialization helper:

```text
absolute + em_coefficient × inherited_absolute_font_size
```

It reuses quantity arithmetic; it exposes no rational implementation helpers. The
basis must already have zero em. Arithmetic retains the evaluator's bounded exact
operation semantics: overflow is explicit, with no floating point or layout rounding.
The helper permits zero/negative results for other future consumers; typography then
requires a positive font size. At the Document root the basis is the validated
absolute baseline size. A local value never supplies its own em basis.

For a 12pt parent, `1em` resolves to 12pt, `1.5em` to 18pt, and `6pt + 0.5em` to 12pt.
A nested 0.5em Style resolves against its already resolved parent, not against the
original document baseline. `rem` remains unsupported. With a 10pt baseline,
document `1.2em`, local `1.5em`
and nested `0.5em` resolve to 12pt, 18pt and 9pt, returning to 12pt outside.
With a 20pt baseline they resolve to 24pt, 36pt and 18pt, returning to 24pt.
Every request validates the complete baseline and resolves the default exactly once.

## Immutable output and provenance

The opaque result owns a compact vector of semantic contexts, a vector of fragment
records and a decoded family/language byte pool. Contexts have result-local IDs;
inherited strings share byte-pool ranges. There is no per-character allocation,
hash-consing, global interning, font resource or persistent resolver cache.

Each property carries an explicit authored/generated/baseline owner tag and records
route (baseline/direct-at-owner/inherited), ultimate contribution kind,
winning rank, supplier/value handles and actual whole value origin where source-backed.
Inherited properties link to the immediate parent context while retaining the ultimate
supplier. An authored font size also records its parent basis context. Baseline provenance
uses the caller's explicit baseline identity and no fabricated source origin.
The LOCAL route means a direct contribution at the context owner; it is distinct
from rank. Document contributions have their own DOCUMENT_CONTRIBUTION identity
at rank 3 and retain configuration, style Binding, Record, property Binding and
value handles. Inherited uses preserve that supplier path and link to the immediate
parent. Non-document contributions have null configuration-path handles.
Thus baseline 12pt, document `12pt`, document `1.2em` from 10pt and local `12pt`
remain distinguishable despite equal values. Authored inspection stays at contract
15; only this private resolved provenance/work surface changes.

Each projected fragment copies its authored Text owner/index, authored atom/origins,
logical UTF-8 offset/length within that Text and typography context ID. Document text
is not copied. The semantic itemizer consumes the source-backed atom relationship; this
module produces neither glyph runs nor a document-wide flattened text/style map.

The result borrows the authored result's identity: callers keep it alive until
resolved result destruction. All records/strings are result-owned; no CST, source
piece, input path, baseline string or evaluation-stack pointer survives. Source bytes
are needed again only by a later consumer materializing source-backed Text; that
consumer must validate the recorded SourceId/revision/length association. Compaction
at the same revision is compatible. SourceId-to-object binding remains caller-owned,
just as in authored queries and quantity evaluation.

## Requested subtree and work

Public authored queries have no parent lookup. A private request therefore supplies
an indexed ownership path from the root Content to its desired subtree. The resolver
verifies each child edge or Style CONTENT_ARGUMENT entry and resolves only those ancestors before
walking the selected subtree iteratively. It never guesses ancestry from source offsets,
scans unrelated siblings, or creates a document-wide parent index. Invalid supplied
path indexes are operational argument errors. A zero-length path requests the complete
root Content; unsupported owners within that requested scope then refuse normally.

Counters separate ancestry edges, semantic nodes, candidates, contexts, fragments,
source spelling/Text bytes, quantity nodes/spelling bytes, configuration queries/options,
property Bindings, name queries and decoded bytes (including baseline strings).
Fixture construction and lowering are excluded. The maintained target witness reports 6 nodes, 3 candidates,
7 contexts and 1 fragment, 25 source bytes plus 1 quantity node/5 spelling bytes,
and 15 allocation attempts, unchanged for 0/100/1000 unrelated Paragraphs on each side
on canonical and reusable authored storage. These are structural work assertions,
not timing promises or a publication optimization. The configured witness, including
mixed default-size arithmetic and a local em override, records one configuration
query/option, four property Bindings, six names, 36 decoded bytes, five nodes, six
contexts, 64 source bytes, four quantity nodes and 18 allocations. These counts are
identical for 0/100/1000 unrelated owners and configuration before/between/after them,
on canonical and reusable storage. Unrelated unsupported owners are not visited.
The separate field-count witness visits 1/32/1024 Bindings once, with 2/33/1025
name queries. Long unsupported names are rejected from their measured extent
without copying the whole spelling. Configuration source changes currently take
authored full-lowering fallback; a
fresh resolver call is required after each publication. There is no resolver cache.

## Failures and pending consumers

Semantic outcomes are RESOLVED, INVALID_PROPERTY_VALUE, PROPERTY_TYPE_ERROR,
AMBIGUOUS_CONTRIBUTION, UNSUPPORTED_PROPERTY_VALUE, QUANTITY_CONTEXT_ERROR,
OVERFLOW and INVALID_AUTHORED_STRUCTURE. Semantic refusal publishes a diagnostic
and no partial result. Operational allocation/query/association errors leave the
caller's entire output untouched. All storage uses the supplied allocator and is
released on failure; source/authored inputs remain immutable.

Full themes/tokens/rules, Lua, dependency scheduling, cross-source
resolution and editor style mutation remain pending. Font discovery and figure layout remain pending (maths: [LANGUAGE](LANGUAGE.md#maths)); downstream text-layout
services are documented separately. [Paragraph itemization](TEXT_ITEMIZATION.md) consumes typography and
owns normalized logical UTF-8 with many-to-one source mappings. EditorView remains
an independent source-editing presentation and does not consume resolved document
font choices or turn default weight into local Strong marks.

The optional [typesetting service](TYPESETTING.md) consumes these requests via
itemization. Its shape key compares family, exact size, language, weight and style
values, excluding provenance identity. Equal values from different
contexts can shape together; the provenance-bearing context remains available through
itemization. No font lookup or typesetting dependency enters typography itself.

## Automatic hyphenation language authority

[Hyphenation discovery](HYPHENATION.md) compares the normalized resolved language
bytes attached to positive-byte itemization contexts. Equal values coalesce despite
different typography/source identities, family, size, weight or style.
Language changes split provider spans, as do Paragraphs and HardBreaks. No script,
font or ambient locale guesses a language. Providers own word rules, case policy
and minima; the typography resolver does not load patterns or discover candidates.

## Native Content adapter

The operation-local builder admits typed native Style values without synthesizing
Bindings. Shared candidate selection and application preserve rank 8, explicit false,
fixed wrapper identities, and exact parent-em resolution. Generated supplier provenance
contains occurrence/construction identity and property ordinal; authored suppliers keep
their real handles/origins. Root defaults remain rank 3 with baseline rank 1. A shared
native node visited under different parents produces distinct contexts and em bases.

The explicit consumer initializes defaults from the indexed root summary before any
selected reference, without resolving unrelated children. Forwarding inherits receiving
presentation, not the original external ancestor chain. Native result contexts do not
claim authored containment. `litryn_typography_source` refuses a generated-only result;
ordinary authored itemization is not a way to reinterpret native contexts as source.
Realization owns its typography and itemization together and detaches the staging
snapshot pointer before publication. Source metadata remains copied; authored handle
inspection requires the caller's original live snapshot, supplied separately. No generated font choice or default becomes an
EditorView mark or writable source origin.

## Receiving contexts in explicit documents

The optional [document operation](DOCUMENT_EVALUATION.md) validates the baseline and
root configuration before executing callbacks. Frozen assembly then enters one root
default context through the shared builder. Call values inherit each occurrence's
receiving context; source and generated local contributions apply normally, with
exact immediate-parent em bases. Callback execution has no ambient font/context read.
Ordinary typography remains non-executing and computed properties remain unsupported.

## Root configuration dispatch

The shared core document_config collector admits only `style`, `composition` and `reading-order`,
in any order. Typography owns style properties; page geometry belongs to the publishing graph.
Unknown outer
fields still refuse. Standalone typography acquires no layout dependency. The exact
page schema and native quantization are in [PAGE_LAYOUT](PAGE_LAYOUT.md).

## Document policy integration

The document-default language settings query uses the same native language normalization
and validation as typography, without Lua or layout. It owns at most 255 copied UTF-8
bytes and projected provenance; longer valid tags remain renderable but unavailable to
this bounded settings view. Local language suppliers retain their existing inheritance.

The owning source/profile contract and remaining acceptance are in
[EDITOR_TYPOGRAPHY](EDITOR_TYPOGRAPHY.md).
