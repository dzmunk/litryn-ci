#include "page_moves.h"
#include "inspection_capture.h"
#include "item_moves.h"
#include <stddef.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* One capture as the proof reads it. */
typedef struct side
{
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    litryn_text_near near;  /* Its lines read their paragraphs in order. */
    litryn_item_walk items; /* Of `s` and its targets. */
    const litryn_vector *gaps, *bands;
} side;

/* Chunks [first, end) whose records and target rows come from the last view with
 * one shift per numbering. Where any of these records is new, kept is false. */
typedef struct stretch
{
    size_t first, end;
    litryn_text_move move;
    bool kept;
} stretch;

/* Paragraph `now`, made again, beside paragraph `was` of the last view, which a line of it is
 * matched to: where each one's text stands, the text itself (NULL where it is but the place of a
 * caret), and whether the one reads as the other, in targets alike. */
typedef struct pair
{
    size_t now, was;
    size_t start[2], length[2];
    const unsigned char *text[2];
    bool same;
} pair;

typedef struct proof
{
    side now, was;
    bool taken;
    litryn_evaluated_cursor chunks;
    stretch at;  /* The one last read, */
    pair beside; /* and the pair. */
    litryn_page_moves *out;
    litryn_result status; /* A failure to note a paragraph (reread). */
} proof;

/* What a chunk's records are numbered from: the text's bytes, the components and the source. */
static void numbers_at(const side *x, size_t chunk, size_t from[LITRYN_MOVES])
{
    litryn_text_cursor at = {0};
    size_t before[LITRYN_TEXT_CALLED];
    const litryn_text_place *p = litryn_text_place_at(&at, x->s.records.chunks, chunk);
    litryn_text_sequence_called_before(x->s.records.chunks, p->base.called, before);
    from[LITRYN_MOVE_LOGICAL] = p->logical;
    from[LITRYN_MOVE_COMPONENT] = before[LITRYN_TEXT_COMPONENTS];
    from[LITRYN_MOVE_SOURCE] = p->base.source;
}

/* The stretch chunk i is in, NULL where it was made again. */
static const stretch *stretch_of(proof *x, size_t i)
{
    if (!x->taken)
    {
        return NULL;
    }
    if (i >= x->at.first && i < x->at.end)
    {
        return x->at.kept ? &x->at : NULL;
    }
    const size_t was = litryn_evaluated_kept(&x->chunks, i);
    x->at = (stretch){.first = x->chunks.first, .end = x->chunks.end};
    litryn_forward_moved targets;
    if (was == SIZE_MAX)
    {
        return NULL;
    }
    if (!litryn_forward_rows_moved(x->now.items.targets, i, x->was.items.targets, was, &x->at.first,
                                   &x->at.end, &targets))
    {
        x->at = (stretch){.first = i, .end = i + 1};
        return NULL;
    }
    size_t a[LITRYN_MOVES] = {[LITRYN_MOVE_TARGET] = targets.target,
                              [LITRYN_MOVE_GROUP] = targets.group};
    size_t b[LITRYN_MOVES] = {0};
    numbers_at(&x->now, i, a);
    numbers_at(&x->was, was, b);
    for (unsigned k = 0; k < LITRYN_MOVES; ++k)
    {
        x->at.move.known |= 1u << k;
        x->at.move.by[k] = a[k] - b[k];
    }
    x->at.kept = true;
    return &x->at;
}

/* Whether paragraphs [first, last] are the last view's, moved as *move knows, all by one amount. */
static bool paragraphs_moved(proof *x, size_t first, size_t last, litryn_text_move *move)
{
    for (size_t i = first; i <= last;)
    {
        const stretch *s = stretch_of(x, i);
        if (!s || !litryn_text_move_join(move, &s->move))
        {
            return false;
        }
        i = s->end;
    }
    return first <= last;
}

/* How many of the marks, each on the line at `offset` in it and in line order, stand before
 * line `line`. */
static size_t marks_before(const litryn_vector *marks, size_t offset, size_t line)
{
    size_t lo = 0;
    size_t hi = marks ? marks->length : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const unsigned char *mark = (const unsigned char *)marks->data + mid * marks->element_size;
        if (*(const size_t *)(const void *)(mark + offset) < line)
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

#define GAPS_BEFORE(x, at) marks_before((x)->gaps, offsetof(litryn_native_gap_placement, line), at)
#define BANDS_BEFORE(x, at) marks_before((x)->bands, offsetof(litryn_inspection_band, line), at)

/* Whether a gap or a band stands on line `line`. */
static bool marked(const side *x, size_t line)
{
    return GAPS_BEFORE(x, line) != GAPS_BEFORE(x, line + 1) ||
           BANDS_BEFORE(x, line) != BANDS_BEFORE(x, line + 1);
}

/* Whether gap a is gap b of the last capture, `lines` lines before it, moved with its line: where
 * its paragraph was not made again it stands there as it did, drawn from its line's clusters and
 * boxes and its page's alone (src/native_gap.c). Only its target and its group are numbered apart
 * from its paragraph's. */
static bool gap_moved(proof *x, const litryn_native_gap_placement *a,
                      const litryn_native_gap_placement *b, size_t lines,
                      litryn_text_move flow[LITRYN_PAGE_FLOWS])
{
    litryn_text_move *m = &flow[litryn_text_display_page_flow(&x->now.d, a->page, a->line)];
    return a->line - b->line == lines &&
           stretch_of(x, litryn_text_display_line_paragraph(&x->now.d, a->line)) &&
           litryn_text_move_add(m, LITRYN_MOVE_TARGET, a->target, b->target) &&
           litryn_text_move_add(
               m, LITRYN_MOVE_GROUP,
               litryn_forward_target_group(x->now.items.targets, &x->now.items.target, a->target),
               litryn_forward_target_group(x->was.items.targets, &x->was.items.target, b->target));
}

/* Whether the gaps and bands on page p are those on that page of the last display, moved with its
 * lines. */
static bool marks_moved(proof *x, size_t p, litryn_text_move flow[LITRYN_PAGE_FLOWS])
{
    const litryn_glyph_geometry_page now = litryn_text_display_page_at(&x->now.d, p);
    const litryn_glyph_geometry_page was = litryn_text_display_page_at(&x->was.d, p);
    const size_t lines = now.first_line - was.first_line;
    const size_t g = GAPS_BEFORE(&x->now, now.first_line);
    const size_t h = GAPS_BEFORE(&x->was, was.first_line);
    const size_t gaps = GAPS_BEFORE(&x->now, now.first_line + now.line_count) - g;
    const size_t b = BANDS_BEFORE(&x->now, now.first_line);
    const size_t c = BANDS_BEFORE(&x->was, was.first_line);
    const size_t bands = BANDS_BEFORE(&x->now, now.first_line + now.line_count) - b;
    bool same = GAPS_BEFORE(&x->was, was.first_line + was.line_count) - h == gaps &&
                BANDS_BEFORE(&x->was, was.first_line + was.line_count) - c == bands;
    for (size_t k = 0; same && k < gaps; ++k)
    {
        same =
            gap_moved(x, (const litryn_native_gap_placement *)x->now.gaps->data + g + k,
                      (const litryn_native_gap_placement *)x->was.gaps->data + h + k, lines, flow);
    }
    for (size_t k = 0; same && k < bands; ++k)
    {
        const litryn_inspection_band *a =
            (const litryn_inspection_band *)x->now.bands->data + b + k;
        const litryn_inspection_band *z =
            (const litryn_inspection_band *)x->was.bands->data + c + k;
        same = a->line - z->line == lines && a->top == z->top && a->bottom == z->bottom;
    }
    return same;
}

static void pair_side(pair *g, unsigned k, const side *x, size_t paragraph)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(&x->s.records, paragraph);
    litryn_text_cursor at = {0};
    g->start[k] = p.logical_start;
    g->length[k] = p.logical_length;
    g->text[k] = p.record->transient
                     ? NULL
                     : litryn_text_bytes_at(&x->s.records, &at, p.logical_start, p.logical_length);
}

static const pair *pair_of(proof *x, size_t now, size_t was)
{
    pair *g = &x->beside;
    if (g->now != now || g->was != was)
    {
        *g = (pair){.now = now, .was = was};
        pair_side(g, 0, &x->now, now);
        pair_side(g, 1, &x->was, was);
        size_t first = now;
        size_t end = now + 1;
        litryn_forward_moved targets;
        g->same = g->length[0] == g->length[1] && g->text[0] && g->text[1] &&
                  !memcmp(g->text[0], g->text[1], g->length[0]) &&
                  litryn_forward_rows_moved(x->now.items.targets, now, x->was.items.targets, was,
                                            &first, &end, &targets);
    }
    return g;
}

/* Line li shows what a line of the last display did, the text around it another
 * (litryn_page_moves.reread). */
static bool reread(proof *x, size_t li, size_t paragraph)
{
    litryn_vector *v = &x->out->reread;
    litryn_reread *last = v->length ? (litryn_reread *)v->data + v->length - 1 : NULL;
    if (last && last->paragraph == paragraph && li >= last->first && li <= last->end)
    {
        last->end = li == last->end ? li + 1 : last->end;
        return true;
    }
    const litryn_reread one = {paragraph, li, li + 1};
    x->status = litryn_vector_append(v, &one, 1);
    return x->status == LITRYN_OK;
}

/* Whether what line `now`, number li, reads is what line `was` of the last display read, moved as
 * *move knows, all by one amount a kind. The stretch of its paragraph tells it, or, the paragraph
 * made again, a comparison: of its bytes, of whether it begins its paragraph, and of who gives its
 * words (litryn_items_moved). One holding nothing, or an empty body's caret, is not compared: what
 * it reads is its paragraph's own. */
static bool records_moved(proof *x, size_t li, const litryn_glyph_geometry_line *now,
                          const litryn_glyph_geometry_line *was, litryn_text_move *move)
{
    const stretch *s = stretch_of(x, now->paragraph);
    if (s && s->move.by[LITRYN_MOVE_LOGICAL] == now->logical_start - was->logical_start)
    {
        return litryn_text_move_join(move, &s->move);
    }
    const pair *g = pair_of(x, now->paragraph, was->paragraph);
    const size_t length = now->logical_length;
    const size_t before = now->logical_start - g->start[0];
    const size_t was_before = was->logical_start - g->start[1];
    if (!length || !g->text[0] || !g->text[1] || (before == 0) != (was_before == 0) ||
        memcmp(g->text[0] + before, g->text[1] + was_before, length) ||
        !litryn_text_move_add(move, LITRYN_MOVE_LOGICAL, now->logical_start, was->logical_start))
    {
        return false;
    }
    ++x->out->work.compared;
    return litryn_items_moved(&x->now.items, now->logical_start, length, &x->was.items,
                              was->logical_start, move) &&
           ((g->same && before == was_before) || reread(x, li, now->paragraph));
}

/* Whether page p, whose lines are as the last display's page p had them, reads with each what that
 * line read, all of a flow by one amount a kind. */
static bool lines_moved(proof *x, size_t p, litryn_text_move flow[LITRYN_PAGE_FLOWS])
{
    const litryn_glyph_geometry_page to = litryn_text_display_page_at(&x->now.d, p);
    const litryn_glyph_geometry_page from = litryn_text_display_page_at(&x->was.d, p);
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        flow[f] = (litryn_text_move){0};
    }
    for (size_t k = 0; k < to.line_count; ++k)
    {
        const litryn_glyph_geometry_line now =
            litryn_text_display_line_at(&x->now.d, to.first_line + k);
        const litryn_glyph_geometry_line was =
            litryn_text_display_line_at(&x->was.d, from.first_line + k);
        if (!records_moved(x, to.first_line + k, &now, &was, &flow[now.flow]))
        {
            return false;
        }
    }
    return true;
}

/* Whether page p, which has lines, is page p of the last display, which the display matched to it,
 * moved; and by how much in each flow it has lines of. */
static bool page_moved(proof *x, size_t p, litryn_text_move flow[LITRYN_PAGE_FLOWS])
{
    const litryn_text_display_page_lines *to = &x->now.d.page_lines[p];
    const litryn_text_display_page_lines *from = &x->was.d.page_lines[p];
    bool as_one = true; /* No paragraph on it was made again. */
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (!to->chunk->flows[f].count)
        {
            continue;
        }
        const litryn_text_display_line_base *a = &to->from[f];
        const litryn_text_display_line_base *b = &from->from[f];
        as_one = as_one &&
                 litryn_text_move_add(&flow[f], LITRYN_MOVE_LOGICAL, a->logical, b->logical) &&
                 paragraphs_moved(x, a->paragraph + to->chunk->flows[f].least,
                                  a->paragraph + to->chunk->flows[f].greatest, &flow[f]);
    }
    return (as_one || lines_moved(x, p, flow)) && marks_moved(x, p, flow);
}

/* Page p, moved, in the last run where that goes on so far. */
static litryn_result run_add(litryn_page_moves *out, size_t p,
                             const litryn_text_move flow[LITRYN_PAGE_FLOWS])
{
    litryn_page_run *last =
        out->runs.length ? (litryn_page_run *)out->runs.data + out->runs.length - 1 : NULL;
    litryn_page_run run = last ? *last : (litryn_page_run){0};
    bool joins = last && run.end == p;
    for (unsigned f = 0; joins && f < LITRYN_PAGE_FLOWS; ++f)
    {
        joins = litryn_text_move_join(&run.flow[f], &flow[f]);
    }
    ++out->pages;
    if (joins)
    {
        ++run.end;
        *last = run;
        return LITRYN_OK;
    }
    ++out->work.made;
    run = (litryn_page_run){.first = p, .end = p + 1};
    memcpy(run.flow, flow, sizeof(run.flow));
    return litryn_vector_append(&out->runs, &run, 1);
}

/* How far line li's regions start below line ml's of the last display, *by, where the two are as
 * high: false where they are not. */
static bool block_moved(const proof *x, size_t li, const litryn_glyph_geometry_line *a, size_t ml,
                        const litryn_glyph_geometry_line *b, litryn_i64 *by)
{
    *by = (litryn_i64)a->block_start - (litryn_i64)b->block_start;
    return (litryn_i64)a->baseline - (litryn_i64)b->baseline == *by &&
           (litryn_i64)a->block_end - (litryn_i64)b->block_end == *by &&
           litryn_inspection_line_top(&x->now.d, li, a->block_start) -
                   litryn_inspection_line_top(&x->was.d, ml, b->block_start) ==
               *by;
}

/* The proof that line li is line ml of the last display, which has its records, moved: `from`
 * SIZE_MAX, it is not. */
static litryn_line_move prove_line(proof *x, size_t li, size_t ml)
{
    litryn_line_move m = {.from = SIZE_MAX, .segment = SIZE_MAX};
    const litryn_glyph_geometry_line now = litryn_text_display_line_at(&x->now.d, li);
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(&x->was.d, ml);
    if (now.logical_length != was.logical_length ||
        !block_moved(x, li, &now, ml, &was, &m.block_by) ||
        !records_moved(x, li, &now, &was, &m.move))
    {
        return m;
    }
    m.from = ml;
    m.inline_by = (litryn_i64)now.inline_origin - (litryn_i64)was.inline_origin;
    return m;
}

/* The moves of page p's lines, the page matched to page q (SIZE_MAX: to none): each is proved
 * against the line at its place on that page, or the one the display matched to it. One with a gap
 * or a band is not, but the other may have had them: their regions and cells are of kinds no line
 * passes on. */
static litryn_result lines_add(proof *x, size_t p, size_t q)
{
    const litryn_text_display_view *d = &x->now.d;
    litryn_page_moves *out = x->out;
    const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, p);
    const litryn_lone_page alone = {.page = p, .at = out->lines.length};
    TRY(litryn_vector_append(&out->alone, &alone, 1));
    TRY(litryn_vector_reserve(&out->lines, out->lines.length + page.line_count));
    /* The first line of the page it matches, which has as many. */
    const size_t place =
        q == SIZE_MAX ? SIZE_MAX : litryn_text_display_page_at(&x->was.d, q).first_line;
    for (size_t k = 0; k < page.line_count; ++k)
    {
        const size_t li = page.first_line + k;
        const size_t ml = place != SIZE_MAX ? place + k
                          : d->line_matches ? d->line_matches[li]
                                            : SIZE_MAX;
        litryn_line_move m = {.from = SIZE_MAX, .segment = SIZE_MAX};
        if (ml != SIZE_MAX && !marked(&x->now, li))
        {
            m = prove_line(x, li, ml);
        }
        out->proved += m.from != SIZE_MAX;
        ++out->work.made;
        TRY(litryn_vector_append(&out->lines, &m, 1));
    }
    return LITRYN_OK;
}

static litryn_result side_init(side *x, const litryn_page_moves_side *q)
{
    TRY(litryn_text_display_get(litryn_render_frame_display(q->frame), &x->d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(q->frame), &x->s));
    x->s.records.near = &x->near;
    x->items = (litryn_item_walk){.view = &x->s, .targets = q->targets, .last = SIZE_MAX};
    x->gaps = q->gaps;
    x->bands = q->bands;
    return q->targets->view == litryn_render_frame_semantics(q->frame) &&
                   q->targets->mapping_count == x->s.mapping_count
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result prove(proof *x)
{
    const litryn_text_display_view *d = &x->now.d;
    for (size_t p = 0; (d->matched_pages || d->line_matches) && p < d->page_count; ++p)
    {
        if (!litryn_text_display_page_exact(d, p))
        {
            continue;
        }
        ++x->out->work.walked;
        const size_t q = litryn_text_display_previous_page(d, p);
        litryn_text_move flow[LITRYN_PAGE_FLOWS] = {{0}};
        if (!litryn_text_display_page_at(d, p).line_count)
        {
            x->out->pages += q != SIZE_MAX;
        }
        else if (q == p && page_moved(x, p, flow))
        {
            TRY(run_add(x->out, p, flow));
        }
        else
        {
            TRY(lines_add(x, p, q));
        }
        TRY(x->status);
    }
    return LITRYN_OK;
}

litryn_result litryn_page_moves_create(litryn_allocator a, const litryn_page_moves_side *now,
                                       const litryn_page_moves_side *last,
                                       const litryn_evaluated_taken *taken, litryn_page_moves *out)
{
    if (!now || !last || !out || !now->frame || !last->frame || !now->targets || !last->targets)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_page_moves){0};
    proof x = {.out = out,
               .taken = taken != NULL,
               .chunks = {.taken = taken},
               .beside = {.now = SIZE_MAX}};
    TRY(side_init(&x.now, now));
    TRY(side_init(&x.was, last));
    TRY(litryn_vector_init(&out->runs, a, sizeof(litryn_page_run), _Alignof(litryn_page_run)));
    TRY(litryn_vector_init(&out->alone, a, sizeof(litryn_lone_page), _Alignof(litryn_lone_page)));
    TRY(litryn_vector_init(&out->lines, a, sizeof(litryn_line_move), _Alignof(litryn_line_move)));
    TRY(litryn_vector_init(&out->reread, a, sizeof(litryn_reread), _Alignof(litryn_reread)));
    const litryn_result s = prove(&x);
    if (s != LITRYN_OK)
    {
        litryn_page_moves_destroy(out);
    }
    return s;
}

void litryn_page_moves_destroy(litryn_page_moves *m)
{
    litryn_vector_destroy(&m->runs);
    litryn_vector_destroy(&m->alone);
    litryn_vector_destroy(&m->lines);
    litryn_vector_destroy(&m->reread);
    *m = (litryn_page_moves){0};
}

/* The last of `count` things at or before page `page`, each beginning with its first page as a
 * size_t: tried where the reader stands and at the next one, then searched. `count` for none. */
static size_t at_page(const void *things, size_t count, size_t size, size_t near, size_t page)
{
#define PAGE_OF(i) (*(const size_t *)(const void *)((const unsigned char *)things + (i) * size))
    for (size_t i = near; i < count && i < near + 2; ++i)
    {
        if (PAGE_OF(i) <= page && (i + 1 == count || PAGE_OF(i + 1) > page))
        {
            return i;
        }
    }
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (PAGE_OF(mid) <= page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
#undef PAGE_OF
    return lo ? lo - 1 : count;
}

const litryn_page_run *litryn_page_moves_run(const litryn_page_moves *m, size_t *near, size_t page)
{
    const size_t i = at_page(m->runs.data, m->runs.length, sizeof(litryn_page_run), *near, page);
    if (i == m->runs.length)
    {
        return NULL;
    }
    *near = i;
    const litryn_page_run *run = (const litryn_page_run *)m->runs.data + i;
    return page < run->end ? run : NULL;
}

litryn_line_move *litryn_page_moves_lines(const litryn_page_moves *m, size_t *near, size_t page)
{
    const size_t i = at_page(m->alone.data, m->alone.length, sizeof(litryn_lone_page), *near, page);
    if (i == m->alone.length)
    {
        return NULL;
    }
    *near = i;
    const litryn_lone_page *alone = (const litryn_lone_page *)m->alone.data + i;
    return alone->page == page ? (litryn_line_move *)m->lines.data + alone->at : NULL;
}

const litryn_text_move *litryn_page_run_move(const litryn_page_run *run,
                                             const litryn_text_display_view *was, size_t page,
                                             size_t line)
{
    if (page < run->first || page >= run->end || page >= was->page_count)
    {
        return NULL;
    }
    const litryn_glyph_geometry_page lines = litryn_text_display_page_at(was, page);
    if (line < lines.first_line || line - lines.first_line >= lines.line_count)
    {
        return NULL;
    }
    const litryn_text_move *move = &run->flow[litryn_text_display_page_flow(was, page, line)];
    return move->known ? move : NULL;
}
