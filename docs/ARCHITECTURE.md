# Architecture

Litryn has one authoritative byte source and journal. The browser is a projection
and input adapter; native services own semantics, layout and edit admission.

```text
source bytes + reversible journal
        |
 lossless tokens / CST -> authored storage
        |                     |
 source planning        explicit trusted evaluation
        |                     |
 atomic commit          generated/authored Content
        |                     |
 source projection      typography / shaping / composition
        |
                  pagination / glyph display / inspection
        |
                 current publication-bound editing authority
```

## Source and commitment

`source.c` owns persistent bytes; transactions preserve BOM, arbitrary bytes and
unedited line endings. Tokens partition those bytes exactly. CST and authored
records retain origins rather than becoming a second source serialization.
Owner-local revisions reject stale edits and overflow.

`editor_session.c` owns the application commitment boundary over `live_session.c`.
It stages plans and reserves journal/projection state before source commitment.
Failed transactions are unobservable. A planned commitment (a paragraph style or
composition change, a page reorder, a Layers tree action, a structural command:
`litryn_live_apply_planned`) never writes source that does not parse. What its edits
make of the tokens, the syntax and the authored result is read before commitment, by
the incremental update a commitment makes (`litryn_planned_revision_make`), and refused
when it holds more syntax diagnostics or lowering issues than the current revision. The
source stands at the edits' revision only while that is read. The commitment then takes
what was read, so an edit is parsed once. A revision that cannot be updated is read whole
instead, as its commitment reads it; under verification every plan is, for comparison.
Enter and every edit over a selection are read so too. Source typing, Open and Undo keep
whatever bytes they write; visual typing and keys at a caret, and the marks, rely on
their planners' own boundary proofs. After commitment, a
derived render may fail without rolling back source or losing Undo history. Receipt
replay returns the original outcome for an identical command identity; changed duplicate
payloads and evicted identities are refused.

Source and supported visual commands use the same journal. CodeMirror owns only
a projection, selections and transient composition. Preedit never mutates source.
No geometry, provenance, source offset or retained paint alone grants mutation.
See [EDITING](EDITING.md) and [EDITOR_APP](EDITOR_APP.md#input).

## Derived owners

Parsing/lowering do not execute Lua. Explicit evaluation creates bounded owned
Content and records authored versus generated provenance. A `\command` implemented in Lua
runs in the optional runtime; a native value function (`value:`) is computed natively, needing
no trust.
Generated output can expose proved forwarded input, while otherwise remaining read-only.
[SCRIPTING](SCRIPTING.md) owns these contracts.

Typography resolves current source settings into a store each resolution builds afresh, its
strings held once each at offsets its content determines. Shaping, line breaking, paragraph
selection, reconstruction, page placement and glyph display use native quantities
and immutable font identity. The browser never substitutes text metrics.
[TEXT_COMPOSITION](TEXT_COMPOSITION.md), [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)
and [PUBLISHING](PUBLISHING.md) describe those algorithms.

Editing and output compose every story with the document's authored paragraph
or line policy; there is one composition model and no separate final-layout step.
Exact dependency matches may retain selected inline plans, but all mappings,
placement and edit authority are rebuilt. Full recomputation, exhaustive selection
and cache-off controls remain independent checks; candidate-score caching is
absent. See [PUBLISHING](PUBLISHING.md) and [TEXT_COMPOSITION](TEXT_COMPOSITION.md#reuse).

The current authored model is contract 26. It contains prose (with scripts and inline maths),
presentation, the native structural vocabulary (heading, block, list, link, ref, verb, verbatim,
figure, table, notes, contents, equation, page number and count, anchored objects), values,
commands and Lua, with no source-constructor families. Literal groups lower to Content with one
verbatim Text, a `\verbatim`'s with one for each line, or to a String value.
Live sessions always use native presentation; no browser-shaped preview exists.

## Publication

The native worker emits bounded sections containing body, snapshot and packet.
The Node host validates framing, serves immutable artifact identities and enforces
one writer. The browser stages a complete inspection reader as a new generation of the
session's reader module, checks current identity, then adopts it. Every query names its
generation, so cancelled, stale or failed preparations cannot revive old interaction
authority. Exact SVG reuse retains paint only, never an old generation.
[PUBLISHING](PUBLISHING.md#update-transport) defines transfer admission.

The Wasm bridge owns the reader's live generations; retiring one is terminal for it.
Publications arrive as [publication packets](OUTPUT.md#publication-packet-version-23), a unit per
page and line; a reader takes a page whose units it has from the generation it loaded last, and what
it holds is what a complete load would.
The reader's interface version ([OUTPUT](OUTPUT.md#read-only-wasm-and-transport)) and the app
wire must match their producers.

## Memory and boundaries

The portable C17 core has no C++, mutable globals, OS/graphics/network API or
mandatory external dependency. Caller allocators own memory. No fixed ceiling refuses a
document: the memory the platform has is the bound, met by a clean refusal
([DEVELOPMENT](DEVELOPMENT.md#no-artificial-limits)); failure cleanup must leave prior state valid. Private
interfaces remain private, including the application session API.

Optional archives add Unicode editing and layout; native hosts own process/I/O,
font resources, runtime consent and transport. The browser owns UI/input lifecycle,
not a second native journal. [DEVELOPMENT](DEVELOPMENT.md) maps concrete targets.

Lossless recovery, malformed-input tests, allocator sweeps, numerical/reference
oracles, Unicode conformance, stale-authority refusals and replay checks protect
different failure modes. They are not interchangeable green counts.
