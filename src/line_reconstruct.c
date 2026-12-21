#include "line_reconstruct.h"
#include "typesetting_shape.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_LINE_RECONSTRUCT_READY) \
            return status_; \
    } while (0)

struct litryn_line_reconstruct_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *input;
    litryn_line_reconstruct_request request;
    size_t paragraph, line_start, boundary;
    litryn_vector patches, glyphs, clusters;
};

typedef struct builder
{
    const litryn_line_reconstruct_request *request;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    litryn_line_reconstruct_result *result;
    litryn_line_reconstruct_report report;
    litryn_shape_output output;
    litryn_shape_joined joined; /* A probe across a margin note (shape). */
    litryn_vector scalars;      /* The probe's scalars as one array (shape). */
} builder;

static litryn_result refuse(builder *b, litryn_line_reconstruct_outcome outcome, size_t start,
                            size_t length)
{
    b->report.outcome = outcome;
    b->report.logical_start = start;
    b->report.logical_length = length;
    return LITRYN_OK;
}

static size_t scalar_lower(const builder *b, size_t byte)
{
    size_t low = 0;
    size_t high = b->text.scalar_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (litryn_typesetting_scalar_at(&b->text, mid).logical_start < byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

static bool egc_boundary(const builder *b, size_t byte)
{
    size_t i = scalar_lower(b, byte);
    if (i == b->text.scalar_count)
    {
        return byte == b->input.utf8_length;
    }
    if (litryn_typesetting_scalar_at(&b->text, i).logical_start != byte)
    {
        return false;
    }
    const litryn_typesetting_grapheme g_value = litryn_typesetting_grapheme_at(
        &b->text, litryn_typesetting_scalar_at(&b->text, i).grapheme);
    const litryn_typesetting_grapheme *g = &g_value;
    return g->logical_start == byte;
}

/* Opportunity `i` of the analysis, one of paragraph `p`'s. */
static litryn_linebreak_opportunity opportunity(const litryn_linebreak_paragraph *p, size_t i)
{
    return litryn_linebreak_paragraph_opportunity(p, i - p->first_opportunity);
}

static size_t opportunity_lower(const litryn_linebreak_paragraph *p, size_t byte)
{
    size_t low = p->first_opportunity;
    size_t high = low + p->opportunity_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (opportunity(p, mid).logical_boundary < byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

static size_t run_lower(const builder *b, size_t byte)
{
    size_t low = 0;
    size_t high = b->text.run_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, mid);
        const litryn_typesetting_run_view *r = &r_at;
        if (r->logical_start + r->record->logical_length <= byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

static size_t cluster_lower(const builder *b, const litryn_typesetting_run_view *run, size_t byte)
{
    size_t low = run->first_cluster;
    size_t high = low + run->record->cluster_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (litryn_typesetting_cluster_at(&b->text, mid).logical_start < byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

/* The first and last runs shaped in one buffer with run i (litryn_typesetting_run.joins_next): a
 * margin note and the text either side of it. Their edges are no shaping edges, so a probe reads
 * on across them; the chain's own ends are. Its runs' clusters are consecutive. */
static size_t chain_first(const builder *b, size_t i)
{
    while (i != 0 && litryn_typesetting_run_at(&b->text, i - 1).record->joins_next)
    {
        --i;
    }
    return i;
}

static size_t chain_last(const builder *b, size_t i)
{
    while (i + 1 < b->text.run_count && litryn_typesetting_run_at(&b->text, i).record->joins_next)
    {
        ++i;
    }
    return i;
}

static size_t run_end(const litryn_typesetting_run_view *run)
{
    return run->logical_start + run->record->logical_length;
}

static litryn_result validate(builder *b, size_t *left, size_t *right)
{
    const litryn_lineflow_report *h = &b->request->handoff;
    if (h->linebreak != b->request->linebreak || h->outcome != LITRYN_LINEFLOW_RESHAPE_REQUIRED ||
        h->result != NULL || h->paragraph >= b->breaks.paragraph_count)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    const litryn_linebreak_paragraph p_value =
        litryn_linebreak_paragraph_at(&b->breaks, h->paragraph);
    const litryn_linebreak_paragraph *p = &p_value;
    if (h->line_start < p->logical_start || h->boundary <= h->line_start ||
        h->boundary > p->logical_start + p->logical_length || !egc_boundary(b, h->line_start) ||
        !egc_boundary(b, h->boundary))
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    size_t oi = opportunity_lower(p, h->boundary);
    if (oi == p->first_opportunity + p->opportunity_count ||
        opportunity(p, oi).logical_boundary != h->boundary)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    size_t first_op = opportunity_lower(p, h->line_start);
    for (size_t i = first_op; i < oi; ++i)
    {
        if (opportunity(p, i).logical_boundary > h->line_start &&
            opportunity(p, i).kind == LITRYN_LINEBREAK_MANDATORY)
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->line_start, 0);
        }
    }
    if (h->line_start != p->logical_start && !b->request->has_left_splice_floor)
    {
        size_t si = opportunity_lower(p, h->line_start);
        if (si == p->first_opportunity + p->opportunity_count ||
            opportunity(p, si).logical_boundary != h->line_start ||
            (opportunity(p, si).safety != LITRYN_LINEBREAK_SHAPE_SAFE &&
             !b->request->has_left_splice_floor))
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->line_start, 0);
        }
    }
    size_t end_scalar = scalar_lower(b, h->boundary);
    bool shy =
        end_scalar != 0 && litryn_typesetting_scalar_at(&b->text, end_scalar - 1).value == 0xad;
    if (shy && h->reason == LITRYN_LINEFLOW_SOFT_HYPHEN)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_DISCRETIONARY_TEXT_REQUIRED, h->boundary, 0);
    }
    if (shy || h->reason != LITRYN_LINEFLOW_UNSAFE_SHAPING ||
        opportunity(p, oi).safety != LITRYN_LINEBREAK_REQUIRES_RESHAPE ||
        opportunity(p, oi).separator_length != 0)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    *left = run_lower(b, h->boundary - 1);
    *right = run_lower(b, h->boundary);
    if (*left >= b->text.run_count || *right >= b->text.run_count)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    const litryn_typesetting_run_view l_at = litryn_typesetting_run_at(&b->text, *left);
    const litryn_typesetting_run_view *l = &l_at;
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, *right);
    const litryn_typesetting_run_view *r = &r_at;
    if (l->paragraph != h->paragraph || r->paragraph != h->paragraph ||
        l->logical_start >= h->boundary || r->logical_start > h->boundary ||
        l->context_start != r->context_start ||
        l->record->context_length != r->record->context_length || h->line_start < l->context_start)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    if (b->request->has_left_splice_floor)
    {
        size_t floor = b->request->left_splice_floor;
        if (floor < h->line_start || floor >= h->boundary || !egc_boundary(b, floor))
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED, floor, 0);
        }
        if (floor > l->logical_start && floor > h->line_start)
        {
            size_t ci = cluster_lower(b, l, floor);
            if (!(l->record->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) ||
                ci == l->first_cluster + l->record->cluster_count ||
                litryn_typesetting_cluster_at(&b->text, ci).logical_start != floor ||
                (litryn_typesetting_cluster_at(&b->text, ci).flags &
                 LITRYN_TYPESETTING_UNSAFE_TO_CONCAT))
            {
                return refuse(b, LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED, floor, 0);
            }
        }
    }
    b->report.work.boundaries = 1;
    b->report.work.original_runs = *left == *right ? 1 : 2;
    return LITRYN_OK;
}

/* Each attempt uses whole EGCs in logical order. Tokens die before the next
 * attempt; none enters staging/output. No typography resolution occurs. */
static litryn_result shape(builder *b, size_t run_index, size_t start, size_t end, bool beginning,
                           bool ending)
{
    const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, run_index);
    const litryn_typesetting_run_view *run = &run_at;
    const char *family;
    const char *language;
    TRY(litryn_typography_get_text(b->input.typography, run->record->key.family, &family));
    TRY(litryn_typography_get_text(b->input.typography, run->record->key.language, &language));
    const unsigned char *features;
    TRY(litryn_typesetting_key_features(b->input.typography, &run->record->key, &features));
    size_t first = scalar_lower(b, start);
    size_t last = scalar_lower(b, end);
    if (first >= last || !egc_boundary(b, start) || !egc_boundary(b, end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_typesetting_scalars_read(&b->text, first, last - first, &b->scalars));
    const litryn_typesetting_scalar *scalars = (const litryn_typesetting_scalar *)b->scalars.data;
    void *token = NULL;
    for (size_t i = first; i < last;)
    {
        const litryn_typesetting_grapheme g_value =
            litryn_typesetting_grapheme_at(&b->text, scalars[i - first].grapheme);
        const litryn_typesetting_grapheme *g = &g_value;
        if (g->hard_break || g->first_scalar != i || g->scalar_count > last - i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A margin note a probe reads across is shaped as U+2060 in its text's font, which
         * typesetting resolved for a space (shape_paragraph). */
        const bool note = scalars[i - first].kind == LITRYN_TEXT_ITEM_OBJECT;
        litryn_typesetting_scalar blank = scalars[i - first];
        blank.value = ' ';
        blank.kind = LITRYN_TEXT_ITEM_TEXT;
        blank.logical_length = 1;
        litryn_typesetting_font_request q = {.key = run->record->key,
                                             .family = family,
                                             .language = language,
                                             .utf8 = note ? (const unsigned char *)" "
                                                          : b->input.utf8 + g->logical_start,
                                             .logical_start = g->logical_start,
                                             .logical_length = note ? 1 : g->logical_length,
                                             .scalars = note ? &blank : scalars + (i - first),
                                             .scalar_count = g->scalar_count};
        litryn_typesetting_font font = {0};
        ++b->report.work.egcs;
        ++b->report.work.resolver_calls;
        TRY(b->request->resolve_font(b->request->font_user, &q, &font));
        if (!font.found)
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_FONT_UNAVAILABLE, g->logical_start,
                          g->logical_length);
        }
        if (font.face.value != run->record->face.value)
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_FONT_IDENTITY_CHANGED, g->logical_start,
                          g->logical_length);
        }
        if (i == first)
        {
            token = font.token;
        }
        i += g->scalar_count;
    }
    litryn_typesetting_shape_request q = {.utf8 = b->input.utf8,
                                          .logical_start = start,
                                          .logical_length = end - start,
                                          .context_start = run->context_start,
                                          .context_length = run->record->context_length,
                                          .beginning = beginning,
                                          .ending = ending,
                                          .key = run->record->key,
                                          .family = family,
                                          .language = language,
                                          .features = features,
                                          .face = run->record->face,
                                          .font_token = token,
                                          .level = run->record->level,
                                          .direction = run->record->direction,
                                          .script = run->record->script};
    litryn_typesetting_outcome outcome;
    ++b->report.work.shaper_calls;
    const size_t chain = chain_first(b, run_index);
    const size_t chain_end = chain_last(b, run_index);
    if (chain != chain_end)
    {
        /* Read as typesetting shaped it: its chain's notes as U+2060, five scalars of context
         * either side within the chain (all a shaper keeps), the rest as it stands. */
        const size_t floor =
            scalar_lower(b, litryn_typesetting_run_at(&b->text, chain).logical_start);
        const litryn_typesetting_run_view chain_tail =
            litryn_typesetting_run_at(&b->text, chain_end);
        const size_t ceiling = scalar_lower(b, run_end(&chain_tail));
        const size_t lo = first - floor > 5 ? first - 5 : floor;
        const size_t hi = ceiling - last > 5 ? last + 5 : ceiling;
        TRY(litryn_typesetting_scalars_read(&b->text, lo, hi - lo, &b->scalars));
        const litryn_typesetting_scalar *probe = (const litryn_typesetting_scalar *)b->scalars.data;
        const size_t lo_byte = probe[0].logical_start;
        const size_t hi_byte = hi == b->text.scalar_count
                                   ? b->input.utf8_length
                                   : litryn_typesetting_scalar_at(&b->text, hi).logical_start;
        TRY(litryn_shape_joined_request(&b->joined, probe, hi - lo, lo_byte, hi_byte, &q));
        TRY(litryn_shape_collect(&b->output, &q, b->joined.starts.data, b->joined.starts.length,
                                 sizeof(litryn_u32), 0, sizeof(litryn_u32), b->request->shape,
                                 b->request->shape_user, &outcome));
    }
    else
    {
        TRY(litryn_shape_collect(
            &b->output, &q, scalars, last - first, sizeof(litryn_typesetting_scalar),
            offsetof(litryn_typesetting_scalar, logical_start), sizeof(litryn_u32),
            b->request->shape, b->request->shape_user, &outcome));
    }
    if (outcome != LITRYN_TYPESETTING_SHAPED)
    {
        return refuse(b,
                      outcome == LITRYN_TYPESETTING_SHAPER_REJECTED
                          ? LITRYN_LINE_RECONSTRUCT_SHAPER_REJECTED
                          : LITRYN_LINE_RECONSTRUCT_INVALID_SHAPER_OUTPUT,
                      start, end - start);
    }
    if (b->output.units_per_em != run->record->units_per_em)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_SHAPER_OUTPUT, start, end - start);
    }
    if (b->output.wire.length > b->report.work.peak_wire_glyphs)
    {
        b->report.work.peak_wire_glyphs = b->output.wire.length;
    }
    return LITRYN_OK;
}

static bool certified(const builder *b, size_t relative)
{
    if (!(b->output.capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID))
    {
        return false;
    }
    const litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    bool found = false;
    for (size_t i = 0; i < b->output.wire.length; ++i)
    {
        if (wire[i].cluster_start == relative)
        {
            found = true;
            if (wire[i].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT)
            {
                return false;
            }
        }
    }
    return found;
}

/* Whether the probe shaped from `from` sets the text [start, end) of the runs it reads across
 * as their original shaping does: the same clusters, glyphs, advances and offsets (a note's
 * glyph, which typesetting zeroes, by its glyph alone). A probe across a margin note publishes
 * its own run's part alone, its other glyphs exactly the originals that stay. */
static bool original_equal(const builder *b, size_t from, size_t start, size_t end)
{
    if (start == end)
    {
        return true;
    }
    const litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    size_t w = 0;
    while (w < b->output.wire.length && wire[w].cluster_start < start - from)
    {
        ++w;
    }
    const litryn_typesetting_run_view head_run =
        litryn_typesetting_run_at(&b->text, run_lower(b, start));
    size_t c = cluster_lower(b, &head_run, start);
    for (; c < b->text.cluster_count &&
           litryn_typesetting_cluster_at(&b->text, c).logical_start < end;
         ++c)
    {
        const litryn_typesetting_cluster x_value = litryn_typesetting_cluster_at(&b->text, c);
        const litryn_typesetting_cluster *x = &x_value;
        const bool object = (x->flags & LITRYN_TYPESETTING_CLUSTER_OBJECT) != 0;
        for (size_t g = x->first_glyph; g < x->first_glyph + x->glyph_count; ++g, ++w)
        {
            const litryn_typesetting_glyph o_value = litryn_typesetting_glyph_at(&b->text, g);
            const litryn_typesetting_glyph *o = &o_value;
            if (w == b->output.wire.length || wire[w].cluster_start != x->logical_start - from ||
                wire[w].glyph != o->glyph ||
                (!object &&
                 (wire[w].x_advance != o->x_advance || wire[w].y_advance != o->y_advance ||
                  wire[w].x_offset != o->x_offset || wire[w].y_offset != o->y_offset)))
            {
                return false;
            }
        }
    }
    return w == b->output.wire.length || wire[w].cluster_start >= end - from;
}

/* Trim only a proved whole-cluster logical prefix of the validated probe. RTL
 * prefix glyphs are at the end of the backend array, not reversed or sorted. A probe shaped from
 * `from` before `start`, across a margin note (left_side), drops its glyphs before `start`. */
static litryn_result publish(builder *b, size_t run_index, size_t from, size_t start, size_t end,
                             litryn_line_reconstruct_side side)
{
    const litryn_typesetting_run_view old_at = litryn_typesetting_run_at(&b->text, run_index);
    const litryn_typesetting_run_view *old = &old_at;
    litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    size_t first = 0;
    size_t count = b->output.wire.length;
    if (from != start)
    {
        if (old->record->direction == LITRYN_TYPESETTING_RTL || from > start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Notes join left-to-right text alone. */
        }
        while (first < count && wire[first].cluster_start < start - from)
        {
            ++first;
        }
        for (size_t i = first; i < count; ++i)
        {
            wire[i].cluster_start -= start - from;
        }
        wire += first;
        count -= first;
        first = 0;
    }
    if (old->record->direction == LITRYN_TYPESETTING_RTL)
    {
        while (first < count && wire[first].cluster_start >= end - start)
        {
            ++first;
        }
        count -= first;
    }
    else
    {
        const size_t available = count;
        count = 0;
        while (count < available && wire[count].cluster_start < end - start)
        {
            ++count;
        }
    }
    int64_t advance = 0;
    for (size_t i = first; i < first + count; ++i)
    {
        int64_t a = wire[i].x_advance;
        if ((a > 0 && advance > INT64_MAX - a) || (a < 0 && advance < INT64_MIN - a))
        {
            return LITRYN_ERROR_LIMIT;
        }
        advance += a;
    }
    litryn_layout_unit size;
    litryn_layout_unit width;
    TRY(litryn_layout_from_length(old->record->key.size, &size));
    TRY(litryn_layout_scale_advance(advance, size, b->output.units_per_em, &width));
    if (width == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_typesetting_run run = {
        .logical_start = start, .logical_length = end - start, .direction = old->record->direction};
    TRY(litryn_shape_publish(count == 0 ? NULL : wire + first, count, b->result->patches.length,
                             &run, &b->result->glyphs, &b->result->clusters));
    litryn_typesetting_cluster *made = b->result->clusters.data;
    for (size_t i = run.first_cluster; i < run.first_cluster + run.cluster_count; ++i)
    {
        /* As typesetting flags it: a cluster ending inside a grapheme cluster. */
        if (!egc_boundary(b, (size_t)made[i].logical_start + made[i].logical_length))
        {
            made[i].flags |= LITRYN_TYPESETTING_CLUSTER_JOINED;
        }
    }
    litryn_line_reconstruct_patch patch = {.original_run = run_index,
                                           .logical_start = start,
                                           .logical_length = end - start,
                                           .side = side,
                                           .first_glyph = run.first_glyph,
                                           .glyph_count = run.glyph_count,
                                           .first_cluster = run.first_cluster,
                                           .cluster_count = run.cluster_count,
                                           .units_per_em = b->output.units_per_em,
                                           .capabilities = b->output.capabilities,
                                           .natural_advance = width < 0 ? -width : width,
                                           .prefix_splice_safe = true,
                                           .suffix_splice_safe = true};
    TRY(litryn_vector_append(&b->result->patches, &patch, 1));
    b->report.work.glyphs += run.glyph_count;
    b->report.work.clusters += run.cluster_count;
    ++b->report.work.sides;
    return LITRYN_OK;
}

/* The line's last run, reshaped from its first concat-safe cluster before the boundary (or its
 * line's or run's start) to the boundary. A run a margin note joins (joins_next) starts no
 * shaping: the probe reads back across the note into the text before it, and publishes its own
 * run's part once what it set before that equals the original shaping (original_equal). */
static litryn_result left_side(builder *b, size_t run_index)
{
    const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, run_index);
    const litryn_typesetting_run_view *run = &run_at;
    const litryn_typesetting_run_view chain_at =
        litryn_typesetting_run_at(&b->text, chain_first(b, run_index));
    const litryn_typesetting_run_view *chain = &chain_at;
    size_t boundary = b->report.boundary;
    size_t floor =
        b->report.line_start > chain->logical_start ? b->report.line_start : chain->logical_start;
    size_t true_floor = floor;
    if (b->request->has_left_splice_floor && b->request->left_splice_floor > floor)
    {
        floor = b->request->left_splice_floor;
    }
    bool concat = (run->record->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0;
    const size_t first_cluster = chain->first_cluster;
    size_t cursor = cluster_lower(b, run, boundary);
    size_t minimum = 1;
    for (;;)
    {
        size_t start = floor;
        while (concat && cursor > first_cluster)
        {
            const litryn_typesetting_cluster c_value =
                litryn_typesetting_cluster_at(&b->text, --cursor);
            const litryn_typesetting_cluster *c = &c_value;
            ++b->report.work.clusters_walked;
            if (c->logical_start <= floor)
            {
                break;
            }
            if (boundary - c->logical_start >= minimum &&
                !(c->flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT) &&
                egc_boundary(b, c->logical_start))
            {
                start = c->logical_start;
                break;
            }
        }
        TRY(shape(b, run_index, start, boundary,
                  start == b->report.line_start || start == run->context_start, true));
        if (start == true_floor || certified(b, 0))
        {
            if (start >= run->logical_start)
            {
                return publish(b, run_index, start, start, boundary, LITRYN_LINE_RECONSTRUCT_LEFT);
            }
            if (!original_equal(b, start, start, run->logical_start))
            {
                return refuse(b, LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED, run->logical_start, 0);
            }
            return publish(b, run_index, start, run->logical_start, boundary,
                           LITRYN_LINE_RECONSTRUCT_LEFT);
        }
        if (start == floor)
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED, start, 0);
        }
        ++b->report.work.retries;
        size_t width = boundary - start;
        minimum = width > (boundary - floor) / 2 ? boundary - floor : width * 2;
        if (!(b->output.capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID))
        {
            concat = false;
        }
    }
}

/* The next line's first run, reshaped from the boundary to its first concat-safe cluster after
 * it (or its run's end). A run joining a margin note (joins_next) ends no shaping: the probe reads
 * on across the note into the text after it, and publishes its own run's part once what it set
 * after that equals the original shaping (original_equal). */
static litryn_result right_side(builder *b, size_t run_index)
{
    const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, run_index);
    const litryn_typesetting_run_view *run = &run_at;
    const litryn_typesetting_run_view chain_at =
        litryn_typesetting_run_at(&b->text, chain_last(b, run_index));
    const litryn_typesetting_run_view *chain = &chain_at;
    size_t boundary = b->report.boundary;
    const size_t own = run_end(run);
    size_t ceiling = run_end(chain);
    bool concat = (run->record->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0;
    size_t cursor = cluster_lower(b, run, boundary);
    size_t last = chain->first_cluster + chain->record->cluster_count;
    size_t minimum = 1;
    for (;;)
    {
        size_t end = ceiling;
        size_t probe = ceiling;
        while (concat && cursor < last)
        {
            const litryn_typesetting_cluster c_value =
                litryn_typesetting_cluster_at(&b->text, cursor++);
            const litryn_typesetting_cluster *c = &c_value;
            ++b->report.work.clusters_walked;
            if (c->logical_start <= boundary)
            {
                continue;
            }
            if (c->logical_start - boundary >= minimum &&
                !(c->flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT) &&
                egc_boundary(b, c->logical_start))
            {
                end = c->logical_start;
                /* End flags do not exist at a buffer endpoint. Shape one original
                 * cluster beyond the candidate, rounded out to an EGC boundary. */
                size_t scalar = scalar_lower(b, c->logical_start + c->logical_length) - 1;
                litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(
                    &b->text, litryn_typesetting_scalar_at(&b->text, scalar).grapheme);
                probe = g.logical_start + g.logical_length;
                if ((c->flags & LITRYN_TYPESETTING_CLUSTER_OBJECT) && probe < ceiling)
                {
                    /* A margin note the probe would end on is no glyph a pair meets: the
                     * cluster beyond is the text after it, whose pair with the text before the
                     * note its shaping applies (finish_joined). */
                    g = litryn_typesetting_grapheme_at(
                        &b->text,
                        litryn_typesetting_scalar_at(&b->text, scalar_lower(b, probe)).grapheme);
                    probe = g.logical_start + g.logical_length;
                }
                break;
            }
        }
        TRY(shape(b, run_index, boundary, probe, true,
                  probe == run->context_start + run->record->context_length));
        if (end == ceiling || certified(b, end - boundary))
        {
            if (end <= own)
            {
                return publish(b, run_index, boundary, boundary, end,
                               LITRYN_LINE_RECONSTRUCT_RIGHT);
            }
            if (!original_equal(b, boundary, own, end))
            {
            }
            return publish(b, run_index, boundary, boundary, own, LITRYN_LINE_RECONSTRUCT_RIGHT);
        }
        ++b->report.work.retries;
        size_t width = end - boundary;
        minimum = width > (ceiling - boundary) / 2 ? ceiling - boundary : width * 2;
        if (!(b->output.capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID))
        {
            concat = false;
        }
    }
}

litryn_result litryn_line_reconstruct_build(litryn_allocator allocator,
                                            const litryn_line_reconstruct_request *request,
                                            litryn_line_reconstruct_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || request->linebreak == NULL ||
        request->resolve_font == NULL || request->shape == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder storage = {.request = request,
                       .report = {.outcome = LITRYN_LINE_RECONSTRUCT_READY,
                                  .paragraph = request->handoff.paragraph,
                                  .line_start = request->handoff.line_start,
                                  .boundary = request->handoff.boundary}};
    builder *b = &storage;
    TRY(litryn_linebreak_get(request->linebreak, &b->breaks));
    TRY(litryn_typesetting_get(b->breaks.typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    size_t left = 0;
    size_t right = 0;
    litryn_result status = validate(b, &left, &right);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (b->report.outcome != LITRYN_LINE_RECONSTRUCT_READY)
    {
        *out = b->report;
        return LITRYN_OK;
    }
    TRY(litryn_allocate(allocator, sizeof(*b->result), _Alignof(litryn_line_reconstruct_result),
                        (void **)&b->result));
    *b->result = (litryn_line_reconstruct_result){.allocator = allocator,
                                                  .input = request->linebreak,
                                                  .request = *request,
                                                  .paragraph = b->report.paragraph,
                                                  .line_start = b->report.line_start,
                                                  .boundary = b->report.boundary};
    if (status == LITRYN_OK)
    {
        status = litryn_shape_joined_init(&b->joined, allocator);
    }
    litryn_vector *v[] = {&b->result->patches, &b->result->glyphs, &b->result->clusters,
                          &b->output.wire, &b->scalars};
    const size_t sizes[] = {sizeof(litryn_line_reconstruct_patch), sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_typesetting_cluster),
                            sizeof(litryn_typesetting_shaper_glyph),
                            sizeof(litryn_typesetting_scalar)};
    const size_t alignments[] = {
        _Alignof(litryn_line_reconstruct_patch), _Alignof(litryn_typesetting_glyph),
        _Alignof(litryn_typesetting_cluster), _Alignof(litryn_typesetting_shaper_glyph),
        _Alignof(litryn_typesetting_scalar)};
    for (size_t i = 0; i < 5 && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(v[i], allocator, sizes[i], alignments[i]);
    }
    if (status == LITRYN_OK)
    {
        status = left_side(b, left);
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_RECONSTRUCT_READY)
    {
        status = right_side(b, right);
    }
    litryn_vector_destroy(&b->output.wire);
    litryn_vector_destroy(&b->scalars);
    litryn_shape_joined_destroy(&b->joined);
    if (status != LITRYN_OK || b->report.outcome != LITRYN_LINE_RECONSTRUCT_READY)
    {
        litryn_line_reconstruct_destroy(b->result);
    }
    else
    {
        b->report.result = b->result;
    }
    if (status == LITRYN_OK)
    {
        *out = b->report;
    }
    return status;
}

litryn_result litryn_line_reconstruct_can_reuse(const litryn_line_reconstruct_result *r,
                                                const litryn_line_reconstruct_request *q, bool *out)
{
    if (!r || !q || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    const litryn_line_reconstruct_request *old = &r->request;
    if (q->linebreak != r->input || q->shape != old->shape || q->shape_user != old->shape_user ||
        q->resolve_font != old->resolve_font || q->font_user != old->font_user ||
        q->handoff.paragraph != r->paragraph || q->handoff.boundary != r->boundary ||
        q->handoff.line_start < r->line_start || r->patches.length != 2)
    {
        return LITRYN_OK;
    }
    const litryn_line_reconstruct_patch *p = r->patches.data;
    /* The canonical success must itself have required a certified join, not
     * acceptance at true_floor. All probes descend to p[0].logical_start. With
     * both floors strictly below it, neither retry clipping nor BOT can change. */
    if (q->handoff.line_start >= p[0].logical_start ||
        (q->has_left_splice_floor && q->left_splice_floor >= p[0].logical_start))
    {
        return LITRYN_OK;
    }
    builder storage = {.request = q, .report = {.outcome = LITRYN_LINE_RECONSTRUCT_READY}};
    builder *b = &storage;
    TRY(litryn_linebreak_get(q->linebreak, &b->breaks));
    TRY(litryn_typesetting_get(b->breaks.typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    size_t left = 0;
    size_t right = 0;
    TRY(validate(b, &left, &right));
    const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, left);
    const litryn_typesetting_run_view *run = &run_at;
    /* A probe across a margin note began before its run (left_side): never kept. */
    *out = chain_first(b, left) == left && p[0].original_run == left &&
           p[1].original_run == right && p[0].logical_start > run->logical_start &&
           p[0].logical_start > r->line_start &&
           (!old->has_left_splice_floor || old->left_splice_floor < p[0].logical_start);
    return LITRYN_OK;
}

void litryn_line_reconstruct_destroy(litryn_line_reconstruct_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->patches);
    litryn_vector_destroy(&result->glyphs);
    litryn_vector_destroy(&result->clusters);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_line_reconstruct_result));
}

litryn_result litryn_line_reconstruct_get(const litryn_line_reconstruct_result *result,
                                          litryn_line_reconstruct_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_reconstruct_view){.linebreak = result->input,
                                          .paragraph = result->paragraph,
                                          .line_start = result->line_start,
                                          .boundary = result->boundary,
                                          .patches = result->patches.data,
                                          .patch_count = result->patches.length,
                                          .glyphs = result->glyphs.data,
                                          .glyph_count = result->glyphs.length,
                                          .clusters = result->clusters.data,
                                          .cluster_count = result->clusters.length};
    return LITRYN_OK;
}
