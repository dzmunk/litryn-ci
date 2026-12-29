#include "hyphenation.h"
#include "blocks.h"
#include "driver_rows.h"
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
    /* Its paragraphs, each holding one reference to its chunk; the shaping's generation. */
    litryn_blocks paragraphs;
    bool uniform;
    litryn_u64 common_key, shared_key;
    litryn_u64 generation;
    /* The runs of paragraphs it did not keep (litryn_hyphenation_report.changes). */
    litryn_vector changes;
};

typedef struct builder
{
    const litryn_hyphenation_request *request;
    litryn_hyphenation_result *result;
    litryn_hyphenation_report report;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    /* The paragraph's spans and candidates, relative to it, before they become its chunk; the
     * span being gathered (with the discovery's numbers), its language and that language's
     * bytes. */
    litryn_vector spans, candidates;
    bool refused; /* The provider returned successfully with invalid output. */
    bool has_unavailable;
    litryn_typesetting_paragraph paragraph;
    litryn_hyphenation_span span;
    litryn_typography_text span_language;
    const char *language;
    /* The paragraph's line-break opportunities, the next of them at or after the last boundary
     * read (a paragraph offset), and how many. */
    litryn_linebreak_paragraph base_paragraph;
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
    b->report.span = b->result->paragraphs.total[3] + b->spans.length;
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
    /* Validate ordering even for suppressed base/SHY duplicates. The cursor is
     * Paragraph-scoped and monotonically shared across all its language spans. */
    while (b->base < b->base_end &&
           litryn_linebreak_paragraph_opportunity(&b->base_paragraph, b->base).logical_boundary <
               boundary)
    {
        ++b->base;
        ++b->report.work.base_breaks_advanced;
    }
    if (b->base < b->base_end &&
        litryn_linebreak_paragraph_opportunity(&b->base_paragraph, b->base).logical_boundary ==
            boundary)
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
    const size_t from = b->paragraph.logical_start;
    const litryn_hyphenation_candidate_record c = {.span = b->spans.length,
                                                   .word_start = start - from,
                                                   .word_length = length,
                                                   .logical_boundary = boundary - from};
    b->emit_status = litryn_vector_append(&b->candidates, &c, 1);
    return b->emit_status;
}

static litryn_result publish_span(builder *b)
{
    if (b->span.grapheme_count == 0)
    {
        return LITRYN_OK;
    }
    b->span.first_candidate = b->candidates.length;
    b->previous = false;
    b->emissions = 0;
    b->emit_status = LITRYN_OK;
    litryn_text_cursor text = {0};
    litryn_hyphenation_provider_request q = {
        .paragraph = b->span.paragraph,
        .logical_start = b->span.logical_start,
        .logical_length = b->span.logical_length,
        .language = b->language,
        .language_length = b->span_language.length,
        .utf8 =
            litryn_text_bytes_at(&b->items, &text, b->span.logical_start, b->span.logical_length),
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
    b->span.available = available;
    b->span.candidate_count = b->candidates.length - b->span.first_candidate;
    if (!available)
    {
        b->has_unavailable = true;
        ++b->report.work.unavailable_spans;
    }
    const litryn_typesetting_paragraph *p = &b->paragraph;
    const litryn_hyphenation_span_record record = {
        .logical_start = b->span.logical_start - p->logical_start,
        .logical_length = b->span.logical_length,
        .first_scalar = b->span.first_scalar - p->first_scalar,
        .scalar_count = b->span.scalar_count,
        .first_grapheme = b->span.first_grapheme - p->first_grapheme,
        .grapheme_count = b->span.grapheme_count,
        .first_candidate = b->span.first_candidate,
        .candidate_count = b->span.candidate_count,
        .available = available};
    TRY(litryn_vector_append(&b->spans, &record, 1));
    b->span.grapheme_count = 0;
    return LITRYN_OK;
}

void litryn_hyphenation_chunk_hold(const litryn_hyphenation_chunk *held)
{
    if (held)
    {
        ++((litryn_hyphenation_chunk *)(void *)held)->references;
    }
}

void litryn_hyphenation_chunk_let_go(const litryn_hyphenation_chunk *held)
{
    litryn_hyphenation_chunk *c = (litryn_hyphenation_chunk *)(void *)held;
    if (c && !--c->references)
    {
        litryn_deallocate(c->allocator, c, c->bytes, _Alignof(litryn_hyphenation_chunk));
    }
}

/* The paragraph's gathered spans and candidates become its chunk (none without a span). */
static litryn_result chunk_make(builder *b, litryn_allocator allocator,
                                litryn_hyphenation_paragraph *mark)
{
    mark->span_count = b->spans.length;
    mark->candidate_count = b->candidates.length;
    if (!mark->span_count)
    {
        return mark->candidate_count ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    const size_t span_size = sizeof(litryn_hyphenation_span_record);
    const size_t candidate_size = sizeof(litryn_hyphenation_candidate_record);
    _Static_assert(sizeof(litryn_hyphenation_chunk) % _Alignof(litryn_hyphenation_span_record) ==
                           0 &&
                       sizeof(litryn_hyphenation_span_record) %
                               _Alignof(litryn_hyphenation_candidate_record) ==
                           0,
                   "a chunk's arrays follow its header aligned");
    const size_t head = sizeof(litryn_hyphenation_chunk);
    if (mark->span_count > (SIZE_MAX - head) / span_size ||
        mark->candidate_count > (SIZE_MAX - head - mark->span_count * span_size) / candidate_size)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    const size_t bytes =
        head + mark->span_count * span_size + mark->candidate_count * candidate_size;
    unsigned char *memory = NULL;
    TRY(litryn_allocate(allocator, bytes, _Alignof(litryn_hyphenation_chunk), (void **)&memory));
    litryn_hyphenation_span_record *spans =
        (litryn_hyphenation_span_record *)(void *)(memory + head);
    litryn_hyphenation_candidate_record *candidates =
        (litryn_hyphenation_candidate_record *)(void *)(memory + head +
                                                        mark->span_count * span_size);
    memcpy(spans, b->spans.data, mark->span_count * span_size);
    if (mark->candidate_count)
    {
        memcpy(candidates, b->candidates.data, mark->candidate_count * candidate_size);
    }
    litryn_hyphenation_chunk *c = (litryn_hyphenation_chunk *)(void *)memory;
    *c = (litryn_hyphenation_chunk){.allocator = allocator,
                                    .references = 1,
                                    .has_unavailable = b->has_unavailable,
                                    .bytes = bytes,
                                    .spans = spans,
                                    .candidates = candidates};
    mark->chunk = c;
    return LITRYN_OK;
}

/* The six prefix totals number the text, the records, and the sparse list of
 * paragraphs with missing patterns. */
static litryn_block_metric measure(const void *entry)
{
    const litryn_hyphenation_paragraph *p = entry;
    return (litryn_block_metric){.sum = {p->logical_length, p->scalar_count, p->grapheme_count,
                                         p->span_count, p->candidate_count,
                                         p->chunk && p->chunk->has_unavailable ? 1u : 0u}};
}

static void hold(void *entry)
{
    litryn_hyphenation_chunk_hold(((litryn_hyphenation_paragraph *)entry)->chunk);
}

static void drop(void *entry)
{
    litryn_hyphenation_chunk_let_go(((litryn_hyphenation_paragraph *)entry)->chunk);
}

static litryn_result discover_paragraph(builder *b, size_t pi)
{
    b->paragraph = litryn_typesetting_paragraph_at(&b->text, pi);
    const litryn_typesetting_paragraph *p = &b->paragraph;
    b->has_unavailable = false;
    b->spans.length = 0;
    b->candidates.length = 0;
    b->base_paragraph = litryn_linebreak_paragraph_at(&b->breaks, pi);
    b->base = 0;
    b->base_end = b->base_paragraph.opportunity_count;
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
            b->span = (litryn_hyphenation_span){.paragraph = pi,
                                                .logical_start = first.logical_start,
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

static litryn_result inputs(void *user, size_t pi, const void *record, litryn_u64 *value,
                            litryn_u64 *previous)
{
    const builder *b = user;
    const litryn_hyphenation_request *q = b->request;
    *value = q->paragraph_key ? q->paragraph_key(q->provider_user, pi) : q->common_key;
    if (record)
    {
        const litryn_hyphenation_paragraph *m = record;
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&b->text, pi);
        if (m->logical_length != p.logical_length || m->scalar_count != p.scalar_count ||
            m->grapheme_count != p.grapheme_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *previous = m->key;
    }
    return LITRYN_OK;
}

static litryn_result paragraph(void *user, size_t pi, litryn_u64 key)
{
    builder *b = user;
    TRY(discover_paragraph(b, pi));
    if (b->report.outcome != LITRYN_HYPHENATION_READY)
    {
        b->refused = true;
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_hyphenation_paragraph mark = {.key = key,
                                         .logical_length = b->paragraph.logical_length,
                                         .scalar_count = b->paragraph.scalar_count,
                                         .grapheme_count = b->paragraph.grapheme_count};
    TRY(chunk_make(b, b->result->allocator, &mark));
    const litryn_result status = litryn_blocks_append(&b->result->paragraphs, &mark);
    litryn_hyphenation_chunk_let_go(mark.chunk);
    return status;
}

static litryn_result build(builder *b)
{
    const litryn_hyphenation_request *q = b->request;
    const litryn_typesetting_report *shaped = q->shaped;
    const litryn_hyphenation_result *old = q->previous;
    if (b->breaks.paragraph_count != b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool keep = old && litryn_typesetting_follows(shaped, b->breaks.typesetting,
                                                        old->generation, old->paragraphs.count);
    litryn_dependent_rows rows = {
        .user = b, .count = b->text.paragraph_count, .read = inputs, .make = paragraph};
    if (keep)
    {
        rows.changes = litryn_edit_walk_of(shaped->changes, shaped->change_count);
        if (q->paragraph_key)
        {
            rows.values_known = !old->uniform && q->shared_key == old->shared_key && shaped->told;
            rows.values = litryn_edit_walk_of(shaped->texts, shaped->text_count);
        }
        else
        {
            rows.values_known = old->uniform && q->common_key == old->common_key;
            rows.values = rows.changes;
        }
    }
    litryn_blocks *done = &b->result->paragraphs;
    const litryn_result status = litryn_rows_follow(&rows, keep ? &old->paragraphs : NULL, done,
                                                    &b->result->changes, &b->report.work.rows);
    /* A rejected span stops the build before its paragraph reaches the sequence. */
    b->report.work.paragraphs = done->count + b->refused;
    b->report.work.spans = done->total[3] + (b->refused ? b->spans.length : 0);
    b->report.work.candidates = done->total[4] + (b->refused ? b->candidates.length : 0);
    if (keep)
    {
        b->report.was = shaped->was;
        b->report.changes = b->result->changes.data;
        b->report.change_count = b->result->changes.length;
    }
    return b->refused ? LITRYN_OK : status;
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
    litryn_text_near near = {0};
    b.items.near = &near; /* Its graphemes read their items in order. */
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_hyphenation_result),
                        (void **)&b.result));
    *b.result = (litryn_hyphenation_result){.allocator = allocator,
                                            .linebreak = request->linebreak,
                                            .generation =
                                                litryn_typesetting_generation(b.breaks.typesetting),
                                            .uniform = !request->paragraph_key,
                                            .common_key = request->common_key,
                                            .shared_key = request->shared_key};
    litryn_result status =
        litryn_blocks_init_held(&b.result->paragraphs, allocator,
                                sizeof(litryn_hyphenation_paragraph), measure, hold, drop);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->changes, allocator, sizeof(litryn_edit_range),
                                    _Alignof(litryn_edit_range));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.spans, allocator, sizeof(litryn_hyphenation_span_record),
                                    _Alignof(litryn_hyphenation_span_record));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.candidates, allocator,
                                    sizeof(litryn_hyphenation_candidate_record),
                                    _Alignof(litryn_hyphenation_candidate_record));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    litryn_vector_destroy(&b.spans);
    litryn_vector_destroy(&b.candidates);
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
    litryn_blocks_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->changes);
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
                                     .paragraphs = &result->paragraphs,
                                     .paragraph_count = result->paragraphs.count,
                                     .unavailable_count = result->paragraphs.total[5],
                                     .span_count = result->paragraphs.total[3],
                                     .candidate_count = result->paragraphs.total[4]};
    return LITRYN_OK;
}

litryn_result litryn_hyphenation_span_language(const litryn_hyphenation_view *view,
                                               const litryn_hyphenation_span *span,
                                               litryn_typography_text *out)
{
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view items;
    if (!view || !span || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_linebreak_get(view->linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &text));
    TRY(litryn_text_itemization_get(text.itemization, &items));
    if (span->first_scalar >= text.scalar_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_item item =
        litryn_text_item_get(&items, litryn_typesetting_scalar_at(&text, span->first_scalar).item);
    const litryn_typography_context *context = litryn_text_context_at(&items, item.context);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = context->values->language;
    return LITRYN_OK;
}
