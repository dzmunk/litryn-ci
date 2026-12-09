# Evaluated projection and native publication

`evaluated_view.h` is a private, renderer-independent projection of a completed
native realization. It owns logical UTF-8 text, typography contexts, items,
paragraphs, contributor mappings, component occurrences, selected command routes
and bound-field metadata. `document_preview.h` adapts a successful document result
to that projection; it never starts evaluation. The editor and native presentation
use this same semantic projection.

## Ownership and inspection

Construction traverses parent-linked occurrence order once, builds component preorder
intervals and associates each mapping with its nearest component. It does not walk
the Content DAG again or reconstruct paragraphs. Call records copy the called declaration
and bound fields rather than the whole registry. Nested invocations retain
separate carried-input call identities.

After construction, upstream realization/runtime objects may die. The caller's
allocator remains alive through destruction. Exact source bytes belong to a separate
source owner. Copied authored handles are descriptive metadata, not retained source
snapshots or visual editing targets.

Each view has a nonzero caller-owned, nonreused publication token. Range queries
require that token and exact logical UTF-8 boundaries in one paragraph. They return
unique outermost contributors or a bounded refusal, without allocating or publishing
a partial result. Component ancestry and geometric coverage do not grant mutation.
[NATIVE_INSPECTION](NATIVE_INSPECTION.md) and [FORWARD_EDITING](FORWARD_EDITING.md)
own the separate native interaction and forwarding proofs.

## Bounds and failures

Projection bounds copied text/metadata bytes, records, visits, depth, storage and
query candidates. Storage accounting includes old/new overlap and temporary document
adapter descriptors. Evaluation, projection, shaping and host memory are separate
scopes. Checked allocation/overflow failures preserve previous snapshots and caller
outputs. Destruction releases a fixed set of owned vectors.

The source/projection policies are explicit in `cli/preview_policy.c`. Native session
staging adds layout, outlines and complete inspection before serialization. A failed
render cannot roll back a committed source transaction. Live sessions require native
presentation; there is no logical-HTML or browser-shaped fallback.

## Native publication

`cli/evaluated_html.c` serializes the semantic snapshot together with native SVG and
its matching inspection packet. Full HTML and bounded sections share one serializer;
full output remains an independent transport/reconstruction control. The browser
uses native packet geometry for selection and caret queries, never DOM text metrics.
Its logical text transcript is read-only and is not a geometry surface.

Variable source and semantic bytes remain inert data. Source/metadata strings use
hex in JSON; packet bytes are base64 of the packet, or the bytes themselves in sections. Wide identities use
decimal strings. Fixed scripts build inspection text with DOM Text operations.
Only matching native assets may supply the inspection engine. See
[PUBLICATION_UPDATES](PUBLICATION_UPDATES.md) and [EDITOR_APP](EDITOR_APP.md) for asset,
transport, cancellation, adoption and retirement contracts.

This HTML is the editor's publication form, not final output. Final output is `litryn compile`
(PDF, SVG, facts), which refuses source-alias destinations and preserves the old destination on
failure. These checks do not claim an adversarial filesystem transaction. The
[quickstart](EDITOR_QUICKSTART.md) gives its command and explicit inputs.

## Validation

Evaluated-view tests independently check ownership, contributor/declaration provenance,
range ambiguity, quotas and allocator failure. Native HTML tests compare full and
sections output and exercise size/allocation refusal. Native paint, inspection and
browser publication tests validate exact native geometry, current authority and
retirement.
