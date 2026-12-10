# Frontend ownership and implementation

[GRAMMAR](GRAMMAR.md) defines the source language. This document owns parsing and
lowering mechanics; [AUTHORED_SEMANTICS](AUTHORED_SEMANTICS.md) owns the resulting
model. None of these operations evaluates Lua or consults a command registry.

## Source, tokens and syntax

The Source owns exact bytes. The streaming lexer survives fragmented spans using
bounded scalar state and emits a byte-covering candidate ledger. The contextual
parser cursor reads source spans and can split candidates: a quoted lexical
candidate is not an opaque string in prose. No flattening or preprocessing is
required. Document comments share an exact-level streaming scanner between lexing,
parsing and prospective command-gap checks. Lua owns a separate non-executing
scanner matched to the pinned LuaJIT lexer.

Punctuation ledger tokens are single bytes for `()[]{},:.*-%` and the command
backslash. Equals, backticks and dollars are ordinary Text candidates; repeated
stars are separate punctuation candidates. Numeric, comment, string and escape
candidates retain their own byte ownership. The parser assigns context and meaning.

Syntax uses indexed records, ordered children, source ranges, token slices and
zero-width missing nodes. Source revision and length must match input associations.
CST indexes are revision-local, never persistent identities or editing permission.
The public syntax queries, source accessor and dump tools inspect this same tree.

Content frames own braces. Ordinary calls iteratively collect ordered Content
arguments, so sibling count does not consume recursive depth. Presentation wrappers
preserve paragraph flow; blank lines can split flow inside a wrapper. Surplus inputs
are retained under the invalid command with diagnostics. Lua's first body is opaque;
extra groups use ordinary Content recovery.

## Recovery and publication

Malformed input returns an error-bearing tree. Missing values, commas and closers
retain owner/context and insertion locations; invalid regions retain original bytes.
The parser has a checked 64-entry recursion safety bound. At exhaustion a diagnosed
region owns the remaining bytes through EOF, then frames unwind. Iterative binary
chains do not consume additional parser recursion. Consumers should also traverse
large trees iteratively.

Parsing stages replacement records and block sequences before swapping a complete
tree. Allocation/overflow failure preserves published syntax. Syntax diagnostics
are separate from operational failure and never rewrite Source.

### Structural value recovery

A Lua value takes precedence over line-start recovery only where a new value is
permitted. Existing arguments/sequence items still require commas; numeric operands
remain numeric-only. An enclosing closer is not consumed by an incomplete child.
Unknown commands remain safe restart points outside owned comments and Lua islands.

### Header lookahead dependencies

The command-gap scanner commits only a found suffix. Checkpoints retain positive
and negative lookahead dependencies, including through comments. Editing a later
opener/barrier can restart the earlier owner whose decision depended on it. During
an incremental batch, incoming relative dependency distances are translated through
the complete old/new source mapping before reuse. Invalid mapping falls back to
full parsing. This does not recursively invalidate unrelated chains of commands.

Neutral interior prose insertions/deletions use scanner-certified facts, never a
node kind alone. Owners carrying lookahead dependencies cannot use neutral splicing.
[INLINE_INCREMENTAL](INLINE_INCREMENTAL.md) specifies bounds and counters. Full
parsing and forced-conservative updates remain independent oracles.

## Authored lowering

`litryn_authored_lower_full` takes one matching Source/CST association and a caller
SourceId. It traverses ownership in order, classifying each child as semantic
meaning, origin-only syntax, trivia or diagnosed recovery. It never reparses,
executes, resolves symbols or applies schema defaults. The complete result is
staged with caller-owned allocation and published only after validation.

Text retains ordered literal, escaped-punctuation, horizontal/soft whitespace,
explicit-space and hard-break fragments. Bindings retain independently typed value
nodes. Groups preserve grouping origins; unary/binary nodes preserve numeric
operand order. Lua retains a source-backed payload and completeness. The root
Document owns Content independently of optional configuration validity.

Missing syntax and diagnostic summaries are separate: an invalid value within
closed Content does not falsely mark its delimiters missing. Origins retain exact
whole/name/value/body/payload/delimiter locations and source associations. No source
snapshot or borrowed piece pointer is kept in the authored result.

[AUTHORED_STORAGE](AUTHORED_STORAGE.md) defines physical ownership;
[INCREMENTAL_AUTHORED](INCREMENTAL_AUTHORED.md) defines selected replacement/reuse.
Incremental construction is compared with independent full lowering, including
malformed input, fragmented source, compaction, allocation failure and unchanged
sibling identity. Header dependency tests preserve both correctness and bounded work.

## Validation

`test_lexer`, `test_parser`, `test_syntax_revision` and `test_incremental` exercise
byte coverage, recovery, contextual slices and fresh-versus-incremental equality.
`test_authored`, `test_lowering`, `test_authored_reuse` and `test_authored_update`
cover the current kind inventory, detached lifetime, origins, contract mismatch,
allocation failure and full reconstruction. Native evaluation and editor tests
separately establish that admitted language has working semantic consumers.
