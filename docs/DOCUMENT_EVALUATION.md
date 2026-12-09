# Explicit document evaluation

`src/document_evaluate.h` is an optional native execution service above the pinned
LuaJIT adapter. The caller supplies one immutable source/authored association, a
complete typography baseline, an evaluation identity and positive finite policies.
It supplies no setup/call list. Parsing, lowering, EditorView, ordinary opening,
typography, realization and typesetting never invoke this service implicitly.

## Generated semantics

A story's numbers and references depend on every story, and a call's output is known only by running
it. So [`litryn_publication_compile`](../cli/publication_compile.h) first runs
`litryn_document_semantics_collect` when any story holds an invocation that could reach a command: it
assembles each such story, stops before realization, and walks the assembly's events, the order
output actually has, into one evaluated index in the graph's shape. Stories with no call contribute
their source-derived entries without evaluating anything, and documents that only declare
commands pay nothing further. The numbers come from one pass over that order. Realization then reads the index
through `document.semantics`. A generated entry's identity is its story and its occurrence, deterministic
because a call has no clock, randomness or state beyond its declared inputs.

Collection is an extra evaluation of each story with calls, in fresh VMs under its own debited copy of
the document limits. It holds no VM or Lua value afterwards, and no result is shared between
calls: per-call caching remains unimplemented, for lack of a purity contract to key it on. Any refusal
or limit discards the collection, and the ordinary evaluation of that story then reports it in place.
Retained stories key on the evaluated index, so a call elsewhere that renumbers one recomputes it; a
story during which an extension ran is still never retained.

## Admission and execution

The profile admits Text atoms, Content, real paragraph separation, native presentation and
structure vocabulary, supported defaults, declared calls, and qualified calls to declared
libraries, which run in their own VMs. Zero or one exact direct-root `\lua` holds the helpers.
Discovery examines direct root children, not descendants of arguments or opaque payloads. Two
root `\lua` sites refuse before either executes. Helpers return zero values; `return nil` is one
value and refuses. A document that declares commands needs no `\lua`. Helper-only and empty
documents can succeed without populated paragraphs.

Root defaults, the caller baseline and any [`\command`
declarations](COMMANDS.md#declarations) are validated before any Lua runs. The registry is
those declarations, each command's one signature and body; every later replay compares the
prepared registry with its own. Declarations and configuration may appear anywhere at the root:
source-call visibility is root-wide, while statements inside Lua retain ordinary execution
order.

Preparation runs the helpers in one fresh bounded state and copies a description of the
declared commands, not Lua references or bytecode. Its private
comparison encoding is not a persisted ABI. Each distinct reached authored call
then uses the existing selected-call operation in another fresh state: reload exact
setup payload, execute, seal, compare the entire manifest, bind, and invoke once.
A mismatch refuses before binding/callback. Mutable globals/upvalues therefore do
not flow between source calls. A captured counter incremented by two calls yields
`first / first`; repeating the document request starts fresh again.

Completed native call values are retained in an operation-local indexed table.
The same source invocation reached through repeated Content executes once, while
each placement has its own occurrence and receiving context. With C distinct calls,
the reference path performs one preparation plus C setup replays. Payload copies,
loads, hooks, schemas, bound metadata and graph construction are charged on every
actual operation. Each selected-call result currently retains its own manifest and
schema summary; this cost is included, not claimed interned or incremental.

## Demand and frozen assembly

`content_assembly.h` is the VM-free resumable assembly owner. It discovers a reached
invocation and accepts its completed immutable native value and checked reference
bindings. It has no executable callback. Content binding remains opaque: only
references included by the returned graph are expanded. An omitted body can contain
unknown calls, malformed descendants or a looping Lua island without executing or
admitting them. Outer envelope and all supplied typed options remain validated.
Original syntax/authored diagnostics are neither cleared nor certified away.

Reached unknown commands, nested Lua, computed options, unsupported properties
and unsupported blocks refuse explicitly. A reached Lua
island is not evaluated recursively. The source grammar and contextual standalone
classification never consult the runtime registry.

The exact initial UTF-8 BOM is source-root preamble, not flow. Assembly admits and
copies at most the first three source bytes under the inspected-byte allowance,
records actual reads in `preamble_bytes`, and starts root flow at offset 3 only
for EF BB BF. Root WHOLE still covers all bytes. The first following byte is column
zero; preamble bytes produce no items or whitespace mappings. Fragmentation and
same-revision compaction do not alter recognition. Interior/generated/String U+FEFF
is data, and incomplete/other prefixes are never silently discarded.

Assembly streams proven exterior gaps between immediate authored child extents
using the existing bounded comment scanner. Real outside blank lines separate
paragraphs; soft newlines collapse as ordinary space. Header/option/payload bytes
remain opaque. A standalone contextual call returning transparent Content creates
no extra block, and an empty result between ordinary spaces collapses to one space.
`SOURCE_TRIVIA` mappings describe actual exterior bytes without an invented Text
handle. The original standalone native-value adapter and frozen-document adapter
share typography application, paragraph formation and the text-flow reducer.

The completed frozen forest is consumed without execution. Document defaults form
one root context. Source and generated local contributions derive immutable child
contexts; unresolved em uses the immediate parent. Sharing a 2em child under 10pt
and 20pt produces 20pt and 40pt occurrences without rerunning the callback. Active
call reentry refuses; a completed repeated call is not a cycle. Native C supplied
associations can create reentry and are tested. Ordinary descendant forwarding
cannot manufacture an ancestor handle through Lua.

## Identity and lifetime

An input ordinal is local to its producing call/value namespace. Lookup selects
that namespace first, then its checked ordinal and full supplier descriptor. Two
`body` inputs at field zero never alias merely because their ordinals match.
Document identity, prepared setup, actual calls, bound field suppliers,
graph constructions and output occurrences remain distinct. All supplied/defaulted/
absent fields are retained conservatively, including unused inputs.

Call IDs and occurrence IDs are local to the owning result. Parent-linked occurrence
records retain enclosing output routes; inner generated content keeps its own command
and setup descriptor. A String option used by `doc.text` remains generated text with
an input dependency, not a direct writable String map. Empty-output calls retain a
call record without inventing visible text, a paragraph or a caret.

```text
immutable source + authored snapshot + request/baseline
    borrowed by preparation, isolated calls and frozen native assembly
        -> document result owns manifest, call values/fields and materialized realization
             all VMs and assembly staging destroyed
             source, snapshot and request may now be destroyed
        -> typesetting borrows document realization
             destroy typesetting before document result
```

The result allocator remains alive through destruction. Copied source handles are
metadata, not retained snapshots or permission to inspect destroyed source. Nominal
SourceId/revision/length follow the existing caller association contract; they are
not content hashes. Evaluation never edits or reserializes source. Old results remain
inspectable across later failures, but cannot be relabeled as current snapshots.
Optional source-excerpt acquisition can validate the original still-live source object
and its committed revision/length through `litryn_document_validate_live_source`.
It must occur before that source dies; ordinary detached getters and destruction do
not consult the transient association. Hosts copy exact bytes once into the owning
publication rather than applying old offsets to a newly opened source.

## Budgets, errors and costs

Every allowance is positive. Per-operation VM/payload/graph/binder protections remain
in force. Registry and source-binding limits are separate private request fields.
Whole-request caps cover distinct calls, loaded payload bytes, interpreted hook polls,
native operations, raw table visits, registry name/default bytes and visits, binding
spelling/decoded admission and visits, constructed graph nodes/edges/text, shared flow
visits/bytes/records/logical bytes/depth, and total live/peak caller storage.

Before each preparation/replay, remaining cumulative allowances clamp its subrequest.
Exhaustion is a named refusal, never a zero-as-unlimited or invalid-request fallback.
The inherited hook policy stops **at** the requested poll count; successful measured
work therefore needs one spare poll at the last operation. Registry schema/name
storage and binder schema-copy admission retain their independent minimum capacity
requirements; a cap is not a promise every operation uses all remaining capacity.
Raw table backing-slot scans are additionally bounded by VM storage, not just yielded
entry counts. Binding preserves the shared escape policy:
`max(source spelling length, decoded UTF-8 length)` before append/validation. Actual
source copies and decoded bytes remain separate from that admission counter.

Context validation, assembly and final realization share a cumulative flow allowance.
The assembly stores bounded expanded occurrences, including empty wrappers; exponential
empty DAGs cannot evade visit caps. Native references are imported opaquely. Reached
source Text bytes are materialized only by the common realizer. Increasing source
length grows document traversal; it does not cause each binder to rescan the document.

Binding normalization in assembly and standalone realization shares an iterative
in-place heapsort. It uses one fixed binding record of stack scratch and no heap
workspace. Admitted binding counts/storage bound O(N log N) normalization; visit
counters charge binding validation, not each sort comparison. Only the current
call's copied range is sorted; duplicate ordinals still refuse.

One allocator owner remains live through all retained call results, the current VM,
binder, graph, temporary vectors and final realization. It charges capacities and
old/new overlap before allocation, so resetting a fresh VM cannot reset peak storage.
Underlying allocator failure stays sticky and operational; proven storage exhaustion
is a semantic limit. Operational failure preserves the complete caller output.
Semantic refusal publishes finite copied report metadata/diagnostic bytes and no
usable partial document. Runtime diagnostic pointers, registry pointers and partial
binding pointers are cleared before temporary results are destroyed. Refusals copy
up to 32 first-demand call ancestors, innermost first, with actual invocation ranges;
a truncation flag reports deeper routes. This fixed report storage is separate from
the bounded diagnostic-text prefix. It is not a complete output occurrence path;
the offending realization occurrence remains separately identified. Duplicate root
setup reports copy both whole-site origins.

Reports separate root/context, assembly/setup discovery, setup compile/runtime/schema,
binding, callback, expansion and final presentation/refusal causes. Underlying quantity,
Content and byte-limit causes remain inspectable. Known sites and lines are retained;
no invented definition column or generated edit position is supplied. These policies
are not wall-clock/process-memory isolation or a hostile-code security certification.

## Boundaries still pending

Multiple or nested setups, in-flow Lua generation, computed properties, tokens,
registered-to-registered Lua dispatch, persistent VM or cache reuse and automatic evaluation
without trust remain unsupported. Existing compile, single-value, selected-call and realization
operations keep their separate contracts.

## Read-only evaluated inspection

The [evaluated projection](EVALUATED_PREVIEW.md) copies the completed result into an owned
snapshot for inspection beside native paint and geometry; browser layout is never a geometry
source. Opening source executes nothing.

## Forwarded-input metadata

Registered callbacks may explicitly return `doc.forward(input.body)` for a direct
supplied Content input. This is a transparent permission declaration, not an inverse
for evaluation. Fresh isolated callback state and demand expansion are unchanged.
The detached projection validates the declaration against copied call/field/reference
facts and counts actual output placements; repeated source inputs stay read-only.
Unmarked forwarding grants no permission. Queries and planning never execute callbacks.
The separately authorized [forward editing host](FORWARD_EDITING.md) revalidates the
current native source before a complete-Text transaction and explicitly reevaluates
only after a committed change.
