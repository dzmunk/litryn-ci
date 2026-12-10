# Editable source storage

## Authority and byte contract

Editable source bytes are the persistent authored representation. Syntax
and semantic models are derived from them. Visual edits produce source
edits through the same transaction primitive used by source views; they never
replace authored text with a reserialized semantic tree.

The persisted language is UTF-8, with new documents emitted without a BOM.
The source store itself accepts arbitrary bytes and preserves them exactly,
including existing BOMs, malformed/incomplete UTF-8, embedded NUL, high bytes,
CRLF, LF, and isolated CR. There is no normalization, repair, newline conversion,
BOM stripping/insertion, terminator, or C-string interpretation. Encoding errors
are diagnosed by parsing above storage. Every offset and length counts bytes.
Unicode scalars, UTF-16 positions, graphemes, lines, and visual positions are
higher-level concepts; no indices for them are implemented here.

Authored horizontal whitespace normalization is an interpretation, not a source-store
operation. [WHITESPACE.md](WHITESPACE.md) defines the many-to-one mapping and the
bounded source edits authorized by visual input.

## Public interface and ownership

`include/litryn/source.h` declares an opaque `litryn_source`. The allocator owns one
source control object and its backing allocations; its context remains borrowed
until destruction. Creation copies the input span, so the caller can immediately
release or overwrite that input. Destroy releases all owned allocations.
There is no global source registry or ambient allocator.

| API | Contract |
| --- | --- |
| `litryn_source_create` | Copy a pointer/length span; initial revision 1; output unchanged on failure. |
| `litryn_source_destroy` | Release all ownership; NULL is safe. |
| `litryn_source_length` | Current byte count; NULL returns zero. |
| `litryn_source_revision` | Current source-local 64-bit revision; NULL returns zero. |
| `litryn_source_copy` | Copy a validated range at an expected revision into caller storage. |
| `litryn_source_visit` | Visit nonempty borrowed spans in logical order without flattening. |
| `litryn_source_apply` | Atomically apply a batch prepared against an explicit revision. |
| `litryn_source_compact` | Rebase the current state into minimal private storage without changing revision. |

Flattening/export is a whole-range `litryn_source_copy`, with no extra allocation
inside the source. Invalid or stale copies do not touch the destination. Traversal
does not allocate. Callback errors stop traversal and are returned, but caller
callback side effects are not rolled back. A zero-length visit calls no callback;
the callback argument itself must still be valid.

Traversal chunk boundaries are unspecified. Borrowed spans remain valid until
the next byte-changing commit, successful compaction, or destruction, including
across failed edits and no-ops. They are not snapshots. A visitor must not
mutate, compact, or destroy its source or write through a borrowed span. Copies
require non-overlapping caller storage.
Insertion spans may alias one another or borrowed source spans; the implementation
stages them before any relocation. Edit descriptors must be external to the
source and stable throughout the call. Callers must provide valid sized objects;
this API cannot validate arbitrary pointers or actual allocation sizes.

The source object is an owning context, not a semantic entity. Its opaque pointer
does not introduce pointer graphs for persistent document entities. No public
struct, cursor, callback parameter, or result exposes a piece index or backing
buffer tag. A rope, piece tree, or chunk store can replace the implementation
without callers depending on its nodes. Borrowed-span lifetimes remain an API
obligation for any such replacement.

## Batch and revision semantics

An edit is `(start, delete_length, insert_pointer, insert_length)`. Deletion is
the half-open pre-edit range `[start, start + delete_length)`. Every edit in a
batch refers to the same pre-transaction revision; insertion lengths do not
shift later edit offsets.

Starts must be **strictly increasing**. Each start must be at or after the end
of the previous deletion range. Adjacent edits are allowed, including insertion
at a preceding deletion's end. Duplicate starts are rejected even for no-op
edits, as are insertions inside another edit's deletion. Combine insertions at
the same offset into one span. Empty insertions and empty batches are permitted;
NULL span pointers are allowed only when the corresponding count is zero.

Example: in `abcdef`, replacing pre-edit `[1,3)` with `X` and `[3,5)` with `Y`
in one batch produces `aXYf`. A caller must not adjust the second start to account
for the first replacement.

Expected revisions are mandatory for apply and range reads. A mismatch returns
`LITRYN_ERROR_REVISION_MISMATCH`, even for an empty batch or identical replacement.
Range/order validation still applies to no-ops. Each byte-changing transaction
increments the revision exactly once. Revision zero is reserved; creation starts
at 1. At `UINT64_MAX`, a byte-changing transaction returns `LITRYN_ERROR_LIMIT`;
an otherwise valid byte-identical operation still succeeds without incrementing.

**No-op policy:** compare the complete proposed byte stream with the committed
stream. If they are identical, return success without allocation, backing changes,
or a new revision. This includes cancelling edits at different offsets, not just
individual empty/identical replacements. Restoring an older state after a separate
changed commit does create a new revision. Revisions identify committed states
of one source, not cross-source, persistent, globally unique, collaboration, or
wire identities. Two sources may have the same revision number.

On invalid ranges/order, arithmetic overflow, stale revisions, allocation failure,
or revision exhaustion, all committed bytes, length, revision, and borrowed spans
remain unchanged. No observer can see a partial batch. The source has no internal
synchronization; hosts must serialize access, and allocation/release callbacks
must not reenter or observe their calling source. Allocator side effects are not
transactional: an arena with no-op release may consume space during failed staging.

## Private piece tree

The implementation uses an immutable owned **base backing**, an append-only
added-byte vector, and a high-fanout piece B-tree. The base initially contains
the creation bytes, but after compaction contains the exact current logical
source. It has no first-load or provenance identity. Each leaf stores a
dense array of piece descriptors containing backing kind, byte offset, and
nonzero length. Internal entries store an integer child index plus checked
subtree byte width and logical piece count. No source bytes are copied into tree
nodes, and there is no allocation per piece or node.

Leaves and internal nodes currently hold up to 32 published records, with a
half-full non-root occupancy target. These are private tuning values, not ABI.
On a 64-bit build a node is approximately 864 bytes and one 32-node slab is about
27 KiB; on wasm32 the expected sizes are approximately 432 bytes and 13.5 KiB.
The exact layout may change.

Nodes come from allocator-owned fixed-capacity slabs. Integer node indexes map to
slab and slot, so growing the slab-pointer directory never relocates nodes.
Released slots are linked through a private free list and reused. Empty source
has no root and needs no dummy piece.

Published nodes are immutable. A changed transaction retains/clones the root and
copy-on-writes only paths it mutates; unchanged subtrees remain shared during
staging. Root ownership and parent edges use checked non-atomic reference counts.
Commit publishes the staged root and then releases the old root. Abort releases
staged ownership and rolls back newly allocated slab slots/slabs. Tree depth is
bounded privately and release recursion is bounded by that depth.

Pieces exactly cover the current logical source in order. Adjacent pieces that
refer to contiguous bytes in the same backing are coalesced, including across
leaf boundaries, deletion joins, splits, merges, and inserted content. Repeated
typing at one cursor therefore remains compact. Deletion never changes original
or prior added bytes; removed add bytes remain allocated until explicit
compaction.

Byte seek descends by subtree widths and then scans one leaf:

```text
O(tree height + leaf capacity)
```

An operation-local cursor retains the bounded ancestor path and advances to later
pieces/leaves without sibling links. Range copy and borrowed-span visitation cost
one seek plus visited pieces and bytes; they do not scan the source prefix or
flatten a range. The cursor is invalid after mutation and is not an anchor or
persistent identity.

An edit is prepared and committed as follows:

1. Validate the revision, complete old-coordinate batch, checked deletion and
   insertion totals, and resulting length.
2. For equal result length, seek to the first edit and stream only the changed
   envelope and retained ranges between edits. If the streams realign after the
   final edit, the unchanged suffix is known identical. A byte-identical result
   returns without allocation or publication.
3. Stage all insertion bytes so caller spans may alias current source backing.
4. Clone the root and apply edits from highest old offset to lowest. Local
   insertion/deletion copy paths and boundary nodes, split/redistribute/merge as
   needed, collapse redundant roots, and coalesce neighboring pieces. Whole
   covered subtrees are removed without rebuilding their descendant pieces.
5. Reserve the add buffer as the final fallible storage step. Then append staged
   bytes, publish root/length/revision, and release the old root. No later
   operation can fail.

Local edit work is proportional to tree height, boundary leaves, affected
piece/subtree regions, and local rebalancing rather than total live piece count.
Large deletion must still release the removed nodes, but it can prune a covered
subtree without enumerating all descendant pieces to reconstruct unaffected
storage. Snapshot-level measurement/invariant scans remain explicitly linear and
are not edit-path operations.

`size_t` limits storage, indexes, widths, counts, and backing offsets on the host,
including wasm32. Arithmetic, reference-count increments, slab/index growth, and
revision exhaustion are checked. No structs are serialized and no native pointer
or private node index is a source position or public identity.

## Explicit current-state compaction

`litryn_source_compact(source, expected_revision)` is an explicit physical
maintenance operation. A stale revision returns `LITRYN_ERROR_REVISION_MISMATCH`.
Success preserves exact bytes, length, source identity, and revision and emits no
`litryn_text_transition`; current token streams and CSTs therefore remain associated
with the same revision. Compaction is permitted at `UINT64_MAX`.

Already canonical storage returns `LITRYN_OK` without allocation. Otherwise the
implementation stages a completely independent replacement:

1. initialize an empty add vector and empty node pool;
2. allocate an exact-size base backing for the current logical length;
3. stream current bytes through the private ordered cursor into that backing;
4. create an empty tree or one base piece in one fresh leaf;
5. validate the staged minimal tree;
6. swap base, add vector, pool, and root without changing length/revision;
7. release the old backing and all old tree slabs.

All fallible work precedes publication. Any allocation, limit, overflow, or
validation failure destroys only staged storage and leaves the old backing,
tree, bytes, length, revision, and borrowed spans intact. A successful compaction
relocates backing bytes and therefore invalidates prior borrowed spans and private
operation-local cursors even though the authored state is unchanged.

This full current-state rebase reclaims dead add bytes, deleted base bytes,
fragmented live pieces, free node slots, and retained peak slabs. It is preferred
over add-only packing because no snapshots, undo roots, anchors, or persistent
piece identities exist. Peak memory temporarily includes the complete old
storage plus one new logical-byte buffer and one small tree slab. Compaction is
therefore not an emergency low-memory operation and is never run automatically
by ordinary edits.

A future coordinator may use current length, dead/live add ratio, backing sizes,
tree metadata, and slab slack to schedule explicit compaction during idle time or
before persistence. No threshold or scheduling policy is frozen.

## Future anchors and provenance

Long-lived positions need a separate anchor design:

- Insertion before an anchor must move its logical position appropriately.
- Insertion exactly at an anchor requires explicit left/right affinity.
- Replacement/deletion across an anchor needs defined collapse, invalidation,
  survival, or reattachment behavior rather than an accidental offset rule.
- Syntax ranges will typically use two anchors with independently defined
  endpoint behavior.
- Anchors must be revision-aware, with defined lifetime across commits, snapshots,
  undo, and compaction. They must not depend on piece indexes, tree node indexes,
  or base/add offsets.
- Generated-content provenance is a separate concept, relating results to their
  generating script/component; an ordinary source anchor is not sufficient.

Evaluate edit-transformed offsets, marker tables, tree-attached anchors, and
piece-relative anchors against real edit, snapshot, and incremental parsing
workloads. Piece-relative anchors would need explicit behavior for piece splitting,
coalescing, removal, and compaction; they must not freeze today's backing layout.
None of these anchor approaches is implemented yet.

A byte offset is a position in one revision, not a semantic identity. Insertions
move positions, replacement can put unrelated content at the same offset, and
multiple syntax/semantic constructs may share a position. Future entity identity,
revision-aware ranges, and generated provenance must therefore remain distinct.

Current source-storage scaling and regression expectations are recorded in
[SOURCE_PERFORMANCE.md](SOURCE_PERFORMANCE.md).

## Open storage work

Automatic compaction policy, lower-peak external rewrite strategies, immutable
public snapshots, undo retention/history-aware backing collection, anchor affinity/deletion rules, and snapshot-aware span lifetimes remain
open. Current-state compaction does not decide them. General document
transactions may build on source batches, but are not implemented here.

[GRAMMAR.md](GRAMMAR.md) specifies authored values, key
spellings, contextual Content/comment/Lua boundaries, and lossless recovery.
The full lexer retains all bytes/trivia, and lexical/CST incremental
replacement is implemented without altering source storage. Persistent syntax
identity remains separate design work.
See the accepted lexical decisions in [LANGUAGE.md](LANGUAGE.md).
