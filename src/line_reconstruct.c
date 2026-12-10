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
        if (b->text.scalars[mid].logical_start < byte)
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
    if (b->text.scalars[i].logical_start != byte)
    {
        return false;
    }
    const litryn_typesetting_grapheme *g = &b->text.graphemes[b->text.scalars[i].grapheme];
    return g->logical_start == byte;
}

static size_t opportunity_lower(const builder *b, const litryn_linebreak_paragraph *p, size_t byte)
{
    size_t low = p->first_opportunity;
    size_t high = low + p->opportunity_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (b->breaks.opportunities[mid].logical_boundary < byte)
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
        const litryn_typesetting_run *r = &b->text.runs[mid];
        if (r->logical_start + r->logical_length <= byte)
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

static size_t cluster_lower(const builder *b, const litryn_typesetting_run *run, size_t byte)
{
    size_t low = run->first_cluster;
    size_t high = low + run->cluster_count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        if (b->text.clusters[mid].logical_start < byte)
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

static litryn_result validate(builder *b, size_t *left, size_t *right)
{
    const litryn_lineflow_report *h = &b->request->handoff;
    if (h->linebreak != b->request->linebreak || h->outcome != LITRYN_LINEFLOW_RESHAPE_REQUIRED ||
        h->result != NULL || h->paragraph >= b->breaks.paragraph_count)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    const litryn_linebreak_paragraph *p = &b->breaks.paragraphs[h->paragraph];
    if (h->line_start < p->logical_start || h->boundary <= h->line_start ||
        h->boundary > p->logical_start + p->logical_length || !egc_boundary(b, h->line_start) ||
        !egc_boundary(b, h->boundary))
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    size_t oi = opportunity_lower(b, p, h->boundary);
    if (oi == p->first_opportunity + p->opportunity_count ||
        b->breaks.opportunities[oi].logical_boundary != h->boundary)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    size_t first_op = opportunity_lower(b, p, h->line_start);
    for (size_t i = first_op; i < oi; ++i)
    {
        if (b->breaks.opportunities[i].logical_boundary > h->line_start &&
            b->breaks.opportunities[i].kind == LITRYN_LINEBREAK_MANDATORY)
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->line_start, 0);
        }
    }
    if (h->line_start != p->logical_start && !b->request->has_left_splice_floor)
    {
        size_t si = opportunity_lower(b, p, h->line_start);
        if (si == p->first_opportunity + p->opportunity_count ||
            b->breaks.opportunities[si].logical_boundary != h->line_start ||
            (b->breaks.opportunities[si].safety != LITRYN_LINEBREAK_SHAPE_SAFE &&
             !b->request->has_left_splice_floor))
        {
            return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->line_start, 0);
        }
    }
    size_t end_scalar = scalar_lower(b, h->boundary);
    bool shy = end_scalar != 0 && b->text.scalars[end_scalar - 1].value == 0xad;
    if (shy && h->reason == LITRYN_LINEFLOW_SOFT_HYPHEN)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_DISCRETIONARY_TEXT_REQUIRED, h->boundary, 0);
    }
    if (shy || h->reason != LITRYN_LINEFLOW_UNSAFE_SHAPING ||
        b->breaks.opportunities[oi].safety != LITRYN_LINEBREAK_REQUIRES_RESHAPE ||
        b->breaks.opportunities[oi].separator_length != 0)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    *left = run_lower(b, h->boundary - 1);
    *right = run_lower(b, h->boundary);
    if (*left >= b->text.run_count || *right >= b->text.run_count)
    {
        return refuse(b, LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY, h->boundary, 0);
    }
    const litryn_typesetting_run *l = &b->text.runs[*left];
    const litryn_typesetting_run *r = &b->text.runs[*right];
    if (l->paragraph != h->paragraph || r->paragraph != h->paragraph ||
        l->logical_start >= h->boundary || r->logical_start > h->boundary ||
        l->context_start != r->context_start || l->context_length != r->context_length ||
        h->line_start < l->context_start)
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
            if (!(l->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) ||
                ci == l->first_cluster + l->cluster_count ||
                b->text.clusters[ci].logical_start != floor ||
                (b->text.clusters[ci].flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT))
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
static litryn_result shape(builder *b, const litryn_typesetting_run *run, size_t start, size_t end,
                           bool beginning, bool ending)
{
    const char *family;
    const char *language;
    TRY(litryn_typography_get_text(b->input.typography, run->key.family, &family));
    TRY(litryn_typography_get_text(b->input.typography, run->key.language, &language));
    size_t first = scalar_lower(b, start);
    size_t last = scalar_lower(b, end);
    if (first >= last || !egc_boundary(b, start) || !egc_boundary(b, end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    void *token = NULL;
    for (size_t i = first; i < last;)
    {
        const litryn_typesetting_grapheme *g = &b->text.graphemes[b->text.scalars[i].grapheme];
        if (g->hard_break || g->first_scalar != i || g->scalar_count > last - i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_typesetting_font_request q = {.key = run->key,
                                             .family = family,
                                             .language = language,
                                             .utf8 = b->input.utf8 + g->logical_start,
                                             .logical_start = g->logical_start,
                                             .logical_length = g->logical_length,
                                             .scalars = b->text.scalars + i,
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
        if (font.face.value != run->face.value)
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
                                          .context_length = run->context_length,
                                          .beginning = beginning,
                                          .ending = ending,
                                          .key = run->key,
                                          .family = family,
                                          .language = language,
                                          .face = run->face,
                                          .font_token = token,
                                          .level = run->level,
                                          .direction = run->direction,
                                          .script = run->script};
    litryn_typesetting_outcome outcome;
    ++b->report.work.shaper_calls;
    TRY(litryn_shape_collect(&b->output, &q, b->text.scalars + first, last - first,
                             sizeof(litryn_typesetting_scalar),
                             offsetof(litryn_typesetting_scalar, logical_start), sizeof(litryn_u32),
                             b->request->shape, b->request->shape_user, &outcome));
    if (outcome != LITRYN_TYPESETTING_SHAPED)
    {
        return refuse(b,
                      outcome == LITRYN_TYPESETTING_SHAPER_REJECTED
                          ? LITRYN_LINE_RECONSTRUCT_SHAPER_REJECTED
                          : LITRYN_LINE_RECONSTRUCT_INVALID_SHAPER_OUTPUT,
                      start, end - start);
    }
    if (b->output.units_per_em != run->units_per_em)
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

/* Trim only a proved whole-cluster logical prefix of the validated probe. RTL
 * prefix glyphs are at the end of the backend array, not reversed or sorted. */
static litryn_result publish(builder *b, size_t run_index, size_t start, size_t end,
                             litryn_line_reconstruct_side side)
{
    const litryn_typesetting_run *old = &b->text.runs[run_index];
    const litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    size_t first = 0;
    size_t count = b->output.wire.length;
    if (old->direction == LITRYN_TYPESETTING_RTL)
    {
        while (first < count && wire[first].cluster_start >= end - start)
        {
            ++first;
        }
        count -= first;
    }
    else
    {
        count = 0;
        while (count < b->output.wire.length && wire[count].cluster_start < end - start)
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
    TRY(litryn_layout_from_length(old->key.size, &size));
    TRY(litryn_layout_scale_advance(advance, size, b->output.units_per_em, &width));
    if (width == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_typesetting_run run = {
        .logical_start = start, .logical_length = end - start, .direction = old->direction};
    TRY(litryn_shape_publish(count == 0 ? NULL : wire + first, count, b->result->patches.length,
                             &run, &b->result->glyphs, &b->result->clusters));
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

static litryn_result left_side(builder *b, size_t run_index)
{
    const litryn_typesetting_run *run = &b->text.runs[run_index];
    size_t boundary = b->report.boundary;
    size_t floor =
        b->report.line_start > run->logical_start ? b->report.line_start : run->logical_start;
    size_t true_floor = floor;
    if (b->request->has_left_splice_floor && b->request->left_splice_floor > floor)
    {
        floor = b->request->left_splice_floor;
    }
    bool concat = (run->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0;
    size_t cursor = cluster_lower(b, run, boundary);
    size_t minimum = 1;
    for (;;)
    {
        size_t start = floor;
        while (concat && cursor > run->first_cluster)
        {
            const litryn_typesetting_cluster *c = &b->text.clusters[--cursor];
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
        TRY(shape(b, run, start, boundary,
                  start == b->report.line_start || start == run->context_start, true));
        if (start == true_floor || certified(b, 0))
        {
            return publish(b, run_index, start, boundary, LITRYN_LINE_RECONSTRUCT_LEFT);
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

static litryn_result right_side(builder *b, size_t run_index)
{
    const litryn_typesetting_run *run = &b->text.runs[run_index];
    size_t boundary = b->report.boundary;
    size_t ceiling = run->logical_start + run->logical_length;
    bool concat = (run->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0;
    size_t cursor = cluster_lower(b, run, boundary);
    size_t last = run->first_cluster + run->cluster_count;
    size_t minimum = 1;
    for (;;)
    {
        size_t end = ceiling;
        size_t probe = ceiling;
        while (concat && cursor < last)
        {
            const litryn_typesetting_cluster *c = &b->text.clusters[cursor++];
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
                const litryn_typesetting_grapheme *g =
                    &b->text.graphemes[b->text.scalars[scalar].grapheme];
                probe = g->logical_start + g->logical_length;
                break;
            }
        }
        TRY(shape(b, run, boundary, probe, true,
                  probe == run->context_start + run->context_length));
        if (end == ceiling || certified(b, end - boundary))
        {
            return publish(b, run_index, boundary, end, LITRYN_LINE_RECONSTRUCT_RIGHT);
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
    litryn_vector *v[] = {&b->result->patches, &b->result->glyphs, &b->result->clusters,
                          &b->output.wire};
    const size_t sizes[] = {sizeof(litryn_line_reconstruct_patch), sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_typesetting_cluster),
                            sizeof(litryn_typesetting_shaper_glyph)};
    const size_t alignments[] = {
        _Alignof(litryn_line_reconstruct_patch), _Alignof(litryn_typesetting_glyph),
        _Alignof(litryn_typesetting_cluster), _Alignof(litryn_typesetting_shaper_glyph)};
    for (size_t i = 0; i < 4 && status == LITRYN_OK; ++i)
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
    const litryn_typesetting_run *run = &b->text.runs[left];
    *out = p[0].original_run == left && p[1].original_run == right &&
           p[0].logical_start > run->logical_start && p[0].logical_start > r->line_start &&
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
