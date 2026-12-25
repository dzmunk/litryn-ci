#include "line_geometry.h"
#include "chunk_driver.h"
#include <litryn/vector.h>
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* A result is a driver sequence (chunk_driver.h) of one chunk per paragraph, counting its lines,
 * its fragments and itself: a paragraph's bases, the numbers of its first line and fragment and
 * its own, are sums over the chunks before it, found in time logarithmic in the paragraphs. */
enum
{
    SPACE_LINES,
    SPACE_FRAGMENTS,
    SPACE_PARAGRAPHS
};

typedef struct paragraph_record paragraph_record;

/* Paragraph records made together, stable where they stand. */
typedef struct record_block
{
    struct record_block *next;
    size_t capacity, used;
    paragraph_record *records;
} record_block;

/* The records one build made, numbered as it numbered them: its paragraphs, lines, fragments and
 * each paragraph's strut, as the callback gave it. Held by each of its paragraph records a
 * sequence holds. */
struct litryn_line_geometry_chunk
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector paragraphs, lines, fragments, struts;
    record_block *blocks;
};

/* A paragraph chunk's record: where its records are in the chunk that made them, and the numbers
 * that build gave its first line, itself, its first fragment and that fragment's measurement
 * fragment, from which the view's are reached by the differences of its bases now. */
struct paragraph_record
{
    const litryn_line_geometry_chunk *chunk;
    size_t at, line_at, fragment_at, line_count, fragment_count;
    size_t line, paragraph, fragment, measurement;
};

struct litryn_line_geometry_result
{
    litryn_allocator allocator;
    const litryn_margin_protrusion_result *protrusion;
    /* The composition the lines are of: a paragraph's input paragraph and measurement fragments
     * are read from it. Borrowed with the lower chain. */
    litryn_line_compose_view composed;
    litryn_driver_sequence *paragraphs;
    size_t line_count, fragment_count;
    /* The chunk of a build that made every paragraph, as numbered here; NULL otherwise. */
    const litryn_line_geometry_chunk *flat;
    litryn_u64 origin;     /* Its composition's (litryn_line_compose_patch), zero for none. */
    litryn_u64 identities; /* The last paragraph chunk identity given in its builds' line. */
    /* The result its paragraphs were walked from, NULL when every one was made, and the identities
     * of that result's paragraphs the walk named (litryn_line_geometry_walk). */
    const litryn_line_geometry_result *from;
    litryn_vector named;
};

typedef struct builder
{
    const litryn_line_geometry_request *request;
    litryn_line_geometry_result *result;
    litryn_line_geometry_chunk *chunk; /* This build's records; NULL when measuring. */
    litryn_line_geometry_report report;
    litryn_margin_protrusion_view protrusion;
    litryn_line_compose_view composed;
    litryn_typesetting_view typesetting;
    /* The last metrics asked and their run: a run of the same identity (same_identity) asks the
     * same request of a deterministic callback, so it takes them. */
    const litryn_line_compose_run *asked;
    litryn_line_geometry_font_metrics answer;
    /* The last leading taken of a text's size, whose text asks the same again (text_leading). */
    litryn_quantity_length led, led_size;
    bool led_capitals;
    litryn_layout_unit lead[2];
    /* What this build numbers a fragment the chunk holds at offset k: k + fragment_shift. */
    size_t fragment_shift;
    /* With a previous result its composition's patch kept: its paragraphs [0, front) are this
     * one's in place, those from tail this one's from tail + moved, and those between made
     * again. */
    const litryn_driver_sequence *walked;
    size_t front, tail, moved;
    size_t made_lines, made_fragments;
    litryn_line_compose_patch patch;
} builder;

static void chunk_release(const litryn_line_geometry_chunk *c)
{
    litryn_line_geometry_chunk *m = (litryn_line_geometry_chunk *)(void *)c;
    if (m && !--m->references)
    {
        for (record_block *k = m->blocks; k;)
        {
            record_block *next = k->next;
            litryn_deallocate(m->allocator, k->records, k->capacity * sizeof(paragraph_record),
                              _Alignof(paragraph_record));
            litryn_deallocate(m->allocator, k, sizeof(*k), _Alignof(record_block));
            k = next;
        }
        litryn_vector_destroy(&m->struts);
        litryn_vector_destroy(&m->fragments);
        litryn_vector_destroy(&m->lines);
        litryn_vector_destroy(&m->paragraphs);
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_line_geometry_chunk));
    }
}

static litryn_result chunk_create(litryn_allocator allocator, litryn_line_geometry_chunk **out)
{
    litryn_line_geometry_chunk *c;
    TRY(litryn_allocate(allocator, sizeof(*c), _Alignof(litryn_line_geometry_chunk), (void **)&c));
    *c = (litryn_line_geometry_chunk){.allocator = allocator, .references = 1};
    litryn_result s =
        litryn_vector_init(&c->paragraphs, allocator, sizeof(litryn_line_geometry_paragraph),
                           _Alignof(litryn_line_geometry_paragraph));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->lines, allocator, sizeof(litryn_line_geometry_line),
                               _Alignof(litryn_line_geometry_line));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->fragments, allocator, sizeof(litryn_line_geometry_fragment),
                               _Alignof(litryn_line_geometry_fragment));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->struts, allocator, sizeof(litryn_line_geometry_strut),
                               _Alignof(litryn_line_geometry_strut));
    }
    if (s != LITRYN_OK)
    {
        chunk_release(c);
        return s;
    }
    *out = c;
    return LITRYN_OK;
}

static void chunk_retain(const litryn_line_geometry_chunk *c)
{
    ++((litryn_line_geometry_chunk *)(void *)c)->references;
}

/* A new paragraph record in the chunk, where it stays: a block of at least `wanted` when the last
 * is full. */
static litryn_result record_new(litryn_line_geometry_chunk *c, size_t wanted,
                                paragraph_record **out)
{
    record_block *k = c->blocks;
    if (!k || k->used == k->capacity)
    {
        const size_t least = k ? (k->capacity < SIZE_MAX / 2 ? 2 * k->capacity : k->capacity) : 16;
        const size_t capacity = wanted > least ? wanted : least;
        if (capacity > SIZE_MAX / sizeof(paragraph_record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        record_block *made;
        TRY(litryn_allocate(c->allocator, sizeof(*made), _Alignof(record_block), (void **)&made));
        *made = (record_block){.next = k, .capacity = capacity};
        const litryn_result s =
            litryn_allocate(c->allocator, capacity * sizeof(paragraph_record),
                            _Alignof(paragraph_record), (void **)&made->records);
        if (s != LITRYN_OK)
        {
            litryn_deallocate(c->allocator, made, sizeof(*made), _Alignof(record_block));
            return s;
        }
        c->blocks = k = made;
    }
    *out = &k->records[k->used++];
    return LITRYN_OK;
}

static void record_hold(void *user, const void *record)
{
    (void)user;
    chunk_retain(((const paragraph_record *)record)->chunk);
}

static void record_drop(void *user, const void *record)
{
    (void)user;
    chunk_release(((const paragraph_record *)record)->chunk);
}

static const litryn_driver_records records = {.hold = record_hold, .drop = record_drop};

static litryn_result add(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if (a < 0 || b < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a > INT64_MAX - b)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static bool same_identity(const litryn_line_compose_run *a, const litryn_line_compose_run *b)
{
    return a->key.family.offset == b->key.family.offset &&
           a->key.family.length == b->key.family.length &&
           a->key.language.offset == b->key.language.offset &&
           a->key.language.length == b->key.language.length && a->key.weight == b->key.weight &&
           a->key.width == b->key.width && litryn_typesetting_same_features(&a->key, &b->key) &&
           litryn_typesetting_same_tracking(&a->key, &b->key) &&
           litryn_typesetting_same_position(&a->key, &b->key) &&
           litryn_typesetting_same_transform(&a->key, &b->key) && a->key.style == b->key.style &&
           litryn_quantity_length_same(a->key.size, b->key.size) &&
           a->face.value == b->face.value && memcmp(a->script.tag, b->script.tag, 4) == 0 &&
           a->shaping_direction == b->shaping_direction && a->units_per_em == b->units_per_em &&
           a->capabilities == b->capabilities;
}

litryn_result litryn_line_geometry_leading(litryn_quantity_length leading,
                                           const litryn_typesetting_key *key,
                                           litryn_layout_unit *above, litryn_layout_unit *below)
{
    if (!litryn_typesetting_small_capitals(key))
    {
        return litryn_layout_leading(leading, key->size, above, below);
    }
    /* At 7/10 of their text's size. */
    litryn_quantity ratio;
    litryn_quantity size;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_scalar(10, 7, false, &outcome, &ratio));
    TRY(litryn_layout_exact(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = key->size}, ratio,
        LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
    return litryn_layout_leading(leading, size.as.length, above, below);
}

/* The leading text of key `key` gives its line, joined into `lead`, by the last answer where it
 * asks the same. */
static litryn_result text_leading(builder *b, litryn_quantity_length leading,
                                  const litryn_typesetting_key *key, litryn_layout_unit lead[2])
{
    const bool capitals = litryn_typesetting_small_capitals(key);
    if (!b->led.em.numerator || capitals != b->led_capitals ||
        !litryn_quantity_length_same(b->led_size, key->size) ||
        !litryn_quantity_length_same(b->led, leading))
    {
        TRY(litryn_line_geometry_leading(leading, key, &b->lead[0], &b->lead[1]));
        b->led = leading;
        b->led_size = key->size;
        b->led_capitals = capitals;
    }
    lead[0] = b->lead[0] > lead[0] ? b->lead[0] : lead[0];
    lead[1] = b->lead[1] > lead[1] ? b->lead[1] : lead[1];
    return LITRYN_OK;
}

static litryn_result line(builder *b, size_t pi, size_t li, litryn_line_geometry_strut strut,
                          litryn_layout_unit *cursor, litryn_line_geometry_line *measured)
{
    const litryn_line_compose_line in_at = litryn_line_compose_line_at(&b->composed, li);
    const litryn_line_compose_line *in = &in_at;
    const litryn_margin_protrusion_line hv =
        b->chunk ? litryn_margin_protrusion_line_at(&b->protrusion, li)
                 : (litryn_margin_protrusion_line){0};
    const litryn_margin_protrusion_line *horizontal = b->chunk ? &hv : NULL;
    if (in->first_run > b->composed.run_count ||
        in->run_count > b->composed.run_count - in->first_run ||
        (in->run_count && !b->composed.runs && !b->composed.piece_count) ||
        (horizontal && horizontal->input_line != li))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_line l = {
        .input_line = li,
        .paragraph = pi,
        .logical_inline_advance = horizontal ? horizontal->logical_final_advance : 0,
        .optical_inline_advance = horizontal ? horizontal->optical_advance : 0,
        .left_protrusion = horizontal ? horizontal->left_protrusion : 0,
        .right_protrusion = horizontal ? horizontal->right_protrusion : 0,
        .strut_above = strut.above_baseline,
        .strut_below = strut.below_baseline,
        .content_ascent = strut.ascent,
        .content_descent = strut.descent,
        .block_start = *cursor,
        .first_fragment = b->chunk ? b->chunk->fragments.length + b->fragment_shift : 0};
    size_t previous = 0;
    bool have_previous = false;
    litryn_layout_unit lead[2] = {0, 0}; /* Its largest text's leading, zero with no text. */
    /* Composition emits contiguous, increasing fragment groups in logical run order.
     * Final L1 subdivisions stay within their group; no visual-order traversal. */
    for (size_t ri = in->first_run; ri < in->first_run + in->run_count;)
    {
        const litryn_line_compose_run_ref rr = litryn_line_compose_run_at(&b->composed, ri);
        const litryn_line_compose_run *r = rr.record;
        if (have_previous && rr.measurement_fragment <= previous)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous = rr.measurement_fragment;
        have_previous = true;
        size_t end = ri + 1;
        while (end < in->first_run + in->run_count &&
               litryn_line_compose_run_at(&b->composed, end).measurement_fragment ==
                   rr.measurement_fragment)
        {
            if (!same_identity(r, litryn_line_compose_run_at(&b->composed, end).record))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++end;
        }
        b->report.work.final_runs_examined += end - ri;
        if (r->drop_cap)
        {
            /* A drop cap sets no line's extent: it hangs from its first line down its lines. */
            ri = end;
            continue;
        }
        if (r->object)
        {
            /* An inline object (LANGUAGE §5) stands on the baseline: its height is its extent
             * above it (maths' depth its extent below), and its line grows to hold it. No font
             * sets it. */
            const litryn_line_geometry_fragment f = {.line = li,
                                                     .measurement_fragment =
                                                         rr.measurement_fragment,
                                                     .ascent = r->object_ascent,
                                                     .descent = r->object_descent,
                                                     .object = true};
            if (f.ascent < 0 || f.descent < 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            l.content_ascent = f.ascent > l.content_ascent ? f.ascent : l.content_ascent;
            /* Maths stands below it by its depth, too (LANGUAGE §12). */
            l.content_descent = f.descent > l.content_descent ? f.descent : l.content_descent;
            if (b->chunk)
            {
                TRY(litryn_vector_push(&b->chunk->fragments, &f, sizeof(f)));
            }
            ++l.fragment_count;
            ++b->report.work.measurement_fragments;
            ri = end;
            continue;
        }
        litryn_line_geometry_font_metrics m = b->answer;
        if (b->asked && same_identity(r, b->asked))
        {
            ++b->report.work.metrics_reused;
        }
        else
        {
            litryn_line_geometry_font_metrics_request q = {.linebreak = b->composed.linebreak,
                                                           .key = r->key,
                                                           .face = r->face,
                                                           .script = r->script,
                                                           .shaping_direction =
                                                               r->shaping_direction,
                                                           .units_per_em = r->units_per_em};
            m = (litryn_line_geometry_font_metrics){0};
            ++b->report.work.metric_calls;
            TRY(b->request->font_metrics(b->request->font_metrics_user, &q, &m));
            b->asked = r;
            b->answer = m;
        }
        if (m.ascent < 0 || m.descent < 0)
        {
            b->report.outcome = LITRYN_LINE_GEOMETRY_INVALID_METRICS;
            b->report.paragraph = pi;
            b->report.line = li;
            b->report.measurement_fragment = rr.measurement_fragment;
            return LITRYN_OK;
        }
        litryn_line_geometry_fragment f = {.line = li,
                                           .measurement_fragment = rr.measurement_fragment,
                                           .design_ascent = m.ascent,
                                           .design_descent = m.descent};
        litryn_layout_unit size;
        TRY(litryn_layout_from_length(r->key.size, &size));
        TRY(litryn_layout_scale_design(m.ascent, size, r->units_per_em, &f.ascent));
        TRY(litryn_layout_scale_design(m.descent, size, r->units_per_em, &f.descent));
        /* A face standing in for its text's first family sets no line's height: line spacing is
         * its paragraph's (LANGUAGE "Selection"). */
        const bool stands_in = (r->face.value & LITRYN_TYPESETTING_FACE_STANDS_IN) != 0;
        if (!stands_in && f.ascent > l.content_ascent)
        {
            l.content_ascent = f.ascent;
        }
        if (!stands_in && f.descent > l.content_descent)
        {
            l.content_descent = f.descent;
        }
        if (strut.leading.em.numerator && litryn_line_geometry_leads(&r->key))
        {
            TRY(text_leading(b, strut.leading, &r->key, lead));
        }
        if (b->chunk)
        {
            TRY(litryn_vector_push(&b->chunk->fragments, &f, sizeof(f)));
        }
        ++l.fragment_count;
        ++b->report.work.measurement_fragments;
        ri = end;
    }
    if (lead[0] || lead[1])
    {
        l.strut_above = lead[0];
        l.strut_below = lead[1];
    }
    l.above_baseline = l.content_ascent > l.strut_above ? l.content_ascent : l.strut_above;
    l.below_baseline = l.content_descent > l.strut_below ? l.content_descent : l.strut_below;
    TRY(add(l.block_start, l.above_baseline, &l.baseline));
    TRY(add(l.baseline, l.below_baseline, &l.block_end));
    *cursor = l.block_end;
    if (b->chunk)
    {
        TRY(litryn_vector_push(&b->chunk->lines, &l, sizeof(l)));
    }
    ++b->report.work.lines;
    b->report.work.empty_lines += in->run_count == 0;
    b->report.work.display_only_lines += in->logical_length == 0 && in->display_length != 0;
    b->report.work.content_ascent_dominant += l.content_ascent > l.strut_above;
    b->report.work.content_descent_dominant += l.content_descent > l.strut_below;
    b->report.work.strut_dominant_lines +=
        l.content_ascent <= l.strut_above && l.content_descent <= l.strut_below;
    if (l.fragment_count > b->report.work.peak_fragments_per_line)
    {
        b->report.work.peak_fragments_per_line = l.fragment_count;
    }
    if (measured)
    {
        *measured = l;
    }
    return LITRYN_OK;
}

static bool same_strut(const litryn_line_geometry_strut *a, const litryn_line_geometry_strut *b)
{
    return a->above_baseline == b->above_baseline && a->below_baseline == b->below_baseline &&
           a->ascent == b->ascent && a->descent == b->descent &&
           litryn_quantity_length_same(a->leading, b->leading);
}

/* Whether a strut is one a line can take. */
static bool strut_valid(const litryn_line_geometry_strut *s)
{
    return s->above_baseline >= 0 && s->below_baseline >= 0 &&
           (s->above_baseline || s->below_baseline) &&
           (!s->leading.em.numerator || (litryn_quantity_length_valid(s->leading) &&
                                         !s->leading.em.negative && !s->leading.absolute.negative));
}

/* Whether the protrusion carried lines [first, first + count) from the previous one, by
 * reference: their records are the ones the previous result's lines were built on. */
static bool protrusion_carried(const builder *b, size_t first, size_t count)
{
    const litryn_margin_protrusion_view *v = &b->protrusion;
    if (!v->piece_count || first > v->line_count || count > v->line_count - first)
    {
        return false;
    }
    for (size_t li = first; li < first + count;)
    {
        const litryn_margin_protrusion_piece *q =
            litryn_margin_protrusion_seek(v, LITRYN_MARGIN_PROTRUSION_LINES, li);
        const size_t i = (size_t)(q - v->pieces);
        const size_t end = i + 1 < v->piece_count
                               ? v->pieces[i + 1].start[LITRYN_MARGIN_PROTRUSION_LINES]
                               : v->line_count;
        if (q->holder == v->result || end <= li)
        {
            return false;
        }
        li = end;
    }
    return true;
}

static bool same_fragment(const litryn_line_geometry_fragment *a,
                          const litryn_line_geometry_fragment *b)
{
    return a->line == b->line && a->measurement_fragment == b->measurement_fragment &&
           a->design_ascent == b->design_ascent && a->design_descent == b->design_descent &&
           a->ascent == b->ascent && a->descent == b->descent && a->object == b->object;
}

static bool same_line(const litryn_line_geometry_line *a, const litryn_line_geometry_line *b)
{
    return a->input_line == b->input_line && a->paragraph == b->paragraph &&
           a->logical_inline_advance == b->logical_inline_advance &&
           a->optical_inline_advance == b->optical_inline_advance &&
           a->left_protrusion == b->left_protrusion && a->right_protrusion == b->right_protrusion &&
           a->strut_above == b->strut_above && a->strut_below == b->strut_below &&
           a->content_ascent == b->content_ascent && a->content_descent == b->content_descent &&
           a->above_baseline == b->above_baseline && a->below_baseline == b->below_baseline &&
           a->block_start == b->block_start && a->baseline == b->baseline &&
           a->block_end == b->block_end && a->first_fragment == b->first_fragment &&
           a->fragment_count == b->fragment_count;
}

/* The measurement fragment of the first fragment lines [first, end) make (SIZE_MAX none): their
 * first run that is not a drop cap's. */
static size_t first_measurement(const litryn_line_compose_view *v, size_t first, size_t end)
{
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(v);
    for (size_t li = first; li < end; ++li)
    {
        const litryn_line_compose_line l_at = litryn_line_compose_read_line(&lines, li);
        const litryn_line_compose_line *l = &l_at;
        for (size_t ri = l->first_run; ri < l->first_run + l->run_count; ++ri)
        {
            const litryn_line_compose_run_ref r = litryn_line_compose_run_at(v, ri);
            if (!r.record->drop_cap)
            {
                return r.measurement_fragment;
            }
        }
    }
    return SIZE_MAX;
}

/* A paragraph chunk's records with the view's numbers: the differences between its bases now and
 * those its build gave it and, for what the kind of read uses, its input paragraph the
 * composition's (kind 2) or its first fragment's measurement fragment the composition's first for
 * its lines (kind 1). */
static litryn_line_geometry_segment segment_of(const litryn_line_geometry_result *r,
                                               const litryn_driver_chunk *chunk, unsigned kind)
{
    const paragraph_record *x = chunk->record;
    const litryn_line_geometry_chunk *c = x->chunk;
    litryn_line_geometry_segment g = {
        .chunk = c,
        .paragraph = (const litryn_line_geometry_paragraph *)c->paragraphs.data + x->at,
        .strut = (const litryn_line_geometry_strut *)c->struts.data + x->at,
        .lines = (const litryn_line_geometry_line *)c->lines.data + x->line_at,
        .fragments = (const litryn_line_geometry_fragment *)c->fragments.data + x->fragment_at,
        .line_count = x->line_count,
        .fragment_count = x->fragment_count,
        .index = chunk->index,
        .first_line = chunk->base[SPACE_LINES],
        .first_fragment = chunk->base[SPACE_FRAGMENTS],
        .line_delta = chunk->base[SPACE_LINES] - x->line,
        .paragraph_delta = chunk->index - x->paragraph,
        .fragment_delta = chunk->base[SPACE_FRAGMENTS] - x->fragment};
    if (kind == 2)
    {
        g.input_delta =
            litryn_line_compose_paragraph_at(&r->composed, chunk->index).input_paragraph -
            g.paragraph->input_paragraph;
    }
    if (kind == 1 && x->fragment_count)
    {
        g.measurement_delta =
            first_measurement(&r->composed, g.first_line, g.first_line + g.line_count) -
            x->measurement;
    }
    return g;
}

/* Whether a chunk holds unit i of a space. */
static bool holds(const litryn_driver_chunk *c, size_t space, size_t i)
{
    return i >= c->base[space] && i - c->base[space] < c->count[space];
}

const litryn_line_geometry_segment *litryn_line_geometry_seek(litryn_line_geometry_reader *r,
                                                              unsigned kind, size_t i)
{
    litryn_line_geometry_segment *g = kind == 0   ? &r->line
                                      : kind == 1 ? &r->fragment
                                                  : &r->paragraph;
    const size_t first = kind == 0 ? g->first_line : kind == 1 ? g->first_fragment : g->index;
    const size_t count = kind == 0 ? g->line_count : kind == 1 ? g->fragment_count : 1;
    if (g->paragraph && i >= first && i - first < count)
    {
        return g;
    }
    const size_t space = kind == 0 ? SPACE_LINES : kind == 1 ? SPACE_FRAGMENTS : SPACE_PARAGRAPHS;
    const litryn_driver_sequence *s = r->view->result->paragraphs;
    litryn_driver_cursor *c = &r->cursor;
    /* A pass reading in order finds its paragraph at the cursor or a few after it. */
    for (unsigned step = 0; r->at.record && c->sequence == s && step < 4; ++step)
    {
        if (i < r->at.base[space])
        {
            break;
        }
        if (holds(&r->at, space, i))
        {
            *g = segment_of(r->view->result, &r->at, kind);
            return g;
        }
        litryn_driver_cursor_next(c);
        if (!litryn_driver_cursor_chunk(c, &r->at))
        {
            r->at.record = NULL;
        }
    }
    r->at.record = NULL;
    const size_t at = kind == 2 ? i : litryn_driver_sequence_find(s, space, i);
    if (litryn_driver_cursor_begin(s, at, c) == LITRYN_OK &&
        litryn_driver_cursor_chunk(c, &r->at) && r->at.record)
    {
        *g = segment_of(r->view->result, &r->at, kind);
    }
    return g;
}

/* Paragraph pi's strut, asked of the callback; the outcome set when it is invalid. */
static litryn_result ask_strut(builder *b, size_t pi, const litryn_lineflow_paragraph *p,
                               litryn_line_geometry_strut *out)
{
    if (p->input_paragraph >= b->typesetting.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph tp_shaped =
        litryn_typesetting_paragraph_at(&b->typesetting, p->input_paragraph);
    const litryn_typesetting_paragraph *tp = &tp_shaped;
    litryn_line_geometry_strut_request q = {.linebreak = b->composed.linebreak,
                                            .paragraph = p->input_paragraph,
                                            .logical_start = tp->logical_start,
                                            .logical_length = tp->logical_length,
                                            .base_level = tp->base_level};
    litryn_line_geometry_strut s = {0};
    ++b->report.work.strut_calls;
    TRY(b->request->strut(b->request->strut_user, &q, &s));
    if (!strut_valid(&s))
    {
        b->report.outcome = LITRYN_LINE_GEOMETRY_INVALID_STRUT;
        b->report.paragraph = pi;
        return LITRYN_OK;
    }
    litryn_layout_unit height;
    TRY(add(s.above_baseline, s.below_baseline, &height));
    *out = s;
    return LITRYN_OK;
}

/* Paragraph pi made, its first line and fragment numbered `bases` gives, appended to the build
 * as a chunk made from node `identity`. A build stopped by an invalid strut or metrics refuses
 * the walk, the outcome set. */
static litryn_result make_paragraph(builder *b, litryn_driver_build *build, size_t pi,
                                    const size_t *bases, litryn_u64 identity, size_t wanted)
{
    if (pi >= b->composed.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(&b->composed, pi);
    if (p.first_line != bases[SPACE_LINES] || p.first_line > b->composed.line_count ||
        p.line_count > b->composed.line_count - p.first_line)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_strut s = {0};
    TRY(ask_strut(b, pi, &p, &s));
    if (b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Stopped: the outcome says why. */
    }
    litryn_line_geometry_chunk *c = b->chunk;
    paragraph_record *x;
    TRY(record_new(c, wanted, &x));
    *x = (paragraph_record){.chunk = c,
                            .at = c->paragraphs.length,
                            .line_at = c->lines.length,
                            .fragment_at = c->fragments.length,
                            .line_count = p.line_count,
                            .line = p.first_line,
                            .paragraph = pi,
                            .fragment = bases[SPACE_FRAGMENTS]};
    b->fragment_shift = bases[SPACE_FRAGMENTS] - c->fragments.length;
    litryn_line_geometry_paragraph out = {.input_paragraph = p.input_paragraph,
                                          .first_line = p.first_line,
                                          .line_count = p.line_count};
    for (size_t i = 0; i < p.line_count; ++i)
    {
        TRY(line(b, pi, p.first_line + i, s, &out.block_extent, NULL));
        if (b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(litryn_vector_push(&c->paragraphs, &out, sizeof(out)));
    TRY(litryn_vector_push(&c->struts, &s, sizeof(s)));
    x->fragment_count = c->fragments.length - x->fragment_at;
    x->measurement =
        x->fragment_count
            ? ((const litryn_line_geometry_fragment *)c->fragments.data)[x->fragment_at]
                  .measurement_fragment
            : 0;
    ++b->report.work.paragraphs;
    b->made_lines += x->line_count;
    b->made_fragments += x->fragment_count;
    const size_t counts[LITRYN_DRIVER_SPACES] = {x->line_count, x->fragment_count, 1};
    TRY(litryn_driver_build_chunk(build, identity, counts, NULL));
    return litryn_driver_build_record(build, x);
}

/* What the build numbers the last sequence's paragraph k now: its place in the front, or moved
 * with the tail. SIZE_MAX for one made again between them. */
static size_t paragraph_now(const builder *b, size_t k)
{
    const size_t count = litryn_driver_sequence_count(b->walked);
    return k >= count     ? b->composed.paragraph_count
           : k < b->front ? k
           : k >= b->tail ? k + b->moved
                          : SIZE_MAX;
}

/* The stage's make: the paragraphs standing now where chunks [at, *end) of the walked sequence
 * stood, from the one the bases name to the one the walked sequence's chunk *end is now; for the
 * oracle, the one paragraph checked, with the identity of the chunk it checks. */
static litryn_result paragraphs_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                     unsigned why, const void *prefix, const size_t *bases,
                                     bool *made)
{
    builder *b = user;
    (void)prefix;
    const size_t from = bases[SPACE_PARAGRAPHS];
    *made = true;
    if (why & LITRYN_DRIVER_VERIFY)
    {
        litryn_driver_chunk checked;
        TRY(litryn_driver_sequence_chunk(b->walked, at, &checked));
        /* The oracle's making counts in no work and asks no metrics of a later paragraph's. */
        const litryn_line_geometry_work work = b->report.work;
        const size_t lines = b->made_lines;
        const size_t fragments = b->made_fragments;
        const litryn_line_compose_run *asked = b->asked;
        const litryn_line_geometry_font_metrics answer = b->answer;
        const litryn_result s = make_paragraph(b, build, from, bases, checked.identity, 1);
        b->report.work = work;
        b->made_lines = lines;
        b->made_fragments = fragments;
        b->asked = asked;
        b->answer = answer;
        return s;
    }
    const size_t to = paragraph_now(b, *end);
    if (to == SIZE_MAX || to < from)
    {
        *made = false;
        return LITRYN_OK;
    }
    size_t line_base = bases[SPACE_LINES];
    size_t fragment_base = bases[SPACE_FRAGMENTS];
    for (size_t pi = from; pi < to; ++pi)
    {
        const size_t here[LITRYN_DRIVER_SPACES] = {line_base, fragment_base, pi};
        const size_t lines = b->made_lines;
        const size_t fragments = b->made_fragments;
        TRY(make_paragraph(b, build, pi, here, ++b->result->identities, to - pi));
        line_base += b->made_lines - lines;
        fragment_base += b->made_fragments - fragments;
    }
    return LITRYN_OK;
}

/* A paragraph chunk reads no value by name: its inputs are its composition's lines and its strut,
 * which the change states. */
static litryn_result paragraphs_read(void *user, litryn_u64 name, const unsigned char **value,
                                     size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

static void paragraph_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const paragraph_record *x = chunk->record;
    const litryn_line_geometry_paragraph *p =
        (const litryn_line_geometry_paragraph *)x->chunk->paragraphs.data + x->at;
    *shape = (litryn_u64)x->line_count * 0x9e3779b97f4a7c15u ^ (litryn_u64)x->fragment_count ^
             (litryn_u64)p->block_extent << 17;
}

/* Whether two paragraph records are equal, each number relative to its own build's. */
static litryn_result paragraph_equal(void *user, const litryn_driver_chunk *made,
                                     const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const paragraph_record *x = made->record;
    const paragraph_record *y = candidate->record;
    const litryn_line_geometry_chunk *cx = x->chunk;
    const litryn_line_geometry_chunk *cy = y->chunk;
    const litryn_line_geometry_paragraph *px =
        (const litryn_line_geometry_paragraph *)cx->paragraphs.data + x->at;
    const litryn_line_geometry_paragraph *py =
        (const litryn_line_geometry_paragraph *)cy->paragraphs.data + y->at;
    *equal = x->line_count == y->line_count && x->fragment_count == y->fragment_count &&
             px->line_count == py->line_count && px->block_extent == py->block_extent &&
             px->input_paragraph - x->paragraph == py->input_paragraph - y->paragraph &&
             same_strut((const litryn_line_geometry_strut *)cx->struts.data + x->at,
                        (const litryn_line_geometry_strut *)cy->struts.data + y->at);
    for (size_t i = 0; *equal && i < x->line_count; ++i)
    {
        litryn_line_geometry_line a =
            ((const litryn_line_geometry_line *)cx->lines.data)[x->line_at + i];
        litryn_line_geometry_line c =
            ((const litryn_line_geometry_line *)cy->lines.data)[y->line_at + i];
        a.input_line -= x->line;
        a.paragraph -= x->paragraph;
        a.first_fragment -= x->fragment;
        c.input_line -= y->line;
        c.paragraph -= y->paragraph;
        c.first_fragment -= y->fragment;
        *equal = same_line(&a, &c);
    }
    for (size_t i = 0; *equal && i < x->fragment_count; ++i)
    {
        litryn_line_geometry_fragment a =
            ((const litryn_line_geometry_fragment *)cx->fragments.data)[x->fragment_at + i];
        litryn_line_geometry_fragment c =
            ((const litryn_line_geometry_fragment *)cy->fragments.data)[y->fragment_at + i];
        a.line -= x->line;
        a.measurement_fragment -= x->measurement;
        c.line -= y->line;
        c.measurement_fragment -= y->measurement;
        *equal = same_fragment(&a, &c);
    }
    return LITRYN_OK;
}

/* Every paragraph made, in a sequence of its own. */
static litryn_result make_all(builder *b, litryn_driver_sequence **out)
{
    litryn_driver_build build;
    TRY(litryn_driver_build_init_records(&build, b->result->allocator, 0, NULL, &records,
                                         b->request->ids));
    litryn_result s = LITRYN_OK;
    size_t bases[LITRYN_DRIVER_SPACES] = {0};
    const size_t n = b->composed.paragraph_count;
    for (size_t pi = 0; s == LITRYN_OK && pi < n; ++pi)
    {
        const size_t lines = b->made_lines;
        const size_t fragments = b->made_fragments;
        bases[SPACE_PARAGRAPHS] = pi;
        s = make_paragraph(b, &build, pi, bases, ++b->result->identities, n - pi);
        bases[SPACE_LINES] += b->made_lines - lines;
        bases[SPACE_FRAGMENTS] += b->made_fragments - fragments;
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, out) : s;
    litryn_driver_build_destroy(&build);
    return s;
}

/* The identity of chunk k of the walked sequence appended to `change`. */
static litryn_result name_chunk(const litryn_driver_sequence *walked, size_t k,
                                litryn_vector *change)
{
    litryn_driver_chunk chunk;
    TRY(litryn_driver_sequence_chunk(walked, k, &chunk));
    return litryn_vector_append(change, &chunk.identity, 1);
}

/* Named in `change`, the last sequence's taken paragraphs whose strut is not the one they were
 * made with, each asked of the callback: those of [first, end), now numbered k + moved. */
static litryn_result struts_changed(builder *b, size_t first, size_t end, size_t moved,
                                    litryn_vector *change)
{
    if (first >= end)
    {
        return LITRYN_OK;
    }
    litryn_driver_cursor cursor;
    TRY(litryn_driver_cursor_begin(b->walked, first, &cursor));
    litryn_driver_chunk chunk;
    for (size_t k = first; k < end && litryn_driver_cursor_chunk(&cursor, &chunk); ++k)
    {
        const size_t pi = k + moved;
        const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(&b->composed, pi);
        litryn_line_geometry_strut s = {0};
        TRY(ask_strut(b, pi, &p, &s));
        if (b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
        {
            return LITRYN_OK;
        }
        const paragraph_record *x = chunk.record;
        ++b->report.work.counted.compared;
        if (!same_strut((const litryn_line_geometry_strut *)x->chunk->struts.data + x->at, &s))
        {
            TRY(litryn_vector_append(change, &chunk.identity, 1));
        }
        litryn_driver_cursor_next(&cursor);
    }
    return LITRYN_OK;
}

/* The first of this composition's paragraphs whose input paragraph is `input` or later. */
static size_t paragraph_from(const builder *b, size_t input)
{
    size_t lo = 0;
    size_t hi = b->composed.paragraph_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_line_compose_paragraph_at(&b->composed, mid).input_paragraph < input)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* struts_changed over the taken paragraphs of the request's stated ranges alone: the front's
 * [0, front) in place, the tail's from tail + moved. */
static litryn_result stated_struts_changed(builder *b, litryn_vector *change)
{
    const size_t *ranges = b->request->strut_ranges;
    const size_t count = b->request->strut_range_count;
    if (count && !ranges)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t old_count = litryn_driver_sequence_count(b->walked);
    const size_t tail = b->tail + b->moved; /* Where the tail starts now. */
    size_t last = 0;
    for (size_t r = 0; r < count; ++r)
    {
        const size_t first = ranges[2 * r];
        const size_t end = ranges[2 * r + 1];
        if (first >= end || first < last)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last = end;
        const size_t from = paragraph_from(b, first);
        const size_t to = paragraph_from(b, end);
        TRY(struts_changed(b, from, to < b->front ? to : b->front, 0, change));
        if (to > tail && b->tail < old_count)
        {
            TRY(struts_changed(b, (from > tail ? from : tail) - b->moved, to - b->moved, b->moved,
                               change));
        }
        if (b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
        {
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The last result's paragraphs taken where the composition's patch kept their lines: the change
 * named for the walk in `change`, or nothing to walk (*walk false) when the patch keeps none of
 * them as this composition numbers its paragraphs. */
static litryn_result kept_paragraphs(builder *b, litryn_vector *change, bool *walk)
{
    *walk = false;
    const litryn_line_geometry_result *previous = b->request->previous;
    const litryn_line_compose_patch patch = b->patch;
    if (!previous || !patch.from || previous->origin != patch.from_origin ||
        !previous->paragraphs || !litryn_driver_sequence_count(previous->paragraphs))
    {
        return LITRYN_OK;
    }
    const litryn_driver_sequence *last = previous->paragraphs;
    const size_t old_count = litryn_driver_sequence_count(last);
    const size_t old_lines = previous->line_count;
    const size_t lines = b->composed.line_count;
    const size_t count = b->composed.paragraph_count;
    size_t front = patch.front_logical ? patch.front_lines : 0;
    front = front <= old_lines ? front : old_lines;
    front = front && protrusion_carried(b, 0, front) ? front : 0;
    const bool tail =
        patch.tail_logical && patch.tail_to <= lines && patch.tail_from <= old_lines &&
        old_lines - patch.tail_from == lines - patch.tail_to &&
        (patch.tail_to == lines || protrusion_carried(b, patch.tail_to, lines - patch.tail_to));
    /* Paragraphs [0, a) wholly before the front's end, and [t, old_count) wholly in the tail,
     * the last of the front and the first of the tail each the paragraph it was, with as many
     * lines (a paragraph whose first lines the composition kept may have been composed again). */
    const size_t moved = count - old_count; /* Modular. */
    litryn_driver_chunk chunk;
    size_t a = litryn_driver_sequence_find(last, SPACE_LINES, front);
    for (; a; --a)
    {
        TRY(litryn_driver_sequence_chunk(last, a - 1, &chunk));
        if (a - 1 < count && chunk.count[SPACE_LINES])
        {
            const litryn_lineflow_paragraph p =
                litryn_line_compose_paragraph_at(&b->composed, a - 1);
            if (p.first_line == chunk.base[SPACE_LINES] && p.line_count == chunk.count[SPACE_LINES])
            {
                break;
            }
        }
    }
    size_t t = tail ? litryn_driver_sequence_find(last, SPACE_LINES, patch.tail_from) : old_count;
    for (t = t > a ? t : a; t < old_count; ++t)
    {
        TRY(litryn_driver_sequence_chunk(last, t, &chunk));
        if (chunk.base[SPACE_LINES] >= patch.tail_from && t + moved < count)
        {
            const litryn_lineflow_paragraph p =
                litryn_line_compose_paragraph_at(&b->composed, t + moved);
            if (p.first_line == chunk.base[SPACE_LINES] - patch.tail_from + patch.tail_to &&
                p.line_count == chunk.count[SPACE_LINES])
            {
                break;
            }
        }
    }
    if (a > count || t + moved > count || t + moved < a)
    {
        return LITRYN_OK; /* The kept paragraphs are not where this composition has them. */
    }
    b->walked = last;
    b->front = a;
    b->tail = t;
    b->moved = moved;
    for (size_t k = a; k < t; ++k)
    {
        TRY(name_chunk(last, k, change));
    }
    if (a == t && moved)
    {
        /* Paragraphs added or removed between two kept ones: both made again with them. */
        TRY(a ? name_chunk(last, a - 1, change) : LITRYN_OK);
        TRY(a < old_count ? name_chunk(last, a, change) : LITRYN_OK);
    }
    if (b->request->struts_stated)
    {
        TRY(stated_struts_changed(b, change));
    }
    else
    {
        TRY(struts_changed(b, 0, a, 0, change));
        TRY(struts_changed(b, t, old_count, moved, change));
    }
    *walk = b->report.outcome == LITRYN_LINE_GEOMETRY_READY;
    return LITRYN_OK;
}

/* The result's paragraphs: the last result's walked where its records are kept, else every one
 * made. */
static litryn_result build(builder *b)
{
    if (b->composed.line_count != b->protrusion.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector *change = &b->result->named;
    TRY(litryn_vector_init(change, b->result->allocator, sizeof(litryn_u64), _Alignof(litryn_u64)));
    bool walk = false;
    litryn_result s = kept_paragraphs(b, change, &walk);
    litryn_driver_sequence *out = NULL;
    if (s == LITRYN_OK && walk)
    {
        const litryn_driver_change named = {.identities = change->data, .count = change->length};
        const litryn_driver_stage stage = {.user = b,
                                           .read = paragraphs_read,
                                           .make = paragraphs_make,
                                           .shape = paragraph_shape,
                                           .equal = paragraph_equal,
                                           .ids = b->request->ids,
                                           .verify = b->request->verify};
        litryn_driver_report report;
        s = litryn_driver_walk(b->result->allocator, b->walked, &named, &stage, &report, &out);
        if (s == LITRYN_OK)
        {
            litryn_driver_report_count(&report, &b->report.work.counted);
            b->report.work.counted.made = 0; /* Its lines made are counted. */
            b->result->from = out ? b->request->previous : NULL;
        }
    }
    if (s == LITRYN_OK && !out && b->report.outcome == LITRYN_LINE_GEOMETRY_READY)
    {
        b->walked = NULL;
        s = make_all(b, &out);
        b->result->flat = s == LITRYN_OK && b->composed.paragraph_count ? b->chunk : NULL;
    }
    if (s != LITRYN_OK && b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        s = LITRYN_OK; /* Stopped by an invalid strut or metrics. */
    }
    if (s != LITRYN_OK || b->report.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        litryn_driver_sequence_drop(out);
        return s;
    }
    b->result->paragraphs = out;
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(out, totals);
    if (litryn_driver_sequence_count(out) != b->composed.paragraph_count ||
        totals[SPACE_LINES] != b->composed.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->result->line_count = totals[SPACE_LINES];
    b->result->fragment_count = totals[SPACE_FRAGMENTS];
    b->report.work.carried_lines = totals[SPACE_LINES] - b->made_lines;
    b->report.work.carried_fragments = totals[SPACE_FRAGMENTS] - b->made_fragments;
    return LITRYN_OK;
}

litryn_result litryn_line_geometry_build(litryn_allocator allocator,
                                         const litryn_line_geometry_request *request,
                                         litryn_line_geometry_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->protrusion ||
        !request->font_metrics || !request->strut || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {
        .request = request,
        .report = {.paragraph = SIZE_MAX, .line = SIZE_MAX, .measurement_fragment = SIZE_MAX}};
    litryn_tracking_view t;
    litryn_font_expansion_view e;
    litryn_justification_view j;
    litryn_linebreak_view lb;
    TRY(litryn_margin_protrusion_get(request->protrusion, &b.protrusion));
    TRY(litryn_tracking_get(b.protrusion.tracking, &t));
    TRY(litryn_font_expansion_get(t.expansion, &e));
    TRY(litryn_justification_get(e.justification, &j));
    TRY(litryn_line_compose_get(j.composition, &b.composed));
    TRY(litryn_linebreak_get(b.composed.linebreak, &lb));
    TRY(litryn_typesetting_get(lb.typesetting, &b.typesetting));
    TRY(litryn_line_compose_patch_get(j.composition, &b.patch));
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_line_geometry_result),
                        (void **)&b.result));
    *b.result = (litryn_line_geometry_result){
        .allocator = allocator,
        .protrusion = request->protrusion,
        .composed = b.composed,
        .origin = b.patch.origin,
        .identities = request->previous ? request->previous->identities : 0};
    litryn_result status = chunk_create(allocator, &b.chunk);
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    chunk_release(b.chunk); /* Its paragraphs hold it. */
    if (status != LITRYN_OK || b.report.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        litryn_line_geometry_destroy(b.result);
    }
    else
    {
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_line_geometry_destroy(litryn_line_geometry_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_driver_sequence_drop(r->paragraphs);
    litryn_vector_destroy(&r->named);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_geometry_result));
}

litryn_result litryn_line_geometry_walk(const litryn_line_geometry_result *r,
                                        const litryn_line_geometry_result **from,
                                        litryn_driver_change *named)
{
    if (!r || !from || !named)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *from = r->from;
    *named = r->from ? (litryn_driver_change){.identities = r->named.data, .count = r->named.length}
                     : (litryn_driver_change){0};
    return LITRYN_OK;
}

litryn_u64 litryn_line_geometry_identity(const litryn_line_geometry_result *r, size_t paragraph)
{
    litryn_driver_chunk chunk;
    return r && r->paragraphs &&
                   litryn_driver_sequence_chunk(r->paragraphs, paragraph, &chunk) == LITRYN_OK
               ? chunk.identity
               : 0;
}

size_t litryn_line_geometry_named(const litryn_line_geometry_result *r, litryn_u64 identity)
{
    return r && r->paragraphs ? litryn_driver_sequence_named(r->paragraphs, identity) : SIZE_MAX;
}

litryn_result litryn_line_geometry_get(const litryn_line_geometry_result *r,
                                       litryn_line_geometry_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_geometry_chunk *c = r->flat;
    *out = (litryn_line_geometry_view){
        .protrusion = r->protrusion,
        .paragraph_count = r->paragraphs ? litryn_driver_sequence_count(r->paragraphs) : 0,
        .line_count = r->line_count,
        .fragment_count = r->fragment_count,
        .result = r,
        .paragraphs = c ? c->paragraphs.data : NULL,
        .struts = c ? c->struts.data : NULL,
        .lines = c ? c->lines.data : NULL,
        .fragments = c ? c->fragments.data : NULL};
    return LITRYN_OK;
}

bool litryn_line_geometry_equal(const litryn_line_geometry_result *a,
                                const litryn_line_geometry_result *b)
{
    litryn_line_geometry_view x;
    litryn_line_geometry_view y;
    if (!a || !b || litryn_line_geometry_get(a, &x) != LITRYN_OK ||
        litryn_line_geometry_get(b, &y) != LITRYN_OK || x.paragraph_count != y.paragraph_count ||
        x.line_count != y.line_count || x.fragment_count != y.fragment_count)
    {
        return false;
    }
    litryn_line_geometry_reader rx = {.view = &x};
    litryn_line_geometry_reader ry = {.view = &y};
    for (size_t i = 0; i < x.paragraph_count; ++i)
    {
        const litryn_line_geometry_paragraph p = litryn_line_geometry_read_paragraph(&rx, i);
        const litryn_line_geometry_paragraph q = litryn_line_geometry_read_paragraph(&ry, i);
        const litryn_line_geometry_strut sp = litryn_line_geometry_read_strut(&rx, i);
        const litryn_line_geometry_strut sq = litryn_line_geometry_read_strut(&ry, i);
        if (p.input_paragraph != q.input_paragraph || p.first_line != q.first_line ||
            p.line_count != q.line_count || p.block_extent != q.block_extent ||
            !same_strut(&sp, &sq))
        {
            return false;
        }
    }
    for (size_t i = 0; i < x.line_count; ++i)
    {
        const litryn_line_geometry_line p = litryn_line_geometry_line_at(&rx, i);
        const litryn_line_geometry_line q = litryn_line_geometry_line_at(&ry, i);
        if (!same_line(&p, &q))
        {
            return false;
        }
    }
    for (size_t i = 0; i < x.fragment_count; ++i)
    {
        const litryn_line_geometry_fragment p = litryn_line_geometry_fragment_at(&rx, i);
        const litryn_line_geometry_fragment q = litryn_line_geometry_fragment_at(&ry, i);
        if (!same_fragment(&p, &q))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_line_geometry_measure(const litryn_line_geometry_measure_request *q,
                                           litryn_line_geometry_measurement *out)
{
    if (!q || !out || !q->composition || !q->font_metrics || !q->composition->linebreak ||
        q->line >= q->composition->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_measurement result = {.invalid_fragment = SIZE_MAX};
    if (!strut_valid(&q->strut))
    {
        result.outcome = LITRYN_LINE_GEOMETRY_INVALID_STRUT;
        *out = result;
        return LITRYN_OK;
    }
    litryn_layout_unit height;
    TRY(add(q->strut.above_baseline, q->strut.below_baseline, &height));
    const litryn_line_geometry_request callbacks = {.font_metrics = q->font_metrics,
                                                    .font_metrics_user = q->font_metrics_user};
    builder b = {
        .request = &callbacks,
        .composed = *q->composition,
        .report = {.paragraph = SIZE_MAX, .line = SIZE_MAX, .measurement_fragment = SIZE_MAX}};
    litryn_layout_unit cursor = 0;
    TRY(line(&b, litryn_line_compose_line_at(q->composition, q->line).paragraph, q->line, q->strut,
             &cursor, &result.line));
    result.outcome = b.report.outcome;
    result.work = b.report.work;
    result.invalid_fragment = b.report.measurement_fragment;
    *out = result;
    return LITRYN_OK;
}
