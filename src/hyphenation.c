#include "hyphenation.h"
#include "litryn/vector.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

struct litryn_hyphenation_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *linebreak;
    litryn_vector spans, candidates;
    /* Per paragraph, what keeping it later needs; and the shaping's generation. */
    litryn_vector marks;
    litryn_u64 generation;
};

typedef struct paragraph_mark
{
    size_t first_span, span_count, first_candidate, candidate_count;
    size_t logical_start, first_scalar, first_grapheme;
    litryn_u64 key;
} paragraph_mark;

typedef struct builder
{
    const litryn_hyphenation_request *request;
    litryn_hyphenation_result *result;
    litryn_hyphenation_report report;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    litryn_hyphenation_span span;
    const char *language;
    size_t base, base_end, emissions;
    bool previous;
    size_t word_start, word_length, boundary;
    litryn_result emit_status;
} builder;

static void invalid(builder *b, size_t start, size_t length, size_t boundary)
{
    if (b->report.outcome != LITRYN_HYPHENATION_READY)
    {
        return;
    }
    b->report.outcome = LITRYN_HYPHENATION_INVALID_PROVIDER_OUTPUT;
    b->report.paragraph = b->span.paragraph;
    b->report.span = b->result->spans.length;
    b->report.word_start = start;
    b->report.word_length = length;
    b->report.logical_boundary = boundary;
    ++b->report.work.validation_failures;
}

static bool egc_boundary(builder *b, size_t byte)
{
    if (byte == b->span.logical_start + b->span.logical_length)
    {
        return true;
    }
    size_t lo = b->span.first_grapheme;
    size_t hi = lo + b->span.grapheme_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        ++b->report.work.egc_lookup_steps;
        size_t start = litryn_typesetting_grapheme_at(&b->text, mid).logical_start;
        if (start == byte)
        {
            return true;
        }
        if (start < byte)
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

/* The context of the text of the grapheme at `index`. */
static size_t grapheme_context(builder *b, size_t index)
{
    const litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(&b->text, index);
    return litryn_text_item_get(&b->items,
                                litryn_typesetting_scalar_at(&b->text, g.first_scalar).item)
        .context;
}

/* Whether the graphemes either side of `boundary` (inside this span) are inside one \\nobreak
 * body, whose edges are free (LANGUAGE "its edges stay as they are"). */
static bool nobreak_inside(builder *b, size_t boundary)
{
    size_t lo = b->span.first_grapheme;
    const size_t end = lo + b->span.grapheme_count;
    size_t hi = end;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        ++b->report.work.egc_lookup_steps;
        const litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(&b->text, mid);
        if (g.logical_start + g.logical_length < boundary)
        {
            lo = mid + 1;
        }
        else if (g.logical_start >= boundary)
        {
            hi = mid;
        }
        else
        {
            return mid + 1 < end &&
                   litryn_typography_nobreak_joins(b->items.typography, grapheme_context(b, mid),
                                                   grapheme_context(b, mid + 1));
        }
    }
    return false;
}

static litryn_result emit(void *sink, size_t start, size_t length, size_t boundary)
{
    builder *b = sink;
    if (b->emit_status != LITRYN_OK)
    {
        return b->emit_status;
    }
    if (b->report.outcome != LITRYN_HYPHENATION_READY)
    {
        return LITRYN_OK;
    }
    if (b->report.work.emissions == SIZE_MAX)
    {
        b->emit_status = LITRYN_ERROR_LIMIT;
        return b->emit_status;
    }
    ++b->report.work.emissions;
    ++b->emissions;
    if (b->emissions > b->report.work.peak_emissions)
    {
        b->report.work.peak_emissions = b->emissions;
    }
    size_t end = b->span.logical_start + b->span.logical_length;
    bool same = b->previous && start == b->word_start && length == b->word_length;
    if (length == 0 || start < b->span.logical_start || start > end || length > end - start ||
        boundary <= start || boundary - start >= length ||
        (b->previous &&
         (same ? boundary <= b->boundary : start < b->word_start + b->word_length)) ||
        (!same && (!egc_boundary(b, start) || !egc_boundary(b, start + length))) ||
        !egc_boundary(b, boundary))
    {
        invalid(b, start, length, boundary);
        return LITRYN_OK;
    }
    b->previous = true;
    b->word_start = start;
    b->word_length = length;
    b->boundary = boundary;
    /* Validate ordering even for suppressed base/SHY duplicates. The cursor is
     * Paragraph-scoped and monotonically shared across all its language spans. */
    while (b->base < b->base_end && b->breaks.opportunities[b->base].logical_boundary < boundary)
    {
        ++b->base;
        ++b->report.work.base_breaks_advanced;
    }
    if (b->base < b->base_end && b->breaks.opportunities[b->base].logical_boundary == boundary)
    {
        ++b->report.work.base_duplicates;
        return LITRYN_OK;
    }
    if (nobreak_inside(b, boundary))
    {
        return LITRYN_OK; /* Inside \\nobreak: its text stays on one line. */
    }
    litryn_hyphenation_candidate c = {.paragraph = b->span.paragraph,
                                      .span = b->result->spans.length,
                                      .word_start = start,
                                      .word_length = length,
                                      .logical_boundary = boundary};
    b->emit_status = litryn_vector_append(&b->result->candidates, &c, 1);
    if (b->emit_status == LITRYN_OK)
    {
        ++b->report.work.candidates;
    }
    return b->emit_status;
}

static litryn_result publish_span(builder *b)
{
    if (b->span.grapheme_count == 0)
    {
        return LITRYN_OK;
    }
    b->span.first_candidate = b->result->candidates.length;
    b->previous = false;
    b->emissions = 0;
    b->emit_status = LITRYN_OK;
    litryn_hyphenation_provider_request q = {.paragraph = b->span.paragraph,
                                             .logical_start = b->span.logical_start,
                                             .logical_length = b->span.logical_length,
                                             .language = b->language,
                                             .language_length = b->span.language.length,
                                             .utf8 = b->items.utf8,
                                             .utf8_length = b->items.utf8_length,
                                             .typesetting = &b->text,
                                             .first_scalar = b->span.first_scalar,
                                             .scalar_count = b->span.scalar_count,
                                             .first_grapheme = b->span.first_grapheme,
                                             .grapheme_count = b->span.grapheme_count};
    bool available = false;
    ++b->report.work.provider_calls;
    litryn_result status = b->request->provider(b->request->provider_user, &q, emit, b, &available);
    if (b->emit_status != LITRYN_OK)
    {
        return b->emit_status;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!available && b->emissions != 0)
    {
        invalid(b, b->word_start, b->word_length, b->boundary);
    }
    if (b->report.outcome != LITRYN_HYPHENATION_READY)
    {
        return LITRYN_OK;
    }
    b->span.available = available;
    b->span.candidate_count = b->result->candidates.length - b->span.first_candidate;
    if (!available)
    {
        ++b->report.work.unavailable_spans;
    }
    TRY(litryn_vector_append(&b->result->spans, &b->span, 1));
    ++b->report.work.spans;
    b->span.grapheme_count = 0;
    return LITRYN_OK;
}

static litryn_u64 key_of(const builder *b, size_t pi)
{
    return b->request->paragraph_keys && pi < b->request->paragraph_key_count
               ? b->request->paragraph_keys[pi]
               : 0;
}

/* Paragraph `from` of `old` as paragraph `pi`: its spans and candidates moved by the change in
 * its start and shaping indexes; each span's language read again from its first scalar's item
 * (the typography pool is rebuilt by every realization). */
static litryn_result copy_paragraph(builder *b, const litryn_hyphenation_result *old,
                                    const paragraph_mark *m, size_t pi)
{
    const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
    const size_t byte = p->logical_start - m->logical_start; /* Modulo: in range after. */
    const size_t scalar = p->first_scalar - m->first_scalar;
    const size_t grapheme = p->first_grapheme - m->first_grapheme;
    const size_t span = b->result->spans.length - m->first_span;
    const size_t candidate = b->result->candidates.length - m->first_candidate;
    TRY(litryn_vector_append(&b->result->spans,
                             (const litryn_hyphenation_span *)old->spans.data + m->first_span,
                             m->span_count));
    TRY(litryn_vector_append(&b->result->candidates,
                             (const litryn_hyphenation_candidate *)old->candidates.data +
                                 m->first_candidate,
                             m->candidate_count));
    litryn_hyphenation_span *spans =
        (litryn_hyphenation_span *)b->result->spans.data + b->result->spans.length - m->span_count;
    for (size_t i = 0; i < m->span_count; ++i)
    {
        litryn_hyphenation_span *x = &spans[i];
        x->paragraph = pi;
        x->logical_start += byte;
        x->first_scalar += scalar;
        x->first_grapheme += grapheme;
        x->first_candidate += candidate;
        if (x->first_scalar >= b->text.scalar_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_item item_value = litryn_text_item_get(
            &b->items, litryn_typesetting_scalar_at(&b->text, x->first_scalar).item);
        const litryn_text_item *item = &item_value;
        const litryn_typography_context *context =
            litryn_typography_context_at(b->items.typography, item->context);
        if (!context || context->values->language.length != x->language.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        x->language = context->values->language;
    }
    litryn_hyphenation_candidate *candidates =
        (litryn_hyphenation_candidate *)b->result->candidates.data + b->result->candidates.length -
        m->candidate_count;
    for (size_t i = 0; i < m->candidate_count; ++i)
    {
        candidates[i].paragraph = pi;
        candidates[i].span += span;
        candidates[i].word_start += byte;
        candidates[i].logical_boundary += byte;
    }
    b->report.work.spans += m->span_count;
    b->report.work.candidates += m->candidate_count;
    ++b->report.work.kept_paragraphs;
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    const litryn_hyphenation_request *q = b->request;
    const litryn_typesetting_report *shaped = q->shaped;
    const litryn_hyphenation_result *old = q->previous;
    const bool keep =
        old && shaped && shaped->work.kept_paragraphs && shaped->result == b->breaks.typesetting &&
        old->generation == shaped->previous_generation && old->marks.length == shaped->was &&
        shaped->front + shaped->back <= shaped->was &&
        shaped->front + shaped->back <= b->text.paragraph_count;
    TRY(litryn_vector_reserve_exact(&b->result->marks, b->text.paragraph_count));
    for (size_t pi = 0; pi < b->text.paragraph_count; ++pi)
    {
        const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
        const litryn_linebreak_paragraph *bp = &b->breaks.paragraphs[pi];
        paragraph_mark mark = {.first_span = b->result->spans.length,
                               .first_candidate = b->result->candidates.length,
                               .logical_start = p->logical_start,
                               .first_scalar = p->first_scalar,
                               .first_grapheme = p->first_grapheme,
                               .key = key_of(b, pi)};
        const size_t now = b->text.paragraph_count;
        if (keep && (pi < shaped->front || pi >= now - shaped->back))
        {
            const size_t from = pi < shaped->front ? pi : pi - now + shaped->was;
            const paragraph_mark *m = &((const paragraph_mark *)old->marks.data)[from];
            if (m->key == mark.key)
            {
                TRY(copy_paragraph(b, old, m, pi));
                ++b->report.work.paragraphs;
                b->report.work.front += pi < shaped->front && pi == b->report.work.front;
                ++b->report.work.back;
                mark.span_count = b->result->spans.length - mark.first_span;
                mark.candidate_count = b->result->candidates.length - mark.first_candidate;
                TRY(litryn_vector_append(&b->result->marks, &mark, 1));
                continue;
            }
        }
        b->report.work.back = 0;
        b->base = bp->first_opportunity;
        b->base_end = b->base + bp->opportunity_count;
        ++b->report.work.paragraphs;
        for (size_t gi = p->first_grapheme; gi < p->first_grapheme + p->grapheme_count; ++gi)
        {
            const litryn_typesetting_grapheme g_value =
                litryn_typesetting_grapheme_at(&b->text, gi);
            const litryn_typesetting_grapheme *g = &g_value;
            ++b->report.work.graphemes;
            if (g->hard_break)
            {
                ++b->report.work.hard_breaks;
                TRY(publish_span(b));
                if (b->report.outcome != LITRYN_HYPHENATION_READY)
                {
                    return LITRYN_OK;
                }
                continue;
            }
            /* Typesetting already rejects mixed shape keys (including language)
             * inside an EGC. The first scalar's authoritative item context suffices. */
            const litryn_text_item item_value = litryn_text_item_get(
                &b->items, litryn_typesetting_scalar_at(&b->text, g->first_scalar).item);
            const litryn_text_item *item = &item_value;
            const litryn_typography_context *context =
                litryn_typography_context_at(b->items.typography, item->context);
            if (!context)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_typography_text language = context->values->language;
            const char *bytes;
            TRY(litryn_typography_get_text(b->items.typography, language, &bytes));
            if (b->span.grapheme_count)
            {
                ++b->report.work.language_comparisons;
                bool equal = language.length == b->span.language.length &&
                             (language.offset == b->span.language.offset ||
                              memcmp(bytes, b->language, language.length) == 0);
                if (!equal)
                {
                    TRY(publish_span(b));
                    if (b->report.outcome != LITRYN_HYPHENATION_READY)
                    {
                        return LITRYN_OK;
                    }
                }
            }
            if (!b->span.grapheme_count)
            {
                b->span = (litryn_hyphenation_span){.paragraph = pi,
                                                    .logical_start = g->logical_start,
                                                    .language = language,
                                                    .first_scalar = g->first_scalar,
                                                    .first_grapheme = gi};
                b->language = bytes;
            }
            ++b->span.grapheme_count;
            b->span.scalar_count = g->first_scalar + g->scalar_count - b->span.first_scalar;
            b->span.logical_length = g->logical_start + g->logical_length - b->span.logical_start;
        }
        TRY(publish_span(b));
        if (b->report.outcome != LITRYN_HYPHENATION_READY)
        {
            return LITRYN_OK;
        }
        mark.span_count = b->result->spans.length - mark.first_span;
        mark.candidate_count = b->result->candidates.length - mark.first_candidate;
        TRY(litryn_vector_append(&b->result->marks, &mark, 1));
    }
    if (keep && b->report.work.back > shaped->back)
    {
        b->report.work.back = shaped->back;
    }
    return LITRYN_OK;
}

litryn_result litryn_hyphenation_discover(litryn_allocator allocator,
                                          const litryn_hyphenation_request *request,
                                          litryn_hyphenation_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->linebreak ||
        !request->provider || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = request,
                 .report = {.paragraph = SIZE_MAX,
                            .span = SIZE_MAX,
                            .word_start = SIZE_MAX,
                            .word_length = SIZE_MAX,
                            .logical_boundary = SIZE_MAX}};
    TRY(litryn_linebreak_get(request->linebreak, &b.breaks));
    TRY(litryn_typesetting_get(b.breaks.typesetting, &b.text));
    TRY(litryn_text_itemization_get(b.text.itemization, &b.items));
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_hyphenation_result),
                        (void **)&b.result));
    *b.result = (litryn_hyphenation_result){
        .allocator = allocator,
        .linebreak = request->linebreak,
        .generation = litryn_typesetting_generation(b.breaks.typesetting)};
    litryn_result status =
        litryn_vector_init(&b.result->spans, allocator, sizeof(litryn_hyphenation_span),
                           _Alignof(litryn_hyphenation_span));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->marks, allocator, sizeof(paragraph_mark),
                                    _Alignof(paragraph_mark));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->candidates, allocator,
                                    sizeof(litryn_hyphenation_candidate),
                                    _Alignof(litryn_hyphenation_candidate));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status != LITRYN_OK || b.report.outcome != LITRYN_HYPHENATION_READY)
    {
        litryn_hyphenation_destroy(b.result);
    }
    else
    {
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_hyphenation_destroy(litryn_hyphenation_result *result)
{
    if (!result)
    {
        return;
    }
    litryn_vector_destroy(&result->spans);
    litryn_vector_destroy(&result->candidates);
    litryn_vector_destroy(&result->marks);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_hyphenation_result));
}

litryn_result litryn_hyphenation_get(const litryn_hyphenation_result *result,
                                     litryn_hyphenation_view *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_hyphenation_view){.linebreak = result->linebreak,
                                     .spans = result->spans.data,
                                     .span_count = result->spans.length,
                                     .candidates = result->candidates.data,
                                     .candidate_count = result->candidates.length};
    return LITRYN_OK;
}

bool litryn_hyphenation_equal(const litryn_hyphenation_result *a,
                              const litryn_hyphenation_result *c)
{
    if (!a || !c || a->spans.length != c->spans.length ||
        a->candidates.length != c->candidates.length)
    {
        return false;
    }
    for (size_t i = 0; i < a->spans.length; ++i)
    {
        const litryn_hyphenation_span *x = &((const litryn_hyphenation_span *)a->spans.data)[i];
        const litryn_hyphenation_span *y = &((const litryn_hyphenation_span *)c->spans.data)[i];
        if (x->paragraph != y->paragraph || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->language.offset != y->language.offset ||
            x->language.length != y->language.length || x->first_scalar != y->first_scalar ||
            x->scalar_count != y->scalar_count || x->first_grapheme != y->first_grapheme ||
            x->grapheme_count != y->grapheme_count || x->available != y->available ||
            x->first_candidate != y->first_candidate || x->candidate_count != y->candidate_count)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->candidates.length; ++i)
    {
        const litryn_hyphenation_candidate *x =
            &((const litryn_hyphenation_candidate *)a->candidates.data)[i];
        const litryn_hyphenation_candidate *y =
            &((const litryn_hyphenation_candidate *)c->candidates.data)[i];
        if (x->paragraph != y->paragraph || x->span != y->span || x->word_start != y->word_start ||
            x->word_length != y->word_length || x->logical_boundary != y->logical_boundary)
        {
            return false;
        }
    }
    return true;
}
