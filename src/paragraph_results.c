#include "typesetting_rows.h"

#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* A result of the records and, after them, either the results `held` or the stretches `lacked`,
 * the other of which is NULL. */
static litryn_result make(litryn_allocator allocator, const litryn_vector *records,
                          const litryn_vector *held, const litryn_vector *lacked,
                          litryn_paragraph_result **out)
{
    const size_t head = sizeof(litryn_paragraph_result);
    const litryn_vector *rest = held ? held : lacked;
    const size_t each = held ? sizeof(litryn_paragraph_result *) : sizeof(litryn_paragraph_stretch);
    const size_t align = held ? _Alignof(litryn_paragraph_result *) : 1;
    const size_t most = SIZE_MAX - head - (align - 1);
    if (records->length >= UINT32_MAX || rest->length >= UINT32_MAX || rest->length > most / each ||
        records->length > (most - rest->length * each) / records->element_size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t bytes = records->length * records->element_size;
    const size_t at = (head + bytes + align - 1) / align * align;
    const size_t size = at + rest->length * each;
    litryn_paragraph_result *r = NULL;
    TRY(litryn_allocate(allocator, size, _Alignof(litryn_paragraph_result), (void **)&r));
    *r = (litryn_paragraph_result){.allocator = allocator,
                                   .references = 1,
                                   .size = size,
                                   .count = (litryn_u32)records->length,
                                   .held = held ? (litryn_u32)held->length : 0,
                                   .lacked = held ? 0 : (litryn_u32)lacked->length,
                                   .record_size = (litryn_u32)records->element_size};
    if (bytes)
    {
        memcpy(r + 1, records->data, bytes);
    }
    if (rest->length)
    {
        memcpy((unsigned char *)r + at, rest->data, rest->length * each);
    }
    for (size_t i = 0; i < r->held; ++i)
    {
        litryn_paragraph_result_hold(litryn_paragraph_held(r)[i]);
    }
    *out = r;
    return LITRYN_OK;
}

litryn_result litryn_paragraph_result_make(litryn_allocator allocator, const litryn_vector *records,
                                           const litryn_vector *lacked,
                                           litryn_paragraph_result **out)
{
    return make(allocator, records, NULL, lacked, out);
}

litryn_result litryn_paragraph_result_make_on(litryn_allocator allocator,
                                              const litryn_vector *records,
                                              const litryn_vector *held,
                                              litryn_paragraph_result **out)
{
    return make(allocator, records, held, NULL, out);
}

void litryn_paragraph_result_hold(const litryn_paragraph_result *held)
{
    if (held)
    {
        ++((litryn_paragraph_result *)held)->references;
    }
}

void litryn_paragraph_result_drop(const litryn_paragraph_result *held)
{
    litryn_paragraph_result *r = (litryn_paragraph_result *)held;
    if (r && !--r->references)
    {
        for (size_t i = 0; i < r->held; ++i)
        {
            litryn_paragraph_result_drop(litryn_paragraph_held(r)[i]);
        }
        litryn_deallocate(r->allocator, r, r->size, _Alignof(litryn_paragraph_result));
    }
}

/* A fill. The rows it looks at, in order, are those with one of the flags `wanted`, whose result it
 * makes; those of the paragraphs asked, where it makes the results of other settings than theirs
 * are now; and for a stage that reads the paragraph before, those that follow another paragraph or
 * another result. */
typedef struct filling
{
    const litryn_blocks *rows;
    const litryn_paragraph_result_stage *stage;
    size_t paragraphs;
    litryn_u64 wanted;
    bool own;                     /* The slot is a paragraph's. */
    litryn_edit_walk told;        /* The paragraphs it keeps have the settings they had; */
    bool all;                     /* not told, for every one's may be others. */
    size_t flagged, asked, after; /* The next row of each kind, SIZE_MAX for none. */
    size_t paragraph, past;       /* The paragraph asked, and where its rows to look at end. */
    size_t keyed;                 /* The paragraph last asked for its key, and that. */
    litryn_u64 key;
    size_t compared;     /* The paragraph counted last. */
    litryn_blocks done;  /* The rows as they are filled, */
    size_t at;           /* and how many of `rows` it has. */
    litryn_vector again; /* Paragraphs that have other records, as changes of one for one. */
    /* Of a paragraph's slot, the paragraph made last and its result now. */
    size_t last;
    const litryn_paragraph_result *result;
    litryn_stage_count *work;
} filling;

static const litryn_paragraph_result *held_by(const litryn_blocks *rows, size_t row,
                                              litryn_paragraph_slot slot)
{
    return ((const litryn_shape_row *)litryn_blocks_get(rows, row))->results[slot];
}

/* What the settings of paragraph i say, asked for once for all of its rows. */
static litryn_u64 key_of(filling *f, size_t i)
{
    if (f->stage->key && f->keyed != i)
    {
        f->key = f->stage->key(f->stage->user, i);
        f->keyed = i;
    }
    return f->key;
}

/* The paragraph after the one asked last whose settings may be others. */
static void look_asked(filling *f)
{
    size_t i = f->paragraph + 1; /* Zero after SIZE_MAX, before the first. */
    while (!f->all && i < f->paragraphs)
    {
        const size_t passed = f->told.k;
        const size_t was = litryn_edit_walk_from(&f->told, i);
        if (was == SIZE_MAX || (f->stage->before && f->told.k != passed))
        {
            break;
        }
        i += litryn_edit_walk_kept(&f->told, was, f->paragraphs - i);
    }
    f->paragraph = i;
    f->asked = i < f->paragraphs ? litryn_shape_rows_paragraph(f->rows, i) : SIZE_MAX;
    f->past = f->asked;
}

/* Whether a result was made under other settings than its paragraph's, or is to be compared. */
static bool outdated(filling *f, size_t i, const litryn_paragraph_result *held)
{
    return held && (!f->stage->key || held->key != key_of(f, i));
}

/* Counts paragraph i where it has results to look at again: once, in however many rows. */
static void count_again(filling *f, size_t i, bool held)
{
    f->work->compared += held && f->compared != i;
    f->compared = held ? i : f->compared;
}

/* Whether the row it has come to in the paragraph asked is to be made again; then goes on. */
static bool ask(filling *f)
{
    const size_t row = f->asked;
    const size_t i = f->paragraph;
    const litryn_paragraph_result *held = held_by(f->rows, row, f->stage->slot);
    const bool again = outdated(f, i, held);
    if (row == f->past)
    {
        f->past = f->own ? row + 1 : litryn_shape_rows_paragraph(f->rows, i + 1);
        const litryn_paragraph_result *last =
            f->past - row > 1 ? held_by(f->rows, f->past - 1, f->stage->slot) : held;
        count_again(f, i, held || last);
        /* An edit keeps rows of a paragraph before it and rows after it, each part as one fill left
         * it: its two ends tell of all. */
        f->past = f->all || again || outdated(f, i, last) ? f->past : row + 1;
    }
    if (++f->asked == f->past)
    {
        look_asked(f);
    }
    return again;
}

static void look_flagged(filling *f, size_t row)
{
    f->flagged = row < f->rows->count && (f->rows->flags & f->wanted)
                     ? litryn_blocks_find_flagged(f->rows, row, f->wanted)
                     : SIZE_MAX;
}

static size_t look_next(const filling *f)
{
    const size_t row = f->flagged < f->asked ? f->flagged : f->asked;
    return f->after < row ? f->after : row;
}

static bool same_records(const litryn_paragraph_result_stage *stage,
                         const litryn_paragraph_result *x, const litryn_paragraph_result *y)
{
    return x->count == y->count && x->record_size == y->record_size && x->held == y->held &&
           !memcmp(litryn_paragraph_held(x), litryn_paragraph_held(y),
                   x->held * sizeof(litryn_paragraph_result *)) &&
           (stage->same ? stage->same(x, y)
                        : !memcmp(litryn_paragraph_records(x), litryn_paragraph_records(y),
                                  (size_t)x->count * x->record_size));
}

/* Whether two results of the same records are the same in all else. */
static bool same_otherwise(const litryn_paragraph_result *x, const litryn_paragraph_result *y)
{
    return x->key == y->key && x->flags == y->flags && x->lacked == y->lacked &&
           !memcmp(litryn_paragraph_lacked(x), litryn_paragraph_lacked(y),
                   x->lacked * sizeof(litryn_paragraph_stretch));
}

/* Makes the result of row `row`, or of paragraph i in that, as the stage does now, after the rows
 * before it: the held one stays, and the row as it is, where the two are the same. `*other`:
 * whether its records are others. */
static litryn_result remake(filling *f, size_t i, size_t row, bool *other)
{
    const litryn_paragraph_result_stage *stage = f->stage;
    const litryn_paragraph_result *held = held_by(f->rows, row, stage->slot);
    if (stage->before)
    {
        *stage->before =
            !i ? NULL
            : f->last == i - 1
                ? f->result
                : held_by(f->rows, litryn_shape_rows_paragraph(f->rows, i - 1), stage->slot);
    }
    const litryn_u64 key = key_of(f, i);
    litryn_paragraph_result *made = NULL;
    TRY(stage->make(stage->maker, f->own ? i : row, f->rows->allocator, &made));
    ++f->work->made;
    made->key = key;
    f->result = held;
    f->last = i;
    *other = !held || !same_records(stage, held, made);
    if (!*other && same_otherwise(held, made))
    {
        litryn_paragraph_result_drop(made);
        return LITRYN_OK;
    }
    litryn_shape_row changed = *(const litryn_shape_row *)litryn_blocks_get(f->rows, row);
    changed.results[stage->slot] = made;
    /* What the stages after it made of the row's last records is made of these. */
    for (unsigned k = stage->slot + 1u; *other && !f->own && k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        changed.results[k] = NULL;
    }
    litryn_result s =
        row > f->at ? litryn_blocks_share(&f->done, f->rows, f->at, row - f->at) : LITRYN_OK;
    s = s == LITRYN_OK ? litryn_blocks_append(&f->done, &changed) : s;
    f->at = row + 1;
    f->result = made; /* The row's. */
    litryn_paragraph_result_drop(made);
    return s;
}

/* Paragraph i has other records: told once for all of its rows. */
static litryn_result tell(filling *f, size_t i)
{
    const litryn_edit_range *told = f->again.data;
    return f->again.length && told[f->again.length - 1].start == i
               ? LITRYN_OK
               : litryn_vector_append(&f->again, &(litryn_edit_range){i, i + 1, 1}, 1);
}

/* The stage's shared settings as a fill leaves them, the caller's reference: the last fill's own
 * where they are the same. */
static litryn_result shared_settings(const litryn_paragraph_result_stage *stage,
                                     const litryn_paragraph_result *last, litryn_allocator a,
                                     const litryn_paragraph_result **out)
{
    const size_t size = stage->shared_count * sizeof(*stage->shared);
    *out = stage->shared_count ? last : NULL;
    if (stage->shared_count && (!last || last->count != stage->shared_count ||
                                memcmp(litryn_paragraph_records(last), stage->shared, size) != 0))
    {
        const litryn_vector words = {.data = (void *)stage->shared,
                                     .length = stage->shared_count,
                                     .element_size = sizeof(*stage->shared)};
        const litryn_vector none = {0};
        return litryn_paragraph_result_make(a, &words, &none, (litryn_paragraph_result **)out);
    }
    litryn_paragraph_result_hold(*out);
    return LITRYN_OK;
}

litryn_result litryn_paragraphs_fill(litryn_typesetting_result *text,
                                     const litryn_typesetting_report *shaped,
                                     const litryn_paragraph_result_stage *stage,
                                     litryn_vector *changes, litryn_stage_count *work)
{
    litryn_typesetting_view view;
    TRY(litryn_typesetting_get(text, &view));
    const litryn_blocks *rows = view.rows;
    const litryn_paragraph_filled last = litryn_typesetting_filled(text, stage->slot);
    litryn_paragraph_filled now = {.generation = litryn_typesetting_generation(text),
                                   .tables = stage->tables,
                                   .settings = stage->settings};
    const bool own = stage->slot < LITRYN_PARAGRAPH_OWN;
    if (stage->before && (stage->key || !own))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    changes = shaped->work.kept_paragraphs ? changes : NULL; /* Else it has nothing to tell of. */
    TRY(shared_settings(stage, last.shared, rows->allocator, &now.shared));
    filling f = {.rows = rows,
                 .stage = stage,
                 .paragraphs = view.paragraph_count,
                 .wanted = LITRYN_SHAPE_EMPTY(stage->slot) |
                           (last.tables != now.tables ? LITRYN_SHAPE_LACKING(stage->slot) : 0),
                 .own = own,
                 .told = litryn_edit_walk_of(shaped->texts, shaped->text_count),
                 .all = !now.settings || !last.settings || !shaped->told ||
                        last.generation != shaped->previous_generation || last.shared != now.shared,
                 .asked = SIZE_MAX,
                 .after = SIZE_MAX,
                 .paragraph = SIZE_MAX, /* The first is the one after it. */
                 .keyed = SIZE_MAX,
                 .compared = SIZE_MAX,
                 .last = SIZE_MAX,
                 .work = work};
    litryn_result s = litryn_vector_init(&f.again, rows->allocator, sizeof(litryn_edit_range),
                                         _Alignof(litryn_edit_range));
    s = s == LITRYN_OK ? litryn_shape_rows_init(&f.done, rows->allocator) : s;
    look_flagged(&f, 0);
    if (now.settings || last.settings)
    {
        look_asked(&f);
    }
    for (size_t row; s == LITRYN_OK && (row = look_next(&f)) < rows->count;)
    {
        const size_t i = row == f.asked ? f.paragraph : litryn_shape_row_paragraph(rows, row);
        const bool held = held_by(rows, row, stage->slot) != NULL;
        const bool asked = row == f.asked && ask(&f);
        bool other = false;
        if (asked || row == f.flagged || row == f.after)
        {
            count_again(&f, i, held);
            s = remake(&f, i, row, &other);
            s = s == LITRYN_OK && other && held && changes ? tell(&f, i) : s;
        }
        f.after = stage->before && other && i + 1 < f.paragraphs
                      ? litryn_shape_rows_paragraph(rows, i + 1)
                      : SIZE_MAX;
        if (row == f.flagged)
        {
            look_flagged(&f, row + 1);
        }
    }
    if (s == LITRYN_OK && f.at)
    {
        s = f.at < rows->count ? litryn_blocks_share(&f.done, rows, f.at, rows->count - f.at) : s;
        s = s == LITRYN_OK ? litryn_blocks_finish(&f.done) : s;
    }
    s = s == LITRYN_OK && f.again.length
            ? litryn_edit_ranges_follow(changes, f.again.data, f.again.length)
            : s;
    if (s == LITRYN_OK)
    {
        litryn_typesetting_fill(text, f.at ? &f.done : NULL, stage->slot, &now);
    }
    else
    {
        litryn_paragraph_result_drop(now.shared);
    }
    litryn_vector_destroy(&f.again);
    litryn_blocks_destroy(&f.done);
    return s;
}

size_t litryn_paragraph_row_lacking(const litryn_typesetting_view *view, litryn_paragraph_slot slot,
                                    size_t row)
{
    const litryn_u64 lacking = LITRYN_SHAPE_LACKING(slot);
    return row < view->rows->count && (view->rows->flags & lacking)
               ? litryn_blocks_find_flagged(view->rows, row, lacking)
               : SIZE_MAX;
}

bool litryn_paragraph_lacks(const litryn_typesetting_view *view, litryn_paragraph_slot slot,
                            size_t i)
{
    return litryn_paragraph_row_lacking(view, slot, litryn_shape_rows_paragraph(view->rows, i)) <
           litryn_shape_rows_paragraph(view->rows, i + 1);
}

litryn_u32 litryn_paragraph_marks(const litryn_typesetting_view *view)
{
    return (litryn_u32)(view->rows->flags >> LITRYN_SHAPE_MARK_SHIFT) &
           ((1u << LITRYN_PARAGRAPH_MARKS) - 1);
}

size_t litryn_paragraph_marked(const litryn_typesetting_view *view, size_t i, litryn_u32 marks)
{
    return i < view->paragraph_count
               ? litryn_shape_rows_flagged(view->rows, litryn_shape_rows_paragraph(view->rows, i),
                                           (litryn_u64)marks << LITRYN_SHAPE_MARK_SHIFT)
               : SIZE_MAX;
}

litryn_result litryn_paragraphs_filled(const litryn_typesetting_result *text,
                                       const litryn_paragraph_result_stage *stage, bool *filled)
{
    litryn_typesetting_view view;
    TRY(litryn_typesetting_get(text, &view));
    const bool own = stage->slot < LITRYN_PARAGRAPH_OWN;
    litryn_paragraph_result *before = NULL;
    litryn_result s = LITRYN_OK;
    size_t i = SIZE_MAX;
    *filled = true;
    for (size_t row = 0; s == LITRYN_OK && *filled && row < view.rows->count; ++row)
    {
        const litryn_shape_row *r = litryn_blocks_get(view.rows, row);
        const bool begins = r->flags & LITRYN_SHAPE_ROW_BEGINS;
        i += begins;
        if (own && !begins)
        {
            continue;
        }
        const litryn_paragraph_result *held = r->results[stage->slot];
        litryn_paragraph_result *made = NULL;
        if (stage->before)
        {
            *stage->before = before;
        }
        s = stage->make(stage->maker, own ? i : row, view.rows->allocator, &made);
        if (s == LITRYN_OK)
        {
            made->key = stage->key ? stage->key(stage->user, i) : 0;
            *filled = held && same_records(stage, held, made) && same_otherwise(held, made);
            litryn_paragraph_result_drop(before);
            before = made;
        }
    }
    litryn_paragraph_result_drop(before);
    return s;
}

/* Whether a stage's results that hold `said` were made under its settings. */
static bool says_same(const litryn_row_reads *of, const litryn_paragraph_result *said)
{
    return said && (said == of->said ||
                    (said->count == of->settings_size &&
                     !memcmp(litryn_paragraph_records(said), of->settings, of->settings_size)));
}

/* Makes the result of a row, and what the settings say where no result said it yet. */
static litryn_result make_read(litryn_row_reads *of, size_t row, litryn_allocator allocator,
                               litryn_paragraph_result **out)
{
    if (!of->said)
    {
        const litryn_vector bytes = {
            .data = (void *)of->settings, .length = of->settings_size, .element_size = 1};
        const litryn_vector none = {0};
        litryn_paragraph_result *said = NULL;
        TRY(litryn_paragraph_result_make(allocator, &bytes, &none, &said));
        of->said = said;
    }
    const litryn_vector held = {
        .data = &of->said, .length = 1, .element_size = sizeof(const litryn_paragraph_result *)};
    return of->make(of->maker, row, allocator, &held, out);
}

litryn_result litryn_row_read(const litryn_shape_row *r, size_t row, litryn_row_reads *of,
                              const litryn_paragraph_result **out)
{
    litryn_allocator allocator;
    const litryn_paragraph_result **at =
        litryn_shape_row_read(r, (litryn_row_read_stage)of->stage, &allocator);
    const litryn_paragraph_result *said = *at ? *litryn_paragraph_held(*at) : NULL;
    const bool stands = says_same(of, said);
    if (stands && !of->said)
    {
        litryn_paragraph_result_hold(said);
        of->said = said;
    }
    if (!stands || of->verify)
    {
        litryn_paragraph_result *made = NULL;
        TRY(make_read(of, row, allocator, &made));
        const bool same = stands && made->count == (*at)->count &&
                          !memcmp(litryn_paragraph_records(made), litryn_paragraph_records(*at),
                                  (size_t)made->count * made->record_size);
        litryn_paragraph_result_drop(stands ? made : *at);
        *at = stands ? *at : made;
        *out = *at;
        return stands && !same ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    *out = *at;
    return LITRYN_OK;
}

/* ---- The records of a paragraph's rows. ---- */

static void stand(litryn_row_records *r, const litryn_blocks_place *p)
{
    r->row = (const litryn_shape_row *)p->run + (p->index - p->first);
    r->index = p->index;
    r->first = p->first;
    r->end = p->first + p->count;
    r->start = p->prefix[LITRYN_SHAPE_BYTES];
    r->result = r->row->results[r->slot];
}

static const unsigned char *record_at(const litryn_paragraph_result *r, size_t i)
{
    return (const unsigned char *)litryn_paragraph_records(r) + i * r->record_size;
}

litryn_row_records litryn_row_records_from(const litryn_typesetting_view *view,
                                           litryn_paragraph_slot slot, size_t i, size_t byte)
{
    litryn_blocks_place own = {0};
    litryn_blocks_place *p = view->near ? &view->near->made : &own;
    litryn_row_records r = {.rows = view->rows, .slot = slot};
    /* The row that ends at the byte has what stands there. */
    if (byte)
    {
        litryn_blocks_place_near(view->rows, LITRYN_SHAPE_BYTES, byte - 1, p);
        stand(&r, p);
    }
    if (!byte || p->prefix[LITRYN_SHAPE_PARAGRAPHS] + (r.row->flags & LITRYN_SHAPE_ROW_BEGINS) <= i)
    {
        litryn_blocks_place_near(view->rows, LITRYN_SHAPE_PARAGRAPHS, i, p);
        stand(&r, p);
    }
    size_t low = 0;
    size_t high = r.result && byte > r.start ? r.result->count : 0;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        litryn_u32 at;
        memcpy(&at, record_at(r.result, mid), sizeof(at));
        if (r.start + at < byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    r.at = low;
    return r;
}

litryn_row_records litryn_row_records_in(const litryn_blocks *rows, litryn_paragraph_slot slot,
                                         size_t row, bool end)
{
    litryn_blocks_place p;
    litryn_blocks_place_at(rows, row, &p);
    litryn_row_records r = {.rows = rows, .slot = slot};
    stand(&r, &p);
    r.at = end && r.result ? r.result->count : 0;
    return r;
}

/* Moves to the paragraph's next row, before its records, or to the one before, behind them; false
 * where it has none. */
static bool step(litryn_row_records *r, bool on)
{
    const size_t index = on ? r->index + 1 : r->index - 1;
    if (on ? index == r->rows->count : (r->row->flags & LITRYN_SHAPE_ROW_BEGINS) != 0)
    {
        return false;
    }
    if (on ? index < r->end : r->index > r->first)
    {
        const litryn_shape_row *to = on ? r->row + 1 : r->row - 1;
        if (on && (to->flags & LITRYN_SHAPE_ROW_BEGINS))
        {
            return false;
        }
        r->start += on ? r->row->bytes : 0 - (size_t)to->bytes;
        r->row = to;
        r->index = index;
        r->result = to->results[r->slot];
    }
    else
    {
        litryn_row_records to = litryn_row_records_in(r->rows, r->slot, index, false);
        if (on && (to.row->flags & LITRYN_SHAPE_ROW_BEGINS))
        {
            return false;
        }
        *r = to;
    }
    r->at = on || !r->result ? 0 : r->result->count;
    return true;
}

const void *litryn_row_records_next(litryn_row_records *r, size_t *start)
{
    while (!r->result || r->at == r->result->count)
    {
        if (!step(r, true))
        {
            return NULL;
        }
    }
    *start = r->start;
    return record_at(r->result, r->at++);
}

const void *litryn_row_records_previous(litryn_row_records *r, size_t *start)
{
    while (!r->result || !r->at)
    {
        if (!step(r, false))
        {
            return NULL;
        }
    }
    *start = r->start;
    return record_at(r->result, --r->at);
}
