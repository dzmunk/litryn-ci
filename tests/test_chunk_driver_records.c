#include "chunk_driver.h"
#include "test.h"

#include <stdint.h>

/* A model of a stage whose chunks hold records: a list of items, each a chunk of one item made
 * from the item's node, holding a record of its content. Records are reference counted and made
 * in a store of their own, as a session's are, apart from the sequences and from what a walk uses
 * while it runs. */
#define ITEMS 40u

typedef struct record
{
    litryn_allocator allocator;
    size_t references;
    litryn_u64 content;
} record;

static void record_hold(void *user, const void *at)
{
    (void)user;
    ++((record *)(void *)at)->references;
}

static void record_drop(void *user, const void *at)
{
    (void)user;
    record *r = (record *)(void *)at;
    if (--r->references == 0)
    {
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(record));
    }
}

static const litryn_driver_records held_records = {.hold = record_hold, .drop = record_drop};

typedef struct item
{
    litryn_u64 identity, content;
} item;

typedef struct runs_model
{
    item items[ITEMS + 8];
    size_t count;
    size_t at, was, now; /* The last replacement: items [at, at + was) became [at, at + now). */
    litryn_allocator store;
    size_t made, verified;
    size_t alone_below; /* A taken chunk from here on cannot be made alone. */
} runs_model;

static void runs_init(runs_model *m, litryn_allocator store)
{
    *m = (runs_model){.count = ITEMS, .store = store, .alone_below = SIZE_MAX};
    for (size_t i = 0; i < ITEMS; ++i)
    {
        m->items[i] = (item){.identity = (litryn_u64)i + 1, .content = 100 + (litryn_u64)i};
    }
}

static void runs_replace(runs_model *m, size_t at, size_t was, const item *made, size_t now)
{
    memmove(&m->items[at + now], &m->items[at + was], (m->count - at - was) * sizeof(item));
    if (now)
    {
        memcpy(&m->items[at], made, now * sizeof(item));
    }
    m->count = m->count - was + now;
    m->at = at;
    m->was = was;
    m->now = now;
}

static litryn_result add_item(runs_model *m, litryn_driver_build *b, size_t i)
{
    const size_t count[LITRYN_DRIVER_SPACES] = {1};
    litryn_result s = litryn_driver_build_chunk(b, m->items[i].identity, count, NULL);
    record *r = NULL;
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(m->store, sizeof(*r), _Alignof(record), (void **)&r);
    }
    if (s == LITRYN_OK)
    {
        *r = (record){.allocator = m->store, .references = 1, .content = m->items[i].content};
        s = litryn_driver_build_record(b, r);
        record_drop(NULL, r); /* The build holds it now, or it is gone. */
    }
    return s;
}

static litryn_result runs_full(runs_model *m, litryn_allocator a, litryn_record_ids *ids,
                               litryn_driver_sequence **out)
{
    litryn_driver_build b;
    litryn_result s = litryn_driver_build_init_records(&b, a, 0, NULL, &held_records, ids);
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; s == LITRYN_OK && i < m->count; ++i)
    {
        s = add_item(m, &b, i);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(&b);
        return s;
    }
    return litryn_driver_build_commit(&b, out);
}

static litryn_result runs_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

/* The replaced run made as the items now in its place; a taken chunk, checked, as the item now at
 * its place. */
static litryn_result runs_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    runs_model *m = user;
    (void)prefix;
    (void)bases;
    *made = true;
    if (why == LITRYN_DRIVER_NAMED && at == m->at && *to == m->at + m->was)
    {
        litryn_result s = LITRYN_OK;
        for (size_t i = m->at; s == LITRYN_OK && i < m->at + m->now; ++i)
        {
            ++m->made;
            s = add_item(m, build, i);
        }
        return s;
    }
    if (why != LITRYN_DRIVER_VERIFY || *to != at + 1 || (at >= m->at && at < m->at + m->was))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (at >= m->alone_below)
    {
        *made = false;
        return LITRYN_OK;
    }
    ++m->verified;
    return add_item(m, build, at < m->at ? at : at - m->was + m->now);
}

/* Records of equal content share a shape; a few of unequal content do too. */
static void runs_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = chunk->record ? ((const record *)chunk->record)->content % 4 : 0;
}

static litryn_result runs_equal(void *user, const litryn_driver_chunk *made,
                                const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const record *x = made->record;
    const record *y = candidate->record;
    *equal = x && y && x->content == y->content;
    return LITRYN_OK;
}

/* The items as they are, made from nothing: verify's cold oracle. */
static litryn_result runs_cold(void *user, litryn_allocator allocator,
                               litryn_driver_sequence **cold)
{
    return runs_full(user, allocator, NULL, cold);
}

static litryn_driver_stage runs_stage(runs_model *m, litryn_record_ids *ids, bool verify)
{
    return (litryn_driver_stage){.user = m,
                                 .read = runs_read,
                                 .make = runs_make,
                                 .shape = runs_shape,
                                 .equal = runs_equal,
                                 .ids = ids,
                                 .verify = verify,
                                 .cold = runs_cold};
}

static const record *record_at(const litryn_driver_sequence *s, size_t i, litryn_u64 *id)
{
    litryn_driver_chunk c;
    CHECK(litryn_driver_sequence_chunk(s, i, &c) == LITRYN_OK);
    *id = c.id;
    return c.record;
}

/* The walk equals a full build of the model: chunk for chunk, each record's content the item's. */
static void runs_check(const runs_model *m, const litryn_driver_sequence *now)
{
    CHECK(litryn_driver_sequence_count(now) == m->count);
    for (size_t i = 0; i < m->count; ++i)
    {
        litryn_driver_chunk c;
        CHECK(litryn_driver_sequence_chunk(now, i, &c) == LITRYN_OK);
        CHECK(c.identity == m->items[i].identity && c.record &&
              ((const record *)c.record)->content == m->items[i].content);
    }
}

static void new_chunks_take_new_ids_and_taken_ones_keep_theirs(void)
{
    test_allocator_state store_state = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, test_allocator_make(&store_state));
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    CHECK(ids.next == ITEMS && store_state.live_count == ITEMS);
    for (size_t i = 0; i < ITEMS; ++i)
    {
        litryn_u64 id = 0;
        CHECK(record_at(last, i, &id) && id == (litryn_u64)i + 1);
    }
    /* A letter in item 7: its chunk made anew, with a new id; every other taken with its own. */
    const item letter = {.identity = 1007, .content = 7777};
    runs_replace(&m, 7, 1, &letter, 1);
    const litryn_u64 named = 8;
    const litryn_driver_change change = {.identities = &named, .count = 1};
    const litryn_driver_stage stage = runs_stage(&m, &ids, false);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.made == 1 && report.backdated == 0 && report.taken == ITEMS - 1 && !report.held);
    CHECK(report.runs == 2 && ids.next == ITEMS + 1);
    CHECK(report.gone.count == 1 && report.gone.identities[0] == 8);
    runs_check(&m, now);
    for (size_t i = 0; i < ITEMS; ++i)
    {
        litryn_u64 was = 0;
        litryn_u64 id = 0;
        const record *before = record_at(last, i, &was);
        const record *after = record_at(now, i, &id);
        CHECK(i == 7 ? id == ITEMS + 1 && after != before : id == was && after == before);
    }
    /* Counted per run taken, never per chunk: two runs, one chunk made. */
    litryn_stage_count count = {0};
    litryn_driver_report_count(&report, &count);
    CHECK(count.made == 1 && count.walked == 2 && count.copied == 0 &&
          count.compared == report.reads + report.equal_calls);
    litryn_driver_sequence_drop(last);
    /* The replaced record is held while the block holding its entry is, which the new sequence
     * shares: at most that one more. */
    CHECK(store_state.live_count <= ITEMS + 1);
    runs_check(&m, now);
    litryn_driver_sequence_drop(now);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
}

static void a_made_chunk_equal_to_one_it_replaced_stands_for_it(void)
{
    test_allocator_state store_state = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, test_allocator_make(&store_state));
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    /* Item 7 named, made the same: it stands for the last chunk, and the last sequence is held
     * again; no id is drawn and nothing is gone. */
    const item same = m.items[7];
    runs_replace(&m, 7, 1, &same, 1);
    const litryn_u64 seven = 8;
    litryn_driver_change change = {.identities = &seven, .count = 1};
    const litryn_driver_stage stage = runs_stage(&m, &ids, false);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
    CHECK(now == last && report.held && report.made == 1 && report.backdated == 1);
    CHECK(ids.next == ITEMS && report.gone.count == 0);
    litryn_stage_count count = {0};
    litryn_driver_report_count(&report, &count);
    CHECK(count.made == 0 && count.compared == report.equal_calls);
    litryn_driver_sequence_drop(now);
    /* Items 10..12 named, made as four: a new item, then the three with new nodes but the same
     * content, each standing for the one it equals; and one whose content equals item 0's, which
     * is not among those replaced, so it is new. */
    const item four[] = {{.identity = 2000, .content = 5000},
                         {.identity = 2001, .content = 110},
                         {.identity = 2002, .content = 111},
                         {.identity = 2003, .content = 112},
                         {.identity = 2004, .content = 100}};
    runs_replace(&m, 10, 3, four, 5);
    const litryn_u64 three[] = {12, 11, 13};
    change = (litryn_driver_change){.identities = three, .count = 3};
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.made == 5 && report.backdated == 3 && !report.held && report.gone.count == 0);
    /* Candidates are the three replaced alone, found by shape. */
    CHECK(report.equal_calls >= 3 && report.equal_calls <= 5 * 3);
    CHECK(ids.next == ITEMS + 2);
    runs_check(&m, now);
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_u64 was = 0;
        litryn_u64 id = 0;
        const record *before = record_at(last, 10 + i, &was);
        CHECK(record_at(now, 11 + i, &id) == before && id == was);
    }
    litryn_u64 id = 0;
    const record *first = record_at(last, 0, &id);
    CHECK(record_at(now, 10, &id) && id == ITEMS + 1);
    CHECK(record_at(now, 14, &id) != first && id == ITEMS + 2);
    litryn_driver_sequence_drop(last);
    litryn_driver_sequence_drop(now);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
}

static void verify_makes_every_taken_chunk_and_refuses_a_difference(void)
{
    test_allocator_state store_state = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, test_allocator_make(&store_state));
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    const item letter = {.identity = 1007, .content = 7777};
    runs_replace(&m, 7, 1, &letter, 1);
    const litryn_u64 named = 8;
    const litryn_driver_change change = {.identities = &named, .count = 1};
    litryn_driver_stage stage = runs_stage(&m, &ids, true);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.verified == ITEMS - 1 && m.verified == ITEMS - 1);
    runs_check(&m, now);
    litryn_driver_sequence_drop(now);
    /* A taken chunk the stage cannot make alone is still taken, and checked by the sequence made
     * cold: verify never changes what the walk takes. */
    m.alone_below = 30;
    stage.verify = false;
    litryn_driver_report plain;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &plain, &now) == LITRYN_OK && now);
    litryn_driver_sequence_drop(now);
    stage.verify = true;
    m.verified = 0;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.outcome == plain.outcome && report.outcome == LITRYN_DRIVER_TAKEN &&
          report.made == plain.made && report.taken == plain.taken && report.runs == plain.runs);
    CHECK(report.verified == 29 && m.verified == 29 && report.verified_cold == ITEMS &&
          !plain.verified && !plain.verified_cold);
    runs_check(&m, now);
    litryn_driver_sequence_drop(now);
    /* A stale chunk past those it can make alone: the cold compare refuses, leaving nothing. */
    m.items[35].content = 9999;
    const size_t cold_live = state.live_count;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now && state.live_count == cold_live);
    m.items[35].content = 135;
    /* Nothing could check it without the cold oracle: the walk is refused. */
    stage.cold = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now && state.live_count == cold_live);
    stage.cold = runs_cold;
    m.alone_below = SIZE_MAX;
    /* An input the stage did not declare: item 20 changed, nothing names it. Taken unchecked, it
     * is stale; verify refuses, leaving nothing. */
    m.items[20].content = 9999;
    stage.verify = false;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    litryn_driver_sequence_drop(now);
    const size_t live = state.live_count;
    const size_t stored = store_state.live_count;
    stage.verify = true;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now && state.live_count == live && store_state.live_count == stored);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
}

/* Records outlive the publication that made them: a walk's own allocator holds nothing once it
 * returns, the sequences hold the records, and every record is dropped with its last sequence,
 * in whatever order they go, before the store they were made in. */
static void records_live_in_their_store_and_go_with_their_last_holder(void)
{
    test_allocator_state store_state = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, test_allocator_make(&store_state));
    litryn_record_ids ids = {0};
    litryn_driver_sequence *held[4] = {NULL};
    CHECK(runs_full(&m, a, &ids, &held[0]) == LITRYN_OK);
    for (size_t k = 1; k < 4; ++k)
    {
        test_allocator_state publication_state = {0};
        const item letter = {.identity = 3000 + k, .content = 6000 + k};
        const litryn_u64 named = m.items[5 * k].identity;
        runs_replace(&m, 5 * k, 1, &letter, 1);
        const litryn_driver_change change = {.identities = &named, .count = 1};
        const litryn_driver_stage stage = runs_stage(&m, &ids, false);
        litryn_driver_report report;
        CHECK(litryn_driver_walk(test_allocator_make(&publication_state), held[k - 1], &change,
                                 &stage, &report, &held[k]) == LITRYN_OK);
        CHECK(publication_state.live_count == 0);
        runs_check(&m, held[k]);
    }
    /* The sequences share their unchanged records: the first's and one more each. */
    CHECK(store_state.live_count == ITEMS + 3);
    litryn_driver_sequence_drop(held[2]);
    litryn_driver_sequence_drop(held[0]);
    runs_check(&m, held[3]);
    litryn_driver_sequence_drop(held[3]);
    CHECK(store_state.live_count > 0);
    litryn_driver_sequence_drop(held[1]);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
}

static void a_failed_walk_leaves_its_records_and_gives_no_id(void)
{
    size_t failed = 0;
    for (size_t attempt = 1;; ++attempt)
    {
        /* Records, sequences and the walk in one allocator, each of the walk's allocations
         * failed in turn. */
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        runs_model m;
        runs_init(&m, a);
        litryn_record_ids ids = {0};
        litryn_driver_sequence *last = NULL;
        CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
        const item made[] = {{.identity = 2000, .content = 5000},
                             {.identity = 2001, .content = 110},
                             {.identity = 2002, .content = 111}};
        runs_replace(&m, 10, 2, made, 3);
        const litryn_u64 named[] = {11, 12};
        const litryn_driver_change change = {.identities = named, .count = 2};
        const litryn_driver_stage stage = runs_stage(&m, &ids, attempt % 2 == 0);
        const size_t before = state.live_count;
        state.fail_on_attempt = state.attempts + attempt;
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        const litryn_result s = litryn_driver_walk(a, last, &change, &stage, &report, &now);
        const bool reached = state.attempts >= state.fail_on_attempt;
        state.fail_on_attempt = 0;
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        if (s != LITRYN_OK)
        {
            /* Nothing is left, and an id it drew is given to no chunk anyone holds: the next
             * walk's new chunk takes a later one. */
            CHECK(!now && state.live_count == before && ids.next >= ITEMS);
            const litryn_u64 drawn = ids.next;
            CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
            litryn_u64 id = 0;
            CHECK(record_at(now, 10, &id) && id == drawn + 1);
            ++failed;
        }
        CHECK(now && report.backdated == 2);
        runs_check(&m, now);
        litryn_driver_sequence_drop(now);
        CHECK(state.live_count == before);
        litryn_driver_sequence_drop(last);
        CHECK(state.live_count == 0);
        if (!reached)
        {
            break;
        }
    }
    CHECK(failed > 0);
    /* A counter that has given its last id refuses, leaving nothing and itself as it was. */
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, a);
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, NULL, &last) == LITRYN_OK);
    const item letter = {.identity = 1007, .content = 7777};
    runs_replace(&m, 7, 1, &letter, 1);
    const litryn_u64 named = 8;
    const litryn_driver_change change = {.identities = &named, .count = 1};
    litryn_record_ids ids = {.next = UINT64_MAX};
    const litryn_driver_stage stage = runs_stage(&m, &ids, false);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    const size_t before = state.live_count;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_ERROR_LIMIT);
    CHECK(!now && ids.next == UINT64_MAX && state.live_count == before);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

/* A chunk given its id keeps it, whatever the build's ids; one given none takes the next. */
static void a_chunk_given_its_id_keeps_it(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, a);
    litryn_record_ids ids = {.next = 10};
    litryn_driver_build b;
    CHECK(litryn_driver_build_init_records(&b, a, 0, NULL, &held_records, &ids) == LITRYN_OK);
    CHECK(litryn_driver_build_id(&b, 5) == LITRYN_ERROR_INVALID_ARGUMENT); /* No chunk yet. */
    CHECK(add_item(&m, &b, 0) == LITRYN_OK &&
          litryn_driver_build_id(&b, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_driver_build_id(&b, 500) == LITRYN_OK);
    CHECK(litryn_driver_build_id(&b, 501) == LITRYN_ERROR_INVALID_ARGUMENT); /* One a chunk. */
    CHECK(add_item(&m, &b, 1) == LITRYN_OK);
    litryn_driver_sequence *s = NULL;
    CHECK(litryn_driver_build_commit(&b, &s) == LITRYN_OK);
    litryn_driver_chunk c0, c1;
    CHECK(litryn_driver_sequence_chunk(s, 0, &c0) == LITRYN_OK &&
          litryn_driver_sequence_chunk(s, 1, &c1) == LITRYN_OK);
    CHECK(c0.id == 500 && c1.id == 11 && ids.next == 11);
    litryn_driver_sequence_drop(s);
    CHECK(state.live_count == 0);
}

int main(void)
{
    a_chunk_given_its_id_keeps_it();
    new_chunks_take_new_ids_and_taken_ones_keep_theirs();
    a_made_chunk_equal_to_one_it_replaced_stands_for_it();
    verify_makes_every_taken_chunk_and_refuses_a_difference();
    records_live_in_their_store_and_go_with_their_last_holder();
    a_failed_walk_leaves_its_records_and_gives_no_id();
    puts("chunk driver record tests passed");
    return 0;
}
