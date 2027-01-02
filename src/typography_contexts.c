/* The contexts of a typography store: runs of them between the cuts of a text, held by reference
 * (litryn_typography_store) with the records of the tables made there, and those made since the
 * last. */
#include "typography_build.h"
#include <assert.h>
#include <stddef.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

enum
{
    KINDS = LITRYN_TYPOGRAPHY_RECORD_KINDS,
    RUN_ALIGNMENT = _Alignof(max_align_t)
};

static const struct
{
    size_t size, alignment;
} record_shape[KINDS] = {
    [LITRYN_TYPOGRAPHY_TABLES] = {sizeof(litryn_table), _Alignof(litryn_table)},
    [LITRYN_TYPOGRAPHY_TABLE_PARTS] = {sizeof(litryn_table_part), _Alignof(litryn_table_part)},
    [LITRYN_TYPOGRAPHY_TABLE_COLUMNS] = {sizeof(litryn_table_column),
                                         _Alignof(litryn_table_column)},
    [LITRYN_TYPOGRAPHY_TABLE_CELLS] = {sizeof(litryn_table_cell), _Alignof(litryn_table_cell)}};

/* What was made between two cuts: immutable and counted, its contexts' records those of the stores
 * holding it, which share them, and its tables' its own. */
typedef struct litryn_typography_run
{
    litryn_allocator allocator;
    size_t references;
    size_t count, bytes;
    uint64_t flags;
    litryn_u32 level; /* The least of its contexts'. */
    size_t rows;      /* Of tables. */
    /* Of the store's first run: the text's occurrences before the cut that ended it. */
    size_t occurrences;
    const litryn_typography_tables *tables; /* After its contexts, their records after it; NULL
                                             * for none. */
    litryn_typography_context contexts[];
} litryn_typography_run;

/* A run where a store holds it: `gap` occurrences after the run before it, and `occurrences` more
 * to its end. */
typedef struct run_entry
{
    const litryn_typography_run *run;
    size_t gap, occurrences;
} run_entry;

enum
{
    SUM_CONTEXTS,
    SUM_OCCURRENCES,
    SUM_ROWS,
    SUM_BYTES
};

/* How many runs from its own a cursor walks to a context before it asks the index. */
#define STEPS 8u

/* A run's flags, folded over the runs: its contexts' decorations as they are, then what else the
 * summary tells, then whether a number of its contexts is bound to its place: it names neither the
 * run's own nor the first run's, and is not outer (litryn_typography_number_outer). */
#define RUN_COLORED ((uint64_t)1 << 32)
#define RUN_STROKED ((uint64_t)1 << 33)
#define RUN_TABLES ((uint64_t)1 << 34)
#define RUN_BOUND ((uint64_t)1 << 35)
#define RUN_FOOTNOTES ((uint64_t)1 << 36)

static litryn_block_metric entry_measure(const void *entry)
{
    const run_entry *e = entry;
    return (litryn_block_metric){.sum = {[SUM_CONTEXTS] = e->run->count,
                                         [SUM_OCCURRENCES] = e->gap + e->occurrences,
                                         [SUM_ROWS] = e->run->rows,
                                         [SUM_BYTES] = e->run->bytes},
                                 .minimum = e->run->level,
                                 .flags = e->run->flags};
}

static litryn_typography_run *counted(const litryn_typography_run *run)
{
    return (litryn_typography_run *)(uintptr_t)run;
}

static void run_drop(const litryn_typography_run *held)
{
    litryn_typography_run *run = counted(held);
    if (run && !--run->references)
    {
        litryn_deallocate(run->allocator, run, run->bytes, RUN_ALIGNMENT);
    }
}

static void entry_hold(void *entry)
{
    ++counted(((run_entry *)entry)->run)->references;
}

static void entry_let_go(void *entry)
{
    run_drop(((run_entry *)entry)->run);
}

/* What is made between two cuts, none yet. */
static litryn_result making_init(litryn_typography_store *s)
{
    for (size_t k = 0; k < KINDS; ++k)
    {
        TRY(litryn_vector_init(&s->made[k], s->allocator, record_shape[k].size,
                               record_shape[k].alignment));
    }
    return litryn_vector_init(&s->open, s->allocator, sizeof(litryn_typography_context),
                              _Alignof(litryn_typography_context));
}

static void making_destroy(litryn_typography_store *s)
{
    for (size_t k = 0; k < KINDS; ++k)
    {
        litryn_vector_destroy(&s->made[k]);
    }
    litryn_vector_destroy(&s->open);
}

litryn_result litryn_typography_contexts_init(litryn_typography_store *s)
{
    TRY(litryn_blocks_init_held(&s->runs, s->allocator, sizeof(run_entry), entry_measure,
                                entry_hold, entry_let_go));
    TRY(litryn_vector_init(&s->gradients, s->allocator, sizeof(litryn_gradient),
                           _Alignof(litryn_gradient)));
    return making_init(s);
}

void litryn_typography_contexts_destroy(litryn_typography_store *s)
{
    litryn_blocks_destroy(&s->runs);
    litryn_vector_destroy(&s->gradients);
    making_destroy(s);
}

litryn_result litryn_typography_context_append(litryn_typography_store *s,
                                               const litryn_typography_context *c)
{
    return litryn_vector_push(&s->open, c, sizeof(*c));
}

size_t litryn_typography_contexts_bytes(const litryn_typography_store *s)
{
    size_t bytes = s->runs.total[SUM_BYTES] + s->runs.count * sizeof(run_entry) +
                   s->open.capacity * s->open.element_size +
                   s->gradients.capacity * s->gradients.element_size;
    for (size_t k = 0; k < KINDS; ++k)
    {
        bytes += s->made[k].capacity * s->made[k].element_size;
    }
    return bytes;
}

size_t litryn_typography_record_count(const litryn_typography_store *s,
                                      litryn_typography_record_kind kind)
{
    return s->made[kind].length;
}

litryn_result litryn_typography_record_add(litryn_typography_store *s,
                                           litryn_typography_record_kind kind, const void *record)
{
    /* A context names a record by its number and one, in 32 bits. */
    TRY(s->made[kind].length >= UINT32_MAX - 1 ? LITRYN_ERROR_LIMIT
                                               : litryn_vector_append(&s->made[kind], record, 1));
    s->rows += kind == LITRYN_TYPOGRAPHY_TABLE_PARTS && !((const litryn_table_part *)record)->cell;
    return LITRYN_OK;
}

void *litryn_typography_record_making(litryn_typography_store *s,
                                      litryn_typography_record_kind kind, size_t at)
{
    assert(at < s->made[kind].length);
    return (unsigned char *)s->made[kind].data + at * record_shape[kind].size;
}

void litryn_typography_record_trim(litryn_typography_store *s, litryn_typography_record_kind kind,
                                   size_t count)
{
    assert(count <= s->made[kind].length && kind != LITRYN_TYPOGRAPHY_TABLE_PARTS);
    s->made[kind].length = count;
}

litryn_result litryn_typography_contexts_reserve(litryn_typography_store *s)
{
    return litryn_vector_reserve(&s->open, s->open.length + 1);
}

size_t litryn_typography_store_count(const litryn_typography_store *s)
{
    return s ? s->runs.total[SUM_CONTEXTS] + s->open.length : 0;
}

/* The cursor at run entry `e`, entry `index` of the store, its first context `first` and
 * `occurrence` occurrences before it. */
static const litryn_typography_context *stand(litryn_typography_cursor *c, const run_entry *e,
                                              size_t index, size_t first, size_t occurrence,
                                              size_t at)
{
    c->contexts = e->run->contexts;
    c->first = first;
    c->count = e->run->count;
    c->occurrence = occurrence;
    c->index = index;
    return &c->contexts[at - first];
}

const litryn_typography_context *litryn_typography_context_find(const litryn_typography_store *s,
                                                                litryn_typography_cursor *c,
                                                                size_t at)
{
    if (!s)
    {
        return NULL;
    }
    const size_t cut = s->runs.total[SUM_CONTEXTS];
    if (at >= cut)
    {
        return at - cut < s->open.length
                   ? (const litryn_typography_context *)s->open.data + (at - cut)
                   : NULL;
    }
    if (at < s->scope->count)
    {
        return &s->scope->contexts[at];
    }
    if (c->of == s)
    {
        const run_entry *e = (const run_entry *)c->beside + (c->index - c->low);
        size_t index = c->index;
        size_t first = c->first;
        size_t occurrence = c->occurrence;
        for (size_t k = 0; k < STEPS && index + 1 < c->high && at >= first + e->run->count; ++k)
        {
            first += e->run->count;
            occurrence += e->occurrences + e[1].gap;
            ++e;
            ++index;
        }
        for (size_t k = 0; k < STEPS && index > c->low && at < first; ++k)
        {
            occurrence -= e->gap + e[-1].occurrences;
            --e;
            --index;
            first -= e->run->count;
        }
        if (at - first < e->run->count)
        {
            return stand(c, e, index, first, occurrence, at);
        }
    }
    litryn_blocks_place p;
    litryn_blocks_place_of(&s->runs, SUM_CONTEXTS, at, &p);
    if (c->of != s)
    {
        *c = (litryn_typography_cursor){
            .of = s, .scope = s->scope->contexts, .enclosing = s->scope->count};
    }
    c->beside = p.run;
    c->low = p.first;
    c->high = p.first + p.count;
    const run_entry *e = (const run_entry *)p.run + (p.index - p.first);
    return stand(c, e, p.index, p.prefix[SUM_CONTEXTS], p.prefix[SUM_OCCURRENCES] + e->gap, at);
}

/* The occurrences context `at`, read by the cursor last, counts from. */
static size_t occurrences_before(const litryn_typography_store *s,
                                 const litryn_typography_cursor *c, size_t at)
{
    return c->of == s && at - c->first < c->count ? c->occurrence : 0;
}

/* The run whose contexts a cursor stands at. */
static const litryn_typography_run *run_at(const litryn_typography_cursor *c)
{
    return (const litryn_typography_run *)(const void *)((const char *)c->contexts -
                                                         offsetof(litryn_typography_run, contexts));
}

/* The records of tables made with context `at`, which the cursor read last: a table's own, or a
 * row's or cell's, so its run has them (run_new). */
static litryn_typography_tables tables_with(const litryn_typography_store *s,
                                            const litryn_typography_cursor *c, size_t at)
{
    if (at >= s->runs.total[SUM_CONTEXTS])
    {
        return (litryn_typography_tables){s->made[LITRYN_TYPOGRAPHY_TABLES].data,
                                          s->made[LITRYN_TYPOGRAPHY_TABLE_PARTS].data,
                                          s->made[LITRYN_TYPOGRAPHY_TABLE_COLUMNS].data,
                                          s->made[LITRYN_TYPOGRAPHY_TABLE_CELLS].data};
    }
    const litryn_typography_run *run = at < s->scope->count ? s->scope : run_at(c);
    return *run->tables;
}

/* The nearest context round `at`, itself among them, that was made with the table, the row or the
 * cell it stands in, as `kind` tells (litryn_typography_context.table_kind). */
static size_t table_scope(const litryn_typography_store *s, litryn_typography_cursor *c, size_t at,
                          unsigned kind)
{
    const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
    while (x->table_kind != kind || x->table_at == LITRYN_TYPOGRAPHY_TABLE_ROUND)
    {
        at = litryn_typography_parent(s, x, at);
        x = litryn_typography_context_in(s, c, at);
    }
    return at;
}

/* The row or the cell context `at` stands in, as `kind` tells, and the records it lies among. */
static const litryn_table_part *part_of(const litryn_typography_store *s,
                                        litryn_typography_cursor *c, size_t at, unsigned kind,
                                        litryn_typography_tables *in)
{
    const size_t made = table_scope(s, c, at, kind);
    const litryn_u32 number = litryn_typography_context_in(s, c, made)->table_at;
    *in = tables_with(s, c, made);
    assert(in->parts); /* As its run's flags say (RUN_TABLES). */
    return in->parts + (number - 1);
}

litryn_typography_table_place litryn_typography_table_of(const litryn_typography_store *s,
                                                         litryn_typography_cursor *c, size_t at)
{
    litryn_typography_table_place place = {0};
    const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
    if (!x || !x->table_kind)
    {
        return place;
    }
    size_t number = x->table_at;
    if (x->table_kind == 1)
    {
        place.caption = x->body == LITRYN_TYPOGRAPHY_BODY_ANY;
    }
    else
    {
        /* Text parted in a cell stands in a row, and that cell, made before it. */
        litryn_typography_cursor open = *c;
        const litryn_table_part *part = part_of(s, &open, at, x->table_kind, &place.in);
        place.cell = part->cell ? part : NULL;
        place.row = !part->cell ? part
                    : part->row != LITRYN_TYPOGRAPHY_TABLE_ROUND
                        ? place.in.parts + part->row
                        : part_of(s, &open, at, 2, &place.in);
        place.ordinal = x->table_ordinal;
        number = place.row->table;
    }
    /* No table stands inside another, so a reader that goes on in one finds it once. */
    const bool round = number == LITRYN_TYPOGRAPHY_TABLE_ROUND;
    const bool run = round && at < s->runs.total[SUM_CONTEXTS];
    if (run && at >= c->open && at < c->known)
    {
        place.table = c->table;
        place.columns = c->columns;
        return place;
    }
    litryn_typography_cursor own = {0};
    const size_t scope = round ? table_scope(s, &own, at, 1) : at;
    if (round)
    {
        number = litryn_typography_context_in(s, &own, scope)->table_at;
    }
    /* A row names its table among the records it lies among itself. */
    const litryn_typography_tables in =
        !round && place.row ? place.in : tables_with(s, round ? &own : c, scope);
    place.table = in.tables + (number - 1);
    place.columns = place.table->columns_written ? in.columns + place.table->first_column : NULL;
    if (run)
    {
        const size_t known = scope == c->open ? c->known : 0;
        c->open = scope;
        c->known = at < known ? known : at + 1;
        c->table = place.table;
        c->columns = place.columns;
    }
    return place;
}

litryn_u32 litryn_typography_table_named(litryn_typography_store *s, size_t at)
{
    const litryn_typography_context *x = litryn_typography_made(s, at);
    return x->table_kind && at < s->runs.total[SUM_CONTEXTS] ? LITRYN_TYPOGRAPHY_TABLE_ROUND
                                                             : x->table_at;
}

size_t litryn_typography_rows_before(const litryn_typography_store *s, size_t at)
{
    if (at >= s->runs.total[SUM_CONTEXTS])
    {
        return s->runs.total[SUM_ROWS];
    }
    litryn_blocks_place p;
    litryn_blocks_place_of(&s->runs, SUM_CONTEXTS, at, &p);
    return p.prefix[SUM_ROWS];
}

size_t litryn_typography_row_number(const litryn_typography_store *s, litryn_typography_cursor *c,
                                    size_t at)
{
    const litryn_typography_table_place place = litryn_typography_table_of(s, c, at);
    if (!place.row)
    {
        return 0;
    }
    size_t before = 0;
    if (place.row->table == LITRYN_TYPOGRAPHY_TABLE_ROUND)
    {
        litryn_typography_cursor own = {0};
        const size_t row = table_scope(s, &own, at, 2);
        before = litryn_typography_rows_before(s, row) -
                 litryn_typography_rows_before(s, table_scope(s, &own, row, 1));
    }
    return before + place.row->ordinal - place.table->first_row;
}

bool litryn_typography_table_own(const litryn_typography_store *s, litryn_typography_cursor *c,
                                 size_t at)
{
    const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
    if (!x || x->table_kind != 1)
    {
        return false;
    }
    const size_t outer = litryn_typography_parent(s, x, at);
    return outer == LITRYN_TYPOGRAPHY_NONE ||
           litryn_typography_context_in(s, c, outer)->table_kind != 1;
}

litryn_typography_rows litryn_typography_rows_told(const litryn_typography_store *s,
                                                   litryn_typography_cursor *c, size_t table,
                                                   size_t at)
{
    const litryn_u32 number = litryn_typography_context_in(s, c, table)->table_at;
    const litryn_table *own = tables_with(s, c, table).tables + (number - 1);
    litryn_typography_rows told = {.columns = own->columns, .footers = own->footer_rows};
    if (own->header_rows)
    {
        const size_t rows = litryn_typography_rows_before(s, at) -
                            litryn_typography_rows_before(s, table) - own->first_row;
        told.headers = rows < own->header_rows ? own->header_rows - (unsigned)rows : 0;
    }
    /* The row the last context made in it stands in, a table in that row too. */
    size_t row = table;
    for (size_t in = at - 1; in > table;)
    {
        const litryn_typography_context *x = litryn_typography_context_in(s, c, in);
        row = x->table_kind > 1 ? in : row;
        in = litryn_typography_parent(s, x, in);
    }
    if (row != table)
    {
        litryn_typography_tables in;
        const bool captioned = part_of(s, c, row, 2, &in)->captioned;
        told.held = LITRYN_TYPOGRAPHY_ROWS_ANY |
                    (captioned ? (unsigned)LITRYN_TYPOGRAPHY_ROWS_CAPTIONED : 0u);
    }
    else if (at - 1 > table)
    {
        told.held = litryn_typography_context_in(s, c, at - 1)->table_ordinal;
    }
    return told;
}

bool litryn_typography_come_same(const litryn_typography_store *s, litryn_typography_cursor *c,
                                 size_t at, const litryn_typography_store *had,
                                 litryn_typography_cursor *was, size_t was_at, size_t before)
{
    const bool table = litryn_typography_table_own(s, c, at);
    if (!table || !litryn_typography_table_own(had, was, was_at))
    {
        return table == litryn_typography_table_own(had, was, was_at);
    }
    const litryn_typography_rows a =
        litryn_typography_rows_told(s, c, at, litryn_typography_store_count(s));
    const litryn_typography_rows b = litryn_typography_rows_told(had, was, was_at, before);
    return !memcmp(&a, &b, sizeof(a));
}

litryn_flow_owner litryn_typography_owner_of(const litryn_typography_store *s,
                                             litryn_typography_cursor *c, size_t at)
{
    const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
    if (!x)
    {
        return (litryn_flow_owner){.occurrence = SIZE_MAX};
    }
    litryn_typography_number n = x->identity.occurrence;
    size_t before = occurrences_before(s, c, at);
    litryn_typography_cursor open = {0};
    for (size_t in = at; litryn_typography_number_outer(n);)
    {
        in = litryn_typography_outer(s, n, in); /* At a lesser level: the walk ends. */
        n = litryn_typography_context_in(s, &open, in)->identity.occurrence;
        before = occurrences_before(s, &open, in);
    }
    return (litryn_flow_owner){.domain = x->identity.domain,
                               .occurrence = litryn_typography_number_at(n, before),
                               .construction = x->identity.construction};
}

size_t litryn_typography_note_of(const litryn_typography_store *s, litryn_typography_cursor *c,
                                 size_t at)
{
    const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
    return x && x->note.held ? litryn_typography_number_at(x->note, occurrences_before(s, c, at))
                             : 0;
}

size_t litryn_typography_note_round(const litryn_typography_store *s, litryn_typography_cursor *c,
                                    size_t at, bool foot)
{
    if (foot && !s->open.length && !(s->runs.flags & RUN_FOOTNOTES))
    {
        return LITRYN_TYPOGRAPHY_NONE;
    }
    const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
    while (x)
    {
        /* An endnote's body is an item, one written or one with a note's number: a script's list
         * makes items that are neither. */
        if (x->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE ||
            (!foot && x->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_ITEM &&
             (x->identity.domain == LITRYN_FLOW_AUTHORED || x->note.held)))
        {
            return at;
        }
        const size_t parent = litryn_typography_parent(s, x, at);
        x = parent < at ? litryn_typography_context_in(s, c, parent) : NULL;
        at = parent;
    }
    return LITRYN_TYPOGRAPHY_NONE;
}

const litryn_typography_context *litryn_typography_made(litryn_typography_store *s, size_t at)
{
    if (at >= s->runs.total[SUM_CONTEXTS])
    {
        return litryn_typography_context_find(s, &(litryn_typography_cursor){0}, at);
    }
    if (!s->read || s->read_at != at)
    {
        s->read = litryn_typography_context_find(s, &(litryn_typography_cursor){0}, at);
        s->read_at = at;
    }
    return s->read;
}

litryn_typography_context *litryn_typography_making(litryn_typography_store *s, size_t at)
{
    const size_t cut = s->runs.total[SUM_CONTEXTS];
    assert(at >= cut && at - cut < s->open.length);
    return (litryn_typography_context *)s->open.data + (at - cut);
}

/* A number as a run holds it: whole below `scope`, which counts what the first run encloses, or
 * for none; from `from` where made since `cut`; else whole, and *bound. `one` is one where the
 * number is one more than what it names. */
static litryn_typography_number held(litryn_typography_number n, size_t one, size_t scope,
                                     size_t cut, size_t from, bool *bound)
{
    const size_t whole = n.held;
    if (whole == SIZE_MAX || whole < one || whole - one < scope)
    {
        return n;
    }
    if (whole - one < cut)
    {
        *bound = true;
        return n;
    }
    /* Modular: exact either way. */
    return (litryn_typography_number){LITRYN_TYPOGRAPHY_NUMBER_HERE + (whole - from)};
}

/* The last context of the runs before entry `before` made at `level` or less: the last made for
 * what was open at that level there. SIZE_MAX for none. */
static size_t made_last(const litryn_typography_store *s, size_t before, size_t level)
{
    const size_t i = litryn_blocks_find_previous_minimum(&s->runs, before, (uint64_t)level + 1);
    if (i == SIZE_MAX)
    {
        return i;
    }
    litryn_blocks_place p;
    litryn_blocks_place_at(&s->runs, i, &p);
    const litryn_typography_run *run = ((const run_entry *)p.run)[i - p.first].run;
    size_t k = run->count;
    while (run->contexts[k - 1].level > level)
    {
        --k;
    }
    return p.prefix[SUM_CONTEXTS] + k - 1;
}

size_t litryn_typography_outer(const litryn_typography_store *s, litryn_typography_number n,
                               size_t at)
{
    litryn_blocks_place p;
    litryn_blocks_place_of(&s->runs, SUM_CONTEXTS, at, &p);
    return made_last(s, p.index, litryn_typography_number_level(n)) -
           (n.held - LITRYN_TYPOGRAPHY_NUMBER_OUTER) % LITRYN_TYPOGRAPHY_NUMBER_LEVELS;
}

size_t litryn_typography_cursor_outer(const litryn_typography_store *s, litryn_typography_cursor *c,
                                      litryn_typography_number n, size_t at)
{
    const size_t level = litryn_typography_number_level(n);
    if (c->of != s || at - c->first >= c->count)
    {
        return litryn_typography_outer(s, n, at);
    }
    if (c->rounded != c->contexts || c->round_level != level)
    {
        c->round_last = made_last(s, c->index, level);
        c->round_level = level;
        c->rounded = c->contexts;
    }
    return c->round_last -
           (n.held - LITRYN_TYPOGRAPHY_NUMBER_OUTER) % LITRYN_TYPOGRAPHY_NUMBER_LEVELS;
}

/* A number a run's contexts named last that is of a context made before it, and that as the run
 * holds it; zero for none. */
typedef struct named_before
{
    size_t whole;
    litryn_typography_number held;
} named_before;

/* As held, of a number naming a context, for one of a run beginning at context `first` after the
 * runs so far: by the level of what is open round the run where it names what that made. */
static litryn_typography_number held_context(const litryn_typography_store *s,
                                             litryn_typography_number n, size_t one, size_t first,
                                             size_t from, named_before *named_last, bool *bound)
{
    bool before = false;
    const litryn_typography_number own = held(n, one, s->scope->count, first, from, &before);
    if (!before)
    {
        return own;
    }
    if (n.held && n.held == named_last->whole)
    {
        return named_last->held;
    }
    const size_t named = n.held - one;
    litryn_typography_cursor c = {0};
    const size_t level = litryn_typography_context_in(s, &c, named)->level;
    const size_t last = made_last(s, s->runs.count, level);
    /* What is open made its contexts together: none lies in a run after theirs. */
    if (last == SIZE_MAX || last - c.first >= c.count ||
        last - named >= LITRYN_TYPOGRAPHY_NUMBER_LEVELS ||
        level >= LITRYN_TYPOGRAPHY_NUMBER_OUTER / LITRYN_TYPOGRAPHY_NUMBER_LEVELS)
    {
        *bound = true;
        return n;
    }
    *named_last =
        (named_before){.whole = n.held,
                       .held = {LITRYN_TYPOGRAPHY_NUMBER_OUTER +
                                level * LITRYN_TYPOGRAPHY_NUMBER_LEVELS + (last - named)}};
    return named_last->held;
}

/* As held, of the occurrence context `c` was made for: one open round the run by the context it
 * made there, the last a level up. */
static litryn_typography_number held_occurrence(const litryn_typography_store *s,
                                                const litryn_typography_context *c, bool *bound)
{
    const litryn_typography_number n = c->identity.occurrence;
    bool before = false;
    const litryn_typography_number own = held(n, 0, s->scope->occurrences, s->cut, s->cut, &before);
    if (!before)
    {
        return own;
    }
    const size_t level = (size_t)c->level - 1; /* Modular: none above the first. */
    const size_t last = c->level ? made_last(s, s->runs.count, level) : SIZE_MAX;
    if (last == SIZE_MAX ||
        level >= LITRYN_TYPOGRAPHY_NUMBER_OUTER / LITRYN_TYPOGRAPHY_NUMBER_LEVELS ||
        litryn_typography_owner_of(s, &(litryn_typography_cursor){0}, last).occurrence != n.held)
    {
        *bound = true;
        return n;
    }
    return (litryn_typography_number){LITRYN_TYPOGRAPHY_NUMBER_OUTER +
                                      level * LITRYN_TYPOGRAPHY_NUMBER_LEVELS};
}

static uint64_t context_flags(const litryn_typography_context *c)
{
    return c->values->decoration | (c->values->color || c->values->overprint ? RUN_COLORED : 0) |
           (c->values->stroked ? RUN_STROKED : 0) | (c->table_kind ? RUN_TABLES : 0) |
           (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE ? RUN_FOOTNOTES : 0);
}

/* Room for `count` elements of a kind after *bytes, rounded up to where they lie: *at. */
static litryn_result laid(size_t *bytes, size_t count, size_t size, size_t alignment, size_t *at)
{
    if (*bytes > SIZE_MAX - (alignment - 1))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *at = (*bytes + alignment - 1) & ~(alignment - 1);
    if (count > (SIZE_MAX - *at) / size)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *bytes = *at + count * size;
    return LITRYN_OK;
}

/* A run of what was made since the last cut, one reference of it: its contexts, and its tables with
 * their records where it made any. */
static litryn_result run_new(const litryn_typography_store *s, litryn_typography_run **out)
{
    size_t bytes = sizeof(litryn_typography_run);
    size_t contexts;
    size_t tables = 0;
    size_t at[KINDS] = {0};
    TRY(laid(&bytes, s->open.length, sizeof(litryn_typography_context),
             _Alignof(litryn_typography_context), &contexts));
    /* A run of rows alone has parts and cells: their table is another's. */
    const bool any = s->made[LITRYN_TYPOGRAPHY_TABLES].length != 0 ||
                     s->made[LITRYN_TYPOGRAPHY_TABLE_PARTS].length != 0;
    if (any)
    {
        TRY(laid(&bytes, 1, sizeof(litryn_typography_tables), _Alignof(litryn_typography_tables),
                 &tables));
    }
    for (size_t k = 0; any && k < KINDS; ++k)
    {
        TRY(laid(&bytes, s->made[k].length, record_shape[k].size, record_shape[k].alignment,
                 &at[k]));
    }
    unsigned char *made = NULL;
    TRY(litryn_allocate(s->allocator, bytes, RUN_ALIGNMENT, (void **)&made));
    litryn_typography_run *run = (litryn_typography_run *)(void *)made;
    *run = (litryn_typography_run){.allocator = s->allocator,
                                   .references = 1,
                                   .count = s->open.length,
                                   .bytes = bytes,
                                   .level = UINT32_MAX,
                                   .rows = s->rows};
    memcpy(run->contexts, s->open.data, s->open.length * sizeof(*run->contexts));
    if (any)
    {
        for (size_t k = 0; k < KINDS; ++k)
        {
            if (s->made[k].length)
            {
                memcpy(made + at[k], s->made[k].data, s->made[k].length * record_shape[k].size);
            }
        }
        litryn_typography_tables *held = (litryn_typography_tables *)(void *)(made + tables);
        *held = (litryn_typography_tables){
            (const litryn_table *)(void *)(made + at[LITRYN_TYPOGRAPHY_TABLES]),
            (const litryn_table_part *)(void *)(made + at[LITRYN_TYPOGRAPHY_TABLE_PARTS]),
            (const litryn_table_column *)(void *)(made + at[LITRYN_TYPOGRAPHY_TABLE_COLUMNS]),
            (const litryn_table_cell *)(void *)(made + at[LITRYN_TYPOGRAPHY_TABLE_CELLS])};
        run->tables = held;
    }
    *out = run;
    return LITRYN_OK;
}

litryn_result litryn_typography_store_cut(litryn_typography_store *s, size_t occurrence)
{
    const size_t count = s->open.length;
    const size_t first = s->runs.total[SUM_CONTEXTS];
    if (!count)
    {
        s->cut = occurrence;
        return LITRYN_OK;
    }
    litryn_typography_run *run = NULL;
    TRY(run_new(s, &run));
    run->occurrences = occurrence;
    const size_t occurrences = s->scope ? s->scope->occurrences : SIZE_MAX;
    named_before named[3] = {0}; /* Parents, scopes and twins. */
    bool bound = false;
    for (size_t k = 0; k < count; ++k)
    {
        litryn_typography_context *c = &run->contexts[k];
        /* What stands in a table, a row or a cell names one made with it or open round it. */
        assert(!c->table_kind || c->table_at == LITRYN_TYPOGRAPHY_TABLE_ROUND ||
               c->table_at - 1 < s->made[c->table_kind == 1 ? LITRYN_TYPOGRAPHY_TABLES
                                                            : LITRYN_TYPOGRAPHY_TABLE_PARTS]
                                     .length);
        run->flags |= context_flags(c);
        run->level = c->level < run->level ? c->level : run->level;
        if (s->scope)
        {
            const size_t at = first + k;
            c->parent = held_context(s, c->parent, 0, first, at, &named[0], &bound);
            c->paragraph_scope =
                held_context(s, c->paragraph_scope, 0, first, at, &named[1], &bound);
            c->first_line = held_context(s, c->first_line, 1, first, at, &named[2], &bound);
            c->identity.occurrence = held_occurrence(s, c, &bound);
            c->note = held(c->note, 1, occurrences, s->cut, s->cut, &bound);
        }
    }
    run->flags |= bound ? RUN_BOUND : 0;
    /* Modular: exact either way. */
    const run_entry e = {.run = run,
                         .gap = s->cut - s->runs.total[SUM_OCCURRENCES],
                         .occurrences = occurrence - s->cut};
    const litryn_result appended = litryn_blocks_append(&s->runs, &e);
    run_drop(run); /* The store's own now, or no one's. */
    TRY(appended);
    s->scope = s->scope ? s->scope : run;
    s->cut = occurrence;
    litryn_vector_clear(&s->open);
    for (size_t k = 0; k < KINDS; ++k)
    {
        litryn_vector_clear(&s->made[k]);
    }
    s->rows = 0;
    return LITRYN_OK;
}

litryn_result litryn_typography_store_finish(litryn_typography_store *s, size_t occurrence)
{
    TRY(litryn_typography_store_cut(s, occurrence));
    TRY(litryn_blocks_finish(&s->runs));
    making_destroy(s);
    return making_init(s);
}

litryn_result litryn_typography_gradients_take(litryn_typography_store *s,
                                               const litryn_typography_store *last, size_t end,
                                               bool *refused)
{
    const size_t start = s->gradients.length;
    *refused = start > end || end > last->gradients.length;
    return *refused || start == end
               ? LITRYN_OK
               : litryn_vector_append(&s->gradients,
                                      (const litryn_gradient *)last->gradients.data + start,
                                      end - start);
}

bool litryn_typography_gradients_equal(const litryn_typography_store *a,
                                       const litryn_typography_store *b, size_t start, size_t end)
{
    if (end > a->gradients.length || end > b->gradients.length)
    {
        return false;
    }
    for (size_t i = start; i < end; ++i)
    {
        if (!litryn_gradient_equal((const litryn_gradient *)a->gradients.data + i,
                                   (const litryn_gradient *)b->gradients.data + i))
        {
            return false;
        }
    }
    return true;
}

/* The entry whose run begins at context `at`, a cut of the store's; *whole false where none does.
 * `occurrence` receives the occurrences before the entry. */
static size_t run_from(const litryn_typography_store *s, size_t at, size_t *occurrence, bool *whole)
{
    if (at == s->runs.total[SUM_CONTEXTS])
    {
        return s->runs.count;
    }
    litryn_blocks_place p;
    litryn_blocks_place_of(&s->runs, SUM_CONTEXTS, at, &p);
    *whole = *whole && p.prefix[SUM_CONTEXTS] == at;
    *occurrence = p.prefix[SUM_OCCURRENCES];
    return p.index;
}

litryn_result litryn_typography_store_share(litryn_typography_store *s,
                                            const litryn_typography_store *last,
                                            litryn_typography_cut from, litryn_typography_cut to,
                                            size_t *entries, bool *refused)
{
    const size_t now = s->runs.total[SUM_CONTEXTS];
    bool whole = !s->open.length && s->records == last->records && from.context <= to.context &&
                 from.occurrence <= to.occurrence && to.context <= last->runs.total[SUM_CONTEXTS] &&
                 litryn_blocks_can_share(&s->runs, &last->runs);
    if (!whole)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t before = 0;
    size_t unread = 0;
    const size_t first = run_from(last, from.context, &before, &whole);
    const size_t end = run_from(last, to.context, &unread, &whole);
    const bool moved = now != from.context || s->cut != from.occurrence;
    *refused = !whole || (moved && litryn_blocks_find_flagged(&last->runs, first, RUN_BOUND) < end);
    if (*refused)
    {
        return LITRYN_OK;
    }
    /* Modular from here on: exact either way. */
    if (first < end)
    {
        run_entry e = *(const run_entry *)litryn_blocks_get(&last->runs, first);
        e.gap += before - from.occurrence + s->cut - s->runs.total[SUM_OCCURRENCES];
        TRY(litryn_blocks_append(&s->runs, &e));
        s->scope = s->scope ? s->scope : e.run;
        ++*entries;
        TRY(litryn_blocks_share(&s->runs, &last->runs, first + 1, end - first - 1));
    }
    s->cut += to.occurrence - from.occurrence;
    return LITRYN_OK;
}

static litryn_typography_summary summary_of(uint64_t flags)
{
    return (litryn_typography_summary){.decorations = (litryn_u32)flags,
                                       .colored = (flags & RUN_COLORED) != 0,
                                       .stroked = (flags & RUN_STROKED) != 0,
                                       .tables = (flags & RUN_TABLES) != 0};
}

litryn_typography_summary litryn_typography_summary_of(const litryn_typography_result *result)
{
    return summary_of(result ? result->store->runs.flags : 0);
}

bool litryn_typography_summary_matches(const litryn_typography_result *result)
{
    const litryn_typography_store *s = result->store;
    uint64_t found = 0;
    litryn_typography_cursor c = {0};
    for (size_t i = 0; i < litryn_typography_store_count(s); ++i)
    {
        const litryn_typography_context *held = litryn_typography_context_in(s, &c, i);
        assert(held);
        found |= context_flags(held);
    }
    return found == (s->runs.flags & ~RUN_BOUND);
}

size_t litryn_typography_context_count(const litryn_typography_result *result)
{
    return result ? litryn_typography_store_count(result->store) : 0;
}

litryn_result litryn_typography_context_whole(const litryn_typography_store *s, size_t at,
                                              litryn_typography_context *out)
{
    litryn_typography_cursor c = {0};
    const litryn_typography_context *held = litryn_typography_context_in(s, &c, at);
    if (!held || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = *held;
    out->parent.held = litryn_typography_parent(s, held, at);
    out->paragraph_scope.held = litryn_typography_scope(s, held, at);
    out->first_line.held = litryn_typography_twin(s, held, at);
    out->identity.occurrence.held = litryn_typography_owner_of(s, &c, at).occurrence;
    out->note.held = litryn_typography_note_of(s, &c, at);
    return LITRYN_OK;
}

litryn_result litryn_typography_get_context(const litryn_typography_result *result, size_t index,
                                            litryn_typography_context *out)
{
    return result ? litryn_typography_context_whole(result->store, index, out)
                  : LITRYN_ERROR_INVALID_ARGUMENT;
}

const litryn_typography_context *
litryn_typography_context_at(const litryn_typography_result *result, size_t index)
{
    return litryn_typography_context_in(result ? result->store : NULL,
                                        &(litryn_typography_cursor){0}, index);
}

const litryn_typography_context *
litryn_typography_cap_context(const litryn_typography_result *result,
                              const litryn_publishing_paragraph *block, size_t at)
{
    const litryn_typography_context *own =
        block->cap_from_scope ? litryn_typography_context_at(result, at) : NULL;
    return own ? litryn_typography_context_at(result,
                                              litryn_typography_scope(result->store, own, at) +
                                                  block->cap_from_scope)
               : NULL;
}

/* Whether two contexts' records of one property say the same of it, whichever nodes supplied it. */
static bool supplied_same(const litryn_typography_provenance *x,
                          const litryn_typography_provenance *y)
{
    return x->owner.domain == y->owner.domain && x->property_index == y->property_index &&
           x->route == y->route && x->rank == y->rank && x->contribution == y->contribution &&
           x->parent_basis == y->parent_basis && x->baseline_origin == y->baseline_origin &&
           x->has_origin == y->has_origin;
}

bool litryn_typography_context_gives_same(const litryn_typography_context *x,
                                          const litryn_typography_context *y)
{
    litryn_typography_context own[2];
    memcpy(&own[0], x, sizeof(*x));
    memcpy(&own[1], y, sizeof(*y));
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_typography_context *c = &own[k];
        memset(&c->identity, 0, sizeof(c->identity));
        memset(&c->owner, 0, sizeof(c->owner));
        memset(&c->parent, 0, sizeof(c->parent));
        memset(&c->paragraph_scope, 0, sizeof(c->paragraph_scope));
        memset(&c->first_line, 0, sizeof(c->first_line));
        c->table_at = 0;
        c->properties = NULL;
    }
    /* By their bytes, so that no member is left out: their values are one where they are equal, and
     * padding, zero where a context is made, is copied with it. */
    const void *const bytes[2] = {&own[0], &own[1]};
    bool same = !memcmp(bytes[0], bytes[1], sizeof(own[0]));
    for (size_t p = 0;
         same && x->properties != y->properties && p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        same = supplied_same(&x->properties[p], &y->properties[p]);
    }
    return same;
}

void litryn_typography_bases(const litryn_typography_store *s, litryn_typography_cursor *c,
                             size_t at, size_t out[LITRYN_TYPOGRAPHY_PROPERTY_COUNT])
{
    unsigned char open[LITRYN_TYPOGRAPHY_PROPERTY_COUNT]; /* The properties inherited so far. */
    size_t count = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    for (size_t k = 0; k < count; ++k)
    {
        open[k] = (unsigned char)k;
        out[k] = LITRYN_TYPOGRAPHY_NONE;
    }
    /* A parent stands before its child, so each step goes down and the walk ends. */
    while (count)
    {
        const litryn_typography_context *x = litryn_typography_context_in(s, c, at);
        if (!x)
        {
            return;
        }
        const size_t parent = litryn_typography_parent(s, x, at);
        const litryn_typography_provenance *properties = x->properties;
        size_t inherited = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const unsigned char k = open[i];
            if (properties[k].route == LITRYN_TYPOGRAPHY_INHERITED)
            {
                open[inherited++] = k;
            }
            else if (properties[k].parent_basis)
            {
                out[k] = parent;
            }
        }
        if (parent >= at)
        {
            return;
        }
        count = inherited;
        at = parent;
    }
}
