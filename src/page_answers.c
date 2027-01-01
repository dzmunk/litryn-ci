/* What the pages of a publication answer to the texts repeated on them (page_answers.h). */
#include "page_answers.h"
#include "typography_build.h"
#include <stdlib.h>
#include <string.h>

/* A heading in a table: its owner (zero in the tables of every owner's), its page, its place among
 * the headings set, and the highest place of the owner's up to and with its page's so far. */
typedef struct heading_row
{
    size_t story, page, place, last;
} heading_row;

typedef struct stopped_call
{
    litryn_authored_handle call;
    const char *words;
} stopped_call;

static litryn_u64 name_bytes(litryn_u64 h, const void *bytes, size_t length)
{
    const unsigned char *p = bytes;
    for (size_t i = 0; i < length; ++i)
    {
        h = (h ^ p[i]) * UINT64_C(1099511628211);
    }
    return h;
}

/* A question's part of a name. */
static litryn_u64 name_question(litryn_u64 h, const litryn_page_question *q)
{
    const unsigned words[] = {(unsigned)q->kind, (unsigned)q->which, q->level, q->show};
    return name_bytes(name_bytes(h, words, sizeof(words)), q->from, strlen(q->from) + 1);
}

/* An answer's part: its bytes and the NUL after them. */
static litryn_u64 name_answer(litryn_u64 h, const litryn_page_answer *a)
{
    const litryn_u64 title = a->title_at;
    return name_bytes(name_bytes(h, a->text, a->length + 1), &title, sizeof(title));
}

static bool same_question(const litryn_page_question *a, const litryn_page_question *b)
{
    return a->kind == b->kind && a->which == b->which && a->level == b->level &&
           a->show == b->show && !strcmp(a->from, b->from);
}

static bool same_answer(const litryn_page_answer *a, const litryn_page_answer *b)
{
    return a->length == b->length && a->title_at == b->title_at &&
           !memcmp(a->text, b->text, a->length);
}

litryn_result litryn_page_asked_init(litryn_page_asked *x, litryn_allocator a)
{
    litryn_held_text_init(&x->names, a);
    return litryn_vector_init(&x->rows, a, sizeof(litryn_page_exchange),
                              _Alignof(litryn_page_exchange));
}

void litryn_page_asked_destroy(litryn_page_asked *x)
{
    litryn_vector_destroy(&x->rows);
    litryn_held_text_destroy(&x->names);
}

static litryn_result asked_add(litryn_page_asked *x, const litryn_page_question *q,
                               const litryn_page_answer *a)
{
    const litryn_page_exchange *rows = x->rows.data;
    for (size_t i = 0; i < x->rows.length; ++i)
    {
        if (same_question(&rows[i].question, q))
        {
            return LITRYN_OK;
        }
    }
    litryn_page_exchange row = {.question = *q, .answer = *a};
    litryn_result r = litryn_held_text_copy(&x->names, q->from, &row.question.from);
    r = r == LITRYN_OK ? litryn_held_text_hold(&x->names, a->text, a->length, &row.answer.text) : r;
    return r == LITRYN_OK ? litryn_vector_append(&x->rows, &row, 1) : r;
}

litryn_u64 litryn_page_asked_name(const litryn_page_asked *x, litryn_u64 seed)
{
    const litryn_page_exchange *rows = x->rows.data;
    litryn_u64 h = name_bytes(UINT64_C(14695981039346656037), &seed, sizeof(seed));
    for (size_t i = 0; i < x->rows.length; ++i)
    {
        h = name_answer(name_question(h, &rows[i].question), &rows[i].answer);
    }
    return h;
}

litryn_result litryn_page_answers_init(litryn_page_answers *x, litryn_allocator a,
                                       const litryn_publishing *graph,
                                       const litryn_semantic_index *index,
                                       litryn_page_headings_fn *headings, void *user)
{
    litryn_publishing_view m;
    *x = (litryn_page_answers){0};
    litryn_result r = litryn_publishing_get(graph, &m);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *x = (litryn_page_answers){.allocator = a,
                               .graph = graph,
                               .page_count = m.page_count,
                               .story_count = m.single_story_count,
                               .sequence_count = m.sequence_count,
                               .stories = m.stories,
                               .sequences = m.sequences,
                               .index = index,
                               .headings = headings,
                               .user = user};
    litryn_held_text_init(&x->words, a);
    r = litryn_vector_init(&x->stopped, a, sizeof(stopped_call), _Alignof(stopped_call));
    r = r == LITRYN_OK ? litryn_vector_init(&x->text, a, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&x->set, a, sizeof(litryn_page_heading),
                                            _Alignof(litryn_page_heading))
                       : r;
    for (size_t level = 0; r == LITRYN_OK && level < 7; ++level)
    {
        for (size_t own = 0; r == LITRYN_OK && own < 2; ++own)
        {
            r = litryn_vector_init(&x->tables[level][own], a, sizeof(heading_row),
                                   _Alignof(heading_row));
        }
    }
    return r;
}

void litryn_page_answers_destroy(litryn_page_answers *x)
{
    litryn_held_text_destroy(&x->words);
    litryn_vector_destroy(&x->stopped);
    litryn_vector_destroy(&x->text);
    litryn_vector_destroy(&x->set);
    for (size_t level = 0; level < 7; ++level)
    {
        litryn_vector_destroy(&x->tables[level][0]);
        litryn_vector_destroy(&x->tables[level][1]);
    }
}

/* The story an id given as `from:` names: a story's own, or a paginate's text; SIZE_MAX for none.
 */
static size_t owner_named(const litryn_page_answers *x, const char *from)
{
    for (size_t i = 0; i < x->story_count; ++i)
    {
        if (!x->stories[i].own && !strcmp(x->stories[i].id, from))
        {
            return i;
        }
    }
    for (size_t i = 0; i < x->sequence_count; ++i)
    {
        if (!strcmp(x->sequences[i].id, from))
        {
            return x->sequences[i].story;
        }
    }
    return SIZE_MAX;
}

static int by_place(const heading_row *a, const heading_row *b)
{
    return a->story != b->story ? (a->story > b->story) - (a->story < b->story)
           : a->page != b->page ? (a->page > b->page) - (a->page < b->page)
                                : (a->place > b->place) - (a->place < b->place);
}

static int by_row(const void *a, const void *b)
{
    return by_place(a, b);
}

/* The headings of a level by page, and by owner first where each reads its own. */
static litryn_result table_make(litryn_page_answers *x, unsigned level, bool own)
{
    if (!x->listed)
    {
        x->set.length = 0;
        const litryn_result r = x->headings ? x->headings(x, x->user, &x->set) : LITRYN_OK;
        if (r != LITRYN_OK)
        {
            return r;
        }
        x->listed = true;
    }
    litryn_vector *table = &x->tables[level][own];
    const litryn_page_heading *set = x->set.data;
    table->length = 0;
    bool sorted = true;
    for (size_t k = 0; k < x->set.length; ++k)
    {
        if (level && set[k].level != level)
        {
            continue;
        }
        const heading_row row = {.story = own ? set[k].story : 0, .page = set[k].page, .place = k};
        const litryn_result r = litryn_vector_append(table, &row, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const heading_row *last = (const heading_row *)table->data + table->length - 1;
        sorted = sorted && (table->length < 2 || by_place(last - 1, last) < 0);
    }
    heading_row *rows = table->data;
    if (!sorted)
    {
        qsort(rows, table->length, sizeof(*rows), by_row);
    }
    for (size_t i = 0; i < table->length; ++i)
    {
        const bool on = i && rows[i - 1].story == rows[i].story;
        rows[i].last = on && rows[i - 1].last > rows[i].place ? rows[i - 1].last : rows[i].place;
    }
    x->made[level][own] = true;
    return LITRYN_OK;
}

/* The first row of a table past every one of `story` before page `page`. */
static size_t table_seek(const litryn_vector *table, size_t story, size_t page)
{
    const heading_row *rows = table->data;
    size_t lo = 0;
    size_t hi = table->length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (rows[mid].story < story || (rows[mid].story == story && rows[mid].page < page))
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* The heading the question asks for on a page, its place among those set; SIZE_MAX for none. */
static litryn_result heading_on(litryn_page_answers *x, size_t page, const litryn_page_question *q,
                                size_t *place, bool *known)
{
    size_t owner = SIZE_MAX; /* Every text owner. */
    if (q->from[0])
    {
        owner = owner_named(x, q->from);
        *known = owner != SIZE_MAX;
    }
    else
    {
        const litryn_publishing_page *p = litryn_publishing_page_definition_at(x->graph, page);
        const size_t flow = p ? litryn_publishing_page_flow(p) : SIZE_MAX;
        owner = flow < x->sequence_count ? x->sequences[flow].story : SIZE_MAX;
    }
    const bool own = owner != SIZE_MAX;
    if (!*known || q->level > 6)
    {
        return LITRYN_OK;
    }
    if (!x->made[q->level][own])
    {
        const litryn_result r = table_make(x, q->level, own);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const litryn_vector *table = &x->tables[q->level][own];
    const heading_row *rows = table->data;
    const size_t story = own ? owner : 0;
    const size_t at = table_seek(table, story, page);
    const size_t past = table_seek(table, story, page + 1);
    *place = q->which == LITRYN_PAGE_HEADING_FIRST && at < past  ? rows[at].place
             : q->which == LITRYN_PAGE_HEADING_LAST && at < past ? rows[past - 1].place
             : at && rows[at - 1].story == story                 ? rows[at - 1].last
                                                                 : SIZE_MAX;
    return LITRYN_OK;
}

litryn_result litryn_page_answers_ask(litryn_page_answers *x, const litryn_publishing *graph,
                                      size_t page, const litryn_page_question *q,
                                      litryn_page_answer *out, bool *known)
{
    *known = true;
    *out = (litryn_page_answer){.text = "", .title_at = SIZE_MAX};
    if (q->kind != LITRYN_PAGE_HEADING)
    {
        litryn_result r = LITRYN_OK;
        size_t pages = x ? x->page_count : 0;
        if (!x)
        {
            litryn_publishing_view m;
            r = litryn_publishing_get(graph, &m);
            pages = r == LITRYN_OK ? m.page_count : 0;
        }
        const size_t of = q->kind == LITRYN_PAGE_LABEL ? page : pages - 1;
        out->text = of < pages ? litryn_publishing_page_at(x ? x->graph : graph, of).label : "";
        out->length = strlen(out->text);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    else if (!x)
    {
        *known = false;
        return LITRYN_OK;
    }
    else
    {
        size_t place = SIZE_MAX;
        litryn_result r = heading_on(x, page, q, &place, known);
        const litryn_semantic_entry *entry =
            r == LITRYN_OK && *known && place != SIZE_MAX
                ? litryn_semantic_at(x->index,
                                     ((const litryn_page_heading *)x->set.data)[place].entry)
                : NULL;
        x->text.length = 0;
        if (entry)
        {
            litryn_typography_reference_parts parts;
            r = litryn_typography_reference_shown(x->index, NULL, entry, q->show, &x->text, &parts);
            out->title_at = parts.title_at;
            out->length = x->text.length;
            r = r == LITRYN_OK ? litryn_vector_append(&x->text, "", 1) : r;
            out->text = r == LITRYN_OK ? x->text.data : "";
        }
        if (r != LITRYN_OK || !*known)
        {
            return r;
        }
    }
    return x && x->asked ? asked_add(x->asked, q, out) : LITRYN_OK;
}

litryn_result litryn_page_answers_same(litryn_page_answers *x, size_t page,
                                       const litryn_page_asked *asked, bool *same)
{
    litryn_page_asked *const recorded = x->asked;
    const litryn_page_exchange *rows = asked->rows.data;
    litryn_result r = LITRYN_OK;
    *same = true;
    x->asked = NULL;
    for (size_t i = 0; r == LITRYN_OK && *same && i < asked->rows.length; ++i)
    {
        litryn_page_answer now;
        r = litryn_page_answers_ask(x, NULL, page, &rows[i].question, &now, same);
        *same = r == LITRYN_OK && *same && same_answer(&now, &rows[i].answer);
    }
    x->asked = recorded;
    return r;
}

litryn_result litryn_page_answers_name(litryn_page_answers *x, size_t page,
                                       const litryn_page_asked *asked, litryn_u64 seed,
                                       litryn_u64 *name, bool *known)
{
    litryn_page_asked *const recorded = x->asked;
    const litryn_page_exchange *rows = asked->rows.data;
    litryn_u64 h = name_bytes(UINT64_C(14695981039346656037), &seed, sizeof(seed));
    litryn_result r = LITRYN_OK;
    *known = true;
    x->asked = NULL;
    for (size_t i = 0; r == LITRYN_OK && *known && i < asked->rows.length; ++i)
    {
        litryn_page_answer now;
        r = litryn_page_answers_ask(x, NULL, page, &rows[i].question, &now, known);
        h = r == LITRYN_OK ? name_answer(name_question(h, &rows[i].question), &now) : h;
    }
    x->asked = recorded;
    *name = h;
    return r;
}

/* Where among the calls that met a limit `call` is, or belongs. */
static size_t stopped_place(const litryn_page_answers *x, litryn_authored_handle call)
{
    const stopped_call *all = x->stopped.data;
    size_t low = 0;
    size_t high = x->stopped.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const bool before = all[middle].call.index < call.index;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    return low;
}

const char *litryn_page_answers_stopped(const litryn_page_answers *x, litryn_authored_handle call)
{
    const stopped_call *all = x->stopped.data;
    const size_t at = stopped_place(x, call);
    return at < x->stopped.length && litryn_authored_handle_equal(all[at].call, call)
               ? all[at].words
               : NULL;
}

litryn_result litryn_page_answers_stop(litryn_page_answers *x, litryn_authored_handle call,
                                       const char *words)
{
    if (litryn_page_answers_stopped(x, call))
    {
        return LITRYN_OK;
    }
    stopped_call row = {.call = call};
    litryn_result r = litryn_held_text_copy(&x->words, words, &row.words);
    r = r == LITRYN_OK ? litryn_vector_reserve(&x->stopped, x->stopped.length + 1) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    stopped_call *all = x->stopped.data;
    const size_t at = stopped_place(x, call);
    memmove(all + at + 1, all + at, (x->stopped.length - at) * sizeof(*all));
    all[at] = row;
    ++x->stopped.length;
    return LITRYN_OK;
}
