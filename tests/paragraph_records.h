#ifndef LITRYN_TEST_PARAGRAPH_RECORDS_H
#define LITRYN_TEST_PARAGRAPH_RECORDS_H
#include "hyphenation.h"
#include "typesetting_rows.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The line-break opportunities and hyphenation candidates a shaping holds, as tests read them: one
 * paragraph's numbered from zero, or all the text's one after another, as flat oracles number them.
 * Tests read them only through here, so none depends on how a shaping keeps them. */

/* Fills a shaping's line breaks without word lists and takes its view then, for a fill may give it
 * other rows. */
static inline bool test_fill_breaks(const litryn_typesetting_report *shaped,
                                    litryn_typesetting_view *view)
{
    litryn_linebreak_work work;
    return litryn_linebreak_fill(shaped, NULL, NULL, NULL, &work) == LITRYN_OK &&
           litryn_typesetting_get(shaped->result, view) == LITRYN_OK;
}

/* Fills its candidates as `q` asks and takes its view then; false too where the provider's output
 * is refused. */
static inline bool test_fill_hyphens(const litryn_hyphenation_request *q,
                                     litryn_hyphenation_report *r, litryn_typesetting_view *view)
{
    return litryn_hyphenation_fill(q, r) == LITRYN_OK && r->outcome == LITRYN_HYPHENATION_READY &&
           litryn_typesetting_get(q->shaped->result, view) == LITRYN_OK;
}

/* What a stage left in row `row`, in a paragraph's first where the slot is the paragraph's; NULL
 * where it is not filled. */
static inline const litryn_paragraph_result *test_row_result(const litryn_typesetting_view *v,
                                                             litryn_paragraph_slot slot, size_t row)
{
    return ((const litryn_shape_row *)litryn_blocks_get(v->rows, row))->results[slot];
}

/* And in the first row of paragraph p: the same where two shapings share it. */
static inline const litryn_paragraph_result *test_result_in(const litryn_typesetting_view *v,
                                                            litryn_paragraph_slot slot, size_t p)
{
    return test_row_result(v, slot, litryn_shape_rows_paragraph(v->rows, p));
}

/* Whether two results have the same records, whatever they lacked or were made of. */
static inline bool test_same_records(const litryn_paragraph_result *a,
                                     const litryn_paragraph_result *b)
{
    return a->count == b->count && a->record_size == b->record_size &&
           !memcmp(litryn_paragraph_records(a), litryn_paragraph_records(b),
                   (size_t)a->count * a->record_size);
}

/* How many rows hold it: one copied where two parts of a shaping meet holds it again. */
static inline size_t test_result_holders(const litryn_typesetting_view *v,
                                         litryn_paragraph_slot slot, size_t p)
{
    const litryn_paragraph_result *r = test_result_in(v, slot, p);
    return r ? r->references : 0;
}

/* Stands before record i of paragraph p in its rows, or behind its last one. */
static inline litryn_row_records test_records_from(const litryn_typesetting_view *v,
                                                   litryn_paragraph_slot slot, size_t p, size_t i)
{
    size_t row = litryn_shape_rows_paragraph(v->rows, p);
    const size_t past = litryn_shape_rows_paragraph(v->rows, p + 1);
    litryn_row_records r = litryn_row_records_in(v->rows, slot, row, false);
    while (row + 1 < past && (!r.result || i >= r.result->count))
    {
        i -= r.result ? r.result->count : 0;
        r = litryn_row_records_in(v->rows, slot, ++row, false);
    }
    r.at = !r.result ? 0 : i < r.result->count ? i : r.result->count;
    return r;
}

/* The number in its paragraph of the record a reader stands before. */
static inline size_t test_records_passed(const litryn_typesetting_view *v,
                                         const litryn_row_records *r)
{
    size_t passed = r->at;
    const size_t p = litryn_shape_row_paragraph(v->rows, r->index);
    for (size_t row = litryn_shape_rows_paragraph(v->rows, p); row < r->index; ++row)
    {
        const litryn_paragraph_result *held = test_row_result(v, r->slot, row);
        passed += held ? held->count : 0;
    }
    return passed;
}

/* How many records a stage left in paragraph p. */
static inline size_t test_records_in(const litryn_typesetting_view *v, litryn_paragraph_slot slot,
                                     size_t p)
{
    const litryn_row_records end = test_records_from(v, slot, p, SIZE_MAX);
    return test_records_passed(v, &end);
}

/* The number through the text of paragraph p's first record; of the paragraph count, how many the
 * text has. */
static inline size_t test_records_before(const litryn_typesetting_view *v,
                                         litryn_paragraph_slot slot, size_t p)
{
    size_t count = 0;
    for (size_t i = 0; i < p; ++i)
    {
        count += test_records_in(v, slot, i);
    }
    return count;
}

/* Where the text's record i is: its paragraph and its number there. */
typedef struct test_record_place
{
    size_t paragraph, index;
} test_record_place;

static inline test_record_place test_record_find(const litryn_typesetting_view *v,
                                                 litryn_paragraph_slot slot, size_t i)
{
    size_t p = 0;
    for (; p + 1 < v->paragraph_count && i >= test_records_in(v, slot, p); ++p)
    {
        i -= test_records_in(v, slot, p);
    }
    return (test_record_place){.paragraph = p, .index = i};
}

/* Opportunity i of paragraph p, how many the text has, and its opportunity i. */
static inline litryn_linebreak_opportunity test_break_in(const litryn_typesetting_view *v, size_t p,
                                                         size_t i)
{
    litryn_row_records r = test_records_from(v, LITRYN_PARAGRAPH_BREAKS, p, i);
    litryn_linebreak_opportunity o = {.logical_boundary = SIZE_MAX};
    (void)litryn_linebreak_next(&r, &o);
    return o;
}

static inline size_t test_break_count(const litryn_typesetting_view *v)
{
    return test_records_before(v, LITRYN_PARAGRAPH_BREAKS, v->paragraph_count);
}

static inline litryn_linebreak_opportunity test_break_at(const litryn_typesetting_view *v, size_t i)
{
    const test_record_place at = test_record_find(v, LITRYN_PARAGRAPH_BREAKS, i);
    return test_break_in(v, at.paragraph, at.index);
}

/* The number in paragraph p of its first opportunity at `byte` or later, or their count, as the
 * engine finds it. */
static inline size_t test_break_lower(const litryn_typesetting_view *v, size_t p, size_t byte)
{
    const litryn_row_records r = litryn_linebreak_from(v, p, byte);
    return test_records_passed(v, &r);
}

/* The candidates of paragraph p in order, from the first whose boundary is `byte`, at most the
 * paragraph's end, or later; and the next one, false where the paragraph has no more. */
static inline litryn_row_records test_candidates_from(const litryn_typesetting_view *v, size_t p,
                                                      size_t byte)
{
    return litryn_row_records_from(v, LITRYN_PARAGRAPH_HYPHENS, p, byte);
}

static inline bool test_candidate_next(litryn_row_records *at, litryn_hyphenation_candidate *out)
{
    size_t start;
    const litryn_hyphenation_record *r = litryn_row_records_next(at, &start);
    if (r)
    {
        *out = litryn_hyphenation_of(r, start);
    }
    return r != NULL;
}

/* Candidate i of paragraph p, how many the text has, and its candidate i. */
static inline litryn_hyphenation_candidate test_candidate_in(const litryn_typesetting_view *v,
                                                             size_t p, size_t i)
{
    litryn_row_records r = test_records_from(v, LITRYN_PARAGRAPH_HYPHENS, p, i);
    litryn_hyphenation_candidate c = {.logical_boundary = SIZE_MAX};
    (void)test_candidate_next(&r, &c);
    return c;
}

static inline size_t test_candidate_count(const litryn_typesetting_view *v)
{
    return test_records_before(v, LITRYN_PARAGRAPH_HYPHENS, v->paragraph_count);
}

static inline litryn_hyphenation_candidate test_candidate_at(const litryn_typesetting_view *v,
                                                             size_t i)
{
    const test_record_place at = test_record_find(v, LITRYN_PARAGRAPH_HYPHENS, i);
    return test_candidate_in(v, at.paragraph, at.index);
}

/* A stretch of the text whose table a stage lacked; one that goes on from a row into the next is
 * one. */
typedef struct test_lack
{
    size_t start, end;
} test_lack;

/* The ith of paragraph p in the text's numbers, false for none. */
static inline bool test_lack_in(const litryn_typesetting_view *v, litryn_paragraph_slot slot,
                                size_t p, size_t i, test_lack *out)
{
    const size_t past = litryn_shape_rows_paragraph(v->rows, p + 1);
    size_t found = 0;
    for (size_t row = litryn_shape_rows_paragraph(v->rows, p); row < past; ++row)
    {
        const litryn_row_records r = litryn_row_records_in(v->rows, slot, row, false);
        for (size_t k = 0; r.result && k < r.result->lacked; ++k)
        {
            const litryn_paragraph_stretch s = litryn_paragraph_lacked(r.result)[k];
            const size_t start = r.start + s.start;
            if (found && !k && !s.start && out->end == start)
            {
                out->end += s.length;
                continue;
            }
            if (found == i + 1)
            {
                return true;
            }
            *out = (test_lack){.start = start, .end = start + s.length};
            ++found;
        }
    }
    return found == i + 1;
}

/* How many of paragraph p, and of the text. */
static inline size_t test_lacked_in(const litryn_typesetting_view *v, litryn_paragraph_slot slot,
                                    size_t p)
{
    size_t count = 0;
    for (test_lack ignored; test_lack_in(v, slot, p, count, &ignored);)
    {
        ++count;
    }
    return count;
}

static inline size_t test_lacked_count(const litryn_typesetting_view *v, litryn_paragraph_slot slot)
{
    size_t count = 0;
    for (size_t p = 0; p < v->paragraph_count; ++p)
    {
        count += test_lacked_in(v, slot, p);
    }
    return count;
}

static inline litryn_paragraph_stretch
test_lacked_at(const litryn_typesetting_view *v, litryn_paragraph_slot slot, size_t p, size_t i)
{
    test_lack s = {0};
    (void)test_lack_in(v, slot, p, i, &s);
    return (litryn_paragraph_stretch){.start = (litryn_u32)s.start,
                                      .length = (litryn_u32)(s.end - s.start)};
}

/* The first paragraph from p on that lacked a table; SIZE_MAX for none. */
static inline size_t test_lacking(const litryn_typesetting_view *v, litryn_paragraph_slot slot,
                                  size_t p)
{
    const size_t row =
        litryn_paragraph_row_lacking(v, slot, litryn_shape_rows_paragraph(v->rows, p));
    return row == SIZE_MAX ? SIZE_MAX : litryn_shape_row_paragraph(v->rows, row);
}

/* Reads the next record of both, false once either has no more: *equal, where one has another. */
typedef bool (*test_next_fn)(litryn_row_records *a, litryn_row_records *b, bool *equal);

static inline bool test_next_breaks(litryn_row_records *a, litryn_row_records *b, bool *equal)
{
    litryn_linebreak_opportunity o = {0};
    litryn_linebreak_opportunity q = {0};
    const bool more = litryn_linebreak_next(a, &o);
    *equal = litryn_linebreak_next(b, &q) == more && o.logical_boundary == q.logical_boundary &&
             o.kind == q.kind && o.safety == q.safety && o.visible_end == q.visible_end &&
             o.hard_break == q.hard_break && o.terminal == q.terminal;
    return more && *equal;
}

static inline bool test_next_hyphens(litryn_row_records *a, litryn_row_records *b, bool *equal)
{
    litryn_hyphenation_candidate c = {0};
    litryn_hyphenation_candidate d = {0};
    const bool more = test_candidate_next(a, &c);
    *equal = test_candidate_next(b, &d) == more && c.logical_boundary == d.logical_boundary &&
             c.word_start == d.word_start && c.word_length == d.word_length;
    return more && *equal;
}

/* Whether two texts' paragraphs stand at the same places with the same records and lacks in a slot,
 * whatever rows each is cut into. */
static inline bool test_results_equal(const litryn_typesetting_view *a,
                                      const litryn_typesetting_view *b, litryn_paragraph_slot slot,
                                      test_next_fn next)
{
    bool equal = a->paragraph_count == b->paragraph_count;
    for (size_t p = 0; equal && p < a->paragraph_count; ++p)
    {
        const litryn_typesetting_paragraph x = litryn_typesetting_paragraph_at(a, p);
        const litryn_typesetting_paragraph y = litryn_typesetting_paragraph_at(b, p);
        equal = x.logical_start == y.logical_start && x.logical_length == y.logical_length &&
                test_result_in(a, slot, p) && test_result_in(b, slot, p) &&
                test_lacked_in(a, slot, p) == test_lacked_in(b, slot, p);
        for (size_t i = 0; equal && i < test_lacked_in(a, slot, p); ++i)
        {
            const litryn_paragraph_stretch s = test_lacked_at(a, slot, p, i);
            const litryn_paragraph_stretch t = test_lacked_at(b, slot, p, i);
            equal = s.start == t.start && s.length == t.length;
        }
        litryn_row_records u = test_records_from(a, slot, p, 0);
        litryn_row_records w = test_records_from(b, slot, p, 0);
        while (equal && next(&u, &w, &equal))
        {
        }
    }
    return equal;
}

/* The same of line breaks, and of hyphenation candidates: apart, so that a test of the one links
 * without the other's stage. */
static inline bool test_breaks_equal(const litryn_typesetting_view *a,
                                     const litryn_typesetting_view *b)
{
    return test_results_equal(a, b, LITRYN_PARAGRAPH_BREAKS, test_next_breaks);
}

static inline bool test_hyphens_equal(const litryn_typesetting_view *a,
                                      const litryn_typesetting_view *b)
{
    return test_results_equal(a, b, LITRYN_PARAGRAPH_HYPHENS, test_next_hyphens);
}

/* A digest of all that a stage left in a shaping, the same while no one changes it. */
static inline uint64_t test_results_digest(const litryn_typesetting_view *v,
                                           litryn_paragraph_slot slot)
{
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t row = 0; row < v->rows->count; ++row)
    {
        const litryn_paragraph_result *r = test_row_result(v, slot, row);
        const unsigned char *bytes = (const unsigned char *)r;
        for (size_t i = offsetof(litryn_paragraph_result, key); r && i < r->size; ++i)
        {
            h = (h ^ bytes[i]) * UINT64_C(1099511628211);
        }
        h = (h ^ (r != NULL)) * UINT64_C(1099511628211);
    }
    return h;
}

/* A digest of that and of how many hold each result, which a fill that fails leaves alike in every
 * shaping. */
static inline uint64_t test_results_holding(const litryn_typesetting_view *v,
                                            litryn_paragraph_slot slot)
{
    uint64_t h = test_results_digest(v, slot);
    for (size_t row = 0; row < v->rows->count; ++row)
    {
        const litryn_paragraph_result *r = test_row_result(v, slot, row);
        h = (h ^ (r ? r->references : 0)) * UINT64_C(1099511628211);
    }
    return h;
}

#endif
