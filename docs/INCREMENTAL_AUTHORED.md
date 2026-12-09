# Incremental authored lowering

Full CST-to-authored lowering is the semantic correctness oracle. The incremental
authored path is a private optimization that reuses certified unchanged semantic
storage while publishing exact current-revision origins for changed regions.

No public authored handle is a cross-revision identity.

## Inputs and association

An incremental update is tied to:

- the authoritative source and exact new revision/length;
- the current syntax result and parser transition/evidence;
- the previous authored result plus its private incremental sidecar;
- one SourceId association.

Wrong/stale source, syntax, authored or sidecar associations reject or fall back rather
than guessing equivalence.

## Reuse proof

Reuse is not based on equal byte ranges alone.

The parser/frontend supplies certified unchanged/replaced structural regions. The
authored updater validates that evidence against the old/new CST and selected Content
ownership before reusing semantic records.

Mapped unchanged regions may share semantic storage, but their public origins still
describe the new source revision/positions through the persistent origin-placement
machinery.

## Supported regions

The current implementation replaces direct-child regions of the one root Content,
with no configuration or an unchanged structurally valid declaration. An edit whose
parser owner is nested, such as typing inside a `\story` body, widens to the one root
declaration holding that owner and replaces exactly that declaration, so its work
follows the edited declaration and not unrelated ones. Splicing within a declaration
is not implemented: an edit to a long story lowers that whole story.

A committed batch may contain several certified islands where the current parser
evidence and Content ownership permit it.

Root issues, a changed configuration and evidence that cannot be widened use canonical
full lowering.

The presentation producer can consume LOCAL publication with or without configuration
for existing literal insertion, ordinary ParagraphBreak and finalized ordinary DELETE
proofs. It follows the
ROOT_CONTENT reference and retains the updater's configuration/region restrictions;
it neither extends nested-owner proofs nor authorizes a new source edit. See
[EDITOR_VIEW_INCREMENTAL.md](EDITOR_VIEW_INCREMENTAL.md#certified-publication).

Restricted Strong/Emphasis ON/OFF uses the existing canonical multi-change path. A single
changed direct ordinary Paragraph can publish LOCAL in unconfigured and configured roots,
then issue a dedicated two-change presentation certificate. The actual selected
region must be one-to-one; a wider region can remain LOCAL authored but require full
presentation fallback. No wrapper-specific parser or authored region normalization
is introduced. Donor validation propagates operational allocation failures without
converting them to association errors; failed pair/certificate staging leaves outputs
unchanged and supports retry after source commit.

The presentation certificate can also describe exactly one populated Paragraph
replaced by one/two, or two consecutive populated Paragraphs replaced by one.
Candidate planner facts never alter canonical authored region selection. The consumer
checks the exact finalized transaction and actual LOCAL region, body slots, retired
old owners and unchanged immediate exterior identities before certifying. Wider
regions remain fallback. See [bounded Paragraph publication](EDITOR_VIEW_INCREMENTAL.md#bounded-paragraph-publication).

## Persistent storage

Reusable authored results use private page-based/persistent ordered sequences for
nodes, fragments, origins, issues/definitions and supporting indexes.

Unchanged pages/subtrees can be shared. Changed boundary pages and directory paths are
copied. Public handles remain result-local logical indexes; private persistent storage
IDs are not public semantic identities.

The flat full-lowering result remains supported as the independent oracle.

## Sidecar

The private sidecar retains reuse/publication metadata needed for a future update.
It is associated with one authored result/source revision and must not outlive or be
applied to unrelated state.

A full canonical rebuild can create a fresh eligible sidecar and resume incremental
updates.

## Lowering context

Incremental lowering uses the same semantic classification/building rules as full
lowering for the selected changed CST interval. It does not parse a source slice or
maintain a second semantic implementation.

Temporary staging wrappers establish the required Source/Document/Content context but
are not imported as extra authored nodes.

## Origins and source mapping

All published origins remain exact current-revision source coordinates. Reused
meaning never authorizes stale absolute origins.

Relative/private placement metadata allows unchanged semantic pages to survive source
shifts without rewriting every suffix origin.

SourceSet identity and revision validation remain separate from public byte positions.

## Definitions and issues

Definitions/issues affected by a changed region are rebuilt/reindexed according to the
current selected Content. Unaffected persistent catalog/index storage may be shared
where its proof permits it.

No resolver/environment result is cached here; authored lowering remains unresolved
and unevaluated.

## Publication and failures

Incremental publication is staged and failure-atomic. Allocation, retain, overflow,
validation or unsupported-proof failures never partially mutate the old authored
result.

When an optimization cannot prove safe reuse, the caller may use the full canonical
lowerer. Fallback is correctness behavior, not an edit failure.

## Correctness oracle

Every supported incremental update is tested against independent full lowering of the
same new source/CST.

Equality covers logical authored kinds/roles, child order, fragments, origins,
definitions/issues and source association while allowing different private physical
sharing.

## Complexity

For a certified local region, intended work scales with:

- parser-selected changed CST records;
- changed semantic owner/subtree size;
- persistent boundary pages/directory paths;
- local definition/issue updates.

It should not scale with every unrelated root child merely because source offsets after
the edit moved.

Current deterministic counters and benchmark entry points are summarized in
[VALIDATION.md](VALIDATION.md).

## Limits

Current incremental authored lowering does not provide:

- public persistent semantic IDs;
- cross-document/source reuse;
- resolver/evaluator caching;
- reuse of nested Content within one root declaration;
- undo/snapshot retention policy;
- collaboration identity.

Those remain separate architecture work.
