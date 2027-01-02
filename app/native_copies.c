/* Which result each page of a publication shows of the texts artworks repeat on it
 * (native_publication_internal.h "Copies of repeated texts"). */
#include "chunk_key_index.h"
#include "native_publication_internal.h"
#include <string.h>

/* What a page shows of one of its texts: a result of the text with number `serial`, `name` that of
 * the page's answers to what the text asks (litryn_page_asked_name); NULL while it has none for
 * this page. */
typedef struct page_copy
{
    litryn_u64 serial, name;
    litryn_story_result *result;
} page_copy;

/* A page's texts, in the graph's order. It says nothing of which page it is of. */
typedef struct page_copies
{
    litryn_allocator allocator;
    size_t holds, count;
    page_copy copies[];
} page_copies;

static void hold(void *user, const void *record)
{
    (void)user;
    ++((page_copies *)(uintptr_t)record)->holds;
}

static void drop(void *user, const void *record)
{
    (void)user;
    page_copies *page = (page_copies *)(uintptr_t)record;
    if (!--page->holds)
    {
        for (size_t k = 0; k < page->count; ++k)
        {
            litryn_story_result_release(page->copies[k].result);
        }
        litryn_deallocate(page->allocator, page, sizeof(*page) + page->count * sizeof(page_copy),
                          _Alignof(page_copies));
    }
}

/* The names of the results a page shows. */
static bool result_name(void *user, const void *record, size_t i, litryn_u64 *name)
{
    (void)user;
    const page_copies *page = record;
    for (size_t k = 0; page && k < page->count; ++k)
    {
        if (page->copies[k].result && !i--)
        {
            *name = page->copies[k].name;
            return true;
        }
    }
    return false;
}

static const litryn_driver_records records = {.hold = hold, .drop = drop, .key = result_name};

/* The pages of a graph being given their copies. */
typedef struct composing
{
    const litryn_copies_request *request;
    litryn_copies *out;
    const litryn_copies *last; /* Whose pages these are made from; NULL for none. */
    size_t last_pages;
    litryn_driver_reader reader;  /* Of its pages. */
    litryn_edit_list changes;     /* Of them, those made again, and how many stand there; */
    litryn_edit_index changed;    /* these runs' index. */
    bool *wanted;                 /* Per page, whether the publication wants it exact. */
    litryn_vector made;           /* page_copy: what was composed for these, a reference each, */
    const litryn_key_node *names; /* and by its name where in `made` it is. */
} composing;

static litryn_repeated_text *text_of(const litryn_copies *x, size_t row)
{
    return (litryn_repeated_text *)x->texts.data + ((const size_t *)x->rows.data)[row];
}

litryn_copies *litryn_copies_hold(const litryn_copies *x)
{
    litryn_copies *held = (litryn_copies *)(uintptr_t)x;
    if (held)
    {
        ++held->references;
    }
    return held;
}

void litryn_copies_release(litryn_copies *x)
{
    if (x && !--x->references)
    {
        litryn_repeated_text *texts = x->texts.data;
        for (size_t i = 0; i < x->texts.length; ++i)
        {
            litryn_story_key_destroy(&texts[i].key);
            litryn_story_result_release(texts[i].first);
        }
        litryn_vector_destroy(&x->texts);
        litryn_vector_destroy(&x->rows);
        litryn_driver_sequence_drop(x->pages.sequence);
        litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_copies));
    }
}

void litryn_copies_settle(litryn_copies *x, litryn_u64 revision)
{
    litryn_repeated_text *texts = x ? x->texts.data : NULL;
    for (size_t i = 0; x && i < x->texts.length; ++i)
    {
        /* A failure only keeps the text longer. */
        (void)litryn_story_key_settle(&texts[i].key, revision, x->allocator);
    }
}

static litryn_u64 key_hash(const litryn_story_key *key)
{
    const unsigned char *bytes = key->words.data;
    litryn_u64 h = UINT64_C(14695981039346656037) ^ key->length;
    size_t i = 0;
    for (litryn_u64 word; key->words.length - i >= sizeof(word); i += sizeof(word))
    {
        memcpy(&word, bytes + i, sizeof(word));
        h = (h ^ word) * UINT64_C(1099511628211);
        h ^= h >> 32;
    }
    for (; i < key->words.length; ++i)
    {
        h = (h ^ bytes[i]) * UINT64_C(1099511628211);
    }
    return h;
}

bool litryn_copies_known(const litryn_copies *x, const litryn_story_key *key)
{
    const litryn_repeated_text *texts = x ? x->texts.data : NULL;
    const litryn_u64 hash = key_hash(key);
    for (size_t k = 0; x && k < x->texts.length; ++k)
    {
        if (texts[k].hash == hash && texts[k].first && litryn_story_key_equal(&texts[k].key, key))
        {
            return true;
        }
    }
    return false;
}

/* A prior row in this graph for this written story with these inputs, else SIZE_MAX. */
static size_t text_before(const litryn_copies *x, const litryn_repeated_text *text)
{
    const litryn_repeated_text *texts = x->texts.data;
    for (size_t k = x->texts.length; k-- > 0;)
    {
        if (texts[k].hash == text->hash && texts[k].written == text->written &&
            litryn_story_key_equal(&texts[k].key, &text->key))
        {
            return k;
        }
    }
    return SIZE_MAX;
}

/* The text is one of `from[k]`'s that this graph has not met yet, made from the same, the pages it
 * refers to where they were: it takes that one's number, what its results read and the first of
 * them. The search goes on from `next`: the texts mostly keep their order. */
static litryn_result text_follow(const litryn_copies *x, litryn_repeated_text *text,
                                 const litryn_copies_request *r, size_t k, size_t *next,
                                 bool *follows)
{
    const litryn_copies *from = r->from[k];
    const litryn_repeated_text *kept = from ? from->texts.data : NULL;
    const litryn_repeated_text *met = x->texts.data;
    const size_t count = from ? from->texts.length : 0;
    for (size_t n = 0; n < count; ++n)
    {
        const litryn_repeated_text *was = &kept[(*next + n) % count];
        bool stands = was->hash == text->hash && was->first &&
                      litryn_story_reads_stand(&was->key, litryn_story_state_inputs(r->left[k]),
                                               litryn_story_state_inputs(r->now), r->same[k]) &&
                      litryn_story_key_equal(&was->key, &text->key) &&
                      litryn_native_publication_reads_hold(r->pages, &was->first->reads);
        for (size_t i = 0; stands && i < x->texts.length; ++i)
        {
            stands = met[i].serial != was->serial;
        }
        if (stands)
        {
            TRY(litryn_story_key_read(&text->key, &was->key));
            text->serial = was->serial;
            text->first = was->first;
            ++text->first->references;
            *next = (*next + n + 1) % count;
            *follows = true;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The text of the graph's instance row `row`, whose first copy is `story`. */
static litryn_result row_add(composing *c, size_t row, size_t story, size_t next[3])
{
    const litryn_copies_request *r = c->request;
    litryn_copies *x = c->out;
    if (row != x->rows.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_repeated_text text = {
        .written = litryn_publishing_story_at(r->graph->order, story).written, .page = SIZE_MAX};
    litryn_result made = litryn_native_publication_story_key(
        r->publication, r->graph, story, &r->texts[story].stand, x->allocator, &text.key);
    text.hash = made == LITRYN_OK ? key_hash(&text.key) : 0;
    size_t at = made == LITRYN_OK ? text_before(x, &text) : 0;
    made = made == LITRYN_OK && at == SIZE_MAX
               ? litryn_vector_reserve(&x->texts, x->texts.length + 1)
               : made;
    if (made != LITRYN_OK || at != SIZE_MAX)
    {
        litryn_story_key_destroy(&text.key);
        return made == LITRYN_OK ? litryn_vector_append(&x->rows, &at, 1) : made;
    }
    bool follows = false;
    for (size_t k = 0; made == LITRYN_OK && !follows && k < 3; ++k)
    {
        made = text_follow(x, &text, r, k, &next[k], &follows);
    }
    text.serial = follows ? text.serial : ++*r->serials;
    at = x->texts.length;
    /* Room was made for it: it is the copies' from here on. */
    ((litryn_repeated_text *)x->texts.data)[x->texts.length++] = text;
    return made == LITRYN_OK ? litryn_vector_append(&x->rows, &at, 1) : made;
}

static litryn_result texts_make(composing *c)
{
    const litryn_publishing_view *graph = c->request->graph;
    size_t next[3] = {0};
    TRY(litryn_vector_reserve_exact(&c->out->rows, graph->instance_count));
    for (size_t run = 0; run < graph->copy_run_count; ++run)
    {
        const litryn_publishing_copy_run *of = &graph->copy_runs[run];
        for (size_t k = 0; k < of->instances; ++k)
        {
            TRY(row_add(c, of->instance + k, graph->single_story_count + of->copy + k, next));
        }
    }
    return c->out->rows.length == graph->instance_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Which pages the request wants exact (litryn_native_publication_request.demand). */
static litryn_result wanted_make(composing *c)
{
    const litryn_native_publication_request *q = c->request->publication;
    const size_t pages = c->request->graph->page_count;
    if (!pages)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(c->request->scratch, pages * sizeof(bool), _Alignof(bool),
                        (void **)&c->wanted));
    for (size_t p = 0; p < pages; ++p)
    {
        c->wanted[p] = !q->demand.some || litryn_page_spans_hold(q->demand.built, p);
    }
    const size_t *shared = q->demand.some ? q->shared->data : NULL;
    for (size_t k = 0; shared && k < q->shared->length; ++k)
    {
        if (shared[k] < pages)
        {
            c->wanted[shared[k]] = true;
        }
    }
    return LITRYN_OK;
}

/* Whether page `page` holds no result: it is not wanted, and not one the publication keeps. */
static bool lets_go(const composing *c, size_t page)
{
    const litryn_page_demand *demand = &c->request->publication->demand;
    return !c->wanted[page] && demand->some && !litryn_page_spans_hold(demand->kept, page);
}

/* Whether a result of a text shows what page `page` would: it answers all it asked as it was
 * answered, and the pages it refers to still are where they were. */
static litryn_result result_stands(const composing *c, const litryn_story_result *result,
                                   size_t page, bool *stands)
{
    TRY(litryn_page_answers_same(c->request->answers, page, &result->asked, stands));
    *stands = *stands && litryn_native_publication_reads_hold(c->request->pages, &result->reads);
    return LITRYN_OK;
}

/* A search for a result of text `serial` for page `page`, `name` its answers'. */
typedef struct result_search
{
    const composing *c;
    litryn_u64 serial, name;
    size_t page;
    litryn_story_result *found;
    litryn_result status;
} result_search;

static bool copy_accept(result_search *s, const page_copy *copy)
{
    bool stands = copy->result && copy->serial == s->serial && copy->name == s->name;
    if (stands)
    {
        s->status = result_stands(s->c, copy->result, s->page, &stands);
        s->found = s->status == LITRYN_OK && stands ? copy->result : NULL;
    }
    return s->found || s->status != LITRYN_OK;
}

static bool page_accept(void *user, size_t i, const void *record)
{
    (void)i;
    result_search *s = user;
    const page_copies *page = record;
    bool done = false;
    for (size_t k = 0; !done && k < page->count; ++k)
    {
        done = copy_accept(s, &page->copies[k]);
    }
    return done;
}

/* What page `page` shows of the text, its story `story`: a result that stands for it, of the page
 * that stood in its place in the last sequence (`near`, SIZE_MAX for none), then any of that
 * sequence. Only where the page is wanted exact is one looked for further and, last of all,
 * composed: another shows what it did, pending, so that a letter typed in a header does not paint
 * each page again, and one the publication does not keep is given none. The first result of a text
 * is composed at once: what the text asks of a page is known from it, and what is wrong with the
 * text is told. */
static litryn_result copy_make(composing *c, litryn_repeated_text *text, size_t story, size_t page,
                               size_t near, page_copy *out)
{
    const litryn_copies_request *r = c->request;
    const bool wants = c->wanted[page] || !text->first || text->page == page;
    result_search search = {.c = c, .serial = text->serial, .page = page};
    bool known = text->first != NULL;
    *out = (page_copy){.serial = text->serial};
    if (known && !wants && lets_go(c, page))
    {
        return LITRYN_OK;
    }
    if (known)
    {
        TRY(litryn_page_answers_name(r->answers, page, &text->first->asked, text->serial,
                                     &search.name, &known));
    }
    for (size_t k = 0; known && !search.found && k < 3; ++k)
    {
        const litryn_copies *from = r->from[k];
        if (from && (wants || from == c->last))
        {
            (void)litryn_driver_sequence_lookup(from->pages.sequence, search.name,
                                                from == c->last ? near : page, page_accept,
                                                &search);
            TRY(search.status);
        }
    }
    litryn_key_cursor named = {0};
    if (known && wants && !search.found)
    {
        litryn_key_cursor_seek(c->names, (litryn_key_pair){search.name, 0}, &named);
    }
    for (const litryn_key_pair *at = litryn_key_cursor_get(&named);
         at && at->key == search.name && !search.found; at = litryn_key_cursor_get(&named))
    {
        (void)copy_accept(&search, (const page_copy *)c->made.data + at->label);
        TRY(search.status);
        litryn_key_cursor_next(&named);
    }
    if (search.found)
    {
        out->name = search.name;
        out->result = search.found;
        ++out->result->references;
        return LITRYN_OK;
    }
    if (!wants)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(&c->made, c->made.length + 1));
    TRY(r->make(r->user, story, &out->result));
    /* The page's answers to what the text's first result asked: any other result of it is found by
     * the same. */
    out->name = known ? search.name : litryn_page_asked_name(&out->result->asked, text->serial);
    TRY(litryn_story_key_read(&text->key, &out->result->evaluation.key));
    if (!text->first)
    {
        text->first = out->result;
        ++text->first->references;
        text->page = page;
    }
    ++out->result->references;
    TRY(litryn_vector_append(&c->made, out, 1));
    const litryn_key_op named_here = {{out->name, c->made.length - 1}, true};
    const litryn_key_node *names = NULL;
    TRY(litryn_key_tree_apply(c->request->scratch, c->request->scratch, c->names, &named_here, 1,
                              &names));
    litryn_key_tree_drop(c->request->scratch, c->names);
    c->names = names;
    return LITRYN_OK;
}

/* The page of the last sequence in whose place page `page` stands; SIZE_MAX for none. */
static size_t page_stood(const composing *c, size_t page)
{
    size_t places[2] = {SIZE_MAX, SIZE_MAX};
    if (c->last_pages)
    {
        litryn_edit_index_places(&c->changed, page, places);
    }
    return places[0] != SIZE_MAX ? places[0] : places[1];
}

/* What page `page` shows of its texts. */
static litryn_result page_make(composing *c, size_t page, page_copies **out)
{
    const litryn_publishing_view *graph = c->request->graph;
    const litryn_publishing_page_view at = litryn_publishing_page_at(graph->order, page);
    if (!at.definition || at.first_instance > c->out->rows.length ||
        at.instance_count > c->out->rows.length - at.first_instance ||
        at.instance_count > (SIZE_MAX - sizeof(page_copies)) / sizeof(page_copy))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = c->out->allocator;
    page_copies *record = NULL;
    const size_t bytes = sizeof(*record) + at.instance_count * sizeof(page_copy);
    TRY(litryn_allocate(a, bytes, _Alignof(page_copies), (void **)&record));
    memset(record, 0, bytes);
    *record = (page_copies){.allocator = a, .holds = 1, .count = at.instance_count};
    const size_t near = page_stood(c, page);
    const page_copies *was =
        near != SIZE_MAX ? litryn_driver_record_at(c->last->pages.sequence, &c->reader, near)
                         : NULL;
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < record->count; ++k)
    {
        litryn_repeated_text *text = text_of(c->out, at.first_instance + k);
        page_copy *copy = &record->copies[k];
        if (was && k < was->count && was->copies[k].serial == text->serial &&
            !was->copies[k].result && !c->wanted[page])
        {
            *copy = was->copies[k]; /* Still pending. */
        }
        else
        {
            r = copy_make(c, text, graph->single_story_count + at.first_copy + k, page, near, copy);
        }
    }
    if (r != LITRYN_OK)
    {
        drop(NULL, record);
        return r;
    }
    *out = record;
    return LITRYN_OK;
}

static litryn_result pages_make(void *user, litryn_row_writer *writer, size_t first, size_t length,
                                const void *prefix)
{
    (void)prefix;
    for (size_t page = first; page < first + length; ++page)
    {
        page_copies *record = NULL;
        TRY(page_make(user, page, &record));
        const litryn_result r =
            litryn_row_emit(writer, record, (const size_t[LITRYN_DRIVER_SPACES]){1}, 0, NULL);
        drop(NULL, record);
        TRY(r);
    }
    return LITRYN_OK;
}

/* Whether page `near` of the last sequence shows what page `page` shows now. */
static litryn_result page_stands(void *user, size_t near, size_t page, bool *stands)
{
    composing *c = user;
    const litryn_publishing_page_view at =
        litryn_publishing_page_at(c->request->graph->order, page);
    const page_copies *was = litryn_driver_record_at(c->last->pages.sequence, &c->reader, near);
    *stands = at.definition && was && was->count == at.instance_count;
    for (size_t k = 0; *stands && k < at.instance_count; ++k)
    {
        const page_copy *copy = &was->copies[k];
        *stands = copy->serial == text_of(c->out, at.first_instance + k)->serial;
        if (*stands && copy->result)
        {
            *stands = !lets_go(c, page);
            TRY(*stands ? result_stands(c, copy->result, page, stands) : LITRYN_OK);
        }
        else if (*stands)
        {
            *stands = !c->wanted[page];
        }
    }
    return LITRYN_OK;
}

static void page_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const page_copies *page = chunk->record;
    litryn_u64 h = UINT64_C(14695981039346656037);
    for (size_t k = 0; k < page->count; ++k)
    {
        h = (h ^ page->copies[k].serial) * UINT64_C(1099511628211);
        h = (h ^ page->copies[k].name) * UINT64_C(1099511628211);
    }
    *shape = h;
}

static litryn_result page_equal(void *user, const litryn_driver_chunk *a,
                                const litryn_driver_chunk *b, bool *same)
{
    (void)user;
    const page_copies *x = a->record;
    const page_copies *y = b->record;
    *same = x->count == y->count;
    for (size_t k = 0; *same && k < x->count; ++k)
    {
        *same = x->copies[k].serial == y->copies[k].serial &&
                x->copies[k].result == y->copies[k].result;
    }
    return LITRYN_OK;
}

static litryn_result pages_build(composing *c)
{
    const litryn_rows *last = c->last_pages ? &c->last->pages : NULL;
    const size_t pages = c->request->graph->page_count;
    TRY(litryn_edit_list_init(&c->changes, c->request->scratch));
    if (last)
    {
        const litryn_row_matcher matcher = {.user = c, .stands = page_stands};
        TRY(litryn_rows_match(&matcher, c->last_pages, pages, &c->changes.ranges));
        TRY(litryn_edit_list_settle(&c->changes, c->last_pages, pages, &c->changed));
    }
    const litryn_row_stage stage = {
        .scratch = c->request->scratch,
        .store = c->out->allocator,
        .count = pages,
        .records = &records,
        .stage = {.user = c,
                  .shape = page_shape,
                  .equal = page_equal,
                  .verify = c->request->publication->pages == LITRYN_PUBLICATION_REUSE_VERIFY},
        .make = pages_make};
    litryn_stage_count work = {0}; /* Not told: a copy's work is that of the results it makes. */
    return litryn_rows_build(&stage, last, c->changes.ranges.data, c->changes.ranges.length, NULL,
                             &work, &c->out->pages);
}

litryn_result litryn_copies_compose(const litryn_copies_request *request, litryn_copies **out)
{
    const litryn_allocator a = request->allocator;
    litryn_copies *x = NULL;
    TRY(litryn_allocate(a, sizeof(*x), _Alignof(litryn_copies), (void **)&x));
    *x = (litryn_copies){.allocator = a, .references = 1};
    composing c = {.request = request, .out = x};
    for (size_t k = 0; !c.last && k < 3; ++k)
    {
        c.last = request->from[k];
        c.last_pages = c.last ? litryn_driver_sequence_count(c.last->pages.sequence) : 0;
    }
    litryn_result r = litryn_vector_init(&x->texts, a, sizeof(litryn_repeated_text),
                                         _Alignof(litryn_repeated_text));
    r = r == LITRYN_OK ? litryn_vector_init(&x->rows, a, sizeof(size_t), _Alignof(size_t)) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&c.made, request->scratch, sizeof(page_copy), _Alignof(page_copy))
            : r;
    r = r == LITRYN_OK ? wanted_make(&c) : r;
    r = r == LITRYN_OK ? texts_make(&c) : r;
    r = r == LITRYN_OK ? pages_build(&c) : r;
    const page_copy *made = c.made.data;
    for (size_t k = 0; k < c.made.length; ++k)
    {
        litryn_story_result_release(made[k].result);
    }
    litryn_vector_destroy(&c.made);
    litryn_edit_list_destroy(&c.changes);
    litryn_key_tree_drop(request->scratch, c.names);
    litryn_deallocate(request->scratch, c.wanted, c.wanted ? request->graph->page_count : 0,
                      _Alignof(bool));
    if (r != LITRYN_OK)
    {
        litryn_copies_release(x);
        return r;
    }
    *out = x;
    return LITRYN_OK;
}

litryn_result litryn_copies_begin(const litryn_copies *x, litryn_copies_cursor *at)
{
    *at = (litryn_copies_cursor){0};
    return litryn_driver_cursor_begin(x->pages.sequence, 0, &at->page);
}

bool litryn_copies_next(litryn_copies_cursor *at, litryn_story_result **out)
{
    const page_copies *page = litryn_driver_cursor_record(&at->page);
    while (!page || at->copy == page->count)
    {
        if (at->page.index >= litryn_driver_sequence_count(at->page.sequence))
        {
            return false;
        }
        litryn_driver_cursor_next(&at->page);
        at->copy = 0;
        page = litryn_driver_cursor_record(&at->page);
    }
    *out = page->copies[at->copy++].result;
    return true;
}
