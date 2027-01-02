#ifndef LITRYN_NATIVE_PUBLICATION_H
#define LITRYN_NATIVE_PUBLICATION_H
#include "native_scene.h"

/* The occurrences composition found a break to decide (litryn_publishing_page_mark), ordered by
 * flow and occurrence, in storage sized to them (DEVELOPMENT "No artificial limits"). A zeroed
 * value is empty. */
typedef struct litryn_native_page_marks
{
    litryn_allocator allocator;
    litryn_publishing_page_mark *marks;
    size_t count, capacity;
} litryn_native_page_marks;

/* Frees the marks; idempotent, and the value is empty again. */
void litryn_native_page_marks_release(litryn_native_page_marks *);
/* Replaces `into`'s marks with a copy of `count` marks, allocated with `a` as needed. On failure
 * `into` is unchanged. */
litryn_result litryn_native_page_marks_set(litryn_native_page_marks *into, litryn_allocator a,
                                           const litryn_publishing_page_mark *marks, size_t count);
/* Private complete native producer. Explicit execution: callers must establish
 * document trust before calling, exactly as for document_evaluate. No source or
 * history mutation, implicit consent, IO or browser state lives here. */
typedef struct litryn_native_publication litryn_native_publication;

/* What each composition of the last kept compile left of its stories, and what the compile under
 * way leaves (native_publication_internal.h "Story results"). The caller owns it under its own
 * memory cap and keeps it alive past every publication made with it. Every call but create accepts
 * NULL, for a compile that keeps nothing. */
typedef struct litryn_story_store litryn_story_store;
/* `retained_limit`: the bytes of results each composition may keep; zero keeps the plans of its
 * layouts alone, for a compile whose next one never comes (`litryn compile`). */
litryn_result litryn_story_store_create(litryn_allocator, size_t retained_limit,
                                        litryn_story_store **);
void litryn_story_store_destroy(litryn_story_store *);
/* The compile's next publications are its composition `wrap_pass` (from 1) beside the wraps it
 * found, of its pass `page_pass` (from 1) over its pages: each sets out from what that composition
 * left in the last kept compile, past that compile's last from what its last one left, and with
 * none kept from what the one before it left. A publication ends the composition's last one, kept
 * or not. */
void litryn_story_store_compose(litryn_story_store *, unsigned page_pass, unsigned wrap_pass);
/* What the last publication made left is the composition's. */
void litryn_story_store_composed(litryn_story_store *);
/* The compile's last composition is the publication of `revision` that is kept: what its
 * compositions left is what the next compile's set out from. Those before its first stay. */
void litryn_story_store_commit(litryn_story_store *, litryn_u64 revision);
/* The compile is given up, or a new one begins: only the last kept one's results are there. */
void litryn_story_store_abandon(litryn_story_store *);
/* A new plan store for a layout of a story beside the publication's own, made from what `last`
 * holds (NULL: nothing), of the same family as the publication's. */
litryn_result litryn_story_store_story_plans(const litryn_story_store *,
                                             const litryn_paragraph_reuse *last,
                                             litryn_paragraph_reuse **out);

typedef enum litryn_publication_reuse
{
    LITRYN_PUBLICATION_REUSE_OFF,
    LITRYN_PUBLICATION_REUSE_ON,
    /* Also serialize cold in the same call and refuse any difference. */
    LITRYN_PUBLICATION_REUSE_VERIFY
} litryn_publication_reuse;

/* What says which digits of its numbers a publication's texts hold themselves
 * (litryn_content_document_context.digits, its `user` one of these): the faces its layouts set them
 * in, shaped as those shape them. */
typedef struct litryn_native_digits
{
    litryn_allocator allocator;
    litryn_font_opentype *fonts;
    struct litryn_typesetting_harfbuzz_cache *shaping; /* litryn_live_native_policy.shaping */
} litryn_native_digits;

litryn_result litryn_native_label_digits(void *digits, const litryn_label_question *);

/* Where an edit or a caret stands in the session's Source: at byte `at`; or, a restored text's
 * caret with no stop there, at the last word before it of a text written in [from, at). */
typedef struct litryn_native_exact_source
{
    size_t from, at;
} litryn_native_exact_source;

typedef struct litryn_native_publication_request
{
    litryn_document_request document; /* Original source/authored/graph; story ignored. */
    const litryn_syntax_tree *syntax;
    litryn_u64 publication;
    litryn_font_opentype *fonts;
    struct litryn_typesetting_harfbuzz_cache *shaping;     /* litryn_live_native_policy.shaping */
    struct litryn_hyphenation_liang_registry *hyphenation; /* ...native_policy.hyphenation */
    litryn_evaluated_limits projection;
    litryn_native_capture_limits capture;
    litryn_native_scene_limits scene;
    size_t storage_bytes; /* All simultaneously live producer allocations, including scratch. */
    /* Optional, read only while the publication is made. A story whose exact dependencies match
     * takes its retained display, inspection and edit geometry instead of being evaluated and
     * captured again; another takes what its last result proves unchanged. NULL is the independent
     * cold route, which computes every story and keeps nothing. */
    litryn_story_store *stories;
    /* Optional evaluated index behind document.document.semantics, shared for as long as this
     * publication may recompose a story; the caller keeps its own reference. */
    litryn_document_semantics *semantics;
    litryn_raster_image *const
        *resources; /* Borrowed during create; used images retained by scene. */
    size_t resource_count;
    /* Whether a story's display pages are matched to its last ones (ON), and each match checked
     * against its records (VERIFY). OFF is the independent cold route. */
    litryn_publication_reuse pages;
    /* The pages made exact, a set, in each text on them (PUBLISHING "Pending pages"), with each
     * exact source's (litryn_text_display_request.demand). Every other page is pending: composed
     * and placed, carrying its last paint, with no records. */
    litryn_page_demand demand;
    /* Optional, with demand.some, borrowed for the call: where the edit and the caret stand in the
     * session's Source, whose pages are exact too (litryn_live_native_policy.exact_sources). */
    const litryn_native_exact_source *exact_sources;
    size_t exact_source_count;
    /* With demand.some, the caller's, one for all compositions of a revision: the pages (size_t)
     * the texts' exact sources need. Each text is asked for those it finds here and adds its own
     * (litryn_native_publication_shared_exact). */
    litryn_vector *shared;
    /* Compositions of this revision made before this one that left a page of `shared` pending in a
     * text, stated in its snapshot. */
    size_t stop_passes;
    /* With pages ON or VERIFY: see litryn_live_native_policy.paragraph_edits_full. */
    bool paragraph_edits_full;
    const litryn_text_layout_fault *fault; /* See litryn_live_native_policy.fault. */
    /* Optional kept shadows and glows (native_scene.h); NULL cache computes every effect. */
    litryn_native_scene_effects effects;
    /* The change since the session's last publication (litryn_document_change): a story whose
     * retained evaluation is of revision change.since may take it but for the replaced items. */
    litryn_document_change change;
    /* The session took its faces from the last selection, the edits since stated (snapshot's
     * paragraphEdits). */
    bool faces_kept;
    /* The compile built no minimum graph: it composed with the caller's graph at its occurrences
     * (snapshot's paragraphEdits; litryn_publication_compile_request.counted). */
    bool graph_counted;
    /* Independent oracle control for tests: complete paragraph traversal. It must select the
     * same lines; no product route sets it. */
    bool reference_search;
    /* Optional, borrowed: every capture's counted work is added to it
     * (litryn_live_native_policy.work). */
    litryn_stage_work *work;
    /* Optional, borrowed: the session's record ids, lent to every capture
     * (litryn_live_native_policy.ids). */
    litryn_record_ids *ids;
    /* Optional, seeded by the caller: one place per page written in a paginate's text, in page
     * order. A story captured here writes the places its layout gives its own written pages
     * (LANGUAGE §4 rule 3); a retained story's stay as seeded. */
    unsigned *anchors;
    size_t anchor_count;
    /* Optional, seeded by the caller: the marks of every flow (litryn_native_page_marks). A story
     * captured here replaces its flows' with those its layout gives; a retained story's stay. */
    litryn_native_page_marks *marks;
    /* Optional, borrowed: what the graph was built at, of use only where it holds
     * (litryn_native_publication_flow_exact): a story whose lines, once placed, show another count
     * of its flow's pages, other marks of theirs or other places of its written pages stops before
     * geometry, and the publication fails, its report's native.layout.placement_stopped set and
     * `story` that story (litryn_native_publication_flow_estimate_stopped); `anchors` and `marks`
     * then hold what it showed. */
    const litryn_publishing_occurrences *held;
    /* Each page a text shows is assumed, and the caller composes every text that shows one again
     * with the pages found here (PUBLISHING "Page passes"): no page of such a text is made exact.
     */
    bool pages_assumed;
} litryn_native_publication_request;

typedef struct litryn_native_publication_report
{
    size_t story, completed, live_bytes, peak_bytes;
    /* Stories evaluated and captured, and stories whose retained result was reused. */
    size_t stories_captured, stories_retained;
    /* Problems standing in, in every story (LITRYN_TEXT_PROBLEMS of its text), and what evaluating
     * them found (litryn_native_publication_issues): a retained story counts those its capture
     * found. */
    size_t problems, issues;
    litryn_document_report document; /* Diagnostic only: result always NULL. */
    litryn_native_report native;     /* Current story or aggregate-scene diagnostic. */
    litryn_native_report total;      /* Cumulative successful work; no owned frame/display. */
    litryn_document_limits document_remaining;
    litryn_evaluated_limits projection_remaining;
    litryn_native_capture_limits capture_remaining;
} litryn_native_publication_report;

/* Adds each page of `kept` that is exact in it to `pages` (size_t). */
litryn_result litryn_native_publication_exact_pages(const litryn_native_publication *,
                                                    const litryn_page_span kept[LITRYN_PAGE_SPANS],
                                                    litryn_vector *pages);
/* Whether each of `pages` (size_t), the pages its texts' exact sources need, is exact in every text
 * on it (PUBLISHING "Pending pages"): a text composed before the one that needs a page left it
 * pending. */
bool litryn_native_publication_shared_exact(const litryn_native_publication *,
                                            const litryn_vector *pages);

/* What the last sections output leaves to the next: its pages' paint as records, its packet's
 * units, its source as written and its segments. The next one takes a page's paint by the name of
 * all it follows from, and packet units where the captures and lines they were made from prove
 * them the same, after the full reflow has produced these. The owner is explicit and
 * caller-created; it holds bytes and their source revision, never editing authority. */
typedef struct litryn_publication_retention litryn_publication_retention;

litryn_result litryn_publication_retention_create(litryn_allocator,
                                                  litryn_publication_retention **);
void litryn_publication_retention_destroy(litryn_publication_retention *);
/* Attach for this publication's sections serialization; the owner must outlive it. */
void litryn_native_publication_retain(litryn_native_publication *, litryn_publication_retention *,
                                      litryn_publication_reuse);
/* The complete output written into one buffer: the same-build control of the output by reference
 * (the pages, the packet and the writer's filled buffers as pieces), whose bytes are the same. */
void litryn_native_publication_one_buffer(litryn_native_publication *, bool);
/* The editor's paint form (OUTPUT, Glyph runs); off writes one `<use>` per glyph. */
void litryn_native_publication_glyph_runs(litryn_native_publication *, bool);
/* Test hook: the pages whose paint, and those whose packet units, the last serialization took. */
void litryn_publication_retention_reused(const litryn_publication_retention *, size_t *paint,
                                         size_t *packet);

typedef enum litryn_native_flow_outcome
{
    LITRYN_NATIVE_FLOW_READY,
    /* The flow reached the page/frame ceiling with text still overset. */
    LITRYN_NATIVE_FLOW_LIMIT
} litryn_native_flow_outcome;

/* The search work of passes whose plans a later composition replays: litryn_text_layout_report's
 * optimizer and search counters, summed over the passes. */
typedef struct litryn_native_search_work
{
    size_t optimizer_states, optimizer_edges, optimizer_certified, optimizer_exact;
    size_t search_details[22];
} litryn_native_search_work;

/* Adds `work` to the same counters of `layout`, each saturating. */
void litryn_native_search_work_add(litryn_text_layout_report *layout,
                                   const litryn_native_search_work *work);

typedef struct litryn_native_flow_report
{
    litryn_native_flow_outcome outcome;
    size_t failed; /* Template index of the first failure, SIZE_MAX when ready. */
    /* One per flow, owned by the report: litryn_native_flow_report_release frees them. */
    unsigned *counts;
    litryn_allocator counts_allocator;
    size_t count; /* Template count of the graph. */
    /* For each page written inside a paginate's text, in source order, the occurrence its
     * position falls on (zero before it is known): `counts + count`, in the same allocation. */
    unsigned *after;
    size_t after_count;
    /* What breaks made of each flow's occurrences (LANGUAGE §7): the pages a `break-before`
     * page break opens and the blank pages side breaks insert. Owned; released with the counts. */
    litryn_native_page_marks marks;
    /* Each auto-size frame's measured text area by its ordinal (litryn_publishing_frame.grown),
     * in layout units, which the resolved graph is built with (litryn_publishing_occurrences);
     * grown_count of them, owned and released with the counts. */
    int64_t *grown;
    size_t grown_count;
    /* Where composition set each copy of a use of an artwork holding text written in text
     * (litryn_publishing_occurrences.places), place_count of them; owned with `places_allocator`
     * and released with the counts. Sizing carries them; production finds them. */
    litryn_publishing_text_place *places;
    size_t place_count;
    litryn_allocator places_allocator;
    /* Where composition stood each object written in text with a wrap
     * (litryn_publishing_occurrences.anchor_wraps), anchor_wrap_count of them, once they settle;
     * owned with `places_allocator` and released with the counts. */
    litryn_publishing_anchor_wrap *anchor_wraps;
    size_t anchor_wrap_count;
    size_t passes; /* Continuing stories composed on capacity graphs. */
    /* Capacity graphs built: one a pass, and one to count a graph's pages only when a flow's
     * first capacity could meet the page numbers' end. */
    size_t graphs;
    /* What those passes searched. The final composition replays the plans they searched, so
     * its own counters show no search for them; a sized compilation reports both. */
    litryn_native_search_work search;
    /* The selected composition is unavailable in this build: a located source
     * refusal at policy_origin, never a bare failure. */
    bool unavailable_policy;
    litryn_authored_origin policy_origin;
    /* A story that does not evaluate stops sizing with its evaluation report
     * (result detached), exactly as the final composition reports it. */
    bool evaluation_refused;
    litryn_document_report document;
    /* Composition refused the story being sized, as final composition would. These
     * fields alone are written on that failure; the caller initializes them. */
    bool layout_refused;
    litryn_native_report layout;
} litryn_native_flow_report;

/* Frees a flow report's counts; idempotent. */
void litryn_native_flow_report_release(litryn_native_flow_report *);
/* Gives a report its own copy of `count` measured text areas of auto-size frames (its grown),
 * with the allocator of its counts (set by litryn_native_flow_report_counts first). */
litryn_result litryn_native_flow_report_grown(litryn_native_flow_report *, const int64_t *grown,
                                              size_t count);
/* Gives a report its own copy of `count` places (its places), allocated with `a`, in place of
 * those it held. */
litryn_result litryn_native_flow_report_places(litryn_native_flow_report *, litryn_allocator a,
                                               const litryn_publishing_text_place *places,
                                               size_t count);
/* Gives a report its own copy of `count` places of objects in text with a wrap (its
 * anchor_wraps), allocated with `a`, in place of those it held. */
litryn_result litryn_native_flow_report_anchor_wraps(litryn_native_flow_report *,
                                                     litryn_allocator a,
                                                     const litryn_publishing_anchor_wrap *items,
                                                     size_t count);
/* Gives a report its own counts, copied from `counts` (count of them, then after_count places of
 * written pages), with allocator `a`. */
litryn_result litryn_native_flow_report_counts(litryn_native_flow_report *, litryn_allocator a,
                                               const unsigned *counts, size_t count,
                                               size_t after_count);

/* Rebuild a graph in this composition at new occurrences or with its evaluated pictures.
 * The authored text items of document's graph are unchanged. */
litryn_result litryn_native_flow_graph(litryn_allocator a, const litryn_document_request *document,
                                       const litryn_publishing_occurrences *counts,
                                       const litryn_library_bank *libraries,
                                       litryn_publication_reuse reuse, litryn_stage_work *work,
                                       litryn_publishing_report *out);

/* Resolve every flow's occurrence count from the minimum graph in
 * q->document.document.publishing. In page order, each continuing story is
 * composed once on a graph granting its flow the remaining page/frame
 * capacity (other flows at their already resolved counts, parent furniture
 * omitted: furniture does not change body regions). The count is the last
 * occurrence receiving a placed line, never below retention. Graphs and
 * presentations are destroyed before return. */
litryn_result litryn_native_publication_flow(litryn_allocator,
                                             const litryn_native_publication_request *,
                                             litryn_native_flow_report *);
/* The sizes its frames omit (LANGUAGE "Auto-size frames") of the request's graph, each as `at`,
 * what the last composition took, has it, but measured again where a text it stands in is none that
 * composition has a result of: into grown[ordinal], as many as the graph has. */
litryn_result litryn_native_publication_fits(litryn_allocator,
                                             const litryn_native_publication_request *,
                                             const litryn_publishing_occurrences *at,
                                             int64_t *grown);
/* Check a produced publication against the resolved counts: the last placed line
 * of each continuing story lies on the last counted occurrence it used, and each auto-size frame's
 * text takes the area it was sized to. */
litryn_result litryn_native_publication_flow_check(const litryn_native_publication *,
                                                   const litryn_publishing_view *,
                                                   const litryn_native_flow_report *);

/* The check above plus no continuing story, and no story of an auto-size frame, left overset:
 * these counts and areas are the ones sizing would have found, because regions past the last used
 * occurrence place no line, and a frame whose text takes its whole area exactly is that area. */
bool litryn_native_publication_flow_exact(const litryn_native_publication *,
                                          const litryn_publishing_view *,
                                          const litryn_native_flow_report *);

/* After a composition whose counts were not exact: counts to try instead, one per flow of the
 * graph it was composed on. A flow whose story stopped short keeps the occurrences it used; an
 * overset one projects at the placed rate, counting only body lines until the whole body fits, and
 * takes one more at least. False when there are no numbers for so many pages. The counts are only a
 * guess: a composition at them is accepted by the check above alone. */
bool litryn_native_publication_flow_estimate(const litryn_native_publication *,
                                             const litryn_publishing_view *, unsigned *counts);
/* The same after a composition that was not `held` and stopped at `story`, from its stopped layout
 * (report.native.layout): that story's flows as above, every other flow at the counts it was
 * composed at. */
bool litryn_native_publication_flow_estimate_stopped(const litryn_publishing_view *, size_t story,
                                                     const litryn_text_layout_report *,
                                                     unsigned *counts);

/* The status of an evaluation report on every publication route: OK when evaluated,
 * LIMIT for an exhausted allowance, otherwise INVALID_ARGUMENT for a semantic refusal. */
litryn_result litryn_native_document_refusal(const litryn_document_report *);

/* Borrow original inputs until return. A successful owner retains one exact
 * source copy, real child frames and the combined scene. Failure preserves *out,
 * frees every partial owner, and reports the actual failed story/phase. Cache
 * warming may survive refusal but never supplies source or editing authority.
 * The allocator and fonts outlive the result. Current source/authored evidence is
 * still mandatory at mutation time; copied bytes do not grant permission. */
litryn_result litryn_native_publication_create(litryn_allocator,
                                               const litryn_native_publication_request *,
                                               litryn_native_publication **out,
                                               litryn_native_publication_report *);
void litryn_native_publication_destroy(litryn_native_publication *);
/* Gives back what a publication report holds past its publication: its story's diagnostic. */
void litryn_native_publication_report_release(litryn_native_publication_report *);
const litryn_native_scene *litryn_native_publication_scene(const litryn_native_publication *);
/* The evaluated index this publication composed with; NULL when only the graph's applies. */
const litryn_semantic_index *litryn_native_publication_semantics(const litryn_native_publication *);
litryn_document_semantics *litryn_native_publication_semantics_shared(litryn_native_publication *);
/* Where its composition set each copy of a use of an artwork holding text written in text
 * (litryn_native_scene_text_places), and whether those are the places `graph`, the graph it
 * composed, was built with (litryn_native_scene_text_places_held): then each copy's text stands
 * where its object does. */
void litryn_native_publication_text_places(const litryn_native_publication *,
                                           const litryn_publishing_text_place **items,
                                           size_t *count);
bool litryn_native_publication_text_places_held(const litryn_native_publication *,
                                                const litryn_publishing_view *graph);
/* Where its composition stood each object written in text with a wrap
 * (litryn_native_scene_anchor_wraps). */
void litryn_native_publication_anchor_wraps(const litryn_native_publication *,
                                            const litryn_publishing_anchor_wrap **items,
                                            size_t *count);
/* Page references (LANGUAGE §12): every page value the publication's text read, with the
 * reference's origin in this revision, and where its text owners set each target with an id (a
 * label's first placed line's page; a page's, frame's, story's or paginate's a reference read, from
 * publishing, LANGUAGE §12), as a table for the next settle pass. */
void litryn_native_publication_page_reads(const litryn_native_publication *,
                                          const litryn_semantic_page **items, size_t *count);
litryn_result litryn_native_publication_page_table(const litryn_native_publication *,
                                                   const litryn_publishing *publishing,
                                                   const litryn_publishing_view *graph,
                                                   const litryn_semantic_index *index,
                                                   litryn_vector *out, litryn_held_text *names);
/* Each paragraph its stories set without lanes or a span it could not take, as that problem where
 * its text is written in this revision (LANGUAGE "Problems and their stand-ins"), story by story:
 * appended to `out`, a vector of litryn_publishing_problem. */
litryn_result litryn_native_publication_stand_ins(const litryn_native_publication *,
                                                  litryn_vector *out);
/* What evaluating its texts found wrong (litryn_document_unknown), which no index lists: calls to
 * no command, calls in error and the options left out for them, in this revision, a repeated text's
 * by each result that tells it; appended to `out`, a vector of litryn_semantic_issue, the
 * publication's labels. */
litryn_result litryn_native_publication_issues(const litryn_native_publication *,
                                               litryn_vector *out);
/* Where its texts are set as they are written for a problem (LANGUAGE "Problems and their
 * stand-ins"): the source of each call standing so, in this revision, one shown on several pages
 * on each; appended to `out`, a vector of litryn_authored_origin. Reads no other call. */
litryn_result litryn_native_publication_written(const litryn_native_publication *,
                                                litryn_vector *out);
/* The story's presentation with authority over the current source. A retained story has geometry
 * and no authority, so the first request evaluates and captures it from the current source, proves
 * the same display, and installs that in the scene. Everything a planner reads comes from this. */
bool litryn_native_publication_story_retained(const litryn_native_publication *, size_t story);
/* The page a repeated text's story is set on (one story for each page); SIZE_MAX for a source
 * story, or none. */
size_t litryn_native_publication_story_page(const litryn_native_publication *, size_t story);
/* Whether this source position falls in the story's declaration, at this revision. */
bool litryn_native_publication_story_holds(const litryn_native_publication *, size_t story,
                                           size_t position);
/* Whether it falls in the text of some story not composed yet, whose page is pending. */
bool litryn_native_publication_awaits(const litryn_native_publication *, size_t position);
/* Whether two stories show one text of the source, as each page's copy of a repeated text does. */
bool litryn_native_publication_stories_alike(const litryn_native_publication *, size_t a, size_t b);
litryn_result litryn_native_publication_story_current(litryn_native_publication *,
                                                      const litryn_publishing *, size_t story);
/* How far a retained story's text moved since its capture; by nothing once it is current. */
litryn_text_moved litryn_native_publication_story_moved(const litryn_native_publication *,
                                                        size_t story);
litryn_result litryn_native_publication_source(const litryn_native_publication *,
                                               const unsigned char **, size_t *);
/* Bounded complete output with fresh source relocation through original child
 * proof and scene stop maps. Failure leaves previous output intact. The source,
 * graph and evaluated request need not remain alive for serialization. Borrowed
 * HTML remains valid until the next successful serialization or destruction.
 * The optional request-local profile observes packet, SVG, parts, HTML and
 * temporaries; the source was copied once at creation and is not re-entered. */
/* `page`: the page the edit was typed on, whose story a caret placed in repeated text on several
 * pages is left in (SIZE_MAX for none). */
litryn_result litryn_native_publication_serialize(litryn_native_publication *, bool sections,
                                                  size_t html_cap,
                                                  const litryn_authored_edit_post_selection *,
                                                  size_t page, litryn_native_report *,
                                                  litryn_serialization_profile *);
/* What this publication's sections leave out of its snapshot (litryn_evaluated_inspection), for
 * whoever looks into it: made from what it holds, whatever the source has become since. */
litryn_result litryn_native_publication_inspection(const litryn_native_publication *,
                                                   litryn_allocator, size_t cap,
                                                   litryn_vector *out);
/* A complete output's buffer: the whole output when it has no pieces
 * (litryn_native_publication_pieces). Sections have none (litryn_native_publication_sections). */
litryn_result litryn_native_publication_html(const litryn_native_publication *,
                                             const unsigned char **, size_t *);
/* Sections: their header (LITRYN_SECTIONS_HEADER bytes), the segments standing for the rest in
 * order (litryn_section_segment), each stretch equal to one of the last sections publication's
 * that very segment, and the whole length with the directory the segments' entries make.
 * Borrowed while the output lives. */
litryn_result litryn_native_publication_sections(const litryn_native_publication *,
                                                 const unsigned char **header,
                                                 litryn_section_segment *const **segments,
                                                 size_t *count, size_t *length);
/* Frees the serialized artifact once its one response has been written. Retention and the
 * section transport keep their own copies, and each preparation serializes afresh. */
void litryn_native_publication_release_html(litryn_native_publication *);
/* The bytes of entry `entry` of one of the sections' segments, until the next call: those it holds,
 * or a packet unit's, made here from the publication's records (litryn_page_packet). A reader going
 * through the sections in order has each page's records read once. */
litryn_result litryn_native_publication_entry_bytes(litryn_native_publication *,
                                                    const litryn_section_segment *segment,
                                                    size_t entry, const unsigned char **bytes);
/* What a complete output refers to outside the html buffer, in logical order, and the output's
 * whole length: the svg, the packet (its base64) and the writer's filled buffers, held with the
 * output. No pieces means the buffer is the whole. */
litryn_result litryn_native_publication_pieces(const litryn_native_publication *,
                                               const litryn_section_piece **, size_t *count,
                                               size_t *length);
#endif
