#include "line_discretionary_internal.h"
#include "typesetting_shape.h"
#include "utf8.h"
#include <string.h>
#include <utf8proc.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_LINE_DISCRETIONARY_READY) \
            return status_; \
    } while (0)

struct litryn_line_discretionary_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *input;
    size_t paragraph, line_start, boundary;
    litryn_line_discretionary_patch patches[2];
    litryn_vector bytes, mappings, runs, glyphs, clusters;
};

typedef struct display_egc
{
    size_t start, length, first_scalar, scalar_count;
    bool original;
} display_egc;

typedef struct builder
{
    const litryn_line_discretionary_request *request;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    litryn_line_discretionary_result *result;
    litryn_line_discretionary_report report;
    litryn_line_discretionary_transform transform;
    size_t left, right, shy, floor, true_floor, ceiling;
    bool automatic;
    size_t word_start, word_length;
    bool ceiling_edge;
    litryn_vector generated, bytes, scalars, egcs;
    litryn_shape_output output;
} builder;

static litryn_result refuse(builder *b, litryn_line_discretionary_outcome outcome)
{
    b->report.outcome = outcome;
    return LITRYN_OK;
}

static size_t scalar_lower(const builder *b, size_t byte)
{
    size_t lo = 0;
    size_t hi = b->text.scalar_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (b->text.scalars[m].logical_start < byte)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return lo;
}

static bool egc_boundary(const builder *b, size_t byte)
{
    size_t i = scalar_lower(b, byte);
    if (i == b->text.scalar_count)
    {
        return byte == b->input.utf8_length;
    }
    return b->text.scalars[i].logical_start == byte &&
           b->text.graphemes[b->text.scalars[i].grapheme].logical_start == byte;
}

static size_t run_lower(const builder *b, size_t byte)
{
    size_t lo = 0;
    size_t hi = b->text.run_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (b->text.runs[m].logical_start + b->text.runs[m].logical_length <= byte)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return lo;
}

static size_t opportunity_lower(const builder *b, const litryn_linebreak_paragraph *p, size_t byte)
{
    size_t lo = p->first_opportunity;
    size_t hi = lo + p->opportunity_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (b->breaks.opportunities[m].logical_boundary < byte)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return lo;
}

static size_t cluster_lower(const builder *b, const litryn_typesetting_run *r, size_t byte)
{
    size_t lo = r->first_cluster;
    size_t hi = lo + r->cluster_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (b->text.clusters[m].logical_start < byte)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return lo;
}

static litryn_result admission(builder *b)
{
    const litryn_lineflow_report *h = &b->request->handoff;
    if (h->linebreak != b->request->linebreak || h->result != NULL ||
        h->outcome != LITRYN_LINEFLOW_RESHAPE_REQUIRED ||
        h->reason != LITRYN_LINEFLOW_SOFT_HYPHEN || h->paragraph >= b->breaks.paragraph_count)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    const litryn_linebreak_paragraph *p = &b->breaks.paragraphs[h->paragraph];
    if (h->line_start < p->logical_start || h->boundary <= h->line_start ||
        h->boundary > p->logical_start + p->logical_length || !egc_boundary(b, h->line_start) ||
        !egc_boundary(b, h->boundary))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    size_t oi = opportunity_lower(b, p, h->boundary);
    size_t end = p->first_opportunity + p->opportunity_count;
    if (!b->automatic && (oi == end || b->breaks.opportunities[oi].logical_boundary != h->boundary))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    size_t si = scalar_lower(b, h->boundary);
    if (si == 0 || (!b->automatic && b->text.scalars[si - 1].value != 0xad) ||
        b->text.scalars[si - 1].logical_start < p->logical_start)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    b->shy = b->automatic ? h->boundary : b->text.scalars[si - 1].logical_start;
    if (b->automatic &&
        (b->word_start < p->logical_start || b->word_start >= h->boundary ||
         b->word_length > p->logical_start + p->logical_length - b->word_start ||
         b->word_length <= h->boundary - b->word_start || !egc_boundary(b, b->word_start) ||
         !egc_boundary(b, b->word_start + b->word_length)))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    size_t start = opportunity_lower(b, p, h->line_start);
    if (h->line_start != p->logical_start && !b->request->has_left_splice_floor &&
        (start == end || b->breaks.opportunities[start].logical_boundary != h->line_start ||
         (b->breaks.opportunities[start].safety != LITRYN_LINEBREAK_SHAPE_SAFE &&
          !b->request->has_left_splice_floor)))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    for (size_t i = start; i < oi; ++i)
    {
        if (b->breaks.opportunities[i].logical_boundary > h->line_start &&
            b->breaks.opportunities[i].kind == LITRYN_LINEBREAK_MANDATORY)
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
        }
    }
    b->left = run_lower(b, b->text.scalars[si - 1].logical_start);
    if (b->left >= b->text.run_count)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    const litryn_typesetting_run *l = &b->text.runs[b->left];
    if (l->paragraph != h->paragraph || l->logical_start > b->shy ||
        h->line_start < l->context_start)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    b->floor = h->line_start > l->logical_start ? h->line_start : l->logical_start;
    b->true_floor = b->floor;
    if (b->request->has_left_splice_floor)
    {
        size_t floor = b->request->left_splice_floor;
        if (floor < h->line_start || floor >= h->boundary || !egc_boundary(b, floor))
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED);
        }
        if (floor > b->floor)
        {
            size_t ci = cluster_lower(b, l, floor);
            if (!(l->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) ||
                ci == l->first_cluster + l->cluster_count ||
                b->text.clusters[ci].logical_start != floor ||
                (b->text.clusters[ci].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT))
            {
                return refuse(b, LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED);
            }
            b->floor = floor;
        }
    }
    b->right = run_lower(b, h->boundary);
    if (b->right == b->text.run_count || b->text.runs[b->right].paragraph != h->paragraph ||
        b->text.runs[b->right].logical_start > h->boundary ||
        b->text.runs[b->right].context_start != l->context_start ||
        b->text.runs[b->right].context_length != l->context_length)
    {
        b->right = SIZE_MAX;
    }
    b->ceiling = h->boundary;
    b->ceiling_edge = true;
    if (b->right != SIZE_MAX)
    {
        const litryn_typesetting_run *r = &b->text.runs[b->right];
        b->ceiling = r->logical_start + r->logical_length;
        b->ceiling_edge = b->ceiling == r->context_start + r->context_length;
        for (size_t i = oi + (b->automatic ? 0U : 1U);
             i < end && b->breaks.opportunities[i].separator_start < b->ceiling; ++i)
        {
            if (b->breaks.opportunities[i].separator_length != 0)
            {
                b->ceiling = b->breaks.opportunities[i].separator_start;
                b->ceiling_edge = true;
                break;
            }
        }
    }
    ++b->report.work.boundaries;
    return LITRYN_OK;
}

static bool valid_utf8(const unsigned char *bytes, size_t length)
{
    litryn_utf8_decoder d = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        (void)litryn_utf8_decode_byte(&d, bytes[i]);
        if (!d.valid)
        {
            return false;
        }
    }
    return d.have == 0;
}

static litryn_result policy_request(builder *b, litryn_line_discretionary_policy_request *out)
{
    const litryn_typesetting_run *l = &b->text.runs[b->left];
    const litryn_typesetting_run *r = b->right == SIZE_MAX ? NULL : &b->text.runs[b->right];
    litryn_line_discretionary_policy_request q = {
        .paragraph = b->report.paragraph,
        .line_start = b->report.line_start,
        .boundary = b->report.boundary,
        .trigger_start = b->shy,
        .trigger = b->automatic ? LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION
                                : LITRYN_LINE_DISCRETIONARY_SOFT_HYPHEN,
        .has_word_context = b->automatic,
        .word_start = b->word_start,
        .word_length = b->word_length,
        .trigger_length = b->report.boundary - b->shy,
        .left_transform_floor = b->floor,
        .text = &b->text,
        .logical_utf8 = b->input.utf8,
        .logical_length = b->input.utf8_length,
        .left_run = l,
        .right_run = r};
    TRY(litryn_typography_get_text(b->input.typography, l->key.language, &q.left_language));
    if (r != NULL)
    {
        TRY(litryn_typography_get_text(b->input.typography, r->key.language, &q.right_language));
    }
    *out = q;
    return LITRYN_OK;
}

static litryn_result validate_transform(builder *b)
{
    litryn_line_discretionary_replacement *a = &b->transform.left;
    litryn_line_discretionary_replacement *z = &b->transform.right;
    if (a->logical_length > SIZE_MAX - a->logical_start ||
        z->logical_length > SIZE_MAX - z->logical_start || a->length > SIZE_MAX - z->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (a->length > PTRDIFF_MAX || z->length > PTRDIFF_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (a->logical_start + a->logical_length != b->report.boundary || a->logical_start > b->shy ||
        z->logical_start != b->report.boundary || (a->length != 0 && a->utf8 == NULL) ||
        (z->length != 0 && z->utf8 == NULL))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_TRANSFORM);
    }
    if (a->logical_start < b->floor || z->logical_start + z->logical_length > b->ceiling ||
        !egc_boundary(b, a->logical_start) ||
        !egc_boundary(b, z->logical_start + z->logical_length))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_UNSUPPORTED_TRANSFORM_RANGE);
    }
    if (!valid_utf8(a->utf8, a->length) || !valid_utf8(z->utf8, z->length))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_TRANSFORM);
    }
    return LITRYN_OK;
}

static litryn_result policy(builder *b, const litryn_line_discretionary_transform *supplied)
{
    if (supplied)
    {
        b->transform = *supplied;
    }
    else
    {
        litryn_line_discretionary_policy_request q;
        TRY(policy_request(b, &q));
        bool available = false;
        ++b->report.work.policy_calls;
        TRY(b->request->policy(b->request->policy_user, &q, &b->transform, &available));
        if (!available)
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_POLICY_UNAVAILABLE);
        }
    }
    TRY(validate_transform(b));
    litryn_line_discretionary_replacement *a = &b->transform.left;
    litryn_line_discretionary_replacement *z = &b->transform.right;
    TRY(litryn_vector_append(&b->generated, a->utf8, a->length));
    TRY(litryn_vector_append(&b->generated, z->utf8, z->length));
    const unsigned char *bytes = b->generated.data;
    a->utf8 = bytes;
    z->utf8 = bytes == NULL ? NULL : bytes + a->length;
    return LITRYN_OK;
}

static litryn_result decode(builder *b, size_t generated_start, size_t generated_length)
{
    litryn_vector_clear(&b->scalars);
    litryn_vector_clear(&b->egcs);
    litryn_utf8_decoder d = {.valid = true};
    utf8proc_int32_t state = 0;
    utf8proc_int32_t previous = 0;
    size_t start = 0;
    const unsigned char *bytes = b->bytes.data;
    for (size_t i = 0; i < b->bytes.length; ++i)
    {
        if (!litryn_utf8_decode_byte(&d, bytes[i]))
        {
            continue;
        }
        litryn_u32 value = litryn_utf8_decoded_scalar(&d);
        bool boundary = b->scalars.length == 0 ||
                        utf8proc_grapheme_break_stateful(previous, (utf8proc_int32_t)value, &state);
        if (boundary)
        {
            display_egc g = {.start = start, .first_scalar = b->scalars.length};
            TRY(litryn_vector_append(&b->egcs, &g, 1));
            ++b->report.work.egcs;
        }
        display_egc *g = &((display_egc *)b->egcs.data)[b->egcs.length - 1];
        g->length = i + 1 - g->start;
        ++g->scalar_count;
        g->original |= start < generated_start || start - generated_start >= generated_length;
        litryn_typesetting_display_scalar s = {
            .value = value, .byte_start = start, .byte_length = i + 1 - start};
        TRY(litryn_vector_append(&b->scalars, &s, 1));
        ++b->report.work.scalars;
        previous = (utf8proc_int32_t)value;
        start = i + 1;
    }
    return d.valid && d.have == 0 ? LITRYN_OK
                                  : refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_TRANSFORM);
}

static bool display_boundary(const builder *b, size_t byte)
{
    const display_egc *g = b->egcs.data;
    size_t lo = 0;
    size_t hi = b->egcs.length;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (g[m].start < byte)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return byte == b->bytes.length || (lo < b->egcs.length && g[lo].start == byte);
}

static litryn_result mapping(builder *b, bool side, size_t display, size_t length,
                             litryn_line_discretionary_origin origin, size_t logical,
                             size_t consumed)
{
    if (length == 0 && consumed == 0)
    {
        return LITRYN_OK;
    }
    litryn_line_discretionary_mapping m = {.patch = side,
                                           .display_start = display,
                                           .display_length = length,
                                           .origin = origin,
                                           .logical_start = logical,
                                           .logical_length = consumed};
    return litryn_vector_append(&b->result->mappings, &m, 1);
}

static bool certificate(const litryn_shape_output *output, size_t byte)
{
    if (!(output->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID))
    {
        return false;
    }
    const litryn_typesetting_shaper_glyph *wire = output->wire.data;
    bool found = false;
    for (size_t i = 0; i < output->wire.length; ++i)
    {
        if (wire[i].cluster_start == byte)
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

/* Append only a proven whole-cluster prefix. Backend glyph order and display
 * cluster order are independent. Scratch probe bytes never reach the result. */
static litryn_result publish_run(builder *b, bool side, const litryn_typesetting_run *old,
                                 const litryn_typesetting_shape_request *q, size_t keep,
                                 litryn_layout_unit *advance)
{
    if (q->logical_start >= keep)
    {
        return LITRYN_OK;
    }
    size_t length = q->logical_length;
    if (length > keep - q->logical_start)
    {
        length = keep - q->logical_start;
    }
    const litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    size_t first = 0;
    size_t count = b->output.wire.length;
    bool rtl = q->direction == LITRYN_TYPESETTING_RTL;
    if (rtl)
    {
        while (first < count && wire[first].cluster_start >= length)
        {
            ++first;
        }
        count -= first;
    }
    else
    {
        count = 0;
        while (count < b->output.wire.length && wire[count].cluster_start < length)
        {
            ++count;
        }
    }
    wire = count == 0 ? NULL : wire + first;
    size_t base = b->result->bytes.length;
    litryn_line_discretionary_run run = {.patch = side,
                                         .display_start = base + q->logical_start,
                                         .display_length = length,
                                         .key = old->key,
                                         .face = q->face,
                                         .level = old->level,
                                         .direction = old->direction,
                                         .script = old->script,
                                         .units_per_em = b->output.units_per_em,
                                         .capabilities = b->output.capabilities,
                                         .first_glyph = b->result->glyphs.length,
                                         .glyph_count = count,
                                         .first_cluster = b->result->clusters.length};
    int64_t sum = 0;
    for (size_t i = 0; i < count; ++i)
    {
        int64_t a = wire[i].x_advance;
        if ((a > 0 && sum > INT64_MAX - a) || (a < 0 && sum < INT64_MIN - a))
        {
            return LITRYN_ERROR_LIMIT;
        }
        sum += a;
        litryn_typesetting_glyph g = {.glyph = (litryn_u32)wire[i].glyph,
                                      .x_advance = (int32_t)a,
                                      .y_advance = (int32_t)wire[i].y_advance,
                                      .x_offset = (int32_t)wire[i].x_offset,
                                      .y_offset = (int32_t)wire[i].y_offset,
                                      .flags = wire[i].flags};
        TRY(litryn_vector_append(&b->result->glyphs, &g, 1));
    }
    size_t cursor = rtl ? count : 0;
    do
    {
        litryn_shape_cluster c;
        litryn_shape_cluster_next(wire, count, rtl, length, &cursor, &c);
        litryn_line_discretionary_cluster record = {.run = b->result->runs.length,
                                                    .display_start =
                                                        run.display_start + c.byte_start,
                                                    .display_length = c.byte_length,
                                                    .first_glyph = run.first_glyph + c.first_glyph,
                                                    .glyph_count = c.glyph_count,
                                                    .flags = c.flags,
                                                    .first_mapping = b->result->mappings.length};
        const litryn_line_discretionary_patch *p = &b->result->patches[side];
        const litryn_line_discretionary_mapping *maps = b->result->mappings.data;
        for (size_t m = p->first_mapping; m < b->result->mappings.length; ++m)
        {
            const litryn_line_discretionary_mapping *x = &maps[m];
            bool overlaps =
                x->display_length == 0
                    ? x->display_start >= record.display_start &&
                          x->display_start <= record.display_start + record.display_length
                    : x->display_start < record.display_start + record.display_length &&
                          record.display_start < x->display_start + x->display_length;
            if (overlaps)
            {
                if (record.mapping_count == 0)
                {
                    record.first_mapping = m;
                }
                ++record.mapping_count;
            }
        }
        if (b->result->clusters.length >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT; /* The glyphs' 32-bit cluster number. */
        }
        for (size_t g = record.first_glyph; g < record.first_glyph + record.glyph_count; ++g)
        {
            ((litryn_typesetting_glyph *)b->result->glyphs.data)[g].cluster =
                (litryn_u32)b->result->clusters.length;
        }
        TRY(litryn_vector_append(&b->result->clusters, &record, 1));
    } while (count != 0 && (rtl ? cursor != 0 : cursor != count));
    run.cluster_count = b->result->clusters.length - run.first_cluster;
    litryn_layout_unit size;
    litryn_layout_unit width;
    TRY(litryn_layout_from_length(old->key.size, &size));
    TRY(litryn_layout_scale_advance(sum, size, run.units_per_em, &width));
    if (width == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (width < 0)
    {
        width = -width;
    }
    if (*advance > INT64_MAX - width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *advance += width;
    return litryn_vector_append(&b->result->runs, &run, 1);
}

static litryn_result finish_run(builder *b, bool side, const litryn_typesetting_run *old,
                                litryn_typesetting_shape_request *q, size_t first, size_t count,
                                size_t keep, bool interior, bool *safe, litryn_layout_unit *advance)
{
    if (count == 0)
    {
        return LITRYN_OK;
    }
    litryn_typesetting_outcome outcome;
    ++b->report.work.shaper_calls;
    TRY(litryn_shape_collect(&b->output, q,
                             (const litryn_typesetting_display_scalar *)b->scalars.data + first,
                             count, sizeof(litryn_typesetting_display_scalar),
                             offsetof(litryn_typesetting_display_scalar, byte_start),
                             sizeof(size_t), b->request->shape, b->request->shape_user, &outcome));
    if (outcome != LITRYN_TYPESETTING_SHAPED)
    {
        return refuse(b, outcome == LITRYN_TYPESETTING_SHAPER_REJECTED
                             ? LITRYN_LINE_DISCRETIONARY_SHAPER_REJECTED
                             : LITRYN_LINE_DISCRETIONARY_INVALID_SHAPER_OUTPUT);
    }
    if (q->face.value == old->face.value && b->output.units_per_em != old->units_per_em)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_SHAPER_OUTPUT);
    }
    if (interior && q->face.value == old->face.value)
    {
        size_t at = side == 0 ? 0 : keep;
        if (at >= q->logical_start && at - q->logical_start < q->logical_length)
        {
            *safe = certificate(&b->output, at - q->logical_start) && display_boundary(b, at);
        }
    }
    if (q->logical_start < keep && keep - q->logical_start < q->logical_length && !*safe)
    {
        return LITRYN_OK; /* Failed probe; caller discards staging and extends. */
    }
    return publish_run(b, side, old, q, keep, advance);
}

static litryn_result shape_side(builder *b, bool side, const litryn_typesetting_run *old,
                                size_t start, size_t probe, size_t keep, bool interior, bool *safe,
                                litryn_layout_unit *advance)
{
    const litryn_line_discretionary_transform *t = &b->transform;
    litryn_typesetting_text_slice pre[2];
    litryn_typesetting_text_slice post[2];
    size_t pn = 0;
    size_t sn = 0;
    if (side == 0)
    {
        pre[pn++] = (litryn_typesetting_text_slice){b->input.utf8 + old->context_start,
                                                    start - old->context_start};
        post[sn++] = (litryn_typesetting_text_slice){t->right.utf8, t->right.length};
        size_t re = t->right.logical_start + t->right.logical_length;
        post[sn++] = (litryn_typesetting_text_slice){b->input.utf8 + re,
                                                     old->context_start + old->context_length - re};
    }
    else
    {
        pre[pn++] = (litryn_typesetting_text_slice){b->input.utf8 + old->context_start,
                                                    t->left.logical_start - old->context_start};
        pre[pn++] = (litryn_typesetting_text_slice){t->left.utf8, t->left.length};
        post[sn++] = (litryn_typesetting_text_slice){
            b->input.utf8 + probe, old->context_start + old->context_length - probe};
    }
    const char *family;
    const char *language;
    TRY(litryn_typography_get_text(b->input.typography, old->key.family, &family));
    TRY(litryn_typography_get_text(b->input.typography, old->key.language, &language));
    const display_egc *egcs = b->egcs.data;
    const litryn_typesetting_display_scalar *scalars = b->scalars.data;
    size_t first = 0;
    size_t count = 0;
    litryn_typesetting_shape_request q = {0};
    for (size_t i = 0; i < b->egcs.length; ++i)
    {
        const display_egc *g = &egcs[i];
        litryn_typesetting_font_request f = {.key = old->key,
                                             .family = family,
                                             .language = language,
                                             .utf8 =
                                                 (const unsigned char *)b->bytes.data + g->start,
                                             .logical_start = g->start,
                                             .logical_length = g->length,
                                             .display_scalars = scalars + g->first_scalar,
                                             .domain = LITRYN_TYPESETTING_DISPLAY,
                                             .scalar_count = g->scalar_count};
        litryn_typesetting_font font = {0};
        ++b->report.work.resolver_calls;
        TRY(b->request->resolve_font(b->request->font_user, &f, &font));
        if (!font.found)
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_FONT_UNAVAILABLE);
        }
        if (g->original && font.face.value != old->face.value)
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_FONT_IDENTITY_CHANGED);
        }
        if (count != 0 && font.face.value != q.face.value)
        {
            TRY(finish_run(b, side, old, &q, first, count, keep, interior, safe, advance));
            count = 0;
        }
        if (count == 0)
        {
            first = g->first_scalar;
            q = (litryn_typesetting_shape_request){
                .utf8 = b->bytes.data,
                .domain = LITRYN_TYPESETTING_DISPLAY,
                .logical_start = g->start,
                .context_length = b->bytes.length,
                .pre_context = pre,
                .pre_context_count = pn,
                .post_context = post,
                .post_context_count = sn,
                .key = old->key,
                .family = family,
                .language = language,
                .face = font.face,
                .font_token = font.token,
                .level = old->level,
                .direction = old->direction,
                .script = old->script,
                .beginning = g->start == 0 && (side == 1 || start == b->report.line_start ||
                                               start == old->context_start)};
        }
        count += g->scalar_count;
        q.logical_length = g->start + g->length - q.logical_start;
        q.ending = g->start + g->length == b->bytes.length &&
                   (side == 0 || probe == old->context_start + old->context_length ||
                    (probe == b->ceiling && b->ceiling_edge));
    }
    return finish_run(b, side, old, &q, first, count, keep, interior, safe, advance);
}

static litryn_result attempt(builder *b, bool side, size_t run_index, size_t start, size_t end,
                             size_t probe, bool interior, bool *safe)
{
    const litryn_typesetting_run *old = &b->text.runs[run_index];
    const litryn_line_discretionary_replacement *t =
        side == 0 ? &b->transform.left : &b->transform.right;
    size_t consumed_end = t->logical_start + t->logical_length;
    size_t original = side == 0 ? t->logical_start - start : probe - consumed_end;
    if (original > SIZE_MAX - t->length ||
        b->result->bytes.length > SIZE_MAX - original - t->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_vector_clear(&b->bytes);
    if (side == 0)
    {
        TRY(litryn_vector_append(&b->bytes, b->input.utf8 + start, original));
    }
    TRY(litryn_vector_append(&b->bytes, t->utf8, t->length));
    if (side == 1)
    {
        TRY(litryn_vector_append(&b->bytes, b->input.utf8 + consumed_end, original));
    }
    b->report.work.original_bytes += original;
    b->report.work.generated_bytes += t->length;
    if (b->bytes.length > b->report.work.peak_display_bytes)
    {
        b->report.work.peak_display_bytes = b->bytes.length;
    }
    TRY(decode(b, side == 0 ? original : 0, t->length));
    size_t keep = side == 0 ? b->bytes.length : t->length + end - consumed_end;
    size_t base = b->result->bytes.length;
    litryn_line_discretionary_patch *p = &b->result->patches[side];
    *p = (litryn_line_discretionary_patch){.side = (litryn_line_discretionary_side)side,
                                           .original_run = run_index,
                                           .logical_start = start,
                                           .logical_length = end - start,
                                           .display_start = base,
                                           .display_length = keep,
                                           .first_mapping = b->result->mappings.length,
                                           .first_run = b->result->runs.length,
                                           .first_cluster = b->result->clusters.length};
    size_t old_glyphs = b->result->glyphs.length;
    if (side == 0)
    {
        TRY(mapping(b, side, base, original, LITRYN_LINE_DISCRETIONARY_ORIGINAL, start, original));
    }
    TRY(mapping(b, side, base + (side == 0 ? original : 0), t->length,
                t->logical_length == 0 ? LITRYN_LINE_DISCRETIONARY_INSERTION
                                       : LITRYN_LINE_DISCRETIONARY_REPLACEMENT,
                t->logical_start, t->logical_length));
    if (side == 1)
    {
        TRY(mapping(b, side, base + t->length, end - consumed_end,
                    LITRYN_LINE_DISCRETIONARY_ORIGINAL, consumed_end, end - consumed_end));
    }
    *safe = !interior;
    TRY(shape_side(b, side, old, start, probe, keep, interior, safe, &p->natural_advance));
    if (!*safe)
    {
        b->result->mappings.length = p->first_mapping;
        b->result->runs.length = p->first_run;
        b->result->clusters.length = p->first_cluster;
        b->result->glyphs.length = old_glyphs;
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&b->result->bytes, b->bytes.data, keep));
    p->run_count = b->result->runs.length - p->first_run;
    p->cluster_count = b->result->clusters.length - p->first_cluster;
    p->mapping_count = b->result->mappings.length - p->first_mapping;
    p->prefix_splice_safe = p->suffix_splice_safe = true;
    return LITRYN_OK;
}

static litryn_result side(builder *b, bool which)
{
    size_t ri = which == 0 ? b->left : (b->right == SIZE_MAX ? b->left : b->right);
    const litryn_typesetting_run *r = &b->text.runs[ri];
    const litryn_line_discretionary_replacement *t =
        which == 0 ? &b->transform.left : &b->transform.right;
    size_t edge = which == 0 ? t->logical_start : t->logical_start + t->logical_length;
    size_t cursor = cluster_lower(b, r, edge);
    size_t minimum = 1;
    bool concat = (r->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0;
    for (;;)
    {
        size_t start = which == 0 ? b->floor : b->report.boundary;
        size_t end = which == 0 ? b->report.boundary : b->ceiling;
        size_t probe = end;
        if (which == 0)
        {
            while (concat && cursor > r->first_cluster)
            {
                const litryn_typesetting_cluster *c = &b->text.clusters[--cursor];
                ++b->report.work.clusters_walked;
                if (c->logical_start <= b->floor)
                {
                    break;
                }
                if (edge - c->logical_start >= minimum &&
                    !(c->flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT) &&
                    egc_boundary(b, c->logical_start))
                {
                    start = c->logical_start;
                    break;
                }
            }
        }
        else
        {
            while (concat && cursor < r->first_cluster + r->cluster_count)
            {
                const litryn_typesetting_cluster *c = &b->text.clusters[cursor++];
                ++b->report.work.clusters_walked;
                if (c->logical_start >= b->ceiling)
                {
                    break;
                }
                if (c->logical_start <= edge)
                {
                    continue;
                }
                if (c->logical_start - edge >= minimum &&
                    !(c->flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT) &&
                    egc_boundary(b, c->logical_start))
                {
                    end = c->logical_start;
                    size_t si = scalar_lower(b, c->logical_start + c->logical_length) - 1;
                    const litryn_typesetting_grapheme *g =
                        &b->text.graphemes[b->text.scalars[si].grapheme];
                    probe = g->logical_start + g->logical_length;
                    if (probe > b->ceiling)
                    {
                        end = probe = b->ceiling;
                    }
                    break;
                }
            }
        }
        bool interior = which == 0 ? start != b->true_floor : end != b->ceiling, safe;
        TRY(attempt(b, which, ri, start, end, probe, interior, &safe));
        if (safe)
        {
            return LITRYN_OK;
        }
        if (which == 0 && start == b->floor)
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED);
        }
        ++b->report.work.retries;
        size_t width = which == 0 ? edge - start : end - edge;
        size_t limit = which == 0 ? edge - b->floor : b->ceiling - edge;
        minimum = width > limit / 2 ? limit : width * 2;
        if (!(b->output.capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID))
        {
            concat = false;
        }
    }
}

static litryn_result build_trigger(litryn_allocator allocator,
                                   const litryn_line_discretionary_request *request, bool automatic,
                                   size_t word_start, size_t word_length,
                                   const litryn_line_discretionary_transform *supplied,
                                   litryn_line_discretionary_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out == NULL ||
        request->linebreak == NULL || (!supplied && request->policy == NULL) ||
        request->resolve_font == NULL || request->shape == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder storage = {.request = request,
                       .automatic = automatic,
                       .word_start = word_start,
                       .word_length = word_length,
                       .report = {.outcome = LITRYN_LINE_DISCRETIONARY_READY,
                                  .paragraph = request->handoff.paragraph,
                                  .line_start = request->handoff.line_start,
                                  .boundary = request->handoff.boundary}};
    builder *b = &storage;
    TRY(litryn_linebreak_get(request->linebreak, &b->breaks));
    TRY(litryn_typesetting_get(b->breaks.typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    litryn_result status = admission(b);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (b->report.outcome != LITRYN_LINE_DISCRETIONARY_READY)
    {
        *out = b->report;
        return LITRYN_OK;
    }
    TRY(litryn_allocate(allocator, sizeof(*b->result), _Alignof(litryn_line_discretionary_result),
                        (void **)&b->result));
    *b->result = (litryn_line_discretionary_result){.allocator = allocator,
                                                    .input = request->linebreak,
                                                    .paragraph = b->report.paragraph,
                                                    .line_start = b->report.line_start,
                                                    .boundary = b->report.boundary};
    litryn_vector *vectors[] = {&b->result->bytes,  &b->result->mappings, &b->result->runs,
                                &b->result->glyphs, &b->result->clusters, &b->generated,
                                &b->bytes,          &b->scalars,          &b->egcs,
                                &b->output.wire};
    const size_t sizes[] = {1,
                            sizeof(litryn_line_discretionary_mapping),
                            sizeof(litryn_line_discretionary_run),
                            sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_line_discretionary_cluster),
                            1,
                            1,
                            sizeof(litryn_typesetting_display_scalar),
                            sizeof(display_egc),
                            sizeof(litryn_typesetting_shaper_glyph)};
    const size_t alignments[] = {1,
                                 _Alignof(litryn_line_discretionary_mapping),
                                 _Alignof(litryn_line_discretionary_run),
                                 _Alignof(litryn_typesetting_glyph),
                                 _Alignof(litryn_line_discretionary_cluster),
                                 1,
                                 1,
                                 _Alignof(litryn_typesetting_display_scalar),
                                 _Alignof(display_egc),
                                 _Alignof(litryn_typesetting_shaper_glyph)};
    for (size_t i = 0; i < 10 && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], alignments[i]);
    }
    if (status == LITRYN_OK)
    {
        status = policy(b, supplied);
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_DISCRETIONARY_READY)
    {
        status = side(b, 0);
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_DISCRETIONARY_READY)
    {
        status = side(b, 1);
    }
    for (size_t i = 5; i < 10; ++i)
    {
        litryn_vector_destroy(vectors[i]);
    }
    if (status != LITRYN_OK || b->report.outcome != LITRYN_LINE_DISCRETIONARY_READY)
    {
        litryn_line_discretionary_destroy(b->result);
    }
    else
    {
        b->report.result = b->result;
        b->report.work.runs = b->result->runs.length;
        b->report.work.glyphs = b->result->glyphs.length;
        b->report.work.clusters = b->result->clusters.length;
        b->report.work.mappings = b->result->mappings.length;
    }
    if (status == LITRYN_OK)
    {
        *out = b->report;
    }
    return status;
}

void litryn_line_discretionary_destroy(litryn_line_discretionary_result *r)
{
    if (r == NULL)
    {
        return;
    }
    litryn_vector_destroy(&r->bytes);
    litryn_vector_destroy(&r->mappings);
    litryn_vector_destroy(&r->runs);
    litryn_vector_destroy(&r->glyphs);
    litryn_vector_destroy(&r->clusters);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_discretionary_result));
}

litryn_result litryn_line_discretionary_get(const litryn_line_discretionary_result *r,
                                            litryn_line_discretionary_view *out)
{
    if (r == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_discretionary_view){.linebreak = r->input,
                                            .paragraph = r->paragraph,
                                            .line_start = r->line_start,
                                            .boundary = r->boundary,
                                            .display_utf8 = r->bytes.data,
                                            .display_length = r->bytes.length,
                                            .patches = r->patches,
                                            .patch_count = 2,
                                            .mappings = r->mappings.data,
                                            .mapping_count = r->mappings.length,
                                            .runs = r->runs.data,
                                            .run_count = r->runs.length,
                                            .glyphs = r->glyphs.data,
                                            .glyph_count = r->glyphs.length,
                                            .clusters = r->clusters.data,
                                            .cluster_count = r->clusters.length};
    return LITRYN_OK;
}

litryn_result litryn_line_discretionary_build(litryn_allocator allocator,
                                              const litryn_line_discretionary_request *request,
                                              litryn_line_discretionary_report *out)
{
    return build_trigger(allocator, request, false, 0, 0, NULL, out);
}

litryn_result litryn_discretionary_automatic(litryn_allocator allocator,
                                             const litryn_line_discretionary_request *request,
                                             size_t word_start, size_t word_length,
                                             litryn_line_discretionary_report *out)
{
    return build_trigger(allocator, request, true, word_start, word_length, NULL, out);
}

/* Same admission and request construction as ordinary policy-driven shaping.
 * Returned pointers borrow lower immutable storage, except policy.text which
 * refers to caller-owned context storage. No allocator or callback is involved. */
litryn_result litryn_discretionary_inspect(const litryn_line_discretionary_request *request,
                                           bool automatic, size_t word_start, size_t word_length,
                                           litryn_discretionary_context *out)
{
    if (!request || !request->linebreak || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder storage = {.request = request,
                       .automatic = automatic,
                       .word_start = word_start,
                       .word_length = word_length,
                       .report = {.paragraph = request->handoff.paragraph,
                                  .line_start = request->handoff.line_start,
                                  .boundary = request->handoff.boundary}};
    builder *b = &storage;
    TRY(litryn_linebreak_get(request->linebreak, &b->breaks));
    TRY(litryn_typesetting_get(b->breaks.typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    litryn_result status = admission(b);
    litryn_discretionary_context result = {
        .text = b->text, .outcome = b->report.outcome, .ceiling = b->ceiling};
    if (status == LITRYN_OK && result.outcome == LITRYN_LINE_DISCRETIONARY_READY)
    {
        status = policy_request(b, &result.policy);
    }
    if (status == LITRYN_OK)
    {
        *out = result;
        out->policy.text = &out->text;
    }
    return status;
}

litryn_result litryn_discretionary_transform_build(
    litryn_allocator allocator, const litryn_line_discretionary_request *request, bool automatic,
    size_t word_start, size_t word_length, const litryn_line_discretionary_transform *transform,
    litryn_line_discretionary_report *out)
{
    if (!transform)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return build_trigger(allocator, request, automatic, word_start, word_length, transform, out);
}

litryn_result
litryn_discretionary_validate_transform(const litryn_discretionary_context *context,
                                        const litryn_line_discretionary_transform *transform,
                                        litryn_line_discretionary_outcome *out)
{
    if (!context || !transform || !out || context->outcome != LITRYN_LINE_DISCRETIONARY_READY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.text = context->text,
                 .input = {.utf8_length = context->policy.logical_length},
                 .transform = *transform,
                 .shy = context->policy.trigger_start,
                 .floor = context->policy.left_transform_floor,
                 .ceiling = context->ceiling,
                 .report = {.boundary = context->policy.boundary}};
    litryn_result status = validate_transform(&b);
    if (status == LITRYN_OK)
    {
        *out = b.report.outcome;
    }
    return status;
}

litryn_result litryn_discretionary_shape_leader(const litryn_discretionary_leader *q,
                                                litryn_vector *wire, litryn_u32 *units_per_em,
                                                bool *found)
{
    *found = false;
    litryn_vector_clear(wire);
    if (!q->resolve_font || !q->shape || !q->length || q->length > LITRYN_TAB_LEADER_BYTES)
    {
        return LITRYN_OK;
    }
    litryn_typesetting_display_scalar scalars[LITRYN_TAB_LEADER_BYTES];
    size_t count = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    size_t begin = 0;
    for (size_t i = 0; i < q->length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, q->utf8[i]))
        {
            scalars[count++] = (litryn_typesetting_display_scalar){
                litryn_utf8_decoded_scalar(&decoder), begin, i + 1 - begin};
            begin = i + 1;
        }
        else if (!decoder.valid)
        {
            return LITRYN_OK;
        }
    }
    if (!count || decoder.have)
    {
        return LITRYN_OK;
    }
    litryn_typesetting_font_request f = {.key = q->key,
                                         .family = q->family,
                                         .language = q->language,
                                         .utf8 = q->utf8,
                                         .logical_length = q->length,
                                         .display_scalars = scalars,
                                         .domain = LITRYN_TYPESETTING_DISPLAY,
                                         .scalar_count = count};
    litryn_typesetting_font font = {0};
    litryn_result status = q->resolve_font(q->font_user, &f, &font);
    if (status != LITRYN_OK || !font.found || font.face.value != q->face.value)
    {
        return status;
    }
    const litryn_typesetting_shape_request shaping = {.utf8 = q->utf8,
                                                      .domain = LITRYN_TYPESETTING_DISPLAY,
                                                      .logical_length = q->length,
                                                      .context_length = q->length,
                                                      .beginning = true,
                                                      .ending = true,
                                                      .key = q->key,
                                                      .family = q->family,
                                                      .language = q->language,
                                                      .face = font.face,
                                                      .font_token = font.token,
                                                      .direction = LITRYN_TYPESETTING_LTR,
                                                      .script = q->script};
    litryn_shape_output output = {.wire = *wire};
    litryn_typesetting_outcome outcome;
    status = litryn_shape_collect(&output, &shaping, scalars, count, sizeof(*scalars),
                                  offsetof(litryn_typesetting_display_scalar, byte_start),
                                  sizeof(size_t), q->shape, q->shape_user, &outcome);
    *wire = output.wire;
    if (status != LITRYN_OK || outcome != LITRYN_TYPESETTING_SHAPED || !wire->length)
    {
        return status;
    }
    const litryn_typesetting_shaper_glyph *glyphs = wire->data;
    for (size_t g = 0; g < wire->length; ++g)
    {
        if (!glyphs[g].glyph)
        {
            return LITRYN_OK; /* The face has no glyph for it. */
        }
    }
    *units_per_em = output.units_per_em;
    *found = true;
    return LITRYN_OK;
}
