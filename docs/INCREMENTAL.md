# Incremental lexical and syntax updates

Full lexing and full syntax parsing remain independent correctness oracles.
Source/history belongs to the native session; syntax indexes remain revision-local.
[INCREMENTAL_AUTHORED](INCREMENTAL_AUTHORED.md) owns the next derived layer's reuse.

## Source transition contract

`include/litryn/change.h` describes one exact committed byte-changing transition
from source revision R to R+1. Each change records an old/pre-edit start, deleted
length, and inserted length; inserted bytes remain owned by the new source.
Starts strictly increase, deletion ranges do not overlap, and adjacent changes
are valid. The old and new lengths, checked arithmetic, and exact consecutive
nonzero revisions are validated.

The caller must provide the transaction actually committed to the same source.
The value cannot prove history or source identity. A no-op source application
does not create R+1 and therefore has no incremental transition. Mapping helpers
translate only wholly unchanged ranges. Zero-width positions touching a change
are rejected because no anchor affinity is implied.

`litryn_source_compact` is physical same-revision maintenance and produces no
transition. Existing token streams and syntax trees remain current because they
retain logical widths/ranges rather than source backing pointers. The next
ordinary byte edit still produces the usual exact R to R+1 transition.

Incremental lexing requires the stream at the old revision and the source at the
new revision. Incremental parsing additionally requires the updated token stream
at the new revision and the syntax tree at the old revision. Lengths must match
the transition. Invalid, stale, overflowed, or allocation-failing calls publish
nothing; the old derived object remains intact and stale. Each phase may be
retried or replaced through its full path.

## Shared block storage

Tokens and syntax use private immutable fixed-capacity AoS payload blocks. A view
may cover a subrange of one payload block. A published snapshot indexes those
views with an immutable AVL sequence: dense leaves hold up to 16 local view
descriptors, and internal nodes store checked record-count, metric-sum,
minimum-depth, view, leaf, node, and height summaries. Descriptors contain only
block-local ranges and metrics. Absolute record ordinals and byte prefixes are
accumulated from the current root.

Full construction first appends into a temporary dense descriptor vector and
bulk-builds a balanced immutable index once. Successful publication releases the
temporary vector's capacity; it is not retained as a parallel flat directory.
Incremental slicing retains complete index subtrees and copies only boundary
leaves and join paths. Retaining a subtree retains its payload lifetime without
walking every descendant descriptor. Checked non-atomic references are valid
under the existing host-serialization contract. A mutable append tail is always
separate staging storage; a payload block is never treated as mutable merely
because its direct payload reference count is one.

Token records store widths rather than absolute starts. Syntax is frozen into
preorder records with relative subtree entry/node counts, byte-owning leaf widths,
local diagnostic offsets, and restart checkpoints. The syntax tree owns an
independent lexical ledger using the same width-based token representation.
Public absolute ranges and revision-local indexes are reconstructed through the
current index root plus at most one dense descriptor leaf and one 128-record
payload block scan. Sequential copy/export uses an ordered cursor rather than
restarting a root descent for every record. Syntax parent lookup searches
backward with subtree minimum-depth summaries and respects the initial position
inside a partial leaf.

Block addresses, block/view indexes, and reused storage are private cache details.
They are not document identities. Every successful syntax replacement invalidates
all public node indexes, including indexes whose underlying records were reused.

## Certified neutral Paragraph updates

The private neutral insertion/deletion preflight paths precede the established
Paragraph-island path. A scanner-certified whole-neutral raw leaf in a diagnostic-free,
unindented, single-line direct-root Paragraph permits either one nonempty strictly
interior neutral insertion or one strictly interior pure deletion. Both preserve
nonempty old prefix/suffix and the complete optional terminal trivia. A shared bounded
root-prefix check sends newly formed BOMs to conservative parsing.

Bounded structural/current-byte checks rebuild one canonical Paragraph/raw record
pair (plus terminal trivia), using the same atomic CST and independent lexical-ledger
publication. No deleted/complement scan, Unicode policy dependency, new per-Paragraph
metadata, raw chunks or stable syntax indexes are introduced. Logical replaced extent
is distinct from inspected bytes and actual ledger work. Unsupported proof shapes
fall back; operational errors propagate with outputs preserved. See
[the implemented contract](INLINE_INCREMENTAL.md#local-deletion).

## Incremental lexer

The lexer treats one exact batch as an ordered set of lexical islands. It restarts
at the token before an affected old token, preserving the only cross-token state
that can exist there (`\` before an identifier), and scans the final new source
with the normal streaming state machine. After each affected region, it may
converge only after a complete neutral token whose kind, width, punctuation
metadata, mapped old range and old/new changed endpoints match the old stream.
The matching token is newly emitted. A verified gap is shared, then the scanner
is reconstructed at the next mapped restart. Overlapping restarts or continuation
state merge islands; there are no intermediate source revisions or internal EOF
flushes.

Neutral boundaries include completed newlines, strings,
two-byte escapes, and punctuation whose run cannot continue. Runs, identifiers,
numbers, text, line comments, unterminated candidates, and ambiguous prefixes do
not establish convergence. A matching `\` boundary reproduces the command
continuation state on both sides. If no safe boundary is found, scanning continues
across later edits or through EOF. This is a genuine incremental path and does not
call the full lexer.

The batch is validated once and represented during scanning by checked old/new
change coordinates plus monotonic mapping cursors. Work is O(changes plus bytes
and candidates actually scanned plus balanced-index paths), rather than
O(scanned tokens times changes).

The successfully published token stream owns a compact, publication-specific
latest-update descriptor. It copies the exact transition and normalized lexical
regions; it borrows no old stream or source storage. Object-local publication
serials distinguish same-revision full replacement from the incremental
publication that produced the descriptor. Full lexing clears it, a later update
replaces it, and failed token publication preserves the prior descriptor.

The syntax tree records privately which token publication produced its independent
ledger. When the current token descriptor matches that old publication, ledger
construction shares every certified unchanged prefix, internal gap and suffix
from the old parser-owned ledger and copies only current tokens in replaced
lexical intervals. Parser and lexer allocators remain independent: no lexer token
block is retained by the CST. Missing correspondence retains the older correct
single-envelope copy path, including for independently full-lexed current tokens.
Present stale or inconsistent correspondence cannot authorize reuse.

The private `LITRYN_ERROR_LIMIT` visitor stop is accepted as lexical convergence
only when the scanner set its scoped convergence flag. Parser capability fallback
uses a separate internal unsupported flag; allocation, overflow and retain/refcount
limits from ledger/index work propagate as operational errors and preserve the old
published phase. After token success and parser failure, the same token publication
and descriptor remain valid for parser retry.

## Incremental parser

Each direct Content child records physical line state, Content flow, delimiter
frames and lookahead dependencies. The updater reparses complete owners with the
same parser as full construction, then requires equivalent state at a mapped
boundary. Presentation wrappers have no isolated child restart certificate.
Header/brace changes can alter attachment and require a wider owner or full fallback.

A star-only edit is ordinary prose punctuation and has no formatting-specific
ownership effect. Edits to explicit formatting command names or braces can change
ownership through the wrapper's recovery boundary and therefore reparse the complete
affected inline owner. Later Content children remain reusable only after the next
structurally corresponding checkpoint with equal flow/frame state.

The updater selects a Content-child island containing the changes and includes one
preceding sibling because blank lines, markers, indentation and standalone status
depend on neighboring lines. It restores that checkpoint, reparses complete blocks
with the ordinary full grammar, and compares the resulting boundary state with an
unchanged mapped checkpoint. A checkpoint's lookahead dependency is a relative
distance, so a reused successor would keep a stale distance after an edit inside the
owner it depends on. When a following sibling at an ancestor level depends on
lookahead reaching back over the edit, the island restarts at that ancestor level
(and neutral Paragraph updates decline), so those checkpoints are recomputed. A
dependency owner without its own dependency also includes its preceding Content
child, whose continuation decision inspected the owner's first line. Root BOM preamble handling is preserved when a
reparse starts at byte zero.

On convergence, the replacement forest is frozen and spliced into the old preorder
records. Only ancestor summaries and ancestor-local diagnostic offsets are
rewritten; unaffected prefix/suffix payload and index subtrees are shared. A
multi-island batch composes prefix, verified gaps, forests, and suffix into one
published index without constructing a result-wide flat view directory. If a
safe island or boundary cannot be proved, a nested Content body reaches an unsafe
EOF boundary, or an ancestor diagnostic crosses the replacement, the updater falls back to the
full parser. Deleting an opaque closer or creating an opener may legitimately
reparse through EOF. The full parser remains the grammar oracle; incremental
parsing does not use a separate block grammar or weaken recovery.

The ordinary public update publishes only the replacement CST. Reparse-island,
shared-span, checkpoint, and ancestor correspondence used during staging is not
retained as a public identity. An optional private transition certificate supplies
immediate authored-lowering evidence; public syntax indexes remain
snapshot-local and callers do not construct that certificate. Frontend publication changes
only the private index used to publish and query the resulting token/CST/ledger
records.

## Complexity and instrumentation

For a local edit, lexical byte scanning is proportional to the restart-to-
convergence range. Parser grammar work is proportional to the selected Content
island through convergence. New token/syntax records are proportional to replaced
work plus the bounded ancestor chain. Unchanged suffix records are not rewritten
merely because their absolute positions shifted.

Publication and lookup still have explicit indexing costs:

- source seek descends the high-fanout piece tree and scans one leaf;
- sequential lexer/parser reads visit only crossed pieces/leaves after that seek;
- persistent-index publication is proportional to changed descriptors and
  records, copied boundary leaves, retained subtrees, and logarithmic join paths;
- an absolute token/node query descends the balanced index and scans at most one
  16-descriptor leaf and one 128-record payload block;
- sequential traversal performs one initial descent and then advances through
  leaves in order;
- parent lookup descends/skips by minimum-depth summaries and scans only the
  necessary boundary descriptor/records rather than every preceding view.

Final destruction and genuinely large deletion still reclaim work proportional
to storage whose last reference is released. Full builds remain proportional to
all new records and descriptors. Current live fragmentation may leave unused
descriptor slots in boundary leaves; no automatic whole-document compaction is
performed during an edit.

[SOURCE_PERFORMANCE.md](SOURCE_PERFORMANCE.md) holds the measurements. The full lexer/parser
paths remain unchanged oracles.

Deleting a Lua or literal-group closer makes its payload own through EOF.
Recovery does not escape opaque ownership or grant provisional editing authority.

## Validation

Failure-injection sweeps cover token and syntax staging, sharing, ledger
replacement, and retry/destruction after failure. They verify allocation balance
and byte-for-byte preservation of the previously published controls and logical
results. Existing lexer/parser tests continue to exercise the full paths directly.
