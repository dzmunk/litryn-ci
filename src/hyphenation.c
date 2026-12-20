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
    /* Its paragraphs, each holding one reference to its chunk; the shaping's generation. */
    litryn_vector paragraphs;
    size_t span_count, candidate_count;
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
    const litryn_typesetting_paragraph *paragraph;
    litryn_hyphenation_span span;
    litryn_typography_text span_language;
    const char *language;
    /* The paragraph's line-break opportunities, the next of them at or after the last boundary
     * read (a paragraph offset), and how many. */
    const litryn_linebreak_paragraph *base_paragraph;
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
    b->report.span = b->result->span_count + b->spans.length;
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
    while (b->base < b->base_end &&
           litryn_linebreak_paragraph_opportunity(b->base_paragraph, b->base).logical_boundary <
               boundary)
    {
        ++b->base;
        ++b->report.work.base_breaks_advanced;
    }
    if (b->base < b->base_end &&
        litryn_linebreak_paragraph_opportunity(b->base_paragraph, b->base).logical_boundary ==
            boundary)
    {
        ++b->report.work.base_duplicates;
        return LITRYN_OK;
    }
    if (nobreak_inside(b, boundary))
    {
        return LITRYN_OK; /* Inside \\nobreak: its text stays on one line. */
    }
    const size_t from = b->paragraph->logical_start;
    const litryn_hyphenation_candidate_record c = {.span = b->spans.length,
                                                   .word_start = start - from,
                                                   .word_length = length,
                                                   .logical_boundary = boundary - from};
    b->emit_status = litryn_vector_append(&b->candidates, &c, 1);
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
    b->span.first_candidate = b->candidates.length;
    b->previous = false;
    b->emissions = 0;
    b->emit_status = LITRYN_OK;
    litryn_hyphenation_provider_request q = {.paragraph = b->span.paragraph,
                                             .logical_start = b->span.logical_start,
                                             .logical_length = b->span.logical_length,
                                             .language = b->language,
                                             .language_length = b->span_language.length,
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
    b->span.candidate_count = b->candidates.length - b->span.first_candidate;
    if (!available)
    {
        ++b->report.work.unavailable_spans;
    }
    const litryn_typesetting_paragraph *p = b->paragraph;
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
                                    .bytes = bytes,
                                    .spans = spans,
                                    .candidates = candidates};
    mark->chunk = c;
    return LITRYN_OK;
}

/* The paragraph's descriptor, made the result's last (reserved: the append cannot fail). */
static void append_paragraph(builder *b, const litryn_hyphenation_paragraph *mark)
{
    (void)litryn_vector_append(&b->result->paragraphs, mark, 1);
    b->result->span_count += mark->span_count;
    b->result->candidate_count += mark->candidate_count;
}

static litryn_result discover_paragraph(builder *b, size_t pi)
{
    const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
    const litryn_linebreak_paragraph *bp = &b->breaks.paragraphs[pi];
    b->paragraph = p;
    b->spans.length = 0;
    b->candidates.length = 0;
    b->base_paragraph = bp;
    b->base = 0;
    b->base_end = bp->opportunity_count;
    for (size_t gi = p->first_grapheme; gi < p->first_grapheme + p->grapheme_count; ++gi)
    {
        const litryn_typesetting_grapheme g_value = litryn_typesetting_grapheme_at(&b->text, gi);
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
                                                .logical_start = g->logical_start,
                                                .first_scalar = g->first_scalar,
                                                .first_grapheme = gi};
            b->span_language = language;
            b->language = bytes;
        }
        ++b->span.grapheme_count;
        b->span.scalar_count = g->first_scalar + g->scalar_count - b->span.first_scalar;
        b->span.logical_length = g->logical_start + g->logical_length - b->span.logical_start;
    }
    return publish_span(b);
}

/* A paragraph discovered again: it joins the last run of the paragraphs not kept, or starts one
 * at `next`, the last paragraph after the last kept one; the run's end is set where it closes. */
static litryn_result not_kept(litryn_vector *changes, size_t next, bool *open)
{
    if (!*open)
    {
        const litryn_edit_range run = {next, next, 0};
        TRY(litryn_vector_append(changes, &run, 1));
        *open = true;
    }
    ++((litryn_edit_range *)changes->data)[changes->length - 1].length;
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    const litryn_hyphenation_request *q = b->request;
    const litryn_typesetting_report *shaped = q->shaped;
    const litryn_hyphenation_result *old = q->previous;
    const bool keep =
        old && shaped && shaped->work.kept_paragraphs && shaped->result == b->breaks.typesetting &&
        old->generation == shaped->previous_generation && old->paragraphs.length == shaped->was;
    const size_t now = b->text.paragraph_count;
    if (b->breaks.paragraph_count != now)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve_exact(&b->result->paragraphs, now));
    litryn_edit_walk walk =
        litryn_edit_walk_of(keep ? shaped->changes : NULL, keep ? shaped->change_count : 0);
    /* The runs it did not keep, in the shaping's numbering: the next paragraph of the last ones
     * after the last kept, and whether the last run may still grow. */
    size_t next = 0;
    bool open = false;
    for (size_t pi = 0; pi < now; ++pi)
    {
        const litryn_typesetting_paragraph *p = &b->text.paragraphs[pi];
        litryn_hyphenation_paragraph mark = {.key = key_of(b, pi),
                                             .paragraph = pi,
                                             .logical_start = p->logical_start,
                                             .logical_length = p->logical_length,
                                             .first_scalar = p->first_scalar,
                                             .scalar_count = p->scalar_count,
                                             .first_grapheme = p->first_grapheme,
                                             .grapheme_count = p->grapheme_count,
                                             .first_span = b->result->span_count,
                                             .first_candidate = b->result->candidate_count};
        const size_t from = keep ? litryn_edit_walk_from(&walk, pi) : SIZE_MAX;
        if (from != SIZE_MAX)
        {
            /* Held: its chunk was made for a paragraph of the same lengths, so its records lie
             * within this one. */
            const litryn_hyphenation_paragraph *m =
                &((const litryn_hyphenation_paragraph *)old->paragraphs.data)[from];
            if (m->key == mark.key)
            {
                if (m->logical_length != p->logical_length || m->scalar_count != p->scalar_count ||
                    m->grapheme_count != p->grapheme_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                mark.chunk = m->chunk;
                mark.span_count = m->span_count;
                mark.candidate_count = m->candidate_count;
                litryn_hyphenation_chunk_hold(mark.chunk);
                append_paragraph(b, &mark);
                b->report.work.spans += mark.span_count;
                b->report.work.candidates += mark.candidate_count;
                ++b->report.work.paragraphs;
                ++b->report.work.kept_paragraphs;
                if (open)
                {
                    /* The run closes before it: the paragraphs between the last kept one and it
                     * were made again or removed. */
                    ((litryn_edit_range *)b->result->changes.data)[b->result->changes.length - 1]
                        .end = from;
                }
                else if (from > next)
                {
                    const litryn_edit_range run = {next, from, 0};
                    TRY(litryn_vector_append(&b->result->changes, &run, 1));
                }
                next = from + 1;
                open = false;
                continue;
            }
        }
        if (keep)
        {
            TRY(not_kept(&b->result->changes, next, &open));
        }
        ++b->report.work.paragraphs;
        TRY(discover_paragraph(b, pi));
        if (b->report.outcome != LITRYN_HYPHENATION_READY)
        {
            return LITRYN_OK;
        }
        TRY(chunk_make(b, b->result->allocator, &mark));
        append_paragraph(b, &mark);
    }
    if (keep && open)
    {
        ((litryn_edit_range *)b->result->changes.data)[b->result->changes.length - 1].end =
            shaped->was;
    }
    else if (keep && shaped->was > next)
    {
        const litryn_edit_range run = {next, shaped->was, 0};
        TRY(litryn_vector_append(&b->result->changes, &run, 1));
    }
    if (keep)
    {
        b->report.was = shaped->was;
        b->report.changes = b->result->changes.data;
        b->report.change_count = b->result->changes.length;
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
        litryn_vector_init(&b.result->paragraphs, allocator, sizeof(litryn_hyphenation_paragraph),
                           _Alignof(litryn_hyphenation_paragraph));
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
    const litryn_hyphenation_paragraph *paragraphs = result->paragraphs.data;
    for (size_t i = 0; i < result->paragraphs.length; ++i)
    {
        litryn_hyphenation_chunk_let_go(paragraphs[i].chunk);
    }
    litryn_vector_destroy(&result->paragraphs);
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
                                     .paragraphs = result->paragraphs.data,
                                     .paragraph_count = result->paragraphs.length,
                                     .span_count = result->span_count,
                                     .candidate_count = result->candidate_count};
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
    const litryn_typography_context *context =
        litryn_typography_context_at(items.typography, item.context);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = context->values->language;
    return LITRYN_OK;
}

bool litryn_hyphenation_equal(const litryn_hyphenation_result *a,
                              const litryn_hyphenation_result *c)
{
    if (!a || !c || a->paragraphs.length != c->paragraphs.length ||
        a->span_count != c->span_count || a->candidate_count != c->candidate_count)
    {
        return false;
    }
    litryn_hyphenation_view va;
    litryn_hyphenation_view vc;
    if (litryn_hyphenation_get(a, &va) != LITRYN_OK || litryn_hyphenation_get(c, &vc) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < a->paragraphs.length; ++i)
    {
        const litryn_hyphenation_paragraph *p = &va.paragraphs[i];
        const litryn_hyphenation_paragraph *q = &vc.paragraphs[i];
        if (p->paragraph != q->paragraph || p->first_span != q->first_span ||
            p->span_count != q->span_count || p->first_candidate != q->first_candidate ||
            p->candidate_count != q->candidate_count)
        {
            return false;
        }
        for (size_t k = 0; k < p->span_count; ++k)
        {
            const litryn_hyphenation_span x = litryn_hyphenation_paragraph_span(p, k);
            const litryn_hyphenation_span y = litryn_hyphenation_paragraph_span(q, k);
            litryn_typography_text xl;
            litryn_typography_text yl;
            if (x.paragraph != y.paragraph || x.logical_start != y.logical_start ||
                x.logical_length != y.logical_length || x.first_scalar != y.first_scalar ||
                x.scalar_count != y.scalar_count || x.first_grapheme != y.first_grapheme ||
                x.grapheme_count != y.grapheme_count || x.available != y.available ||
                x.first_candidate != y.first_candidate || x.candidate_count != y.candidate_count ||
                litryn_hyphenation_span_language(&va, &x, &xl) != LITRYN_OK ||
                litryn_hyphenation_span_language(&vc, &y, &yl) != LITRYN_OK ||
                xl.offset != yl.offset || xl.length != yl.length)
            {
                return false;
            }
        }
        for (size_t k = 0; k < p->candidate_count; ++k)
        {
            const litryn_hyphenation_candidate x = litryn_hyphenation_paragraph_candidate(p, k);
            const litryn_hyphenation_candidate y = litryn_hyphenation_paragraph_candidate(q, k);
            if (x.paragraph != y.paragraph || x.span != y.span || x.word_start != y.word_start ||
                x.word_length != y.word_length || x.logical_boundary != y.logical_boundary)
            {
                return false;
            }
        }
    }
    return true;
}
