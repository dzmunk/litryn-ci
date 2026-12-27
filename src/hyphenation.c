#include "hyphenation.h"
#include "blocks.h"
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
            return mid + 1 < end && litryn_typography_nobreak_joins(
                                        b->items.typography, &b->items.near->contexts,
                                        grapheme_context(b, mid), grapheme_context(b, mid + 1));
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
    if (nobreak_inside(b, boundary))
    {
        return LITRYN_OK; /* Inside \\nobreak: its text stays on one line. */
    }
    const size_t from = b->paragraph.logical_start;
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
    ++b->report.work.spans;
    b->span.grapheme_count = 0;
    return LITRYN_OK;
}

static litryn_u64 key_of(const builder *b, size_t pi)
{
    const litryn_hyphenation_request *q = b->request;
    return q->paragraph_key ? q->paragraph_key(q->provider_user, pi) : q->common_key;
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

/* Flush a run of adjacent matches together, including those checked key by key. */
static litryn_result keep_run(builder *b, size_t end, size_t count)
{
    if (!count)
    {
        return LITRYN_OK;
    }
    const litryn_blocks *from = &b->request->previous->paragraphs;
    litryn_blocks *to = &b->result->paragraphs;
    if (end > from->count || count > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t spans = to->total[3];
    const size_t candidates = to->total[4];
    if (litryn_blocks_can_share(to, from))
    {
        TRY(litryn_blocks_share(to, from, end - count, count));
        ++b->report.work.shared_ranges;
    }
    else
    {
        TRY(litryn_blocks_copy(to, from, end - count, count));
        b->report.work.copied_paragraphs += count;
    }
    b->report.work.spans += to->total[3] - spans;
    b->report.work.candidates += to->total[4] - candidates;
    b->report.work.paragraphs += count;
    b->report.work.kept_paragraphs += count;
    return LITRYN_OK;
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
        const litryn_typography_context *context = litryn_text_context_at(&b->items, item->context);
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

/* How the keys stand to those of `previous`. */
typedef struct key_walk
{
    bool uniform;           /* One key for all, the last one's. */
    bool told;              /* Only what the paragraphs' records hold can be other, */
    litryn_edit_walk texts; /* in these alone (litryn_typesetting_report.texts). */
} key_walk;

/* Of the *count paragraphs from `pi` on that the shaping kept, the first of them its number `from`
 * then, those whose key is known to be the last one's; where that is none, the first alone if its
 * key, now asked for, is, and else none with that key in *key. */
static litryn_result keys_stand(const builder *b, key_walk *k, size_t pi, size_t from,
                                size_t *count, litryn_u64 *key)
{
    const litryn_blocks *old = &b->request->previous->paragraphs;
    if (from >= old->count || !*count || *count > old->count - from)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (k->uniform)
    {
        return LITRYN_OK;
    }
    *count = k->told && litryn_edit_walk_from(&k->texts, pi) == from
                 ? litryn_edit_walk_kept(&k->texts, from, *count)
                 : 0;
    if (*count)
    {
        return LITRYN_OK;
    }
    *key = key_of(b, pi);
    const litryn_hyphenation_paragraph *m = litryn_blocks_get(old, from);
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&b->text, pi);
    *count = m->key == *key;
    return *count && (m->logical_length != p.logical_length || m->scalar_count != p.scalar_count ||
                      m->grapheme_count != p.grapheme_count)
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : LITRYN_OK;
}

static litryn_result build(builder *b)
{
    const litryn_hyphenation_request *q = b->request;
    const litryn_typesetting_report *shaped = q->shaped;
    const litryn_hyphenation_result *old = q->previous;
    const bool keep =
        old && shaped && shaped->work.kept_paragraphs && shaped->result == b->breaks.typesetting &&
        old->generation == shaped->previous_generation && old->paragraphs.count == shaped->was;
    const size_t now = b->text.paragraph_count;
    if (b->breaks.paragraph_count != now)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    key_walk keys = {.uniform = keep && !q->paragraph_key && old->uniform &&
                                q->common_key == old->common_key,
                     .told = keep && q->paragraph_key && !old->uniform &&
                             q->shared_key == old->shared_key && shaped->told};
    if (keys.told)
    {
        keys.texts = litryn_edit_walk_of(shaped->texts, shaped->text_count);
    }
    size_t pending = 0;
    litryn_edit_walk walk =
        litryn_edit_walk_of(keep ? shaped->changes : NULL, keep ? shaped->change_count : 0);
    /* The runs it did not keep, in the shaping's numbering: the next paragraph of the last ones
     * after the last kept, and whether the last run may still grow. */
    size_t next = 0;
    bool open = false;
    for (size_t pi = 0; pi < now;)
    {
        const size_t from = keep ? litryn_edit_walk_from(&walk, pi) : SIZE_MAX;
        litryn_u64 key = 0;
        if (from == SIZE_MAX)
        {
            key = key_of(b, pi);
        }
        else
        {
            size_t count = litryn_edit_walk_kept(&walk, from, now - pi);
            TRY(keys_stand(b, &keys, pi, from, &count, &key));
            if (count)
            {
                if (from != next)
                {
                    TRY(keep_run(b, next, pending));
                    pending = 0;
                }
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
                next = from + count;
                pending += count;
                pi += count;
                open = false;
                continue;
            }
        }
        TRY(keep_run(b, next, pending));
        pending = 0;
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
        litryn_hyphenation_paragraph mark = {.key = key,
                                             .logical_length = b->paragraph.logical_length,
                                             .scalar_count = b->paragraph.scalar_count,
                                             .grapheme_count = b->paragraph.grapheme_count};
        TRY(chunk_make(b, b->result->allocator, &mark));
        const litryn_result status = litryn_blocks_append(&b->result->paragraphs, &mark);
        litryn_hyphenation_chunk_let_go(mark.chunk);
        TRY(status);
        ++pi;
    }
    TRY(keep_run(b, next, pending));
    TRY(litryn_blocks_finish(&b->result->paragraphs));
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
    litryn_text_near near = {0};
    b.items.near = &near; /* Its graphemes read their items in order. */
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_hyphenation_result),
                        (void **)&b.result));
    *b.result = (litryn_hyphenation_result){
        .allocator = allocator,
        .linebreak = request->linebreak,
        .generation = litryn_typesetting_generation(b.breaks.typesetting)};
    b.result->uniform = !request->paragraph_key;
    b.result->common_key = request->common_key;
    b.result->shared_key = request->shared_key;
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
