#include "page_moves.h"
#include "inspection_capture.h"
#include "item_moves.h"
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
    litryn_native_gaps gaps;
    const litryn_vector *bands;
    litryn_text_cursor text; /* Of the chunks its lines' text is in. */
    bool parted;             /* Some paragraph is in several: else each is in that of its number. */
} side;

/* The evaluated range, narrowed to the chunks whose targets move
 * together. No movement is known for a row whose targets changed. */
typedef struct stretch
{
    litryn_evaluated_cursor chunks;
    litryn_text_move move;
} stretch;

/* Paragraph `now`, made again, beside paragraph `was` of the last view, which a line of it is
 * matched to: where each one's text stands, whether both have any (it is not but the place of a
 * caret), and whether the one reads as the other, in targets alike. */
typedef struct pair
{
    size_t now, was;
    size_t start[2], length[2];
    bool text, same;
} pair;

typedef struct proof
{
    side now, was;
    size_t origin; /* Reading the rebuilt lines in display order. */
    const litryn_evaluated_taken *taken;
    /* Reading another flow on this page leaves each at its stretch for the next page. */
    stretch flow[LITRYN_PAGE_FLOWS];
    pair beside; /* The pair last compared. */
    bool gapped; /* Either text holds a gap. */
    /* Of each flow the line after the last run's last one, in the one text and the other. */
    size_t past[LITRYN_PAGE_FLOWS][2];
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

/* Chunks of a text, both ends among them. */
typedef struct chunk_range
{
    size_t first, last;
} chunk_range;

/* The chunks the text of paragraphs [first, last] is in. */
static chunk_range paragraph_chunks(side *x, size_t first, size_t last)
{
    const litryn_text_sequence *of = x->s.records.chunks;
    return x->parted
               ? (chunk_range){litryn_text_place_of_paragraph(&x->text, of, first)->index,
                               litryn_text_place_of_paragraph(&x->text, of, last + 1)->index - 1}
               : (chunk_range){first, last};
}

/* The chunks a line's text is in: of an empty one those it stands at. */
static chunk_range line_chunks(side *x, const litryn_glyph_geometry_line *l)
{
    chunk_range c = paragraph_chunks(x, l->paragraph, l->paragraph);
    if (c.first != c.last)
    {
        const litryn_text_sequence *of = x->s.records.chunks;
        const size_t end = l->logical_start + (l->logical_length ? l->logical_length - 1 : 0);
        const size_t first =
            litryn_text_cursor_seek_byte(&x->text, of, l->logical_start, !l->logical_length)->index;
        const size_t last = litryn_text_cursor_seek_byte(&x->text, of, end, false)->index;
        c.first = first > c.first ? first : c.first;
        c.last = last < c.last ? last : c.last;
    }
    return c;
}

/* The chunks the text of page p's lines of flow `flow`, of which it has some, is in. */
static chunk_range page_chunks(side *x, size_t p, unsigned flow)
{
    const litryn_text_display_page_lines *page = &x->d.page_lines[p];
    const litryn_text_display_line_chunk *c = page->chunk;
    const size_t base = page->from[flow].paragraph;
    if (!x->parted || !c->in_order)
    {
        return paragraph_chunks(x, base + c->flows[flow].least, base + c->flows[flow].greatest);
    }
    size_t first = 0;
    size_t last = c->count - 1;
    for (; c->lines[first].flow != flow; ++first)
    {
    }
    for (; c->lines[last].flow != flow; --last)
    {
    }
    const litryn_glyph_geometry_line a =
        litryn_text_display_line_at(&x->d, page->first_line + first);
    const litryn_glyph_geometry_line b =
        litryn_text_display_line_at(&x->d, page->first_line + last);
    return (chunk_range){line_chunks(x, &a).first, line_chunks(x, &b).last};
}

/* The chunk target `id` is of. */
static size_t target_chunk(side *x, size_t id)
{
    (void)litryn_forward_target_at(x->items.targets, &x->items.target, id);
    return x->items.target.row;
}

/* Chunk i must have been kept from this very chunk of the last view. Equal paint and logical
 * offsets can name many consecutive empty paragraphs. */
static const stretch *stretch_of(proof *x, unsigned flow, size_t i, size_t was)
{
    stretch *s = &x->flow[flow];
    litryn_evaluated_cursor *chunks = &s->chunks;
    if (!x->taken || was == SIZE_MAX)
    {
        return NULL;
    }
    if (i >= chunks->first && i < chunks->end)
    {
        return s->move.known && litryn_evaluated_kept(chunks, i) == was ? s : NULL;
    }
    chunks->taken = x->taken;
    const size_t from = litryn_evaluated_kept(chunks, i);
    if (from != was)
    {
        s->move.known = 0;
        if (from != SIZE_MAX)
        {
            /* The actual supplying chunk may still be requested. */
            chunks->end = chunks->first;
        }
        return NULL;
    }
    const size_t first = chunks->first;
    litryn_forward_moved targets;
    if (!litryn_forward_rows_moved(x->now.items.targets, i, x->was.items.targets, was,
                                   &chunks->first, &chunks->end, &targets))
    {
        s->move.known = 0;
        chunks->first = i;
        chunks->end = i + 1;
        chunks->was_first = was;
        return NULL;
    }
    /* The narrower range still names the same supplying chunks. */
    chunks->was_first += chunks->first - first;
    size_t a[LITRYN_MOVES] = {[LITRYN_MOVE_TARGET] = targets.target,
                              [LITRYN_MOVE_GROUP] = targets.group};
    size_t b[LITRYN_MOVES] = {0};
    numbers_at(&x->now, i, a);
    numbers_at(&x->was, was, b);
    for (unsigned k = 0; k < LITRYN_MOVES; ++k)
    {
        s->move.known |= 1u << k;
        s->move.by[k] = a[k] - b[k];
    }
    return s;
}

/* Whether chunks `now` are chunks `was` of the last view, moved as *move knows, all by one
 * amount. */
static bool chunks_moved(proof *x, unsigned flow, chunk_range now, chunk_range was,
                         litryn_text_move *move)
{
    if (now.last - now.first != was.last - was.first)
    {
        return false;
    }
    for (size_t i = now.first; i <= now.last;)
    {
        const stretch *s = stretch_of(x, flow, i, was.first + (i - now.first));
        if (!s || !litryn_text_move_join(move, &s->move))
        {
            return false;
        }
        i = s->chunks.end;
    }
    return now.first <= now.last;
}

/* How many bands stand before line `line`. */
static size_t bands_before(const side *x, size_t line)
{
    const litryn_inspection_band *bands = x->bands ? x->bands->data : NULL;
    size_t lo = 0;
    size_t hi = x->bands ? x->bands->length : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (bands[mid].line < line)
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

/* Whether gap `a` stands where gap `b` of the last display did, moved by `dx` and `dy`. */
static bool gap_moved(const litryn_native_gap_placement *a, const litryn_native_gap_placement *b,
                      litryn_i64 dx, litryn_i64 dy)
{
    return a->x - b->x == dx && a->left - b->left == dx && a->right - b->right == dx &&
           a->top - b->top == dy && a->bottom - b->bottom == dy &&
           a->singleton_right == b->singleton_right;
}

/* Whether line li, matched to line ml of the last display and moved from there by `dx` and `dy`,
 * has the gaps that one had, moved with it: each of a row not made again, moved as *move knows. */
static bool gaps_moved(proof *x, unsigned flow, size_t li, size_t ml, litryn_i64 dx, litryn_i64 dy,
                       litryn_text_move *move)
{
    litryn_native_gaps_line(&x->now.gaps, li);
    litryn_native_gaps_line(&x->was.gaps, ml);
    for (;;)
    {
        litryn_native_gap_placement a;
        litryn_native_gap_placement b;
        const bool more = litryn_native_gaps_next(&x->now.gaps, &a);
        if (more != litryn_native_gaps_next(&x->was.gaps, &b))
        {
            return false;
        }
        if (!more)
        {
            return true;
        }
        const stretch *s =
            stretch_of(x, flow, target_chunk(&x->now, a.target), target_chunk(&x->was, b.target));
        if (!s || a.target - b.target != s->move.by[LITRYN_MOVE_TARGET] ||
            !gap_moved(&a, &b, dx, dy) || !litryn_text_move_join(move, &s->move))
        {
            return false;
        }
    }
}

/* The same of page p's lines of flow `flow` that meet its lines on an earlier page, or with `after`
 * on a later one: they begin where the first does there, or end where the last does (native_gap.h).
 * Any may where the page has them in another order than the text. */
static bool edge_moved(proof *x, unsigned flow, size_t p, bool after, litryn_text_move *move)
{
    const litryn_text_display_page_lines *page = &x->now.d.page_lines[p];
    const litryn_text_display_line_chunk *c = page->chunk;
    size_t edge = 0; /* As the chunk's lines hold it: the first begins at zero. */
    for (size_t k = 0; after && k < c->count; ++k)
    {
        const litryn_glyph_geometry_line *l = &c->lines[k];
        edge = l->flow == flow ? l->logical_start + l->logical_length : edge;
    }
    for (size_t k = 0; k < c->count; ++k)
    {
        const litryn_glyph_geometry_line *l = &c->lines[k];
        const size_t at = l->logical_start + (after ? l->logical_length : 0);
        if (l->flow == flow && (at == edge || !c->in_order) &&
            !gaps_moved(x, flow, page->first_line + k, x->was.d.page_lines[p].first_line + k, 0, 0,
                        move))
        {
            return false;
        }
    }
    return true;
}

/* Whether `length` bytes of the text from `now` on are those of the last one's from `was` on. */
static bool bytes_same(proof *x, size_t now, size_t was, size_t length)
{
    return litryn_text_sequence_bytes_same(x->now.s.records.chunks, &x->now.text, now,
                                           x->was.s.records.chunks, &x->was.text, was, length);
}

/* Whether paragraph `now` has the targets paragraph `was` of the last view had, chunk by chunk. */
static bool targets_same(proof *x, size_t now, size_t was)
{
    const chunk_range a = paragraph_chunks(&x->now, now, now);
    const chunk_range b = paragraph_chunks(&x->was, was, was);
    bool same = a.last - a.first == b.last - b.first;
    for (size_t i = a.first; same && i <= a.last; ++i)
    {
        size_t first = i;
        size_t end = i + 1;
        litryn_forward_moved targets;
        same = litryn_forward_rows_moved(x->now.items.targets, i, x->was.items.targets,
                                         b.first + (i - a.first), &first, &end, &targets);
    }
    return same;
}

static const pair *pair_of(proof *x, size_t now, size_t was)
{
    pair *g = &x->beside;
    if (g->now != now || g->was != was)
    {
        const litryn_text_paragraph a = litryn_text_paragraph_get(&x->now.s.records, now);
        const litryn_text_paragraph b = litryn_text_paragraph_get(&x->was.s.records, was);
        *g = (pair){.now = now,
                    .was = was,
                    .start = {a.logical_start, b.logical_start},
                    .length = {a.logical_length, b.logical_length},
                    .text = !a.record->transient && !b.record->transient};
        g->same = g->text && g->length[0] == g->length[1] &&
                  bytes_same(x, g->start[0], g->start[1], g->length[0]) &&
                  targets_same(x, now, was);
    }
    return g;
}

/* A line of the paragraph shows what a line of the last display did, the text around it another
 * (litryn_page_moves.reread). */
static bool reread(proof *x, size_t paragraph)
{
    litryn_vector *v = &x->out->reread;
    if (!v->length || ((const size_t *)v->data)[v->length - 1] != paragraph)
    {
        x->status = litryn_vector_append(v, &paragraph, 1);
    }
    return x->status == LITRYN_OK;
}

/* Whether what line `now` reads is what line `was` of the last display read, moved as *move knows,
 * all by one amount a kind. The stretches of its chunks tell it, or, one of these made again, a
 * comparison: of its bytes, of whether it begins its paragraph, and of who gives its words
 * (litryn_items_moved). One holding nothing, or an empty body's caret, is not compared: what it
 * reads is its paragraph's own. */
static bool records_moved(proof *x, const litryn_glyph_geometry_line *now,
                          const litryn_glyph_geometry_line *was, litryn_text_move *move)
{
    litryn_text_move moved = {0};
    if (chunks_moved(x, now->flow, line_chunks(&x->now, now), line_chunks(&x->was, was), &moved) &&
        moved.by[LITRYN_MOVE_LOGICAL] == now->logical_start - was->logical_start)
    {
        return litryn_text_move_join(move, &moved);
    }
    const pair *g = pair_of(x, now->paragraph, was->paragraph);
    const size_t length = now->logical_length;
    const size_t before = now->logical_start - g->start[0];
    const size_t was_before = was->logical_start - g->start[1];
    if (!length || !g->text || (before == 0) != (was_before == 0) ||
        !bytes_same(x, now->logical_start, was->logical_start, length) ||
        !litryn_text_move_add(move, LITRYN_MOVE_LOGICAL, now->logical_start, was->logical_start))
    {
        return false;
    }
    ++x->out->work.compared;
    return litryn_items_moved(&x->now.items, now->logical_start, length, &x->was.items,
                              was->logical_start, move) &&
           ((g->same && before == was_before) || reread(x, now->paragraph));
}

/* Whether page p, whose lines are as the last display's page p had them, has the gaps each had and
 * reads what it read, all of a flow by one amount a kind. */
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
        const size_t li = to.first_line + k;
        const size_t ml = from.first_line + k;
        const litryn_glyph_geometry_line now = litryn_text_display_line_at(&x->now.d, li);
        const litryn_glyph_geometry_line was = litryn_text_display_line_at(&x->was.d, ml);
        litryn_text_move *move = &flow[now.flow];
        if ((x->gapped && !gaps_moved(x, now.flow, li, ml, 0, 0, move)) ||
            !records_moved(x, &now, &was, move))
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
    bool as_one = true; /* No chunk of its lines was made again. */
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (!to->chunk->flows[f].count)
        {
            continue;
        }
        const litryn_text_display_line_base *a = &to->from[f];
        const litryn_text_display_line_base *b = &from->from[f];
        as_one =
            as_one && litryn_text_move_add(&flow[f], LITRYN_MOVE_LOGICAL, a->logical, b->logical) &&
            chunks_moved(x, f, page_chunks(&x->now, p, f), page_chunks(&x->was, p, f), &flow[f]);
    }
    return as_one || lines_moved(x, p, flow);
}

/* Whether page p's lines stand in both texts right after those of `run`, which ends there: then no
 * line of a page outside it met any of them there (native_gap.h). */
static bool follows(const proof *x, const litryn_page_run *run, size_t p)
{
    const litryn_text_display_page_lines *now = &x->now.d.page_lines[p];
    const litryn_text_display_page_lines *was = &x->was.d.page_lines[p];
    bool all = now->chunk->in_order && now[-1].chunk->in_order && was->chunk->in_order &&
               was[-1].chunk->in_order;
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        all = all && (!now->chunk->flows[f].count || !run->flow[f].known ||
                      (now->from[f].line == x->past[f][0] && was->from[f].line == x->past[f][1]));
    }
    return all;
}

/* Page p, moved, in the last run where that goes on so far. */
static litryn_result run_add(proof *x, size_t p, const litryn_text_move flow[LITRYN_PAGE_FLOWS])
{
    litryn_page_moves *out = x->out;
    litryn_page_run *last =
        out->runs.length ? (litryn_page_run *)out->runs.data + out->runs.length - 1 : NULL;
    litryn_page_run run = last ? *last : (litryn_page_run){0};
    bool joins = last && run.end == p && (!x->gapped || follows(x, &run, p));
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        const size_t count = x->now.d.page_lines[p].chunk->flows[f].count;
        joins = joins && litryn_text_move_join(&run.flow[f], &flow[f]);
        if (count)
        {
            x->past[f][0] = x->now.d.page_lines[p].from[f].line + count;
            x->past[f][1] = x->was.d.page_lines[p].from[f].line + count;
        }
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
    m.inline_by = (litryn_i64)now.inline_origin - (litryn_i64)was.inline_origin;
    if (now.logical_length == was.logical_length &&
        block_moved(x, li, &now, ml, &was, &m.block_by) &&
        (!x->gapped || gaps_moved(x, now.flow, li, ml, m.inline_by, m.block_by, &m.move)) &&
        records_moved(x, &now, &was, &m.move))
    {
        m.from = ml;
    }
    return m;
}

/* The moves of page p's lines, the page matched to page q (SIZE_MAX: to none): each is proved
 * against the line at its place on that page, or the origin carried by the glyph runs. One with a
 * band is not, but the other may have had one: its region is of a kind no line passes on. */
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
        const size_t ml =
            place != SIZE_MAX ? place + k : litryn_text_display_read_origin(d, li, &x->origin);
        litryn_line_move m = {.from = SIZE_MAX, .segment = SIZE_MAX};
        if (ml != SIZE_MAX && bands_before(&x->now, li) == bands_before(&x->now, li + 1))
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
    x->bands = q->bands;
    x->parted = litryn_text_sequence_flags(x->s.records.chunks) & LITRYN_TEXT_PART_PARTED;
    TRY(litryn_native_gaps_of(q->frame, q->targets, &x->gaps));
    return q->targets->mapping_count == x->s.mapping_count ? LITRYN_OK
                                                           : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result prove_pages(proof *x)
{
    const litryn_text_display_view *d = &x->now.d;
    litryn_edit_walk pages = {0};
    for (size_t p = 0; (d->matched_pages || d->matched_lines) && p < d->page_count; ++p)
    {
        if (!litryn_text_display_page_exact(d, p))
        {
            continue;
        }
        ++x->out->work.walked;
        const size_t q = litryn_text_display_previous_page(d, p, &pages);
        litryn_text_move flow[LITRYN_PAGE_FLOWS] = {{0}};
        if (!litryn_text_display_page_at(d, p).line_count)
        {
            x->out->pages += q != SIZE_MAX;
        }
        else if (q == p && page_moved(x, p, flow))
        {
            TRY(run_add(x, p, flow));
        }
        TRY(x->status);
    }
    return LITRYN_OK;
}

/* A table can use the proof of its lines before its repeated heads and
 * feet are known. Compare their bands afterwards. Throughout a run the
 * pages and line counts match, so each line moves by the same amount. */
static bool bands_moved(const proof *x, size_t first, size_t end)
{
    const litryn_text_display_view *d = &x->now.d;
    const size_t a = litryn_text_display_page_at(d, first).first_line;
    const size_t b = litryn_text_display_page_at(&x->was.d, first).first_line;
    const litryn_glyph_geometry_page last = litryn_text_display_page_at(d, end - 1);
    const size_t count = last.first_line + last.line_count - a;
    const size_t i = bands_before(&x->now, a);
    const size_t j = bands_before(&x->was, b);
    const size_t n = bands_before(&x->now, a + count) - i;
    if (bands_before(&x->was, b + count) - j != n)
    {
        return false;
    }
    for (size_t k = 0; k < n; ++k)
    {
        const litryn_inspection_band *now = x->now.bands->data;
        const litryn_inspection_band *was = x->was.bands->data;
        if (now[i + k].line - was[j + k].line != a - b || now[i + k].top != was[j + k].top ||
            now[i + k].bottom != was[j + k].bottom)
        {
            return false;
        }
    }
    return true;
}

/* The first and the last page of a run that have lines of each flow: SIZE_MAX for a flow it has
 * none of. */
typedef struct ends
{
    size_t of[LITRYN_PAGE_FLOWS][2];
} ends;

static ends ends_of(const proof *x, const litryn_page_run *run)
{
    ends e;
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        size_t first = run->first;
        size_t last = run->end - 1;
        while (run->flow[f].known && !x->now.d.page_lines[first].chunk->flows[f].count)
        {
            ++first;
        }
        while (run->flow[f].known && !x->now.d.page_lines[last].chunk->flows[f].count)
        {
            --last;
        }
        e.of[f][0] = run->flow[f].known ? first : SIZE_MAX;
        e.of[f][1] = run->flow[f].known ? last : SIZE_MAX;
    }
    return e;
}

/* Whether pages [first, end) of `run` have the bands they had and, where its lines meet those of
 * pages outside it, the gaps. */
static bool marks_moved(proof *x, litryn_page_run *run, const ends *e, size_t first, size_t end)
{
    bool moved = bands_moved(x, first, end);
    for (unsigned k = 0; moved && x->gapped && k < 2 * LITRYN_PAGE_FLOWS; ++k)
    {
        const size_t p = e->of[k / 2][k % 2];
        moved = p < first || p >= end || edge_moved(x, k / 2, p, k % 2, &run->flow[k / 2]);
    }
    return moved;
}

/* Split only the runs that contain a page with different bands or gaps. */
static litryn_result check_runs(proof *x, litryn_vector *kept)
{
    litryn_page_moves *out = x->out;
    litryn_page_run *runs = out->runs.data;
    const size_t count = out->runs.length;
    size_t before = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const ends e = ends_of(x, &runs[i]);
        if (marks_moved(x, &runs[i], &e, runs[i].first, runs[i].end))
        {
            continue;
        }
        litryn_page_run run = runs[i];
        TRY(litryn_vector_append(kept, runs + before, i - before));
        before = i + 1;
        const size_t end = run.end;
        for (size_t p = run.first; p < end; ++p)
        {
            if (!marks_moved(x, &run, &e, p, p + 1))
            {
                if (p > run.first)
                {
                    run.end = p;
                    TRY(litryn_vector_append(kept, &run, 1));
                }
                run.first = p + 1;
                --out->pages;
            }
        }
        if (run.first < end)
        {
            run.end = end;
            TRY(litryn_vector_append(kept, &run, 1));
        }
    }
    if (before)
    {
        TRY(litryn_vector_append(kept, runs + before, count - before));
        out->work.made += kept->length;
        litryn_vector_destroy(&out->runs);
        out->runs = *kept;
        *kept = (litryn_vector){0};
    }
    return LITRYN_OK;
}

static litryn_result prove_lines(proof *x)
{
    const litryn_text_display_view *d = &x->now.d;
    if (!d->matched_pages && !d->matched_lines)
    {
        return LITRYN_OK;
    }
    litryn_page_moves *out = x->out;
    if (x->now.bands->length || x->was.bands->length || x->gapped)
    {
        litryn_vector kept;
        TRY(litryn_vector_init(&kept, out->runs.allocator, sizeof(litryn_page_run),
                               _Alignof(litryn_page_run)));
        const litryn_result r = check_runs(x, &kept);
        litryn_vector_destroy(&kept);
        TRY(r);
    }
    /* Every other page takes a proof a line, including the pages a
     * changed band excluded. Skip a whole run at a time. */
    const litryn_page_run *runs = out->runs.data;
    litryn_edit_walk pages = {0};
    size_t p = 0;
    for (size_t i = 0; i <= out->runs.length; ++i)
    {
        const size_t end = i < out->runs.length ? runs[i].first : d->page_count;
        for (; p < end; ++p)
        {
            if (litryn_text_display_page_exact(d, p) &&
                litryn_text_display_page_at(d, p).line_count)
            {
                TRY(lines_add(x, p, litryn_text_display_previous_page(d, p, &pages)));
                TRY(x->status);
            }
        }
        if (i < out->runs.length)
        {
            p = runs[i].end;
        }
    }
    return LITRYN_OK;
}

static litryn_result walk(const litryn_page_comparison *q, litryn_page_moves *out, bool lines)
{
    proof x = {.out = out, .taken = q->taken, .beside = {.now = SIZE_MAX}};
    TRY(side_init(&x.now, &q->now));
    TRY(side_init(&x.was, &q->last));
    x.gapped = litryn_native_gaps_any(&x.now.gaps) || litryn_native_gaps_any(&x.was.gaps);
    return lines ? prove_lines(&x) : prove_pages(&x);
}

litryn_result litryn_page_moves_begin(litryn_allocator a, const litryn_page_comparison *q,
                                      litryn_page_moves *out)
{
    if (!q || !out || !q->now.frame || !q->last.frame || !q->now.targets || !q->last.targets ||
        !q->now.bands || !q->last.bands)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_page_moves){0};
    TRY(litryn_vector_init(&out->runs, a, sizeof(litryn_page_run), _Alignof(litryn_page_run)));
    TRY(litryn_vector_init(&out->alone, a, sizeof(litryn_lone_page), _Alignof(litryn_lone_page)));
    TRY(litryn_vector_init(&out->lines, a, sizeof(litryn_line_move), _Alignof(litryn_line_move)));
    TRY(litryn_vector_init(&out->reread, a, sizeof(size_t), _Alignof(size_t)));
    return walk(q, out, false);
}

litryn_result litryn_page_moves_finish(const litryn_page_comparison *q, litryn_page_moves *out)
{
    return walk(q, out, true);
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
