#include "hyphenation.h"
#include "litryn/vector.h"
#include "typesetting_rows.h"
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

/* A stretch of one language, in the numbers of the text. */
typedef struct span
{
    size_t logical_start, logical_length;
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count;
} span;

typedef struct builder
{
    const litryn_hyphenation_request *request;
    litryn_hyphenation_report report;
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    /* The row's candidates and its spans without patterns, relative to it, before they become its
     * result; the span being gathered, its language and that language's bytes; its text, where two
     * chunks hold it. */
    litryn_vector candidates, unavailable, held;
    litryn_shape_row_text row;
    span span;
    litryn_typography_text span_language;
    const char *language;
    /* The row's line-break opportunities, the next of them at or after the last boundary read,
     * where there is one, and that boundary's word. */
    litryn_row_records breaks;
    litryn_linebreak_opportunity base;
    bool based;
    size_t emissions;
    bool previous;
    bool refused; /* A row for its provider's words, which the report tells. */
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
    b->report.paragraph = b->row.paragraph;
    b->report.word_start = start;
    b->report.word_length = length;
    b->report.logical_boundary = boundary;
    ++b->report.work.validation_failures;
}

static size_t grapheme_boundary(builder *b, size_t byte)
{
    return litryn_typesetting_grapheme_boundary(&b->text, byte, &b->report.work.egc_lookup_steps);
}

/* The context of the text of the grapheme at `index`. */
static size_t grapheme_context(builder *b, size_t index)
{
    const litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(&b->text, index);
    return litryn_text_item_get(&b->items,
                                litryn_typesetting_scalar_at(&b->text, g.first_scalar).item)
        .context;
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
        (!same && (grapheme_boundary(b, start) == SIZE_MAX ||
                   grapheme_boundary(b, start + length) == SIZE_MAX)))
    {
        invalid(b, start, length, boundary);
        return LITRYN_OK;
    }
    /* A valid candidate lies strictly inside this word and language span,
     * so its two neighbours are the graphemes immediately around the cut. */
    const size_t after = grapheme_boundary(b, boundary);
    if (after <= b->span.first_grapheme || after >= b->span.first_grapheme + b->span.grapheme_count)
    {
        invalid(b, start, length, boundary);
        return LITRYN_OK;
    }
    b->previous = true;
    b->word_start = start;
    b->word_length = length;
    b->boundary = boundary;
    /* Its ordering is checked for suppressed base/SHY duplicates too. The spans of a row read its
     * opportunities once, in order. */
    while (b->based && b->base.logical_boundary < boundary)
    {
        b->based = litryn_linebreak_next(&b->breaks, &b->base);
        ++b->report.work.base_breaks_advanced;
    }
    if (b->based && b->base.logical_boundary == boundary)
    {
        ++b->report.work.base_duplicates;
        return LITRYN_OK;
    }
    const size_t left = grapheme_context(b, after - 1);
    const size_t right = grapheme_context(b, after);
    if (litryn_typography_nobreak_joins(b->items.typography, &b->items.near->contexts, left, right))
    {
        return LITRYN_OK; /* Inside \\nobreak: its text stays on one line. */
    }
    const size_t from = b->row.logical_start;
    const litryn_hyphenation_record c = {.boundary = (litryn_u32)(boundary - from),
                                         .word_start = (litryn_u32)(start - from),
                                         .word_length = (litryn_u32)length};
    ++b->report.work.candidates;
    b->emit_status = litryn_vector_append(&b->candidates, &c, 1);
    return b->emit_status;
}

static litryn_result publish_span(builder *b)
{
    if (b->span.grapheme_count == 0)
    {
        return LITRYN_OK;
    }
    b->previous = false;
    b->emissions = 0;
    b->emit_status = LITRYN_OK;
    litryn_text_cursor at = {0};
    const unsigned char *text;
    TRY(litryn_text_sequence_read(b->items.chunks, &at, b->span.logical_start,
                                  b->span.logical_length, &b->held, &text));
    litryn_hyphenation_provider_request q = {.paragraph = b->row.paragraph,
                                             .logical_start = b->span.logical_start,
                                             .logical_length = b->span.logical_length,
                                             .language = b->language,
                                             .language_length = b->span_language.length,
                                             .utf8 = text,
                                             .typesetting = &b->text,
                                             .first_scalar = b->span.first_scalar,
                                             .scalar_count = b->span.scalar_count,
                                             .first_grapheme = b->span.first_grapheme,
                                             .grapheme_count = b->span.grapheme_count};
    if (!q.utf8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    ++b->report.work.spans;
    if (!available)
    {
        ++b->report.work.unavailable_spans;
        const litryn_paragraph_stretch lacking = {
            .start = (litryn_u32)(b->span.logical_start - b->row.logical_start),
            .length = (litryn_u32)b->span.logical_length};
        TRY(litryn_vector_append(&b->unavailable, &lacking, 1));
    }
    b->span.grapheme_count = 0;
    return LITRYN_OK;
}

static litryn_result discover_row(builder *b, size_t index)
{
    b->row = litryn_shape_row_text_at(&b->text, index);
    const litryn_shape_row_text *p = &b->row;
    b->candidates.length = b->unavailable.length = 0;
    b->span.grapheme_count = 0;
    b->breaks = litryn_row_records_in(b->text.rows, LITRYN_PARAGRAPH_BREAKS, index, false);
    b->based = litryn_linebreak_next(&b->breaks, &b->base);
    const size_t end = p->first_grapheme + p->grapheme_count;
    for (size_t gi = p->first_grapheme; gi < end;)
    {
        const litryn_typesetting_grapheme first = litryn_typesetting_grapheme_at(&b->text, gi);
        if (!first.language_count || first.language_count > end - gi)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->report.work.graphemes += first.language_count;
        if (first.hard_break)
        {
            ++gi;
            ++b->report.work.hard_breaks;
            TRY(publish_span(b));
            if (b->report.outcome != LITRYN_HYPHENATION_READY)
            {
                return LITRYN_OK;
            }
            continue;
        }
        const litryn_typography_context *context =
            litryn_text_context_at(&b->items, grapheme_context(b, gi));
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
            bool equal = language.length == b->span_language.length &&
                         (language.offset == b->span_language.offset ||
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
            b->span = (span){.logical_start = first.logical_start,
                             .first_scalar = first.first_scalar,
                             .first_grapheme = gi};
            b->span_language = language;
            b->language = bytes;
        }
        gi += first.language_count;
        b->span.grapheme_count += first.language_count;
        const litryn_typesetting_grapheme last = litryn_typesetting_grapheme_at(&b->text, gi - 1);
        b->span.scalar_count = (size_t)last.first_scalar + last.scalar_count - b->span.first_scalar;
        b->span.logical_length =
            (size_t)last.logical_start + last.logical_length - b->span.logical_start;
    }
    return publish_span(b);
}

static litryn_result row(void *user, size_t index, litryn_allocator allocator,
                         litryn_paragraph_result **out)
{
    builder *b = user;
    TRY(discover_row(b, index));
    b->refused = b->report.outcome != LITRYN_HYPHENATION_READY;
    return b->refused
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : litryn_paragraph_result_make(allocator, &b->candidates, &b->unavailable, out);
}

litryn_result litryn_hyphenation_fill(const litryn_hyphenation_request *request,
                                      litryn_hyphenation_report *out)
{
    if (!request || !request->shaped || !request->provider || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = request,
                 .report = {.paragraph = SIZE_MAX,
                            .word_start = SIZE_MAX,
                            .word_length = SIZE_MAX,
                            .logical_boundary = SIZE_MAX}};
    litryn_typesetting_result *text = request->shaped->result;
    TRY(litryn_typesetting_get(text, &b.text));
    TRY(litryn_text_itemization_get(b.text.itemization, &b.items));
    const litryn_allocator allocator = b.text.rows->allocator;
    const litryn_paragraph_result_stage stage = {.slot = LITRYN_PARAGRAPH_HYPHENS,
                                                 .settings = request->key != NULL,
                                                 .shared = &request->shared,
                                                 .shared_count = 1,
                                                 .key = request->key,
                                                 .user = request->provider_user,
                                                 .tables = request->tables,
                                                 .make = row,
                                                 .maker = &b};
    litryn_result status =
        litryn_vector_init(&b.candidates, allocator, sizeof(litryn_hyphenation_record),
                           _Alignof(litryn_hyphenation_record));
    status = status == LITRYN_OK
                 ? litryn_vector_init(&b.unavailable, allocator, sizeof(litryn_paragraph_stretch),
                                      _Alignof(litryn_paragraph_stretch))
                 : status;
    status = status == LITRYN_OK ? litryn_vector_init(&b.held, allocator, 1, 1) : status;
    status = status == LITRYN_OK ? litryn_paragraphs_fill(text, request->shaped, &stage,
                                                          request->changes, &b.report.work.filled)
                                 : status;
    const litryn_hyphenation_report done = b.report;
    const bool refused = b.refused;
    if (status == LITRYN_OK && request->verified)
    {
        status = litryn_paragraphs_filled(text, &stage, request->verified);
    }
    litryn_vector_destroy(&b.candidates);
    litryn_vector_destroy(&b.unavailable);
    litryn_vector_destroy(&b.held);
    if (status == LITRYN_OK || refused)
    {
        *out = done;
        return LITRYN_OK;
    }
    return status;
}
