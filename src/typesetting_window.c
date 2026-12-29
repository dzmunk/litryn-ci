#include "typesetting_window.h"

#include <utf8proc.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* Whether a character leaves how its side joins to the one past it: a mark or format character. */
static bool transparent(litryn_u32 value)
{
    if (value < 0x300 && value != 0xad)
    {
        return false;
    }
    const utf8proc_category_t c = utf8proc_category((utf8proc_int32_t)value);
    return c == UTF8PROC_CATEGORY_MN || c == UTF8PROC_CATEGORY_ME || c == UTF8PROC_CATEGORY_CF;
}

/* Whether a margin note next to the runs shaped as one with run i was taken out of them. */
static bool beside_apart(const litryn_typesetting_view *v, const litryn_typesetting_paragraph *p,
                         size_t i)
{
    size_t first = i;
    size_t past = i + 1;
    while (litryn_typesetting_run_at(v, first).record->joined)
    {
        --first;
    }
    while (litryn_typesetting_joins_next(v, past - 1))
    {
        ++past;
    }
    return (first > p->first_run && litryn_typesetting_run_at(v, first - 1).record->apart) ||
           (past < p->first_run + p->run_count && litryn_typesetting_run_at(v, past).record->apart);
}

/* Whether cluster j, not the paragraph's first, may have an edge before it, which *out gets but
 * for its probe; *grapheme is the one it starts with. *run is the cluster's; *within whether
 * another cluster of it may have one. */
static bool edge_at(const litryn_typesetting_view *v, const litryn_typesetting_paragraph *p,
                    size_t j, bool head, litryn_typesetting_run_view *run, bool *within,
                    litryn_typesetting_grapheme *grapheme, litryn_shape_edge *out)
{
    const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(v, j);
    *run = litryn_typesetting_run_at(v, c.run);
    const litryn_typesetting_run *r = run->record;
    const bool inside = run->first_cluster < j;
    /* Text in its own size on its own line: a script's glyphs are chosen for all of it, and a
     * margin note may join what stands on both its sides. */
    const bool text = !r->object && r->key.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
                      !r->key.shift.numerator;
    *within = text && (r->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
    /* The text before a script can stay when all of the script is shaped again. */
    const bool script =
        head && !inside && !r->object && r->key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL;
    if ((!text && !script) || (inside && (!*within || (c.flags & LITRYN_SHAPE_EDGE_HAZARDS))) ||
        (!inside && r->joined))
    {
        return false;
    }
    const size_t first = litryn_typesetting_scalar_lower(v, c.logical_start);
    const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(v, first);
    *grapheme = litryn_typesetting_grapheme_at(v, s.grapheme);
    if (s.logical_start != c.logical_start || grapheme->first_scalar != first ||
        transparent(s.value))
    {
        return false;
    }
    const litryn_typesetting_run *before =
        inside ? r : litryn_typesetting_run_at(v, (size_t)c.run - 1).record;
    if (inside ? beside_apart(v, p, c.run) : before->apart)
    {
        *within = *within && !inside;
        return false;
    }
    if (!inside &&
        (before->object ||
         litryn_typesetting_cluster_at(v, j - 1).flags & LITRYN_TYPESETTING_CLUSTER_TAB ||
         litryn_typesetting_scalar_at(v, first - 1).kind == LITRYN_TEXT_ITEM_HARD_BREAK))
    {
        before = NULL;
    }
    if (script && (!before || before->key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL ||
                   before->key.shift.numerator))
    {
        return false;
    }
    const litryn_typesetting_context context = litryn_typesetting_context_at(v, c.run);
    *out = (litryn_shape_edge){.cut = {.byte = c.logical_start,
                                       .item = s.item,
                                       .run = (size_t)c.run + inside,
                                       .record = {first, s.grapheme, c.first_glyph, j}},
                               .run = r,
                               .inside = inside,
                               .before = before,
                               .probe = (size_t)grapheme->logical_start + grapheme->logical_length,
                               .context_start = context.start,
                               .context_end = context.start + context.length};
    return true;
}

/* Printable ASCII characters have the same joining type (nonjoining) and the same grapheme
 * break property (Other). One in place of another at a run boundary leaves both facts intact. */
static bool ordinary(litryn_u32 c)
{
    return c >= ' ' && c <= '~';
}

bool litryn_shape_edge_before(const litryn_typesetting_view *v,
                              const litryn_typesetting_paragraph *p, size_t limit, size_t least,
                              unsigned char beside, litryn_shape_edge *out)
{
    if (limit - p->logical_start < least)
    {
        return false;
    }
    size_t j = litryn_typesetting_cluster_lower(v, limit - least + 1);
    const size_t end = p->first_cluster + p->cluster_count;
    j = j < end ? j : end;
    while (j > p->first_cluster + 1)
    {
        litryn_typesetting_run_view run;
        litryn_typesetting_grapheme g;
        bool within;
        /* All of its first grapheme, which decides whether a run starts there, and the character
         * after it, which could have become part of it, are kept. */
        if (edge_at(v, p, --j, true, &run, &within, &g, out))
        {
            if ((size_t)g.logical_start + g.logical_length < limit)
            {
                return true;
            }
            /* A script must still start here (shape_paragraph). Its first grapheme can
             * change without a new choice of face carrying the run before it across. */
            if (out->run->key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
                (g.logical_start < limit ||
                 (ordinary(beside) &&
                  ordinary(litryn_typesetting_scalar_at(v, g.first_scalar).value))))
            {
                return true;
            }
        }
        if (!within && run.first_cluster < j)
        {
            j = run.first_cluster + 1;
        }
    }
    return false;
}

/* Whether the text right before cluster j joins as it did: a hard break or cluster from
 * `from` on, or the same joining type at the start of a run. */
static bool follows_kept(const litryn_typesetting_view *v, size_t j, size_t from,
                         unsigned char beside)
{
    const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(v, j);
    const litryn_typesetting_scalar before =
        litryn_typesetting_scalar_at(v, litryn_typesetting_scalar_lower(v, c.logical_start) - 1);
    if (c.logical_start == from && ordinary(beside) && ordinary(before.value))
    {
        return true;
    }
    if (before.kind == LITRYN_TEXT_ITEM_HARD_BREAK)
    {
        return before.logical_start >= from;
    }
    const size_t start = litryn_typesetting_cluster_at(v, j - 1).logical_start;
    return start >= from &&
           !transparent(
               litryn_typesetting_scalar_at(v, litryn_typesetting_scalar_lower(v, start)).value);
}

bool litryn_shape_edge_after(const litryn_typesetting_view *v,
                             const litryn_typesetting_paragraph *p, size_t from, size_t least,
                             unsigned char beside, litryn_shape_edge *out)
{
    const size_t end = p->first_cluster + p->cluster_count;
    if (p->logical_start + p->logical_length - from <= least)
    {
        return false;
    }
    size_t j = litryn_typesetting_cluster_lower(v, from + least);
    j = j > p->first_cluster ? j : p->first_cluster + 1;
    while (j < end)
    {
        litryn_typesetting_run_view run;
        litryn_typesetting_grapheme g;
        bool within;
        if (edge_at(v, p, j, false, &run, &within, &g, out) &&
            follows_kept(v, j, from, out->inside ? 0 : beside))
        {
            if (out->inside)
            {
                const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(v, j);
                const size_t past =
                    litryn_typesetting_scalar_lower(v, (size_t)c.logical_start + c.logical_length);
                const litryn_typesetting_grapheme last = litryn_typesetting_grapheme_at(
                    v, litryn_typesetting_scalar_at(v, past - 1).grapheme);
                out->probe = (size_t)last.logical_start + last.logical_length;
            }
            return true;
        }
        j = within ? j + 1 : run.first_cluster + run.cluster_count;
    }
    return false;
}

size_t litryn_shape_decided(const litryn_typesetting_view *v, const litryn_typesetting_paragraph *p,
                            size_t to)
{
    const size_t clusters_end = p->first_cluster + p->cluster_count;
    const size_t end = p->first_scalar + p->scalar_count;
    size_t last = end; /* Of the scalars that decide. */
    size_t j = litryn_typesetting_cluster_lower(v, to + 1);
    while (last == end && j < clusters_end)
    {
        litryn_typesetting_run_view run;
        litryn_typesetting_grapheme g;
        litryn_shape_edge edge;
        bool within;
        if (edge_at(v, p, j, true, &run, &within, &g, &edge))
        {
            last = (size_t)g.first_scalar + g.scalar_count; /* As litryn_shape_edge_before asks. */
            break;
        }
        j = within ? j + 1 : run.first_cluster + run.cluster_count;
    }
    size_t apart = litryn_typesetting_scalar_lower(v, to);
    apart += apart == p->first_scalar;
    while (apart < end && !litryn_shape_apart(litryn_typesetting_scalar_at(v, apart - 1).value,
                                              litryn_typesetting_scalar_at(v, apart).value))
    {
        ++apart;
    }
    last = last > apart ? last : apart;
    if (last >= end)
    {
        return SIZE_MAX;
    }
    const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(v, last);
    return s.logical_start + s.logical_length - p->logical_start;
}

litryn_result litryn_shape_copy(const litryn_typesetting_view *v, const litryn_shape_cut *from,
                                const litryn_shape_cut *to, size_t bytes, size_t items,
                                litryn_vector *runs,
                                litryn_vector *const records[LITRYN_TYPESETTING_KINDS])
{
    size_t shift[LITRYN_TYPESETTING_KINDS]; /* Modular, as every number here is. */
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        const size_t count = to->record[k] - from->record[k];
        if (count >= UINT32_MAX - records[k]->length)
        {
            return LITRYN_ERROR_LIMIT;
        }
        shift[k] = records[k]->length - from->record[k];
        TRY(litryn_vector_reserve(records[k], records[k]->length + count));
    }
    const size_t glyphs = shift[LITRYN_TYPESETTING_GLYPHS];
    const size_t clusters = shift[LITRYN_TYPESETTING_CLUSTERS];
    const size_t first_run = runs->length + 1 - from->run;
    for (size_t i = from->run; i < to->run; ++i)
    {
        const litryn_typesetting_run_view old = litryn_typesetting_run_at(v, i);
        litryn_typesetting_run run = *old.record;
        run.logical_start = (litryn_u32)(old.logical_start + bytes);
        run.first_glyph = (litryn_u32)(old.first_glyph + glyphs);
        run.first_cluster = (litryn_u32)(old.first_cluster + clusters);
        TRY(litryn_vector_append(runs, &run, 1));
    }
    litryn_typesetting_reader r = litryn_typesetting_read(v, LITRYN_TYPESETTING_SCALARS);
    for (size_t i = from->record[r.kind]; i < to->record[r.kind]; ++i)
    {
        litryn_typesetting_scalar s =
            litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(&r, i), i);
        s.logical_start = (litryn_u32)(s.logical_start + bytes);
        s.item = (litryn_u32)(s.item + items);
        s.grapheme = (litryn_u32)(s.grapheme + shift[LITRYN_TYPESETTING_GRAPHEMES]);
        TRY(litryn_vector_push(records[r.kind], &s, sizeof(s)));
    }
    r = litryn_typesetting_read(v, LITRYN_TYPESETTING_GRAPHEMES);
    for (size_t i = from->record[r.kind]; i < to->record[r.kind]; ++i)
    {
        litryn_typesetting_grapheme g =
            litryn_typesetting_grapheme_in(litryn_typesetting_reader_piece(&r, i), i);
        g.logical_start = (litryn_u32)(g.logical_start + bytes);
        g.first_scalar = (litryn_u32)(g.first_scalar + shift[LITRYN_TYPESETTING_SCALARS]);
        TRY(litryn_vector_push(records[r.kind], &g, sizeof(g)));
    }
    r = litryn_typesetting_read(v, LITRYN_TYPESETTING_GLYPHS);
    for (size_t i = from->record[r.kind]; i < to->record[r.kind]; ++i)
    {
        litryn_typesetting_glyph g =
            litryn_typesetting_glyph_in(litryn_typesetting_reader_piece(&r, i), i);
        g.cluster = (litryn_u32)(g.cluster + clusters);
        TRY(litryn_vector_push(records[r.kind], &g, sizeof(g)));
    }
    r = litryn_typesetting_read(v, LITRYN_TYPESETTING_CLUSTERS);
    for (size_t i = from->record[r.kind]; i < to->record[r.kind]; ++i)
    {
        litryn_typesetting_cluster c =
            litryn_typesetting_cluster_in(litryn_typesetting_reader_piece(&r, i), i);
        c.run = (litryn_u32)(c.run + first_run);
        c.logical_start = (litryn_u32)(c.logical_start + bytes);
        c.first_glyph = (litryn_u32)(c.first_glyph + glyphs);
        TRY(litryn_vector_push(records[r.kind], &c, sizeof(c)));
    }
    return LITRYN_OK;
}
