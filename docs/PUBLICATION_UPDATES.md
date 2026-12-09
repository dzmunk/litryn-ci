# Exact native publication sections

The browser application manifest contract is **v7**. Operation **19** prepares the current trusted revision without a
mutation, sequence, count or payload, just as operation 6 does. Its response
payload at length word 18 is `native-sections-v2`, not HTML. Operation 6 still
returns complete standalone HTML. Wrong protocol versions refuse; the app
manifest pins the exact worker and reader assets and the update capability.
The application wire version is owned by [EDITOR_APP](EDITOR_APP.md);
sections retain the representation described here.

## Producer and complete-size admission

`litryn_evaluated_native_html`, when explicitly requested by the app's native
policy, writes a 48-byte `LITRYNU2` header: eight magic bytes followed by five
big-endian u64 lengths: body, snapshot, packet, complete equivalent HTML,
directory. The three byte sections and the directory follow contiguously with no
padding or trailing bytes. Body and snapshot are exact UTF-8 producer bytes. The
snapshot's native packet value is null. The third section is the bytes of a
[packet v17](NATIVE_INSPECTION.md#publication-packet-line-units-version-17), whose complete
page carries them as base64. Each transport unit (table, components, each page's head, each line)
holds relative bytes, so a unit's bytes depend on it alone: a line's on nothing but its own records.

The directory partitions the three sections into reuse units, big-endian u64 pairs of
kind and length: 0 never reused, 1 paint (the outline definitions element, then each placed
file's picture definition, then each page's paint), 2 a packet unit, 3 a snapshot unit. The
outline definitions are their own unit because the surrounding page sections carry the
publication number: without the split, every keystroke resent every outline. A picture definition
is its own unit for the same reason
([LIVE_PUBLISHING](LIVE_PUBLISHING.md#immutable-image-paint)): before it, a page holding a 5.4 MB
PNG resent 7.26 MB each keystroke, and each page placing it held its own copy.

A publication's snapshot is version 4: position-relative semantic units, so a keystroke
does not resend global offsets. A story's `chunks` hold, per paragraph and then a final
tail, the text, items and mappings since the previous unit, relative to that unit's
logical start (`p` is the paragraph tuple or null, `i` items, `m` compact mappings);
its `bindings` hold one row per unit of source, occurrence, construction and context
bases, and cumulative positions follow from the unit order. `contexts`, `components`,
`calls` and the blank-line-cut `sourceChunks` hex are units too. Each array ends in null
so every unit keeps its trailing comma. The reader rebinds this to the version 3 form
it admits before anything else sees it (`litrynExpandSnapshot`);
`LITRYN_SNAPSHOT_SEGMENTS=off` emits version 3 directly, the same-build control that
`tests/editor_publication_reuse.mjs` compares against through an independent rebinder.
Selected-story snapshots remain version 2.

The producer does not construct or retain standalone HTML or a base64 packet
for operation 19. It counts omitted shell bytes and the equivalent quoted base64
length against the caller's aggregate allowance, which the editor does not fix
([ROADMAP D11](ROADMAP.md#d11-size-no-artificial-ceiling--accepted-3-november-being-implemented)):
paint, packet and output are bounded by memory and by the representation (lengths that a safe
integer or the response frame's four-byte length cannot hold refuse). It never assigns separate
allowances to sections. Failure destroys staging and leaves output
unchanged. Source/history commitment is independent of this derived operation.

The host retains the immutable shell from its initial ordinary native publication.
It validates every length and checks the complete-equivalent size arithmetically
against that exact shell. On a full HTML GET it reconstructs the complete artifact,
including canonical base64, for cold loading and comparison. Warm updates do not
perform that reconstruction. Exact two-worker comparisons cover repeated/varied
prose, tracking, Book, Danish, mixed authority and the archive example.

## Transport and lifetime

An update GET names the same immutable document/generation capability as its
full artifact, ending in `update.bin`. Destination document/revision/publication,
exact uncompressed byte length and an artifact digest accompany the response: SHA-256
of the header, directory and the SHA-256 of each directory unit, so a retained unit is
hashed once. The browser recomputes it from the bytes it holds, hashing only units
that arrived and reusing the digests of units it copied from its verified base. The host hashes
the same way: a unit the worker's `LITRYNR1` reference copied keeps the digest it arrived with. The
browser engine's worker script hashes synchronously through the engine's own SHA-256
(`litryn_worker_digest`), so it too hashes only changed units instead of every unit per request. The
current native snapshot and packet independently validate evaluation, source and
resource identity during ordinary reader import.

The browser may name, in an `X-Litryn-Base` header, the newest publication whose complete
sections it holds verified: installed, or transferred and verified for an installation a later
edit superseded (otherwise, while each installation of a large document was superseded, every
update was the complete sections). If the host delivered that publication for the same document
(it remembers the last four it delivered), it may answer with
`application/vnd.litryn.sections-delta-v1` (`LITRYND1`): the base publication and
complete length, then operations that copy a byte range of the base or carry
literal bytes. A unit is copied only when its digest equals that of a unit of the same
kind in the base: page paint, packet units and snapshot units are all
position-relative, so earlier insertions do not change them. Consecutive copied units are one
operation, and the directory's entries equal to the base's are copied too. `LITRYN_PUBLICATION_SEGMENTS=off`
sends every packet unit literally, a same-build control.
The browser rebuilds the complete sections
and accepts them only if their SHA256 equals the artifact digest header; a wrong
base, range or length refuses. Anything else (no base, unknown base) receives the complete
sections. The browser engine's worker serves the same deltas from the same last two
deliveries: the page's direct request carries its `X-Litryn-Base` (browser/start.mjs), while a
request through the service worker carries none and receives complete sections. The browser retains one
base; a cold frame load clears it. It hashes the units that arrived below 64 KB itself, up to 4 MB a
publication, and the rest through WebCrypto, whose per-call round trip dominated small units.

### Retained pages

The native worker keeps the last complete publication's bytes per page under an
explicit owner counted apart from the producer, with no fixed bound
([ROADMAP D11](ROADMAP.md#d11-size-no-artificial-ceiling--accepted-3-november-being-implemented)),
shared with the section transport's directory and snapshot units (the 110-page report holds about
115 MB). Each page's paint, paint key, packet head unit and line units are each their own exactly
sized, reference-counted unit. A reused page's units carry over to the next publication. Only rebuilt
pages get new units, and each page's previous units are released as its new ones are made, so the
owner never holds two generations of a page or a doubled buffer (at a former 256 MiB bound the
second generation failed every other keystroke and left it empty). A rebuilt page's packet units
are made straight from the encoded packet, before the output is written, and the sections refer to it
as they do to a kept unit: the output buffer never holds packet pages, and without `verify` the
encoded packet keeps only its units before the pages from then on (at 550 pages this took the
first publication's peak from 1.75 to 1.49 GB live). The
paint of a reused page is not copied into the paint buffer at all
(`litryn_text_svg_paging.refer`). The sections refer to the retained unit as a piece, as they
do for packet units; the snapshot chunks a story keeps are located past those pieces. So a
document's admission never depends on retention; running out only reuses less. After
the full reflow and capture, each page's paint element is reused when a canonical key
of every input of those bytes equals the retained key, and its packet units when
their relative bytes equal the retained ones, unit by unit. The outline definitions element is kept
too, with its key: each face and glyph in first-use order, which fixes its bytes under the same
fonts (the retained resource identity). When a keystroke adds no glyph and moves no first use,
the element is copied rather than drawn again, and the segments, empty outlines and provider
work its drawing took are charged as a cold draw would charge them. All are exact comparisons of
complete contents. They produce the bytes painting and packing would produce; the
reader, bindings, identities and authority are as fresh as ever. The worker then sends a
`LITRYNR1` reference instead of each unit the host already holds, and the host reconstructs the
complete sections before anything else sees them. For the outline definitions, page paint and
packet units the publication itself states which ones it copied from the retained pages,
and so equal byte for byte the previous sections publication's unit of that kind and ordinal
(`litryn_native_publication_unit_reuse`, counted by a sections generation); a picture definition
is stated equal to the previous publication's definition of the same digest, wherever that stood. The worker keeps only
the directory, the snapshot units and the generation of the sections it last sent: a reference is
used only when that generation is the one the publication's statement refers to, and snapshot
units are compared with the kept ones (by common prefix and suffix, and between them by content:
a paragraph inserted shifts every later unit). Otherwise those units are sent literally, written straight from the publication's
buffer and the retained units it refers to: neither the wire nor a complete response is first
joined into one buffer (that copy was the size of the whole publication, 249 MB at 550 pages, on
every response). The host keeps units it resolves in order from one earlier buffer as one view,
and the browser does the same for units a delta copies, so the views grow with the changed
ranges rather than the units and the sections are not joined again for their count. Under
`verify` the worker also keeps the whole
last sections and compares every reference byte for byte; a difference sends nothing and stops the
worker. On the 110-page report this held 81 MB less than keeping the last sections: the worker's
retained memory fell from about 226 MB to 115 MB (peak 307 to 161).

`LITRYN_PUBLICATION_REUSE` selects `on` (default), `off`, or `verify`, which also
serializes cold within each publication, composes again cold any story whose display pages were
taken from its last display, and refuses any difference. `off` also matches no page. The Wasm browser
route retains too, also without a fixed bound; its heap grows to what a 32-bit WebAssembly memory
addresses (4 GB) and no quota refuses below it. On Field Notes reuse took its
serialization from about 27 to 18 ms per keystroke (engine alone, Node).
`tests/editor_publication_reuse.mjs` drives one edit sequence through all three
workers (plans off for the cold one) and compares paint, packet, directory, snapshot,
source mappings and reader point queries on the report, stories, keeps, generated
pages, images and headings, including a placement-changing edit.

### Transfers

The host has one current artifact and at most two active publication transfers;
an occupied transfer refuses explicitly and a slot is freed when its response closes.
The host listens on loopback only, so sections travel uncompressed: on 30 October
2026 gzip level 1 cost 115–160 ms of host CPU per 11.5 MB report publication and saved
no transfer time. Browser reading is bounded by the declared length and the
aggregate limit. After complete
length/digest validation, UTF-8 conversion applies only to body and snapshot. The
packet section is a borrowed byte view until the reader's new generation finishes its import.

Staging decodes only what arrived: body and snapshot text and decoded packet pages are kept
by unit digest. Each publication is a new generation of the session's reader, loaded by its
changed pages from the last generation the frame loaded, or completely when there is none
([NATIVE_INSPECTION](NATIVE_INSPECTION.md#incremental-reader-design-8-november-being-built)). `LITRYN_PUBLICATION_UPDATE=full` bypasses sections and these caches, the
same-build control.

The installer advertises `sections: 1` in addition to owned-shell-v1 and current
metadata. It parses current semantics once and supplies the binary packet through
explicit `bytes-v1` adapter input, its units read as they arrived; there is no base64 string,
atob temporary or packet payload in the snapshot DOM. The complete
sections are held as views of the bytes that carried them (the delta's literal ranges and the
base's copied units), never rebuilt as one buffer; each unit lies within one view.
A new ABI14 generation loads the bindings, the components and the pages whose units
changed, and is retired when the next publication's adoption replaces it.

Current/candidate paint, metadata, resources and callbacks still obey the existing
synchronous adoption contract. Missing/failed/cancelled candidates cannot change
source or activate old interaction. The app records bounded transfer/staging/current/
failed phase identities and queue state. Same-revision Retry performs derivation
only. Full-renderer mode uses operation 6 and the same native geometry, providing a
same-build correctness and performance control. `LITRYN_PUBLICATION_UPDATE=full`
keeps the owned presentation but requests full HTML, isolating the transfer/encoding
change from page reuse. The default is `sections`; other values refuse startup.
This process diagnostic does not change source policy, geometry or permissions.

Storage accounting distinguishes the native current/candidate owners, host response
buffer and active transfer, browser transfer buffer, UTF-8 strings,
parsed semantic data, DOM, decoded packet and fresh Wasm heap. The packet view aliases
the transfer buffer; it must not be counted again as independent backing storage.
Current performance and qualification results belong in EDITOR_PROSE and
VALIDATION, not in this representation contract.
