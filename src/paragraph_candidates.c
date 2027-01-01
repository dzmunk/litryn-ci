#include "paragraph_optimizer_internal.h"
#include "typesetting_rows.h"
#include <string.h>
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_candidates candidates;
typedef litryn_optimizer_candidate_row candidate_row;
typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

enum
{
    BLOCK = LITRYN_OPTIMIZER_CANDIDATE_BLOCK
};

litryn_result litryn_optimizer_candidates_init(candidates *c, litryn_allocator allocator)
{
    *c = (candidates){.paragraph = SIZE_MAX};
    TRY(litryn_vector_init(&c->rows, allocator, sizeof(candidate_row), _Alignof(candidate_row)));
    TRY(litryn_vector_init(&c->values, allocator, sizeof(candidate), _Alignof(candidate)));
    return litryn_vector_init(&c->blocks, allocator, 1, 1);
}

void litryn_optimizer_candidates_destroy(candidates *c)
{
    litryn_vector_destroy(&c->rows);
    litryn_vector_destroy(&c->values);
    litryn_vector_destroy(&c->blocks);
}

/* A row's records of either kind, none where it has no result. */
static const litryn_linebreak_record *breaks_of(const candidate_row *r)
{
    return r->breaks ? litryn_paragraph_records(r->breaks) : NULL;
}

static const litryn_hyphenation_record *hyphens_of(const candidate_row *r)
{
    return r->hyphens ? litryn_paragraph_records(r->hyphens) : NULL;
}

static size_t count_of(const litryn_paragraph_result *r)
{
    return r ? r->count : 0;
}

static bool row_marked(const candidate_row *r, litryn_u32 marks)
{
    return r->breaks && (r->breaks->flags & marks);
}

/* The byte past the last forced break among the row's first `count`, or before the row. */
static size_t segment_of(const candidate_row *r, size_t count)
{
    const litryn_linebreak_record *breaks = breaks_of(r);
    for (size_t i = row_marked(r, LITRYN_LINEBREAK_FORCED) ? count : 0; i > 0; --i)
    {
        if (breaks[i - 1].kind == LITRYN_LINEBREAK_MANDATORY)
        {
            return r->start + breaks[i - 1].boundary;
        }
    }
    return r->segment;
}

litryn_result litryn_optimizer_candidates_begin(builder *b, size_t paragraph)
{
    candidates *c = b->candidates;
    if (c->paragraph == paragraph)
    {
        return LITRYN_OK;
    }
    const litryn_blocks *rows = b->text.rows;
    c->paragraph = SIZE_MAX;
    c->text = litryn_typesetting_paragraph_at(&b->text, paragraph);
    c->all = c->first = c->count = 0;
    litryn_vector_clear(&c->rows);
    const size_t first = litryn_shape_rows_paragraph(rows, paragraph);
    const size_t end = litryn_shape_rows_paragraph(rows, paragraph + 1);
    TRY(litryn_vector_reserve(&c->rows, end - first));
    litryn_blocks_cursor at;
    TRY(litryn_blocks_cursor_begin(rows, first, &at));
    candidate_row next = {.start = c->text.logical_start, .segment = c->text.logical_start};
    for (size_t i = first; i < end; ++i, (void)litryn_blocks_cursor_next(&at))
    {
        const litryn_shape_row *row = litryn_blocks_cursor_get(&at);
        next.breaks = row->results[LITRYN_PARAGRAPH_BREAKS];
        next.hyphens = row->results[LITRYN_PARAGRAPH_HYPHENS];
        next.first = c->all;
        TRY(litryn_vector_append(&c->rows, &next, 1));
        c->all += count_of(next.breaks) + count_of(next.hyphens);
        next.segment = segment_of(&next, count_of(next.breaks));
        next.start += row->bytes;
    }
    /* None is made yet: what the values and the blocks held is not read again. */
    litryn_vector_clear(&c->values);
    litryn_vector_clear(&c->blocks);
    TRY(litryn_vector_reserve(&c->values, c->all));
    const size_t blocks = c->all / BLOCK + (c->all % BLOCK != 0);
    TRY(litryn_vector_reserve(&c->blocks, blocks));
    if (blocks)
    {
        memset(c->blocks.data, 0, blocks);
    }
    c->paragraph = paragraph;
    return LITRYN_OK;
}

/* The row that holds the paragraph's candidate i. */
static size_t row_of(const candidates *c, size_t i)
{
    const candidate_row *rows = c->rows.data;
    size_t low = 0;
    size_t high = c->rows.length;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (rows[middle].first <= i)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

static size_t row_end(const candidates *c, size_t row)
{
    return row + 1 < c->rows.length ? ((const candidate_row *)c->rows.data)[row + 1].first : c->all;
}

/* How many of the row's first `count` candidates are its breaks. The others are its hyphens, none
 * of which stands at a break (hyphenation.c). */
static size_t breaks_among(const candidate_row *r, size_t count)
{
    const litryn_linebreak_record *breaks = breaks_of(r);
    const litryn_hyphenation_record *hyphens = hyphens_of(r);
    size_t low = count > count_of(r->hyphens) ? count - count_of(r->hyphens) : 0;
    size_t high = count < count_of(r->breaks) ? count : count_of(r->breaks);
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (breaks[middle].boundary < hyphens[count - middle - 1].boundary)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* The penalty of a break after the run holding logical byte `at`: its formula's (math_parse.h)
 * when it is the space between two pieces of inline maths, zero otherwise. */
static litryn_u32 math_penalty(const builder *b, size_t at)
{
    const size_t i = litryn_typesetting_run_lower(&b->text, at);
    if (i == b->text.run_count)
    {
        return 0;
    }
    const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
    return r.record->math_gap && at >= r.logical_start ? r.record->math_penalty : 0;
}

/* The candidate at paragraph `text`'s break `o`, `segment` the byte past the last mandatory break
 * before it. */
static candidate base_candidate(const builder *b, const litryn_typesetting_paragraph *text,
                                size_t paragraph, const litryn_linebreak_opportunity *o,
                                size_t segment)
{
    candidate c = {.line = {.paragraph = paragraph,
                            .logical_start = segment,
                            .visible_end = o->visible_end,
                            .consumed_boundary = o->logical_boundary,
                            .end = litryn_lineflow_end_of(o)},
                   .mandatory = o->kind == LITRYN_LINEBREAK_MANDATORY,
                   .terminal = o->terminal,
                   .unsafe = o->safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE};
    c.last = c.mandatory && o->logical_boundary == text->logical_start + text->logical_length;
    const size_t scalar = litryn_typesetting_scalar_lower(&b->text, o->logical_boundary);
    if (scalar == text->first_scalar)
    {
        return c;
    }
    const litryn_typesetting_scalar before = litryn_typesetting_scalar_at(&b->text, scalar - 1);
    c.authored = before.value == 0xad;
    if (!c.mandatory)
    {
        c.hyphen_end = before.value == 0x2d || before.value == 0x2010 || before.value == 0x2013;
        c.penalty =
            before.kind == LITRYN_TEXT_ITEM_OBJECT ? math_penalty(b, before.logical_start) : 0;
    }
    return c;
}

/* The candidate at a hyphen of the word that begins at `word_start`. */
static candidate hyphen_candidate(size_t paragraph, size_t boundary, size_t word_start,
                                  size_t segment)
{
    return (candidate){.line = {.paragraph = paragraph,
                                .logical_start = segment,
                                .visible_end = boundary,
                                .consumed_boundary = boundary,
                                .end = LITRYN_LINEFLOW_SOFT_WRAP,
                                .source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION},
                       .word_start = word_start};
}

void litryn_optimizer_candidates_make(const builder *b, size_t block)
{
    candidates *c = b->candidates;
    candidate *values = c->values.data;
    const size_t from = block * BLOCK;
    const size_t end = c->all - from < BLOCK ? c->all : from + BLOCK;
    size_t row = row_of(c, from);
    for (size_t i = from; i < end; ++row)
    {
        const candidate_row *r = (const candidate_row *)c->rows.data + row;
        const litryn_linebreak_record *breaks = breaks_of(r);
        const litryn_hyphenation_record *hyphens = hyphens_of(r);
        const size_t past = row_end(c, row) < end ? row_end(c, row) : end;
        size_t base = breaks_among(r, i - r->first);
        size_t hyphen = i - r->first - base;
        size_t segment = segment_of(r, base);
        for (; i < past; ++i)
        {
            if (base == count_of(r->breaks) ||
                (hyphen < count_of(r->hyphens) && hyphens[hyphen].boundary < breaks[base].boundary))
            {
                const litryn_hyphenation_candidate h =
                    litryn_hyphenation_of(&hyphens[hyphen++], r->start);
                values[i] =
                    hyphen_candidate(c->paragraph, h.logical_boundary, h.word_start, segment);
                continue;
            }
            const litryn_linebreak_opportunity o = litryn_linebreak_of(&breaks[base++], r->start);
            values[i] = base_candidate(b, &c->text, c->paragraph, &o, segment);
            segment = values[i].mandatory ? o.logical_boundary : segment;
        }
    }
    ((unsigned char *)c->blocks.data)[block] = 1;
    c->made += end - from;
}

/* The first mandatory one of the paragraph's candidates from `at` on: its last is one. */
static size_t mandatory_from(const builder *b, size_t at)
{
    const candidates *c = b->candidates;
    const candidate_row *rows = c->rows.data;
    for (size_t row = row_of(c, at); row < c->rows.length; ++row)
    {
        const size_t end = row_marked(&rows[row], LITRYN_LINEBREAK_FORCED) ? row_end(c, row) : 0;
        for (size_t k = at > rows[row].first ? at : rows[row].first; k < end; ++k)
        {
            if (litryn_optimizer_candidate_at(b, k - c->first)->mandatory)
            {
                return k;
            }
        }
    }
    return c->all - 1;
}

/* How many of the paragraph's candidates end a line at byte `at` of its text or before it;
 * *segment: the byte past the last mandatory one of them. */
static size_t candidates_to(const builder *b, size_t at, size_t *segment)
{
    const candidates *c = b->candidates;
    const litryn_row_records breaks =
        litryn_row_records_from(&b->text, LITRYN_PARAGRAPH_BREAKS, c->paragraph, at + 1);
    const litryn_row_records hyphens =
        litryn_row_records_from(&b->text, LITRYN_PARAGRAPH_HYPHENS, c->paragraph, at + 1);
    const candidate_row *r = (const candidate_row *)c->rows.data + breaks.index -
                             litryn_shape_rows_paragraph(b->text.rows, c->paragraph);
    *segment = segment_of(r, breaks.at);
    return r->first + breaks.at + hyphens.at;
}

size_t litryn_optimizer_candidates_in(const builder *b, size_t at)
{
    size_t start;
    size_t none;
    (void)candidates_to(b, at, &start);
    return start == b->candidates->text.logical_start ? 0 : candidates_to(b, start, &none);
}

void litryn_optimizer_candidates_part(builder *b, size_t first, bool whole)
{
    candidates *c = b->candidates;
    const candidate_row *r = (const candidate_row *)c->rows.data + row_of(c, first);
    c->first = first;
    c->start = first ? segment_of(r, breaks_among(r, first - r->first)) : c->text.logical_start;
    c->whole = whole;
    c->count = (whole ? c->all : mandatory_from(b, first) + 1) - first;
}

size_t litryn_optimizer_candidates_mandatory(const builder *b, size_t i)
{
    const candidates *c = b->candidates;
    return c->whole ? mandatory_from(b, c->first + i) - c->first : c->count - 1;
}

void litryn_optimizer_candidates_forget(builder *b)
{
    candidates *c = b->candidates;
    candidate *values = c->values.data;
    const unsigned char *made = c->blocks.data;
    const size_t past = c->first + c->count;
    for (size_t block = c->first / BLOCK; block * BLOCK < past; ++block)
    {
        const size_t from = block * BLOCK > c->first ? block * BLOCK : c->first;
        const size_t end = past - block * BLOCK < BLOCK ? past : (block + 1) * BLOCK;
        for (size_t i = from; made[block] && i < end; ++i)
        {
            values[i].first_state = values[i].state_count = 0;
        }
    }
}

bool litryn_optimizer_candidates_hyphened(const builder *b, size_t first, size_t last)
{
    const candidates *c = b->candidates;
    const candidate_row *rows = c->rows.data;
    first += c->first;
    last += c->first;
    for (size_t row = row_of(c, first); row < c->rows.length && rows[row].first <= last; ++row)
    {
        const candidate_row *r = &rows[row];
        const size_t from = first > r->first ? first - r->first : 0;
        const size_t end = (last < row_end(c, row) ? last + 1 : row_end(c, row)) - r->first;
        if (count_of(r->hyphens) && end - breaks_among(r, end) > from - breaks_among(r, from))
        {
            return true;
        }
    }
    return false;
}

size_t litryn_optimizer_candidates_plain(const builder *b, size_t i)
{
    const candidates *c = b->candidates;
    const candidate_row *rows = c->rows.data;
    size_t plain = c->first + i;
    for (size_t row = row_of(c, plain) + 1; row > 0 && plain > c->first; --row)
    {
        const candidate_row *r = &rows[row - 1];
        if (count_of(r->hyphens) ||
            row_marked(r, LITRYN_LINEBREAK_FORCED | LITRYN_LINEBREAK_UNSAFE |
                              LITRYN_LINEBREAK_AUTHORED))
        {
            break;
        }
        plain = r->first;
    }
    return plain > c->first ? plain - c->first : 0;
}
