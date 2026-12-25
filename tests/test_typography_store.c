#include "test.h"
#include "typography_build.h"

#include <stdlib.h>
#include <string.h>

/* A typography store alone (typography_build.h). A model text's contexts and their edits: a scope
 * enclosing everything, then a paragraph's between each two cuts, some making none and some naming
 * what stood before them. A store made by taking what an edit left from the last one is compared
 * with the model's whole numbers, context after context, however it is read. */
enum
{
    PARAGRAPHS = 500,
    ROUNDS = 48,
    MOST = 5,
    SCOPE_CONTEXTS = 3,
    SCOPE_OCCURRENCES = 2
};

static litryn_typography_values values[4];

typedef struct paragraph
{
    size_t contexts, occurrences;
    unsigned seed;
    bool bound;                 /* Its last context's note names the occurrence before it. */
    size_t context, occurrence; /* Where it stands. */
    size_t was;                 /* Its place in the last model, SIZE_MAX a new one's. */
} paragraph;

typedef struct model
{
    paragraph at[2 * PARAGRAPHS];
    size_t count, contexts, occurrences;
} model;

static void stand_all(model *m)
{
    size_t context = SCOPE_CONTEXTS;
    size_t occurrence = SCOPE_OCCURRENCES;
    for (size_t i = 0; i < m->count; ++i)
    {
        m->at[i].context = context;
        m->at[i].occurrence = occurrence;
        context += m->at[i].contexts;
        occurrence += m->at[i].occurrences;
    }
    m->contexts = context;
    m->occurrences = occurrence;
}

/* The scope's context `k`, every number whole. */
static litryn_typography_context scope_context(size_t k)
{
    return (litryn_typography_context){
        .identity = {.domain = LITRYN_FLOW_BASELINE, .occurrence.held = k ? k - 1 : SIZE_MAX},
        .parent.held = k ? k - 1 : LITRYN_TYPOGRAPHY_NONE,
        .paragraph_scope.held = k == 2 ? 2 : 0,
        .list_depth = (unsigned)k,
        .values = &values[0]};
}

/* Context `k` of a paragraph where it stands, every number whole. */
static litryn_typography_context context_of(const paragraph *p, size_t k)
{
    const unsigned seed = p->seed + 7u * (unsigned)k;
    const size_t at = p->context + k;
    const bool last = k + 1 == p->contexts;
    litryn_typography_context c = {
        .identity = {.domain = LITRYN_FLOW_AUTHORED,
                     .occurrence.held = !p->occurrences || seed % 5 == 0
                                            ? seed % SCOPE_OCCURRENCES
                                            : p->occurrence + seed % p->occurrences,
                     .construction = seed},
        .parent.held = !k || seed % 3 == 0 ? seed % SCOPE_CONTEXTS : p->context + seed % k,
        .paragraph_scope.held = seed % 4 == 0   ? 0
                                : seed % 4 == 1 ? 2
                                                : p->context,
        .first_line.held = seed % 3 == 1   ? at + 1
                           : seed % 3 == 2 ? 1 + seed % SCOPE_CONTEXTS
                                           : 0,
        .note.held = p->occurrences && seed % 7 == 3 ? 1 + p->occurrence : 0,
        .list_depth = seed,
        .script_depth = seed % 97 == 0 ? 2 : 0,
        .values = &values[seed % 4]};
    if (p->bound && last)
    {
        c.note.held = p->occurrence; /* One more than the one before the paragraph. */
    }
    return c;
}

static unsigned long long random_state = 88172645463325252ull;

static size_t below(size_t n)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (size_t)(random_state % n);
}

static paragraph paragraph_new(bool bound)
{
    paragraph p = {.contexts = below(MOST), .occurrences = below(4), .was = SIZE_MAX};
    p.seed = (unsigned)below(100000);
    p.bound = bound && p.contexts;
    return p;
}

static bool same_context(const litryn_typography_context *a, const litryn_typography_context *b)
{
    return a->identity.domain == b->identity.domain &&
           a->identity.occurrence.held == b->identity.occurrence.held &&
           a->identity.construction == b->identity.construction && a->note.held == b->note.held &&
           a->parent.held == b->parent.held && a->paragraph_scope.held == b->paragraph_scope.held &&
           a->first_line.held == b->first_line.held && a->list_depth == b->list_depth &&
           a->script_depth == b->script_depth && a->values == b->values;
}

/* Context `at` of the model, from its paragraph `*i` on or back. */
static litryn_typography_context expected(const model *m, size_t *i, size_t at)
{
    if (at < SCOPE_CONTEXTS)
    {
        return scope_context(at);
    }
    while (*i && m->at[*i].context > at)
    {
        --*i;
    }
    while (m->at[*i].context + m->at[*i].contexts <= at)
    {
        ++*i;
    }
    return context_of(&m->at[*i], at - m->at[*i].context);
}

/* Whether the cursor reads context `at` as the model has it, by its accessors and as a copy. */
static bool reads(const litryn_typography_store *s, litryn_typography_cursor *c, const model *m,
                  size_t *i, size_t at)
{
    const litryn_typography_context want = expected(m, i, at);
    const litryn_typography_context *held = litryn_typography_context_in(s, c, at);
    CHECK(held);
    const litryn_flow_owner owner = litryn_typography_owner_of(s, c, at);
    CHECK(litryn_typography_parent(s, held, at) == want.parent.held &&
          litryn_typography_scope(s, held, at) == want.paragraph_scope.held &&
          litryn_typography_twin(s, held, at) == want.first_line.held &&
          litryn_typography_note_of(s, c, at) == want.note.held &&
          owner.domain == want.identity.domain &&
          owner.occurrence == want.identity.occurrence.held &&
          owner.construction == want.identity.construction && held->values == want.values);
    litryn_typography_context whole;
    CHECK(litryn_typography_context_whole(s, at, &whole) == LITRYN_OK &&
          same_context(&whole, &want));
    return true;
}

/* The store holds the model's first `count` contexts, read on, back and here and there. */
static bool agrees(const litryn_typography_store *s, const model *m, size_t count)
{
    CHECK(litryn_typography_store_count(s) == count);
    litryn_typography_cursor c = {0};
    size_t i = 0;
    for (size_t at = 0; at < count; ++at)
    {
        CHECK(reads(s, &c, m, &i, at));
    }
    for (size_t at = count; at-- > 0;)
    {
        CHECK(reads(s, &c, m, &i, at));
    }
    for (size_t k = 0; k < 64; ++k)
    {
        const size_t at = below(count);
        CHECK(reads(s, &c, m, &i, at));
        CHECK(reads(s, &(litryn_typography_cursor){0}, m, &i, at));
    }
    CHECK(!litryn_typography_context_in(s, &c, count) &&
          !litryn_typography_context_in(s, &c, SIZE_MAX));
    litryn_typography_context none;
    CHECK(litryn_typography_context_whole(s, count, &none) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

/* The summary folded over the runs is the contexts' own. */
static bool summary_agrees(litryn_typography_store *s, const model *m)
{
    const litryn_typography_result r = {.store = s};
    CHECK(litryn_typography_summary_matches(&r));
    bool nested = false;
    litryn_u32 decorations = values[0].decoration;
    size_t i = 0;
    for (size_t at = SCOPE_CONTEXTS; at < m->contexts; ++at)
    {
        const litryn_typography_context c = expected(m, &i, at);
        nested |= c.script_depth > 1;
        decorations |= c.values->decoration;
    }
    const litryn_typography_summary found = litryn_typography_summary_of(&r);
    CHECK(found.nested_scripts == nested && found.decorations == decorations && !found.colored &&
          !found.footnote_marks);
    return true;
}

static litryn_result store_new(litryn_allocator a, litryn_typography_store *s)
{
    *s = (litryn_typography_store){.allocator = a, .references = 1};
    return litryn_typography_contexts_init(s);
}

static litryn_result add_scope(litryn_typography_store *s)
{
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < SCOPE_CONTEXTS; ++k)
    {
        const litryn_typography_context c = scope_context(k);
        r = litryn_typography_context_append(s, &c);
    }
    return r == LITRYN_OK ? litryn_typography_store_cut(s, SCOPE_OCCURRENCES) : r;
}

static litryn_result add(litryn_typography_store *s, const paragraph *p)
{
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < p->contexts; ++k)
    {
        const litryn_typography_context c = context_of(p, k);
        r = litryn_typography_context_append(s, &c);
    }
    return r == LITRYN_OK ? litryn_typography_store_cut(s, p->occurrence + p->occurrences) : r;
}

static litryn_typography_cut cut_before(const model *m, size_t i)
{
    return i < m->count
               ? (litryn_typography_cut){m->at[i].context, m->at[i].occurrence}
               : (litryn_typography_cut){.context = m->contexts, .occurrence = m->occurrences};
}

/* The model's store from `last` but for its new paragraphs; from nothing where `last` is NULL.
 * `part` reads the store on its way too. */
static litryn_result build(litryn_allocator a, const litryn_typography_store *last,
                           const model *was, const model *m, bool part, litryn_typography_store *s,
                           size_t *entries, bool *refused)
{
    litryn_result r = store_new(a, s);
    *entries = 0;
    *refused = false;
    if (r == LITRYN_OK)
    {
        r = last ? litryn_typography_store_share(
                       s, last, (litryn_typography_cut){0},
                       (litryn_typography_cut){SCOPE_CONTEXTS, SCOPE_OCCURRENCES}, entries, refused)
                 : add_scope(s);
    }
    for (size_t i = 0; r == LITRYN_OK && !*refused && i < m->count;)
    {
        size_t end = i + 1;
        if (!last || m->at[i].was == SIZE_MAX)
        {
            r = add(s, &m->at[i]);
        }
        else
        {
            while (end < m->count && m->at[end].was == m->at[end - 1].was + 1)
            {
                ++end;
            }
            r = litryn_typography_store_share(s, last, cut_before(was, m->at[i].was),
                                              cut_before(was, m->at[end - 1].was + 1), entries,
                                              refused);
        }
        i = end;
        if (part && r == LITRYN_OK && !*refused && below(8) == 0)
        {
            CHECK(agrees(s, m, cut_before(m, i).context));
        }
    }
    return r == LITRYN_OK && !*refused ? litryn_typography_store_finish(s, m->occurrences) : r;
}

/* `edits` of the model's places: paragraphs put in, taken out or made again. */
static void edit(model *m, size_t edits)
{
    static model next;
    for (size_t i = 0; i < m->count; ++i)
    {
        m->at[i].was = i;
    }
    for (size_t e = 0; e < edits; ++e)
    {
        const size_t at = below(m->count);
        const size_t out = below(3) < m->count - at ? below(3) : 0;
        const size_t in = m->count + 3 < 2 * PARAGRAPHS ? below(4) : 0;
        next.count = 0;
        for (size_t i = 0; i < at; ++i)
        {
            next.at[next.count++] = m->at[i];
        }
        for (size_t i = 0; i < in; ++i)
        {
            next.at[next.count++] = paragraph_new(false);
        }
        for (size_t i = at + (out < m->count - at ? out : 0); i < m->count; ++i)
        {
            next.at[next.count++] = m->at[i];
        }
        memcpy(m->at, next.at, next.count * sizeof(*m->at));
        m->count = next.count;
    }
    stand_all(m);
}

/* Every context both stores hold by reference is told, with how many follow it in its run, and no
 * other is. */
static bool shares(const litryn_typography_store *last, const model *was,
                   const litryn_typography_store *now, const model *m)
{
    litryn_typography_cursor c = {0};
    litryn_typography_cursor d = {0};
    litryn_typography_standing in;
    CHECK(litryn_typography_shared(last, &c, 1, now, &d, 1, &in) == SCOPE_CONTEXTS - 1 &&
          in.level == UINT32_MAX && !in.parent.held &&
          !litryn_typography_shared(last, &c, 0, now, &d, 1, &in));
    for (size_t i = 0; i < m->count; ++i)
    {
        const paragraph *p = &m->at[i];
        for (size_t k = 0; k < p->contexts; ++k)
        {
            if (p->was == SIZE_MAX)
            {
                CHECK(k >= last->runs.total[0] ||
                      !litryn_typography_shared(last, &c, k, now, &d, p->context + k, &in));
                continue;
            }
            const size_t then = was->at[p->was].context;
            CHECK(litryn_typography_shared(last, &c, then + k, now, &d, p->context + k, &in) ==
                      (p->bound ? 0 : p->contexts - k) &&
                  c.first == then && d.first == p->context && !in.parent.held);
        }
    }
    return true;
}

static bool random_edits(void)
{
    static model was;
    static model m;
    m.count = 0;
    while (m.count < PARAGRAPHS)
    {
        m.at[m.count++] = paragraph_new(false);
    }
    stand_all(&m);
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    size_t entries;
    bool refused;
    litryn_typography_store last;
    CHECK(build(a, NULL, NULL, &m, true, &last, &entries, &refused) == LITRYN_OK && !refused);
    CHECK(agrees(&last, &m, m.contexts) && summary_agrees(&last, &m));
    for (size_t round = 0; round < ROUNDS; ++round)
    {
        was = m;
        edit(&m, round % 3 == 0 ? 1 : round % 3 == 1 ? 4 : 40);
        litryn_typography_store now;
        const size_t live = state.live_count;
        const size_t attempts = state.attempts;
        CHECK(build(a, &last, &was, &m, false, &now, &entries, &refused) == LITRYN_OK && !refused);
        const size_t taken = state.attempts - attempts;
        CHECK(agrees(&now, &m, m.contexts) && summary_agrees(&now, &m) &&
              shares(&last, &was, &now, &m));
        litryn_typography_contexts_destroy(&now);
        CHECK(state.live_count == live);
        /* Every allocation refused in turn leaves the last store and nothing else. */
        for (size_t fail = 1; round < 3 && fail <= taken; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            CHECK(build(a, &last, &was, &m, false, &now, &entries, &refused) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            litryn_typography_contexts_destroy(&now);
            CHECK(state.live_count == live);
        }
        state.fail_on_attempt = 0;
        CHECK(agrees(&last, &was, was.contexts));
        CHECK(build(a, &last, &was, &m, true, &now, &entries, &refused) == LITRYN_OK && !refused);
        litryn_typography_contexts_destroy(&last);
        CHECK(agrees(&now, &m, m.contexts));
        last = now;
    }
    litryn_typography_contexts_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS contexts taken past edits read as those made from the text alone, at every "
         "allocation refused");
    return true;
}

/* One paragraph put in near the start of `count`: what is written again, and allocated. */
static bool one_insertion(size_t count, size_t *entries, size_t *allocated)
{
    static model was;
    static model m;
    m.count = 0;
    while (m.count < count)
    {
        paragraph p = {.contexts = 2, .occurrences = 2, .seed = (unsigned)m.count, .was = m.count};
        m.at[m.count++] = p;
    }
    stand_all(&m);
    was = m;
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    bool refused;
    litryn_typography_store last;
    litryn_typography_store now;
    CHECK(build(a, NULL, NULL, &m, false, &last, entries, &refused) == LITRYN_OK);
    memmove(&m.at[3], &m.at[2], (m.count - 2) * sizeof(*m.at));
    m.at[2] = (paragraph){.contexts = 3, .occurrences = 1, .seed = 5, .was = SIZE_MAX};
    ++m.count;
    stand_all(&m);
    const size_t bytes = state.live_bytes;
    CHECK(build(a, &last, &was, &m, false, &now, entries, &refused) == LITRYN_OK && !refused);
    *allocated = state.live_bytes - bytes;
    CHECK(agrees(&now, &m, m.contexts));
    litryn_typography_contexts_destroy(&last);
    litryn_typography_contexts_destroy(&now);
    CHECK(state.live_count == 0);
    return true;
}

static bool locality(void)
{
    size_t entries[2];
    size_t allocated[2];
    CHECK(one_insertion(100, &entries[0], &allocated[0]) &&
          one_insertion(900, &entries[1], &allocated[1]));
    CHECK(entries[0] == entries[1] && entries[1] <= 3);
    CHECK(allocated[1] < allocated[0] + allocated[0] / 2);
    puts("PASS a paragraph put in writes as many entries again in a long text as in a short one");
    return true;
}

/* What names an occurrence before its own cut is taken where nothing moved, and refused where
 * something did, as is a range that is no run's; the store is left whole. */
static bool refusals(void)
{
    static model was;
    static model m;
    m.count = 0;
    while (m.count < 40)
    {
        paragraph p = {.contexts = 2, .occurrences = 2, .seed = 11, .was = m.count};
        p.bound = m.count == 30;
        m.at[m.count++] = p;
    }
    stand_all(&m);
    was = m;
    const litryn_allocator a = litryn_allocator_system();
    size_t entries;
    bool refused;
    litryn_typography_store last;
    litryn_typography_store now;
    CHECK(build(a, NULL, NULL, &m, false, &last, &entries, &refused) == LITRYN_OK &&
          agrees(&last, &m, m.contexts));
    /* Made again after it: it stands where it did. */
    m.at[35].was = SIZE_MAX;
    m.at[35].contexts = 4;
    stand_all(&m);
    CHECK(build(a, &last, &was, &m, false, &now, &entries, &refused) == LITRYN_OK && !refused &&
          agrees(&now, &m, m.contexts) && shares(&last, &was, &now, &m));
    litryn_typography_contexts_destroy(&now);
    /* Before it, by a context or by an occurrence alone. */
    for (int k = 0; k < 2; ++k)
    {
        m = was;
        m.at[10].was = SIZE_MAX;
        m.at[10].contexts += k == 0;
        m.at[10].occurrences += k == 1;
        stand_all(&m);
        CHECK(build(a, &last, &was, &m, false, &now, &entries, &refused) == LITRYN_OK && refused);
        litryn_typography_contexts_destroy(&now);
    }
    CHECK(store_new(a, &now) == LITRYN_OK);
    const litryn_typography_cut start = {0};
    const litryn_typography_cut scope = {SCOPE_CONTEXTS, SCOPE_OCCURRENCES};
    const litryn_typography_cut inside = {was.at[4].context + 1, was.at[4].occurrence};
    const litryn_typography_cut past = {was.contexts + 1, was.occurrences};
    refused = false;
    CHECK(litryn_typography_store_share(&now, &last, start, inside, &entries, &refused) ==
              LITRYN_OK &&
          refused && !litryn_typography_store_count(&now));
    CHECK(litryn_typography_store_share(&now, &last, start, past, &entries, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_typography_store_share(&now, &last, scope, start, &entries, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_typography_context c = scope_context(0);
    CHECK(litryn_typography_context_append(&now, &c) == LITRYN_OK &&
          litryn_typography_store_share(&now, &last, start, scope, &entries, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_typography_contexts_destroy(&now);
    CHECK(agrees(&last, &was, was.contexts));
    litryn_typography_contexts_destroy(&last);
    puts("PASS contexts naming what stood before their cut are refused where it moved");
    return true;
}

/* An element of a nested text: contexts at its level, each naming some of those of what is open
 * there, the text cut after some elements. */
typedef struct element
{
    unsigned level, contexts, seed;
    bool cut;
} element;

typedef struct nested
{
    element at[4 * PARAGRAPHS];
    size_t count;
} nested;

enum
{
    DEEPEST = 6
};

/* The contexts of what is open where an element begins, by level, the scope's at none. */
typedef struct opened
{
    size_t context; /* So many before it. */
    size_t first[DEEPEST + 1], count[DEEPEST + 1];
} opened;

static const opened scope_opened = {.context = SCOPE_CONTEXTS, .count = {SCOPE_CONTEXTS}};

/* A context of `o` or of the element's own before context `k`, by `seed`. */
static size_t names(const opened *o, const element *e, unsigned k, unsigned seed)
{
    const unsigned level = seed % (e->level + 1);
    return level == e->level && k                ? o->context + seed % k
           : level < e->level && o->count[level] ? o->first[level] + seed / 8 % o->count[level]
                                                 : seed % SCOPE_CONTEXTS;
}

/* Context `k` of an element standing where `o` is open, every number whole. */
static litryn_typography_context element_context(const opened *o, const element *e, size_t i,
                                                 unsigned k)
{
    const unsigned seed = e->seed + 7919u * k;
    return (litryn_typography_context){
        .identity = {.domain = LITRYN_FLOW_AUTHORED, .occurrence.held = SCOPE_OCCURRENCES + i},
        .parent.held = names(o, e, k, seed),
        .paragraph_scope.held = names(o, e, k, seed / 3),
        .first_line.held = seed % 2 ? 1 + names(o, e, k, seed / 5) : 0,
        .list_depth = seed,
        .level = e->level,
        .values = &values[seed % 4]};
}

static void opened_by(opened *o, const element *e)
{
    o->first[e->level] = o->context;
    o->count[e->level] = e->contexts;
    o->context += e->contexts;
}

/* What is open before element `i`. */
static opened opened_before(const nested *m, size_t i)
{
    opened o = scope_opened;
    for (size_t k = 0; k < i; ++k)
    {
        opened_by(&o, &m->at[k]);
    }
    return o;
}

static unsigned level_before(const nested *m, size_t i)
{
    return i ? m->at[i - 1].level : 0;
}

static void element_new(nested *m, unsigned level, unsigned contexts)
{
    m->at[m->count++] = (element){
        .level = level, .contexts = contexts, .seed = (unsigned)below(100000), .cut = below(2)};
}

/* `count` more elements, then what the elements from `next` of `was` on need open: the same shape
 * as was open there. */
static void elements_new(nested *m, size_t count, const nested *was, size_t next)
{
    const size_t before = m->count;
    for (size_t k = 0; k < count; ++k)
    {
        const unsigned open = level_before(m, m->count);
        element_new(m, 1 + (unsigned)below(open < DEEPEST ? open + 1 : DEEPEST),
                    (unsigned)below(MOST));
    }
    if (was && next < was->count)
    {
        const opened then = opened_before(was, next);
        for (unsigned level = 1; level < was->at[next].level; ++level)
        {
            const opened now = opened_before(m, m->count);
            if (level_before(m, m->count) < level || now.count[level] != then.count[level])
            {
                element_new(m, level, (unsigned)then.count[level]);
            }
        }
    }
    if (m->count > before)
    {
        m->at[m->count - 1].cut = true;
    }
}

static void keep_elements(nested *now, const nested *was, size_t start, size_t stop)
{
    const size_t room = sizeof(now->at) / sizeof(*now->at);
    for (size_t i = start; i < stop && now->count < room; ++i)
    {
        now->at[now->count++] = was->at[i];
    }
}

static litryn_typography_cut element_cut(const nested *m, size_t i)
{
    return (litryn_typography_cut){.context = opened_before(m, i).context,
                                   .occurrence = SCOPE_OCCURRENCES + i};
}

/* The text's store, elements [start, stop) of `now` made and the others taken from `last`'s of
 * `was`, whose were [start, was_stop); from nothing where `last` is NULL. */
static litryn_result build_nested(litryn_allocator a, const litryn_typography_store *last,
                                  const nested *was, const nested *now, size_t start, size_t stop,
                                  size_t was_stop, litryn_typography_store *s, bool *refused)
{
    const litryn_typography_cut scope = {SCOPE_CONTEXTS, SCOPE_OCCURRENCES};
    size_t entries = 0;
    *refused = false;
    litryn_result r = store_new(a, s);
    r = r != LITRYN_OK ? r
        : last ? litryn_typography_store_share(s, last, (litryn_typography_cut){0}, scope, &entries,
                                               refused)
               : add_scope(s);
    r = r == LITRYN_OK && start ? litryn_typography_store_share(
                                      s, last, scope, element_cut(was, start), &entries, refused)
                                : r;
    opened o = opened_before(now, start);
    for (size_t i = start; r == LITRYN_OK && i < stop; ++i)
    {
        const element *e = &now->at[i];
        for (unsigned k = 0; r == LITRYN_OK && k < e->contexts; ++k)
        {
            const litryn_typography_context c = element_context(&o, e, i, k);
            r = litryn_typography_context_append(s, &c);
        }
        opened_by(&o, e);
        r = r == LITRYN_OK && e->cut ? litryn_typography_store_cut(s, SCOPE_OCCURRENCES + i + 1)
                                     : r;
    }
    r = r == LITRYN_OK && stop < now->count
            ? litryn_typography_store_share(s, last, element_cut(was, was_stop),
                                            element_cut(was, was->count), &entries, refused)
            : r;
    return r == LITRYN_OK && !*refused
               ? litryn_typography_store_finish(s, SCOPE_OCCURRENCES + now->count)
               : r;
}

static bool nested_agrees(const litryn_typography_store *s, const nested *m)
{
    opened o = scope_opened;
    litryn_typography_cursor c = {0};
    for (size_t i = 0; i < m->count; ++i)
    {
        for (unsigned k = 0; k < m->at[i].contexts; ++k)
        {
            const size_t at = o.context + k;
            const litryn_typography_context want = element_context(&o, &m->at[i], i, k);
            const litryn_typography_context *held = litryn_typography_context_in(s, &c, at);
            CHECK(held && litryn_typography_parent(s, held, at) == want.parent.held &&
                  litryn_typography_scope(s, held, at) == want.paragraph_scope.held &&
                  litryn_typography_twin(s, held, at) == want.first_line.held &&
                  held->level == want.level);
            litryn_typography_context whole;
            CHECK(litryn_typography_context_whole(s, at, &whole) == LITRYN_OK &&
                  same_context(&whole, &want));
        }
        opened_by(&o, &m->at[i]);
    }
    CHECK(litryn_typography_store_count(s) == o.context);
    const litryn_typography_result r = {.store = (litryn_typography_store *)(uintptr_t)s};
    CHECK(litryn_typography_summary_matches(&r));
    return true;
}

/* The first element at or after `i` that a cut stands before. */
static size_t after_cut(const nested *m, size_t i)
{
    while (i && i < m->count && !m->at[i - 1].cut)
    {
        ++i;
    }
    return i;
}

/* The contexts from a cut to the next one, elements [first, end): how many, the least of their
 * levels, and the one before them and past the scope's that those naming one there name as their
 * parent (SIZE_MAX: none does), or that they name several. */
typedef struct nested_run
{
    size_t end, context, count, parent;
    litryn_u32 level;
    bool several;
} nested_run;

static nested_run run_of(const nested *m, size_t first)
{
    opened o = opened_before(m, first);
    nested_run r = {.end = first, .context = o.context, .parent = SIZE_MAX, .level = UINT32_MAX};
    for (bool cut = false; !cut && r.end < m->count; ++r.end)
    {
        const element *e = &m->at[r.end];
        for (unsigned k = 0; k < e->contexts; ++k)
        {
            const size_t parent = element_context(&o, e, r.end, k).parent.held;
            if (parent >= SCOPE_CONTEXTS && parent < r.context)
            {
                r.several |= r.parent != SIZE_MAX && r.parent != parent;
                r.parent = parent;
            }
            r.level = e->level < r.level ? e->level : r.level;
        }
        opened_by(&o, e);
        cut = e->cut;
    }
    r.count = o.context - r.context;
    return r;
}

/* The contexts of a run of `last` that `s` holds by reference are told, with what they stand in. */
static bool run_shares(const litryn_typography_store *last, const nested_run *was,
                       const litryn_typography_store *s, const nested_run *now)
{
    litryn_typography_cursor c = {0};
    litryn_typography_cursor d = {0};
    CHECK(was->count == now->count && was->several == now->several);
    for (size_t k = 0; k < was->count; ++k)
    {
        const size_t x = was->context + k;
        const size_t y = now->context + k;
        litryn_typography_standing in;
        CHECK(litryn_typography_shared(last, &c, x, s, &d, y, &in) ==
              (was->several ? 0 : was->count - k));
        CHECK(was->several ||
              (in.level == was->level &&
               (in.parent.held ? litryn_typography_outer(last, in.parent, x) == was->parent &&
                                     litryn_typography_outer(s, in.parent, y) == now->parent
                               : was->parent == SIZE_MAX && now->parent == SIZE_MAX)));
    }
    return true;
}

/* Contexts naming what is open round them read right wherever they are taken to, as long as what
 * is open there has the same shape. */
static bool nested_edits(void)
{
    static nested was;
    static nested now;
    was.count = 0;
    elements_new(&was, 2 * PARAGRAPHS, NULL, 0);
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    bool refused;
    litryn_typography_store last;
    CHECK(build_nested(a, NULL, NULL, &was, 0, was.count, 0, &last, &refused) == LITRYN_OK &&
          !refused && nested_agrees(&last, &was));
    for (size_t round = 0; round < ROUNDS; ++round)
    {
        const size_t start = round % 5 == 0 ? 0 : after_cut(&was, below(was.count));
        const size_t end = round % 7 == 0
                               ? was.count
                               : after_cut(&was, start + below(9) % (was.count - start + 1));
        now.count = 0;
        keep_elements(&now, &was, 0, start);
        elements_new(&now, round % 7 == 0 ? PARAGRAPHS : below(9), &was, end);
        const size_t stop = now.count;
        keep_elements(&now, &was, end, was.count);
        const size_t attempts = state.attempts;
        litryn_typography_store s;
        CHECK(build_nested(a, &last, &was, &now, start, stop, end, &s, &refused) == LITRYN_OK &&
              !refused && nested_agrees(&s, &now));
        const size_t taken = state.attempts - attempts;
        for (size_t i = 0; i < was.count;)
        {
            const nested_run then = run_of(&was, i);
            if (then.end <= start || i >= end)
            {
                const nested_run here = run_of(&now, i < start ? i : stop + (i - end));
                CHECK(run_shares(&last, &then, &s, &here));
            }
            i = then.end;
        }
        for (size_t fail = 1; round < 6 && fail <= taken; ++fail)
        {
            litryn_typography_store t;
            state.fail_on_attempt = state.attempts + fail;
            CHECK(build_nested(a, &last, &was, &now, start, stop, end, &t, &refused) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            litryn_typography_contexts_destroy(&t);
        }
        state.fail_on_attempt = 0;
        CHECK(nested_agrees(&last, &was));
        litryn_typography_contexts_destroy(&last);
        last = s;
        was = now;
    }
    litryn_typography_contexts_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS contexts naming what is open round them read right wherever they are taken to");
    return true;
}

/* What a cut's records of two kinds are, by its seed: `cells` cells and `parts` parts. */
typedef struct numbered_cut
{
    unsigned seed;
    size_t cells, parts;
} numbered_cut;

static litryn_result add_numbered(litryn_typography_store *s, const numbered_cut *c)
{
    litryn_result r = LITRYN_OK;
    for (unsigned k = 0; r == LITRYN_OK && k < c->cells; ++k)
    {
        const litryn_table_cell cell = {.column = c->seed + k};
        r = litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLE_CELLS, &cell);
    }
    for (unsigned k = 0; r == LITRYN_OK && k < c->parts; ++k)
    {
        const litryn_table_part part = {.ordinal = c->seed + k};
        r = litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLE_PARTS, &part);
    }
    return r == LITRYN_OK ? litryn_typography_store_cut(s, 0) : r;
}

/* The records are the cuts', each cut's lying together, and none stands past them. */
static bool numbered_agree(const litryn_typography_store *s, const numbered_cut *c, size_t count)
{
    size_t cell = 0;
    size_t part = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_table_cell *cells =
            litryn_typography_record_at(s, LITRYN_TYPOGRAPHY_TABLE_CELLS, cell);
        for (unsigned k = 0; k < c[i].cells; ++k)
        {
            CHECK(cells[k].column == c[i].seed + k &&
                  litryn_typography_record_at(s, LITRYN_TYPOGRAPHY_TABLE_CELLS, cell++) ==
                      &cells[k]);
        }
        const litryn_table_part *parts =
            litryn_typography_record_at(s, LITRYN_TYPOGRAPHY_TABLE_PARTS, part);
        for (unsigned k = 0; k < c[i].parts; ++k)
        {
            CHECK(parts[k].ordinal == c[i].seed + k &&
                  litryn_typography_record_at(s, LITRYN_TYPOGRAPHY_TABLE_PARTS, part++) ==
                      &parts[k]);
        }
    }
    CHECK(litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLE_CELLS) == cell &&
          litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLE_PARTS) == part &&
          !litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLES) &&
          !litryn_typography_record_at(s, LITRYN_TYPOGRAPHY_TABLE_CELLS, cell) &&
          !litryn_typography_record_at(s, LITRYN_TYPOGRAPHY_TABLES, 0));
    return true;
}

static litryn_typography_numbered numbered_before(const numbered_cut *c, size_t count)
{
    litryn_typography_numbered n = {{0}};
    for (size_t i = 0; i < count; ++i)
    {
        n.count[LITRYN_TYPOGRAPHY_TABLE_CELLS] += c[i].cells;
        n.count[LITRYN_TYPOGRAPHY_TABLE_PARTS] += c[i].parts;
    }
    return n;
}

/* A store of `last`'s records but for cut `at`, `now`'s. */
static litryn_result retake(litryn_allocator a, const litryn_typography_store *last,
                            const numbered_cut *was, const numbered_cut *now, size_t count,
                            size_t at, litryn_typography_store *s, bool *refused)
{
    const litryn_typography_numbered cuts[] = {
        {{0}}, numbered_before(was, at), numbered_before(was, at + 1), numbered_before(was, count)};
    litryn_result r = store_new(a, s);
    r = r == LITRYN_OK ? litryn_typography_store_take(s, last, &cuts[0], &cuts[1], refused) : r;
    r = r == LITRYN_OK && !*refused ? add_numbered(s, &now[at]) : r;
    r = r == LITRYN_OK && !*refused
            ? litryn_typography_store_take(s, last, &cuts[2], &cuts[3], refused)
            : r;
    return r == LITRYN_OK && !*refused ? litryn_typography_store_finish(s, 0) : r;
}

/* Records named by number are taken by reference where as many stand before them, and refused
 * where more or fewer do and where a range does not begin and end at a cut. */
static bool numbered_records(void)
{
    enum
    {
        CUTS = 600
    };

    static numbered_cut was[CUTS];
    static numbered_cut now[CUTS];
    for (size_t i = 0; i < CUTS; ++i)
    {
        was[i] = (numbered_cut){(unsigned)(i * 10), below(3), below(4) == 0 ? below(5) : 0};
    }
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_typography_store last;
    CHECK(store_new(a, &last) == LITRYN_OK);
    for (size_t i = 0; i < CUTS; ++i)
    {
        CHECK(add_numbered(&last, &was[i]) == LITRYN_OK);
        CHECK(i % 97 || numbered_agree(&last, was, i + 1));
    }
    CHECK(litryn_typography_store_finish(&last, 0) == LITRYN_OK &&
          numbered_agree(&last, was, CUTS));
    memcpy(now, was, sizeof(now));
    for (size_t round = 0; round < 40; ++round)
    {
        const size_t at = below(CUTS);
        now[at].seed = 100000;
        litryn_typography_store s;
        bool refused = false;
        const size_t live = state.live_count;
        const size_t attempts = state.attempts;
        CHECK(retake(a, &last, was, now, CUTS, at, &s, &refused) == LITRYN_OK && !refused &&
              numbered_agree(&s, now, CUTS));
        const size_t taken = state.attempts - attempts;
        litryn_typography_contexts_destroy(&s);
        for (size_t fail = 1; round < 3 && fail <= taken; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            CHECK(retake(a, &last, was, now, CUTS, at, &s, &refused) == LITRYN_ERROR_OUT_OF_MEMORY);
            litryn_typography_contexts_destroy(&s);
        }
        state.fail_on_attempt = 0;
        ++now[at].cells;
        CHECK(retake(a, &last, was, now, CUTS, at, &s, &refused) == LITRYN_OK && refused);
        litryn_typography_contexts_destroy(&s);
        now[at] = was[at];
        CHECK(state.live_count == live);
    }
    size_t two = 0;
    while (was[two].cells < 2)
    {
        ++two;
    }
    litryn_typography_store s;
    CHECK(store_new(a, &s) == LITRYN_OK);
    const litryn_typography_numbered none = {{0}};
    litryn_typography_numbered inside = numbered_before(was, two);
    ++inside.count[LITRYN_TYPOGRAPHY_TABLE_CELLS];
    litryn_typography_numbered past = numbered_before(was, CUTS);
    ++past.count[LITRYN_TYPOGRAPHY_TABLE_PARTS];
    bool refused = false;
    CHECK(litryn_typography_store_take(&s, &last, &none, &inside, &refused) == LITRYN_OK &&
          refused);
    CHECK(litryn_typography_store_take(&s, &last, &none, &past, &refused) == LITRYN_OK && refused);
    CHECK(litryn_typography_store_take(&s, &last, &none, &none, &refused) == LITRYN_OK && !refused);
    litryn_typography_contexts_destroy(&s);
    CHECK(numbered_agree(&last, was, CUTS));
    litryn_typography_contexts_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS records named by number are taken where as many stand before them");
    return true;
}

/* Strings of every length, each asked for at random and again: one place each, by content, that no
 * later one moves, though each allocation is refused in turn; and what a reader keeps of them is
 * told again where the strings only grew. */
static bool strings_stay(void)
{
    enum
    {
        STRINGS = 400
    };

    static unsigned char bytes[STRINGS][8];
    static unsigned char large[5000];
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_typography_records records = {.allocator = a, .references = 1};
    const litryn_typography_store store = {.allocator = a, .records = &records};
    CHECK(litryn_typography_strings_init(&records.strings, a) == LITRYN_OK);
    static litryn_typography_text given[STRINGS];
    static const unsigned char *lies[STRINGS];
    litryn_vector kept;
    CHECK(litryn_vector_init(&kept, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    size_t told = 0;
    size_t end = 0;
    for (size_t i = 0; i < STRINGS; ++i)
    {
        /* Told apart by the first bytes; every 50th is longer than the blocks so far. */
        const size_t length = i % 50 == 49 ? 600 * (i / 50 + 1) : 4 + i % 90;
        memset(large, (int)('a' + i % 26), length);
        memcpy(large, &i, sizeof(litryn_u32));
        state.fail_on_attempt = state.attempts + 1;
        litryn_result r =
            litryn_typography_string_intern(&records.strings, large, length, &given[i]);
        CHECK(r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY);
        while (r != LITRYN_OK)
        {
            /* What the refused one allocated first is kept, so the next goes one further. */
            state.fail_on_attempt = state.attempts + 2;
            r = litryn_typography_string_intern(&records.strings, large, length, &given[i]);
        }
        state.fail_on_attempt = 0;
        lies[i] = litryn_typography_text_in(&store, given[i]);
        CHECK(lies[i] && given[i].length == length && given[i].offset >= end &&
              !memcmp(lies[i], large, length));
        memcpy(bytes[i], large, sizeof(bytes[i]) < length ? sizeof(bytes[i]) : length);
        end = given[i].offset + length;
        const size_t again = below(i + 1);
        CHECK(litryn_typography_text_in(&store, given[again]) == lies[again] &&
              !memcmp(lies[again], bytes[again], 4));
        litryn_typography_text same;
        const size_t held = records.strings.each.length;
        CHECK(litryn_typography_string_intern(&records.strings, lies[again], given[again].length,
                                              &same) == LITRYN_OK &&
              same.offset == given[again].offset && same.length == given[again].length &&
              records.strings.each.length == held);
        if (below(9) == 0)
        {
            CHECK(litryn_typography_store_same_strings(&store, kept.data, kept.length, told) &&
                  litryn_typography_store_strings(&store, &told, &kept) == LITRYN_OK &&
                  told == i + 1 &&
                  litryn_typography_store_same_strings(&store, kept.data, kept.length, told));
        }
    }
    /* A store of the first strings alone holds as many of those told; one of other strings none. */
    litryn_typography_records other = {.allocator = a, .references = 1};
    const litryn_typography_store fewer = {.allocator = a, .records = &other};
    CHECK(litryn_typography_strings_init(&other.strings, a) == LITRYN_OK);
    litryn_typography_text t;
    for (size_t i = 0; i < 60; ++i)
    {
        CHECK(litryn_typography_string_intern(&other.strings, lies[i], given[i].length, &t) ==
                  LITRYN_OK &&
              t.offset == given[i].offset &&
              litryn_typography_store_same_strings(&fewer, kept.data, kept.length, told));
    }
    CHECK(litryn_typography_string_intern(&other.strings, "other", 5, &t) == LITRYN_OK &&
          !litryn_typography_store_same_strings(&fewer, kept.data, kept.length, told) &&
          !litryn_typography_store_same_strings(&store, kept.data, kept.length - 1, told));
    /* No string: the empty one, and ranges none lies at. */
    CHECK(litryn_typography_string_intern(&other.strings, NULL, 0, &t) == LITRYN_OK && !t.offset &&
          !t.length && litryn_typography_text_in(&fewer, t) &&
          !litryn_typography_text_in(&store, (litryn_typography_text){end, 1}) &&
          !litryn_typography_text_in(&store, (litryn_typography_text){1020, 8}) &&
          !litryn_typography_text_in(&store, (litryn_typography_text){SIZE_MAX, 2}));
    litryn_vector_destroy(&kept);
    litryn_typography_strings_destroy(&records.strings);
    litryn_typography_strings_destroy(&other.strings);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS a string is held once, where it stays whatever joins it");
    return true;
}

int main(void)
{
    values[1].decoration = LITRYN_TYPOGRAPHY_STRIKE;
    values[2].decoration = LITRYN_TYPOGRAPHY_UNDERLINE;
    return strings_stay() && numbered_records() && refusals() && locality() && random_edits() &&
                   nested_edits()
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
