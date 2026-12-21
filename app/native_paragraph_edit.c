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
    /* Modular: exact either way. */
    size_t logical = 0;
    size_t items = 0;
    size_t mappings = 0;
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
                                         const litryn_evaluated_view *now,
                                         const litryn_evaluated_run *range, bool verify,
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
        TRY(litryn_snapshot_chunks_update(last, now, NULL, edit->chunks, count, verify, &changed));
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
        if (!range)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
            return LITRYN_OK;
        }
        p = range->first;
        m = range->was_count;
        n = range->count;
        size_t changed = 0;
        TRY(litryn_snapshot_chunks_update(last, now, range, edit->chunks, count, verify, &changed));
        if (changed != n)
        {
            edit->outcome = LITRYN_PARAGRAPH_EDIT_RECORDS;
            return LITRYN_OK;
        }
        /* Composition needs a paragraph on both sides of the splice. */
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
