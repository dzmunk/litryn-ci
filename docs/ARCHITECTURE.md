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
Failed transactions are unobservable. After commitment, a derived render may fail
without rolling back source or losing Undo history. Receipt replay returns the
original outcome for an identical command identity; changed duplicate payloads
and evicted identities are refused.

Source and supported visual commands use the same journal. CodeMirror owns only
a projection, selections and transient composition. Preedit never mutates source.
No geometry, provenance, source offset or retained paint alone grants mutation.
See [EDITING_CONTRACT](EDITING_CONTRACT.md), [EDITOR_APP](EDITOR_APP.md) and
[INPUT_TRANSPORT](INPUT_TRANSPORT.md).

## Derived owners

Parsing/lowering do not execute Lua. Explicit evaluation creates bounded owned
Content and records authored versus generated provenance. Registered commands are
resolved by the optional runtime; there is no native token registry.
Generated output can expose proved forwarded input, while otherwise remaining read-only.
[COMMANDS](COMMANDS.md), [CONTENT_VALUES](CONTENT_VALUES.md) and
[DOCUMENT_EVALUATION](DOCUMENT_EVALUATION.md) own these contracts.

Typography resolves current source settings. Shaping, line breaking, paragraph
selection, reconstruction, page placement and glyph display use native quantities
and immutable font identity. The browser never substitutes text metrics.
[TYPESETTING](TYPESETTING.md), [PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md)
and [PAGE_LAYOUT](PAGE_LAYOUT.md) describe those algorithms.

Editing and output compose every story with the document's authored paragraph
or line policy; there is one composition model and no separate final-layout step.
Exact dependency matches may retain selected inline plans, but all mappings,
placement and edit authority are rebuilt. Full recomputation, exhaustive selection
and cache-off controls remain independent checks; candidate-score caching is
absent. See [AUTHORING](AUTHORING.md) and [EDITOR_PROSE](EDITOR_PROSE.md).

The current authored model is contract 23. It contains prose, presentation, the native
structural vocabulary (heading, list, link, ref, code, listing, figure, table, outline, page-number),
values, commands and Lua, with no math or source-constructor families. Literal groups lower to Content with one verbatim Text
fragment, or to a String value.
Live sessions always use native presentation; no browser-shaped preview exists.

## Publication

The native worker emits bounded sections containing body, snapshot and packet.
The Node host validates framing, serves immutable artifact identities and enforces
one writer. The browser stages a complete inspection reader as a new generation of the
session's reader module, checks current identity, then adopts it. Every query names its
generation, so cancelled, stale or failed preparations cannot revive old interaction
authority. Exact SVG reuse retains paint only, never an old generation.
[PUBLICATION_UPDATES](PUBLICATION_UPDATES.md) defines transfer admission.

The Wasm bridge owns the reader's live generations; retiring one is terminal for it.
Publications arrive as packet v17, flattened to v15 before decoding; bridge ABI14 and the app wire must match their
producers. There is no regional envelope or preparation-worker path.

## Memory and boundaries

The portable C17 core has no C++, mutable globals, OS/graphics/network API or
mandatory external dependency. Caller allocators own memory. Quotas bound records,
work and retained bytes; failure cleanup must leave prior state valid. Private
interfaces remain private, including the application session API.

Optional archives add Unicode editing and layout; native hosts own process/I/O,
font resources, runtime consent and transport. The browser owns UI/input lifecycle,
not a second native journal. [DEVELOPMENT](DEVELOPMENT.md) maps concrete targets.

Lossless recovery, malformed-input tests, allocator sweeps, numerical/reference
oracles, Unicode conformance, stale-authority refusals and replay checks protect
different failure modes. They are not interchangeable green counts.
