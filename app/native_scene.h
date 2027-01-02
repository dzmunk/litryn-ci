#ifndef LITRYN_NATIVE_SCENE_H
#define LITRYN_NATIVE_SCENE_H
#include "native_presentation.h"
#include "native_proof.h"
#include "raster_image.h"
#include "stage_work.h"
#include "text_svg.h"

/* Private complete-publication query namespace over checked story owners. This
 * does not join render_frames or infer source authority from painted geometry.
 * Child presentations remain immutable and alive until scene destruction. */
typedef struct litryn_native_scene litryn_native_scene;

typedef struct litryn_native_scene_ref
{
    size_t story, local;
} litryn_native_scene_ref;

/* A text of the publication as a scene is assembled from it. */
typedef struct litryn_native_scene_text
{
    /* On its own pages, as it numbers them; one may present several texts. NULL for a text not
     * composed yet: it has no lines, and its pages are pending. */
    const litryn_native_presentation *native;
    litryn_text_stand stand; /* Where these stand in the publication. */
    bool retained;           /* Bound to an earlier revision (litryn_native_scene_replace_child). */
} litryn_native_scene_text;

/* Lines of one text in one frame which follow one another in the text and in the scene: the run of
 * its number in the scene's rows (litryn_inspection_view.rows), and whose lines they are. */
typedef struct litryn_native_scene_run
{
    litryn_native_scene_ref owner; /* Its text, and its first line there. */
    size_t first_line, count;      /* Its lines in the scene. */
    size_t first_cluster;          /* Its first line's first cluster in the scene. */
    size_t frame, page;            /* Its frame, and its frame's page. */
    unsigned paint;                /* Its frame's position in its page's flattened tree. */
    bool non_printing;             /* Its frame is on a non-printing layer: shown, never output. */
    /* Its frame's box, left, top, right and bottom: what a gradient colour of its text spans
     * (litryn_text_svg_line.box). */
    litryn_layout_unit box[4];
} litryn_native_scene_run;

/* Whose line line `line` of the scene is, `line` being one of the run's. */
static inline litryn_native_scene_ref litryn_native_scene_run_line(const litryn_native_scene_run *r,
                                                                   size_t line)
{
    return (litryn_native_scene_ref){r->owner.story, r->owner.local + (line - r->first_line)};
}

/* The run of runs[0, count) holding line `line`, which one of them holds: *hint or the next one, or
 * found by halving; *hint is set to it. */
const litryn_native_scene_run *litryn_native_scene_run_at(const litryn_native_scene_run *runs,
                                                          size_t count, size_t line, size_t *hint);

typedef struct litryn_native_scene_limits
{
    size_t records, visits, storage_bytes; /* Aggregate assembly, including scratch. */
    litryn_inspection_limits inspection;
    litryn_native_edit_limits edit;
    /* Who answers its queries, which its texts were captured for. */
    litryn_publication_queries queries;
} litryn_native_scene_limits;

typedef struct litryn_native_scene_view
{
    litryn_inspection_identity identity;
    const litryn_native_inspection *inspection;
    const litryn_native_edit *interaction; /* NULL where nobody asks its queries. */
    const litryn_native_scene_run *runs;   /* Page and tree-position paint order. */
    size_t run_count, line_count, story_count, visits, storage_bytes, peak_bytes;
    /* One a page: some text on it left it pending (PUBLISHING "Pending pages"); NULL for none. */
    const bool *pending;
    /* Putting its texts' lines together: the runs made, their segments copied, moved to where they
     * stand, and the pages of the texts walked for them. */
    litryn_stage_count counted;
} litryn_native_scene_view;

/* Shadows' and glows' pixels kept across publications (LANGUAGE §5), keyed by everything
 * that makes them: the effect's content as painted (each outline, map, clip and opacity), its
 * grid, paint and opacity, compared byte for byte, never by a digest alone. A scene built with it
 * takes a kept effect whose key equals its own instead of rasterizing, and shares its bytes; after
 * a scene's build, entries it did not use are dropped, so the cache holds one document's effects.
 * Owned by the caller under `limit` bytes of pixels (an effect past it is rasterized, not kept).
 * Without one a scene computes every effect: the independent cold route. */
typedef struct litryn_effect_cache litryn_effect_cache;
litryn_result litryn_effect_cache_create(litryn_allocator, size_t limit, litryn_effect_cache **);
void litryn_effect_cache_destroy(litryn_effect_cache *);
/* Test hook: effects taken from it, effects computed into it, and entries now held. */
void litryn_effect_cache_counts(const litryn_effect_cache *, size_t *hits, size_t *misses,
                                size_t *entries);

/* Why paint refused an effect, located: a problem only paint can see (an effect's content or its
 * pixels once text is set), at the option, as the graph's own are. */
typedef struct litryn_native_scene_refusal
{
    litryn_publishing_hint hint; /* NONE when paint refused nothing. */
    litryn_authored_origin origin;
} litryn_native_scene_refusal;

typedef struct litryn_native_scene_effects
{
    litryn_effect_cache *cache;
    /* Also rasterize each kept effect cold and refuse any byte that differs. */
    bool verify;
    /* Optional: filled when the scene is refused at an effect (LITRYN_ERROR_INVALID_ARGUMENT). */
    litryn_native_scene_refusal *refusal;
    /* The faces the document's stories are set in, which set a placed SVG's runs of text too;
     * without them a drawing holding a run is refused at its image. */
    litryn_font_opentype *fonts;
} litryn_native_scene_effects;

/* One text per graph story, in authored reading order, all produced for the
 * same nonreused publication and original Source/authored graph association.
 * This only assembles already-produced children; it cannot reset per-story
 * evaluation/composition budgets. The host must bound those producers together.
 * Owns detached combined queries and opaque ID maps, no duplicate Source/history.
 * Failure preserves *out and every child. Borrow inputs during construction;
 * afterward only the texts and their presentations must remain alive. Each used immutable
 * PNG is retained; the caller owns the original resource acquisition/memory cap.
 * Resources are resolved by exact encoded-byte digest, never array position.
 * Missing/ambiguous resources refuse. A build without the optional PNG provider
 * refuses image graphs; text/shape publications need no image resources. Kept effects are
 * optional (NULL: none). */
litryn_result litryn_native_scene_create(litryn_allocator, const litryn_source *,
                                         const litryn_authored_result *, const litryn_publishing *,
                                         litryn_u64 publication,
                                         const litryn_native_scene_text *texts, size_t count,
                                         litryn_raster_image *const *resources,
                                         size_t resource_count, litryn_native_scene_limits,
                                         const litryn_native_scene_effects *effects,
                                         litryn_native_scene **out);
/* Where each copy of a use of an artwork holding text written in text stands on the exact pages, in
 * the scene's order (each story's figures in line order, then its repeated rows'): the places the
 * graph builds that text with (litryn_publishing_occurrences.places). Borrowed while the scene
 * lives. */
void litryn_native_scene_text_places(const litryn_native_scene *,
                                     const litryn_publishing_text_place **items, size_t *count);
/* Whether these are the `count` places `given` but for those on pending pages, whose copies are
 * neither composed nor painted. */
bool litryn_native_scene_text_places_held(const litryn_native_scene *,
                                          const litryn_publishing_text_place *given, size_t count);
/* Each object written in text whose text wrap reaches a column of another text on its page, where
 * its own text stood it, story by story as written: the places the graph composes both texts beside
 * (litryn_publishing_occurrences.anchor_wraps). One standing where this scene's graph already
 * says is none of them. Borrowed while the scene lives. */
void litryn_native_scene_anchor_wraps(const litryn_native_scene *,
                                      const litryn_publishing_anchor_wrap **items, size_t *count);
void litryn_native_scene_destroy(litryn_native_scene *);
/* Install a story's current presentation in place of its retained one, whose display it must
 * match exactly. Nothing else in the scene changes: its pages and stops were already these. */
litryn_result litryn_native_scene_replace_child(litryn_native_scene *, const litryn_source *,
                                                const litryn_authored_result *,
                                                const litryn_publishing *, size_t story,
                                                const litryn_native_presentation *);
litryn_result litryn_native_scene_get(const litryn_native_scene *, litryn_native_scene_view *);
/* What presents a story; an empty one, without a frame, where it is not composed yet. */
litryn_result litryn_native_scene_child(const litryn_native_scene *, size_t story,
                                        const litryn_native_presentation **);
/* Where that story's own pages and frames stand in the publication; NULL for no such story. */
const litryn_text_stand *litryn_native_scene_stand(const litryn_native_scene *, size_t story);
/* Mapping grants no edit. The coordinator must recheck the original child's
 * current Source, target/semantic owner and private source-stop proof. Refuses
 * stale scene identities and noninteractive bridge/singleton slots atomically. */
litryn_result litryn_native_scene_stop(const litryn_native_scene *, litryn_inspection_identity,
                                       size_t global, litryn_native_scene_ref *);
/* Reverse one current native stop after child-local source proof. Bounded by
 * the scene's admitted cells; never synthesizes a stop for unplaced content. */
litryn_result litryn_native_scene_locate_stop(const litryn_native_scene *,
                                              litryn_inspection_identity, litryn_native_scene_ref,
                                              size_t *);
litryn_result litryn_native_scene_target(const litryn_native_scene *, litryn_inspection_identity,
                                         size_t global, litryn_native_scene_ref *);
litryn_result litryn_native_scene_component(const litryn_native_scene *, litryn_inspection_identity,
                                            size_t global, litryn_native_scene_ref *);
/* The number in the scene of the first target of the first story `owner` presents. */
litryn_result litryn_native_scene_first_target(const litryn_native_scene *,
                                               const litryn_native_presentation *owner,
                                               size_t *out);
/* `count` of its pages, ascending and none pending, each painted for the editor and handed over by
 * itself, in this scene's checked global line/cluster namespace and with no source markup
 * (litryn_text_svg_publication_pages, a painted page's number being its place among those listed;
 * litryn_page_body_make puts them together). */
litryn_result litryn_native_scene_svg_pages(const litryn_native_scene *, litryn_allocator,
                                            litryn_text_svg_limits, const size_t *pages,
                                            size_t count, litryn_text_svg_work *,
                                            litryn_text_svg_paging *);
/* What the editor's paint of each page follows from, by value and by the ids of its lines' chunks
 * (litryn_text_display_line_chunk), appended to `names` as bytes, page i's up to ends[i]. Two pages
 * of scenes of one session, painted in the same form (`glyph_runs`, litryn_text_svg_limits), whose
 * names are the same bytes have the same paint. A pending page's is that of an empty one of its
 * paper, like no other's; a page where a chunk has no id has none, and is like none. */
litryn_result litryn_native_scene_page_names(const litryn_native_scene *, litryn_allocator,
                                             bool glyph_runs, litryn_vector *names, size_t *ends);

/* What the editor's document says of the scene's pages beside their paint, borrowed for the
 * scene's life. */
typedef struct litryn_native_scene_sheets
{
    size_t count;
    const litryn_page_box *boxes;               /* One a page. */
    const litryn_text_svg_spread_page *spreads; /* One a page; NULL where none is in a spread. */
    const bool *pending;                        /* One a page; NULL where every page is exact. */
    const litryn_font_resources *fonts;         /* Its texts'; NULL without one. */
    litryn_u64 resources;                       /* What its sections name: the fonts, if any. */
} litryn_native_scene_sheets;

litryn_result litryn_native_scene_sheets_get(const litryn_native_scene *,
                                             litryn_native_scene_sheets *out);
/* One standalone SVG page, no pending one, including authored bleed, unchanged paper origin and
 * self-contained native outline/image resources. Same raw/preflight boundary. */
litryn_result litryn_native_scene_svg_page(const litryn_native_scene *, litryn_allocator,
                                           size_t page, litryn_text_svg_limits, litryn_vector *,
                                           litryn_text_svg_work *);
/* How many of a document's `pages` what reads them all takes next, `taken` read: few are held, and
 * what of the document is read again for each such part is read a bounded number of times. */
size_t litryn_native_scene_pages_step(size_t pages, size_t taken);

/* The scene's PDF, some pages at a time: begun, its pages added from the first to the last, ended,
 * and destroyed after all, whatever failed. No recomposition or trust decision: the exporting
 * coordinator must preflight overset and errors first. A scene with no pages is INVALID_ARGUMENT:
 * a PDF holds pages. With a time (seconds since 1970 UTC) it is PDF/X-4 (OUTPUT "PDF/X-4") made
 * then: refused (INVALID_ARGUMENT) where the document has what litryn_native_output_check finds.
 * The bytes are the same however the pages are divided. The scene it is begun with is the
 * document's, which lasts until it is destroyed: pages of it may be pending, with the graph it was
 * made from (NULL where none is). Each `_add` takes the next `count` pages from a scene of the same
 * revision in which they are exact, and lets that go. */
typedef struct litryn_native_scene_pdf_file litryn_native_scene_pdf_file;
litryn_result litryn_native_scene_pdf_begin(const litryn_native_scene *, const litryn_publishing *,
                                            litryn_allocator, const int64_t *pdfx_time,
                                            litryn_text_svg_limits,
                                            litryn_native_scene_pdf_file **);
litryn_result litryn_native_scene_pdf_add(litryn_native_scene_pdf_file *,
                                          const litryn_native_scene *, size_t count);
litryn_result litryn_native_scene_pdf_end(litryn_native_scene_pdf_file *, litryn_vector *,
                                          litryn_text_svg_work *);
void litryn_native_scene_pdf_destroy(litryn_native_scene_pdf_file *);

/* Why an output is refused, located where it has a place (an origin of the graph's source, empty
 * for none). */
typedef struct litryn_native_output_problem
{
    litryn_publishing_hint hint;
    litryn_authored_origin origin;
} litryn_native_output_problem;

/* What PDF/X-4 writes with a warning, never a refusal: each ICC profile of version 4.3 or 4.4
 * (icc.h, LITRYN_PUBLISHING_WARNING_PDFX_ICC_VERSION): the output intent at its option, an image's
 * own at its \\image, and a placed page's at its \\image, once a version; `version` is the
 * profile's header's (a placed page's 0x04300000 or 0x04400000). */
typedef struct litryn_native_pdfx_warning
{
    litryn_publishing_warning warning;
    uint32_t version;
} litryn_native_pdfx_warning;

/* What keeps a document from an output, gathered as its pages are written: begun with the
 * document's scene and graph (borrowed until its end), told each scene pages are taken from, and
 * ended. Then problems (litryn_native_output_problem) is empty when the output may be made and
 * otherwise names every reason, with warnings (litryn_native_pdfx_warning) beside.
 *
 * Every output: each declared face whose licence lets none carry its outlines
 * (litryn_font_embedding RESTRICTED, read from its file by the graph) and whose glyphs the scenes
 * draw, in declaration order, LITRYN_PUBLISHING_HINT_FONT_EMBEDDING at its \\font, a library's face
 * at its \\use. A face whose file's SHA-256 is one of the `licensed_count` digests at `licensed`
 * (32 bytes each), a licence to embed it the person running the host holds (LANGUAGE "Fonts"), is
 * admitted.
 *
 * PDF/X-4 (`x4`): also what it cannot take (a hint of LITRYN_PUBLISHING_HINT_PDFX_*). Each picture
 * is judged once by its file, a placed PDF by its file, page and box (pdf.h,
 * litryn_pdf_page_pdfx). */
typedef struct litryn_native_output_check
{
    litryn_allocator allocator;
    litryn_publishing_view document;
    const unsigned char *licensed;
    size_t licensed_count;
    bool x4, restricted;           /* A face is that none may embed. */
    litryn_vector faces, pictures; /* Drawn, ascending; judged. */
    litryn_vector problems, warnings;
} litryn_native_output_check;

/* One whose `_begin` failed needs no release. */
litryn_result litryn_native_output_check_begin(litryn_native_output_check *,
                                               const litryn_native_scene *,
                                               const litryn_publishing *, litryn_allocator, bool x4,
                                               const unsigned char *licensed,
                                               size_t licensed_count);
litryn_result litryn_native_output_check_pages(litryn_native_output_check *,
                                               const litryn_native_scene *, size_t first,
                                               size_t count);
litryn_result litryn_native_output_check_end(litryn_native_output_check *);
void litryn_native_output_check_release(litryn_native_output_check *);

/* Original Source/graph binding is checked just as for canonical facts. Failure
 * preserves output. Resources/style references were checked during production;
 * this query does not acquire resources, evaluate, compose or change policy. */
/* Whether what this scene composed has a problem, which preflight then reports: one its texts
 * hold, or its semantic index lists, the evaluated one where calls ran. A scene not told has its
 * graph's index's. */
void litryn_native_scene_problem(litryn_native_scene *, bool stands);
litryn_result litryn_native_scene_preflight(const litryn_native_scene *, const litryn_source *,
                                            const litryn_authored_result *,
                                            const litryn_publishing *, litryn_native_preflight *);
/* Adds what a scene of the same composition tells which composed other pages: a repeated text's
 * copy that its page has no room for, which a scene where that page is pending cannot tell. */
litryn_result litryn_native_preflight_add(litryn_native_preflight *, const litryn_native_scene *);
/* Frees a preflight report's per-story flags; the counts stay. Idempotent. */
void litryn_native_preflight_release(litryn_native_preflight *);

litryn_result litryn_native_scene_explain(const litryn_native_scene *, const litryn_source *,
                                          const litryn_authored_result *, const litryn_publishing *,
                                          unsigned flow_outcome, size_t flow_failed,
                                          litryn_vector *out);
/* Canonical layout-facts v1, not an editing capability or wire ABI. Requires the
 * original Source/authored owners alive and current for graph/story binding. Encodes fixed
 * little-endian u64 fields, exact semantic IDs/resources, page/frame/line membership and native
 * geometry. Excludes source offsets, publication/evaluation/resource namespace tokens, timing,
 * allocator state and permission mappings. Font bytes are included once with face identity; a
 * consumer may digest the bounded result with its profile. Output is detached. No
 * shaping/evaluation/layout or cache mutation. Failure preserves *out and releases all temporary
 * storage. cap bounds output bytes; vector capacity also uses the caller allocator quota. */
litryn_result litryn_native_scene_facts(const litryn_native_scene *, const litryn_source *,
                                        const litryn_authored_result *, const litryn_publishing *,
                                        litryn_allocator, size_t cap, litryn_vector *out);

/* An artwork named by a figure's resource or drawn from a picture's spelling. SIZE_MAX
 * when the current publication holds no such artwork. */
size_t litryn_native_artwork_index(const litryn_publishing_view *, const char *resource);

/* Where a figure of a presentation, whose display this is, paints its box's top left, in the
 * coordinates of the frame it stands in, as paint places it (its nudge included); INVALID_ARGUMENT
 * for one in a turned table cell, which turns with its line. */
litryn_result litryn_native_figure_top_left(const litryn_native_figure *figure,
                                            const litryn_text_display_view *display,
                                            litryn_layout_unit *out_x, litryn_layout_unit *out_y);

/* Effective resolution of a raster image in its shown orientation, before
 * clipping, through every enclosing transform. rect is left, top, right, bottom. */
void litryn_native_image_resolution(const litryn_affine *map, const litryn_layout_unit rect[4],
                                    const uint32_t pixels[2], uint32_t ppi[2]);

/* One PNG or JPEG painted in a scene, in paint order (not an effect's pixels, a placed PDF page
 * or SVG, or a picture inside a mask): its file's digest, its page, whether it is left out of
 * output (a non-printing layer), and its effective resolution as placed, in pixels per inch along
 * the picture's shown width and height through every enclosing group's map, rounded down. */
typedef struct litryn_native_image_use
{
    unsigned char digest[32];
    size_t page;
    /* Its paint record's source: graphic_count + i for the graph's image i (a page tree's
     * \image), another number for a figure's picture. */
    size_t source;
    bool omitted;
    uint32_t ppi[2];
} litryn_native_image_use;

/* Adds those on pages [first, first + count) to *out (a vector of litryn_native_image_use, or
 * zero-filled), which a failure may leave with some. Reads the scene only. */
litryn_result litryn_native_scene_image_uses(const litryn_native_scene *, litryn_allocator,
                                             size_t first, size_t count, litryn_vector *out);
/* The faces every story's glyphs are drawn in, each once, ascending, by their values without a role
 * in the text (litryn_font_face_outlines): a variable face's instances in use, read from the scene
 * alone. Adds them to *faces (a vector of litryn_u64 so made, or zero-filled), which a failure may
 * leave with some. */
litryn_result litryn_native_scene_face_uses(const litryn_native_scene *, litryn_allocator,
                                            litryn_vector *faces);
#endif
