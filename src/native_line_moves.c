#include "native_edit_capture.h"
#include "page_semantic_items.h"

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Whether two lines' block positions differ by one amount, *by. */
static bool block_moved(const litryn_glyph_geometry_line *a, const litryn_glyph_geometry_line *b,
                        litryn_i64 *by)
{
    const litryn_i64 start = (litryn_i64)a->block_start - (litryn_i64)b->block_start;
    *by = start;
    return (litryn_i64)a->baseline - (litryn_i64)b->baseline == start &&
           (litryn_i64)a->block_end - (litryn_i64)b->block_end == start;
}

/* Whether line li's regions start `by` below line ml's: a framed line's top stops at its box's
 * (litryn_native_edit_line_top), as a column's first line raised by a first baseline does. */
static bool top_moved(const litryn_text_display_view *d, size_t li,
                      const litryn_text_display_view *o, size_t ml, litryn_i64 by)
{
    return litryn_native_edit_line_top(
               d, li, (int64_t)litryn_text_display_line_placed(d, li)->block_start) -
               litryn_native_edit_line_top(
                   o, ml, (int64_t)litryn_text_display_line_placed(o, ml)->block_start) ==
           by;
}

typedef struct line_items
{
    const litryn_page_semantics *pages;
    litryn_page_item_walk current, reference;
    bool verify, mismatch;
} line_items;

/* Whether paragraph i is one of the view's with text of its own, no caret's place alone. */
static bool holds_text(const litryn_evaluated_snapshot *s, size_t i)
{
    const litryn_text_paragraph_record *p =
        i < s->paragraph_count ? litryn_text_paragraph_of(&s->records, i) : NULL;
    return p && p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && !p->transient;
}

/* The proof that line li reads line ml's items moved (from SIZE_MAX: it does not). */
static litryn_line_move
prove_line(const litryn_text_display_view *d, const litryn_evaluated_snapshot *s,
           const litryn_forward_targets *targets, size_t li, const litryn_text_display_view *o,
           const litryn_evaluated_snapshot *ps, const litryn_forward_targets *previous_targets,
           size_t ml, line_items *items)
{
    litryn_line_move m = {.from = SIZE_MAX};
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was_value = litryn_text_display_line_at(o, ml);
    const litryn_glyph_geometry_line *was = &was_value;
    litryn_i64 dy = 0;
    if (!line->cluster_count || line->cluster_count != was->cluster_count ||
        line->logical_length != was->logical_length || !block_moved(line, was, &dy) ||
        !top_moved(d, li, o, ml, dy) || !holds_text(s, line->paragraph) ||
        !holds_text(ps, was->paragraph))
    {
        return m;
    }
    size_t lo = 0;
    size_t hi = 0;
    size_t plo = 0;
    size_t phi = 0;
    litryn_page_items_range(s, &items->current, line->logical_start,
                            line->logical_start + line->logical_length, &lo, &hi);
    /* The old display and its immutable signature belong to one capture.
     * Its item numbers save one search, never the comparison of the items. */
    const bool found = litryn_page_semantics_line_items(items->pages, was->page, ml, &plo, &phi);
    if (!found || items->verify)
    {
        size_t first = 0;
        size_t end = 0;
        litryn_page_items_range(ps, &items->reference, was->logical_start,
                                was->logical_start + was->logical_length, &first, &end);
        if (found && (first != plo || end != phi))
        {
            items->mismatch = true;
            return m;
        }
        plo = first;
        phi = end;
    }
    litryn_page_item_deltas by = {0};
    if (!litryn_page_items_equal(s, targets, lo, hi, line->logical_start, ps, previous_targets, plo,
                                 phi, was->logical_start, &by))
    {
        return m;
    }
    return (litryn_line_move){
        .from = ml,
        .lo = lo,
        .hi = hi,
        .was_lo = plo,
        .component = by.by[0],
        .target = by.by[1],
        .authority = by.by[2],
        .source = by.by[3],
        .inline_by = (litryn_i64)line->inline_origin - (litryn_i64)was->inline_origin,
        .block_by = dy,
        .have = (unsigned char)((by.have[0] ? 1u : 0u) | (by.have[1] ? 2u : 0u) |
                                (by.have[2] ? 4u : 0u) | (by.have[3] ? 8u : 0u))};
}

litryn_result litryn_line_moves_create(litryn_allocator a, const litryn_render_frame *frame,
                                       const litryn_forward_targets *targets,
                                       const litryn_native_gap_placements *gaps,
                                       const litryn_render_frame *previous,
                                       const litryn_forward_targets *previous_targets,
                                       const litryn_page_semantics *pages, bool verify,
                                       litryn_vector *out)
{
    if (!frame || !targets || !previous || !previous_targets || !out ||
        (gaps && gaps->frame != frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_text_display_view o;
    litryn_evaluated_snapshot s;
    litryn_evaluated_snapshot ps;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_text_display_get(litryn_render_frame_display(previous), &o));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(previous), &ps));
    litryn_text_near near = {0};
    litryn_text_near near_was = {0};
    s.records.near = &near; /* Both are read line after line. */
    ps.records.near = &near_was;
    if (targets->view != litryn_render_frame_semantics(frame) ||
        previous_targets->view != litryn_render_frame_semantics(previous) ||
        targets->mapping_count != s.mapping_count ||
        previous_targets->mapping_count != ps.mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector v = {0};
    TRY(litryn_vector_init(&v, a, sizeof(litryn_line_move), _Alignof(litryn_line_move)));
    if (!d.line_matches || !d.line_count)
    {
        *out = v;
        return LITRYN_OK;
    }
    litryn_result r = litryn_vector_reserve_exact(&v, d.line_count);
    const litryn_native_gap_placement *placed = gaps ? gaps->placements.data : NULL;
    size_t gap = 0;
    /* The display names one line of equal signature, which in repeated text may be another
     * paragraph's: then the line at the shift a single edit gives every later line, and the last
     * proved line's, are tried too, each of equal signature. */
    const long long shift = (long long)d.line_count - (long long)o.line_count;
    long long proved = 0;
    bool have_proved = false;
    line_items items = {.pages = pages,
                        .verify = verify,
                        .current = {.last = SIZE_MAX},
                        .reference = {.last = SIZE_MAX}};
    for (size_t li = 0, page = 0; r == LITRYN_OK && li < d.line_count; ++li)
    {
        litryn_line_move m = {.from = SIZE_MAX};
        /* A pending page's lines hold no records to prove: none moved. */
        const size_t pending = litryn_native_edit_skipped_end(&d, NULL, li, &page);
        if (pending != li)
        {
            litryn_line_move *none = (litryn_line_move *)v.data + li; /* Reserved above. */
            for (size_t k = 0; k < pending - li; ++k)
            {
                none[k] = m;
            }
            v.length = pending;
            li = pending - 1;
            continue;
        }
        while (gaps && gap < gaps->placements.length && placed[gap].line < li)
        {
            ++gap;
        }
        const bool gapped = gaps && gap < gaps->placements.length && placed[gap].line == li;
        const size_t candidates[3] = {
            d.line_matches[li],
            (long long)li - shift >= 0 ? (size_t)((long long)li - shift) : SIZE_MAX,
            have_proved && (long long)li + proved >= 0 ? (size_t)((long long)li + proved)
                                                       : SIZE_MAX};
        for (size_t k = 0; !gapped && d.line_matches[li] != SIZE_MAX && k < 3 && m.from == SIZE_MAX;
             ++k)
        {
            const size_t ml = candidates[k];
            /* A pending line holds no records to prove. */
            if (ml >= o.exact_lines || !litryn_text_display_line_exact(&o, ml) ||
                (k && (ml == candidates[0] || (k == 2 && ml == candidates[1]))))
            {
                continue;
            }
            if (k && !litryn_text_display_same_signature(&d, li, &o, ml))
            {
                continue;
            }
            m = prove_line(&d, &s, targets, li, &o, &ps, previous_targets, ml, &items);
        }
        if (m.from != SIZE_MAX)
        {
            proved = (long long)m.from - (long long)li;
            have_proved = true;
        }
        r = items.mismatch ? LITRYN_ERROR_INVALID_ARGUMENT : litryn_vector_append(&v, &m, 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

/* A move for each of `lines` lines, none of them known. */
static litryn_result no_moves(litryn_allocator a, size_t lines, litryn_vector *out)
{
    litryn_vector v = {0};
    TRY(litryn_vector_init(&v, a, sizeof(litryn_line_move), _Alignof(litryn_line_move)));
    TRY(litryn_vector_reserve_exact(&v, lines));
    litryn_line_move *m = v.data;
    for (size_t l = 0; l < lines; ++l)
    {
        m[l] = (litryn_line_move){.from = SIZE_MAX};
    }
    v.length = lines;
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_line_moves_add_pages(litryn_allocator a, const litryn_render_frame *frame,
                                          const litryn_forward_targets *targets,
                                          const litryn_native_gap_placements *gaps,
                                          const litryn_render_frame *previous,
                                          const litryn_forward_targets *previous_targets,
                                          const litryn_page_semantics *pages, bool verify,
                                          const size_t *same_pages, litryn_vector *moves)
{
    if (!frame || !targets || !previous || !previous_targets || !same_pages || !moves ||
        (gaps && gaps->frame != frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_text_display_view o;
    litryn_evaluated_snapshot s;
    litryn_evaluated_snapshot ps;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_text_display_get(litryn_render_frame_display(previous), &o));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(previous), &ps));
    litryn_text_near near = {0};
    litryn_text_near near_was = {0};
    s.records.near = &near; /* Both are read line after line. */
    ps.records.near = &near_was;
    if (targets->view != litryn_render_frame_semantics(frame) ||
        previous_targets->view != litryn_render_frame_semantics(previous) ||
        targets->mapping_count != s.mapping_count ||
        previous_targets->mapping_count != ps.mapping_count ||
        (moves->length && moves->length != d.line_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_gap_placement *placed = gaps ? gaps->placements.data : NULL;
    size_t gap = 0;
    line_items items = {.pages = pages,
                        .verify = verify,
                        .current = {.last = SIZE_MAX},
                        .reference = {.last = SIZE_MAX}};
    for (size_t p = 0; d.matches && p < d.page_count; ++p)
    {
        const size_t q = d.matches[p];
        if (q == SIZE_MAX || same_pages[p] != SIZE_MAX || q >= o.page_count || p >= d.exact_pages ||
            q >= o.exact_pages ||
            litryn_text_display_page_at(&d, p).line_count !=
                litryn_text_display_page_at(&o, q).line_count)
        {
            continue;
        }
        if (!moves->length)
        {
            TRY(no_moves(a, d.line_count, moves));
        }
        litryn_line_move *m = moves->data;
        for (size_t k = 0; k < litryn_text_display_page_at(&d, p).line_count; ++k)
        {
            const size_t li = litryn_text_display_page_at(&d, p).first_line + k;
            while (gaps && gap < gaps->placements.length && placed[gap].line < li)
            {
                ++gap;
            }
            const bool gapped = gaps && gap < gaps->placements.length && placed[gap].line == li;
            if (!gapped && m[li].from == SIZE_MAX)
            {
                m[li] = prove_line(&d, &s, targets, li, &o, &ps, previous_targets,
                                   litryn_text_display_page_at(&o, q).first_line + k, &items);
            }
        }
    }
    return items.mismatch ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}
