#include "inspection_abi.h"
#include "native_inspection_packet.h"
#include "native_pointer.h"
#include <emscripten/em_macros.h>
#include <limits.h>
#include <string.h>

/* One module instance serves a session's publications, each a generation of the reader
 * (OUTPUT, loads of changed runs). Every query names the generation its caller was given
 * and refuses before reading unless that generation is live: a retired or failed generation is
 * never live again, since generation numbers only increase. A retired publication's records stay
 * as the base the next publication loads its changed pages from, answering no query, until that
 * load succeeds or another retirement replaces it. The portable implementation has no global
 * state; these are the host's. */
typedef struct reader
{
    litryn_inspection_identity identity;
    litryn_native_edit_hit edit_hit;
    unsigned generation; /* Zero: this entry is free. */
    litryn_native_inspection *view;
    litryn_native_edit *edit;
    /* Query scratch and results, sized at load to what a query can return: every region of this
     * inspection, or as many components as its regions name (DEVELOPMENT "No artificial limits": no
     * fixed table). */
    size_t *scratch, *output;
    size_t capacity;
    size_t count, visits;
    size_t unit_end;       /* The last unit query's end stop, beside edit_hit's start. */
    litryn_vector patches; /* litryn_native_edit_patch: the last highlight query's. */
    /* A publication packet's runs, for the next load to take from; NULL for a flat one. */
    litryn_packet_runs *runs;
    litryn_inspection_hit hit;
    bool retired; /* Kept only as a base: no query reads it. */
} reader;

/* The live generations: the displayed publication's, a candidate staged beside it, and room for a
 * verify import. A load beyond them refuses. */
#define READERS 4u
static reader readers[READERS];
static unsigned last_generation;

/* The generation's entry, live or kept as a base. */
static reader *entry_of(unsigned generation)
{
    for (unsigned k = 0; generation && k < READERS; ++k)
    {
        if (readers[k].generation == generation)
        {
            return &readers[k];
        }
    }
    return NULL;
}

/* The live generation's reader, the only one a query reads. */
static reader *reader_of(unsigned generation)
{
    reader *r = entry_of(generation);
    return r && !r->retired ? r : NULL;
}

static void reader_free(reader *r)
{
    litryn_native_edit_destroy(r->edit);
    litryn_native_inspection_destroy(r->view);
    litryn_packet_runs_destroy(r->runs);
    litryn_vector_destroy(&r->patches);
    if (r->scratch)
    {
        litryn_deallocate(litryn_allocator_system(), r->scratch, 2 * r->capacity * sizeof(size_t),
                          _Alignof(size_t));
    }
    *r = (reader){0};
}

/* Indexes only user actions read wait for their first query (OUTPUT, loads of changed runs). */
static const litryn_inspection_limits deferred = {SIZE_MAX, SIZE_MAX, 8000000, 1000,
                                                  SIZE_MAX, true,     true,    0};

/* A free entry, or NULL when four generations are live or the numbers are spent. A base kept
 * from a retired generation, other than `keep`, gives way when no entry is free. */
static reader *free_reader(const reader *keep)
{
    for (unsigned k = 0; last_generation < UINT_MAX && k < READERS; ++k)
    {
        if (!readers[k].generation)
        {
            return &readers[k];
        }
    }
    for (unsigned k = 0; last_generation < UINT_MAX && k < READERS; ++k)
    {
        if (readers[k].retired && &readers[k] != keep)
        {
            reader_free(&readers[k]);
            return &readers[k];
        }
    }
    return NULL;
}

/* Makes decoded owners the next generation in r; on failure they are destroyed. */
static litryn_result install(reader *r, litryn_native_inspection *v, litryn_native_edit *edit,
                             litryn_packet_runs *runs)
{
    litryn_inspection_view d;
    litryn_inspection_work w;
    litryn_result s = litryn_native_inspection_get(v, &d, &w);
    const size_t capacity =
        (d.region_count > d.contributor_count ? d.region_count : d.contributor_count) + 1;
    litryn_vector patches = {0};
    s = s == LITRYN_OK ? litryn_vector_init(&patches, litryn_allocator_system(),
                                            sizeof(litryn_native_edit_patch),
                                            _Alignof(litryn_native_edit_patch))
                       : s;
    size_t *scratch = NULL;
    if (s == LITRYN_OK && (capacity > SIZE_MAX / 2 / sizeof(size_t) ||
                           litryn_allocate(litryn_allocator_system(), 2 * capacity * sizeof(size_t),
                                           _Alignof(size_t), (void **)&scratch) != LITRYN_OK))
    {
        s = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (s != LITRYN_OK)
    {
        litryn_native_inspection_destroy(v);
        litryn_native_edit_destroy(edit);
        litryn_packet_runs_destroy(runs);
        return s;
    }
    *r = (reader){.generation = ++last_generation,
                  .view = v,
                  .edit = edit,
                  .identity = d.identity,
                  .scratch = scratch,
                  .output = scratch + capacity,
                  .capacity = capacity,
                  .patches = patches,
                  .runs = runs};
    return LITRYN_OK;
}

/* Loads a packet as a new generation, leaving every live one as it was: on success
 * litryn_inspection_generation names it. With a `base`, a generation live or kept as one, taken[i]
 * names the base's run of lines that had the very same units as run i of this publication packet
 * (the caller proves it by their digests), whose bytes are left out; SIZE_MAX: they are there.
 * Without one (zero, and no map) every run's are. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_inspection_load(const unsigned char *bytes, size_t length,
                                                          unsigned base, const size_t *taken,
                                                          size_t run_count)
{
    reader *b = entry_of(base);
    if (base && (!b || !b->runs || !b->edit))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool publication = litryn_native_inspection_is_segmented(bytes, length);
    if (!publication && (b || taken))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reader *r = free_reader(b); /* Not the base itself, which this load reads. */
    if (!r)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_packet_base from = {b ? b->view : NULL, b ? b->edit : NULL, b ? b->runs : NULL};
    litryn_native_inspection *v = NULL;
    litryn_native_edit *edit = NULL;
    litryn_packet_runs *runs = NULL;
    const litryn_result s =
        publication ? litryn_native_inspection_read(litryn_allocator_system(), bytes, length,
                                                    b ? &from : NULL, taken, run_count, SIZE_MAX,
                                                    deferred, &v, &edit, &runs)
                    : litryn_native_inspection_decode(litryn_allocator_system(), bytes, length,
                                                      SIZE_MAX, deferred, &v, &edit);
    const litryn_result installed = s == LITRYN_OK ? install(r, v, edit, runs) : s;
    if (installed == LITRYN_OK && b && b->retired)
    {
        reader_free(b); /* The new generation is the next base. */
    }
    return installed;
}

/* Whether two live generations hold the same records: their flat encodings are equal byte for
 * byte (the verify route's comparison of a load of changed runs with a complete one). */
EMSCRIPTEN_KEEPALIVE int litryn_inspection_same(unsigned a, unsigned b)
{
    const reader *x = reader_of(a);
    const reader *y = reader_of(b);
    if (!x || !y)
    {
        return 0;
    }
    litryn_vector one = {0};
    litryn_vector two = {0};
    const bool same = litryn_native_inspection_encode(litryn_allocator_system(), x->view, x->edit,
                                                      SIZE_MAX, &one) == LITRYN_OK &&
                      litryn_native_inspection_encode(litryn_allocator_system(), y->view, y->edit,
                                                      SIZE_MAX, &two) == LITRYN_OK &&
                      one.length == two.length && !memcmp(one.data, two.data, one.length);
    litryn_vector_destroy(&one);
    litryn_vector_destroy(&two);
    return same ? 1 : 0;
}

/* The generation the last successful load made; zero before any. */
EMSCRIPTEN_KEEPALIVE unsigned litryn_inspection_generation(void)
{
    return last_generation;
}

/* Retires a generation: its queries refuse from now on, as do those naming any number that is not
 * live. A publication packet's records stay as the base of the next load of changed runs (one base:
 * an earlier retired one is freed); any other is freed. */
EMSCRIPTEN_KEEPALIVE void litryn_inspection_retire(unsigned generation)
{
    reader *r = reader_of(generation);
    if (!r)
    {
        return;
    }
    if (!r->runs || !r->edit)
    {
        reader_free(r);
        return;
    }
    for (unsigned k = 0; k < READERS; ++k)
    {
        if (readers[k].retired)
        {
            reader_free(&readers[k]);
        }
    }
    r->retired = true;
}

EMSCRIPTEN_KEEPALIVE litryn_result litryn_inspection_point(unsigned generation, size_t page,
                                                           double x, double y)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->view)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    litryn_i64 nx;
    litryn_i64 ny;
    litryn_result s = litryn_native_inspection_coordinate(x, &nx);
    if (s == LITRYN_OK)
    {
        s = litryn_native_inspection_coordinate(y, &ny);
    }
    litryn_inspection_hit hit;
    if (s == LITRYN_OK)
    {
        s = litryn_native_inspection_prepare(rd->view);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_native_inspection_hit(rd->view, rd->identity, page, nx, ny,
                                         (litryn_inspection_scratch){rd->scratch, rd->capacity},
                                         rd->output, rd->capacity, &hit);
    }
    if (s == LITRYN_OK)
    {
        rd->count = hit.count;
        rd->visits = hit.visits;
        rd->hit = hit;
    }
    return s;
}

/* The regions of components [component, end) on pages [page, page_end). */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_inspection_select(unsigned generation, size_t component,
                                                            size_t end, size_t page,
                                                            size_t page_end)
{
    reader *rd = reader_of(generation);
    return rd && rd->view ? litryn_native_inspection_coverage(
                                rd->view, rd->identity, component, end, page, page_end,
                                (litryn_inspection_scratch){rd->scratch, rd->capacity}, rd->output,
                                rd->capacity, &rd->count, &rd->visits)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The components a page shows. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_inspection_page_components(unsigned generation,
                                                                     size_t page)
{
    reader *rd = reader_of(generation);
    return rd && rd->view ? litryn_native_inspection_page_components(
                                rd->view, rd->identity, page,
                                (litryn_inspection_scratch){rd->scratch, rd->capacity}, rd->output,
                                rd->capacity, &rd->count, &rd->visits)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The regions of a page that say a character stands in there. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_inspection_page_stand_ins(unsigned generation,
                                                                    size_t page)
{
    reader *rd = reader_of(generation);
    return rd && rd->view ? litryn_native_inspection_stand_ins(
                                rd->view, rd->identity, page,
                                (litryn_inspection_scratch){rd->scratch, rd->capacity}, rd->output,
                                rd->capacity, &rd->count, &rd->visits)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
}

EMSCRIPTEN_KEEPALIVE size_t litryn_inspection_count(unsigned generation)
{
    reader *rd = reader_of(generation);
    return rd && rd->view ? rd->count : 0;
}

EMSCRIPTEN_KEEPALIVE size_t litryn_inspection_value(unsigned generation, size_t i)
{
    reader *rd = reader_of(generation);
    return rd && rd->view && i < rd->count ? rd->output[i] : SIZE_MAX;
}

EMSCRIPTEN_KEEPALIVE size_t litryn_inspection_visits(unsigned generation)
{
    reader *rd = reader_of(generation);
    return rd && rd->view ? rd->visits : 0;
}

EMSCRIPTEN_KEEPALIVE litryn_u64 litryn_inspection_identity_field(unsigned generation, unsigned i)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->view)
    {
        return 0;
    }
    const litryn_inspection_identity d = rd->identity;
    switch (i)
    {
        case 0:
            return d.frame;
        case 1:
            return d.resources;
        case 2:
            return d.evaluation;
        case 3:
            return d.source;
        case 4:
            return d.revision;
        case 5:
            return d.source_length;
        default:
            return 0;
    }
}

/* Read native rectangle fields exactly; no DOM bounds substitute for these. */
EMSCRIPTEN_KEEPALIVE litryn_i64 litryn_inspection_region_field(unsigned generation, size_t i,
                                                               unsigned field)
{
    reader *rd = reader_of(generation);
    litryn_inspection_view d;
    litryn_inspection_work w;
    if (!rd || !rd->view || litryn_native_inspection_get(rd->view, &d, &w) != LITRYN_OK ||
        i >= d.region_count)
    {
        return 0;
    }
    litryn_inspection_region r;
    if (litryn_native_inspection_region(rd->view, i, &r) != LITRYN_OK)
    {
        return 0;
    }
    switch (field)
    {
        case 0:
            return r.left;
        case 1:
            return r.top;
        case 2:
            return r.right;
        case 3:
            return r.bottom;
        case 4:
            return (litryn_i64)r.page;
        case 5:
            return (litryn_i64)r.line;
        case 6:
            return r.cluster == SIZE_MAX ? -1 : (litryn_i64)r.cluster;
        case 7:
            return r.kind;
        case 8:
            return r.ordinary || r.contributor_count > 1;
        case 9:
        {
            size_t page = r.page;
            litryn_line_box box;
            return d.framed && litryn_native_inspection_line_box(rd->view, r.line, &page, &box) ==
                                   LITRYN_OK
                       ? (litryn_i64)box.frame
                       : -1;
        }
        default:
            return 0;
    }
}

EMSCRIPTEN_KEEPALIVE litryn_i64 litryn_inspection_page_field(unsigned generation, size_t page,
                                                             unsigned field)
{
    reader *rd = reader_of(generation);
    litryn_inspection_region r;
    bool present;
    if (!rd || !rd->view ||
        litryn_native_inspection_page_bounds(rd->view, rd->identity, page, &r, &present) !=
            LITRYN_OK)
    {
        return 0;
    }
    switch (field)
    {
        case 0:
            return r.left;
        case 1:
            return r.top;
        case 2:
            return r.right;
        case 3:
            return r.bottom;
        case 4:
            return present;
        default:
            return 0;
    }
}

EMSCRIPTEN_KEEPALIVE litryn_i64 litryn_inspection_page_box_field(unsigned generation, size_t page,
                                                                 unsigned field)
{
    reader *rd = reader_of(generation);
    litryn_inspection_view d;
    litryn_inspection_work w;
    if (!rd || !rd->view || litryn_native_inspection_get(rd->view, &d, &w) != LITRYN_OK ||
        page >= d.pages)
    {
        return -1;
    }
    const litryn_page_box *p = &d.page_boxes[page];
    switch (field)
    {
        case 0:
            return p->paper_width;
        case 1:
            return p->paper_height;
        case 2:
            return p->body_left;
        case 3:
            return p->body_top;
        case 4:
            return p->body_right;
        case 5:
            return p->body_bottom;
        case 6:
            return p->consumed_flow_extent;
        case 7:
            return (p->source_page ? 1 : 0) | (p->blank ? 2 : 0) | (p->overfull ? 4 : 0);
        default:
            return -1;
    }
}

EMSCRIPTEN_KEEPALIVE size_t litryn_inspection_hit_field(unsigned generation, unsigned field)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->view)
    {
        return SIZE_MAX;
    }
    switch (field)
    {
        case 0:
            return rd->hit.first_region;
        case 1:
            return rd->hit.region_count;
        case 2:
            return rd->hit.ordinary;
        case 3:
            return rd->hit.layout_generated;
        case 4:
            return (size_t)rd->hit.edit_state;
        case 5:
            return rd->hit.edit_target;
        default:
            return SIZE_MAX;
    }
}

EMSCRIPTEN_KEEPALIVE size_t litryn_inspection_count_field(unsigned generation, unsigned field)
{
    reader *rd = reader_of(generation);
    litryn_inspection_view d;
    litryn_inspection_work w;
    if (!rd || !rd->view || litryn_native_inspection_get(rd->view, &d, &w) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    switch (field)
    {
        case 0:
            return d.pages;
        case 1:
            return d.lines;
        case 2:
            return d.clusters;
        case 3:
            return d.component_count;
        case 4:
            return d.region_count;
        case 5:
            return d.edit_target_count;
        default:
            return SIZE_MAX;
    }
}

EMSCRIPTEN_KEEPALIVE unsigned litryn_inspection_abi_version(void)
{
    return LITRYN_INSPECTION_ABI;
}

static litryn_native_pointer pointer_of(const reader *rd)
{
    return (litryn_native_pointer){.view = rd->view,
                                   .edit = rd->edit,
                                   .identity = rd->identity,
                                   .scratch = {rd->scratch, rd->capacity},
                                   .components = rd->output,
                                   .capacity = rd->capacity};
}

/* What a pointer's query reads, made where it is not yet. */
static litryn_result pointer_prepare(reader *rd)
{
    const litryn_result s = litryn_native_inspection_prepare(rd->view);
    return s == LITRYN_OK ? litryn_native_edit_prepare(rd->edit, true, false) : s;
}

static litryn_result edit_point(reader *rd, litryn_native_point at, double x, double y)
{
    if (!rd || !rd->view || !rd->edit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_pointer pointer = pointer_of(rd);
    litryn_native_pointed found;
    litryn_result s = litryn_native_inspection_coordinate(x, &at.x);
    s = s == LITRYN_OK ? litryn_native_inspection_coordinate(y, &at.y) : s;
    s = s == LITRYN_OK ? pointer_prepare(rd) : s;
    s = s == LITRYN_OK ? litryn_native_pointer_find(&pointer, at, &found) : s;
    if (s == LITRYN_OK)
    {
        rd->count = found.hit.count;
        rd->hit = found.hit;
        rd->edit_hit = found.caret;
        rd->visits = found.work;
    }
    return s;
}

/* Exact hit remains available to inspection consumers and independent C parity
 * oracles. Pointer routing additionally admits blank-paper proximity. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_point(unsigned generation, size_t page, double x,
                                                     double y)
{
    const litryn_native_point at = {.page = page, .frame = SIZE_MAX, .within = SIZE_MAX};
    return edit_point(reader_of(generation), at, x, y);
}

/* Pointer routing: over a page, or inside one of its frames (`frame`, SIZE_MAX none) at a point
 * already mapped to its local coordinates; for a selection made in the text of stop `within`
 * (SIZE_MAX none), that text's places alone. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_pointer(unsigned generation, size_t frame,
                                                       size_t page, double x, double y,
                                                       size_t within)
{
    const litryn_native_point at = {
        .page = page, .frame = frame, .nearest = true, .within = within};
    return edit_point(reader_of(generation), at, x, y);
}

EMSCRIPTEN_KEEPALIVE unsigned litryn_edit_outcome(unsigned generation)
{
    reader *rd = reader_of(generation);
    return rd && rd->edit ? (unsigned)rd->edit_hit.outcome : 0;
}

EMSCRIPTEN_KEEPALIVE size_t litryn_edit_stop(unsigned generation)
{
    reader *rd = reader_of(generation);
    return rd && rd->edit ? rd->edit_hit.stop.id : SIZE_MAX;
}

/* The range from ANCHOR toward FOCUS, which stays in the anchor's text
 * (litryn_native_pointer_focus): the focus taken is litryn_edit_stop's. It refuses where the
 * focus's page shows none of that text. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_range(unsigned generation, size_t anchor,
                                                     size_t focus)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->view || !rd->edit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_pointer pointer = pointer_of(rd);
    litryn_native_edit_hit taken = {0};
    litryn_result result =
        litryn_native_edit_same_text(rd->edit, anchor, focus) ? LITRYN_OK : pointer_prepare(rd);
    result =
        result == LITRYN_OK ? litryn_native_pointer_focus(&pointer, anchor, focus, &taken) : result;
    result = result == LITRYN_OK && taken.outcome != LITRYN_NATIVE_EDIT_CARET
                 ? LITRYN_ERROR_INVALID_ARGUMENT
                 : result;
    if (result != LITRYN_OK)
    {
        return result;
    }
    rd->edit_hit = taken;
    result =
        litryn_native_edit_range_stands(rd->edit, rd->identity, anchor, taken.stop.id, &rd->visits);
    rd->visits += result == LITRYN_OK ? taken.visits : 0;
    return result;
}

/* What a range litryn_edit_range took covers on one page, as litryn_edit_patch_count and
 * litryn_edit_patch_field give it until the next such query. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_highlight(unsigned generation, size_t anchor,
                                                         size_t focus, size_t page)
{
    reader *rd = reader_of(generation);
    return rd && rd->edit ? litryn_native_edit_highlight(rd->edit, rd->identity, anchor, focus,
                                                         page, &rd->patches, &rd->visits)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
}

EMSCRIPTEN_KEEPALIVE size_t litryn_edit_patch_count(unsigned generation)
{
    const reader *rd = reader_of(generation);
    return rd ? rd->patches.length : 0;
}

/* 0 to 7: patch i's corners, x and y of each (litryn_native_edit_patch). 8: its frame; all ones
 * without one. 9: 1 for a turned cell's. */
EMSCRIPTEN_KEEPALIVE litryn_u64 litryn_edit_patch_field(unsigned generation, size_t i,
                                                        unsigned field)
{
    const reader *rd = reader_of(generation);
    if (!rd || i >= rd->patches.length || field > 9)
    {
        return UINT64_MAX;
    }
    const litryn_native_edit_patch *p = (const litryn_native_edit_patch *)rd->patches.data + i;
    return field < 8    ? (litryn_u64)p->corners[field]
           : field == 9 ? p->bent
                        : (p->frame == SIZE_MAX ? UINT64_MAX : p->frame);
}

EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_adjacent(unsigned generation, size_t stop,
                                                        unsigned next)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || next > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result =
        litryn_native_edit_adjacent(rd->edit, rd->identity, stop, next != 0, &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_move(unsigned generation, size_t stop,
                                                    unsigned direction, litryn_i64 preferred_x)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || direction > LITRYN_NATIVE_EDIT_DOWN)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_prepare(rd->edit, false, true);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_native_edit_move(rd->edit, rd->identity, stop,
                                     (litryn_native_edit_direction)direction, preferred_x,
                                     &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_word_move(unsigned generation, size_t stop,
                                                         unsigned direction)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || direction > LITRYN_NATIVE_EDIT_WORD_FORWARD)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_prepare(rd->edit, false, true);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_native_edit_word_move(
        rd->edit, rd->identity, stop, (litryn_native_edit_word_direction)direction, &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

/* Home (end 0) and End (end 1): the first or last caret position of the stop's line. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_line_edge(unsigned generation, size_t stop,
                                                         unsigned end)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || end > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_prepare(rd->edit, false, true);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_native_edit_line_edge(rd->edit, rd->identity, stop, end != 0, &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

/* The word (unit 0), sentence (1) or paragraph (2) holding the stop's text cell: its start stop
 * is the hit (litryn_edit_stop), its end litryn_edit_unit_end. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_unit(unsigned generation, size_t stop, unsigned unit)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || unit > LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_edit_hit end;
    litryn_result result = litryn_native_edit_unit_range(
        rd->edit, rd->identity, stop, (litryn_native_edit_unit)unit, &rd->edit_hit, &end);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
        rd->unit_end = end.outcome == LITRYN_NATIVE_EDIT_CARET ? end.stop.id : SIZE_MAX;
    }
    return result;
}

/* Ctrl+Down (forward 1) and Ctrl+Up: the start of the next paragraph or the text's end, or the
 * start of this one or the one before (litryn_native_edit_paragraph_step). */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_paragraph_step(unsigned generation, size_t stop,
                                                              unsigned forward)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || forward > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_prepare(rd->edit, false, true);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_native_edit_paragraph_step(rd->edit, rd->identity, stop, forward != 0,
                                               &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

/* Ctrl+Home (end 0) and Ctrl+End (end 1): the first or last caret position of the stop's text. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_text_edge(unsigned generation, size_t stop,
                                                         unsigned end)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || end > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_prepare(rd->edit, false, true);
    if (result != LITRYN_OK)
    {
        return result;
    }
    result = litryn_native_edit_text_edge(rd->edit, rd->identity, stop, end != 0, &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

/* The stop of a target at a logical position, after it where it has that side. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_target_place(unsigned generation, size_t target,
                                                            size_t logical, unsigned after)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || after > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_target_place(rd->edit, rd->identity, target, logical,
                                                           after != 0, &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

/* The stop at a place another publication of the same text named: text position `logical` of
 * `target`, after its character (1) or before it (0), on `page`. */
EMSCRIPTEN_KEEPALIVE litryn_result litryn_edit_stop_find(unsigned generation, size_t target,
                                                         size_t logical, unsigned after,
                                                         size_t page)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit || after > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result result = litryn_native_edit_stop_find(rd->edit, rd->identity, target, logical,
                                                        after != 0, page, &rd->edit_hit);
    if (result == LITRYN_OK)
    {
        rd->visits = rd->edit_hit.visits;
    }
    return result;
}

EMSCRIPTEN_KEEPALIVE size_t litryn_edit_unit_end(unsigned generation)
{
    reader *rd = reader_of(generation);
    return rd && rd->edit ? rd->unit_end : SIZE_MAX;
}

EMSCRIPTEN_KEEPALIVE litryn_u64 litryn_edit_stop_field(unsigned generation, size_t stop,
                                                       unsigned field)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit)
    {
        return UINT64_MAX;
    }
    litryn_native_edit_stop s;
    if (litryn_native_edit_stop_get(rd->edit, rd->identity, stop, &s) != LITRYN_OK)
    {
        return UINT64_MAX;
    }
    switch (field)
    {
        case 0:
            return s.target;
        case 1:
            return s.page;
        case 2:
            return s.line;
        case 3:
            return s.cluster == SIZE_MAX ? UINT64_MAX : s.cluster;
        case 4:
            return (litryn_u64)s.x;
        case 5:
            return (litryn_u64)s.top;
        case 6:
            return (litryn_u64)s.bottom;
        case 7:
            return s.logical;
        case 8:
            return s.after ? 1u : 0u;
        case 9:
        {
            size_t page = s.page;
            litryn_line_box box;
            return litryn_native_edit_line_box(rd->edit, s.line, &page, &box) == LITRYN_OK
                       ? box.frame
                       : UINT64_MAX;
        }
        case 10:
        case 11:
        case 12:
        case 13:
        {
            /* Where its caret stands on the page: x0, y0, x1, y1, turned with its cell's glyphs
             * on a turned line. */
            litryn_i64 ends[4];
            return litryn_native_edit_stop_ends(rd->edit, rd->identity, stop, ends) == LITRYN_OK
                       ? (litryn_u64)ends[field - 10]
                       : UINT64_MAX;
        }
        case 14:
            return litryn_native_edit_target_group(rd->edit, s.target);
        default:
            return UINT64_MAX;
    }
}

EMSCRIPTEN_KEEPALIVE size_t litryn_edit_stop_count(unsigned generation)
{
    reader *rd = reader_of(generation);
    if (!rd || !rd->edit)
    {
        return 0;
    }
    litryn_native_edit_view d;
    return litryn_native_edit_get(rd->edit, &d) == LITRYN_OK ? d.count * 2 : 0;
}
