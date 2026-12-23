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

/* One allocation of `size` bytes: this record, then its arrays. */
struct litryn_line_discretionary_result
{
    litryn_allocator allocator;
    size_t size;
    const litryn_linebreak_result *input;
    size_t paragraph, line_start, boundary;
    litryn_line_discretionary_patch patches[2];
    const unsigned char *bytes;
    const litryn_line_discretionary_mapping *mappings;
    const litryn_line_discretionary_run *runs;
    const litryn_typesetting_glyph *glyphs;
    const litryn_line_discretionary_cluster *clusters;
    size_t byte_count, mapping_count, run_count, glyph_count, cluster_count;
};

/* The result as a build stages it, in the scratch's vectors. */
typedef struct staged
{
    litryn_line_discretionary_patch patches[2];
    litryn_vector bytes, mappings, runs, glyphs, clusters;
} staged;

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
    staged *result;
    litryn_line_discretionary_report report;
    litryn_line_discretionary_transform transform;
    size_t left, right, shy, floor, true_floor, ceiling;
    bool automatic;
    size_t word_start, word_length;
    bool ceiling_edge;
    litryn_vector generated, bytes, scalars, egcs;
    litryn_shape_output output;
    /* The first run shaped in one buffer with the left side's (litryn_typesetting_run.joins_next):
     * the left side reads back across its margin notes to it (side). */
    size_t chain;
    /* The display bytes of the margin notes a probe reads across, each as U+2060, ascending; and
     * how many display bytes a left side's probe sets before its own run, read back across a note
     * and dropped once they equal the original shaping (prefix_equal), from logical byte `from`. */
    litryn_vector notes;
    size_t skip, from;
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
        if (litryn_typesetting_scalar_at(&b->text, m).logical_start < byte)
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
    return litryn_typesetting_scalar_at(&b->text, i).logical_start == byte &&
           litryn_typesetting_grapheme_at(&b->text,
                                          litryn_typesetting_scalar_at(&b->text, i).grapheme)
                   .logical_start == byte;
}

static size_t run_lower(const builder *b, size_t byte)
{
    size_t lo = 0;
    size_t hi = b->text.run_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(&b->text, m);
        if (run.logical_start + run.record->logical_length <= byte)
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

/* Opportunity `i` of the analysis, one of paragraph `p`'s. */
static litryn_linebreak_opportunity opportunity(const litryn_linebreak_paragraph *p, size_t i)
{
    return litryn_linebreak_paragraph_opportunity(p, i - p->first_opportunity);
}

static size_t opportunity_lower(const litryn_linebreak_paragraph *p, size_t byte)
{
    size_t lo = p->first_opportunity;
    size_t hi = lo + p->opportunity_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (opportunity(p, m).logical_boundary < byte)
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

static size_t cluster_lower(const builder *b, const litryn_typesetting_run_view *r, size_t byte)
{
    size_t lo = r->first_cluster;
    size_t hi = lo + r->record->cluster_count;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (litryn_typesetting_cluster_at(&b->text, m).logical_start < byte)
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

/* Whether display byte `at` is a margin note a probe reads across. */
static bool note_at(const builder *b, size_t at)
{
    const size_t *notes = b->notes.data;
    for (size_t i = 0; i < b->notes.length; ++i)
    {
        if (notes[i] == at)
        {
            return true;
        }
    }
    return false;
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
    const litryn_linebreak_paragraph p_value =
        litryn_linebreak_paragraph_at(&b->breaks, h->paragraph);
    const litryn_linebreak_paragraph *p = &p_value;
    if (h->line_start < p->logical_start || h->boundary <= h->line_start ||
        h->boundary > p->logical_start + p->logical_length || !egc_boundary(b, h->line_start) ||
        !egc_boundary(b, h->boundary))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    size_t oi = opportunity_lower(p, h->boundary);
    size_t end = p->first_opportunity + p->opportunity_count;
    if (!b->automatic && (oi == end || opportunity(p, oi).logical_boundary != h->boundary))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    size_t si = scalar_lower(b, h->boundary);
    if (si == 0 ||
        (!b->automatic && litryn_typesetting_scalar_at(&b->text, si - 1).value != 0xad) ||
        litryn_typesetting_scalar_at(&b->text, si - 1).logical_start < p->logical_start)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    b->shy =
        b->automatic ? h->boundary : litryn_typesetting_scalar_at(&b->text, si - 1).logical_start;
    if (b->automatic &&
        (b->word_start < p->logical_start || b->word_start >= h->boundary ||
         b->word_length > p->logical_start + p->logical_length - b->word_start ||
         b->word_length <= h->boundary - b->word_start || !egc_boundary(b, b->word_start) ||
         !egc_boundary(b, b->word_start + b->word_length)))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    size_t start = opportunity_lower(p, h->line_start);
    if (h->line_start != p->logical_start && !b->request->has_left_splice_floor &&
        (start == end || opportunity(p, start).logical_boundary != h->line_start ||
         (opportunity(p, start).safety != LITRYN_LINEBREAK_SHAPE_SAFE &&
          !b->request->has_left_splice_floor)))
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    /* No mandatory break after the line's start and before the boundary: the last one before
     * the boundary, if any, is the latest, and boundaries rise. */
    const size_t through = oi > p->first_opportunity ? opportunity(p, oi - 1).mandatory_through : 0;
    if (through && p->first_opportunity + through - 1 >= start &&
        opportunity(p, p->first_opportunity + through - 1).logical_boundary > h->line_start)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    b->left = run_lower(b, litryn_typesetting_scalar_at(&b->text, si - 1).logical_start);
    if (b->left >= b->text.run_count)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    const litryn_typesetting_run_view l_at = litryn_typesetting_run_at(&b->text, b->left);
    const litryn_typesetting_run_view *l = &l_at;
    if (l->paragraph != h->paragraph || l->logical_start > b->shy ||
        h->line_start < l->context_start)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY);
    }
    /* A run a margin note joins starts no shaping: the left side reads back across the note into
     * the text before it, within the line (notes join left-to-right text alone). */
    b->chain = b->left;
    while (b->chain && l->record->direction != LITRYN_TYPESETTING_RTL)
    {
        const litryn_typesetting_run_view previous =
            litryn_typesetting_run_at(&b->text, b->chain - 1);
        if (!previous.record->joins_next || previous.context_start != l->context_start ||
            previous.logical_start + previous.record->logical_length <= h->line_start)
        {
            break;
        }
        --b->chain;
    }
    const size_t chain_start = litryn_typesetting_run_at(&b->text, b->chain).logical_start;
    b->floor = h->line_start > chain_start ? h->line_start : chain_start;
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
            const litryn_typesetting_run_view fl_at =
                litryn_typesetting_run_at(&b->text, run_lower(b, floor));
            const litryn_typesetting_run_view *fl = &fl_at;
            size_t ci = cluster_lower(b, fl, floor);
            if (!(fl->record->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) ||
                (fl->record->object && fl != l) ||
                ci == fl->first_cluster + fl->record->cluster_count ||
                litryn_typesetting_cluster_at(&b->text, ci).logical_start != floor ||
                (litryn_typesetting_cluster_at(&b->text, ci).flags &
                 LITRYN_TYPESETTING_UNSAFE_TO_CONCAT))
            {
                return refuse(b, LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED);
            }
            b->floor = floor;
        }
    }
    b->right = run_lower(b, h->boundary);
    const litryn_typesetting_run_view r_at = b->right == b->text.run_count
                                                 ? (litryn_typesetting_run_view){0}
                                                 : litryn_typesetting_run_at(&b->text, b->right);
    if (!r_at.record || r_at.paragraph != h->paragraph || r_at.logical_start > h->boundary ||
        r_at.context_start != l->context_start ||
        r_at.record->context_length != l->record->context_length)
    {
        b->right = SIZE_MAX;
    }
    b->ceiling = h->boundary;
    b->ceiling_edge = true;
    if (b->right != SIZE_MAX)
    {
        const litryn_typesetting_run_view *r = &r_at;
        b->ceiling = r->logical_start + r->record->logical_length;
        b->ceiling_edge = b->ceiling == r->context_start + r->record->context_length;
        /* The first separator after the boundary, if it starts before the ceiling (separator
         * starts never fall from one opportunity to the next). */
        const size_t from = oi + (b->automatic ? 0U : 1U);
        const size_t separator =
            from < end ? p->first_opportunity + opportunity(p, from).separator_from : end;
        if (separator < end && opportunity(p, separator).separator_start < b->ceiling)
        {
            b->ceiling = opportunity(p, separator).separator_start;
            b->ceiling_edge = true;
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
    const litryn_typesetting_run_view l_at = litryn_typesetting_run_at(&b->text, b->left);
    const litryn_typesetting_run_view right = b->right == SIZE_MAX
                                                  ? (litryn_typesetting_run_view){0}
                                                  : litryn_typesetting_run_at(&b->text, b->right);
    litryn_line_discretionary_policy_request q = {
        .paragraph = b->report.paragraph,
        .line_start = b->report.line_start,
        .boundary = b->report.boundary,
        .trigger_start = b->shy,
        .trigger = b->automatic ? LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION
                                : LITRYN_LINE_DISCRETIONARY_SOFT_HYPHEN,
        .trigger_length = b->report.boundary - b->shy,
        .left_transform_floor = b->floor,
        .text = &b->text,
        .logical_length = b->input.utf8_length,
        .left_run = l_at,
        .right_run = right};
    TRY(litryn_typography_get_text(b->input.typography, l_at.record->key.language,
                                   &q.left_language));
    if (right.record)
    {
        TRY(litryn_typography_get_text(b->input.typography, right.record->key.language,
                                       &q.right_language));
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
 * cluster order are independent. Scratch probe bytes never reach the result. A left side's glyphs
 * before its own run (b->skip, read back across a margin note: prefix_equal) are dropped. */
static litryn_result publish_run(builder *b, bool side, const litryn_typesetting_run_view *old,
                                 const litryn_typesetting_shape_request *shaped, size_t keep,
                                 litryn_layout_unit *advance)
{
    litryn_typesetting_shape_request own = *shaped;
    const litryn_typesetting_shape_request *q = &own;
    const size_t skip = side == 0 ? b->skip : 0;
    if (skip > own.logical_start)
    {
        const size_t lead = skip - own.logical_start;
        if (lead >= own.logical_length)
        {
            return LITRYN_OK;
        }
        if (own.direction == LITRYN_TYPESETTING_RTL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Notes join left-to-right text alone. */
        }
        litryn_typesetting_shaper_glyph *all = b->output.wire.data;
        size_t first = 0;
        while (first < b->output.wire.length && all[first].cluster_start < lead)
        {
            ++first;
        }
        for (size_t i = first; i < b->output.wire.length; ++i)
        {
            all[i - first] = all[i];
            all[i - first].cluster_start -= lead;
        }
        b->output.wire.length -= first;
        own.logical_start += lead;
        own.logical_length -= lead;
    }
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
                                         .display_start = base + q->logical_start - skip,
                                         .display_length = length,
                                         .key = old->record->key,
                                         .face = q->face,
                                         .level = old->record->level,
                                         .direction = old->record->direction,
                                         .script = old->record->script,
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
        /* As typesetting flags it: a cluster ending inside a grapheme cluster. */
        if (!display_boundary(b, q->logical_start + c.byte_start + c.byte_length))
        {
            record.flags |= LITRYN_TYPESETTING_CLUSTER_JOINED;
        }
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
    TRY(litryn_layout_from_length(old->record->key.size, &size));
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

/* Whether a left side's probe set its glyphs before its own run (b->skip display bytes, read back
 * across a margin note) as typesetting set them there: glyph for glyph, cluster for cluster, a
 * note's glyph alone, its metrics being the note's. The display bytes there are the original's,
 * byte for byte, but for each note's U+2060. */
static bool prefix_equal(const builder *b, const litryn_typesetting_shape_request *q)
{
    const size_t end = q->logical_start + q->logical_length < b->skip
                           ? q->logical_start + q->logical_length
                           : b->skip;
    const litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    size_t w = 0;
    const size_t from = b->from + q->logical_start;
    const litryn_typesetting_run_view run_at =
        litryn_typesetting_run_at(&b->text, run_lower(b, from));
    const litryn_typesetting_run_view *run = &run_at;
    for (size_t c = cluster_lower(b, run, from);
         c < b->text.cluster_count &&
         litryn_typesetting_cluster_at(&b->text, c).logical_start < b->from + end;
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
    return w == b->output.wire.length || wire[w].cluster_start >= end - q->logical_start;
}

static litryn_result finish_run(builder *b, bool side, const litryn_typesetting_run_view *old,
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
    if (q->face.value == old->record->face.value &&
        b->output.units_per_em != old->record->units_per_em)
    {
        return refuse(b, LITRYN_LINE_DISCRETIONARY_INVALID_SHAPER_OUTPUT);
    }
    if (interior && q->face.value == old->record->face.value)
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
    if (side == 0 && q->logical_start < b->skip && !prefix_equal(b, q))
    {
        /* What it set before its own run is not what typesetting set there: a probe from
         * further back may be, one from its chain's or line's start is not. */
        if (interior)
        {
            *safe = false;
            return LITRYN_OK;
        }
        return refuse(b, LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED);
    }
    return publish_run(b, side, old, q, keep, advance);
}

/* The bytes [at, at + length) of the text, of one paragraph. */
static litryn_typesetting_text_slice text_of(const builder *b, size_t at, size_t length)
{
    litryn_text_cursor c = {0};
    const unsigned char *bytes = litryn_text_bytes_at(&b->input, &c, at, length);
    return (litryn_typesetting_text_slice){bytes, bytes ? length : 0};
}

static litryn_result shape_side(builder *b, bool side, const litryn_typesetting_run_view *old,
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
        pre[pn++] = text_of(b, old->context_start, start - old->context_start);
        post[sn++] = (litryn_typesetting_text_slice){t->right.utf8, t->right.length};
        size_t re = t->right.logical_start + t->right.logical_length;
        post[sn++] = text_of(b, re, old->context_start + old->record->context_length - re);
    }
    else
    {
        pre[pn++] = text_of(b, old->context_start, t->left.logical_start - old->context_start);
        pre[pn++] = (litryn_typesetting_text_slice){t->left.utf8, t->left.length};
        post[sn++] = text_of(b, probe, old->context_start + old->record->context_length - probe);
    }
    const char *family;
    const char *language;
    TRY(litryn_typography_get_text(b->input.typography, old->record->key.family, &family));
    TRY(litryn_typography_get_text(b->input.typography, old->record->key.language, &language));
    const unsigned char *features;
    TRY(litryn_typesetting_key_features(b->input.typography, &old->record->key, &features));
    const display_egc *egcs = b->egcs.data;
    const litryn_typesetting_display_scalar *scalars = b->scalars.data;
    size_t first = 0;
    size_t count = 0;
    litryn_typesetting_shape_request q = {0};
    for (size_t i = 0; i < b->egcs.length; ++i)
    {
        const display_egc *g = &egcs[i];
        /* The margin note read across, in its text's font for a space, as typesetting has it. */
        const bool note = note_at(b, g->start);
        const litryn_typesetting_display_scalar blank = {.value = ' ', .byte_length = 1};
        litryn_typesetting_font_request f = {
            .key = old->record->key,
            .family = family,
            .language = language,
            .utf8 =
                note ? (const unsigned char *)" " : (const unsigned char *)b->bytes.data + g->start,
            .logical_start = g->start,
            .logical_length = note ? 1 : g->length,
            .display_scalars = note ? &blank : scalars + g->first_scalar,
            .domain = LITRYN_TYPESETTING_DISPLAY,
            .scalar_count = note ? 1 : g->scalar_count};
        litryn_typesetting_font font = {0};
        ++b->report.work.resolver_calls;
        TRY(b->request->resolve_font(b->request->font_user, &f, &font));
        if (!font.found)
        {
            return refuse(b, LITRYN_LINE_DISCRETIONARY_FONT_UNAVAILABLE);
        }
        if (g->original && font.face.value != old->record->face.value)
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
                .key = old->record->key,
                .family = family,
                .language = language,
                .features = features,
                .face = font.face,
                .font_token = font.token,
                .level = old->record->level,
                .direction = old->record->direction,
                .script = old->record->script,
                .beginning = g->start == 0 && (side == 1 || start == b->report.line_start ||
                                               start == old->context_start)};
        }
        count += g->scalar_count;
        q.logical_length = g->start + g->length - q.logical_start;
        q.ending = g->start + g->length == b->bytes.length &&
                   (side == 0 || probe == old->context_start + old->record->context_length ||
                    (probe == b->ceiling && b->ceiling_edge));
    }
    return finish_run(b, side, old, &q, first, count, keep, interior, safe, advance);
}

static litryn_result attempt(builder *b, bool side, size_t run_index, size_t start, size_t end,
                             size_t probe, bool interior, bool *safe)
{
    const litryn_typesetting_run_view old_at = litryn_typesetting_run_at(&b->text, run_index);
    const litryn_typesetting_run_view *old = &old_at;
    const litryn_line_discretionary_replacement *t =
        side == 0 ? &b->transform.left : &b->transform.right;
    size_t consumed_end = t->logical_start + t->logical_length;
    size_t original = side == 0 ? t->logical_start - start : probe - consumed_end;
    if (original > SIZE_MAX - t->length ||
        b->result->bytes.length > SIZE_MAX - original - t->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    static const unsigned char joiner[3] = {0xE2, 0x81, 0xA0};
    litryn_vector_clear(&b->bytes);
    litryn_vector_clear(&b->notes);
    b->skip = 0;
    b->from = start;
    if (side == 0)
    {
        TRY(litryn_vector_append(&b->bytes, text_of(b, start, original).bytes, original));
        /* Read back across the margin notes before its run, as typesetting shaped them. */
        for (size_t j = run_lower(b, start); start < old->logical_start && j < run_index; ++j)
        {
            const litryn_typesetting_run_view n_at = litryn_typesetting_run_at(&b->text, j);
            const litryn_typesetting_run_view *n = &n_at;
            if (n->record->object)
            {
                const size_t at = n->logical_start - start;
                if (n->record->logical_length != sizeof(joiner) || at + sizeof(joiner) > original)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                memcpy((unsigned char *)b->bytes.data + at, joiner, sizeof(joiner));
                TRY(litryn_vector_append(&b->notes, &at, 1));
            }
        }
        b->skip = start < old->logical_start ? old->logical_start - start : 0;
    }
    TRY(litryn_vector_append(&b->bytes, t->utf8, t->length));
    if (side == 1)
    {
        TRY(litryn_vector_append(&b->bytes, text_of(b, consumed_end, original).bytes, original));
        const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(&b->text, run_index);
        const litryn_typesetting_run_view *run = &run_at;
        const size_t own = run->logical_start + run->record->logical_length;
        if (probe > own && run->record->joins_next && own >= consumed_end)
        {
            /* Read across the margin note its run joins, as typesetting shaped it. */
            const size_t at = t->length + (own - consumed_end);
            if (litryn_typesetting_run_at(&b->text, run_index + 1).record->logical_length !=
                    sizeof(joiner) ||
                at + sizeof(joiner) > b->bytes.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            memcpy((unsigned char *)b->bytes.data + at, joiner, sizeof(joiner));
            TRY(litryn_vector_append(&b->notes, &at, 1));
        }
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
                                           .logical_start = start + b->skip,
                                           .logical_length = end - start - b->skip,
                                           .display_start = base,
                                           .display_length = keep - b->skip,
                                           .first_mapping = b->result->mappings.length,
                                           .first_run = b->result->runs.length,
                                           .first_cluster = b->result->clusters.length};
    size_t old_glyphs = b->result->glyphs.length;
    if (side == 0)
    {
        TRY(mapping(b, side, base, original - b->skip, LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                    start + b->skip, original - b->skip));
    }
    TRY(mapping(b, side, base + (side == 0 ? original - b->skip : 0), t->length,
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
    TRY(litryn_vector_append(&b->result->bytes, (const unsigned char *)b->bytes.data + b->skip,
                             keep - b->skip));
    p->run_count = b->result->runs.length - p->first_run;
    p->cluster_count = b->result->clusters.length - p->first_cluster;
    p->mapping_count = b->result->mappings.length - p->first_mapping;
    p->prefix_splice_safe = p->suffix_splice_safe = true;
    return LITRYN_OK;
}

static litryn_result side(builder *b, bool which)
{
    size_t ri = which == 0 ? b->left : (b->right == SIZE_MAX ? b->left : b->right);
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, ri);
    const litryn_typesetting_run_view *r = &r_at;
    const litryn_line_discretionary_replacement *t =
        which == 0 ? &b->transform.left : &b->transform.right;
    size_t edge = which == 0 ? t->logical_start : t->logical_start + t->logical_length;
    size_t cursor = cluster_lower(b, r, edge);
    size_t minimum = 1;
    bool concat = (r->record->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0;
    for (;;)
    {
        size_t start = which == 0 ? b->floor : b->report.boundary;
        size_t end = which == 0 ? b->report.boundary : b->ceiling;
        size_t probe = end;
        if (which == 0)
        {
            /* Back through its chain's runs, whose clusters are consecutive; a margin note there
             * starts no probe. */
            while (concat && cursor > litryn_typesetting_run_at(&b->text, b->chain).first_cluster)
            {
                const litryn_typesetting_cluster c_value =
                    litryn_typesetting_cluster_at(&b->text, --cursor);
                const litryn_typesetting_cluster *c = &c_value;
                ++b->report.work.clusters_walked;
                if (c->logical_start <= b->floor)
                {
                    break;
                }
                if (edge - c->logical_start >= minimum &&
                    !(c->flags &
                      (LITRYN_TYPESETTING_UNSAFE_TO_CONCAT | LITRYN_TYPESETTING_CLUSTER_OBJECT)) &&
                    egc_boundary(b, c->logical_start))
                {
                    start = c->logical_start;
                    break;
                }
            }
        }
        else
        {
            while (concat && cursor < r->first_cluster + r->record->cluster_count)
            {
                const litryn_typesetting_cluster c_value =
                    litryn_typesetting_cluster_at(&b->text, cursor++);
                const litryn_typesetting_cluster *c = &c_value;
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
                    const litryn_typesetting_grapheme g_value = litryn_typesetting_grapheme_at(
                        &b->text, litryn_typesetting_scalar_at(&b->text, si).grapheme);
                    const litryn_typesetting_grapheme *g = &g_value;
                    probe = g->logical_start + g->logical_length;
                    if (probe > b->ceiling)
                    {
                        end = probe = b->ceiling;
                    }
                    break;
                }
            }
            if (end == r->logical_start + r->record->logical_length && r->record->joins_next)
            {
                /* Its run ends at a margin note it joins (litryn_typesetting_run.joins_next): the
                 * probe reads across the note to the grapheme after it, so a pair across the
                 * note applies as typesetting shaped it; what it sets past the run is dropped. */
                const litryn_typesetting_run_view n_at =
                    litryn_typesetting_run_at(&b->text, ri + 1);
                const litryn_typesetting_run_view *n = &n_at;
                const size_t si = scalar_lower(b, n->logical_start + n->record->logical_length);
                if (si < b->text.scalar_count)
                {
                    const litryn_typesetting_grapheme g_value = litryn_typesetting_grapheme_at(
                        &b->text, litryn_typesetting_scalar_at(&b->text, si).grapheme);
                    const litryn_typesetting_grapheme *g = &g_value;
                    probe = g->logical_start + g->logical_length;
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

/* The staged result copied into one allocation: its record, then each array at its alignment. */
static litryn_result publish(litryn_allocator allocator, builder *b, const staged *in)
{
    const litryn_vector *arrays[] = {&in->bytes, &in->mappings, &in->runs, &in->glyphs,
                                     &in->clusters};
    size_t offsets[5];
    size_t size = sizeof(litryn_line_discretionary_result);
    for (size_t i = 0; i < 5; ++i)
    {
        const litryn_vector *v = arrays[i];
        size = (size + v->alignment - 1) / v->alignment * v->alignment;
        if (v->length > (SIZE_MAX - size) / v->element_size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        offsets[i] = size;
        size += v->length * v->element_size;
    }
    unsigned char *block = NULL;
    TRY(litryn_allocate(allocator, size, _Alignof(max_align_t), (void **)&block));
    for (size_t i = 0; i < 5; ++i)
    {
        if (arrays[i]->length)
        {
            memcpy(block + offsets[i], arrays[i]->data,
                   arrays[i]->length * arrays[i]->element_size);
        }
    }
    litryn_line_discretionary_result *r = (litryn_line_discretionary_result *)(void *)block;
    *r = (litryn_line_discretionary_result){
        .allocator = allocator,
        .size = size,
        .input = b->request->linebreak,
        .paragraph = b->report.paragraph,
        .line_start = b->report.line_start,
        .boundary = b->report.boundary,
        .patches = {in->patches[0], in->patches[1]},
        .bytes = in->bytes.length ? block + offsets[0] : NULL,
        .mappings = in->mappings.length
                        ? (const litryn_line_discretionary_mapping *)(void *)(block + offsets[1])
                        : NULL,
        .runs = in->runs.length
                    ? (const litryn_line_discretionary_run *)(void *)(block + offsets[2])
                    : NULL,
        .glyphs = in->glyphs.length ? (const litryn_typesetting_glyph *)(void *)(block + offsets[3])
                                    : NULL,
        .clusters = in->clusters.length
                        ? (const litryn_line_discretionary_cluster *)(void *)(block + offsets[4])
                        : NULL,
        .byte_count = in->bytes.length,
        .mapping_count = in->mappings.length,
        .run_count = in->runs.length,
        .glyph_count = in->glyphs.length,
        .cluster_count = in->clusters.length};
    b->report.result = r;
    b->report.work.runs = r->run_count;
    b->report.work.glyphs = r->glyph_count;
    b->report.work.clusters = r->cluster_count;
    b->report.work.mappings = r->mapping_count;
    return LITRYN_OK;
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
    litryn_line_discretionary_scratch own = {0};
    litryn_line_discretionary_scratch *scratch = request->scratch;
    if (!scratch)
    {
        TRY(litryn_line_discretionary_scratch_init(&own, allocator));
        scratch = &own;
    }
    /* The scratch's storage, taken for this build and given back after it. */
    staged result = {.bytes = scratch->display,
                     .mappings = scratch->mappings,
                     .runs = scratch->runs,
                     .glyphs = scratch->glyphs,
                     .clusters = scratch->clusters};
    b->result = &result;
    b->generated = scratch->generated;
    b->bytes = scratch->bytes;
    b->scalars = scratch->scalars;
    b->egcs = scratch->egcs;
    b->output.wire = scratch->wire;
    b->notes = scratch->notes;
    litryn_vector *vectors[] = {&result.bytes,    &result.mappings, &result.runs, &result.glyphs,
                                &result.clusters, &b->generated,    &b->bytes,    &b->scalars,
                                &b->egcs,         &b->output.wire,  &b->notes};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i)
    {
        litryn_vector_clear(vectors[i]);
    }
    status = policy(b, supplied);
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_DISCRETIONARY_READY)
    {
        status = side(b, 0);
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_DISCRETIONARY_READY)
    {
        status = side(b, 1);
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_DISCRETIONARY_READY)
    {
        status = publish(allocator, b, &result);
    }
    scratch->display = result.bytes;
    scratch->mappings = result.mappings;
    scratch->runs = result.runs;
    scratch->glyphs = result.glyphs;
    scratch->clusters = result.clusters;
    scratch->generated = b->generated;
    scratch->bytes = b->bytes;
    scratch->scalars = b->scalars;
    scratch->egcs = b->egcs;
    scratch->wire = b->output.wire;
    scratch->notes = b->notes;
    litryn_line_discretionary_scratch_destroy(&own);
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
    litryn_deallocate(r->allocator, r, r->size, _Alignof(max_align_t));
}

litryn_result litryn_line_discretionary_scratch_init(litryn_line_discretionary_scratch *s,
                                                     litryn_allocator allocator)
{
    if (s == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *s = (litryn_line_discretionary_scratch){0};
    litryn_vector *vectors[] = {&s->display,  &s->mappings,  &s->runs,  &s->glyphs,
                                &s->clusters, &s->generated, &s->bytes, &s->scalars,
                                &s->egcs,     &s->wire,      &s->notes};
    const size_t sizes[] = {1,
                            sizeof(litryn_line_discretionary_mapping),
                            sizeof(litryn_line_discretionary_run),
                            sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_line_discretionary_cluster),
                            1,
                            1,
                            sizeof(litryn_typesetting_display_scalar),
                            sizeof(display_egc),
                            sizeof(litryn_typesetting_shaper_glyph),
                            sizeof(size_t)};
    const size_t alignments[] = {1,
                                 _Alignof(litryn_line_discretionary_mapping),
                                 _Alignof(litryn_line_discretionary_run),
                                 _Alignof(litryn_typesetting_glyph),
                                 _Alignof(litryn_line_discretionary_cluster),
                                 1,
                                 1,
                                 _Alignof(litryn_typesetting_display_scalar),
                                 _Alignof(display_egc),
                                 _Alignof(litryn_typesetting_shaper_glyph),
                                 _Alignof(size_t)};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i)
    {
        const litryn_result status =
            litryn_vector_init(vectors[i], allocator, sizes[i], alignments[i]);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

void litryn_line_discretionary_scratch_destroy(litryn_line_discretionary_scratch *s)
{
    if (s == NULL)
    {
        return;
    }
    litryn_vector *vectors[] = {&s->display,  &s->mappings,  &s->runs,  &s->glyphs,
                                &s->clusters, &s->generated, &s->bytes, &s->scalars,
                                &s->egcs,     &s->wire,      &s->notes};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i)
    {
        litryn_vector_destroy(vectors[i]);
    }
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
                                            .display_utf8 = r->bytes,
                                            .display_length = r->byte_count,
                                            .patches = r->patches,
                                            .patch_count = 2,
                                            .mappings = r->mappings,
                                            .mapping_count = r->mapping_count,
                                            .runs = r->runs,
                                            .run_count = r->run_count,
                                            .glyphs = r->glyphs,
                                            .glyph_count = r->glyph_count,
                                            .clusters = r->clusters,
                                            .cluster_count = r->cluster_count};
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

/* The leader's scalars shaped in its run's face (litryn_discretionary_shape_leader). */
static litryn_result shape_leader(const litryn_discretionary_leader *q,
                                  const litryn_typesetting_display_scalar *scalars, size_t count,
                                  litryn_vector *wire, litryn_u32 *units_per_em, bool *found)
{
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
                                                      .features = q->features,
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

litryn_result litryn_discretionary_shape_leader(const litryn_discretionary_leader *q,
                                                litryn_vector *wire, litryn_u32 *units_per_em,
                                                bool *found)
{
    *found = false;
    litryn_vector_clear(wire);
    if (!q->resolve_font || !q->shape || !q->length)
    {
        return LITRYN_OK;
    }
    /* Its scalars, at most one a byte, however long it is. */
    litryn_vector held;
    litryn_result status =
        litryn_vector_init(&held, wire->allocator, sizeof(litryn_typesetting_display_scalar),
                           _Alignof(litryn_typesetting_display_scalar));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&held, q->length);
    }
    litryn_typesetting_display_scalar *scalars = held.data;
    size_t count = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    size_t begin = 0;
    for (size_t i = 0; status == LITRYN_OK && decoder.valid && i < q->length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, q->utf8[i]))
        {
            scalars[count++] = (litryn_typesetting_display_scalar){
                litryn_utf8_decoded_scalar(&decoder), begin, i + 1 - begin};
            begin = i + 1;
        }
    }
    if (status == LITRYN_OK && decoder.valid && count && !decoder.have)
    {
        status = shape_leader(q, scalars, count, wire, units_per_em, found);
    }
    litryn_vector_destroy(&held);
    return status;
}
