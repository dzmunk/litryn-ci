# Experimental publishing SDK

The JavaScript SDK under `apps/publishing/` is version **1**, for the current
source-native publishing subset. It adapts the existing native C session and
private host protocol; neither that wire nor the C session struct is a stable
public ABI. The native and browser adapters expose the same operations. There is
no second JavaScript document model, journal, composer or editing authority.
Both adapters and the headless `tools/publish.mjs` parse the one
[authoring language](AUTHORING.md) natively; Field Notes produces the same
canonical facts and PDF on both hosts.

## Ownership and admission

`createNativePublishing({worker, assets, fonts, mathFont})` takes a matching native worker,
an app asset directory and four explicit font paths in Regular/Bold/Italic/BoldItalic
order. `mathFont`, optional, is the release's maths face (LANGUAGE_12 §7), added to a document
holding maths or Lua; the browser engine embeds the same face, so a native host agrees with it
on such a document only when the caller supplies it. It verifies the worker/package and exact font identities. Path arguments are
captured before asynchronous reads; the caller must keep file contents immutable
during startup, as with the normal native launcher. No system fonts are discovered.
The pinned Tinos profile is the current portable project configuration.

`createBrowserPublishing(baseURL)` loads matching browser assets into a new dedicated
worker at the same secure origin. It needs no service worker or primary-editor
controllers. Both adapters own separate sessions; they cannot attach to an existing
editor's source or steal its lease. Closing an adapter destroys only its session.
The fixed internal startup prose is trusted; files and projects opened afterward
always create a new **untrusted** document with empty history. Loading never evaluates
user Lua. A caller must explicitly send `trust` and compose.

Only one SDK operation may run at a time. A concurrent call refuses; no queue or
implicit retry is introduced. Intentions and byte inputs are captured before
awaiting. Commands are shape/count/string bounded before copying; native semantic
validation, allocation limits, revision checks and source planning remain authoritative.
Closing during an operation rejects delivery and destroys the session. A command may
already have committed before closure: cancellation is not rollback. Callers needing
its result must await it before closing. Abrupt worker loss cannot recover a journal.

Snapshots contain copied exact `source` bytes, a UTF-16 source `projection`, document
and source revision strings, `highWater`, trust, history, current layout/error state
and exact portable-profile bytes when available. Outputs are detached observations,
not editing tokens. `layout.publication` is present only for current adopted paint;
facts themselves grant no interaction permission. Native visual editing continues to
require the existing native reader/target proof; this small client API does not
invent targets from glyph coordinates.

## Operations

- `snapshot()` reads the current owner. No rendering or mutation.
- `openSource(expected, Uint8Array, name)` preserves admitted exact source bytes.
  `openProject(expected, Uint8Array, name)` verifies the existing project/profile, then
  opens its source with its libraries and files at their paths as one transaction: the
  engine builds the new document whole, and a file it refuses (bytes that are not a PNG,
  the storage quota) refuses the Open, leaving the current document, revision and history
  as they were; the result's `status` is nonzero and `refusedFile` names the file. Missing
  or incompatible dependencies refuse before anything is sent; the separate project tools
  can extract exact source.
- `mutate(expected, command)` performs one checked native transaction or explicit
  refusal/no-op. Supported commands are `source`, `trust`, `undo`, `redo`,
  `frame-geometry`, `frame-properties`, `frame-create`, `frame-auto`,
  `frame-thread`, `story-composer`, `style-composition`, `style-preset`, `paragraph-style`,
  `paragraph-composition`, `page-create`, `page-order`, `story-style`, `owner-decorations`,
  `graphic-edit`, `image-edit`, `page-tree`, `frame-fit`, `value-set`, `value-fix`, `font-add` and
  `non-printing`. `frame-properties` takes `{frame, columns, columnBalance}`: the column count and
  whether the frame's columns balance (`column-balance`, written true or removed). `value-set` takes `{value, expression}` and changes a
  [shared definition](AUTHORING.md#relationships); `value-fix` takes `{starts}`, the `start` of each
  relationship in the state's `bindings` to replace with its exact value; a planner asked to overwrite
  one refuses with `relationship`. `font-add` takes `{family, face, path}`. `image-edit`'s `operation`
  is `create`, `update`, `fit-once`, `crop` or `fit`. `create` and `update` take `pageId`, `digest`,
  `lengths` `[x, y, width, height]` of signed exact inches, at most one size non-null (both null is
  the natural size; the other follows the picture's proportions), and an optional `png`.
  `fit-once`, `crop` and `fit` act on the group holding the image alone, or wrap the image in a new
  one, and refuse as a page tree action does, with `treeRefusal` (`no-fit` when Fit once finds no
  contain or cover fit or a crop meets a stretch, `coordinates` for a crop under a fitted group): `fit-once` takes only `imageId` and writes that fit as the image's own `x`,
  `y` and `width`; `crop` takes `window` `[x, y, width, height]` and `placed` `[x, y, width]` in the
  crop space of the image's row in `graph()` (its `window` and `placed` there), and makes the window
  the group's box with `clip: bounds`; `fit` takes `fit` `none`, `contain`, `cover` or `stretch` and,
  except with `none`, an optional `contentAlign` (`top-left` … `bottom-right`, `center` when
  omitted). An image row states `parent` and `group` (node indices or null): the group holding it
  alone, and that group when a crop or fit edits it in place. An image has no id: an existing
  one's `imageId` is `#N`, its node in the state's graph at that revision, and `create` takes an
  empty `imageId`; a name refuses. A drawn shape has no id either: `graphic-edit` takes
  `{operation, graphicId, pageId, shape, lengths, rgb}`, `graphicId` empty for `create` and `#N`
  for `update`, `shape` `rectangle`, `ellipse` or `line`, `lengths` `[x, y, width, height, stroke]`
  of signed exact inches (a line's width and height its run, its `to:`, its stroke its width; zero for the
  others), and `rgb` the fill, or a line's stroke. `create` writes `\rectangle`, `\ellipse` or
  `\line(x:, y:, to: (x:, y:), stroke:)` ([AUTHORING](AUTHORING.md#drawn-shapes)). In `graph()` an object
  with no id has an empty `id` and its `node` gives N; a shared value's binding names it as `#N`.
  `page-tree` takes `{action, ids, target?, before?, name?, dx?, dy?}`, each id an authored id or
  `#N`, and its result carries `treeRefusal`; `group` writes a group with no id and refuses a
  `name` as `name-invalid`, and `rename` refuses an object with no id as `derived`; given a
  declared outline's name, it renames the `\let` name, where it is drawn, joins a boolean and
  clips, together. Its
  action `set` takes `{field, value}` for one field of a group, frame, drawn shape or image: on a group
  `position` (its `x` and `y`) and `origin` a pair of signed lengths, `rotation` a signed angle in
  degrees, counter-clockwise, `scale` a pair of ratios, `opacity` a
  ratio, `mask` an artwork id and `clip` a declared outline's name, `bounds`, or `{rect}`, which
  writes `\rectangle(x:, y:, width:, height:)` (an image's clip is its group's),
  with a null value removing the field. A transform, clip, mask or opacity on a frame, drawn shape
  or image refuses: those are a group's (LANGUAGE_12 §5). `materialize` takes one
  declared boolean outline's name and writes its rings as its value, a `\path`. `non-printing` takes `{value}`, bit k for layer k of the graph's `documentLayers`: it writes
  `\document(non-printing: [...])`, or removes it for none, as one checked edit and one Undo step,
  and refuses for a document without layers. Every `proof` leaves content on a non-printing layer
  out; `graph()` marks it with `nonPrinting` on its nodes.
  The command vocabulary uses the existing
  native planners. `frame-fit` takes `{frame, action}` with `action` `fit` or `extend`;
  its result carries `fit: {outcome, added, probes}`, and a refusal names the outcome.
  A batch may also hold `{kind:'reveal', from, to}` with `{document, revision}`: it
  composes, asks for the proved target of that source range and records no history.
- `graph({document,revision})` reads page/story/frame/style/parent/media declarations and the
  composition tree (each node's effects, whether it is non-printing, world matrix and a group's
  authored values), and the document's layers, without execution. Invalid graphs report their native outcome.
- `typography({document,revision}, {style:'Body'})` returns effective native
  composition values and field supplier scopes/origins without execution.
  `{target:[...]}` instead queries the current native selection and reports mixed
  values/suppliers. Observations grant no mutation authority.
- `selection({document,revision}, {from,to})` asks the current native publication
  to prove a source-projection range and returns its opaque target, or null for
  generated/unsupported/stale content. Use that target for paragraph intentions;
  never construct tokens from source offsets or reuse them after publication changes.
- `compose({document,revision})` adopts a complete native publication under the
  document's authored policy. It does not alter source/history or silently grant
  trust. Failure leaves exact source available.
- `facts({document,revision}, publication)` returns detached canonical `LTF1LE`
  bytes, or a native refusal and null bytes. The exact current complete-publication
  identity is required. Compare with source and profile, not just a digest alone.
- `preflight({document,revision}, publication)` returns a detached report with
  `pages`, `blocked` story count and graph-ordered `flags` (overset 1, unplaced 2,
  overfull 4, including parent instances). A noncurrent or unavailable complete
  publication refuses with a null report; that is not a passing preflight.
- `proof({document,revision}, publication, options)` returns exact detached bytes
  with `{format:'pdf'}` for all pages or `{format:'svg',page:0}` for a zero-based
  page. Current native preflight runs inside the export owner; any blocking story
  refuses with null bytes. Export never composes or upgrades typography, changes
  source/history, acknowledges a save or grants editing authority. Options are
  captured before awaiting. PDF is vector outlines painting each colour in its own space (LIVE_PUBLISHING,
  Print colour) with searchable text, links and a stated tagged profile, not PDF/UA, PDF/X or
  color-managed commercial-print output; PDF/X-4 is the editor's and `litryn compile`'s export
  setting (LIVE_PUBLISHING, PDF/X-4). See the native
  [proof contract](LIVE_PUBLISHING.md#native-preflight-and-proof-services).
- `saveProject(expected)` captures an exact source checkpoint and the files it names
  independently of render success. It returns package bytes, never writes a file
  or claims that a download reached durable storage.
- `close()` is idempotent. Every later operation refuses.

Mutation/Open/Save `expected` is exactly `{document,revision,sequence}`, using
canonical decimal u64 strings. `nextCommand(snapshot)` computes the next sequence
from a supplied snapshot; it does not refresh, retry or modify the expectation.
Identical receipt replay preserves the command identity; changed-payload duplicates
and stale expectations refuse. Observe `result.status`, `committed`, `replayed`
and the independent layout status. A query's result never reports a source commit.

A `source` command carries `{changes:[{from,to,text}]}` in UTF-16 projection offsets;
the native projection maps those into one byte transaction, preserving unaffected
BOM/comments/endings. It is not whole-model serialization. Frame lengths are reduced
nonnegative exact inches, for example `{numerator:'5',denominator:'1'}`; no browser
floating-point layout calculation is involved. See [Live publishing](LIVE_PUBLISHING.md)
for graph semantics and [the private host contract](EDITOR_APP.md) for field names.
Unknown SDK fields refuse rather than acquiring future implicit meaning.

## Independent browser client

Build browser assets using the existing [quickstart](EDITOR_QUICKSTART.md#browser-owned-engine),
launch them with `node tools/editor_browser.mjs /absolute/browser-assets`, and open
`publishing.html` relative to the printed URL. This separate minimal client provides
source editing, explicit trust, checked frame widths, Undo/Redo, project Open/Download,
exact source download, canonical-facts download, preflight and native PDF/SVG proof download. It is a source/frame SDK example,
not a replacement for the primary editor's visual text/canvas tools. Unapplied source
drafts remain visible; other actions explicitly refuse until **Apply source edit**
acknowledges the draft. A failed application preserves it for correction.

Choose **New**, then **Trust evaluation**. Replace `\blankline` in the source
projection with prose and click **Apply source edit**. Set the frame width to `5`,
then Undo and observe exact source restoration. Download the project, open it in a
fresh client and explicitly trust it. **Compare-ready layout facts** downloads
`layout.ltf` and shows its digest. Same source/profile/files must yield identical
canonical bytes independently of publication IDs and edit history. **Preflight** reports
blocking stories; **Download PDF proof** exports all current pages, while the SVG
control selects a one-based page. Downloads request browser file delivery, without
claiming durable storage or a successful OS dialog.

## Headless checked automation

To compile a document, use [`litryn compile`](EDITOR_QUICKSTART.md#standalone-compile):
it is the standalone publisher and needs no assets, session or Node. `tools/publish.mjs`
is the automation host for checked batch edits. It uses the same SDK without a browser
or HTTP listener, and composes through the same native route:

```sh
node tools/publish.mjs \
  --worker /absolute/native-build/litryn_editor_worker \
  --assets /absolute/matching-editor-assets \
  --fonts tests/fonts/tinos \
  --input examples/publishing-blank.litryn \
  --output /absolute/new-output-directory --evaluate
```

The output directory must not already exist. Inputs are never overwritten.
Outputs are exact `source.litryn`, `publication.litryn-project`, current `layout.ltf`
when available, `proof.pdf` for a current preflight-passing complete publication,
and `result.json`. Without `--evaluate`, the opened source remains untrusted and
no proof is produced. With evaluation requested, unavailable composition, failed
preflight or refused proof returns a nonzero exit while preserving the source
checkpoint and explicit result. A fitting publication exports its current native
PDF without a second composition or hidden policy upgrade.

The qualified Linux file adapter holds the destination directory descriptor,
copies bounded bytes before awaiting, writes and flushes a private temporary file,
then exclusively links the complete file into place. Existing files and symlinks
are never replaced; a competing writer wins explicitly, rather than losing bytes.
The complete-set `result.json` record is published last. A filesystem failure may
leave complete individual files in the newly created directory without that
record; the directory itself does not appear atomically. It cannot replace an
earlier destination. This is atomic artifact staging, not an all-or-nothing
filesystem transaction or a guarantee against storage hardware failure.

Optional `--batch file.json` accepts at most 1 MiB of JSON and 64 explicitly identified
commands. For the command above, a newly opened document is document `2`, revision
`1`; explicit trust consumes sequence `1`. This example then changes its frame:

```json
{"version":1,"commands":[{"expected":{"document":"2","revision":"1","sequence":"2"},"command":{"kind":"frame-geometry","frame":"frame","values":{"width":{"numerator":"5","denominator":"1"}}}}]}
```

Batches cannot grant evaluation trust; the host requires `--evaluate` separately.
They are a sequence of individually atomic commands, not an all-or-nothing batch.
The first refusal stops the batch without advancing or retrying its intention.
The result retains each command outcome and one exact byte difference from the
initial to final source (`start`, removed byte count, base64 insertion). Successful
prior commands remain in the native journal. Invalid rendering does not discard source.

Native/Wasm canonical comparisons use exact fonts and resolved project inputs on
available Linux hosts. Other operating systems and full project reproducibility
qualification remain separate acceptance requirements.

## Checked shared typography declaration example

`style-composition` updates a named declaration through the native source planner:
`{kind:'style-composition',style:'Body',field:'scoring.auto-hyphen-penalty',inherit:false,value:20000}`.
`field` is the property's path in the [value matrix](VALUE_MATRIX.md): `objective`, `align`,
`hyphenate`, `word-spacing.min`, `word-spacing.max`, `glyph-scaling.min`, `glyph-scaling.max`,
`letter-spacing.min`, `letter-spacing.max`, `protrusion`, `scoring.line-penalty` and
`scoring.auto-hyphen-penalty`. Numeric field IDs and the record names `word-spacing`,
`glyph-scaling`, `letter-spacing` and `scoring` refuse. A range part's `value` is its exact source
spelling, a Ratio (`{field:'word-spacing.max',value:'150%'}`,
`{field:'glyph-scaling.min',value:'99.9999%'}`, `{field:'letter-spacing.min',value:'-0.4%'}`);
outside its range or finer than its encoding refuses, never rounds, and `typography` reports each
range's min, desired and max the same way. The wire's fixed encodings are private. Toggles take 0
(off) or 1 (on); scoring values are integral 0–1,000,000. Reset uses `inherit:true,value:null` and removes
the explicit local declaration. It does not copy the inherited value. The style
must already exist. This operation grants no trust and never rewrites its uses.

Run the concrete independent-host demonstration with matching native assets:

```sh
node tests/publishing_typography.mjs /absolute/litryn_editor_worker \
  /absolute/editor-assets /absolute/new-evidence-directory
```

It opens `examples/typography-styles.litryn`, changes Body's penalty while untrusted,
checks exact source bytes, exact receipt replay and Undo/Redo, explicitly grants
trust, composes, preflights and exports. A second native session independently
opens the edited bytes and compares canonical layout facts. Output contains exact
before/after source, the minimal byte difference, operation results, canonical
facts and PDF. The separate `tests/publishing_typography_browser.mjs WORKER NATIVE_ASSETS
BROWSER_ASSETS BROWSER` runs the checked style transaction through an independent
browser SDK owner, including exact source, replay and Undo/Redo, and compares its
canonical facts and PDF with native output. Chrome and Firefox witnesses agree
under the matching files/profile.

A `style-preset` intention takes `{style:'BookBody',preset:0}` (0 Book body,
1 Narrow column, 2 Display heading). It creates one ordinary declaration and refuses
an existing name. `paragraph-style` takes `{style,target}`; `paragraph-composition`
takes `{target,field,inherit,value}`. The selection must prove one nonempty paragraph.
For inheritance reset use `value:null` in the closed SDK command; the adapter omits
it before the native host request, matching `style-composition`. The same native
range/header and declaration planners own GUI and SDK mutations. Each operation
is one atomic journal step, independent of later render success.
