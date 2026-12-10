# Implementation task: a cohesive language and responsive visual editor

**Superseded in part (18 November 2026):** the language work moves to
[LANGUAGE_12_TASK](LANGUAGE_12_TASK.md). W5's and W6's override/reset acceptance is
replaced by artwork inputs, decoration lists, fields and detaching a copy; W7's manifest
route by `\command` signatures; the language parts of W1–W4 and W9 by the iteration-12
vocabulary. W10–W12 (typography output, incrementality, capacity and responsiveness)
remain in force.

**Status: assigned; implementation is partial and acceptance is pending** (every W1–W12 row in
[STATUS](STATUS.md) remains open; the responsiveness targets are a named blocker). This is the active
development brief. It describes required work, not capabilities already delivered.
[STATUS](STATUS.md) remains the account of what actually works. Read it, this brief,
the owning contracts, and the relevant implementation and tests before changing a
subsystem.

## 1. Purpose, authorization, and completion

Develop Litryn into an elegant, readable standalone publishing language whose
structure also enables a capable, responsive visual editor. Keep the successful
ownership model, consolidate inconsistent interfaces, and make small edits cause
appropriately local work. Deliver implementation, integrated authoring, standalone
examples, documentation, and evidence together.

The maintainer explicitly authorizes broad changes. Litryn is unreleased: syntax,
schemas, names, internal APIs, storage, protocols, GUI workflows, and experimental
features may be redesigned, replaced, or removed. There is no requirement to retain
legacy spellings, compatibility aliases, parallel language modes, or obsolete
runtime routes. The number of existing call sites or examples is not a design
reason to preserve an inferior interface. Update controlled examples and fixtures
deliberately when the current language changes; Open must never migrate user bytes.

This is an implementation task, not a request to stop after another proposal or a
cosmetic documentation cleanup. Make routine design and implementation decisions
using this brief and repository evidence. Continue from the actual current branch
and preserve user work and useful completed implementation. Do not restart the
project or replace sound subsystems merely to obtain a clean slate.

The mandatory scope is workstreams **W1–W12** and their acceptance requirements.
Section 16 explicitly assigns broader features to follow-on work; that list does
not excuse deferring mandatory items. A completed stage is a checkpoint, not
completion of the whole task. If a required gate or outcome remains blocked, leave
the task incomplete, state the exact blocker and evidence, and finish unaffected
work. A successful test runner, updated documentation, or reduced transport size
does not by itself establish a usable or responsive product.

The instructions here supersede older restrictions and future-scope decisions
where they conflict with this authorized consolidation. Preserve the durable
correctness, source, trust, ownership, and evidence requirements in section 3.
Revise the owning contracts as implementation lands rather than accumulating
contradictory descriptions. Do not retain several spellings for the same decision.

## 2. Starting evidence and design diagnosis

The review baseline is
[`bffe4c88`](https://github.com/dzmunk/litryn/commit/bffe4c88e070761ae5204837344aa42d1e74f519)
on `language-semantic-vocabulary`. Refresh the current implementation before acting
on a finding; do not assume a later branch still has the same defect.

The baseline already has explicit stories, fixed pages, intrinsic flows, an ordered
object tree, drag actions, group transforms, clips, alpha masks, true group opacity,
image-sample adjustments, shared edits, local overrides, and authored output
participation. Build on those capabilities. Earlier descriptions saying drag or
all output control is absent are obsolete.

The remaining problems are concentrated at boundaries:

| Area | Baseline problem | Required direction |
| --- | --- | --- |
| Visual objects | Common operations are admitted on different kinds and often require a wrapper | One common visual contract with typed content |
| Styles | Several field organizations and cascades; mandatory empty `properties` | One consistent schema and resolver |
| Placement | Fixed frames have geometry; generated regions are paint markers over flow-specific geometry | Shared region geometry and composition |
| Reuse | Text-only parent furniture, text-free artwork, narrow library exports | Mixed reusable visual compositions |
| Extensions | Manifest and Lua both declare signatures; generated Content has weaker semantics | One signature and one semantic Content vocabulary |
| GUI | Ordinary authored text loses visual editing in transformed frames or literal inputs | Complete source-backed authoring workflows |
| Performance | Local parsing can feed full authored lowering; publication evaluates/captures all stories | Dependency-based work and earlier reuse |
| Capacity | 32 total resolved pages and search limits shape ordinary author choices | Explicit, evidenced implementation profiles with realistic capacity |

The latest browser campaign in [EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md) measured
production commit `434e8980`; the two commits through the review baseline changed
only documentation. Its selected medians are below, in milliseconds. Paired values
are two separate session medians, not a confidence interval.

| Fixture and route | Usable visual caret | Current source preview |
| --- | ---: | ---: |
| Field Notes, native Chrome | 306 / 393 | 322 / 402 |
| 14-page report, native Chrome | 781 / 657 | 735 / 748 |
| 14-page report, Wasm Chrome | 1581 | 1403 |
| 14-page report, Wasm Firefox | 1876 | 1732 |

These are repository-reported measurements with five samples per endpoint per
session, unrecorded power state, and up to 39% session variation. They establish a
substantial responsiveness problem, not a meaningful p95 or a speed comparison
with Affinity. The full frozen measurement schedule remains required.

A separate review experiment built the baseline native core and inserted one
character in the first of two explicit stories. Only the second, unrelated story's
size changed between cases. Parsing stayed incremental, while authored updating
reported `BOUNDARY`, one full-lowering call, and zero local syntax visits:

| Unrelated paragraphs | Source bytes before edit | Full syntax records visited | Full semantic records produced |
| ---: | ---: | ---: | ---: |
| 1 | 226 | 106 | 316 |
| 100 | 5176 | 601 | 1504 |
| 1000 | 50176 | 5101 | 12304 |

Every result matched independent full lowering. This was a frontend counter
observation, not a GUI timing or a claim that the largest input fit the publication
capacity. Reproduce the behavior in normal durable tests, then fix it. The relevant
paths are `src/authored_update.c` and `cli/live_session.c`. An outer counter named
`incremental` can still count an internal full fallback; measure actual work.

## 3. Durable design and correctness requirements

Preserve these semantic responsibilities, even if a surface spelling changes:

- Stories own flowing content. Frames place it. A flow owns a story's intrinsic
  continuation. Fixed pages and flows contribute to page order. No story name,
  including `main`, has special behavior.
- Root source contains declarations, not implicitly owned prose. Empty source
  creates no story, frame, or page. An unplaced story remains intact and diagnosed.
  Anonymous Content is legitimate in explicit receivers such as captions,
  headings, arguments, and independently repeated furniture.
- Page order, reading order, frame-thread order, and paint order are separate.
  Sibling order is the sole paint order within the visual tree; renaming does not
  restack, and restacking does not rethread. Avoid a competing `z` or layer registry.
- Document configuration holds defaults and logical relationships and creates no
  hidden placement. A concise flow may use documented language-defined defaults.
  Geometry must never be inferred from previous pages, background artwork, a GUI
  preset, selection, or browser state.
- A starter/template is prewritten ordinary source copied at New, with no ongoing
  relation. Libraries and reusable instances are explicitly live relationships.
- A continuing authored relationship, such as intrinsic pagination or image fit,
  belongs in source. Fit once, extend once, alignment gestures, selection, zoom,
  temporary isolation, and workspace arrangements are GUI assistance. An action
  writes ordinary source when it changes the document. A preview/output choice
  that changes rendering must have an explicit equivalent in standalone operation.
- Rendering never rewrites source or serializes generated pages as authored pages.
  Source, visual editing, formatting, and history use the same atomic byte journal.
  Preserve unedited bytes, comments, malformed input, BOMs, and line endings.
  Refusals leave source available and failures leave no half-committed changes.
- Source identity, revision, publication identity, layout instances, and edit
  authority remain distinct. Reused immutable data receives fresh valid bindings;
  stale geometry or provenance alone never authorizes a source edit.
- Parsing, lowering, Open, inspection, and completion never execute extensions.
  Evaluation trust remains explicit. Generated text is literal and never reparsed
  as source. Only genuine proved forwarded inputs gain visual editing authority.
- Preserve portable C17, the clean C ABI, caller-owned allocation, bounded memory
  and work, checked overflow, cancellation, and allocation-failure behavior. Core
  remains independent of mandatory runtime, OS, graphics, or network providers.
- Preserve exact quantities, defined rounding and coordinate spaces, native text
  geometry, glyph/font identity, and independent full/cold/numerical oracles.
  Preview and output honor the same authored typography; no typing-time downgrade,
  optimize-on-idle quality switch, silent truncation, or hidden composer change.

No-legacy authorization permits removing redundant implementations and source
options. It does not permit deleting independent witnesses merely because they
make a refactor difficult. Move still-useful oracles and negative controls to the
appropriate current subsystem. Deliberate semantic changes may change expected
output; specify and test those changes instead of requiring false byte equality
with the old language or silently weakening the new oracle.

## 4. W1 — One common visual-object contract

Every placed visual object is represented directly in one object tree and the
Layers panel. A group is an object containing ordered objects. No additional
mandatory `layer` wrapper is needed around each image, graphic, or frame. Story,
style, resource, and geometry definitions are not placed layer rows; paragraphs and
glyphs do not each become authored layers.

Implement direct transform, opacity, clip, and mask support on visual leaves and
groups, using one typed schema, defaults, validation, processing-order contract,
inspection model, and source planner. Reuse that schema in GUI controls and local
overrides. Keep typed payloads: image resources and fitting, frame content and
regions, graphic geometry/paint, and group children.

Preserve true compositing. A group's opacity applies to its finished composite,
not separately to its children. A child cannot cancel an ancestor's clip, mask, or
opacity by setting a neutral value. Neutral groups and default common properties
must not force offscreen surfaces or unnecessary rendering passes. Internal
normalization to compositing scopes is allowed without requiring authored wrappers.

Specify the coordinate space and processing order of each common operation once.
Clipping limits painting; alpha masking modulates coverage; neither changes text
composition or logical reading order. Keep clipping and masks distinct. A shape's
Boolean operands remain editable geometry, with a deliberate Convert to path action.

Support named and inline forms of the same typed geometry/artwork inputs. A one-off
mask must not require an unrelated global declaration solely because the current
backend stores named artwork. Named definitions remain useful for reuse. Panel
attachment rows must expose real typed relationships without duplicating the
source model or inferring clipping from arbitrary nesting.

The current `adjust` operation is correction of source-image samples. Preserve or
rename it clearly as a typed image operation. General adjustment of a completed
mixed group is a separate capability; do not distribute it to leaves or silently
rasterize output to pretend parity. Section 16 governs broader composite effects.

**Acceptance:** direct leaf effects match an equivalent single-child group under
matching coordinate/effect order; overlapping children prove true group opacity;
clips, alpha masks, nested scopes, and Boolean geometry agree across native proof,
SVG/PDF where supported, browser/native preview, and independent output checks.
Adding a harmless group preserves appearance and leaf order. Type-specific fields
remain precisely validated.

## 5. W2 — Complete transforms and visual editing

Choose and document a transform representation sufficient for normal composition
and appearance-preserving reparenting. Readable named operations may lower to an
affine representation. Address nonuniform scaling, rotation, reflection, and any
required shear; the current positive-scale/rotation subset must not impose a
permanent sequence of editing exceptions. Define singular transforms, numeric
bounds, and exact failure behavior. Origins are explicit authored values, not
selection-derived bounds that change when children are edited.

Make native text queries identify a specific frame and operate in its local space.
Map pointer positions through the inverse accumulated transform; transform carets,
selection polygons, highlights, and navigation geometry back to page space.
Rotating or scaling an ordinary frame must not make its authored text Source-only.
Overlapping local boxes in different transformed frames must not make frame
identity ambiguous.

Preserve layout distinctions: scaling composed text paints the same lines at a
different size; resizing a frame recomposes it. Group movement does not also move
each descendant a second time. Deleting placements preserves story text and repairs
links. Reparenting preserves world appearance when representable and explicitly
diagnoses a genuinely unsupported case.

Neutral grouping/ungrouping preserves geometry and contiguous leaf paint order.
Noncontiguous grouping must expose any restacking rather than silently changing
overlap. Effectful ungrouping preserves an equivalent representation when one
exists; it may refuse when flattening cannot preserve a composite effect. Never
distribute group opacity as a shortcut.

**Acceptance:** edit text, navigate, select, replace, delete, and Undo in rotated,
scaled, translated, nested, and overlapping frames; reparent through nonuniform
transforms; reflect an admitted object; verify no double movement, source drift,
stale authority, or changes to unrelated siblings. Test native and browser-owned
routes and output equivalence.

## 6. W3 — One style schema and resolution model

Consolidate document defaults, named styles, story applications, inline overrides,
paragraph overrides, and generated Content around one consistently named typed
schema and resolver. Choose the final field organization deliberately and update
the whole surface, including SDK, completion, GUI, examples, and diagnostics.

Make unused sections optional. A base-only or paragraph-only style must not require
`properties: ()`. Give composer policy one canonical location and cascade with
the other composition choices. Remove redundant story shortcuts and alternate
schema routes when they express no distinct intent.

Keep text and paragraph scopes explicit. An inline style must never establish a
paragraph because a record was added; a block receiver must keep its structural
meaning when an override is empty or removed. Preserve omitted/inherited versus
explicitly set values, including an explicit value currently equal to its supplier.
Document role defaults and role-style bindings; avoid hidden exceptions tied to
names that cannot be inspected or explained in the GUI.

Audit advanced options by real author intent. Keep useful leading, alignment,
hyphenation, spacing, keep, widow/orphan, and optical controls. Decide whether
`score-only` and numeric expansion/tracking limits justify their complexity.
Remove unsupported or redundant choices rather than retaining a one-choice control.
If an algorithmic option leaves the language, retain useful numerical/reference
coverage at engine level. Authors must not need optimizer-budget expertise to
compose an ordinary article.

**Acceptance:** inherited defaults, named chains, local overrides, explicit reset,
role styles, inline/block boundaries, and generated Content resolve identically
through source, GUI, SDK, and standalone publishing. Effective-value explanations
name the actual supplier. Introductory forms omit irrelevant composition settings.

## 7. W4 — Shared geometry for fixed and intrinsic placements

Retain a concise simple flow with complete language-defined page/body defaults.
Make fixed and generated text placements use one underlying region geometry,
inset/column model, composition contract, and coordinate rules. A generated page
must be able to use deliberately positioned regions, not only a special
page-minus-margins/equal-columns layout.

Explain and consolidate `frame` versus `region` accordingly. A marker that only
selects paint order must not masquerade as a second independent geometry object.
Keep ownership explicit: a flow instantiates continuation destinations for one
story; repeating ordinary story-consuming frames must not create competing
consumers or duplicate text. Define the order in which a story consumes multiple
regions independently of their visual stacking.

Provide an ordinary report form and a designed publication witness with multiple
positioned regions and an alternate opening or left/right arrangement. Express
shared and occurrence-specific geometry through the same model, with deterministic
effects on sizing, retention, overflow, and recomposition. Avoid a growing list of
unrelated flow-only switches. Resolve or precisely diagnose any layout dependency
cycle before attempting unbounded iteration.

**Acceptance:** equivalent fixed/generated regions produce equivalent composition;
the designed-page example flows without duplicate consumption or hidden GUI
geometry; growth, shrink, overset, keeps, Undo, and standalone output remain correct.
Examples requiring exact geometry state it explicitly; simple examples may use
documented defaults.

## 8. W5 — Reusable mixed compositions and instance ownership

Replace the permanent separation between text-only parent furniture and text-free
artwork with a coherent reusable visual composition model. Instances participate
in the ordinary visual tree and share common operations, property resolution, and
inspection. Consolidate existing mechanisms rather than adding an overlapping
component language, second scene model, or macro-to-source conversion path.

The decisive example is a reusable branded header containing a logo, a rule, and
text, used in at least two genuinely different page/flow contexts. Repeated text
has explicit independent/repeated-content semantics, distinct from consuming a
flowing story. A reused frame reference must not silently duplicate or steal story
content. Define instance identity, bounds, references, cycle detection, shared edit,
local override, and reset. Page-parent authoring can remain a useful convenience
built on this mechanism.

Allow libraries to export the resulting reusable declarations, including geometry
and artwork where appropriate. Replace depth-one import architecture with a
bounded, cycle-checked dependency graph. Preserve file identities, qualified names,
digest-based parsed reuse, writable versus pinned dependencies, and explicit trust.
Shared-file edits have their own honest history scope; do not silently record them
as edits of every dependent document.

**Acceptance:** reuse the mixed header twice, change it once for all instances,
override one instance, reset it, reopen the packaged project, and compile without
the GUI. Include nested dependencies, a cycle, a missing dependency, a changed pin,
and an unaffected dependent whose work is reused.

## 9. W6 — Occurrences, overrides, and output participation

Keep positional pinning explicit: occurrence N is the one-based ordinal within a
named flow, not a physical document page number, displayed folio, source offset,
or enduring identity of a passage. Adding content before it may change which text
appears there. Content anchoring is a separate relationship; do not disguise one as
the other.

Preserve and document the distinctions between shared editing, adding a local
object, and overriding a shared object. Use the common property schema to determine
valid local overrides, including the newly generalized common visual properties;
do not maintain a second ad hoc field list for each kind. Specify override order,
reset, source identity, unsupported topology changes, and missing targets.

A pinned local object retains its page. Empty groups/blocks do not. An override
alone does not create or retain a nonexistent occurrence unless the design
explicitly replaces that policy with an equally clear contract and updates all
tests and examples. Define insertion anchors, direct/nested target rules, tie
ordering, rename/delete behavior, and lifetime under shrink. Changing an occurrence
must never silently mutate its shared declaration.

Keep temporary Hide/Isolate/Lock clearly separate from authored output policy.
Expose author-visible output participation consistently in inspectors, source,
SDK, preview configuration, and CLI. Decide and implement a coherent bounded policy
for text-bearing objects: explicitly specify paint participation, layout
consumption, semantic/reference participation, accessibility, and page retention.
Support useful proof-only annotations with explicit ownership; do not silently
consume final story text in invisible frames. Do not infer output rules from an
unlabelled temporary eye control. Preserve reproducible final/proof page counts
unless the authored relationship explicitly says otherwise.

**Acceptance:** shared/local/reset journeys; multiple insertions at one anchor;
renamed/deleted anchors; content shrink with pinned and override-only cases;
proof-only annotation output; and source/GUI/CLI agreement about what is visible,
what consumes text, and what retains a page.

## 10. W7 — One extension signature and semantic Content model

Use one declarative command signature with an implementation bound to its
identifier. Completion, documentation, validation, defaults, enums, and constraints
must come from that signature without running Lua. Remove the requirement that an
author maintain identical signatures in a manifest and `doc.define`, and eliminate
parallel verified/unverified authoring routes that duplicate the same purpose.
Keep binding validation before callbacks and the existing typed, bounded boundary.

Give custom enum/symbol parameters a deliberate typed representation consistent
with native conventions. Do not silently coerce strings and symbols. Keep
registration collisions, undeclared implementations, and signature/implementation
misuse precisely diagnosed.

Provide the same meaningful native semantic Content vocabulary to authored and
generated content: headings with labels/numbering, links/references, lists/items,
figures/captions, and admitted paragraph/composition settings. Generated content
remains read-only unless a real forwarded source input independently proves
editability. Semantic richness and edit authority are separate concerns.

Define deterministic generated identities, namespaces, duplicate/missing reference
diagnostics, logical ordering, and numbering across repeated calls. Retain lazy
reachability and exact dependency accounting. Review fresh-VM/setup costs and
per-call caching only through an explicit purity/dependency contract; do not hide
mutable execution state in the document model or execute setup merely to inspect
it. Native ordinary vocabulary must remain usable without Lua.

**Acceptance:** a data-driven report can generate numbered, labelled sections,
lists, links, and figures with correct outline/reference semantics. Completion
works before trust; untrusted Open executes nothing; native and extension values
follow the same types; genuine forwarded text stays editable; fabricated inverse
editing is rejected; cold and reused evaluation agree.

## 11. W8 — Shared values, resources, and standalone closure

Add a small, explicit typed mechanism for shared constants and useful geometric
relationships. It must support decisions such as a shared margin and a region
width derived from known dimensions, without requiring arbitrary layout-query
scripting or a general constraint solver. Keep exact units and define every
contextual percentage/em basis. Resolve a bounded acyclic dependency graph;
diagnose unknown names, type errors, cycles, overflow, and missing context.

Use the dependency graph for explanations and invalidation. GUI controls must
distinguish changing the shared definition from replacing a relationship with a
local fixed override. A drag must not quietly destroy an authored relationship.
Ordinary literals stay convenient. Reassess any required identifier or record that
exists only to satisfy an internal representation; preserve stable references and
checked editing without needless source ceremony.

Separate locating asset bytes from verifying their identity. Provide convenient
project-relative resource authoring while retaining optional pinning, digest
identity, deterministic resolution, and explicit missing/changed-resource errors.
Do not require hand-entering a digest merely to place an ordinary project image.
Implement useful multiple-font-family selection and project font closure; remove
the misleading dependence on a single family merely named `Preview`. Preserve
actual font identity, fallback semantics, provenance, and layout reproducibility.

**Acceptance:** the same mixed publication compiles from a fresh project directory
and a portable project with its source, assets, fonts, and library closure; output
does not depend on previous editor sessions or ambient system-font discovery.
Changing one constant/resource invalidates its real users and leaves unrelated
work reusable. Missing dependencies and changed pins have located explanations.

## 12. W9 — Complete everyday GUI and source authoring

All mandatory source capabilities require access through the existing editor and
checked SDK intentions. Use one contextual inspector per owner and one planner per
semantic action; remove duplicated controls/routes that add no distinct behavior.
Show whether an action edits a definition, every shared instance, or one local
instance at the point of action. Direct manipulation of a generated/shared copy
must offer the correct shared/local intention and target actual source ownership.

Complete the core object workflows: selection, drag/reorder/reparent, grouping,
duplication with correct fresh IDs and internal references, rename, delete, crop,
fit once/continuing fit, output policy, override, and reset. Keep visible drop
intentions for restacking, grouping, clipping, and masking. Support practical drag
autoscroll where the panel requires it. Provide consistent leaf/group property
controls rather than forcing routine leaf output/effect changes into Source.

Enable visual editing of authored literal/code/listing payloads. Safely increase
long-bracket delimiter level when an edit would introduce its closer, preserving
the payload and unrelated source bytes with one Undo step. Preserve intended
whitespace and define caret positions at literal boundaries. A paragraph must not
become Source-only merely because it contains an ordinary authored literal.

Allow figures to be selected directly on the page and expose their semantic fields
and placement relationship. Keep follows-text placement distinct from positional
pinning. Any deliberate conversion must preserve caption, alternative text, labels,
references, and explicit geometry/ownership; otherwise state why it cannot be
performed. Never silently discard these facts.

Retain readable formatting, native semantic commands, and a small regular syntax.
Audit adjacency and physical-line rules with concrete examples. Give precise
diagnostics and a formatter that preserves attachment and comment meaning. Add a
new shorthand only if it supplies a demonstrable need and lowers to the same
model; this task does not need a second general markup dialect.

**Acceptance:** complete ordinary writing/design journeys without routine source
fallback: transformed text editing, code typing including delimiter characters,
figure selection, mixed-object grouping, shared-instance editing, local override,
resource replacement, and exact Undo/Redo. Source and visual operations must compose
in one history, with stale/ambiguous edits safely rejected.

## 13. W10 — Basic typography and usable output

Deliver text color, center and end alignment with defined writing-direction
behavior, and ordinary useful decorations including underline and overline through
the same style system and native geometry. Do not implement visual appearance as a
browser-only approximation. Retain correct semantic links even when their style
changes. Multiple font families and portable font resolution are required by W8.

Produce searchable PDF with faithful text extraction and link annotations, then
tagged output reflecting logical reading order, heading/list structure, figure
alternative text, and decorative artifacts. Define the supported tagged-output
profile precisely and verify it independently; do not claim a certification or
full accessibility standard merely because tags exist. Keep fixed/generated page
order and visual stacking independent of logical order.

Source, GUI, native/Wasm preview, and standalone export must agree on supported
typography and placement. Separate proof output from professional print-production
claims; full color-management/PDF-X scope is in section 16.

**Acceptance:** export a mixed publication whose text can be searched/copied in
logical order, whose internal/external links are real annotations, and whose
semantic structure and alternative text are inspectable. Use independent PDF
structure, extraction, rendering, and supported-profile checks, including Unicode,
multiple styles/fonts, links across pages, and generated semantic content.

## 14. W11 — Make the implementation incremental at semantic boundaries

First reproduce and remove the ordinary story-body full-lowering fallback recorded
in section 2. Add permanent behavior-named tests for identical local edits while
unrelated stories grow, with meaningful work counters and an independent full
oracle. Cover insertion, deletion, Enter, formatting, and relevant nested inline
and block receivers. Keep deliberate fallback cases for malformed/recovery input.
Assert the work actually avoided, not merely which top-level API was called.

Locality assertions allow necessary persistent-index updates, fresh source/current
bindings, and genuinely global dependencies. They do not demand blanket constant
work for every edit or sacrifice correct diagnostics and recovery.

Classify dependencies by content/semantics, text metrics, region/flow geometry,
paint/effects, resources/fonts, and page-dependent generated fields. Use those
dependencies to avoid reevaluating and capturing every story after a local edit.
Reflow the affected story from the appropriate point until a proved convergence
boundary; do not assume every edit is local or invalidate everything by default.

Move reuse earlier than final page-byte comparison. Retain proven unchanged
semantic/layout/capture fragments and page/object/effect results. Page-count changes
must not automatically discard unrelated story/object results simply because a
whole-publication page-count guard fails. Update affected folios, mappings, and
reference dependents correctly. Measure conservative cache keys and linear cache
lookups before changing them; retain exact equality checks where they prove reuse.

Evolve inspection transport/import to reuse immutable segments with current
publication-bound authority, without rebuilding every index/ABI instance solely to
rebind identities. Consider lazy installation for non-visible pages with explicit
authority and navigation rules. Keep obsolete work bounded and unable to install;
preserve replay, queue, cancellation, history, and current-caret correctness.

Paint-only changes must avoid unrelated typography/layout work. Cache reusable
geometry, Boolean results, assets, and effects by their actual dependencies. Avoid
document-wide GUI serialization and row reconstruction when a smaller revision key
and retained rows suffice. Profile these paths instead of assuming they dominate.
Common visual properties must not imply eager offscreen work for neutral objects.

Target work boundaries, subject to genuine dependencies:

| Edit | Expected affected work |
| --- | --- |
| Image opacity/sample correction | Its paint result and effect ancestors |
| Object translation | Its geometry, paint, and hit testing; layout only where explicitly dependent |
| Text spelling or local formatting | Changed semantic content/metrics and downstream layout until convergence |
| Frame width | Its story/thread and dependent placements |
| Shared style/constant | Actual consumers of changed properties/values |
| Asset/font replacement | Users and their dependent layout/paint results |
| Earlier flow gains a page | Changed flow plus genuinely page-dependent downstream values and bindings |

Keep warm/incremental results equivalent to cold/full results for layout, paint,
semantics, source mappings, and edit authority. Account for retained-memory peaks,
cache eviction, failure cleanup, and Wasm budgets. Reuse is an optimization, never
a distinct document semantics or a prerequisite for correctness.

## 15. W12 — Capacity, performance evidence, and acceptance gates

### Capacity

Before tuning, publish representative targets and resource profiles. Include a
long ordinary report of at least 100 resolved pages as a capacity/reference case,
plus a mixed publication with fixed pages, multiple flows, unequal measures,
images, shared compositions, local overrides, and ordinary typography. Treat
32 pages and current nesting/frame/story counts as implementation limits to
redesign, not language laws. Keep precise bounded failure and low-budget negative
controls. Record per-host support honestly.

Improve algorithms, locality, and storage. Explicit, justified profile/limit
changes are allowed with memory/work evidence. Merely raising a search allowance,
weakening a fixture, removing text, changing fonts/geometry, disabling advanced
typography, or selecting the line composer is not evidence of an optimization.
Solve the normal-document search exhaustion that currently forces a composer
workaround. Retain a meaningful authored composer choice if it remains a useful
typographic decision after the schema audit.

### Responsiveness

Retain the frozen endpoint definitions and complete measurement schedule in
[EDITOR_PERFORMANCE](EDITOR_PERFORMANCE.md); do not substitute the five-sample
summary for acceptance. The established targets include:

| Endpoint | Required target |
| --- | --- |
| Usable visual caret | 100 ms median / 200 ms nearest-rank p95 per session |
| Source acknowledgement | 100 ms median / 200 ms p95 |
| Current source preview | 250 ms median / 500 ms p95 |
| Reveal to usable caret | 100 ms median / 200 ms p95 |
| Sustained typing drain | At most 1000 ms after the last of 80 events at 125 ms cadence |
| Rapid Undo drain | At most 1000 ms after the last of 10 Undo clicks, each at least 125 ms apart and only once Undo is enabled |

Run native-host and browser-owned Wasm routes, each in Chrome and Firefox, with
matched fixtures and current source syntax. Extend the campaign with frame resize, group
transform, opacity/mask edits, shared-style/resource edits, local overrides, and
page-count changes. Freeze additional endpoint definitions and justified targets
before measuring; never relabel acknowledgement as a usable caret or preview.

Record exact commit, build/provider/font identities, browser versions, hardware,
power state, background load, sample schedule, all samples, memory, wire size, work
counters, and first functional/performance failures. Alternate matched baselines
where appropriate. Do not pool incompatible sessions, select retries, extrapolate
tail latency from tiny samples, or claim speed against another product without a
controlled comparison. No required target may be relaxed to manufacture completion.
An unavailable supported lane or failed target remains explicitly blocked/unmet.

### Correctness and release validation

Use the smallest owning subsystem during iteration and the complete applicable
repository gates before acceptance. Preserve native GCC/Clang, native/Wasm and
provider lanes, source and allocation-failure tests, numerical and independent
layout/output oracles, stale-edit/transport/history witnesses, and cross-host
comparisons required by [VALIDATION](VALIDATION.md). Do not run desktop IME tests or
change the desktop input engine without the separate explicit operator consent
required by AGENTS; report that lane honestly when unavailable.

Use offline deliberate fixture syntax updates for intentional language changes.
Retain stable workload and typography for performance comparisons. Preserve
independent tests of unchanged semantics; changed semantics need their own explicit
specification and oracle. No golden-file refresh may hide an unexplained change.

## 16. Explicit follow-on scope

Account for these gaps in ROADMAP with an owner, semantic dependencies, an initial
bounded form, a concrete example, and acceptance criteria. Their full
implementations are follow-on work after the mandatory consolidation unless
already needed to meet a mandatory requirement. Their absence must remain visible;
do not advertise them as supported or invent placeholder syntax.

| Capability | Required design direction for the follow-on |
| --- | --- |
| Tables | Native semantic rows/cells, shared styles, width/fragmentation rules, repeated headers, logical output |
| Footnotes and related notes | Story-owned anchors, numbering, placement/overflow rules, explicit pagination dependencies |
| Content anchoring and text wrap | Stable content relationships distinct from positional occurrences; exclusion geometry separate from paint clips |
| Shaped text composition | Actual nonrectangular line regions, not masking rectangular text |
| Page references and page-numbered outlines | Explicit bounded layout-dependent resolution and cycle/convergence diagnostics |
| Wider blending, luminance masks, composite adjustments and filters | Defined scope, color/alpha space, processing order, bounds, caching and vector/raster export behavior |
| Professional print production | Color management, profiles, CMYK/spot intent and PDF/X requirements with independent output qualification |
| Document-wide categories | Organization, output selection, or search without a second contradictory paint-order hierarchy |

The baseline in W1–W12 includes basic typography, mixed reuse, explicit generated
geometry, searchable/tagged output, and ordinary editing. Those items cannot be
moved into this table merely because they require substantial work. Avoid an
unlimited Affinity feature-parity project; each follow-on should use the same
cohesive native model when selected.

## 17. Required example suite and cross-cutting laws

Keep the beginner path small, then demonstrate composition with separate examples.
Every acceptance source must parse, compile with its explicit dependency closure,
open in the editor, and exercise a meaningful visual/semantic result.

1. **Minimal report:** ordinary story and concise flow; no privileged root text,
   incidental optimizer controls, mandatory empty records, or redundant wrappers.
2. **Fixed flyer:** placed text/graphics with genuine overlap, common leaf effects,
   text color/alignment, and editable transformed text.
3. **Mixed publication:** fixed cover and back, independently flowing articles,
   explicit body/region geometry, multiple positioned regions, correct logical
   references, page-local additions/overrides, and page-count growth/shrink.
4. **Mixed reusable header:** logo, rule, and text reused in two actual contexts,
   shared edit, local override, and reset, supplied through a library.
5. **Composition study:** direct leaf/group equivalence, overlapping group opacity,
   clip versus fit, named/inline alpha mask, non-destructive Boolean geometry,
   transform/reparent, image-sample adjustment, and output participation.
6. **Generated technical article:** one declarative command signature, generated
   semantic headings/lists/figures/links, genuine forwarded input, literal/code
   editing, outline/references, searchable/tagged output, and complete resources.
7. **Capacity/locality cases:** the large report and mixed workload from W12,
   unrelated-story frontend growth, paint-only changes, reflow convergence, and
   cache-off/full controls. Keep these purposeful rather than one-off transcripts.

Put a folio directly in a flow that is its sole user. Demonstrate shared furniture
separately where it is actually reused. Fix incidental mistakes in introductory
examples: unmatched braces, claims of overlap with separated boxes, implicit fills
whose names suggest a tint, unreachable references, and hashes with no resolvable
resource bytes. Explain defaults when omitted and show geometry when it matters.

The acceptance suite must prove composition laws, not only isolated feature flags:

- Neutral grouping preserves geometry and order; a common leaf effect matches the
  equivalent single-child composition under the same coordinate/effect order.
- Shared and local changes have exactly their stated scope and reset restores the
  shared result without destroying unrelated source.
- Fixed and generated placements use the same geometry/composition semantics.
- A local edit avoids work proportional to unrelated content, while genuine
  downstream dependencies are recomputed correctly.
- Warm and cold output agree on layout, paint, semantic references, mappings, and
  current edit authority.
- Packaged standalone compilation and editor reopen need no editor-only state.
- Failed operations and exact Undo restore bytes, ownership, references, page
  retention, and the intended visual/semantic result.

## 18. Delivery sequence, tracking, and final report

Work in reviewable commits. Establish the target contracts and regression witnesses
first, then implement vertical slices in this order, overlapping independent work
where useful:

1. Reproduce frontend/publication locality problems; define common schemas,
   identities, and dependency categories; correct stale instructions.
2. Consolidate visual properties, transforms, and styles with working GUI edits.
3. Unify region geometry, reusable compositions, occurrences, shared values, and
   dependency/resource closure.
4. Complete extension parity, ordinary editing, basic typography, and usable
   output through the same native route.
5. Finish earlier retention/reader work, representative capacity, full performance
   measurements, and release validation; remove superseded paths and instructions.

Keep a concise requirements-to-evidence table in the active task/STATUS with one
row per W1–W12: contract, implementation, GUI/SDK path, example, independent
correctness evidence, performance/capacity evidence where relevant, and remaining
blockers. Do not duplicate an evolving checklist in several files. Update the
owning language, authoring, value-matrix, protocol, quickstart, performance, and
validation documents as the implementation changes. Keep current capabilities
separate from the target and follow-on designs.

Before claiming completion, explain what was removed or consolidated, which source
forms now express each decision, why any retained option/type distinction is
necessary, what ordinary workflows now work, which measured targets pass, and what
remains unsupported. Include exact validation/build identities and honest lane
outcomes. If mandatory work remains, state partial completion and preserve the
active remaining task; do not rename it to a future feature to close the task.

Once every mandatory row is accepted, reconcile durable decisions into their
owning contracts and retire this temporary active brief and its pointers when it
no longer has an operational role. Git history retains the original assignment.

## Comparison references

Use these as design references, with version-specific claims. Do not copy another
application's hidden state or conflate its GUI gestures with Litryn's source
semantics. There is no controlled cross-product performance result in this review.

- [Affinity Publisher 2 Layers panel](https://affinity.help/publisher2/English.lproj/pages/Panels/layersPanel.html): common visual operations and explicit object hierarchy.
- [Affinity Publisher 2 master pages](https://affinity.help/publisher2/English.lproj/pages/Pages/masterPages.html): reusable mixed page elements.
- [Affinity Publisher 2 text flow](https://affinity.help/publisher2/English.lproj/pages/Text/flowingText.html): one-time AutoFlow differs from an authored continuing relationship.
- [Affinity Publisher 2 frame text](https://affinity.help/publisher2/English.lproj/pages/Text/frameText.html): shaped frames and ordinary visual text workflows.
- [InDesign layers](https://helpx.adobe.com/indesign/desktop/create-and-organize-pages/manage-layers/about-layers.html): document-wide organization is a separate choice; Publisher 2 layers are page-local.
- [InDesign Smart Text Reflow](https://helpx.adobe.com/ca/indesign/desktop/add-and-manage-text/add-and-import-text/set-up-smart-text-reflow.html): automatic page management and retention decisions.
- [Typst design principles](https://github.com/typst/typst#design-principles) and [styling](https://typst.app/docs/reference/styling/): consistency, composition, scoped styling, and incrementality.
- [SVG rendering and group opacity](https://www.w3.org/TR/SVG2/render.html#Groups): common object/group compositing semantics; it is a graphics reference, not a publishing replacement.
