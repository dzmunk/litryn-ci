# Intra-Paragraph incremental parsing

Litryn's canonical full parser remains the correctness oracle. Incremental parsing may
reuse existing CST/ledger storage only when the parser can prove that the changed
source reaches a structurally corresponding point with equivalent parser state.

The optimization is internal. It does not change grammar, source authority, recovery,
or public syntax identity.

## Why intra-Paragraph checkpoints exist

Document-level block boundaries already provide natural restart/convergence points.
A single Paragraph can nevertheless be very large, so reparsing to the Paragraph end
for every local edit would make one giant Paragraph an avoidable latency cliff.

The parser therefore records bounded private checkpoints inside eligible Paragraph
content. These checkpoints summarize enough scanner/parser state to restart and later
prove convergence without storing source chunks or a second parse tree.

## Neutral checkpoint state

A checkpoint eligible for the current certified local path represents a neutral
inline state:

- normal scanner/parser mode;
- no open formatting or other recovery frame;
- no pending atom or delimiter recovery;
- unchanged enclosing Content/block context;
- exact source/revision association;
- canonical checkpoint/ledger correspondence.

The state is deliberately small and fixed-size. It is not a semantic cache and it
does not authorize edits.

## Local insertion

For an eligible ordinary raw Paragraph insertion, incremental parsing:

1. maps the source transition to the nearest valid preceding neutral checkpoint;
2. restores the recorded parser state;
3. reparses the changed region;
4. searches forward for a mapped old checkpoint with equivalent state and structural
   correspondence;
5. publishes the changed CST/ledger region and reuses the unchanged suffix.

If convergence cannot be proved, parsing continues conservatively or falls back to
the canonical parser.

## Local deletion

Certified neutral deletion uses the same checkpoint machinery for a strictly admitted
pure removal. The parser independently validates the shrinking transition, local
boundary facts, checkpoint association and structural correspondence.

The current benchmark gate for a certified neutral deletion expects:

- zero inserted bytes inspected;
- 4–8 boundary bytes inspected;
- no more than 9 proof records; and
- no full parser fallback.

These are internal regression gates, not public API limits.

## Recovery and formatting

Formatting and malformed syntax can legitimately extend the affected parse region.
An unmatched formatting opener, unfinished construct, or recovery frame may prevent
checkpoint equivalence until a later grammar boundary.

Incremental parsing must never claim reuse merely because bytes match. Parser state,
delimiter ownership, enclosing context and structural correspondence must agree.

Opaque islands such as Lua/comment payloads retain their own ownership;
candidate checkpoint or delimiter bytes inside those regions are not restart points.

## Giant tokens

Checkpoint convergence does not solve every large-Paragraph cost. A very large
unbroken lexer token can still make lexing proportional to that token. Parser
checkpointing and lexer token granularity are separate concerns and must be measured
separately.

## Publication and lifetime

Checkpoint/ledger evidence is tied to the exact old syntax snapshot and transition.
It is private, revision-local proof. It is not a public stable syntax ID, source
anchor, or reusable cross-document fingerprint.

Publication remains failure-atomic. Allocation/limit failures preserve the old
published syntax. A full parse can always reconstruct canonical current syntax.

## Correctness and measurement

Tests cover:

- insertion and pure deletion at checkpoint boundaries and interiors;
- beginning/middle/end placement;
- fragmented source and compaction;
- same-revision and stale/wrong associations;
- invalid UTF-8 and NUL;
- malformed/recovery fallbacks;
- checkpoint corruption/negative controls;
- equality against an independently built full CST.

Current locality and timing observations are summarized in
[VALIDATION.md](VALIDATION.md).

The general rule is:

> Reuse a suffix only after old and new parsing reach corresponding structural
> positions with equivalent parser state.

No author-visible synchronization construct is required.
