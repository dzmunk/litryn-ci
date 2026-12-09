# Incremental EditorView

[WHITESPACE.md](WHITESPACE.md) owns explicit-space behavior, including ordinary Paragraph whitespace normalization
and source-aware literal input.

EditorView is immutable, revision-local, source-linked presentation derived from the
authored result. Source remains authority; EditorView contains no geometry, selection,
undo state, source ownership, or serialization authority.

The full constructor remains the correctness oracle. Persistent storage and certified
publication avoid rebuilding unaffected presentation after eligible local edits.

A canonical source-flow owner can now contribute several logical Paragraph blocks.
The persistent store's one-block-per-owner representation explicitly declines that
shape with `CROSS_PARAGRAPH_FLOW`; canonical publication retains all blocks and
origins. Zero-block invisible flow can remain in the owner directory. Single-block
ordinary edits keep their established certificates and locality. A changed separator
restarts the enclosing source-flow neighborhood, not an isolated old display block.

## Presentation model

A view contains ordered blocks and runs.

Supported blocks currently include ordinary Paragraphs, those under the restricted Style
profile, and blank markers. Unsupported authored/profile shapes remain explicit
`UNSUPPORTED` blocks with source association rather than being silently flattened.

Runs retain:

- owning block;
- authored Text handle/fragment index;
- exact authored fragment;
- Strong and Emphasis profile marks.

Blankline markers use a block-level command-start target instead of a fabricated Text run.

Rejected Paragraph owners containing malformed core inline formatting can also
carry a separate read-only recovery item stream. They gain no writable runs or
empty targets. Full construction is its display oracle; persistent preparation
declines recovery views while preserving their usable flat storage. No certificate
is added for Style-contained recovery or diagnostic classification. The latter is
copied from construction-time canonical delimiter evidence, without borrowing CST
storage. No recovery fragment becomes an editable run. See
[EDITOR_RECOVERY.md](EDITOR_RECOVERY.md#current-source-read-only-presentation).

## Source and result association

A view records SourceId/revision/length metadata and borrows the exact authored result
through its lifetime.

`litryn_editor_view_validate_source()` rechecks source metadata association.
`litryn_editor_view_validate_result()` requires the exact construction-time authored
result identity. Handles are not portable between unrelated results.

## Persistent storage

Prepared views use private persistent block/run storage with fixed-capacity pages and
a balanced directory. Records store relative source/origin information so unchanged
pages can be shared when later source edits shift absolute positions.

The current page capacity is an implementation detail, not ABI. Persistent storage is
bounded by the editor's private capacity checks and may fall back to canonical view
construction when preparation/publication is unavailable.

Reverse source-candidate lookup descends stored summaries rather than scanning every
block/run.

## Certified publication

Incremental publication requires explicit producer proof tied to the exact source
transition and old/new authored results. Presentation never invents a local update
because two projections happen to look similar.

Current certified shapes include:

- ordinary local literal insertion: one old owner to one replacement owner;
- ordinary MIDDLE ParagraphBreak: one affected owner region to two resulting owners;
- supported ordinary partial deletion: one changed owner with exact finalized source mapping;


Literal insertion, admitted Paragraph deletion and ordinary MIDDLE ParagraphBreak
can be certified in roots with or without unchanged valid configuration. The
configuration is a real non-rendering owner. Owner ordinals therefore need not
equal visible block indexes. Formatting retains its dedicated batch certificate;
changed edit shapes never borrow an unrelated insertion certificate.

ROOT_CONTENT identifies the one source-wide Content. Certificates carry old/new
root origins and exact source correspondence; there is no wrapper interior or
outer-shell proof. A configuration change, conflict or unsupported region takes
the normal canonical fallback. A verified unchanged leading configuration in a
parser dependency region can be retained without rebuilding it. This proof checks
its source extent, unchanged prefix and current standalone placement.

Persistent gaps use the root Content extent. Comments
remain barriers when their preservation cannot be proved.

The updater projects only changed owners, path-copies the required persistent pages
and directory nodes, adjusts relative origins, and shares all certified unaffected
storage.

If the proof is absent, malformed, associated with the wrong result/SourceId/transition,
or describes an unsupported shape, the caller uses canonical construction.

## Bounded Paragraph publication

The existing private regional replacement facts express exactly `REPLACE_1_WITH_1`,
`REPLACE_1_WITH_2` and `REPLACE_2_WITH_1` through old/new counts `(1,1)`, `(1,2)` and
`(2,1)`. There is no public enum or general region transaction mechanism. The owning
range and populated-join planners attach candidate old Paragraph handles and expected
counts only after successful source-plan finalization. They mutate no authored/View
state and retain no projection. Ordinary DELETE, REPLACE_LITERAL and MIDDLE evidence
remain separate and unchanged.

The plan reader validates the exact source object/result/transition association,
revision, complete ordered edits and every committed inserted byte. A combined envelope
is placement metadata; it never replaces a multi-edit transaction. The authored consumer
requires one actual LOCAL canonical region with exactly the proposed old/new counts.
It checks the root Content extent, each old Paragraph at its exact consecutive slot,
each new Paragraph in order, retired old locators, unchanged immediate exterior
identities and mapped origins. The entire footprint must stay in the consumed owner
or two-owner envelope, including their internal separator; exterior gaps stay exact.
It does not search for a smaller region inside a wider canonical parser replacement.

The persistent consumer independently re-reads unconfigured and configured roots, bounded old/new slots,
locators, origins, gaps and immediate exterior identities. Its old directory must
contain the same visible Paragraph owners. The existing canonical one/two-owner builder
projects the new owners, including all contexts, fragments, marks and origins. Only
populated ordinary Paragraph profiles qualify. One payload page and directory paths
are staged before atomic publication; every unrelated owner stays shared. No second
Paragraph projector exists in certification. The certificate borrows only its exact
result pair and retains compact facts after the source/update plans are destroyed.

Replacing `important` with `useful` in `\strong{important} word` uses this
one-to-one Paragraph proof, including beside unchanged root configuration. The
Strong envelope stays exact; its changed Paragraph is projected once and exterior
owners stay shared. This is normal local publication, not recovery or direct
LiteralBytes replacement proof. A wider canonical parser region still refuses the
bounded proof and requires full-view construction.

This covers cross-scope selected deletion/replacement, populated selected Enter and
populated joins. Carets and ranges come from
the finalized source plan, independently of topology. Selected Enter producing a blank
marker or vacancy, wider canonical regions, unsupported profiles and rejected/incomplete
proofs retain canonical fallback. A proof miss after commit is not an editing refusal.

## Reference-browser Paragraph replacement

A successful persistent publication exposes a private value description containing the
current visible-block prefix, one/two consumed and produced blocks, and aggregate
old/new run counts. Owner ordinals are not block indexes. The description is separate
from work counters and retains no old view, source offset, certificate or user anchor.
The host exposes it only after successful relocation/adoption, bound to the immediate
old/new host and bridge publications. Reload, stale descriptions, no-op/refusal and
canonical recovery never authorize replay.

The shared block builder stages exactly the new blocks. The browser checks the old
publication, maintained bindings, current block/run counts and actual adjacency for a
two-block replacement. Active vacancies and presentation aids are not counted as engine
blocks. Only consumed block bindings retire; every exterior block and Text node keeps
identity. Run ordinals remain block-local and resolve through current C metadata.
Saved input/range/geometry points retain their original publication and fail when stale.

The maintained block array splices its bounded replacement. Retained entries resolve
their current ordinal lazily once per publication; their creation-time DOM binding tags
are never rewritten as suffix ordinals. Array position maintenance and a first lookup
can still scale with block count, but no exterior DOM subtree or run metadata is rebuilt.
This is a reference-host binding model, not a general rendering framework.

Full load/reload, canonical publication, marker/vacancy transitions and unproved
changes rebuild fully and retire the binding epoch. Any post-commit staging/binding
failure tries a full render from current engine state, then disables presentation if
that fails. It never rolls source back or replays the intention. Exact current selection
restoration and normal caret reveal follow both paths. The source preview still copies
the complete source; selection restoration can force document-sized browser layout.
Benchmark observations separate these costs from bounded DOM construction.

## Literal range replacement

Literal source planning first enforces the [generated-command boundary invariant](WHITESPACE.md#generated-command-boundaries).
An unsafe SPACE suffix produces no plan or certificate. Canonical fallback applies
only after a structure-preserving source transaction has been admitted.

The existing literal planner issues distinct private `REPLACE_LITERAL` proof after
successful nonempty replacement finalization. Proof admission remains a noncollapsed
selection contained by one LiteralBytes fragment in direct ordinary-Paragraph Text,
in a root Content with or without configuration. No browser or source-diff heuristic
issues proof. Raw finalizer plans, source-identical requests, collapsed insertion,
Unicode deletion, wrappers and structural operations cannot acquire replacement proof.

Visual mapping and literal replacement additionally admit contiguous supported
fragments of one Text with direct ordinary-Paragraph ownership. These newly admitted
atom/multi-fragment selections do not acquire replacement proof. Parser/authored
updates retain their established locality, while presentation uses canonical fallback.
No insertion/deletion/formatting certificate is substituted. A later eligible edit can
resume certified local presentation.

The proof binds source object/SourceId, old result and syntax publication, selected
Text/fragment/body, ordinary Paragraph envelope, original selection, emitted change,
retained prefix/suffix, encoded insertion lengths and exact finalized post-caret.
Certification verifies every committed inserted byte against the owned finalized plan
payload, without a fixed payload limit, hash substitution or second payload copy.
The certificate retains compact validated facts and borrows only its exact result pair;
it remains consumable after edit/update plans and parser evidence are destroyed.

Local coverage requires canonical LOCAL authored publication replacing exactly one
ordinary Paragraph by one ordinary Paragraph, preserving its placement and external
gaps. Growing, shrinking and equal-length changed transactions qualify. The selected
root Content extent determines persistent placement; exact owner boundaries
bound edits and preserve adjacent configuration.
Canonical profile projection rebuilds the affected Paragraph and may change fragment
and run topology. Unaffected pages, relative origins, marks and suppliers remain shared.
The affected Paragraph child ownership check is counted; there is no unrelated-owner
search or suffix-origin rewrite.

Named witnesses include `important` replaced by `useful`, `different` or
`extraordinary`, partial/multiword and whole-Text replacement, Unicode and literal
command-looking input. At the first Paragraph, `x1. next` becomes ` 1\. next`:
the source footprint removes `x1.` and inserts ` 1\.`, while the finalized caret
is immediately after the inserted space. It is not the emitted footprint's end.
At a later Paragraph start this shielding edit produces a wider canonical region
and retains full-view fallback. A following interior replacement can resume local
publication. Proof misses never narrow source-planner admission or relabel nested
parser evidence. Full parser/lowering/profile/view construction remain independent
oracles. Recovery presentation receives no replacement certificate.

Source-identical replacement resolves the planner's collapsed caret in the existing
immutable view without source revision, parsing, lowering, certificate, reconstruction
or publication change; subsequent typing uses that target. Changed publication stages
and exact-affinity relocation remain failure-atomic, with canonical recovery after a
committed source edit. Browser focus, selection freshness, duplicate suppression and
supported input restrictions are unchanged; disposable DOM rebuilding is separate.

## Restricted wrapper publication

The named Strong/Emphasis private operations share one inline-format planner
that certifies ON and OFF in ordinary
Paragraphs directly owned by root Content. The operation is private `SET_WRAPPER` with an explicit known kind; generic command-looking replacements
cannot produce it. A separate private visual-range action and host coordinator route
both known kinds to this planner; collapsed actions retain their own contract.

The finalized plan binds the exact source object, SourceId, old result and syntax
publication, selected Text and enclosing Paragraph extent, requested kind, ON/OFF outcome, and
noncollapsed post-selection. The certificate copies both ordered changes and their
bounded payload (including OFF shielding), plus the exact opening spelling verified
before source commit. Kind and spelling are checked together, rather than by width alone; OFF cannot rely on deleted width alone. The kind-specific opening
is 4 bytes for Emphasis and 8 for Strong. No planner arrays/payloads are borrowed.
The retained interval between changes is exactly the selected word. Both changes
are verified against the finalized transaction and committed inserted bytes. A
combined envelope supports checked placement arithmetic only; it never replaces the
two source edits or copies the selected word back to source. Other operations retain
their existing one-change predicates.

Canonical parser evidence must select exactly one direct Paragraph replaced by one
Paragraph. Existing multi-change parsing and LOCAL authored publication provide that
evidence without a formatting grammar or nested-evidence relabeling. Body/shell and
unchanged boundary correspondence use the complete transition. Projection rebuilds
the affected Paragraph canonically, including Text ownership, run splits, marks and
supplier origins, in one payload page; unaffected owners and relative origins share
persistent storage. Work may scale with the affected Paragraph, not unrelated owners.

A later Paragraph-start edit can include its predecessor in the canonical parse
region. That supported edit retains canonical presentation fallback. Unsupported
profiles, recovery, ineligible shell or unproved region/placement do not gain a
certificate or change source-planner admission. No-op ON/OFF requests publish nothing.

Both source-selection endpoints and affinities remain authoritative. The private
selection-range mapper now represents the retained word after ON, OFF and no-op
requests, including BEFORE_NEXT strictly inside a merged LiteralBytes run after OFF.
It returns both endpoints together within that continuous run, with exact current
source/result/view association. It does not change canonical projection, preserve
unnecessary runs or retry another affinity. The collapsed API deliberately retains
its canonical interior BEFORE_NEXT miss as a negative witness. See
[CARET_QUERIES.md](CARET_QUERIES.md#affinity-preserving-selection-mapping).

## ParagraphBreak placement

Ordinary START/END, gap Enter/typing and marker expansion use canonical presentation
fallback. A gap-only source change may retain the semantic owner count; no replacement
block or operation proof is fabricated. Gap affordances derive from current source
and root Content boundaries, separately from the canonical block/run stream.
Ordinary MIDDLE retains its existing one-to-two split proof, bound to the actual
finalized component plan and canonically projected ordinary owners. Non-MIDDLE ParagraphBreak facts fail closed in both certification and persistent
view consumption.

## Deletion publication

Certified ordinary deletion carries a finalized semantic deletion proof plus exact
old/new owner correspondence. Both authentic routes use it: collapsed deletion
performs grapheme discovery; checked selection deletion validates two endpoints.
Both retain original-domain and survivor-seam Unicode validation. Fixed-format
leaf and complete envelope removal, complete HardBreak removal and partial Text
deletion beside retained forced-line formatting share this mechanism. Certification does
not infer admission from bytes, cluster count or source shrinkage. Generic source
empty replacement is unmarked. Formatted partial staging retains the finalized
mark; complete envelope removal attaches it only after its final batch succeeds.
Whole-visible clearing cannot produce it. The Text planner still records
`hard_break_projection` for other operations; that fact alone no longer excludes
authentic DELETE publication.

The proof reader binds the source object, result, exact transition and final
collapsed post-selection, and compares every committed payload byte against the
owned plan. A selected deletion of `[3,6)` in `aa www zz\n` finalizes
`[3,7) -> "\space"`, source `aa \space{}zz\n`, post `3/AFTER_PREVIOUS`.
The source grows by four bytes. Generic empty replacement still returns
`3/BEFORE_NEXT`; its equal resulting source does not authorize DELETE evidence.

The certifier requires actual LOCAL authored publication, one region replacing
one ordinary owner with one populated Paragraph, the selected old owner, body
shell/interior bounds, locators, exact source extents and unchanged neighbor
correspondence. It does not search for a smaller owner inside a wider canonical
region. Deleting a nonfirst Paragraph prefix can replace two canonical owners and
therefore remains fallback, even when display stays in one Paragraph.

The persistent consumer independently checks the exact old/new result pair,
exact source object and current syntax publication, allocator/domain, stored old owner locator and
extent, body/gap/neighbor facts, new canonical owner projection and complete source
width. It stages one changed owner and shares unrelated owners before one final
publication. Unrelated formatting, markers or unsupported owners do not
disable this path. Detached certificates retain compact facts and borrow their
result pair; they retain no Unicode state, projection, frontend or payload buffer.
The edit plan owns payload until certification, then can be destroyed before view
consumption. Full reconstruction stays independent.

## Failure and fallback

Persistent publication is an optimization, never authority.

- preparation failure may leave a usable flat view;
- publication failure after source commit triggers the host's canonical derived
  recovery path;
- unrecoverable derived failure keeps source readable/saveable and disables editor
  presentation rather than rolling source back;
- all operational errors preserve published immutable snapshots.

## Caret relocation

After source/view publication, the host relocates the plan's exact source caret using
the current view's source summaries plus streaming caret queries. Relocation does not
reuse old visual ordinals or snap to neighbors.

See [CARET_QUERIES.md](CARET_QUERIES.md).

## Regression gates

Tests compare incremental publication against a freshly constructed canonical view,
including every block/run field, copied display bytes, marks, origins, source/result
association and exact relocated target.

The deterministic performance gate is bounded changed-owner/profile/page work at
large Paragraph counts. Representative current observations are in
[VALIDATION.md](VALIDATION.md).

`root_configuration_publication` in `tests/test_editor_view_persistent.c` exercises unconfigured and configured roots,
with and without an unchanged unsupported invocation neighbor. Full matrices keep changed
owner size fixed while varying unrelated owner count; full frontend/authored/view and
relocation oracles remain independent of measured publication.

HorizontalWhitespace uses the generic atomic fragment representation and reusable
owner storage. Existing insertion/deletion proofs apply only to their actual finalized
transactions; unproved seam/structural shapes fall back. Collapsed-atom range replacement
retains the multi-fragment canonical-view path. Simple one-space LiteralBytes sentences
retain the established certificate and locality gates.

## Paragraph-edge projection

The private view (`LITRYN_EDITOR_VIEW_VERSION`) carries source suppression extents and same-Text ordinary
suffix facts (additional source bytes and wholly suppressed fragment count) without altering authored
fragment origins. Fully suppressed profile events produce no run; surviving literal
runs copy only their visible source slice. Persistent payloads retain these extents
through origin shifts and sharing. Profile projection recomputes the affected whole
Paragraph, including soft-newline folding and fixed-formatting separator collapse.
Supplier provenance stays whole while its last visual endpoint extends through the
folded same-Text sequence. Persistent storage retains these relative extents; no
per-byte allocation or authored coalescing is introduced. Existing operation proofs
remain authoritative: new unproved projection/transaction shapes fall back to full
canonical presentation, while unrelated owners remain reusable.

## Source-authored blank Paragraphs

BLANKLINE blocks have no runs and retain the real command envelope plus its
command-start empty-target anchor. These relative origins participate in persistent
preparation/sharing. Literal marker replacement has no dedicated certificate and
uses canonical view fallback; existing certified edits in unrelated owners still
share unchanged marker payloads. No proof predicate is weakened.

Gap/blank-marker directional correction uses canonical presentation fallback for changed
source transactions.
Selection-only retreat/advance retains the exact view and publication, with no parse/lowering/
view reconstruction; only current target/domain validation and relocation run.
Unchanged marker/gap neighbors retain their existing reusable-storage eligibility.

Ordinary final-grapheme clearing changes a populated Paragraph into a BLANKLINE
owner and can grow source. It carries no partial DELETE or range-replacement proof. The common coordinator uses
canonical presentation fallback and exact POST_BLANKLINE relocation. Newly created
markers remain eligible for reusable storage and persistent preparation; subsequent
eligible edits elsewhere retain local publication and unaffected-owner sharing.

Marker removal from an ordinary Text edge uses the same canonical fallback as
gap/selected-marker removal. Retaining a Text post-target does not make the source
transaction an ordinary partial DELETE certificate. Shared authored storage and
subsequent certified Text edits preserve unrelated-owner reuse.

## Selected-content deletion publication

Eligible ordinary partial DELETE_SELECTION uses the common finalized
[deletion proof](#deletion-publication), without becoming collapsed discovery or a
nonempty REPLACE_LITERAL operation. Complete-visible Paragraph-to-marker transitions,
unsupported profiles and wider canonical regions retain presentation fallback.
Parser/authored reuse remains available; subsequent eligible typing can publish locally.
Old results/views remain immutable and post-commit recovery reads authoritative source.

HardBreak runs retain typed LF, complete command origin and derived same-Text
line-prefix/ordinary-suffix coverage. Persistent payloads store relative extents
and hidden-fragment counts through source shifts. Already-admitted semantic deletion
uses the common DELETE proof for populated one-owner results, including a surviving
HardBreak without glyphs. Hard-break insertion and affected-owner literal edits retain
their existing fallback; this does not fabricate INSERT_LITERAL/REPLACE_LITERAL evidence.
Unchanged neighboring hard-break owners do not disable authored/view reuse.

Fixed-format leaf/envelope deletion uses the common structural DELETE proof after
complete source staging. Bounded populated range deletion/replacement, selected splitting
and joining use the regional proof above. Collapsed formatted scope splitting and new
substring formatting retain fallback; they do not acquire ordinary MIDDLE or direct-wrapper evidence. Existing
direct certified operations and their unaffected-owner sharing remain independent gates.
