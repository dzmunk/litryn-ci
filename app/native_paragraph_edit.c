#include "native_paragraph_edit.h"
#include "evaluated_html.h"
#include "native_semantics.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

/* Whether a paragraph's text is its own Text's alone, with nothing another paragraph or page reads
 * or that reads them: no generated text, marker, object, maths, tab, hard break or fixed space. */
static bool plain_paragraph(const litryn_evaluated_snapshot *v, size_t paragraph)
{
    const litryn_text_paragraph *q = &v->paragraphs[paragraph];
    if (q->kind != LITRYN_TEXT_PARAGRAPH_TEXT || q->list_marker || q->object || q->continues ||
        q->transient || q->heading_level || q->edge || q->marker_origin.length || !q->item_count)
    {
        return false;
    }
    size_t at = 0;
    for (size_t i = 0; i < q->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(v, &at, q->first_item + i);
        if (item.kind != LITRYN_TEXT_ITEM_TEXT && item.kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
            item.kind != LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY)
        {
            return false;
        }
    }
    at = 0;
    for (size_t i = 0; i < q->mapping_count; ++i)
    {
        const litryn_text_mapping m =
            litryn_text_mapping_at(&v->records, &at, q->first_mapping + i);
        /* Its own Text's, or exterior trivia a paragraph end suppresses: real source. */
        const bool own =
            m.owner.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(m.text);
        const bool trivia = m.owner.domain == LITRYN_FLOW_SOURCE_TRIVIA &&
                            m.role == LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY;
        if ((!own && !trivia) || m.generated_length || m.origin.source_entry)
        {
            return false;
        }
    }
    return true;
}

/* Whether an empty paragraph's marker (a `\blankline`'s bytes, which no chunk maps) moved by
 * `source` from the last paragraph `x` to `y`: in this file by it, in an included one not at
 * all. */
static bool marker_moved(const litryn_text_paragraph *x, const litryn_text_paragraph *y,
                         litryn_i64 source)
{
    const litryn_authored_origin a = x->marker_origin;
    const litryn_authored_origin b = y->marker_origin;
    return a.length == b.length && a.source_entry == b.source_entry &&
           (!a.length || b.start - a.start == (a.source_entry ? 0 : (size_t)source));
}

/* Whether a story's last capture holds nothing that one paragraph's text could change elsewhere:
 * links, maths, labels, headings, figures, tables and paragraph boxes but footnote areas'. A
 * footnote's mark is a span, which the edit moves with the paragraphs past it. */
/* Whether the story holds nothing another paragraph or page reads (`read` false), or only what
 * its realization's reads name: headings, labels and links, which a contents or a reference reads
 * (`read` true). */
static bool plain_story(const litryn_native_presentation *was, bool read,
                        litryn_stage_count *semantics)
{
    semantics->compared += 2; /* Its links and formulas, counted by its chunks. */
    return (read || (!litryn_native_semantics_links(was) && !was->labels.length &&
                     !was->headings.length)) &&
           !litryn_native_semantics_formulas(was) && !was->placed_tables.length &&
           !was->placed_figures.length && !was->figures.length && !was->text_boxed &&
           !was->table_paints.length && !was->table_repeats.length;
}

/* Several paragraphs' records changed in place, each replaced by one: whether every other chunk is
 * the last one's moved by the differences of the changed ones before it, so that the hold may ask
 * their lines alone to stand (`alone`, `held`). The outcome stays RECORDS: the edit is not one
 * paragraph's, and layout and the stages after it take nothing from the last capture. */
static litryn_result held_in_place(litryn_allocator a, const litryn_evaluated_snapshot *x,
                                   const litryn_evaluated_snapshot *y, size_t changed,
                                   litryn_native_paragraph_edit *edit)
{
    edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
    const size_t count = edit->chunk_count;
    const litryn_text_chunk_place *xc = x->records.chunks;
    const litryn_text_chunk_place *yc = y->records.chunks;
    /* The text past the paragraphs is the last one's at its place. */
    if (edit->chunks[count - 1] == SIZE_MAX || y->identity.source_length > (size_t)INT64_MAX ||
        x->identity.source_length > (size_t)INT64_MAX)
    {
        return LITRYN_OK;
    }
    size_t logical = 0, items = 0, mappings = 0; /* Modular: exact either way. */
    litryn_u64 source = 0;
    bool known = true; /* Whether `source` is the shift past the last changed paragraph. */
    for (size_t i = 0; i < count; ++i)
    {
        if (edit->chunks[i] == SIZE_MAX)
        {
            if (x->paragraphs[i].context != y->paragraphs[i].context)
            {
                return LITRYN_OK;
            }
            logical += (yc[i + 1].logical - yc[i].logical) - (xc[i + 1].logical - xc[i].logical);
            items += (yc[i + 1].item - yc[i].item) - (xc[i + 1].item - xc[i].item);
            mappings += (yc[i + 1].mapping - yc[i].mapping) - (xc[i + 1].mapping - xc[i].mapping);
            known = false;
            continue;
        }
        const bool based = x->bases[i].source != UINT64_MAX;
        if (edit->chunks[i] != i || yc[i].logical - xc[i].logical != logical ||
            yc[i].item - xc[i].item != items || yc[i].mapping - xc[i].mapping != mappings ||
            based != (y->bases[i].source != UINT64_MAX))
        {
            return LITRYN_OK;
        }
        /* A chunk's base states the shift past the paragraphs before it; one with none, an empty
         * paragraph's marker, needs it stated already. */
        if (based && !known)
        {
            source = y->bases[i].source - x->bases[i].source;
            known = true;
        }
        if ((based && y->bases[i].source - x->bases[i].source != source) ||
            (i < y->paragraph_count && !known && x->paragraphs[i].marker_origin.length) ||
            (i < y->paragraph_count &&
             !marker_moved(&x->paragraphs[i], &y->paragraphs[i], (litryn_i64)source)))
        {
            return LITRYN_OK;
        }
    }
    TRY(litryn_allocate(a, changed * sizeof(size_t), _Alignof(size_t), (void **)&edit->held));
    edit->held_count = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (edit->chunks[i] == SIZE_MAX)
        {
            edit->held[edit->held_count++] = i;
        }
    }
    edit->paragraph = edit->held[0];
    edit->count = edit->was_count = 1;
    edit->alone = true;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_records(litryn_allocator a, const litryn_native_presentation *was,
                                         const litryn_evaluated_view *now, bool verify,
                                         litryn_native_paragraph_edit *edit,
                                         litryn_stage_count *semantics)
{
    const litryn_evaluated_view *last = litryn_render_frame_semantics(was->frame);
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    TRY(litryn_evaluated_get(last, &x));
    TRY(litryn_evaluated_get(now, &y));
    if (!y.paragraph_count || !x.paragraph_count ||
        x.records.chunk_count != x.paragraph_count + 1 ||
        y.records.chunk_count != y.paragraph_count + 1)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_PARAGRAPHS;
        return LITRYN_OK;
    }
    const bool plain = plain_story(was, edit->reads_kept, semantics);
    if (!plain && !edit->ask_alone)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
        return LITRYN_OK;
    }
    const size_t count = y.paragraph_count + 1;
    TRY(litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&edit->chunks));
    edit->chunk_count = count;
    size_t p = 0;
    size_t m = 1;
    size_t n = 1;
    if (x.paragraph_count == y.paragraph_count)
    {
        bool contexts = false;
        TRY(litryn_snapshot_contexts_match(last, now, &contexts));
        if (!contexts)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTEXTS;
            return LITRYN_OK;
        }
        size_t changed = 0;
        TRY(litryn_snapshot_chunks_in_place(last, now, edit->chunks, count, verify, &changed));
        if (changed > 1 && edit->ask_alone)
        {
            return held_in_place(a, &x, &y, changed, edit);
        }
        while (p < count && edit->chunks[p] != SIZE_MAX)
        {
            ++p;
        }
        if (changed != 1)
        {
            p = count;
        }
    }
    else
    {
        TRY(litryn_snapshot_chunks_range(last, now, edit->chunks, count, verify, &p, &m, &n));
        /* Paragraphs added whole replaced none, and none replaced ones taken away whole: a plain
         * one beside them, unchanged, then stands on both sides. */
        if (!m != !n && p && plain_paragraph(&y, p - 1))
        {
            --p;
            ++m;
            ++n;
        }
        else if (!m != !n && p + n < y.paragraph_count)
        {
            ++m;
            ++n;
        }
    }
    if (p >= y.paragraph_count || !m || !n || p + m > x.paragraph_count ||
        p + n > y.paragraph_count)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
        return LITRYN_OK;
    }
    /* What the range's paragraphs hold others may read: its readers are laid out again whole, so
     * the edit is not taken, but its lines may still be held. */
    bool plain_range = true;
    for (size_t i = 0; i < m; ++i)
    {
        plain_range &= plain_paragraph(&x, p + i);
    }
    for (size_t i = 0; i < n; ++i)
    {
        plain_range &= plain_paragraph(&y, p + i);
    }
    if (!plain_range && !edit->ask_alone)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
        return LITRYN_OK;
    }
    if (m == 1 && n == 1)
    {
        if (x.paragraphs[p].context != y.paragraphs[p].context)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTENT;
            return LITRYN_OK;
        }
    }
    else
    {
        bool same = false;
        TRY(litryn_snapshot_range_match(last, now, p, m, n, &same));
        if (!same)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_CONTEXTS;
            return LITRYN_OK;
        }
    }
    /* Every later chunk moved by the paragraphs' own differences: in their logical length, items
     * and mappings, and in their source, which the next chunk's base states; and in the
     * occurrences and contexts they hold, which the bases state too. */
    const litryn_text_chunk_place *xc = x.records.chunks;
    const litryn_text_chunk_place *yc = y.records.chunks;
    edit->paragraph = p;
    edit->count = n;
    edit->was_count = m;
    /* Subtract in the signed type. A deletion would otherwise wrap at 32 bits on Wasm
     * before its difference is compared with the 64-bit chunk bases. */
    if (yc[p + n].logical > (size_t)INT64_MAX || xc[p + m].logical > (size_t)INT64_MAX ||
        y.identity.source_length > (size_t)INT64_MAX ||
        x.identity.source_length > (size_t)INT64_MAX)
    {
        edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
        return LITRYN_OK;
    }
    edit->logical = (litryn_i64)yc[p + n].logical - (litryn_i64)xc[p + m].logical;
    /* The source moved by the edit's difference in length past it. A later paragraph's chunk base
     * or empty paragraph's marker moved by it or, standing before every one that did (a footnote's
     * body, set after the text, of a mark before the edit), not at all. */
    edit->source = (litryn_i64)y.identity.source_length - (litryn_i64)x.identity.source_length;
    edit->uniform = true;
    litryn_u64 moved_least = UINT64_MAX;
    litryn_u64 still_greatest = 0;
    const size_t items = yc[p + n].item - xc[p + m].item;
    const size_t mappings = yc[p + n].mapping - xc[p + m].mapping;
    const size_t occurrences = y.occurrence_count - x.occurrence_count;
    const size_t contexts = y.context_count - x.context_count;
    for (size_t i = 0; i < count; ++i)
    {
        if (i >= p && i < p + n)
        {
            continue;
        }
        const bool after = i >= p + n;
        const size_t j = after ? i - n + m : i;
        const litryn_i64 logical = after ? edit->logical : 0;
        litryn_i64 source = 0;
        if (after && edit->source)
        {
            const litryn_authored_origin marker = j < x.paragraph_count && i < y.paragraph_count
                                                      ? x.paragraphs[j].marker_origin
                                                      : (litryn_authored_origin){0};
            const bool based = x.bases[j].source != UINT64_MAX;
            const bool marked = !based && marker.length && !marker.source_entry;
            const litryn_u64 at = based ? x.bases[j].source : marker.start;
            const bool shifted =
                based ? y.bases[i].source != x.bases[j].source
                      : !marked || y.paragraphs[i].marker_origin.start != marker.start;
            source = shifted ? edit->source : 0;
            moved_least = (based || marked) && shifted && at < moved_least ? at : moved_least;
            still_greatest =
                (based || marked) && !shifted && at >= still_greatest ? at : still_greatest;
            edit->uniform &= !(based || marked) || shifted;
        }
        if (edit->chunks[i] != j || yc[i].logical - xc[j].logical != (size_t)logical ||
            yc[i].item - xc[j].item != (after ? items : 0) ||
            yc[i].mapping - xc[j].mapping != (after ? mappings : 0) ||
            (x.bases[j].source == UINT64_MAX) != (y.bases[i].source == UINT64_MAX) ||
            (x.bases[j].source != UINT64_MAX &&
             y.bases[i].source - x.bases[j].source != (litryn_u64)source) ||
            (i < y.paragraph_count &&
             (j >= x.paragraph_count ||
              !marker_moved(&x.paragraphs[j], &y.paragraphs[i], source))) ||
            (m != n &&
             ((x.bases[j].occurrence == SIZE_MAX) != (y.bases[i].occurrence == SIZE_MAX) ||
              (x.bases[j].context == SIZE_MAX) != (y.bases[i].context == SIZE_MAX) ||
              (x.bases[j].occurrence != SIZE_MAX &&
               y.bases[i].occurrence - x.bases[j].occurrence != (after ? occurrences : 0)) ||
              (x.bases[j].context != SIZE_MAX &&
               y.bases[i].context - x.bases[j].context != (after ? contexts : 0)))))
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
            return LITRYN_OK;
        }
    }
    const bool moved = edit->uniform || moved_least == UINT64_MAX || still_greatest < moved_least;
    edit->alone = moved && m == 1 && n == 1;
    if (edit->alone)
    {
        TRY(litryn_allocate(a, sizeof(size_t), _Alignof(size_t), (void **)&edit->held));
        edit->held[0] = p;
        edit->held_count = 1;
    }
    edit->source_from = edit->uniform ? 0 : moved_least;
    edit->outcome = !moved                 ? LITRYN_PARAGRAPH_EDIT_RECORDS
                    : plain && plain_range ? LITRYN_PARAGRAPH_EDIT_TAKEN
                                           : LITRYN_PARAGRAPH_EDIT_CONTENT;
    return LITRYN_OK;
}

/* Whether display line `l`'s paragraph is in the edit's range: of the new paragraphs, or of the
 * last ones. */
static bool in_range(const litryn_native_paragraph_edit *edit, size_t paragraph, bool was)
{
    return paragraph >= edit->paragraph &&
           paragraph - edit->paragraph < (was ? edit->was_count : edit->count);
}

/* Whether two displays' lines stand in the same source order. */
static bool same_source_lines(const litryn_text_display_view *x, const litryn_text_display_view *y)
{
    if (x->flat_source_lines && y->flat_source_lines)
    {
        return !memcmp(x->flat_source_lines, y->flat_source_lines,
                       y->line_count * sizeof(*y->flat_source_lines));
    }
    for (size_t k = 0; (x->flat_source_lines || y->flat_source_lines) && k < y->line_count; ++k)
    {
        if (litryn_text_display_source_line(y, k) != litryn_text_display_source_line(x, k))
        {
            return false;
        }
    }
    return true;
}

/* The range's lines found over every line: the first, one past the run from it, and how many
 * more follow (none when its lines are consecutive). */
static void range_whole(const litryn_native_paragraph_edit *edit, const litryn_text_display_view *y,
                        size_t *first, size_t *end, size_t *count)
{
    litryn_text_display_reader read = litryn_text_display_read(y);
    size_t l = 0;
    while (l < y->line_count &&
           !in_range(edit, litryn_text_display_read_paragraph(&read, l), false))
    {
        ++l;
    }
    *first = l;
    while (l < y->line_count && in_range(edit, litryn_text_display_read_paragraph(&read, l), false))
    {
        ++l;
    }
    *end = l;
    *count = 0;
    for (; l < y->line_count; ++l)
    {
        *count += in_range(edit, litryn_text_display_read_paragraph(&read, l), false);
    }
}

litryn_result litryn_native_edit_lines(const litryn_native_presentation *was,
                                       const litryn_text_display *display, bool verify,
                                       litryn_native_paragraph_edit *edit)
{
    litryn_text_display_view x;
    litryn_text_display_view y;
    TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &x));
    TRY(litryn_text_display_get(display, &y));
    litryn_text_display_reader x_read = litryn_text_display_read(&x);
    litryn_text_display_reader y_read = litryn_text_display_read(&y);
    /* Only the range's records changed: a different line count is its lines'. */
    edit->outcome = LITRYN_PARAGRAPH_EDIT_LINES;
    if (x.line_count != y.line_count)
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
    if (x.page_count != y.page_count || !y.matches || y.framed != x.framed || y.lanes != x.lanes)
    {
        return LITRYN_OK;
    }
    if (y.framed && !same_source_lines(&x, &y))
    {
        return LITRYN_OK;
    }
    /* The range's lines in paint order, which must be consecutive, read on the pages whose
     * paragraphs reach the range: [first, end), and `count` more after them. */
    size_t first = SIZE_MAX;
    size_t end = SIZE_MAX;
    size_t count = 0;
    for (size_t p = 0; p < y.page_count && !count; ++p)
    {
        const size_t at = y.page_store[p].first_line;
        size_t least = 0;
        size_t most = 0;
        litryn_text_display_page_paragraphs(&y, p, &least, &most);
        if (!y.page_store[p].line_count)
        {
            continue;
        }
        if (most < edit->paragraph ||
            (least >= edit->paragraph && least - edit->paragraph >= edit->count))
        {
            end = first != SIZE_MAX && end == SIZE_MAX ? at : end;
            continue;
        }
        for (size_t l = at; l < at + y.page_store[p].line_count; ++l)
        {
            const bool in = in_range(edit, litryn_text_display_read_paragraph(&y_read, l), false);
            if (first == SIZE_MAX)
            {
                first = in ? l : first;
            }
            else if (end == SIZE_MAX)
            {
                end = in ? end : l;
            }
            else
            {
                count += in;
            }
        }
    }
    if (verify)
    {
        size_t whole[3];
        range_whole(edit, &y, &whole[0], &whole[1], &whole[2]);
        /* Found by page, a run counts no further than the first line after it in the range. */
        if (first == SIZE_MAX
                ? whole[0] != y.line_count
                : whole[0] != first || whole[1] != (end == SIZE_MAX ? y.line_count : end) ||
                      !whole[2] != !count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (first == SIZE_MAX || count)
    {
        return LITRYN_OK;
    }
    end = end == SIZE_MAX ? y.line_count : end;
    edit->outcome = LITRYN_PARAGRAPH_EDIT_LINES;
    for (size_t l = first; l < end; ++l)
    {
        const litryn_glyph_geometry_line n = litryn_text_display_read_line(&y_read, l);
        const litryn_glyph_geometry_line o = litryn_text_display_read_line(&x_read, l);
        if (!in_range(edit, o.paragraph, true) || n.page != o.page ||
            n.block_start != o.block_start || n.baseline != o.baseline ||
            n.block_end != o.block_end || n.inline_origin != o.inline_origin || n.turned ||
            n.nudge[0] || n.nudge[1] || o.turned ||
            (y.framed && (litryn_text_display_read_frame(&y_read, l) !=
                              litryn_text_display_read_frame(&x_read, l) ||
                          !litryn_line_box_equal(litryn_text_display_read_box(&y_read, l, false),
                                                 litryn_text_display_read_box(&x_read, l, false)) ||
                          !litryn_line_box_equal(litryn_text_display_read_box(&y_read, l, true),
                                                 litryn_text_display_read_box(&x_read, l, true)))))
        {
            return LITRYN_OK;
        }
    }
    if ((first && in_range(edit, litryn_text_display_read_paragraph(&x_read, first - 1), true)) ||
        (end < x.line_count &&
         in_range(edit, litryn_text_display_read_paragraph(&x_read, end), true)))
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
    const size_t first_page = litryn_text_display_reader_page(&y_read, first);
    const size_t last_page = litryn_text_display_reader_page(&y_read, end - 1);
    /* Every other line on the range's pages, and on a page not taken whole at its index (one
     * holding footnote bodies, set after the text, of marks before the range: their logical
     * places moved and the text's did not), built as taking a last line would build it, or on a
     * page taken whole at its index (the range's bytes changed and its lines did not), or on a
     * pending page, which holds no records, with the signature and place of the last line at its
     * index: the records that line had. */
    if (!y.line_signature_ends || !x.line_signature_ends)
    {
        return LITRYN_OK;
    }
    const size_t growth = edit->count - edit->was_count; /* Modular: exact either way. */
    for (size_t i = 0; i < y.page_count; ++i)
    {
        const bool whole = (i < first_page || i > last_page) && y.matches[i] == i;
        for (size_t l = y.page_store[i].first_line;
             !whole && l < y.page_store[i].first_line + y.page_store[i].line_count; ++l)
        {
            if (l >= first && l < end)
            {
                continue;
            }
            const litryn_glyph_geometry_line n = litryn_text_display_read_line(&y_read, l);
            const litryn_glyph_geometry_line o = litryn_text_display_read_line(&x_read, l);
            const size_t ys = l ? y.line_signature_ends[l - 1] : 0;
            const size_t xs = l ? x.line_signature_ends[l - 1] : 0;
            const size_t length = y.line_signature_ends[l] - ys;
            const bool built = y.line_matches && y.line_matches[l] != SIZE_MAX;
            const size_t paragraph = o.paragraph >= edit->paragraph + edit->was_count
                                         ? o.paragraph + growth
                                         : o.paragraph;
            if ((!built && y.matches[n.page] != n.page &&
                 litryn_text_display_page_exact(&y, n.page)) ||
                n.page != o.page || n.paragraph != paragraph || n.block_start != o.block_start ||
                n.baseline != o.baseline || n.block_end != o.block_end ||
                n.inline_origin != o.inline_origin || n.turned || !length ||
                x.line_signature_ends[l] - xs != length ||
                memcmp(y.line_signatures + ys, x.line_signatures + xs, length))
            {
                return LITRYN_OK;
            }
        }
    }
    edit->first_line = first;
    edit->line_count = end - first;
    edit->outcome = LITRYN_PARAGRAPH_EDIT_TAKEN;
    return LITRYN_OK;
}
