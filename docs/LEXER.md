# Lossless streaming lexer

## Scope and coverage

The lexer classifies byte forms over `litryn_source`. It produces no parser,
AST/CST hierarchy, semantic nodes, document entities, styles, evaluated values,
script execution, layout, rendering, collaboration state, graphemes, or anchors.
Tokens are source ranges with lexical metadata, not document nodes or identities.

For a source of length N, every token has positive length. The first starts at
zero, each token ends where the next starts, and the last ends at N. Empty input
has zero tokens; there is no synthetic EOF token. Whitespace, newlines, malformed
forms, comments/candidates, and spelling are all retained. Reconstructing bytes
from the matching source and token ranges reproduces the exact original sequence.
No byte is lost, duplicated, inserted, repaired, normalized, or decoded.

The textual interpretation is UTF-8, but both storage and lexing accept arbitrary
bytes. ASCII syntax is recognized without validating UTF-8. Otherwise unclassified
bytes—including BOM, NUL, invalid/high bytes, and incomplete UTF-8—remain text.
Ranges use `size_t` byte offsets/lengths to match the source API and wasm32's
allocation/offset limits. They are not scalar, UTF-16, grapheme, or cursor indices.

## Public API and ownership

`include/litryn/lexer.h` declares an opaque `litryn_token_stream` and a plain C
`litryn_token` value. The stream owns immutable token blocks and snapshot-local
views through its explicit allocator. Its allocator context is borrowed until
destruction. Public callers cannot access capacities, backing pointers, block
identity, or scanner state.

| API | Behavior |
| --- | --- |
| `litryn_token_stream_create` | Create an unlexed stream with an explicit allocator; failure preserves output. |
| `litryn_token_stream_destroy` | Release ownership; NULL is safe. |
| `litryn_token_stream_lex` | Fully lex the supplied source at an explicit expected revision, then atomically replace the previous stream. |
| `litryn_token_stream_update` | Incrementally replace an R stream from an exact committed R to R+1 transition. |
| `litryn_token_stream_count` | Number of tokens; zero for NULL. |
| `litryn_token_stream_get` | Copy one token by index; invalid requests preserve output. |
| `litryn_token_stream_source_revision` | Revision represented; zero for NULL/unlexed. |
| `litryn_token_stream_source_length` | Byte length represented; zero for NULL/unlexed/empty. |
| `litryn_token_kind_name` | Immutable static diagnostic name, including unknown kinds. |

A token query returns kind, absolute byte start, byte length, and a punctuation
byte (zero for non-punctuation kinds). Private immutable AoS blocks store kind,
width, and punctuation without absolute starts; snapshot view prefix sums recover
public positions without rewriting an unchanged suffix. The punctuation byte
allows direct inspection of generic punctuation without rereading source
just to identify a delimiter. There
are no flags, pointers, per-token heap allocations, pointer trees, decoded string
copies, or numeric values. C struct layout is target-native, not a disk format.

The stream retains only metadata, including the exact source revision and length.
It retains neither source ownership nor borrowed source-buffer pointers. Source
destruction does not invalidate token metadata, but token bytes can only be read
from the corresponding retained source revision. This is not a snapshot API.

An edit that changes source bytes leaves an old stream at its original revision;
it is now stale until explicitly updated or fully replaced. A no-op source edit
keeps the revision and stream applicable. Revisions are source-local, so equal
numbers from different sources prove nothing: callers must maintain the
stream/source association themselves. This
avoids introducing source identities or retaining potentially dangling owner pointers.

## Traversal and failure behavior

Lexing calls `litryn_source_visit` once for the entire revision. Its private
streaming state machine consumes the provided spans directly. It carries only
position, pending token start, lexical mode, punctuation byte, and small state
for backslash command openers and string escapes across callbacks. It never
stores the span pointers or collects a span table. No full-source copy or repeated
per-token/per-byte source seek is needed.

Ambiguous prefixes remain pending at a span boundary: CR may acquire LF, a pending hyphen
may acquire the second hyphen of a comment, and a string backslash may shield a quote in the next
span. Text/identifier/digit runs continue across callbacks. A token
boundary emits the previous token and consumes the new byte once; there is no
unbounded retry loop or backtracking. EOF flushes the pending form, assigning
explicit unterminated kinds where appropriate.

Runtime is O(N + P + T) with amortized vector growth for N bytes, P visited spans,
and T tokens. Scanning uses constant extra state beyond the staged token array.
There is no O(bytes × pieces) traversal. Source positions and vector growth are
checked against `SIZE_MAX`; range lengths derive from monotonically advancing
positions. Vector allocation/multiplication checks remain in the existing base.

The full path stages scanned tokens, freezes them into immutable blocks, and
publishes revision and length together only after successful completion.
Allocation failure, overflow, invalid arguments, and revision mismatch leave the
previous stream unchanged. Failure during final token emission is covered too.
Staging is destroyed on failure; allocator-specific side effects such as consumed
arena space are not rolled back. Empty-source lexing needs no token allocation.

The source must stay alive and unchanged throughout lexing. Allocation/release
callbacks must not reenter or modify the source or stream. There is no concurrency
support; an expected revision is a stale-request check, not a synchronization
mechanism. Malformed source is data, not a failing operation.

## Lexical forms and parser responsibilities

The accepted language contract is in [LANGUAGE.md](LANGUAGE.md). In brief:

| Kind | Lexical boundary |
| --- | --- |
| TEXT | Runs of otherwise unclassified bytes. Slashes are ordinary text. |
| HORIZONTAL_WHITESPACE | Maximal ASCII space/tab runs. |
| NEWLINE | One LF, CRLF, or isolated CR, outside a larger candidate. |
| IDENTIFIER | ASCII name after a backslash command opener (letter start); case-sensitive. |
| NUMERIC_CANDIDATE | Maximal ASCII digit run; not a complete numeric/value grammar. |
| PUNCTUATION | Single structural byte; equals, backticks, dollars and greater-than signs are ordinary text. |
| STRING_CANDIDATE | Opening double quote through an unescaped closing double quote. |
| UNTERMINATED_STRING | Opening double quote through EOF when no unescaped closer exists. |
| ESCAPE_CANDIDATE | Backslash plus the next byte, or just backslash at EOF. |
| LINE_COMMENT_CANDIDATE | Line-prefix `--` (only spaces/tabs, or the complete BOM, since the source start or last line ending) through bytes before the next CR/LF or EOF, whatever follows `--` (there are no long comments). Mid-line hyphens are PUNCTUATION. |

The lexer does not assign heading, emphasis, list, math, argument-list, or code
semantics. Parentheses in prose remain punctuation; `@name` does not establish
that a construct exists. `#` is not reserved. Numeric candidates intentionally
stop at non-digits: [GRAMMAR.md](GRAMMAR.md) defines decimal/exponent/sign/unit
spellings at the parser layer. Several tokens can form a key/value without losing
its original spelling.

Strings consume newlines and comment-looking text without interpretation. A
backslash shields exactly one following byte from string termination; escape
names are neither validated nor decoded. Outside strings/comments it likewise
forms a byte-pair candidate, even if that splits CRLF or a UTF-8 sequence.

## Tests and development tools

Every test stream is checked for positive contiguous ranges, exact end coverage,
and reconstruction through `litryn_source_copy` using explicit lengths. Tests cover
ASCII/UTF-8/malformed bytes, all high bytes, every possible byte, BOM, NUL, all
newline forms, identifiers, punctuation/runs, strings/escapes, comments, URLs,
numeric spellings, incomplete input, and unchanged publication on failure.

Fragmentation tests compare every split of a mixed corpus, byte-at-a-time source
pieces, 24 chunk-size policies, and every truncated prefix. The tests verify
that byte fragmentation actually creates separate visited spans. Additional
fixed-seed properties generate 128 arbitrary-byte inputs and apply 32 edits each
(4,096 edits), comparing fragmented lexing with flat-source lexing and exact byte
reconstruction after each edit. These use public source APIs, not piece internals.
Allocator failure sweeps exercise stream creation, every growth allocation during
replacement, and EOF-only emission, checking leaks and previous-stream retention.

`LITRYN_BUILD_LEX_DUMP=ON` optionally builds `litryn_lex_dump FILE`. It reads binary
files using host C stdio and prints range, diagnostic kind, and escaped bytes.
No token bytes are assumed NUL-terminated. Its file buffer exists in the host
tool; the core lexer still consumes source spans. The `litryn` executable
remains separate. The optional tool has a CTest smoke/error-tolerance test.

`LITRYN_BUILD_BENCHMARKS=ON` also builds `litryn_lexer_bench`. It times five full
lexes of 1 MiB prose, 4 MiB prose, 1 MiB syntax-heavy text, and the same 4 MiB
prose split across 32,768 source spans. Fragmentation setup is outside timings
and uses one source edit batch. The benchmark emits the byte, span and token
counts needed to interpret each local run; its timings are observations rather
than stable guarantees. The source bytes for the flat and fragmented 4 MiB cases
are identical. Code review and the benchmark workload exercise the single linear
traversal, but timing alone does not establish an asymptotic bound.

## Incremental replacement

Incremental lexing is implemented through the shared transition API in
[INCREMENTAL.md](INCREMENTAL.md). For each affected lexical island it restarts
before the affected maximal token, reconstructs the only boundary state that can
cross a complete token (`\` before an identifier), and uses the same streaming
state machine on the final new source. It can share a mapped unchanged gap and
restart for a later change only after matching a complete neutral token boundary.
The match checks kind, width, punctuation and both old/new changed endpoints; the
matching token is newly emitted. Overlapping restarts, a candidate that crosses a
later edit, or absent convergence merge the changes into one scan. The EOF finish
operation runs only at real source EOF.

The updater validates and indexes the batch once. Monotonic old/new cursors map
candidate ranges without invoking the public O(change-count) mapping helper per
token. `LEX_IDLE` alone is not the proof: runs, identifiers, numbers, text, line
comments, incomplete candidates and ambiguous prefixes cannot converge. A
matching `\` punctuation boundary preserves its command continuation state;
the other accepted neutral kinds have no hidden continuation state.

Each successful incremental token publication owns one private latest-update
descriptor. It copies the exact transition and records ordered replaced old/new
token intervals, byte envelopes, change coverage and publication serials. It
contains no token/source pointers and no history chain. A later incremental
publication replaces it; a successful full lex clears it even at the same source
revision. Failure preserves both the previous token stream and descriptor. The
parser may retry against that unchanged publication. Missing correspondence uses
its conservative ledger path, while present inconsistent correspondence is an
error.

Incremental lexing never calls the full lexer internally. Independent safe islands
cost their scanned bytes, changed tokens, transition entries and balanced-index
paths. A string, comment, run or other effect can still connect later edits and
legitimately scan through EOF.

The authored grammar and contextual recovery are specified in GRAMMAR; full and
incremental parsing implement the same current authored grammar. Anchors, snapshots
and persistent syntax identity remain deferred.

## Current authored-grammar lexical boundary

Backslash followed by ASCII letter emits a one-byte PUNCTUATION opener and primes
an IDENTIFIER candidate. Other backslash pairs remain ESCAPE_CANDIDATE; `\_` is
still punctuation escaping. `@` is ordinary text and does not prime a name.
The contextual parser owns braced Content, quantity arithmetic and Lua boundaries;
no lexer Lua mode or package-dependent tokenization is introduced. Independent
ledger coverage, cross-piece traversal and atomic incremental publication remain.
