#include "typesetting_shape.h"
#include <stddef.h>
#include <string.h>

/* Glyphs are in visual order. A retained interval moves as one unit,
 * including its advances, offsets and hazards. Rebuild the wire before
 * publishing clusters so no old absolute coordinate escapes. */
static void replay(const litryn_typesetting_view *view, const litryn_typesetting_run_view *run,
                   size_t first, size_t count, size_t shift, litryn_typesetting_shaper_glyph *wire)
{
    litryn_typesetting_reader glyphs = litryn_typesetting_read(view, LITRYN_TYPESETTING_GLYPHS);
    litryn_typesetting_reader clusters = litryn_typesetting_read(view, LITRYN_TYPESETTING_CLUSTERS);
    for (size_t i = 0; i < count; ++i)
    {
        const size_t j = first + i;
        const litryn_typesetting_glyph g =
            litryn_typesetting_glyph_in(litryn_typesetting_reader_piece(&glyphs, j), j);
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_in(
            litryn_typesetting_reader_piece(&clusters, g.cluster), g.cluster);
        wire[i] = (litryn_typesetting_shaper_glyph){.glyph = g.glyph,
                                                    .x_advance = g.x_advance,
                                                    .y_advance = g.y_advance,
                                                    .x_offset = g.x_offset,
                                                    .y_offset = g.y_offset,
                                                    .cluster_start = c.logical_start -
                                                                     run->logical_start + shift,
                                                    .flags = g.flags};
    }
}

litryn_result litryn_shape_replay(const litryn_typesetting_view *view,
                                  const litryn_typesetting_run_view *run, litryn_shape_output *out)
{
    const size_t n = run->record->glyph_count;
    const litryn_result status = litryn_vector_reserve(&out->wire, n);
    if (status != LITRYN_OK)
    {
        return status;
    }
    replay(view, run, run->first_glyph, n, 0, out->wire.data);
    out->wire.length = n;
    out->units_per_em = run->record->units_per_em;
    out->capabilities = run->record->capabilities;
    return LITRYN_OK;
}

/* Local pair positioning may permit a concatenation that still
 * needs its neighbour to reproduce the break flag. A retained shape
 * must preserve both flags for later consumers. */
enum
{
    HAZARDS = LITRYN_TYPESETTING_UNSAFE_TO_CONCAT | LITRYN_TYPESETTING_UNSAFE_TO_BREAK
};

typedef struct boundary
{
    size_t scalar, byte; /* In the current run. */
    size_t glyph;        /* Cut in the old visual glyph array. */
} boundary;

/* Take an entire extended grapheme on both sides of each cut.
 * The two itemizations can have different grapheme boundaries even
 * within equal suffixes (for example a sequence of regional indicators). */
static bool cut(const litryn_shape_context *context, const litryn_typesetting_cluster *cluster,
                const litryn_typesetting_scalar *scalars, size_t n, size_t byte, bool rtl,
                boundary *out)
{
    if (cluster->flags & HAZARDS)
    {
        return false;
    }
    size_t lo = 0;
    size_t hi = n;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (scalars[mid].logical_start < byte)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo || lo == n || scalars[lo].logical_start != byte ||
        scalars[lo - 1].grapheme == scalars[lo].grapheme)
    {
        return false;
    }
    const size_t at = lo;
    lo = context->was.first_grapheme;
    hi = lo + context->was.grapheme_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t start = litryn_typesetting_grapheme_at(context->view, mid).logical_start;
        if (start == cluster->logical_start)
        {
            *out = (boundary){at, byte,
                              (size_t)cluster->first_glyph + (rtl ? cluster->glyph_count : 0)};
            return true;
        }
        if (start < cluster->logical_start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return false;
}

/* Probe through at least the cluster at the right cut. A shaper
 * reports no concatenation flags at the end of its buffer. */
static size_t window(const litryn_shape_context *c, const litryn_typesetting_run_view *run,
                     const litryn_typesetting_shape_request *q, const litryn_typesetting_scalar *s,
                     size_t n, boundary *left, boundary *right)
{
    const bool rtl = q->direction == LITRYN_TYPESETTING_RTL;
    const size_t end = q->logical_start + q->logical_length;
    const size_t past = run->first_glyph + run->record->glyph_count;
    *left = (boundary){0, q->logical_start, rtl ? past : run->first_glyph};
    *right = (boundary){n, end, rtl ? run->first_glyph : past};
    const size_t old_end = run->logical_start + run->record->logical_length;
    const size_t before = run->logical_start + (c->changed - q->logical_start);
    const size_t after = old_end - (end - c->end);
    size_t i = litryn_typesetting_cluster_lower(c->view, before);
    while (i > run->first_cluster + 1)
    {
        const litryn_typesetting_cluster k = litryn_typesetting_cluster_at(c->view, --i);
        const size_t byte = q->logical_start + (k.logical_start - run->logical_start);
        if (cut(c, &k, s, n, byte, rtl, left))
        {
            break;
        }
    }
    const size_t stop = run->first_cluster + run->record->cluster_count;
    for (i = litryn_typesetting_cluster_lower(c->view, after); i < stop; ++i)
    {
        const litryn_typesetting_cluster k = litryn_typesetting_cluster_at(c->view, i);
        const size_t byte = end - (old_end - k.logical_start);
        if (k.logical_start == after || !cut(c, &k, s, n, byte, rtl, right))
        {
            continue;
        }
        size_t probe = right->scalar + 1;
        while (probe < n && (s[probe].logical_start < byte + k.logical_length ||
                             s[probe].grapheme == s[probe - 1].grapheme))
        {
            ++probe;
        }
        return probe;
    }
    return n;
}

/* Both the old glyphs and their completed clusters can stay in their
 * chunk up to the certified join. Keep complete blocks of clusters so
 * that typing one more letter does not create one more piece. The storage
 * cut is inside unchanged text. It never changes the shaper's request. */
static size_t hold_head(const litryn_shape_context *c, const litryn_typesetting_run_view *run,
                        const litryn_typesetting_shape_request *q,
                        const litryn_typesetting_scalar *scalars, size_t n, boundary left,
                        litryn_shape_counts *head)
{
    if (!left.scalar || q->direction == LITRYN_TYPESETTING_RTL || run->index != c->was.first_run ||
        q->logical_start != c->start)
    {
        return 0;
    }
    const size_t last = left.byte < c->alike ? left.byte : c->alike;
    const size_t end =
        litryn_typesetting_cluster_lower(c->view, run->logical_start + (last - c->start));
    if (end <= run->first_cluster || end >= run->first_cluster + run->record->cluster_count)
    {
        return 0;
    }
    const size_t block = LITRYN_TYPESETTING_BLOCK;
    /* Keep short runs together. A storage boundary in these costs later
     * readers another piece on every traversal of the paragraph. */
    const size_t minimum = 8 * block;
    size_t keep = (end - run->first_cluster) / block * block;
    while (keep >= minimum)
    {
        const litryn_typesetting_cluster k =
            litryn_typesetting_cluster_at(c->view, run->first_cluster + keep);
        const size_t bytes = k.logical_start - run->logical_start;
        boundary edge;
        if (c->start + bytes <= last && cut(c, &k, scalars, n, c->start + bytes, false, &edge))
        {
            *head = (litryn_shape_counts){.scalar = edge.scalar,
                                          .grapheme =
                                              scalars[edge.scalar].grapheme - scalars[0].grapheme,
                                          .glyph = edge.glyph - run->first_glyph,
                                          .cluster = keep};
            return bytes;
        }
        keep -= block;
    }
    return 0;
}

/* The probe's glyphs in the overlap stay with the old suffix. The
 * selected middle is contiguous in visual order, including for RTL. */
static litryn_result assemble(const litryn_typesetting_view *view,
                              const litryn_typesetting_run_view *run,
                              const litryn_typesetting_shape_request *q, boundary left,
                              boundary right, size_t held, size_t bytes, litryn_shape_output *out,
                              size_t *replayed)
{
    const bool rtl = q->direction == LITRYN_TYPESETTING_RTL;
    const size_t low = rtl ? right.glyph : left.glyph;
    const size_t high = rtl ? left.glyph : right.glyph;
    const size_t a = low - run->first_glyph - held;
    const size_t z = run->first_glyph + run->record->glyph_count - high;
    size_t start = 0;
    size_t stop = out->wire.length;
    const size_t width = right.byte - left.byte;
    const litryn_typesetting_shaper_glyph *probe = out->wire.data;
    if (rtl)
    {
        while (start < stop && probe[start].cluster_start >= width)
        {
            ++start;
        }
    }
    else
    {
        while (stop && probe[stop - 1].cluster_start >= width)
        {
            --stop;
        }
    }
    const size_t n = stop - start;
    if (n > SIZE_MAX - (a + z))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_result status = litryn_vector_reserve(&out->wire, a + n + z);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_typesetting_shaper_glyph *wire = out->wire.data;
    memmove(wire + a, wire + start, n * sizeof(*wire));
    for (size_t i = a; i < a + n; ++i)
    {
        wire[i].cluster_start += left.byte - q->logical_start - bytes;
    }
    const size_t shift = q->logical_length - run->record->logical_length; /* Modular. */
    replay(view, run, run->first_glyph + held, a, rtl ? shift : 0 - bytes, wire);
    replay(view, run, high, z, rtl ? 0 : shift - bytes, wire + a + n);
    out->wire.length = a + n + z;
    *replayed = a + z;
    return LITRYN_OK;
}

litryn_result litryn_shape_splice(const litryn_shape_context *c,
                                  const litryn_typesetting_run_view *run,
                                  const litryn_typesetting_shape_request *q,
                                  const litryn_typesetting_scalar *scalars, size_t n,
                                  const litryn_typesetting_request *request,
                                  litryn_shape_output *out, litryn_typesetting_work *work,
                                  litryn_typesetting_outcome *outcome, litryn_shape_counts *head,
                                  bool *taken)
{
    *taken = false;
    if (!(run->record->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) ||
        !run->record->glyph_count || run->record->cluster_count < 2)
    {
        return LITRYN_OK;
    }
    boundary left;
    boundary right;
    const size_t probe = window(c, run, q, scalars, n, &left, &right);
    if (!left.scalar && probe == n)
    {
        return LITRYN_OK;
    }
    const size_t end = q->logical_start + q->logical_length;
    litryn_typesetting_shape_request part = *q;
    part.logical_start = left.byte;
    part.logical_length = (probe == n ? end : scalars[probe].logical_start) - left.byte;
    part.beginning = !left.scalar && q->beginning;
    part.ending = probe == n && q->ending;
    work->shaper_bytes = litryn_stage_sum(work->shaper_bytes, part.logical_length);
    ++work->shaper_calls;
    const litryn_result status =
        litryn_shape_collect(out, &part, scalars + left.scalar, probe - left.scalar,
                             sizeof(*scalars), offsetof(litryn_typesetting_scalar, logical_start),
                             sizeof(litryn_u32), request->shape, request->shape_user, outcome);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* If a new edge is unsafe, a single full run bounds the retry. */
    if (*outcome != LITRYN_TYPESETTING_SHAPED || out->units_per_em != run->record->units_per_em ||
        (left.scalar && !litryn_shape_certified(out, 0, HAZARDS)) ||
        (right.scalar < n && !litryn_shape_certified(out, right.byte - left.byte, HAZARDS)))
    {
        return LITRYN_OK;
    }
    size_t replayed = 0;
    const size_t bytes = hold_head(c, run, q, scalars, n, left, head);
    const litryn_result result =
        assemble(c->view, run, q, left, right, head->glyph, bytes, out, &replayed);
    if (result == LITRYN_OK)
    {
        ++work->spliced_runs;
        work->replayed_glyphs += replayed;
        *taken = true;
    }
    return result;
}
