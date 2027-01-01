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
    CHECK(found.nested_scripts == nested && found.decorations == decorations && !found.colored);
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

/* The new store holds by reference what encloses the text and the contexts of every paragraph that
 * stands, unless one of them is bound to its place, and no context of a paragraph made again. */
static bool shares(const litryn_typography_store *last, const model *was,
                   const litryn_typography_store *now, const model *m)
{
    litryn_typography_cursor c = {0};
    litryn_typography_cursor d = {0};
    for (size_t k = 0; k < SCOPE_CONTEXTS; ++k)
    {
        CHECK(litryn_typography_context_in(last, &c, k) ==
              litryn_typography_context_in(now, &d, k));
    }
    for (size_t i = 0; i < m->count; ++i)
    {
        const paragraph *p = &m->at[i];
        for (size_t k = 0; k < p->contexts; ++k)
        {
            const litryn_typography_context *held =
                litryn_typography_context_in(now, &d, p->context + k);
            const bool stood = p->was != SIZE_MAX;
            const size_t then = stood ? was->at[p->was].context + k : k;
            const bool one = then < litryn_typography_store_count(last) &&
                             held == litryn_typography_context_in(last, &c, then);
            CHECK(held && (one == stood || p->bound));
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
    /* A text nine times as long has a level or two more above its runs. */
    CHECK(allocated[1] < 2 * allocated[0]);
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

/* The contexts from a cut to the next one, elements [first, end), and how many. */
typedef struct nested_run
{
    size_t end, context, count;
} nested_run;

static nested_run run_of(const nested *m, size_t first)
{
    opened o = opened_before(m, first);
    nested_run r = {.end = first, .context = o.context};
    for (bool cut = false; !cut && r.end < m->count; ++r.end)
    {
        const element *e = &m->at[r.end];
        opened_by(&o, e);
        cut = e->cut;
    }
    r.count = o.context - r.context;
    return r;
}

/* `s` holds the contexts of a run of `last` by reference. */
static bool run_shares(const litryn_typography_store *last, const nested_run *was,
                       const litryn_typography_store *s, const nested_run *now)
{
    litryn_typography_cursor c = {0};
    litryn_typography_cursor d = {0};
    CHECK(was->count == now->count);
    for (size_t k = 0; k < was->count; ++k)
    {
        CHECK(litryn_typography_context_in(last, &c, was->context + k) ==
              litryn_typography_context_in(s, &d, now->context + k));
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

/* What a text makes between two cuts, after the scope's: `tables` tables of `rows` rows of two
 * cells, the second of each a written one, all told by `seed`; or, `on`, so many rows more of the
 * last table before it. And where it stood in the last text, SIZE_MAX for a new one. */
typedef struct table_cut
{
    unsigned seed, tables, rows;
    bool on;
    size_t was;
} table_cut;

enum
{
    TABLE_CUTS = 200
};

typedef struct table_text
{
    table_cut at[TABLE_CUTS + 2];
    size_t count;
} table_text;

/* Its contexts: the text's before each table, its caption's, and its rows' and written cells'. */
static size_t table_contexts(const table_cut *c)
{
    return c->on ? 2 * (size_t)c->rows : c->tables * (2 + 2 * (size_t)c->rows);
}

/* The context of the last table made before cut `i`, SCOPE_CONTEXTS for none. */
static size_t table_open(const table_text *t, size_t i)
{
    size_t at = SCOPE_CONTEXTS;
    size_t open = at;
    for (size_t k = 0; k < i; ++k)
    {
        at += table_contexts(&t->at[k]);
        open = t->at[k].tables ? at - 2 * (size_t)t->at[k].rows - 1 : open;
    }
    return open;
}

static litryn_result table_context(litryn_typography_store *s, unsigned kind, size_t parent,
                                   size_t at, unsigned ordinal)
{
    const litryn_typography_context c = {.identity = {.domain = LITRYN_FLOW_BASELINE},
                                         .parent.held = parent,
                                         .level = kind ? kind : 1,
                                         .values = &values[0],
                                         .table_kind = (unsigned char)kind,
                                         .table_at = (uint32_t)at,
                                         .table_ordinal = ordinal};
    return litryn_typography_context_append(s, &c);
}

/* Rows of the table of context `table`, each with its records and contexts. */
static litryn_result add_rows(litryn_typography_store *s, size_t table, unsigned seed,
                              unsigned rows)
{
    litryn_result r = LITRYN_OK;
    for (unsigned k = 0; r == LITRYN_OK && k < rows; ++k)
    {
        const litryn_u32 named = litryn_typography_table_named(s, table);
        const litryn_table_part row = {
            .table = named,
            .row = SIZE_MAX,
            .ordinal = (unsigned)s->rows,
            .cells = 2,
            .first_cell = litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLE_CELLS)};
        for (unsigned i = 0; r == LITRYN_OK && i < 2; ++i)
        {
            const litryn_table_cell cell = {.column = i, .span = seed + k};
            r = litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLE_CELLS, &cell);
        }
        const litryn_table_part cell = {
            .table = named,
            .row = litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLE_PARTS),
            .ordinal = 1,
            .cell = true,
            .row_span = seed + k};
        r = r == LITRYN_OK ? litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLE_PARTS, &row)
                           : r;
        r = r == LITRYN_OK ? table_context(s, 2, table, cell.row + 1, 0) : r;
        r = r == LITRYN_OK ? litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLE_PARTS, &cell)
                           : r;
        r = r == LITRYN_OK
                ? table_context(s, 3, litryn_typography_store_count(s) - 1, cell.row + 2, 1)
                : r;
    }
    return r;
}

/* A table's records and contexts in the order a text makes them. */
static litryn_result add_table(litryn_typography_store *s, unsigned seed, unsigned rows)
{
    const litryn_table table = {
        .columns = 2,
        .first_row = s->rows,
        .first_column = litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLE_COLUMNS),
        .columns_written = seed % 2 != 0,
        .span = seed};
    litryn_result r = table_context(s, 0, 0, 0, 0);
    for (unsigned i = 0; r == LITRYN_OK && table.columns_written && i < 2; ++i)
    {
        const litryn_table_column width = {.kind = (unsigned char)(1 + (seed + i) % 2)};
        r = litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLE_COLUMNS, &width);
    }
    r = r == LITRYN_OK ? litryn_typography_record_add(s, LITRYN_TYPOGRAPHY_TABLES, &table) : r;
    const size_t at = litryn_typography_store_count(s);
    r = r == LITRYN_OK
            ? table_context(s, 1, 0, litryn_typography_record_count(s, LITRYN_TYPOGRAPHY_TABLES), 0)
            : r;
    return r == LITRYN_OK ? add_rows(s, at, seed, rows) : r;
}

/* Cut `i` of the text made. */
static litryn_result add_cut(litryn_typography_store *s, const table_text *t, size_t i)
{
    const table_cut *c = &t->at[i];
    litryn_result r = c->on ? add_rows(s, table_open(t, i), c->seed, c->rows) : LITRYN_OK;
    for (unsigned k = 0; r == LITRYN_OK && k < c->tables; ++k)
    {
        r = add_table(s, c->seed + 10 * k, c->rows);
    }
    return r == LITRYN_OK ? litryn_typography_store_cut(s, SCOPE_OCCURRENCES) : r;
}

/* The rows whose contexts begin at `at`: every one of them reads table `t`, its own row, the
 * `before`th of the table and those after it, and its cell. */
static bool reads_rows(const litryn_typography_store *s, litryn_typography_cursor *c, size_t at,
                       unsigned seed, unsigned rows, const litryn_table *t, size_t before)
{
    for (unsigned k = 0; k < rows; ++k)
    {
        const size_t in = at + 2 * (size_t)k;
        const litryn_typography_table_place row = litryn_typography_table_of(s, c, in);
        const litryn_typography_table_place cell = litryn_typography_table_of(s, c, in + 1);
        const litryn_table_cell *cells = litryn_table_row_cells(&row.in, row.row);
        CHECK(row.table == t && row.row && !row.cell && !row.ordinal &&
              litryn_typography_row_number(s, c, in) == before + k &&
              !litryn_table_bare(&row.in, row.row) && cells[0].span == seed + k &&
              cells[1].column == 1);
        CHECK(cell.table == t && cell.row == row.row && cell.ordinal == 1 && cell.cell &&
              cell.cell->cell && cell.cell->row_span == seed + k &&
              litryn_typography_row_number(s, c, in + 1) == before + k &&
              cell.columns == row.columns);
    }
    return true;
}

/* The table whose contexts begin at `at`. */
static bool reads_table(const litryn_typography_store *s, litryn_typography_cursor *c, size_t at,
                        unsigned seed, unsigned rows, const litryn_table **out)
{
    const litryn_typography_table_place text = litryn_typography_table_of(s, c, at);
    const litryn_typography_table_place caption = litryn_typography_table_of(s, c, at + 1);
    const litryn_table_column *widths = caption.columns;
    *out = caption.table;
    CHECK(!text.table && !text.row && !text.cell && !text.ordinal && caption.table &&
          !caption.row && !caption.cell && caption.table->span == seed &&
          !litryn_typography_row_number(s, c, at + 1));
    CHECK(!widths == (seed % 2 == 0));
    CHECK(!widths || (widths[0].kind == 1 + seed % 2 && widths[1].kind == 1 + (seed + 1) % 2));
    return reads_rows(s, c, at + 2, seed, rows, *out, 0);
}

/* The store's tables are the text's; those an edit left are the last store's own records. */
static bool tables_agree(const litryn_typography_store *s, const table_text *t,
                         const litryn_typography_store *last, const table_text *was)
{
    size_t at = SCOPE_CONTEXTS;
    size_t rows = 0; /* Of the last table so far. */
    const litryn_table *table = NULL;
    litryn_typography_cursor c = {0};
    litryn_typography_cursor d = {0};
    for (size_t i = 0; i < t->count; ++i)
    {
        const table_cut *cut = &t->at[i];
        size_t then = SCOPE_CONTEXTS;
        for (size_t k = 0; last && cut->was != SIZE_MAX && k < cut->was; ++k)
        {
            then += table_contexts(&was->at[k]);
        }
        CHECK(!cut->on || reads_rows(s, &c, at, cut->seed, cut->rows, table, rows));
        for (unsigned k = 0; k < cut->tables; ++k)
        {
            const size_t own = k * (table_contexts(cut) / cut->tables);
            CHECK(reads_table(s, &c, at + own, cut->seed + 10 * k, cut->rows, &table));
            CHECK(!last || cut->was == SIZE_MAX ||
                  litryn_typography_table_of(last, &d, then + own + 1).table == table);
            rows = 0;
        }
        for (size_t k = 0; last && cut->was != SIZE_MAX && k < table_contexts(cut); ++k)
        {
            const litryn_typography_table_place now = litryn_typography_table_of(s, &c, at + k);
            const litryn_typography_table_place had =
                litryn_typography_table_of(last, &d, then + k);
            CHECK(now.row == had.row && now.cell == had.cell);
        }
        rows += cut->rows * (cut->on || cut->tables);
        at += table_contexts(cut);
    }
    const litryn_typography_result r = {.store = (litryn_typography_store *)s};
    CHECK(litryn_typography_store_count(s) == at && litryn_typography_summary_matches(&r) &&
          litryn_typography_summary_of(&r).tables);
    return true;
}

/* A new cut of up to two tables of up to three rows, or of as many rows more. */
static table_cut tables_new(void)
{
    static unsigned seed;
    seed += 100;
    const bool on = below(2);
    return (table_cut){.seed = seed,
                       .tables = on ? 0 : (unsigned)below(3),
                       .rows = 1 + (unsigned)below(3),
                       .on = on,
                       .was = SIZE_MAX};
}

/* The text's store, what an edit left of `was` taken from `last`. */
static litryn_result build_tables(litryn_allocator a, const litryn_typography_store *last,
                                  const table_text *was, const table_text *now,
                                  litryn_typography_store *s, bool *refused)
{
    const litryn_typography_cut scope = {SCOPE_CONTEXTS, SCOPE_OCCURRENCES};
    size_t entries;
    litryn_result r = store_new(a, s);
    *refused = false;
    if (r == LITRYN_OK)
    {
        r = last ? litryn_typography_store_share(s, last, (litryn_typography_cut){0}, scope,
                                                 &entries, refused)
                 : add_scope(s);
    }
    for (size_t i = 0; r == LITRYN_OK && !*refused && i < now->count; ++i)
    {
        if (!last || now->at[i].was == SIZE_MAX)
        {
            r = add_cut(s, now, i);
            continue;
        }
        litryn_typography_cut from = scope;
        for (size_t k = 0; k < now->at[i].was; ++k)
        {
            from.context += table_contexts(&was->at[k]);
        }
        litryn_typography_cut to = from;
        for (;; ++i)
        {
            to.context += table_contexts(&now->at[i]);
            if (i + 1 == now->count || now->at[i + 1].was != now->at[i].was + 1)
            {
                break;
            }
        }
        r = litryn_typography_store_share(s, last, from, to, &entries, refused);
    }
    return r == LITRYN_OK && !*refused ? litryn_typography_store_finish(s, SCOPE_OCCURRENCES) : r;
}

/* A table's records go with the text that made them: whatever an edit before them puts in or takes
 * out, its contexts read the same table, row and cell, the last store's own records; and rows made
 * after a cut read the table open round them, whatever text made that. */
static bool tables_with_their_text(void)
{
    static table_text was;
    static table_text now;
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);

    was.count = TABLE_CUTS;
    for (size_t i = 0; i < was.count; ++i)
    {
        was.at[i] = tables_new();
    }
    was.at[0] = (table_cut){.seed = 50, .tables = 1, .rows = 2, .was = SIZE_MAX}; /* It stays. */
    litryn_typography_store last;
    bool refused;
    CHECK(build_tables(a, NULL, NULL, &was, &last, &refused) == LITRYN_OK && !refused &&
          tables_agree(&last, &was, NULL, NULL));
    for (size_t round = 0; round < 40; ++round)
    {
        /* Up to three cuts gone at `at`, and up to four new ones there. */
        const size_t at = 1 + below(was.count - 1);
        size_t gone = below(4);
        gone = gone < was.count - at ? gone : was.count - at;
        now.count = 0;
        for (size_t i = 0; i < was.count; ++i)
        {
            for (size_t k = i == at ? below(5) : 0; k && now.count < TABLE_CUTS; --k)
            {
                now.at[now.count++] = tables_new();
            }
            if ((i < at || i >= at + gone) && now.count < TABLE_CUTS + 2)
            {
                now.at[now.count] = was.at[i];
                now.at[now.count++].was = i;
            }
        }
        litryn_typography_store s;
        const size_t attempts = state.attempts;
        CHECK(build_tables(a, &last, &was, &now, &s, &refused) == LITRYN_OK && !refused &&
              tables_agree(&s, &now, &last, &was));
        const size_t taken = state.attempts - attempts;
        for (size_t fail = 1; round < 3 && fail <= taken; ++fail)
        {
            litryn_typography_store t;
            state.fail_on_attempt = state.attempts + fail;
            CHECK(build_tables(a, &last, &was, &now, &t, &refused) == LITRYN_ERROR_OUT_OF_MEMORY);
            litryn_typography_contexts_destroy(&t);
        }
        state.fail_on_attempt = 0;
        litryn_typography_contexts_destroy(&last);
        last = s;
        was = now;
    }
    litryn_typography_contexts_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS a table's records are read where its text is taken to");
    return true;
}

/* Gradients are numbered through the text: the last ones are taken where as many stand before
 * them, and refused past the last or where more do. */
static bool gradients_taken(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_typography_store last;
    litryn_typography_store s;
    CHECK(store_new(a, &last) == LITRYN_OK && store_new(a, &s) == LITRYN_OK);
    for (unsigned k = 1; k <= 5; ++k)
    {
        const litryn_gradient g = {.count = k};
        CHECK(litryn_vector_append(&last.gradients, &g, 1) == LITRYN_OK);
    }
    bool refused = true;
    CHECK(litryn_typography_gradients_take(&s, &last, 0, &refused) == LITRYN_OK && !refused);
    CHECK(litryn_typography_gradients_take(&s, &last, 3, &refused) == LITRYN_OK && !refused &&
          s.gradients.length == 3 && litryn_typography_gradients_equal(&s, &last, 0, 3));
    CHECK(litryn_typography_gradients_take(&s, &last, 6, &refused) == LITRYN_OK && refused);
    CHECK(litryn_typography_gradients_take(&s, &last, 2, &refused) == LITRYN_OK && refused &&
          s.gradients.length == 3);
    CHECK(!litryn_typography_gradients_equal(&s, &last, 0, 4));
    state.fail_on_attempt = state.attempts + 1;
    CHECK(litryn_typography_gradients_take(&s, &last, 5, &refused) == LITRYN_ERROR_OUT_OF_MEMORY ||
          s.gradients.length == 5);
    state.fail_on_attempt = 0;
    CHECK(litryn_typography_gradients_take(&s, &last, 5, &refused) == LITRYN_OK && !refused &&
          litryn_typography_gradient_in(&s, 5)->count == 5 &&
          !litryn_typography_gradient_in(&s, 6) && !litryn_typography_gradient_in(&s, 0));
    litryn_typography_contexts_destroy(&s);
    litryn_typography_contexts_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS gradients are taken where as many stand before them");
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
    return strings_stay() && tables_with_their_text() && gradients_taken() && refusals() &&
                   locality() && random_edits() && nested_edits()
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
