# Editor performance

## Proportionate publication slices

Measured 31 October 2026 on the maintainer's laptop: i7-9750H, turbo disabled, platform
profile `quiet` (2.6 GHz cap), governor `powersave`, Chrome 156, native route,
`tests/editor_responsiveness_browser.mjs` with frame endpoints, five samples per cell.
Medians. Baseline is assets `c97a194b` with the runner from `7c649994`. The two tables are separate sessions
and are never pooled: session A ran plugged in with other work on the machine (one-minute
load 8 to 19), session B on battery with load about 3. At five samples, differences under
about 10% are within noise.

Session A, in slice order. Each row adds to the one above.

| Build | Report caret | Report preview | Report wire | Field Notes caret | Field Notes wire |
| --- | ---: | ---: | ---: | ---: | ---: |
| Baseline | 815 and 1,142 (two runs) | 692 and 901 | 6.58 MB | 378 | 1.67 MB |
| 1. Packet page segments | 720 | 688 | 2.50 MB | 211 | 1.25 MB |
| 2. Retained pages, unit digests, reference transport | 677 | 601 | 2.50 MB | 304 | 1.25 MB |
| 3. Snapshot units | 593 | 566 | 0.73 MB | 191 | 0.96 MB |

The load spread in this session exceeds several of these differences; Field Notes at slice
2 is one such reading. Wire bytes are exact and do not depend on load.

Session B, baseline against the final build, which includes the `\flow` merge. The report
fixture lost its explicit page block in that merge; its artifact size and CPU stages show
the same 14-page layout.

| Cell | Caret | Source preview | Acknowledgement | Reveal | Wire | Artifact |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Report, one character, baseline | 727 | 674 | 23 | 305 | 6.58 MB | 11.66 MB |
| Report, one character, final | 505 | 469 | 27 | 301 | 0.73 MB | 9.93 MB |
| Report, one character, final with switches off | 825 | 711 | 31 | 346 | 5.97 MB | 11.04 MB |
| Report, Enter, baseline | 1,847 | | | | 11.66 MB | 11.66 MB |
| Report, Enter, final | 1,783 | | | | 9.29 MB | 9.94 MB |
| Field Notes, baseline | 222 | 203 | 18 | 79 | 1.67 MB | 1.79 MB |
| Field Notes, final | 178 | 159 | 20 | 65 | 0.96 MB | 1.52 MB |

"Switches off" sets `LITRYN_PUBLICATION_REUSE`, `LITRYN_SNAPSHOT_SEGMENTS` and
`LITRYN_PUBLICATION_SEGMENTS` to `off`. Page paint still travels by reference there, as it
did at baseline, so it is a same-build control and not a reproduction of the baseline.

After a later merge added production code unrelated to publication (frame fitting), the
report's one-character cell repeated back to back on the merged tree gave 506 ms against a
baseline of 861 ms; other work had started on the machine (load 7 to 8), and the 861 ms cell
ran second. The table above is the quieter pairing.

Report one-character partition in session B (ms), baseline then final: dispatch 8, 8;
command 37, 34; schedule 10, 9; render request 336, 291; transfer 157, 25; staging 164, 100;
commit 10, 6; adopt 21, 20; caret 9, 7. Serialization CPU fell from 84 to 37 ms. Inside
staging, packet decoding fell from 57 to 1 ms and text decoding from 21 to 8 ms.

Work avoided per report keystroke: 13 of 14 pages keep their paint and packet bytes, so the
worker skips painting and packing them and sends the host 0.7 MB instead of 11.7 MB; the
host hashes only new units (its update GET took about 60 ms, now under 10 ms); the
browser hashes and decodes only what arrived. By arithmetic, retention holds about 30 MB of native memory
under its own 64 MiB bound.

Findings about what remains:

- The render request is the largest remaining item, and most of it is native, not Node.
  The roughly 250 ms attributed to the host was mostly the flow sizing pass: a second
  complete evaluation and reflow whose report is discarded on success, so it never appears
  in `renderCpuUs`. It costs about 100 to 130 ms per keystroke (temporary instrumentation,
  under load up to 207 ms). Real Node work was about 45 ms of SHA-256 and 15 ms of delta
  computation, both now gone. Sharing the sizing layout with production is a design change
  in the publishing route, not a slice, and is not done. Since these sessions, with plan
  reuse on, sizing tries the last ready occurrence counts first
  ([contract](AUTHORING.md#continuation)): when that composition proves every line placed with
  no spare occurrence the sizing pass is skipped; otherwise the stories are composed once more at
  the counts that composition implies, kept by the same proof, and failing that both are
  discarded and sizing runs. `report.flow_speculation` (none, exact, rejected or estimated)
  records which happened and `flow_counts_tried_first` in `tests/test_editor_session.c` proves
  the cases. At 550 pages an edit that adds a page takes 1.0 s instead of 4.7.
- Reflow and capture of every page still run for every keystroke (about 125 ms of CPU in
  the final partition). The exact equal-page proof needs their output. Retained capture
  would need a proof earlier in the pipeline.
- A fresh reader imports the complete packet, by requirement: about 35 ms to rebind,
  decode and build indexes.
- The 34 ms command round trip costs about 2 ms in the worker. The rest is transport,
  JSON and browser scheduling, including about 80 KB of source and projection per response.
- Placement-changing edits stay expensive: Enter moves every later line, so every page is
  repainted and reparsed (staging 455 ms, adopt 324 ms). Only snapshot units are reused.
- Non-visible pages are not installed lazily. Staging validates all page associations in
  one reader, and deferring pages would need a separate authority design.

Correctness: `tests/editor_publication_reuse.mjs` compares warm against cold (all reuse and
plan reuse off, snapshot 3) on paint, packet, reusable units, snapshot and source mappings,
and reader point queries, on the report for one-character, Undo, placement and line-adding
edits, and on stories, keeps, generated pages, images and headings. A third worker runs
`LITRYN_PUBLICATION_REUSE=verify`, which serializes cold within each publication, composes again
cold any story whose pages were taken from its last display, and refuses any difference. Typography, determinism and admission limits are unchanged.

## Same-session measurement, 1 November

Endpoints as [defined below](#visual-first-endpoint-definitions), `frame-endpoints` detail, five
source and five visual samples per session, and no retries: all cells passed their functional
checks. Current is `434e8980` (`workerProtocol` 44); baseline is `c97a194b` with its own test tree,
from before the root cutover. They alternated in one session with no builds or validation running,
though the maintainer's own Firefox stayed open. Power state was not recorded. The fixtures' sources
differ only as the syntax requires: Field Notes 8,267 then 8,020 bytes, the report 31,332 then
31,237, with the same paragraph counts.

This is not the frozen 25-sample schedule; see [the complete schedule](#complete-schedule-2-november). Medians over maximums,
in ms; five samples give no meaningful p95.

| Chrome, native | Visual caret | Source acknowledgement | Source preview | Reveal |
| --- | ---: | ---: | ---: | ---: |
| Field Notes, baseline, session 1 | 380 / 603 | 42 / 76 | 400 / 626 | 124 / 229 |
| Field Notes, baseline, session 2 | 528 / 628 | 31 / 37 | 431 / 523 | 150 / 169 |
| Field Notes, current, session 1 | 306 / 513 | 51 / 90 | 322 / 461 | 111 / 236 |
| Field Notes, current, session 2 | 393 / 498 | 53 / 62 | 402 / 572 | 115 / 201 |
| Report, baseline, session 1 | 1,177 / 1,204 | 75 / 80 | 1,098 / 1,162 | 506 / 523 |
| Report, baseline, session 2 | 1,140 / 1,179 | 66 / 77 | 1,094 / 1,282 | 367 / 524 |
| Report, current, session 1 | 781 / 922 | 84 / 112 | 735 / 879 | 383 / 502 |
| Report, current, session 2 | 657 / 889 | 87 / 120 | 748 / 848 | 431 / 498 |

Other lanes, current build, one session each, measured just after:

| Lane | Visual caret | Source acknowledgement | Source preview | Reveal |
| --- | ---: | ---: | ---: | ---: |
| Field Notes, native Firefox | 615 / 636 | 62 / 101 | 305 / 424 | 129 / 229 |
| Field Notes, Wasm Chrome | 746 / 982 | 105 / 161 | 607 / 814 | 245 / 280 |
| Field Notes, Wasm Firefox | 716 / 1,214 | 119 / 169 | 725 / 916 | 160 / 227 |
| Report, native Firefox | 714 / 817 | 119 / 121 | 710 / 904 | 546 / 565 |
| Report, Wasm Chrome | 1,581 / 1,618 | 162 / 169 | 1,403 / 1,698 | 470 / 662 |
| Report, Wasm Firefox | 1,876 / 2,375 | 179 / 233 | 1,732 / 1,891 | 592 / 599 |

**Targets.** Visual caret (100 ms) and source preview (250 ms) are missed on every lane, and Reveal
(100 ms) too. Source acknowledgement meets 100 ms on native routes for Field Notes and on native
Chrome for the report. On native Chrome the caret and preview improved against the baseline, while
source acknowledgement rose about 15 to 20 ms, cause undiagnosed. The two sessions of one build
differ by up to 39%, so small differences here prove little. The capacity witnesses and
functional checks kept their workload; no quota was raised to reach these numbers.

## Complete schedule, 2 November

The frozen schedule on `02884158`, both routes, both browsers, frame endpoints, medians over nearest-rank
p95 in ms, Field Notes sessions never pooled. Host: i7-9750H, 15 GiB, Fedora 44 Linux 7.2.11, mains (full,
not charging), `powersave` governor, quiet platform profile, one-minute load 2.1 to 5.1 (the maintainer's
own desktop Firefox stayed open), Chrome 156.0.8078.47, Firefox 158.0.1, Tinos, native GCC Release worker
with a 2 GiB quota, browser worker Lua 5.1 through Emscripten with 256 MiB, sections and plan reuse on, no
concurrent builds or tests, idle and sleep suspend inhibited for the run. Single frame, paragraph styles,
long paragraph and report have 3 to 5 samples, so their p95 is only the largest one; burst and Undo are one
sequence each. All 24 cells and the 4 capacity runs completed on their first run. Records, runner hashes,
host identity and assets: `/home/david/projects/litryn-tc1-evidence/final-02884158/`.

| Route, browser | Workload | n | Visual caret | Source ack | Source preview | Reveal |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Native, Chrome | Field Notes 1 | 25 | 349 / 573 | 41 / 54 | 342 / 480 | 178 / 222 |
| Native, Chrome | Field Notes 2 | 25 | 322 / 439 | 28 / 55 | 332 / 507 | 143 / 224 |
| Native, Chrome | Single frame | 5 | 49 / 197 | 14 / 17 | 46 / 53 | 50 / 54 |
| Native, Chrome | Paragraph styles | 5 | 68 / 81 | 16 / 38 | 79 / 163 | 50 / 100 |
| Native, Chrome | Long paragraph | 3 | 347 / 407 | 40 / 40 | 325 / 334 | 169 / 182 |
| Native, Chrome | Report | 3 | 753 / 951 | 113 / 140 | 765 / 828 | 429 / 489 |
| Native, Firefox | Field Notes 1 | 25 | 451 / 1,029 | 85 / 125 | 406 / 630 | 148 / 267 |
| Native, Firefox | Field Notes 2 | 25 | 492 / 863 | 73 / 122 | 482 / 794 | 169 / 296 |
| Native, Firefox | Single frame | 5 | 160 / 183 | 71 / 74 | 154 / 163 | 107 / 141 |
| Native, Firefox | Paragraph styles | 5 | 262 / 284 | 68 / 89 | 239 / 275 | 116 / 139 |
| Native, Firefox | Long paragraph | 3 | 588 / 641 | 132 / 136 | 467 / 474 | 135 / 295 |
| Native, Firefox | Report | 3 | 838 / 922 | 115 / 151 | 768 / 795 | 545 / 553 |
| Wasm, Chrome | Field Notes 1 | 25 | 697 / 833 | 70 / 83 | 567 / 670 | 230 / 261 |
| Wasm, Chrome | Field Notes 2 | 25 | 729 / 905 | 70 / 80 | 591 / 721 | 240 / 277 |
| Wasm, Chrome | Single frame | 5 | 66 / 133 | 38 / 46 | 70 / 79 | 42 / 50 |
| Wasm, Chrome | Paragraph styles | 5 | 101 / 166 | 64 / 94 | 284 / 307 | 92 / 110 |
| Wasm, Chrome | Long paragraph | 3 | 587 / 701 | 88 / 99 | 565 / 605 | 196 / 222 |
| Wasm, Chrome | Report | 3 | 1,673 / 1,781 | 147 / 172 | 1,407 / 1,458 | 425 / 494 |
| Wasm, Firefox | Field Notes 1 | 25 | 659 / 982 | 80 / 113 | 677 / 848 | 162 / 285 |
| Wasm, Firefox | Field Notes 2 | 25 | 715 / 902 | 81 / 132 | 647 / 842 | 223 / 282 |
| Wasm, Firefox | Single frame | 5 | 203 / 217 | 73 / 80 | 217 / 242 | 116 / 118 |
| Wasm, Firefox | Paragraph styles | 5 | 371 / 389 | 76 / 142 | 338 / 400 | 83 / 101 |
| Wasm, Firefox | Long paragraph | 3 | 747 / 876 | 101 / 107 | 547 / 589 | 261 / 265 |
| Wasm, Firefox | Report | 3 | 1,891 / 1,902 | 196 / 219 | 1,713 / 1,773 | 592 / 605 |

| Route, browser | Burst events | Burst drain after last input | Rapid Undo drain | Cold document live/peak MiB |
| --- | ---: | ---: | ---: | ---: |
| Native, Chrome | 80 | 605 ms | 517 ms | 16.5 / 20.1 |
| Native, Firefox | 80 | 470 ms | 498 ms | 16.5 / 20.1 |
| Wasm, Chrome | 80 | 1,027 ms | 599 ms | 13.7 / 17.3 |
| Wasm, Firefox | 80 | 759 ms | 770 ms | 13.7 / 17.3 |

Against the frozen targets (caret 100/200, acknowledgement 100/200, preview 250/500, Reveal 100/200,
burst and Undo drain 1,000): **acknowledgement is met on every Field Notes, single-frame and
paragraph-style lane; it misses on the report everywhere (113 to 196) and on long paragraph in
Firefox, native 132 and Wasm 101. Caret and preview are met on no Field Notes lane**, best native Chrome at 322 to 349 and
332 to 342; the report is 753 and 765 there. Caret is met by single frame on Chrome on both routes and by
paragraph styles on native Chrome only (Wasm Chrome median 101). Preview is met by single frame on all four
lanes and by paragraph styles on native Chrome and native Firefox. Long paragraph and the report meet no
caret or preview target. Reveal meets its target on single frame and paragraph styles on Chrome both routes
and on Wasm Firefox paragraph styles; Field Notes Reveal is 143 to 240. Burst drain misses only on Wasm
Chrome at 1,027 (682 and 1,075 on the two earlier commits, so it sits on the target); rapid Undo drain meets
1,000 on all four and every click took effect.

Where the time goes, as medians of the visual samples' own records (worker CPU stages from the render
reply, intervals from the request telemetry):

| Lane | Layout CPU (shape to capture) | Serialization CPU | Render round trip | Render end to usable caret |
| --- | ---: | ---: | ---: | ---: |
| Native Chrome, Field Notes 1 and 2 | 16 | 17 | 71, 75 | 194, 158 |
| Wasm Chrome, Field Notes 1 | 68 | 110 | 344 | 273 |
| Native Chrome, report | 170 | 42 | 274 | 360 |

An earlier reading of these results named the worker's whole-story recomposition, about 330 ms, as the
Field Notes cost. That was wrong: the worker's whole CPU per Field Notes edit is about 47 ms. The largest
part is installation, which re-splits and compares the complete publication body (1.5 MB for Field Notes)
and imports the complete packet into a fresh reader. No target was relaxed.

Failures kept: at `b3750b2b`, `wasm chrome field-notes` session 1 timed out in rapid Undo. Two to three
of ten clicks were lost, reproducibly, an actual product fault: a press during a read-only query waited,
then was refused as stale; a runner-only retry still failed. `f88398ec` made a press a step of its own and
was pushed before its editor gate, where the project witness that Undo stays refused during a capture
failed; `48f621dc` restored that refusal and lets a press wait only for a query, a render or an earlier
press. On the same campaign `wasm chrome single-frame` failed once at launch ("Inspected target navigated
or closed", driver boundary, undiagnosed), and the first control runs of both small cells stopped on an
order argument of the operator's own, measuring nothing. On `02884158` the first editor-app gate failed in
`editor_history_browser` ("Browser command timeout Input.insertText") because the host suspended from
06:11 to 07:07; that journey passed alone, and the whole gate passed with suspend inhibited.

### Capacity in the running editor

The real editor, opened through the same browser runner and endpoints on `02884158`
(`tests/editor_capacity_browser.mjs`, part of the editor-browser gate): the 110-page report (660
paragraphs, 253,250 source bytes, 40.6 MB packet, 44.2 MB SVG) and the bundled "Mixed publication and its
closure". Three edits each; ack and preview ranges in ms, process RSS from the same memory census.

| Route, browser | Report open | Report ack | Report preview | Worker live / peak | Browser RSS | Mixed open | Mixed ack | Mixed preview |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Native, Chrome | 12.5 s | 249 to 277 | 4.8 to 5.2 s | 672 / 896 MiB | 2.70 GiB | 1.53 s | 28 to 95 | 65 to 250 |
| Native, Firefox | 19.6 s | 148 to 524 | 5.1 to 6.2 s | 672 / 896 MiB | 4.58 GiB | 1.69 s | 92 to 196 | 172 to 358 |
| Wasm, Chrome | refused | | | 17 / 180 MiB | 1.45 GiB | 758 ms | 47 to 229 | 153 to 510 |
| Wasm, Firefox | refused | | | 17 / 180 MiB | 1.99 GiB | 1.01 s | 54 to 138 | 172 to 460 |

The browser-owned Wasm route refuses the report with the stated reason ("This document needs more memory
than this editor route has; the source is kept.") and keeps the source; its 256 MiB quota holds about 30
report pages. Every report edit recomputes the whole publication, because the retained store (64 MiB) does
not hold it, and display memory is still about 5.5 KiB per glyph. Those are open W12 items.

## Visual-first endpoint definitions

These definitions were frozen on 29 October 2026, before any result was collected
with them. They do not relabel the explicit-settings campaign below: that campaign
keeps its own poll-based endpoints and numbers, and its cells are never pooled or
compared sample-for-sample with cells measured here.

Visual editing is the primary latency path. Source input must be acknowledged
promptly and exactly; its typeset preview and the explicit Reveal action are
separate endpoints with their own targets. All times use the top window's
`performance.now()`; iframe marks, native CPU and host times keep their own origins
and are reported nested, never added to top-window intervals.

| Endpoint | Starts | Ends | Target, median / nearest-rank p95 per session |
| --- | --- | --- | --- |
| Visual usable caret | page time immediately before the key is dispatched | first animation-frame callback in which the exact current owner has a usable native caret | 100 / 200 ms |
| Source acknowledgement | same | the native command response whose projection equals the expected source is consumed | 100 / 200 ms |
| Source preview current | same | the installation of a publication for that acknowledged revision is adopted | 250 / 500 ms |
| Reveal usable caret | page time immediately before the Reveal click | first animation-frame callback with a usable caret for the revealed owner | 100 / 200 ms |
| Sustained typing drain | final dispatch of 80 events at 125 ms cadence | queue drained with exact source/history and a current usable caret | 1,000 ms |
| Rapid Undo drain | final of 10 Undo clicks, each at least 125 ms after the previous and once Undo is enabled | queue drained, exact original source/history, current publication | 1,000 ms |

"Exact current owner" means one animation-frame predicate evaluated in the page: the
editor model equals the expected source, the active reader's revision differs from
the pre-edit revision, the command selection names that reader's document, revision,
publication and generation, a native selection exists and the native caret has a
nonzero rectangle. The predicate records the identity it observed. After the
sample, the driver independently requires that identity to equal the settled
acknowledged revision and publication, with exact source and history; otherwise
the sample fails. The frame callback approximates the frame that presents the
caret; it is not key-to-photon latency. Polling (25 ms) remains only for drain and
completion checks.

Each passing visual sample is also partitioned into consecutive top-window
intervals whose sum equals its usable-caret latency: dispatch (start to command
request), commit (command round trip), schedule (command response to render
request), layout and capture (render round trip), handoff (render response to
installation start), queue (installation start to entry), transfer, staging,
commit (staged to committed), adopt (committed to adopted) and caret (adopted to the
usable frame). Native CPU phases, host encoding, reader marks and secondary
requests (every other POST route, with start/end) are reported inside or beside
those intervals without being added to them. A sample whose boundaries are missing,
out of order or associated with more than one render or installation remains a
latency sample but is reported as unpartitioned; it is never forced into the table.

The finite schedule is visual-first. Per route (native host, Wasm browser engine) and
browser (Chrome, Firefox): two Field Notes sessions of 25 visual and 25 source
samples rotating the first, middle and end article paragraphs; the first session
adds one sustained typing burst (deletion and trusted paste included) and one rapid
Undo sequence over ten separately acknowledged visual characters; single-frame and mixed paragraph-style controls with five samples;
the 31,332-byte uniform report and the 3,802-byte long paragraph with three samples.
The two capacity refusals remain refusals without invented timings. A baseline run
of the Field Notes and uniform-report cells precedes any production change and uses
the identical runner and definitions; the final run repeats the whole schedule.
No retries, no concurrent builds or tests, and every failed cell stays failed. The
external schedule, runner hashes and asset identities are recorded under
`/home/david/projects/litryn-tc1-evidence/visual-first/`.

## Visual-first campaign results

Baseline: assets `34f075f` (runner/drain-test commits, no production change), the
Field Notes and uniform-report cells, 12 of 12 passed. Final: implementation and
assets `98c27a4`, the whole schedule, 24 of 24 passed. Both ran on 29 October 2026
with no retries and no concurrent builds or tests; one-minute load averages were
1.1–3.2 (baseline) and 1.6–3.4 (final). Field Notes values are per session (25
samples); report, long-paragraph, single-frame and paragraph-style cells have 3–5
samples and burst/rapid-Undo one sequence each, so they do not establish
distributions. Every sample of every cell was partitioned.

Production changes between the runs: continuing stories are sized with a
layout-only producer (no paint or inspection capture during the capacity pass);
prepared automatic-hyphenation patches certify original spaces without tracking;
one obsolete publication transfer drains detached instead of holding the newest
installation (diagnosed as `queue.draining` and required idle by the drained
endpoint). A deferral of the publishing-state query during installation was
rejected: it left the unplaced-story status unrefreshed in the publishing journey.

Visual usable caret, Field Notes, median / p95 ms per session (target 100 / 200):

| Route / browser | Baseline | Final |
| --- | --- | --- |
| Native Chrome | 95.1 / 118.2; 95.2 / 141.4 | 93.5 / 126.5; 99.5 / 132.9 |
| Native Firefox | 125 / 174; 128 / 211 | 138 / 260; 127 / 185 |
| Wasm Chrome | 124.0 / 168.7; 125.5 / 166.5 | 115.5 / 163.5; 118.6 / 165.6 |
| Wasm Firefox | 183 / 246; 196 / 246 | 185 / 292; 179 / 282 |

Only native Chrome meets both visual targets. Native Firefox misses the median and,
in final session 1, the p95; Wasm Chrome misses the median; Wasm Firefox misses
both. The Field Notes changes are within session-to-session variation except Wasm
Chrome's layout/capture interval (55–58 to 52 ms medians).

Final Field Notes source endpoints, median / p95 ms, sessions 1; 2:

| Route / browser | Source acknowledgement (100 / 200) | Source preview current (250 / 500) | Reveal usable caret (100 / 200) |
| --- | --- | --- | --- |
| Native Chrome | 6.0 / 8.4; 6.2 / 7.7 | 83.2 / 94.2; 81.4 / 104.4 | 35.4 / 45.6; 38.8 / 62.9 |
| Native Firefox | 9 / 20; 9 / 34 | 92 / 132; 94 / 137 | 41 / 71; 40 / 58 |
| Wasm Chrome | 8.8 / 11.2; 8.6 / 11.2 | 109.8 / 138.4; 111.6 / 132.8 | 41.0 / 58.4; 44.5 / 57.7 |
| Wasm Firefox | 12 / 33; 12 / 102 | 132 / 213; 139 / 383 | 43 / 60; 42 / 105 |

Source acknowledgement, preview and Reveal meet their targets in every final Field
Notes cell and in the single-frame and paragraph-style controls. They do not on the
large inputs: the uniform report meets acknowledgement (9.6–26 ms medians) but misses
source preview (532.4 / 544 / 692.8 / 882 ms medians, native Chrome, native Firefox,
Wasm Chrome, Wasm Firefox) and Reveal (161–169.5 ms medians; p95 168–183.4 ms), and
the long paragraph's Wasm Firefox source preview median is 278 ms. These values are
from the same final cells (`final/summary.json`); no cell was rerun to correct this
summary.

31,332-byte uniform report, median ms (3 samples), baseline → final:

| Route / browser | Visual usable | Layout and capture interval | Source preview |
| --- | --- | --- | --- |
| Native Chrome | 582.8 → 575.1 | 329.3 → 288.8 | 549.3 → 532.4 |
| Native Firefox | 677 → 581 | 342 → 285 | 579 → 544 |
| Wasm Chrome | 807.9 → 732.4 | 498.3 → 459.3 | 740.6 → 692.8 |
| Wasm Firefox | 1036 → 979 | 657 → 625 | 964 → 882 |

The layout/capture reduction (32–57 ms) is consistent with removing the sizing
pass's paint capture; the report remains far above every visual target. Its final
remainder is layout/capture (289–625), transfer (77–112) and staging (141–180).
Final-only controls: long paragraph visual 157.3 / 195 / 210.7 / 312 ms medians
(native Chrome, native Firefox, Wasm Chrome, Wasm Firefox); single-frame 23–32 ms;
paragraph-style 38–61 ms.

Drains after the final dispatch or Undo click, ms (target 1,000), baseline → final:
burst 126.1 → 125.2, 890 → 301, 176.1 → 183.0, 241 → 350; rapid Undo 90.8 → 96.8,
668 → 246, 147.1 → 131.6, 284 → 236 (same route order). All met the bound; Wasm
Firefox cancelled three superseded installations in both runs and none failed.
Single sequences cannot attribute the native Firefox change.

The native SDK A/B measurement of report rendering (about 318 → 286 ms) is a
native hint only, not browser acceptance. The two capacity witnesses remain
refusals without timings. Evidence, runner hashes and asset manifests are under
`/home/david/projects/litryn-tc1-evidence/visual-first/` (`baseline/`, `final/`).

## Continuing-flow plan retention campaign

**Accepted.** Each story keeps one selected-plan store per flow pass, with compact
exact keys ([PARAGRAPH_OPTIMIZATION](PARAGRAPH_OPTIMIZATION.md#owned-selected-plan-reuse)).
Before this change the report's sizing and final passes replaced each other's store
generation, so no paragraph ever reused its plan (0/86 hits after any edit).

Baseline `a12b8e72efadd41e2482fbb6e1c169d27df24461` (refinement cleanup; C identical
to `328fa35`) and candidate `e6ea8a334bc2fc5c88ee6cc568c430ee603458cd` were built
from clean detached worktrees, each with its own GCC Release native worker, Emscripten
6.0.9 editor engine, inspection build and app/browser bundles. The schedule
(80 cells, two sessions, base→candidate then candidate→base, identical runner hashes)
and its acceptance rule were frozen before timing. Visual-first order, frame endpoints,
Chrome 155.0.8059.39 / Firefox 157.0.1, 1440×1000. Host load 1.4–3.0, CPU frequency
not locked. 78 cells passed; two 3-sample small controls (baseline Wasm Chrome
paragraph-style session 2, candidate Wasm Chrome single-frame session 1) failed at
browser start ("Inspected target navigated or closed") before any sample and were
not retried.

Uniform report (31,332 bytes, 14 pages, one story), one-letter visual edit,
median ms, 16 samples per identity (both sessions), baseline → candidate:

| Route / browser | Visual usable (p95) | Source preview | Layout/capture | Render request | Plan hits |
| --- | --- | --- | --- | --- | --- |
| Native Chrome | 546.3 → 434.2 (621.2 → 486.6) | 511.8 → 396.7 | 283.0 → 172.3 | 283.0 → 172.4 | 0 → 85 |
| Native Firefox | 630 → 505 (745 → 560) | 560 → 445 | 292 → 185 | 292 → 185 | 0 → 85 |
| Wasm Chrome | 759.5 → 635.1 (803.9 → 678.4) | 705.9 → 576.1 | 461.4 → 333.6 | 461.5 → 333.6 | 0 → 85 |
| Wasm Firefox | 992.5 → 803 (1038 → 899) | 901 → 734 | 610 → 427 | 610 → 427.5 | 0 → 85 |

Every candidate report sample reused 85 of 86 paragraph plans. Native selection/
replay CPU fell from 70.7 to 14.5 ms (Chrome); Wasm elapsed selection 92.6 → 28.6
(Chrome) and 131 → 37 ms (Firefox). Transfer (83–120 ms), staging (141–190 ms),
serialization and adoption are unchanged: they rebuild the complete packet and SVG,
and now dominate the report. Source acknowledgement (8.6–26.5 ms) and Reveal
(161–178.7 ms) are unchanged; preview still misses its 250 ms target and visual
usability its 100 ms target. Per-session report medians differ by 1–29 ms (candidate) and 1–52 ms
(baseline); in every group both candidate sessions are below both baseline sessions.

No-regression rule (each route/browser, max(25 ms, 10%)): satisfied by Field Notes
visual usable (94.9 → 96.7, 135.5 → 132.5, 127.6 → 123.1, 186 → 202 ms), its source
preview, acknowledgement and Reveal, and every small control. Field Notes burst drains
126.6 → 125.5, 400.5 → 268, 151.4 → 153.1, 481.5 → 410 ms and rapid-Undo drains 89.8 →
98.9, 248.5 → 216.5, 132.3 → 137.7, 281 → 175.5 ms (n=2 each; same route order) all
remain under the 1,000 ms bound. Field Notes (explicit pages, no paginate)
already reused 38 plans and was unaffected. Warm reuse leaves the automatic-paragraph
capacity witness's cold sizing refusal identical (search outcome, 262,144 edges used)
before and after an edit (`profile/warm-refusal-automatic.json`).

Retained native memory falls because exact keys shrink (report 8.39 MB → 1.50 MB per
pass): median live bytes 94,746,063 → 91,144,879 and peak 211,028,182 → 207,426,998
(native); Wasm 75,992,515 → 72,332,339 live and 173,944,530 → 170,284,354 peak. Field
Notes live/peak fall by 1.3 MB. Inspection heap (41,943,040 bytes) is unchanged.
Process and JavaScript heaps are not measured.

Work avoided per one-letter edit on the report, per final pass: 12,410 states,
208,505 edges and 523 materializations of logical search (still charged to the same
allowance), with ordinary replay of every hit. An edit that adds a line before
paragraph 26 now leaves 85 hits of 86: in one measure later paragraphs' breaks do not depend
on their incoming cursor and are placed again (formerly 25 hits). Equality with
`LITRYN_NATIVE_PLAN_REUSE=off` and the baseline build holds for packet, SVG, layout
facts and search admission over nine fixtures (`profile/oracle/`) and in
`tests/editor_flow_plan_reuse.mjs`.

Evidence: `/home/david/projects/litryn-vi1-evidence/campaign/` (`schedule.json` and
its hash, `run-campaign.py`, `summarize.py`, `run1/` per-cell JSONL/logs,
`results.json`, `summary.json`) and `profile/` (discriminators and oracles).

## Explicit-settings campaign, 29 October

The single-model campaign used implementation `0876a6e416284cb36e69a36e3f8853ccb12aa5d2`
and matching native/Wasm assets on 29 October 2026. Its frozen 28-cell schedule had
no retries and ran without concurrent builds or validation sessions. Twenty-seven
cells completed their functional/source-history checks. One Wasm Chrome Field Notes
session failed during launch (`Inspected target navigated or closed`), before any
latency sample. It remains a failed cell; its intended second-session coverage is
not inferred from the successful session.

Field Notes uses two sessions of 25 source and 25 visual samples per browser/route,
plus an 80-event burst at intended 125ms cadence. Single-frame and mixed paragraph
style controls use five samples; substantial automatic prose and the admitted
31,332-byte report/3,802-byte paragraph controls use three. Small controls do not
establish population latency distributions. Source samples include the separate
real Reveal action needed to obtain a current native caret.

Median / nearest-rank p95 milliseconds, with sessions kept separate:

| Route | Field Notes source median / p95 | Visual median / p95 | Burst drain, ms |
| --- | --- | --- | --- |
| Native Chrome | 130.8 / 168.2; 129.1 / 165.7 | 101.8 / 130.9; 101.5 / 130.1 | 126; 126.7 |
| Native Firefox | 153 / 370; 176 / 242 | 149 / 202; 149 / 276 | 270; 265 |
| Wasm Chrome | 164.6 / 202.1; launch failed; no samples | 131.1 / 162; launch failed; no samples | 188.3 |
| Wasm Firefox | 229 / 312; 201 / 353 | 195 / 263; 201 / 308 | 315; 468 |

**Overall responsiveness acceptance remains unmet.** The unchanged goals are
100ms median / 200ms p95 usable native caret and 1,000ms burst drain. No completed
Field Notes session meets the median goal for both source and visual input. All
single-frame and mixed-style controls meet both latency goals in their small
samples. The large automatic report misses latency goals on every route; Wasm
burst drains exceed the goal, and one native Firefox drain is 1,014ms.

The newly admitted uniform report composes to 14 pages, but its source medians are
753.5–1,264ms and visual medians 618.4–1,027ms. The two-page long paragraph has source
medians 196.3–348ms and visual medians 165.2–366ms. These are per-cell extrema, not
pooled samples or a comparison with the previous campaign. The automatic and
unequal-frame capacity witnesses refused when this campaign ran and have no measured
usable-caret timing; they now compose (see STATUS).

Actual dispatch cadence and drain are retained separately. The largest recorded
Node send interval was 786.1ms. Driver time, browser performance time and native
CPU time have separate origins; nested intervals are never added as attribution.
A short final drain does not establish smooth delivery or key-to-photon latency.

The external acceptance index is
`/home/david/projects/litryn-tc1-evidence/continuing/ACCEPTANCE.json`.
`responsiveness-schedule.json` embeds source/asset identities and the finite schedule;
`responsiveness-results.json`, `responsiveness-summary.json` and
`responsiveness-summary.csv` index every raw per-cell JSONL/log in `responsiveness/`.
Calibration runs are separate and excluded. Source diffs, independent host facts,
proofs and inspected screenshots have their own records. Desktop IME, real OS save
pickers, browser UI zoom and other operating systems remain unqualified.

## Reference measurements

The older observations below remain bounded reference evidence for retained
publication-cost decisions and rejected alternatives. They keep their original
inputs, failures and qualifications and are not acceptance of today's tree or pooled
with the campaign above. Measurements naming Writing, Optimize or an explicit
Live profile describe retired workflows; the current product has one composition
model and none of those quality-upgrade endpoints.

## Live publishing qualification

The four-page Live candidate was measured on 26 October 2026 at
`28b1c4ca5bff1ccfd51e93fc1b4f2ff73012f603`, on unchanged production implementation
`2a58b5bfe77dce6a68dff4cdaa020efe18eb1074`. This is a new workload, not a paired
speedup claim against the earlier prose baseline. P03's integer writer remains;
rejected decoding/materialization/outline trials remain reverted.

The frozen schedule ran two order-balanced sessions per native/Wasm ×
Chrome/Firefox route, 25 source and 25 native visual edits per session, rotating
first/middle/end article paragraphs. Each session also delivered 80 declared
8-Hz events over ten seconds, including deletion and trusted same-story paste.
There were no concurrent builds, sanitizers or other test sessions. Same machine,
compiler/toolchain and browser versions as the configuration below; the assets
were rebuilt for the publishing model, with packet 12 / ABI 11 and application wire 25.
Native assets retain manifest commit `a640d432cafaded9888d107fb4e7f29d533b0cad`,
worker SHA-256 `057610e5fe32b3bcb6fdae1283aab855ef2c34c91853513964dcbcf217f4dd5f`.
Browser assets retain `3df0cf645e13a6ab70a10a7d5a021c73b73130ed`, Wasm worker
`8049c9b184d57d9e9ef12e249d2f6d0ef1ea6488b69715a9272be656c24f299a`.
Both manifests record dirty state; every packaged file was checked against its
original manifest and applicable production inputs. No artifact was relabeled.

Automation-to-observation milliseconds, median / empirical nearest-rank p95;
**50 samples per source/visual cell**, all retained:

| Browser / engine | Source → usable caret | Native visual → usable caret | Worst burst drain after final dispatch |
| --- | ---: | ---: | ---: |
| Chrome / native | 128.8 / 151.7 | 96.8 / 132.3 | 126.9 |
| Firefox / native | 161.0 / 302.0 | 160.5 / 257.0 | 325.0 |
| Chrome / Wasm | 155.3 / 189.3 | 129.1 / 156.7 | 167.7 |
| Firefox / Wasm | 211.0 / 338.0 | 188.5 / 294.0 | 562.0 |

**The proposed median of 100 ms / p95 of 200 ms target is met only by native Chrome visual
editing. Overall responsiveness acceptance remains blocked.** Source samples
include a separate real Reveal action after publication, not automatic visual
caret recovery. Source maxima were 161.5/590/207.1/495 ms in table order; visual
maxima 141.4/293/188.2/391 ms. All eight bursts preserved exact final source, journal
and current usable native caret and drained within the proposed 1000 ms bound.
The runner observes after the full ten-second delivery interval, so drain is a
conservative observed bound, not an exact completion timestamp.

Actual dispatch cadence, each driver call and every rAF gap are retained.
Native Firefox had a 785.6 ms driver call and a 735.2 ms top-window rAF gap during
one burst; their clocks are separate and they are not combined into one causal
interval. The cause is unclassified. Fast final drain does not erase that stall
or establish smooth continuous input. No timed sample was discarded or retried.
Telemetry retained all events without overflow. Focus transitions and caret
viewport positions remain raw observations; expected focus handoff is not described
as zero focus interruption. Physical key-to-photon was not measured.

The current observations identify complete-publication production/installation
as the next owning cost. Session medians for acknowledged
source were 30–44 ms; publication after that observation was 61–130 ms. The existing
frame-readiness interval had session medians 48–66 ms. These are nested intervals,
not additive attribution. Native CPU versus Wasm elapsed diagnostics remain
separate. The native packet was about 1.138 MB and SVG about 0.863 MB per single edit,
with about 1.76 MB sections transferred. Current story-plan and paint reuse remain
active, yet the complete reader/publication still needs substantial work. No new
optimization is claimed by this campaign and no lower typography policy was used.

Caller-accounted four-page retained allocation had medians 17.61 MB native and
14.76 MB Wasm; session peaks reached 33.40 MB and27.99 MB respectively. Inspection
storage is recorded separately. These are not process RSS, JavaScript heap or the
editor worker's complete Wasm heap, and overlapping scopes are not summed.

Supplements used the existing runner and fixtures, without applying four-page
thresholds to every document. Three simple one-frame source/visual samples per
route had visual medians 29–37 ms. Three 100-paragraph samples per operation/route
kept Writing, explicit Optimize and mixed reuse separate; visual medians were
288/323/384/495 ms (native Chrome/Firefox, Wasm Chrome/Firefox). Native/Wasm
session peaks reached 147.43/129.81 MB. Four automatic-hyphenation budget controls
retained exact source/history and the expected refusal.

Forty real frame-width, named-style, pointer-drag, image-resource and Undo/Redo
controls passed, with one action of each kind per route. Frame-drag dispatch to
current/drained publication was 118.7/295/154.4/347 ms in the same route order;
this is one completed drag, not continuous drag smoothness. Source-only object
and settings commands are not required to invent a text caret. All changes were
exactly undone, followed by actual current native input.

Outside timing intervals, the runner records exact editable-cell bounds, logical
spans/flags, story-relative line partitions/reading order and native column boxes.
Unrelated story text and observed editable geometry remained equal after article
edits. Zero-cell/generated output is explicitly outside that cell comparison.
All 64 selected incremental results, including frame/style/resource changes, also
matched complete canonical facts from a fresh explicitly trusted native SDK owner
with the exact resolved project. Pre-sample packet observation warms inputs; these
are warm single-edit controls. Cold launch/document observations remain separate.

Raw evidence is under `/home/david/projects/litryn-live-layout-evidence/`:
`live-integrated-freeze.json`, all 24 `live-integrated-*.jsonl` files,
`live-integrated-status.json` and `live-integrated-summary.json`. Original failed
campaign/pilot records remain separate: the demonstrated pending-paste repair,
a cross-realm observer check, a multi-key history assumption, and initially absent
cold-control environment inputs. Pre-freeze pilots are not added to the 50-sample
cells. See [functional qualification and remaining limits](LIVE_PUBLISHING.md#limits).

## Bounded Live preparation and remaining acceptance limits

The continuation starts from pushed candidate `c06c9124d88bd3af63e94092c1c1a35ccbb608bb`.
The original acceptance index, every indexed log hash, packaged assets and native
worker identity were recovered and checked. The original campaign above keeps its
own inputs, failures and qualifications. A later Firefox idle-use comparison also
exists in `firefox-idle-comparison-{freeze,completion,summary}.json`: 200 single edits,
four bursts and 12 exact cold controls. Its source/visual median / p95 were
166/333 and 137/217 ms native, 189.5/281 and 185/254 ms Wasm; neither route met both
targets. Native driver maxima of 683.5 and 529.4 ms accompany separately clocked
rAF maxima of 667.9 and 484 ms. Requested desktop idleness was not enforced.
Neither campaign is relabeled or pooled with the new measurements.

The recovered four-page samples distinguish acknowledged source from publication,
explicit Reveal, usable native caret and burst drain. Source acknowledgement medians
were 29.4–45.5 ms across source/visual cells. Parent installation medians were
42.9–90.5 ms; iframe paint-key preparation 8.4–10 ms, HTML preparation 3–3.8 ms and
reader import 8.6–11 ms. These are overlapping/nested intervals, not an additive
breakdown. Accounted engine-stage medians were about 18.3–18.4 native CPU ms versus
38.5–50 Wasm elapsed ms. Complete capture, transfer and fresh reader adoption remain
costs. Those clocks do not establish where a browser input driver stalled.

Within the original native Firefox burst's **735.2 ms top-window rAF gap**, no
recorded command/render request or input event overlaps the gap on that same clock.
The later large idle-comparison native gaps have the same property. This excludes
those measured request intervals from that gap; it does not exclude installation,
GC, browser scheduling or driver/environment delay. The 785.6 ms Node driver call
has a separate origin and cannot be aligned or subtracted to assign a cause.

A separately labeled Firefox supplement observes stage and commit with the same
top-window clock as rAF. Parent/candidate synchronous stage median/max were
15/26 and 14/24 ms; commit median/max 4/10 and 4/12 ms. The largest burst gaps
were 100.4/133.6 ms, overlapping 16/14 ms synchronous stage work and part/all of
5 ms commits, with longer asynchronous readiness spans. Overlap does not assign
the whole gap to those operations. The 735 ms stall did not recur; its cause
remains unclassified. These five-source/five-visual supplements are excluded from
primary cells and do not establish speedup or eliminate observer overhead.

Commit `84e28b529c969f105c561acb2d701b61c8267516` avoids repeating the existing full
paint validator for an exact current page. Reuse requires identical paint bytes
(including diagnostic tuples), viewport, resource namespace and every referenced
producer outline string. Changed/missing dependencies use the unchanged full
validator. Only current-page preparations and one candidate are retained; no
reader, target, caret or edit authority is reused by this cache. Fresh packet,
reader construction and current-authority adoption remain mandatory. No parser,
renderer, typography policy, C algorithm or quota changed.

Actual first/middle/end Field Notes captures skip preparation of 257/257/3054
unchanged glyph records (one/one/three pages). Complete native SVG, snapshot and
packet remain byte-identical to the original worker; standalone HTML differs only
by the added shell code. Independent full recomputation, changed diagnostics,
resources and viewport, malformed/missing dependencies, failed candidates and
three deliberately removed-guard negative controls were checked. The tradeoff is
about **751,881 retained paint code units** for this fixture plus bounded dependency
maps; this is logical retained data, not measured JS heap or process RSS.

The exact frozen runner, 24 commands, counts, order and thresholds were repeated
with matching rebuilt assets. All 400 four-page single edits, eight 80-event bursts,
24 simple edits, 60 larger-prose/Optimize samples, 40 layout/history/resource
controls and four expected refusals passed their functional controls. All 64
selected results matched fresh-owner canonical facts. No telemetry event was lost.
The four-page latency result is still **one passing cell out of eight**:

| Browser / engine | Source → usable caret, median / p95 ms | Visual → usable caret, median / p95 ms | Worst burst drain ms |
| --- | ---: | ---: | ---: |
| Chrome / native | 122.2 / 139.3 | 89.7 / 123.8 | 125.9 |
| Firefox / native | 145 / 259 | 158 / 211 | 775 |
| Chrome / Wasm | 150.7 / 184.1 | 120 / 164.4 | 179.7 |
| Firefox / Wasm | 201.5 / 390 | 199 / 318 | 701 |

The unchanged targets remain median ≤100 ms / empirical p95 ≤200 ms, with 50
samples per cell. Only native Chrome visual editing meets both. Wasm Firefox
source/visual tails are higher than in the original campaign; no general latency
improvement is claimed. Source/visual maxima in table order were 148.7/129.5,
297/230, 198.5/174.1 and 433/406 ms. Source acknowledgement and native publication
precede a separate real Reveal action:

| Browser / engine | Source acknowledgement median ms | Source → current publication median ms | Explicit Reveal → usable median ms |
| --- | ---: | ---: | ---: |
| Chrome / native | 30.15 | 77.35 | 37.7 |
| Firefox / native | 34 | 85 | 58.5 |
| Chrome / Wasm | 30.1 | 104.3 | 39.15 |
| Firefox / Wasm | 34 | 135 | 63 |

Medians are not additive. Visual-input acknowledgement medians were 28.9/34/
29.25/45 ms in table order; visual publication and usable-caret observations
coincide in this runner. None of these endpoints measures screen presentation.
Iframe key preparation medians are now 6.8–7 ms versus the original 8.4–10 ms;
reader import remains 8.4–11 ms and parent installation 39.8–86.5 ms. All primary
single-edit observations report one or three reused page preparations. This
supports the bounded work reduction, with historical timing comparisons qualified
by the distinct campaigns and toolchain records below.

All bursts met the unchanged 1000 ms observed drain bound, but cadence remains a
separate failure to qualify. Native Firefox dispatch intervals had p95 358.5 ms,
maximum 709.2 ms and maximum lateness 582.6 ms against the declared 125 ms cadence;
Wasm Firefox maxima were 388.6/263.0 ms for interval/lateness. Chrome interval
maxima were 126.7/126.6 ms. Native Firefox driver/rAF maxima were separately
708.1/784.4 ms; Wasm Firefox 387.4/467.9 ms. The largest Firefox gaps again have no
overlapping recorded command/render request or input event on the top-window
clock. Primary cells do not instrument stage/commit, so installation and
browser/environment causes remain unseparated there. The short supplement's
failure to reproduce a large stall does not resolve these new observations.
Final source, shared history, pending-input drain and current native caret checks
all passed; fast final drain does not establish continuous smoothness.

The exact paragraph-composer capacity witness is the original 3,119,542-byte
`field-notes-first-output/Field Notes.litryn-project`, SHA-256
`ca353d4cacb076b739f924cd9d0e79185a845a02b19044c31d2e89bb6c040fc0`.
Its unchanged 8,721 source bytes hash to
`5aa142c4501dfbd042e8d35b939c0540dc2e17227fb9cd0f5a2a3d982dfb89b4`.
The original binary reproduces refusal with `renderStatus=4`, phase 5,
`exhausted=4` (materializations). Debugger observation of that same implementation
locates the charge in `litryn_optimizer_evaluate_measure` → `flow_evaluate` →
`exact_segment`. The first article paragraph spends 3,965 materializations after
131 in earlier stories; the total reaches the unchanged 4,096 allowance. Rendering
that selected article alone also reaches 4,096 in its first paragraph. Candidate,
state and edge allowances are not the exhausted owner; allocation is not the
reported failure. Finite-flow search retains region/cursor and line-count state,
so the uniform-width fast index cannot simply replace it. No demonstrated counting
error justifies a correction. A future exact reuse algorithm needs independent
proof across placement, continuation, metrics and keeps. The fixture, composer,
objective and allowance remain unchanged; long-article paragraph capacity is open.

The original LuaJIT sanitizer suite remains **132/133**, with Writing timing out
at 180.08 seconds. Its unchanged isolated CTest control remains **171.48 seconds**
under the same 180-second deadline; the PUC full-suite Writing result remains
174.00 seconds. Original progress reached varied 100-paragraph mixed reuse after
completing repeated/tracking cases, so this was a cumulative witness timeout, not
an observed first Writing-request hang. Same-orchestrator wall-clock records prove
that the browser-app build/test gate overlapped the final timeout window, alongside
CTest's four jobs. They do not attribute CPU or prove contention caused failure.
A single supplemental request observation used the same test, original sanitizer
executables, fixtures and 180-second deadline, with no concurrent agent test/build.
It completed in 168.62 seconds (159.87 user + 10.88 system seconds). Its 513
completed requests totaled 149.57 seconds on the Node clock, including 65 full
reference renders totaling 66.05 seconds and 239 purpose/refusal requests totaling
80.80 seconds; the longest completed request was 3.50 seconds. This supports a
cumulative-work diagnosis, not a demonstrated LuaJIT deadlock. Unobserved time
includes CLI/oracle/cleanup work and is not assigned by subtraction. The observer
run is supplementary, not the unchanged control or a replacement suite result.
No deadline or test coverage changed. That timed-out test, `litryn.editor_writing`
(`tests/editor_writing_native.mjs`), was removed when Writing was retired, so this
qualification belongs to the historical suite and cannot be re-run on the current
tree; the current full sanitizer suite has no recorded run in this report.

Fresh validation for the shell change passed GCC Debug 89/89, GCC Release 102/102,
Clang Release 102/102 and headers; the app unit suite passed 31 invocations, full
native-host acceptance passed 97 invocations across Chrome/Firefox, and the actual
editor Wasm gate passed 123/123 CTests plus browser-owned journeys and independent
SDK facts/PDF/all-page SVG comparisons in both browsers. Original C/provider,
allocator/sanitizer/analyzer qualifications retain their original identities;
no production C source or header changed. Setup failures are retained separately:
Emscripten cache access, missing private Weston PATH and debugger launch/argument
setup. The first derived comparison summary included 12 cold-control declarations;
the corrected count is 64 actual comparisons. Both summaries and all raw runs are
retained. No desktop services or input language were changed. OS IME and physical
screen-presentation latency remain unmeasured.

New evidence and matching assets are indexed under
`/home/david/projects/litryn-live-layout-evidence/responsiveness-continuation/`.
`index.json` links the recovered original index, new command/log hashes,
`candidate-assets.json`, capacity/debugger and Writing observations, supplemental
Firefox records and all frozen repetition rows. The new native package keeps its
actual dirty `c06c912` manifest; browser packaging keeps dirty `84e28b5`.
Worker hashes are respectively
`4b2604fb1e83ef1fe0bdedd2923b576176231f41e24e1332702865b49b45c40e` and
`baf981c3a94e5651ec7723138be42c2d8d440b88b3709176fa02cc4ac2d04c76`.
The native layout-input identity is unchanged. CMake is now 4.3.0 rather than
3.31.6; the recorded compiler/browser/provider versions and sampled compile flags
match. New and historical timings are not a randomized paired speedup experiment.
The frozen repetitions ran serially after gates, without concurrent agent builds
or tests. No threshold was weakened and no timing sample was dropped or retried.

### Readable authoring workspace recheck

The same frozen schedule (two order-balanced sessions × 25 source and 25 visual
edits per route, 80-event bursts, three control documents, layout controls) was
repeated on 28 October 2026 at `b35141afeb4586ecba863b307f1ed47212ac0fca` with the
readable authoring workspace, readable typed punctuation and one-position arrows.
The cold project was rebuilt from the unchanged Field Notes source and resources
for that campaign's profile (8,889 source bytes). Native and browser assets carry that
commit; the only untracked path is the `apps/editor/node_modules` link. No build or
other test ran concurrently. All 24 runs, 400 single edits, eight bursts, 24 simple
and 60 larger-prose samples and 40 layout/history/resource controls passed their
functional checks; the 512-paragraph Optimize control again refused as expected
(`exhausted=3`). Median / nearest-rank p95 ms, 50 samples per cell:

| Browser / engine | Source → usable caret | Visual → usable caret | Worst burst drain ms |
| --- | ---: | ---: | ---: |
| Chrome / native | 131.8 / 163.0 | 99.6 / 137.1 | 126.2 |
| Firefox / native | 169.5 / 338.0 | 147.5 / 210.0 | 926.0 |
| Chrome / Wasm | 165.0 / 197.5 | 122.9 / 169.4 | 254.5 |
| Firefox / Wasm | 211.0 / 352.0 | 188.5 / 281.0 | 375.0 |

The result is unchanged in kind: **only native Chrome visual editing meets the
100/200 ms targets**, and the workspace adds no claimed speedup. Source maxima were
171.3/582/222.7/425 ms and visual maxima 140.2/282/196.3/336 ms in table order.
Source acknowledgement medians were 33.2/37/31.3/35 ms, source → current publication
85/100.5/116.1/149 ms, and explicit Reveal → usable 43.6/64.5/42.9/57 ms. All bursts
drained within 1000 ms; native Firefox's 926 ms is close to that bound and is
recorded with the unclassified Firefox stalls above. Single layout-control
observations ranged 91–343 ms (Firefox/Wasm frame drag highest). Raw rows, identities and the
aggregation are retained outside the tree with the other campaign evidence.

## Tested configuration and method

Measured 19 October 2026. Measurement code:
`2a3d2349ba1783b02422f60273825c60e2b2a96a` on accepted implementation
`18320b41bc53c9a34f5317832df67e24f6c232af`; the later report-only changes do not
change measured inputs. Release assets retain their actual identities:

| Route | Original packaged commit | Worker SHA-256 prefix | Runtime |
| --- | --- | --- | --- |
| Native loopback | `ae3a07c165f84506ccf5c329707f99ec5f5ed7a2` | `cbe8592e01bd` | GCC 16.2.1 / pinned LuaJIT |
| Browser-owned | `723a137652f29ddce5cffe72881087525bf82ff7` | `89187138e823` | Emscripten 6.0.9 / PUC Lua 5.1.5 |

Both use the same production sources, Tinos faces, Tinos family, policy 2,
1440×1000/DPR 1, default sections/paint/selected-plan reuse and explicit Writing.
CMake 3.31.6, Node 24.18.0; Ryzen 5 5600X, 32 GB, Fedora Linux x86-64.
Chrome 155.0.8059.39 is headless; Firefox 157.0.1 uses real input in the existing
private Weston/Xwayland session. Runs were sequential, before builds/checks;
one-minute host load observations ranged 1.17–2.83 on 12 logical CPUs. Frequency
was not locked. Host PID 1 was systemd; every post-session observation had zero
zombies. These are one-machine observations, not platform or tail-latency promises.

The existing `varied-prose-1` and `varied-prose-100` fixtures are opened and
explicitly trusted. Their exact hashes, fonts, effective policies, commands and
asset inventories are retained externally. Chrome has ten trials per operation,
split across two independent sessions with reversed route order; Firefox has five
medium-document trials per route. Normal Writing trials precede Optimize. Real
source navigation selects the middle paragraph before timing. Native input uses
source reveal, never inferred DOM text geometry. Every measured operation is
followed by a real native `Q` insertion and exact Undo; Undo restores bytes, not
identical caches/history. First/end paragraph controls are separate from timings.

Intervals start at an automation arm immediately before input, using the top
Window's monotonic `performance.now()`. Firefox delivered trusted events are
retained; the Chrome listener did not capture input events, so no delivered-event
timestamp is claimed there. Native transactions, exact accepted text and the real
driver path are checked independently. These are **automation-to-observation**
bounds, not physical key-to-screen measurements.

Source acknowledgement requires the complete CodeMirror model and acknowledged
revision. Publication requires the active reader and matching revision/publication/
generation. Usability additionally requires current command authority, selection
and visible native caret. Sampled queue drain is recorded separately. Source-pane
edits intentionally stay in Source: the subsequent explicit reveal-to-caret interval
is separate, not an automatic caret-recovery claim. Optimize changes no source or
journal; its response observation is not a source-edit acknowledgement.

Polling uses the existing 25-ms interval plus actual automation cost. Medium source
poll round trips had medians 1–2 ms and maxima 125–161 ms during main-thread work.
No sub-poll precision, screen presentation or next-frame claim follows. Iframe marks
keep their own time origin; only durations within that realm are computed. No
Worker/Node/Window timestamp subtraction is used. See [High Resolution Time](https://www.w3.org/TR/hr-time-3/).
Native `cpuUs` means process CPU time. In this SDK, musl `clock()` calls the WASI
clock shim, which uses `emscripten_get_now()` for process clocks: Wasm values are
**monotonic elapsed microseconds**, despite the existing diagnostics' CPU label.
Zero may be unavailable/below resolution. No security setting was changed.

## Results

Median **[minimum–maximum] milliseconds**; `n` is per operation. Medium corpus:

| Browser / route | n | Source ack | Source publication | Native single edit, usable | Eight-character burst, usable | Writing after Optimize, source publication |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Chrome / native | 10 | 31 [30–35] | 248 [239–332] | 304 [286–323] | 1006 [948–1038] | 250 [239–276] |
| Chrome / Wasm | 10 | 30 [30–35] | 383 [371–463] | 440 [413–476] | 985 [948–1046] | 392 [378–423] |
| Firefox / native | 5 | 8 [6–33] | 278 [268–318] | 368 [315–389] | 1100 [1090–1257] | 282 [268–287] |
| Firefox / Wasm | 5 | 34 [32–36] | 500 [484–519] | 581 [563–624] | 1259 [1224–1273] | 493 [482–510] |

Native single-edit source-ack medians were respectively 35, 32, 54 and 61 ms;
adoption and usable-caret observations coincided in these trials. Explicit source
reveal added median 149/150 ms in Chrome and 212/214 ms in Firefox (native/Wasm).
Full source-to-revealed-caret and queue-drain observations remain in every raw sample.

The burst is `xyzabcde`, with 32 ms **additional** spacing after each driver call,
without per-key publication waits. Actual send-spacing medians/ranges were
35 [32–137] / 33 [33–45] ms in Chrome and 49 [33–203] / 43 [34–66] in Firefox
(native/Wasm). Each native burst became three commands, each Wasm burst two;
all accepted exactly eight bytes. Final acknowledgement medians were 736/466 ms
and 792/579 ms respectively. Different actual delivery/grouping prevents interpreting
this as equal-rate throughput or one native transaction per keystroke.

First final planning and subsequent warm Optimize are deliberately separate:

| Browser / route | First Optimize usable (n) | Repeated Optimize usable (n) |
| --- | ---: | ---: |
| Chrome / native | 727 [723–731] (2) | 340 [324–381] (8) |
| Chrome / Wasm | 900 [885–914] (2) | 481 [467–538] (8) |
| Firefox / native | 768 (1) | 402 [344–458] (4) |
| Firefox / Wasm | 1133 (1) | 612 [596–625] (4) |

These are after ordinary Writing, not cold process-start measurements. Subsequent
Writing and marker/Undo operations leave retained final plans; they do not reset
the engine to the first-Optimize state. For the one-paragraph Chrome fixture,
native single-edit usable medians were 28 ms on both routes; source-publication
medians were 46 [30–57] ms native and 28 [28–34] ms Wasm (n=10). Poll granularity
precludes a meaningful claim of a small-document speed advantage.

Fresh-session navigation (Node automation clock, starter document; native process
already launched) took 223–276 ms native and 381–413 ms Wasm in Chrome (n=4 each).
Opening/trusting the medium fixture separately took 449–466 / 863–863 ms (n=2 each).
Firefox's single corresponding observations were 1053/1269 ms navigation and
714/1038 ms Open/trust. These small-n cold observations are not pooled with edits.

## Observed costs and limits of attribution

Medium source edit, stage medians in milliseconds; these durations overlap and
must **not** be added to the endpoint table:

| Browser / route | Accounted engine stages | Serialization stage | Parent installation | Iframe paint-key work | Reader import |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chrome / native | 80 CPU | 35 CPU | 149 | 37 | 26 |
| Chrome / Wasm | 204 elapsed | 140 elapsed | 154 | 37 | 25 |
| Firefox / native | 85 CPU | 35 CPU | 179 | 49 | 24 |
| Firefox / Wasm | 257 elapsed | 173 elapsed | 210 | 57 | 26 |

The engine total sums the disjoint slots of `native_presentation.c`'s stage clock;
it is not whole-request wall time. A burst's summary describes its final render,
not all prior renders; raw request records retain those separately. Parent
installation includes transfer, verification, staging and adoption, potentially
waiting for older installation work. Chrome medium source transfer medians were
47/50 ms, digest verification 8/8 ms and section decoding 8/8 ms (native/Wasm).
Iframe marks are cleared for each stage and tied to the adopted publication.

The roughly 22.6-KB source produces a 6.29-MB decoded packet and 8.42-MB sections
response. Native compressed transfer is about 1.53 MB; the local Wasm route reports
8.42 MB of transferred sections, not network traffic. Complete HTML-equivalent
output is about 9.52 MB. Native caller-accounted retained/peak allocations are
about 59.4/138.3 MB; Wasm C accounting is 50.9/120.8 MB. Pointer widths/runtime
configurations differ. The separate inspection heap capacity is 32.9 MB on both
routes. None of these scopes may be added. Editor-Wasm reserved capacity, JS heap,
browser/process peak memory and physical presentation were not measured.

The low-observation control (n=2 per operation, native small Chrome) disabled
request/event capture but retained correctness polling. Source-publication medians
were 45 ms instrumented versus 57 ms low; visual medians 28 versus 29 ms. This
small noisy control does not prove zero overhead or qualify medium-document polling.

## Baseline evidence

All **230 original primary operations**, 16 observation-control operations and
first/end marker controls passed. Both routes admitted Writing for
`repeated-words-512-auto`; explicit Optimize refused at the existing edge limit
without changing source/revision/history. These results remain at their original
identities, not relabeled as execution of the instrumented implementation.

Original evidence: `/home/david/projects/litryn-responsiveness-evidence/`.
`EXPERIMENT.md`, `schedule.json`, per-cell JSONL/session logs, `results.json`,
`environment-assets.json`, `summary.json`/`summarize.py` retain the exact method,
all attempts (including setup failures), assets and calculations. Owned sessions
are `/home/david/projects/lp-{cell}/`. The original `verified-acceptance.json`
verified 63 accessible prior artifacts and actual input diffs. Those application
results (`ae3a07c`: native 87/87; `723a137`: both browsers and Wasm 117/117) support
that baseline only. Fresh instrumented-implementation acceptance is recorded below.

## Serialization attribution

The observer implementation is `5e80d497d13208190e9025ff99a495bd0a380e10`; the
final measurement code is `03c39a2390370220d2f96a2d0d68da4a17061fc9` (clean).
Intervening changes affect only measurement tests. New native assets are packaged
at `5e80d497`, worker SHA-256 `8e1e5cb8435b`; new browser assets are packaged
at `03c39a23`, Wasm SHA-256 `75cb2c814134`. Both use the same inspection hashes
as above. Actual manifests, file hashes and effective Release flags were verified;
old assets retain their original identities and serve only as parent controls.

Six exclusive intervals cover the existing slot 9. HTML-parts setup includes
post-edit source-stop relocation, range validation and empty-root selection;
it is not just encoding. Cleanup includes report-length assignments and temporary
destruction. Inspection capture precedes this slot; failed-presentation destruction
follows its final clock and is excluded. Residuals are computed per render before
summarizing, never by subtracting medians. Nested SVG intervals are not added to
the outer totals.

Medium source edit, median [minimum–maximum] **milliseconds**. Native columns are
process CPU; Wasm columns are elapsed time. Valid zero means below resolution,
not an unavailable stage.

| Exclusive interval | Chrome native (10) | Chrome Wasm (10) | Firefox native (5) | Firefox Wasm (5) |
| --- | ---: | ---: | ---: | ---: |
| Source reserve/copy | 0.004 [0.003–0.004] | 0 [0–0] | 0.004 [0.003–0.004] | 0 [0–0] |
| Inspection packet encode | 1.032 [1.006–3.567] | 1.3 [1.1–3.9] | 1.055 [1.012–3.446] | 2 [1–4] |
| SVG fragment | 19.076 [18.804–21.835] | 87.9 [86.1–93.2] | 19.105 [18.868–21.249] | 109 [107–122] |
| Parts/selection | 0.001 [0–0.001] | 0 [0–0] | 0.001 [0.001–0.002] | 0 [0–0] |
| Native HTML/sections | 13.653 [13.429–21.89] | 46.15 [45–54] | 13.958 [13.469–20.534] | 60 [60–70] |
| Temporaries | 0.001 [0–1.483] | 0 [0–0] | 0.001 [0.001–1.382] | 0 [0–0] |
| Parent serialization slot | 33.892 [33.311–48.787] | 135.45 [132.8–150.9] | 34.096 [33.37–46.622] | 171 [168–196] |

Outer residual **microseconds** (same render): 7 [5–8]; 0 [0–100]; 7 [4–8]; 0 [0–0], in column order.

Coarse controls selected SVG for the single deeper subdivision. Its definitions
interval includes the preamble, glyph-key scan and unique outline extraction;
page/draw emission includes transforms, numeric formatting and vector appends.

| Nested SVG interval (ms) | Chrome native | Chrome Wasm | Firefox native | Firefox Wasm |
| --- | ---: | ---: | ---: | ---: |
| Validation/resources setup | 0.039 [0.033–0.095] | 0.1 [0–0.1] | 0.038 [0.035–0.086] | 0 [0–0] |
| Definitions/outlines | 0.302 [0.295–0.35] | 1 [0.9–1.1] | 0.307 [0.297–0.315] | 1 [1–2] |
| Pages/draws | 18.704 [18.429–21.486] | 86.85 [85–92.2] | 18.762 [18.467–20.899] | 108 [105–121] |
| Cleanup/output assignment | 0.005 [0.004–0.006] | 0 [0–0] | 0.007 [0.005–0.008] | 0 [0–0] |

Pages/draws account for median 55.3%/64.1%/55.1%/62.5% of each render’s whole
serialization slot, in column order. These are owner-interval shares, not isolated formatter costs. The medium source publication contains
21,766 glyph uses, 31 outline paths and 12 pages; its literal output is unchanged.

### Paired controls and endpoints

The frozen schedule uses two Chrome medium sessions per route and variant, with
reversed second-session order: parent/OFF have four trials per operation, ON ten.
Firefox has two parent/OFF and five ON trials per operation. Small Chrome controls
have two per variant/route. All primary cells run serially after builds, sanitizer
and acceptance jobs finish. Functional parity captures run separately and their
loaded timings are excluded. Exact marker insertion/Undo, current reader/authority
and first/end paragraph witnesses remain mandatory.

Parent / new OFF / new ON medium source medians (ms), using only matching trial
positions 0 and 1: n=4 per Chrome variant, n=2 per Firefox variant. All other ON
trials remain in the attribution table and raw data. The source endpoint remains
automation-to-observation, with P01’s polling and clock limitations.

| Browser / route | Serialization | Source acknowledgement | Source publication |
| --- | ---: | ---: | ---: |
| Chrome / native | 40.475 / 40.577 / 40.108 | 33 / 33 / 33 | 281 / 287 / 275 |
| Chrome / Wasm | 143.4 / 146.15 / 141.6 | 33 / 32 / 32 | 418 / 421 / 416 |
| Firefox / native | 40.841 / 40.873 / 40.266 | 22 / 22 / 21 | 298 / 300 / 308 |
| Firefox / Wasm | 175 / 178 / 186.5 | 36 / 35 / 34 | 496 / 499 / 512 |

ON endpoint medians [ranges] in milliseconds; source reveal remains a separate
explicit operation. Optimize changes no source/history. First Optimize is after
Writing, not cold startup; subsequent trials retain plans through real edits/Undo.

| Browser / route | Visual edit usable | First Optimize usable (n) | Repeat Optimize usable (n) | Writing after Optimize publication |
| --- | ---: | ---: | ---: | ---: |
| Chrome / native | 289 [278–310] | 763 [754–772] (2) | 341 [334–351] (8) | 252 [246–285] |
| Chrome / Wasm | 439 [428–501] | 897 [897–897] (2) | 473 [466–519] (8) | 379 [372–402] |
| Firefox / native | 345 [321–371] | 767 [767–767] (1) | 374 [365–382] (4) | 287 [275–292] |
| Firefox / Wasm | 561 [546–665] | 1084 [1084–1084] (1) | 615 [582–656] (4) | 486 [469–502] |

Cold navigation/Open/trust, small-document results, operation-specific stages,
queue drain and explicit reveal-to-caret remain separately identified in the raw
JSONL and summary. No cold/warm pooling, physical key-to-screen claim, or profiling
speedup is inferred.

The control table deliberately matches trial positions. Pooling all ten/five ON
trials against four/two controls would overweight warm runs and falsely suggest
an instrumentation speedup. Parent-to-OFF serialization medians differ by about
0.1/2.8/0.0/3.0 ms in column order. ON versus OFF is lower in three cells but
**8.5 ms higher in Firefox Wasm** (186.5 versus 178 ms; n=2). These small controls
with overlapping ranges do not establish zero overhead or a causal slowdown.
Attribution includes observation cost; no profiling-build speedup is claimed.
The dominant interval is separated sufficiently to select a bounded candidate,
but a future optimization must be measured with equal trial positions/counts.

Across all 136 ON operations, outer residuals are 4–8 us native and 0–100 us Wasm;
nested SVG residuals are 1–3 us native and zero at the observed Wasm resolution.
Clocks/branches inside intervals still contribute to their measured duration;
residual alone is not an overhead estimate. Wasm observations are quantized to
100 us in Chrome and 1 ms in Firefox here. All entered stages have valid clocks.
Small source serialization ON medians are 0.722 ms native and 2.55 ms Wasm (n=2);
source-publication medians are 56/31 ms, subject to the existing polling limits.
One-minute load observations span 1.89–3.69; all session health snapshots have zero
zombies. Frequency remains unlocked and these are local, single-machine results.

### Attribution correctness and validation

All **264 primary operations and six expected refusals** passed in 30 cells;
no primary sample failed or was replaced. Every operation keeps exact marker/Undo,
source, publication and usable-caret assertions. The refusal fixture is admitted
in Writing; explicit Optimize exhausts the existing edge limit without changing
source/history. Its ON observations correctly report failure before slot 9:
no stages entered, parent zero, request identity retained. They are not zero-cost
successful renders and are excluded from successful timing distributions.

The actual native worker passed **24 three-way frame comparisons** over small,
medium and refusal fixtures. Only existing response words 144–154 differ (ten
stage clocks and command time); every other byte, including the complete payload,
is literal-equal. This is not whole-frame equality. Separately, 48 captured browser
sections payloads form **16 literal-equal parent/OFF/ON comparisons** across both
routes, both sizes, source/visual edits, Optimize and subsequent Writing. Captures
happen after timing and their loaded-run timings are excluded from primary results.

The real owner tests retain the full allocation-failure sweep and atomic-output
assertions with observation enabled. An unavailable injected clock leaves output
identical and marks timing invalid. Actual worker tests establish OFF silence,
correct identities and a 256-record cap while subsequent edits/renders still work.
Collector negatives reject empty, duplicate, stale, wrong-clock/unit/purpose,
failed and reused/no-render observations. No application/inspection wire layout,
version, quota, allocation order, source/history or interaction rule changed.
The new fixed stack report is outside caller-accounted heap telemetry.

Fresh checks against this production implementation:

| Gate | Actual result / tested identity |
| --- | --- |
| Native GCC Debug / GCC Release / Clang Release | 88/88, 101/101, 101/101; clean `5e80d497` |
| Editor Release, LuaJIT / PUC Lua 5.1 | 127/127, 125/125; clean `03c39a23` |
| Editor Clang ASan/UBSan/leak, LuaJIT / PUC | 128/128 at `5e80d497`, 125/125 at `03c39a23` |
| Dependency-free library profiles | All existing `libraries` builds passed; `03c39a23`; build-only gate |
| Full isolated native-host application | 87/87 invocations, both browsers; `5e80d497` |
| Browser-owned application | Both browsers and 117/117 actual Wasm CTests; `03c39a23` |
| Changed C/interface/tooling checks | GCC compiled `-fanalyzer`, LLVM 22 clang-tidy, standalone GCC/Clang headers, C format, modules, protocol generation, independent wire, TypeScript, project format, measurement controls and syntax passed |

The two source identities differ only in measurement tests, which are not inputs
to the ordinary application gate. Final report/clock-comment changes do not change
compiled behavior; their documentation, formatting, header and whitespace checks
are separate. LuaJIT C is ASan-instrumented; generated assembly is not. Runtime
unwind and detection controls remain in the executed inventories. No selected
check is blocked. System-HarfBuzz, desktop IME, Save As/UI zoom, other platforms
and Actions remain unrun; historical incident qualifications are unchanged.

Preserved first failures are setup/implementation defects in this instrumentation:
clang-format split an EM_JS equality operator (changed to `Object.is`); the first
browser opt-in used a query URL rejected by the existing static launcher (changed
to a fragment); the new private header initially lacked two standalone includes.
Their corrected builds/checks passed. An initial syntax-only analyzer command was
insufficient and was replaced by actual `-c -fanalyzer` execution. A later protocol
check invocation named a nonexistent script; the existing
`tools/editor_protocol.py --check` passed. A closure clock comment also failed line
wrapping and passed after root clang-format. These failures remain separate from
the primary schedule; no product-readiness repair or performance improvement is claimed.

External evidence: `/home/david/projects/litryn-serialization-evidence/`.
`p01-recovery.json` verifies all 126 recovered P01 artifacts; the original evidence
and assets remain intact. `EXPERIMENT.md`, `COARSE_DECISION.md`, `schedule.json`,
`primary-results.json`, per-cell JSONL/logs, `summary.json`/`summarize.py`, and
`paired-source.json`/`summarize-pairs.py` retain the schedule, every attempt and
calculations. The coarse observations selected SVG rather than the provisional
HTML subdivision before primary sampling. `final-asset-input-verification.json`
and `paired-build-flags.json` identify actual matching files/configurations.
`final-wire/`, `final-wire-comparison.json`, `browser-parity-comparison.json`,
`production-checks.json`, `native-final/`, `browser-final/` and per-command logs
retain correctness and acceptance results. Owned-session logs are under
`/home/david/projects/ls-{cell}/`; the full native application run is under
`/home/david/projects/ls-application-final/`. Hashes accompany accessible artifacts,
not reconstructed logs.

### Repeat the observations

Use the existing owned session and matching Release assets as above; supply new
output paths. These use the real P01 journey and automatically select the opt-in:

```sh
node tests/editor_serialization.mjs NEW_WORKER PARENT_WORKER
node tests/editor_responsiveness_browser.mjs native APP WORKER INSPECTION \
  google-chrome varied-prose-100 5 /absolute/new/native.jsonl serialization
node tests/editor_responsiveness_browser.mjs wasm BROWSER_APP - - \
  firefox varied-prose-100 5 /absolute/new/wasm.jsonl serialization
```

`serialization-off` uses new assets without observation; `serialization-parent`
uses original assets. Match trial positions/counts for overhead comparisons.
Native opt-in is `LITRYN_SERIALIZATION_PROFILE=1` before worker start, with bounded
`LITRYN_SERIALIZATION` JSON on its stderr. Browser opt-in is
`#serialization-profile=1` on a **fresh** browser launch URL; the worker emits the
same bounded prefix to the page console. Neither is a document setting. Default
launches perform no sub-stage clock reads/logging. Schema 1 records request/render
identity, the sections flag, validity masks, six exclusive-duration slots, four
nested SVG slots and byte counts; no source, packet contents or capability URLs
are logged. On the publication path of that campaign five slots are entered (packet, SVG,
parts/relocation, HTML/sections and temporaries; entered mask 62): source is copied
once at composition and not re-entered, and SVG is observed as one interval, so the
nested SVG slots stay unentered. The tables above predate that path and keep their
original six-interval and nested-SVG definitions.
After 256 records per worker, recording stops without changing editing. Use a new
session for further measurement; never replace a failed/missing sample silently.

## Exact integer formatting

**Keep the bounded writer.** The implementation replaces only unsigned decimal
conversion in `src/text_svg.c::integer()` with a 20-byte automatic buffer and
unsigned division/remainder. There is still one append per digit sequence.
Signed handling (including INT64_MIN), floating-point formatting, attribute order,
allocation/growth order, limits, scheduling, caches and protocols are unchanged.

Measured 20 October 2026 against P02 `1951709d107940fe7419ae9db9da84a223e85067`.
Tests are introduced in `2a7702b`; the clean tested implementation is
`7eb94672c6b62aecb1992fd17191cbc48831142d`. The handoff commit `196e68c` adds only
the temporary task. Parent assets retain their actual native `5e80d497` and Wasm
`03c39a23` identities above; verified input differences are comment-only. Fresh
candidate assets are packaged at `7eb9467`: native worker SHA-256 prefix
`95ded783315f`, Wasm `e85b8c6c2d5c`. Matching actual files, compiler flags,
inspection assets, fonts and provider versions were verified, not relabeled.

Tools/machine/viewport remain those above: CMake 3.31.6, GCC 16.2.1, LLVM 22.1.8,
Emscripten 6.0.9, application Node 24.18.0, Chrome 155.0.8059.39 and Firefox 157.0.1.
The existing private display/bus/keyring session was used. Builds and all acceptance
work finished before timing. One-minute load observations were 0.74–4.19 on twelve
logical CPUs, with zero zombies at every boundary; frequency was not locked.

### Matched OFF endpoints

The schedule and practical keep criterion were frozen before timing. Medium Chrome
has ten trials per operation/build/route in two independent sessions, reversing
route/build order; Firefox has five. Small Chrome has two. Four separate Optimize
limit/refusal controls preserve source/history. The unchanged P02 journey retains
real source/visual gestures, exact marker/Undo and current reader/caret checks.
There are no dropped/replacement samples or random retries. **28 cells, 320 measured
operations and four expected refusals passed**, then all raw samples were checked
again with the actual endpoint/serialization validators.

Below, arrows are parent → candidate medians in milliseconds. Source typing stays
in Source; its usable-caret endpoint includes the later explicit source reveal.
Native engine serialization uses process CPU; Wasm uses elapsed time. Neither is
added to overlapping browser intervals.

| Browser / route (n) | Source ack | Serialization | Source publication | Source + reveal usable | Visual edit usable | Writing after Optimize publication |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Chrome/native (10) | 30.6 → 31.15 | 33.97 → 25.66 | 253.25 → 238.45 | 401.4 → 398.9 | 303.75 → 287.05 | 255.25 → 244.35 |
| Chrome/Wasm (10) | 30.1 → 30.4 | 138.65 → 89.2 | 377.4 → 328.9 | 529.5 → 484.85 | 437.2 → 392.45 | 381.15 → 330.9 |
| Firefox/native (5) | 11 → 32 | 33.95 → 25.91 | 279 → 270 | 485 → 478 | 350 → 330 | 281 → 269 |
| Firefox/Wasm (5) | 34 → 34 | 171 → 113 | 492 → 424 | 709 → 634 | 554 → 523 | 475 → 423 |

Paired candidate-minus-parent source differences, median [minimum–maximum] ms:

| Browser / route | Serialization | Publication | Source + reveal usable |
| --- | ---: | ---: | ---: |
| Chrome/native | -8.16 [-8.91–-7.63] | -11.45 [-24.1–4.6] | -4.1 [-58.1–6.7] |
| Chrome/Wasm | -49.7 [-53.3–-47.3] | -51.6 [-58.3–-35.5] | -49 [-58.9–4.7] |
| Firefox/native | -8.03 [-13.6–-7.68] | -7 [-28–64] | -2 [-41–70] |
| Firefox/Wasm | -58 [-64–-41] | -69 [-90–-41] | -69 [-96–-26] |

First and repeated Optimize remain separate; these are usable-publication medians,
not source-edit acknowledgement or process-cold startup:

| Browser / route | First Optimize (n) | Repeated Optimize (n) |
| --- | ---: | ---: |
| Chrome/native | 747.75 → 724.25 (2) | 343.6 → 331.25 (8) |
| Chrome/Wasm | 936 → 893.3 (2) | 472.45 → 436.25 (8) |
| Firefox/native | 745 → 769 (1) | 368.5 → 363.5 (4) |
| Firefox/Wasm | 1127 → 1069 (1) | 582 → 532.5 (4) |

No tested median endpoint regression exceeded the declared max(25 ms, 10%) medium
criterion, or 25 ms small-control criterion. This is not a tail guarantee. The
single Firefox/native first Optimize was 24 ms slower. Firefox/native source sample
2 published 64 ms later: native serialization improved 33.952 → 25.912 ms and render
round-trip 87 → 84 ms, while adoption readiness rose 174 → 238 ms, chiefly paint-key
work 49 → 107 ms. The delay is located in unchanged browser adoption; no GC/browser
root cause is established. It remains in the ranges and was not retried. Native
source usability gains are small relative to polling/reveal variability. Wasm's
source publication median improved 48.5/68 ms in Chrome/Firefox; this is local
one-machine evidence, not a claim that Writing is generally fast.

### Separate ON attribution and correctness

Chrome ON diagnostics have two medium trials per operation/build/route and one
small control; both builds have equal counts/positions. Source SVG page/draw
medians were **19.943 → 11.718 ms native CPU** and **87.7 → 42.95 ms Wasm elapsed**
(41% and 51% reductions). Both matched samples improve, as do visual and mixed
Writing samples, satisfying the frozen >=10% and >=2 ms target criterion.
OFF serialization improves in both Chrome sessions and Firefox confirmation.
ON observations do not establish OFF endpoint gains or zero observer overhead;
ON parity requests occur outside timed intervals. No unequal ON/OFF pooling is used.
Every matched non-time work counter, output size, caller-accounted live/peak
allocation and inspection capacity is unchanged. Process/browser heap memory is
not measured or added to these scopes. Complete ranges and individual paired
values, including small/cold/Optimize observations, remain in the raw evidence.

`litryn.svg_integer` compiles the real file-local writer without a production test
API. It compares an independent snprintf oracle and explicit strings across zero,
decimal/binary boundaries, UINT32_MAX, values above 2^53, UINT64_MAX, 4,096 varied
values, and signed -1/MIN/MAX. Canaries, lengths, sticky errors, output/storage
limits, vector growth and allocation failure are checked. External missing-zero
and wrong-digit mutations fail the exact-byte assertion. Existing floating-point
and full-render allocation-failure tests are unchanged.

48 raw frame triples (parent/OFF/ON; sections and full HTML) agree except app6's
independently specified timing words 144–154; every payload byte is literal.
Sixteen browser artifact pairs agree literally on native/Wasm small/medium source,
visual, Optimize and mixed Writing. Standalone CLI full HTML is also byte-identical
with identical identity input: a private test-only bwrap mount supplies the same
8-byte UINT64_MAX value to `/dev/urandom`. No host entropy/security setting or
production binary is changed. The refusal case preserves its destination exactly.
Ordinary CLI execution is independently covered by application acceptance.

### Acceptance and reproduction

Fresh checks at `7eb9467`: native GCC Debug **88/88**, GCC Release **101/101**,
Clang Release **101/101** and headers; C-only library boundaries; native editor
with inspection **140/140**, native PUC **126/126**; Clang ASan/UBSan/leak editor
LuaJIT **129/129**, PUC **126/126**; actual Wasm **118/118**; full native-host
application **87/87** and browser-owned Chrome/Firefox. Strict compiled GCC
-fanalyzer, LLVM 22 clang-tidy, C format, modules/provider audit, TypeScript/project
format, protocol generation/independent wire, measurement controls and docs pass.
LuaJIT generated assembly retains its existing uninstrumented qualification.

First setup failures are retained separately: the new test initially omitted byte
vector size/alignment; a full-HTML comparison initially applied a sections-only
observer assertion; an uncontrolled CLI comparison used different random identities,
then a dependent raw comparison lacked its unfinished captures. Corrected test
setup and identical-input comparisons pass; no production behavior repair, weakened
assertion or discarded performance sample was needed. Manual desktop IME, OS Save
As, browser UI zoom, system-provider/other-platform and hosted lanes remain unrun.

External evidence: `/home/david/projects/litryn-svg-integer-evidence/`.
`EXPERIMENT.md`, `schedule.json`, `measurement-inputs.json`, per-cell JSONL/logs,
`summary.json`, `decision.json`, `endpoint-outlier.json`, `verified-assets.json`,
`writer-build-flags.json`, `wire-parity.json`, `browser-parity.json`, `validation.json`
and first-attempt logs retain actual inputs/results. Existing P01/P02 evidence is
untouched. The CLI comparison scripts/captures and raw native/Wasm acceptance logs
remain external; this document is not a substitute for them.

Reproduce using [VALIDATION](VALIDATION.md)'s native, libraries, editor/runtime,
sanitizer and isolated browser routes. The measured assets are native
`/home/david/projects/li-application/build/{editor-app,editor-native,inspection}`
and browser-owned `/home/david/projects/li-browser/{browser-app,browser-engine,inspection}`.
The existing measurement command above takes `serialization-off` for endpoints,
`serialization` for ON diagnostics; the external `measure.py` records exact owned
session commands and trial order. No performance acceptance threshold enters CI.

The subsequent [publication installation attribution](#publication-installation-attribution)
separates the remaining browser work. No floating-point, cache or scheduling change
is part of this integer trial.

## Publication installation attribution

The measured preparation owner is `litrynVisualPaint()` in
`cli/native_presentation_reuse.js`: exact tuple validation, resource resolution
and visual-key construction. Its medium source-edit aggregate is about **30 ms
in Chrome and 45–46 ms in Firefox**, across both execution routes. This is a
function-level observation, not proof of which expression, allocation or browser
runtime mechanism dominates inside it. No optimization is implemented here.

### Inputs and observation boundaries

Measured 20 October 2026 at test commit
`174d568cc169435a6f68bc99c0402a5c91eb1b69`, clean. App production is
`da4d346027fcd2152282291e412da4f775f9120d`; subsequent commits only strengthen
collector/refusal tests. The tested P03 C implementation remains
`7eb94672c6b62aecb1992fd17191cbc48831142d`. Comparison verifies unchanged C,
C tests, embedded preview, providers, configuration and inspection inputs.
Original P03 evidence, including its Firefox/native outlier, remains under its
original identities; it is not a freshly paired before measurement for this task.

New app bundles are `/home/david/projects/la-assets/{native,wasm}`. Their manifests
record `da4d346`, with the actual reused worker hashes `95ded783315f…` (native)
and `e85b8c6c2d5c…` (Wasm). Native worker/inspection remain under
`/home/david/projects/li-application/build/{editor-native,inspection}`; browser
worker/inspection under `/home/david/projects/li-browser/{browser-engine,inspection}`.
Every manifest file and binding was verified; old binaries were not relabeled.
Tool/runtime versions remain CMake 3.31.6, GCC 16.2.1, LLVM 22.1.8,
Emscripten 6.0.9, application Node 24.18.0, Chrome 155.0.8059.39 and Firefox 157.0.1.

Ordinary use allocates no observation array. Explicit test opt-in records at most
64 scalar installation attempts, with document/revision/publication/generation,
queue entry and transfer/stage/commit/adoption/selection completion boundaries.
Queued cancellation, stale staging and failure have their own outcomes; unentered
work has no fabricated stage duration. The collector wraps existing synchronous
paint/parse functions and existing marks, aggregates page calls, and preserves
arguments, receiver, return/Promise identity and thrown objects. Overflow stops
observation without refusing product work; the validator rejects incomplete data.
There are no extra marks in the existing 16-mark diagnostic selection, retained
payloads/URLs/readers/DOM nodes, new awaits, scheduling decisions or cache changes.

| Observation | Meaning and overlap |
| --- | --- |
| Queue | Top-window start before joining `installationTask` to actual entry; not execution. |
| Transfer / verification / UTF-8 | Existing `loadPublication` boundaries: complete stream acquisition, awaited digest, section decoding. Transfer includes local response delivery; Wasm bytes are not WAN traffic. |
| Sections → keys | Snapshot JSON, packet attachment, per-page visual keys, resource binding and complete equality; child-call aggregates subdivide this interval. |
| Keys → HTML | Prefix/suffix matching, markup assembly, DOMParser and detached root/script construction. |
| HTML → preview ready | Snapshot validation, fresh reader creation, packet decoding/import, page associations and preview/input preparation. |
| Preview ready → committed mark | Remaining staging preparation, return to parent and synchronous commit; overlaps the parent's commit measurement. |
| Parent commit / restore / continuation | Commit is isolated. Restore includes zoom/scroll and `adopted`; the following interval includes second zoom, Optimize selection restoration, status and visual continuation. Neither is a pure paint timer. |

All durations are computed within their own Window. Frame marks keep their own
origin; no top/frame/Worker/Node timestamp subtraction occurs. Nested intervals
are not added. Unclassified residuals are calculated per sample before summarizing.
Native CPU and Wasm elapsed engine slots retain their existing different meanings.
Usable-caret and current-authority checks still establish separate endpoints;
DOM readiness is not physical screen presentation.

### Frozen paired control

Twenty sequential cells produced **200 operations and four expected refusals**:
Chrome medium source/visual ten trials per route/mode across two sessions with
reversed route/mode order; Firefox five confirmations per route/mode. Each medium
cell has two separate Optimize→Writing pairs. Small Chrome has two trials per
operation/route/mode. OFF/ON counts and positions match. Existing fixtures,
1440×1000/DPR 1, fonts, explicit trust, source navigation/reveal, marker/exact Undo,
first/end controls and sections/selected-plan/paint defaults are unchanged.
No burst matrix, forced GC or retry campaign was added. First source-use samples
remain included; first Optimize and repeat are separate. Cold navigation/Open
observations precede enabling the collector and are retained in `cold.json`, not
pooled with edits or interpreted as observer overhead.

All builds/validation finished before timing. Existing owned display/D-Bus/IBus/
encrypted-keyring sessions isolated Firefox from desktop services. Host one-minute
load ranged 2.38–3.94 on 12 logical CPUs; boundary snapshots had zero zombies.
CPU frequency was not locked. Smallest positive mark differences were about
0.1 ms in Chrome and 1 ms in Firefox; zero is below resolution, not free work.
The unchanged 25-ms poll interval adds automation cost: median round trips were
1.4/1.8 ms in Chrome/Firefox, with maxima up to 460 ms during blocked main-thread
work, including Optimize. No precise tail or physical-input-latency claim follows.

Medium source preparation, ON **median [min–max] ms**, n=10 Chrome / 5 Firefox.
Child rows must not be added to their enclosing interval:

| Owner/boundary | Chrome/native | Chrome/Wasm | Firefox/native | Firefox/Wasm |
| --- | ---: | ---: | ---: | ---: |
| Queue | 0.7 [0.5–0.9] | 0.7 [0.5–0.8] | 1 [0–1] | 1 [0–2] |
| Transfer | 46.8 [44.5–56.6] | 51.2 [49–53.7] | 48 [45–51] | 64 [62–80] |
| Digest verification | 7.7 [7.5–8.9] | 7.6 [7.2–9] | 11 [10–14] | 11 [10–12] |
| UTF-8 decode | 8.3 [7.7–9.6] | 8 [7.6–9.9] | 5 [5–6] | 5 [5–6] |
| Combined keys interval | 36.4 [35.4–56.4] | 37 [34.8–50] | 56 [53–78] | 57 [44–68] |
| ↳ Snapshot JSON | 2.3 [2.2–3.2] | 2.3 [2.2–3] | 4 [2–5] | 4 [2–5] |
| ↳ Visual-key construction | 29.9 [29.1–40.4] | 30.6 [27.3–37] | 46 [43–61] | 45 [37–51] |
| ↳ Resource bindings | 2.2 [2.1–4.1] | 2.2 [2–2.8] | 1 [1–3] | 2 [0–3] |
| ↳ Complete visual equality | 2.1 [1.6–9] | 2 [1.7–6.9] | 6 [4–12] | 7 [3–9] |
| Combined assembly/DOM interval | 6.2 [5.7–9.3] | 6.1 [5.8–8.1] | 7 [5–10] | 5 [5–8] |
| ↳ Paint ends | 1.3 [1.1–2.7] | 1.3 [1.2–3.2] | 2 [1–5] | 1 [1–2] |
| ↳ DOMParser | 3.2 [2.9–4.7] | 3.1 [2.9–4.5] | 3 [3–4] | 3 [2–4] |
| Fresh reader initialization | 0.1 [0–0.2] | 0.1 [0–0.2] | 0 [0–0] | 0 [0–1] |
| Packet decode/preflight | 9.2 [9–26.3] | 9.2 [9–26.4] | 23 [21–24] | 21 [21–24] |
| Packet allocation/copy/import/free | 24.5 [24.2–27.4] | 24.4 [23.8–26.9] | 25 [23–28] | 25 [24–36] |
| Synchronous commit | 1.4 [1.2–1.8] | 1.4 [1.3–1.8] | 0 [0–1] | 0 [0–0] |

Snapshot/key residuals are 0–0.3 ms Chrome and 0–1 ms Firefox. Assembly residuals
are 1.1–1.5 ms Chrome and 1–2 ms Firefox, including unisolated string/root/script
assembly and measurement overhead. These are not GC/layout attributions. Fresh
reader initialization is small because immutable compiled code is already cached;
each publication still constructs its own instance and imports the complete packet.
The enclosing reader/preview interval is roughly 34–35 ms Chrome / 47–50 ms Firefox.
Source post-commit restore and continuation medians are at most 1 ms; their zero
Firefox observations are resolution-qualified. All operation-level intervals and
unclassified top-window gaps are retained in `summary.json`.

Visual editing independently confirms visual-key construction medians of
30.4/30.1 ms Chrome native/Wasm and 41/43 ms Firefox. Thus the source result is
not an artifact of measuring only one input route.

OFF→ON endpoint medians and **paired ON−OFF median [range] ms** below. These
are observation controls, not speed improvements or differences of medians:

| Browser/route (n per mode) | Source publication OFF→ON | Paired source publication Δ | Visual usable OFF→ON | Paired visual usable Δ |
| --- | ---: | ---: | ---: | ---: |
| Chrome/native (10) | 243.9→240.8 | -2 [-22.6–9.2] | 291.1→295.6 | -2.8 [-29.9–44.9] |
| Chrome/Wasm (10) | 337.7→338 | 0.8 [-2.8–8.9] | 395.8→413.8 | 2.4 [-9.8–97.5] |
| Firefox/native (5) | 267→282 | 12 [4–35] | 323→322 | -1 [-10–24] |
| Firefox/Wasm (5) | 440→427 | 5 [-13–26] | 528→510 | -7 [-51–168] |

Source-ack medians stay around 31/31/33/34–35 ms for those four routes. Source
publication is followed by an explicit reveal, not automatic native selection.
Paired total source-to-revealed-caret deltas have medians +5.3/+6/+16/−4 ms,
with broad ranges retained in `summary.json`; they are not isolated observer cost.
All declared median overhead screens (max of 25 ms and 10% of OFF) passed,
including medium, small and Optimize/mixed controls. This does not prove zero
observer overhead: Firefox/native source publication was +12 ms paired, and
Chrome/Wasm repeat Optimize usable was +33.7 ms (n=2).

| Browser/route | First Optimize usable OFF→ON (n) | Repeat Optimize usable OFF→ON (n) | Writing-after-Optimize source publication OFF→ON (n) |
| --- | ---: | ---: | ---: |
| Chrome/native | 758.9→722.7 (2) | 337.2→326.4 (2) | 243.5→245.5 (4) |
| Chrome/Wasm | 873.8→873.1 (2) | 423.2→456.9 (2) | 341.1→332.7 (4) |
| Firefox/native | 789→800 (1) | 359→327 (1) | 273→282 (2) |
| Firefox/Wasm | 1119→1094 (1) | 572→547 (1) | 428→457 (2) |

Small-document paired source-publication medians were +2.7 ms on both routes;
visual usability +1.4 ms native / −1 ms Wasm (n=2). Full ranges for every cell,
first/repeat Optimize and cold observations remain external, without pooling.
A Firefox/Wasm visual ON sample published at 678 ms versus its paired OFF 510 ms.
Transfer/read waiting was 232 versus 81 ms; queue wait was 1 ms and visual-key
construction 43 ms in the ON sample. This localizes the outlier without proving
GC, network or browser causality. It was retained, not retried. The old P03
Firefox/native outlier and historical readiness incidents remain qualified.

### Correctness, evidence and next change

All 32 paired sections artifacts agree literally. Matching expected source,
receipt, history, native live/peak/work counters and inspection storage also agree.
Current native source accounting, inspection heap capacity and key storage are
different scopes: the measured medium inspection heap remains 32,899,072 bytes.
Key/process/JavaScript heap sizes were not measured; bounded records add some JS
storage. No total-memory or allocation-free-observer claim is made.

Fresh native GCC Debug **88/88**, GCC Release **101/101**, Clang Release **101/101**
and header checks passed. Fresh OFF native-host full Chrome/Firefox acceptance
passed **88 invocations**, including ordinary publication/history/retirement,
full-paint comparisons, readiness and protocol/sections tests. Browser-owned
Chrome/Firefox, ON delayed-transfer/cancelled/failed-import/Retry controls, actual
owner/collector negative tests, TypeScript/format, module/protocol/docs/syntax and
validation-tool checks pass. Revalidation accepted all 200 samples, 100 instrumented
associations and four refusals; invalid/missing/duplicate/late/truncated records
refuse measurement. Refused Optimize never entered installation.

Native/application acceptance began at `da4d346`; later commits changed only
observer-test safeguards, which were rerun at `174d568`. Unchanged native/provider,
allocator/sanitizer and Wasm CTest evidence is verified from P03, not called fresh:
LuaJIT sanitizer 129/129, PUC sanitizer 126/126, PUC Release 126/126,
Wasm 118/118 and C-only boundaries. The changed browser bundles and real routes
were exercised freshly. No selected gate is blocked. A pre-commit test-fixture
brace typo caused an initial syntax failure; corrected owning runs pass. The
small pilot ran under validation load and is excluded. No performance/acceptance
failure was replaced by a retry. Desktop IME, manual Save As/browser UI zoom,
system-provider/other-platform and hosted lanes remain unrun; LuaJIT assembly
retains its existing sanitizer qualification.

Raw evidence: `/home/david/projects/litryn-adoption-evidence/`. `recovered.json`
and `recovered-marks.json` identify accessible P03 inputs; `EXPERIMENT.md`,
`schedule.json`, `measurement-inputs.json`, `measure-results.json`, per-cell JSONL/
logs, `summary.json`, `pairs.json`, `parity.json`, `outlier.json`, `clock-poll.json`
and `bound-assets.json` retain actual values and identities. `application.json`,
`native.json`, browser/readiness results and `unchanged-native-evidence.json`
separate fresh execution from input-verified reuse. Actual commands use the
existing `validate.py native`, `editor_acceptance.mjs --suite=full --browser=both`,
`editor_local_browser.mjs` and private Session. The existing responsiveness runner
accepts `adoption-off` or `adoption`; exact positional arguments and session setup
are recorded in `measure-results.json` and external `measure.py`/`owned-run.py`.
Every observation mode is opt-in; ordinary acceptance stays OFF.

The function-level result motivated the [exact tuple-decoder trial below](#exact-tuple-decoder-trial).
That trial was rejected. These attribution measurements retain their original
identities; they do not isolate the cost of tuple splitting from the other work
inside `litrynVisualPaint`.

The observation/measurement commits can be forward-reverted, newest first, without
reverting P03's independent integer writer; update this report's disposition when
removing the observer. No merge, deployment or branch deletion is part of this work.

## Exact tuple decoder trial

**Rejected; the production split/regexp decoder is retained.** Trial
`67e5b0d2c33561a7279d42116d16d7acda485f64` replaced only tuple splitting/validation
inside `litrynVisualPaint` with a bounded, monotonically advancing scan and exact
field slices. Parent `584ebba0c53408d0c652786144fb0d630e420bee` is the P04 tree plus
the task handoff. Forward-revert `f1e6ff70771cb1a1cc2488d1b9b547c483d9fb0c` restores
the production file exactly and retains the independent regression tests. P03's
integer writer and P04's opt-in observations remain unchanged. No optimization,
cache, scheduler, protocol or reader-lifetime change is retained from this trial.

### Matched result and decision

The externally frozen criterion required a paired medium-document owner gain of
at least 3 ms and 10% on both Chrome routes, repeated across reversed-order
sessions and supported by Firefox. An endpoint regression above max(25 ms, 10%
of parent) required explanation. This was a practical decision rule, not a
statistical significance or tail-latency claim.

Forty sequential cells completed: **352 operations, 152 ON associations and eight
expected Optimize refusals**. OFF Chrome had ten source/visual trials per build
and route over two reversed sessions; Firefox had five. ON attribution used six
Chrome and three Firefox trials per build/route. Small Chrome controls used two.
Each non-refusal cell retained first/repeat Optimize → Writing, real middle-source/
visual gestures, explicit source reveal, marker input, exact Undo and current
reader/caret checks. Cold navigation/Open, first/repeat Optimize and warm Writing
remain separate. No builds or other task validation ran during timing; private
sessions retained encrypted keyrings, real Firefox input and unchanged limits.
Observed one-minute load was 2.45–4.47, with zero sampled zombies.

VisualPaint aggregate medians in ms, parent → trial; Δ is the **median of paired
trial-minus-parent differences**, not the difference between the displayed medians:

| Browser / route (ON n) | Source owner | Paired Δ [range] | Visual owner | Paired Δ [range] |
| --- | ---: | ---: | ---: | ---: |
| Chrome / native (6) | 30.2 → 31.5 | +1.2 [-1.4, +5.1] | 32.2 → 30.9 | -1.3 [-3.5, +5.9] |
| Chrome / Wasm (6) | 30.4 → 32.0 | +1.7 [-1.5, +5.2] | 30.0 → 30.8 | -0.3 [-2.7, +2.4] |
| Firefox / native (3) | 49 → 45 | -6 [-16, +9] | 39 → 37 | -2 [-8, +6] |
| Firefox / Wasm (3) | 48 → 42 | -6 [-9, 0] | 38 → 36 | -4 [-9, -1] |

Chrome source owner deltas were positive in **both** sessions on each route:
+1.7/+0.9 ms native and +4.7/+1.5 ms Wasm. Neither Chrome visual comparison met
the useful-gain threshold; Wasm changed direction across sessions. Firefox's
smaller-sample improvements do not justify retaining the added production logic.
Surrounding source key-stage paired medians were +2.7/+1.7 ms Chrome native/Wasm
and -7/-2 ms Firefox. These enclosing intervals are not added to nested owner time.

| Browser / route (OFF n) | Source publication parent → trial | Paired Δ [range] | Visual usable caret parent → trial | Paired Δ [range] |
| --- | ---: | ---: | ---: | ---: |
| Chrome / native (10) | 247.1 → 237.9 | -7.8 [-19.5, +9.7] | 284.6 → 282.1 | -0.3 [-83.0, +37.1] |
| Chrome / Wasm (10) | 330.7 → 336.4 | +2.8 [-8.1, +9.0] | 388.3 → 399.0 | +5.8 [-66.7, +63.3] |
| Firefox / native (5) | 274 → 270 | -4 [-13, +1] | 329 → 339 | -10 [-48, +22] |
| Firefox / Wasm (5) | 458 → 424 | -9 [-75, 0] | 507 → 509 | +2 [-17, +21] |

OFF source acknowledgement medians were 30.8→31.5, 31.3→30.4, 10→10 and 34→34 ms
in that order. Source publication is followed by explicit reveal; its separate
paired reveal deltas were +0.2/+5.1/-7/-3 ms. These are not automatic-caret or
physical-screen endpoints. Engine slot timings remain separately recorded as
native process CPU versus Wasm monotonic elapsed time; no engine speedup is claimed.

Small-source publication paired deltas were -0.1/-11.6 ms native/Wasm; visual
usable deltas were -1.7/+0.3 ms (n=2). First/repeat Optimize remain distinct:
Chrome/native usable medians 792.8→746.1 / 329.4→356.3 ms, Chrome/Wasm
866.3→894.6 / 428.9→464.6 ms (n=2 each); Firefox/native 730→733 / 332→332,
Firefox/Wasm 1039→1047 / 513→528 (n=1 each). Mixed-Writing source-publication
paired medians were -3.9/+0.4/-12.5/+4 ms. All predeclared endpoint screens passed,
but that does not establish a useful decoder gain. The repeat-Optimize increases
and all outliers remain in the evidence.

For example, Firefox/Wasm OFF source sample 3 had parent publication 499 ms versus
trial 424 ms, with transfer/read waiting 141 versus 63 ms. This localizes that
variation without proving a browser, GC or network cause. Chrome/Wasm visual
paired deltas ranged -66.7 to +63.3 ms; no retry removed either extreme. Clock
resolution and polling are retained in `clock-polls.json`. ON/OFF comparisons are
descriptive only with the declared unequal counts; neither this trial nor P04
establishes zero observer overhead. No cross-realm timestamp subtraction is used.

### Correctness and accepted tree

The retained paint suite adds **1,085** independent old-predicate/key cases with
explicit expected keys. It covers every numeric field, canonical signs/zero,
19/20/21 digits, exact integers around 2^53, signed extrema, UINT64_MAX and above,
spacing/Unicode/terminators/NUL, malformed markup and bounded long invalid input.
The original JavaScript non-multiline end anchor rejects final line terminators.
Diagnostic-only fields are validated too. A wrong omitted-key-field mutation and
a 21-digit-admission mutation both failed the real owning test; neither was shipped.
Original resource, outline, transform, viewport, order and prefix/suffix controls
remain. The restored implementation passes the same independent corpus.

All **64** matched sections captures have literal-equal body, snapshot and packet
bytes, identical keys/code-unit counts, current tuples, outlines and resource facts.
The trial's full HTML differs only by the exact helper substitution: **+837 bytes**.
The sections complete-equivalent length and bound worker/app digests consequently
change; whole trial HTML/sections byte equality is not claimed. Independent actual
full-publication checks cover small, medium and refusal fixtures; reconstruction
also checks every captured source/visual/Optimize/mixed artifact. Native work and
caller live/peak counters and inspection storage agree across matched samples.
JS/process memory is unmeasured; no memory-saving claim follows from this trial.

Fresh trial and fresh restored acceptance each passed the complete native-host
Chrome/Firefox suite (**88 invocations**), browser-owned Chrome/Firefox and ON
delayed/cancelled/failed-import/Retry controls. Final source/tests are `f1e6ff7`;
its production/build inputs exactly match the freshly built parent assets under
`/home/david/projects/lt-parent/{editor-app,browser-app}`, whose manifests retain
source `584ebba`. Trial assets remain under `lt-candidate` at `67e5b0d`; they are
not the accepted launch assets. CMake 3.31.6, GCC 16.2.1, Emscripten 6.0.9,
pinned providers/fonts and app Node 24.18.0 match across the pair.

The fresh native pre-review gate passed GCC Debug 88/88, GCC Release 101/101,
Clang Release 101/101 and headers. That profile's C/build/test inputs are identical
before/after the JS restoration. TypeScript/format, owning paint/sections/observer,
independent protocol, module/provider, syntax, validation-tool and docs checks pass.
All 352 samples and 152 associations revalidate against the real owner predicates.
Input-verified earlier evidence at `7eb9467` is explicitly reused for LuaJIT
sanitizer 129/129, PUC sanitizer 126/126, PUC Release 126/126, Wasm CTest 118/118
and C-only boundaries; these are not fresh runs of the changed helper. No selected
gate is blocked. Desktop IME, manual Save As/UI zoom, system-provider/other-platform
and hosted lanes remain unrun; LuaJIT assembly retains its sanitizer qualification.

Setup-only failures involved a cross-realm test assertion and an incorrectly
encoded external comparison request, corrected before timing. Their raw failure
logs are retained. Inline inventory errors and unavailable/overwritten ancillary
metadata are qualified in `setup-failures.md`; missing records are not reconstructed.
No product acceptance gate or primary measurement cell failed or was retried.

Raw evidence is `/home/david/projects/litryn-tuple-evidence/`: `EXPERIMENT.md` and
`schedule.json` precede timing; per-cell JSONL/logs and `measure-results.json` retain
all attempts. `summary.json`, `pairs.json`, `parity.json`, `outliers.json`,
`cold.json`, `clock-polls.json`, `observer-screen.json` and `decision.json` preserve
counts, ranges and qualifications. `asset-identities.json` records rebuilt parent/
trial worker, inspector and app hashes. `recovered.json` verifies 320 accessible P04
artifacts; `reuse.json` and `restored-inputs.json` distinguish old C evidence and
restored-input applicability from fresh application execution. Previous P01–P04
results retain their original identities and incident qualifications.

No further optimization was attempted. The publication-cost assessment
compares local tuning with complete-publication copy removal and changed-unit
publication; its first slice was later trialled and rejected. This trial
does not isolate which remaining key expression is costly.
The rejected decoder is already forward-reverted: do not revert `f1e6ff7`
alone, which would reinstate it. Removing the retained oracle requires only a
scoped test/report change, not reverting P03 or P04.

## Inspection packet materialization

**Rejected; production restored.** Trial `e34577485bce9005937c664f47b6be4992c6c8fd`
on `2ce8bb328aed2ffaafdee68b71a020c6fa34955e` decoded the fully preflighted stream
into fresh reader input. It eliminated the decoded JS backing array and heap copy,
but made reader preparation slower. Test extension `48d2c55` added real producer
bytes and cancellation during reader creation; `f3ac49f` restored the original
production helper and retained current-path ownership/byte witnesses. P03's integer
writer, P04 observations and P05's restored paint helper are unchanged.

Measured 21 October 2026. The frozen 64-cell schedule completed 576 samples (288 ON), plus 16 expected
Optimize refusals. Both browsers/routes ran five medium source and visual trials
per build/mode in each of two reversed sessions; small controls used two and
refusal controls one. First/repeated Optimize and mixed Writing stayed separate.
Tools, fonts, viewport/DPR and effective settings match the configuration above.
No concurrent build ran during timing. One-minute host load ranged 0.52–8.00;
post-cell observations had zero zombies. These are local observations, not tail
or cross-platform guarantees.

ON reader preparation uses the common same-realm `geometry-wasm` → `geometry-owner`
interval. The trial moved allocation into `geometry-bytes`; that old subinterval
cannot isolate the same import work across builds. Values below are milliseconds;
positive paired deltas mean regression. Each operation has ten pairs.

| Browser / route | Source median parent → trial | Source paired delta | Visual median parent → trial | Visual paired delta |
| --- | ---: | ---: | ---: | ---: |
| Chrome native | 33.45 → 44.50 | +10.20 | 33.10 → 43.30 | +10.20 |
| Chrome Wasm | 33.05 → 43.25 | +9.85 | 33.15 → 43.35 | +10.45 |
| Firefox native | 48.00 → 65.50 | +17.50 | 48.00 → 65.50 | +18.00 |
| Firefox Wasm | 45.50 → 65.50 | +18.50 | 48.50 → 65.50 | +17.00 |

All eight reader comparisons regressed in both sessions. Chrome paired ranges
were −0.30…+12.60 ms; Firefox +4…+29 ms. This fails the required gain of
max(3 ms, 10%) on both Chrome routes and Firefox confirmation.

OFF paired deltas keep acknowledgement, publication, explicit source-caret reveal
and visual usable caret distinct. Source usable completion includes a separate
explicit reveal; it is not automatically acquired by source acknowledgement.

| Browser / route | Source ack | Source publication | Explicit reveal duration | Visual usable caret |
| --- | ---: | ---: | ---: | ---: |
| Chrome native | −0.60 | +6.40 | +1.95 | +4.95 |
| Chrome Wasm | −0.10 | −0.50 | −4.15 | −17.65 |
| Firefox native | −0.50 | +18.50 | −2.00 | +22.00 |
| Firefox Wasm | +1.00 | +16.00 | −1.50 | +20.50 |

Chrome Wasm's apparent visual gain reverses by session: −52.20 then +5.80 ms.
Neither route satisfies the required consistent ≥5 ms endpoint gain. Additional
ON control regressions include Firefox/native mixed-Writing usable completion
(+75 ms paired median, range +6…+193) and small Chrome/native mixed Writing
(+37.45 ms); small Chrome/Wasm first Optimize adds 29.70 ms. These exceed the
predeclared screens. Their full ranges and cold/Optimize/control records remain;
no causal GC explanation or outlier exclusion is claimed.

Independent checks passed for dirty destinations, zero/literal/max-size inputs,
complete preflight before allocation, offsets/bounds/overlap, growth/detachment,
allocation/write/import failures, identity/ABI refusal and retirement. Omitting
zero writes, using a stale heap view, or omitting free each failed its owning
negative control. After rejection, trial-only destination tests were removed;
real geometry growth, cleanup, association and pending-creation retirement tests
remain. Real inspection/edit/root/profile/hyphenation/composition/quality/optimized
Wasm queries passed, including independent native answers and terminal retirement.

Across 96 captured pairs, body/SVG, snapshot and packed packet were literally
equal; the independent decoder matched native producer bytes. Three controlled
full-publication fixtures differed only by the exact embedded helper (+1,094
bytes, also correctly counted in complete-equivalent size). Digests change; this
is not whole-wire equality. Paired caller live/peak, inspection heap, packet sizes
and deterministic usage counters matched. The trial removed 6,286,096 JS decoded
bytes/full-copy bytes for medium Writing and 62,912 for small prose; it still wrote
4,536,574 medium zero-run bytes. JS/process-memory savings were not measured.

Evidence is `/home/david/projects/litryn-packet-materialization-evidence/`:
`schedule.json`, original and `scheduled-*.jsonl`/binary captures, `assets.json`,
`configuration-comparison.json`, `pairs.json`, `decision.json`, parity/mutation
logs and final acceptance records. Parent assets remain packaged as `584ebba` in
`lt-parent`; trial native assets record `2ce8bb3` dirty with exactly the trial
helper, and browser packaging records `e345774`, under `lm-candidate`. Do not use
the rejected assets as the accepted editor. The existing responsiveness command
and `adoption-off`/`adoption` modes are unchanged; the exact finite commands and
session resets are in `measure.py` and `schedule.json` outside the tree.

An initial Chrome launch failed before sampling because an external output path
exceeded the Unix socket limit; shorter session paths corrected it. Three completed
cells then had separate private FUSE teardown failures. Their samples were retained
without rerunning; external cleanup now verifies only mounts beneath its owned
scratch directory. Two query-command setup errors (an unknown fixture flag and
an omitted navigation executable) remain alongside successful registered-command
runs. These are not product failures or fabricated clean first attempts.

Final restored production/tests `f3ac49f24333b4d8aa675830a6827d2bd68b49cb` passed
all 88 ordinary native-host invocations, browser-owned Chrome/Firefox, and both
ON delayed/cancelled/failed-import/same-revision Retry runs. These fresh executions
used the verified original `lt-parent` assets. The full command is
`node tests/editor_acceptance.mjs --worker=/home/david/projects/lt-parent/editor-native/litryn_editor_worker --suite=full --browser=both`,
inside the owned Session with `LITRYN_EDITOR_ASSETS=/home/david/projects/lt-parent/editor-app`
and `LITRYN_INSPECTION_ASSETS=/home/david/projects/lt-parent/inspection`.
`final-acceptance.py` records the browser-owned and ON commands. TypeScript,
formatting, generated protocol, independent wire and owner checks passed within
that gate; modules/providers, documentation, syntax and 47 validation-tool tests
also passed. The full ordinary trial gate was not needed after performance
rejection; this fresh final gate qualifies the restored implementation.

Native GCC Debug/Release and Clang/header results are verified reuse at `67e5b0d`,
not fresh matrix execution; its profile does not embed EditorHost JS. Unchanged
C/provider/sanitizer/Wasm evidence retains its original identity. Desktop IME,
manual Save As/UI zoom, other platforms/system providers and Actions remain
unrun. Historical readiness qualifications are unchanged. No further trial or
replacement optimization is authorized by this result.


Rejected designs below were each trialled and removed; do not reintroduce them without new
evidence: direct packet materialization (restored by `f3ac49f`, which must not be reverted),
the fixed-record structured paint representation and invocation-local outline resolution.

The structured-paint feasibility check
stopped before browser timing: its first complete uncompressed artifact grew by
46,570 bytes despite a smaller gzip result. It establishes no preparation or
end-to-end speedup and recommends no live implementation.


The separately authorized fixed-record preparation timing
retained that size tradeoff for measurement. All 96 pairs completed, but medium warm
preparation regressed in both browsers and the prototype was removed. These are
isolated detached-preparation measurements, not end-to-end editing results.

The invocation-local outline trial
reduced deterministic extraction counts but failed the complete-preparation gain
screen in Chrome and Firefox. Production was restored; live endpoint comparisons
were not run and no end-to-end gain is established.

## Fixture identity after the `\flow` cutover

Explicit ownership moved text from the root to a story. Typing on the canvas got no slower;
source-pane acknowledgement rose by about 30%, above the noise floor at this sample count, and
its cause is not diagnosed. `uniform-report`, one letter, frame endpoints, native route, Chrome, eight samples per operation, two alternating
sessions on one machine, medians in ms. Before is the root-prose spelling on the pre-cutover
worker in `build-ov`, whose exact commit was not independently verified:

| Endpoint | Before | After |
| --- | --- | --- |
| Visual edit, acknowledged | 194, 193 | 147, 142 |
| Visual edit, current and usable | 825, 837 | 751, 801 |
| Source edit, acknowledged | 74, 81 | 102, 92 |
| Source edit, current | 753, 762 | 732, 725 |
| Source edit, usable | 1,258, 1,184 | 1,130, 1,144 |

Measurements above predate the D5 and D0 cutovers. The frozen capacity fixtures
`tests/fixtures/flow/*.litryn` kept their content and settings: their removed
`\document(page:...)` record was exactly the language default, and their text now sits in
one `\paginate{...}` of default geometry, composing to byte-identical PDFs
(only the source hash and text name moved). Field Notes
replaced its Lua folio with native `\page-number`, so its source identity changed
and it still registers Lua for `\edition`; `examples/continuation.litryn` no longer
needs evaluation trust. Bundled examples with non-default page records moved them
verbatim to the `\paginate` holding their text, which also changes their source identities.
