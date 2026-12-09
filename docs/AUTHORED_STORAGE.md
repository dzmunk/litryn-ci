# Authored storage

[AUTHORED_SEMANTICS](AUTHORED_SEMANTICS.md) defines the public model and contract
identity; [FRONTEND](FRONTEND.md) owns lowering. This document describes its physical
storage. Storage never evaluates code, resolves commands or grants editing authority.

## Immutable results

A result owns its SourceSet, contract version, Document root, semantic records,
relations, origins, issues, names and fragments. Public handles are local to that
result. It retains no source-piece, token, CST, builder or caller-descriptor pointer.
Source-backed queries require matching SourceId, revision and length; same-revision
source compaction is valid. SourceId is a caller-assigned nonzero identity, not an
address or offset.

Common node headers hold kind/flags, a payload-family index and ordered ranges for
children, entries, references, origins and issues. Separate dense tables store
Document, Text, String, Lua, invocation, binding, number, scalar, named value,
expression, Missing and Invalid payloads. Plain structural nodes need no payload.
Text/String use fragment ranges; qualified names use segment ranges. There is no
maximum-sized payload union or allocation per node.

Children and labeled entries are ownership edges. References, including the
Document's body projection, do not confer ownership. The invariant checker proves
one-parent ownership, acyclicity, valid references, payload consistency and complete
bounds. Content values own one Content child. Root configuration never replaces
that root Content.

## Full construction and independent checking

The private builder uses checked staging vectors and postorder targets. Failure is
sticky and safely destructible. Finalization validates the root and SourceSet,
allocates separate 128-entry table blocks, copies staging records, checks the result,
and assigns the output only after success. No staged pointer escapes.

The flat backend is the independent full-lowering oracle. Handle and ordinal queries
use fixed-block directories; byte copies use Source's range accessor. Publication
and destruction visit allocated records/blocks. Full invariant checking is linear
in records and edges, with pairwise SourceSet identity checks.

Logical comparison maps ownership correspondences and compares payloads, references,
expanded origins and issues. It deliberately ignores handle numbering, table order,
allocation history and block placement. A reusable result cannot validate itself
merely by comparing its own physical representation.

## Origins and reusable storage

An origin group identifies a SourceSet entry, base offset and bounded extent.
Origin records store relative offset, length, role and occurrence. Public queries
expand these into current source ranges with checked arithmetic. Missing nodes use
explicit zero-width insertion origins. These locations are not persistent anchors.

Flat lowering uses a source-wide group. The reusable backend regroups origins by
Content owner, retains immutable pages and uses an ordered placement index. Local
updates replace complete proved owners; untouched records and origin groups may
remain shared. Retired locators cannot become new authority. General nested-owner
edits can fall back to full lowering.

Paragraphs own source flow. Transparent formatting bodies retain Text and actual
paragraph separators without duplicating wrapper ownership. Multiple derived
paragraphs can share one authored owner; event/fragment ranges distinguish them.
Blankline commands use ordinary compact invocation storage, not fabricated Text.

Known text, paragraph and formatting transactions carry bounded certificates with
source association, exact changes and ownership facts. Source commitment remains
with the session coordinator; certificates only justify derived replacement.
Changed mappings and publication permissions are rebuilt even when storage is shared.
[INCREMENTAL_AUTHORED](INCREMENTAL_AUTHORED.md) specifies admission, staging,
fallback, origin mapping and complexity. [EDITING_CONTRACT](EDITING_CONTRACT.md)
specifies source plans and refusal boundaries.

## Validation

`test_authored` checks every current kind/payload, invalid descriptors, source
associations, contract mismatch, ownership, detached lifetime and allocator failure.
`test_lowering` checks the real CST mapping and exact origins. Reuse/update tests
compare against independent full lowering, retain old results during replacement,
and sweep allocation failures. Editing/publication tests separately check exact
source transactions, history and current authority. See [VALIDATION](VALIDATION.md)
for owning labels and final gates.
