/* Page numbering is a prefix over the graph's physical ranges. A range
 * owns the strings it spells. Every graph binds its own pages and frames. */
#include "chunk_driver.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <limits.h>
#include <string.h>

typedef struct page_record
{
    size_t holds, count;
    litryn_held_text text;
    page_text rows[];
} page_record;

static void hold(void *user, const void *value)
{
    (void)user;
    page_record *record = (page_record *)value;
    ++record->holds;
}

static void drop(void *user, const void *value)
{
    (void)user;
    page_record *record = (page_record *)value;
    if (!--record->holds)
    {
        const litryn_allocator allocator = record->text.allocator;
        litryn_held_text_destroy(&record->text);
        litryn_deallocate(allocator, record, sizeof(*record) + record->count * sizeof(page_text),
                          _Alignof(page_record));
    }
}

static const litryn_driver_records records = {.hold = hold, .drop = drop};

static void shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *key)
{
    (void)user;
    const page_record *r = chunk->record;
    *key = r->rows[0].number;
}

static litryn_result equal(void *user, const litryn_driver_chunk *a, const litryn_driver_chunk *b,
                           bool *same)
{
    (void)user;
    const page_record *x = a->record;
    const page_record *y = b->record;
    *same = x->count == y->count;
    for (size_t i = 0; *same && i < x->count; ++i)
    {
        *same = x->rows[i].number == y->rows[i].number && !strcmp(x->rows[i].id, y->rows[i].id) &&
                !strcmp(x->rows[i].label, y->rows[i].label);
    }
    return LITRYN_OK;
}

/* Exact reads per range. Keep the four numbers together without padding.
 * An empty stem leaves the current declaration's id in place. */
enum
{
    COUNT,
    OCCURRENCE,
    START,
    STYLE,
    FIELDS
};

typedef struct page_input
{
    unsigned field[FIELDS];
    const char *stem, *prefix;
    size_t prefix_length;
} page_input;

typedef struct numbering
{
    litryn_vector inputs;
    size_t before;
} numbering;

static litryn_result inputs(numbering *n, litryn_publishing *m)
{
    const litryn_publishing_sequence *flows = m->sequences.data;
    size_t boundary = 0;
    const char *stem = "";
    for (size_t k = 0; k < m->page_count;)
    {
        const litryn_publishing_page_view position = litryn_publishing_page_at(m, k);
        const litryn_publishing_page *p = position.definition;
        const size_t flow = p->sequence != SIZE_MAX ? p->sequence
                            : p->inserted           ? p->inserted - 1
                                                    : SIZE_MAX;
        if (flow != SIZE_MAX && (!flows || flow >= m->sequences.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_publishing_sequence *parent = flow == SIZE_MAX ? NULL : flows + flow;
        const litryn_publishing_numbering *chosen =
            p->sequence == SIZE_MAX && p->numbering.style ? &p->numbering
            : parent && parent->numbering.style           ? &parent->numbering
                                                          : &m->document_numbering;
        page_input in = {
            .field = {[COUNT] = 1,
                      [OCCURRENCE] = position.occurrence,
                      [START] = p->numbering.start,
                      [STYLE] = chosen->style ? chosen->style : LITRYN_PUBLISHING_NUMBERING_ARABIC},
            .stem = "",
            .prefix = chosen->prefix_length ? chosen->prefix : "",
            .prefix_length = chosen->prefix_length};
        if (p->sequence != SIZE_MAX)
        {
            if (!parent || !position.occurrence)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            in.field[START] = position.occurrence == 1 ? parent->numbering.start : 0;
            if (position.occurrence == 1)
            {
                const char *parts[] = {"@", parent->id, "/"};
                TRY(litryn_publish_held_join(m, parts, 3, &stem));
            }
            const litryn_publishing_geometry_range range =
                litryn_publishing_geometry_at(m, LITRYN_PUBLISHING_PAPER_GEOMETRY, k, &boundary);
            if (!range.count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            in.stem = stem;
            in.field[COUNT] = range.count;
        }
        TRY(litryn_vector_push(&n->inputs, &in, sizeof(in)));
        k += in.field[COUNT];
    }
    return LITRYN_OK;
}

enum
{
    NUMBERS,
    STEM,
    PREFIX,
    READS
};

/* Read names are slots of the numbering input, never identities of
 * authored objects. Only the exact bytes at a slot can justify taking it. */
static litryn_result read_input(void *user, litryn_u64 name, const unsigned char **bytes,
                                size_t *length, bool *known)
{
    const numbering *n = user;
    const litryn_u64 index = name / READS - 1;
    *known = index < n->inputs.length;
    if (*known)
    {
        const page_input *in = (const page_input *)n->inputs.data + index;
        const unsigned part = (unsigned)(name % READS);
        *bytes = part == NUMBERS ? (const unsigned char *)in->field
                                 : (const unsigned char *)(part == STEM ? in->stem : in->prefix);
        *length = part == NUMBERS ? sizeof(in->field)
                  : part == STEM  ? strlen(in->stem)
                                  : in->prefix_length;
    }
    return LITRYN_OK;
}

static litryn_result spell(litryn_held_text *text, const char *prefix, size_t length,
                           unsigned style, unsigned number, const char **out)
{
    const size_t capacity = litryn_counter_capacity(style, number);
    if (!capacity || length > SIZE_MAX - capacity)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *bytes = NULL;
    TRY(litryn_held_text_make(text, length + capacity - 1, &bytes));
    memcpy(bytes, prefix, length);
    if (!litryn_counter_text(style, number, bytes + length, capacity))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = bytes;
    return LITRYN_OK;
}

static litryn_result write_record(page_record *record, const page_input *in, unsigned *number)
{
    const size_t stem_length = strlen(in->stem);
    for (unsigned j = 0; j < in->field[COUNT]; ++j)
    {
        page_text *row = record->rows + j;
        /* A start belongs to the first page only. Numbers saturate at UINT_MAX. */
        const unsigned start = j ? 0 : in->field[START];
        *number = start ? start : *number < UINT_MAX ? *number + 1 : *number;
        row->number = *number;
        row->id = "";
        if (stem_length)
        {
            TRY(spell(&record->text, in->stem, stem_length, LITRYN_PUBLISHING_NUMBERING_ARABIC,
                      in->field[OCCURRENCE] + j, &row->id));
        }
        if (j && row[-1].number == *number)
        {
            row->label = row[-1].label;
        }
        else
        {
            TRY(spell(&record->text, in->prefix, in->prefix_length, in->field[STYLE], *number,
                      &row->label));
        }
    }
    return LITRYN_OK;
}

static litryn_result emit(numbering *n, litryn_driver_build *b, size_t index, unsigned *number)
{
    const page_input *in = (const page_input *)n->inputs.data + index;
    const size_t count = in->field[COUNT];
    if (count > (SIZE_MAX - sizeof(page_record)) / sizeof(page_text))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    page_record *record = NULL;
    TRY(litryn_allocate(b->allocator, sizeof(*record) + count * sizeof(page_text),
                        _Alignof(page_record), (void **)&record));
    record->holds = 1;
    record->count = count;
    litryn_held_text_init(&record->text, b->allocator);
    const size_t counts[LITRYN_DRIVER_SPACES] = {count};
    litryn_result r = write_record(record, in, number);
    if (r == LITRYN_OK)
    {
        r = litryn_driver_build_chunk(b, index + 1, counts, number);
    }
    for (unsigned part = 0; r == LITRYN_OK && part < READS; ++part)
    {
        const litryn_u64 name = ((litryn_u64)index + 1) * READS + part;
        const unsigned char *bytes = NULL;
        size_t length = 0;
        bool known = false;
        r = read_input(n, name, &bytes, &length, &known);
        if (r == LITRYN_OK)
        {
            r = known ? litryn_driver_build_read(b, name, 0, bytes, length)
                      : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    r = r == LITRYN_OK ? litryn_driver_build_record(b, record) : r;
    drop(NULL, record);
    return r;
}

static litryn_result whole(void *user, litryn_allocator allocator, litryn_driver_sequence **out)
{
    numbering *n = user;
    unsigned number = 0;
    litryn_driver_build b;
    TRY(litryn_driver_build_init_records(&b, allocator, sizeof(number), &number, &records, NULL));
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < n->inputs.length; ++i)
    {
        r = emit(n, &b, i, &number);
    }
    r = r == LITRYN_OK ? litryn_driver_build_commit(&b, out) : r;
    litryn_driver_build_destroy(&b);
    return r;
}

static litryn_result make(void *user, litryn_driver_build *b, size_t at, size_t *end, unsigned why,
                          const void *prefix, const size_t *bases, bool *made)
{
    (void)bases;
    numbering *n = user;
    unsigned number;
    memcpy(&number, prefix, sizeof(number));
    /* A longer input names the old last slot. Missing slots have unknown
     * reads and emit nothing. Verify always makes exactly the requested slot. */
    const size_t stop = *end == n->before && why != LITRYN_DRIVER_VERIFY ? n->inputs.length : *end;
    for (size_t i = at; i < stop && i < n->inputs.length; ++i)
    {
        TRY(emit(n, b, i, &number));
    }
    *made = true;
    return LITRYN_OK;
}

static litryn_result derive(collector *c, numbering *n)
{
    litryn_publishing *m = c->model;
    const litryn_driver_sequence *last = c->derive ? c->derive->pages : NULL;
    n->before = litryn_driver_sequence_count(last);
    if (!last || !n->before)
    {
        return whole(n, m->allocator, &m->page_chunks);
    }
    const litryn_u64 tail = n->before;
    const litryn_driver_change change = {.identities = &tail,
                                         .count = n->inputs.length > n->before};
    const litryn_driver_stage stage = {.user = n,
                                       .read = read_input,
                                       .make = make,
                                       .shape = shape,
                                       .equal = equal,
                                       .verify = c->derive && c->derive->verify,
                                       .cold = whole};
    litryn_driver_report report;
    TRY(litryn_driver_walk(m->allocator, last, &change, &stage, &report, &m->page_chunks));
    return report.outcome == LITRYN_DRIVER_WHOLE ? whole(n, m->allocator, &m->page_chunks)
                                                 : LITRYN_OK;
}

static litryn_result bind_pages(litryn_publishing *m, const numbering *n)
{
    if (litryn_driver_sequence_count(m->page_chunks) != n->inputs.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_page *pages = m->pages.data;
    const page_input *slots = n->inputs.data;
    litryn_driver_cursor cursor;
    TRY(litryn_driver_cursor_begin(m->page_chunks, 0, &cursor));
    size_t at = 0;
    for (size_t i = 0; i < n->inputs.length; ++i)
    {
        const page_record *record = litryn_driver_cursor_record(&cursor);
        if (!record || record->count != slots[i].field[COUNT])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < record->count;)
        {
            if (at >= m->pages.length || pages[at].run.count > record->count - j)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_page_run *range = &pages[at].run;
            range->text = record->rows + j;
            for (size_t side = 0; side < range->period; ++side)
            {
                litryn_publishing_page *p = pages + at + side;
                p->label_style = (unsigned char)slots[i].field[STYLE];
                p->label_prefix = slots[i].prefix_length;
            }
            at += range->period;
            j += range->count;
        }
        litryn_driver_cursor_next(&cursor);
    }
    return at == m->pages.length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_publish_page_text(collector *c)
{
    litryn_publishing *m = c->model;
    if (!m->page_count)
    {
        return LITRYN_OK;
    }
    numbering n = {0};
    TRY(litryn_vector_init(&n.inputs, m->allocator, sizeof(page_input), _Alignof(page_input)));
    litryn_result r = inputs(&n, m);
    r = r == LITRYN_OK ? derive(c, &n) : r;
    r = r == LITRYN_OK ? bind_pages(m, &n) : r;
    litryn_vector_destroy(&n.inputs);
    return r;
}

const litryn_driver_sequence *litryn_publishing_page_chunks_of(const litryn_publishing *p)
{
    return p ? p->page_chunks : NULL;
}

void litryn_publish_page_chunks_destroy(litryn_publishing *p)
{
    litryn_driver_sequence_drop(p->page_chunks);
}
