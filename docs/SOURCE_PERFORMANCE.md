# Source storage performance

This document records the **current** source-storage scaling model and regression
expectations. Superseded dense-descriptor implementation measurements live in Git
history rather than in the current contract.

## Current implementation

`litryn_source` uses:

- immutable owned base backing;
- append-only added-byte backing between compactions;
- a high-fanout piece B-tree;
- fixed-capacity node slabs and integer node indexes;
- immutable published nodes with path copying;
- subtree byte widths/piece counts;
- local split/redistribute/merge/coalescing;
- explicit full current-state compaction.

See [SOURCE.md](SOURCE.md) for normative storage and failure semantics.

## Local-edit work

A local edit is expected to scale with:

- tree height;
- affected boundary leaves/subtrees;
- insertion payload bytes;
- local rebalancing/coalescing; and
- nodes actually released by deleted covered subtrees.

It must not rebuild every live piece merely because the edit occurs near the middle
of a large source.

Range traversal performs one logical seek then advances through visited pieces/spans.
It does not flatten the source or scan the prefix.

## Exact no-op

For an equal-length candidate result, source compares the changed envelope/retained
ranges until streams realign. A byte-identical transaction returns success with:

- no new revision;
- no root publication;
- no backing mutation; and
- no ordinary-edit allocation required after validation.

Regression tests cover cancelling multi-edit batches as well as simple identical
replacement.

## Fragmentation

Sequential typing at one cursor should coalesce adjacent added-backing pieces rather
than creating one persistent piece per keystroke.

Random/middle edits may increase piece count, but tree height and local edit work
remain bounded by the B-tree organization rather than a flat descriptor shift.

Frontend benchmarks separately exercise heavily fragmented logical source so lexer /
parser performance is not inferred from contiguous input only.

## Large deletion

Deletion of a range that covers complete subtrees may prune those subtrees without
enumerating every descendant piece to rebuild the unaffected source.

Destruction/release of removed nodes is real work and is not hidden from accounting.

## Compaction

`litryn_source_compact()` is an explicit full-current-state maintenance operation,
not part of the local-edit latency contract.

A successful compaction preserves:

- exact logical bytes;
- source identity;
- length;
- revision.

It replaces physical backing/tree storage with a minimal current-state
representation, reclaiming dead add/base bytes, removed pieces, free slots and retained
peak slabs. Peak memory temporarily includes old storage plus the new current source
and a small new tree.

Already-canonical storage is an allocation-free no-op.

## Benchmarks

With `LITRYN_BUILD_BENCHMARKS=ON`:

- `litryn_source_bench` measures source-level editing/traversal workloads;
- `litryn_edit_bench` exposes source work/metrics for edit-focused cases;
- lexer/parser/authored benchmarks provide end-to-end consumers over fragmented source.

Timings are local observations, not cross-machine thresholds. The durable regression
contract is exact bytes/revisions plus bounded/local structural work.

Benchmark comparison rules are in [VALIDATION.md](VALIDATION.md).
