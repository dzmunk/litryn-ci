#include "chunk_driver.h"
#include "chunk_key_index.h"
#include "driver_rows.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

/* Force collisions. A record's full content still decides the match. */
static bool record_key(void *user, const void *at, size_t i, litryn_u64 *key)
{
    (void)user;
    const litryn_u64 value = ((const record *)at)->content;
    *key = i ? value + 5 : value % 5;
    /* Some records repeat the exact key. Exercise both short key
     * sets and the sorted batch with the same two distinct keys. */
    return i < (value >= 600 && value < 600 + ITEMS ? (value % 2 ? 3u : 8u) : 2u);
}

static size_t record_charge(void *user, const void *at)
{
    (void)user;
    return (size_t)((const record *)at)->content;
}

static const litryn_driver_records held_records = {.hold = record_hold,
                                                   .drop = record_drop,
                                                   .key = record_key,
                                                   .charge = record_charge};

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
    const litryn_driver_chunk *retain; /* The last item of the replacement keeps this record. */
    size_t alone_below;                /* A taken chunk from here on cannot be made alone. */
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
            if (m->retain && i + 1 == m->at + m->now)
            {
                const size_t count[LITRYN_DRIVER_SPACES] = {1};
                s = litryn_driver_build_chunk(build, m->items[i].identity, count, NULL);
                s = s == LITRYN_OK ? litryn_driver_build_retain(build, m->retain) : s;
            }
            else
            {
                s = add_item(m, build, i);
            }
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
typedef struct search
{
    size_t at;
    litryn_u64 content;
    size_t seen;
} search;

static bool matches(void *user, size_t i, const void *at)
{
    search *q = user;
    const litryn_u64 value = ((const record *)at)->content;
    CHECK(value % 5 == q->content % 5);
    ++q->seen;
    return value == q->content && i == q->at;
}

static void runs_check(const runs_model *m, const litryn_driver_sequence *now)
{
    CHECK(litryn_driver_sequence_count(now) == m->count);
    size_t bases[LITRYN_DRIVER_SPACES];
    size_t cost = 0;
    const size_t slot = LITRYN_DRIVER_SPACES - 1;
    litryn_driver_sequence_totals(now, bases);
    CHECK(!bases[slot] && bases[0] == m->count);
    CHECK(litryn_driver_sequence_find(now, slot, 0) == m->count);
    for (size_t i = 0; i <= m->count; ++i)
    {
        CHECK(litryn_driver_sequence_bases(now, i, bases) == cost);
        CHECK(!bases[slot] && bases[0] == i);
        if (i < m->count)
        {
            cost += (size_t)m->items[i].content;
        }
    }
    for (size_t i = 0; i < m->count; ++i)
    {
        litryn_driver_chunk c;
        CHECK(litryn_driver_sequence_chunk(now, i, &c) == LITRYN_OK);
        CHECK(!c.count[slot] && !c.base[slot]);
        search q = {.at = i, .content = m->items[i].content};
        /* From any chunk on and round to it: each record of the key once until this one. */
        for (size_t from = 0; from <= m->count; ++from)
        {
            size_t expected = 0;
            size_t j = from < m->count ? from : 0;
            for (;; j = j + 1 < m->count ? j + 1 : 0)
            {
                expected += m->items[j].content % 5 == q.content % 5;
                if (j == i)
                {
                    break;
                }
            }
            q.seen = 0;
            CHECK(litryn_driver_sequence_lookup(now, q.content % 5, from, matches, &q) == i);
            CHECK(q.seen == expected);
        }
        CHECK(litryn_driver_sequence_lookup(now, q.content % 5, SIZE_MAX, matches, &q) == i);
        CHECK(litryn_driver_sequence_lookup(now, q.content + 5, i, matches, &q) == i);
        CHECK(c.identity == m->items[i].identity && c.record &&
              ((const record *)c.record)->content == m->items[i].content);
    }
}

static void storage_charges_preserve_the_stage_counts(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_driver_build b;
    litryn_driver_sequence *s = NULL;
    size_t counts[LITRYN_DRIVER_SPACES] = {0};
    counts[LITRYN_DRIVER_SPACES - 1] = 1;
    CHECK(litryn_driver_build_init_records(&b, a, 0, NULL, &held_records, NULL) == LITRYN_OK);
    CHECK(litryn_driver_build_chunk(&b, 1, counts, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_driver_build_destroy(&b);
    CHECK(litryn_driver_build_init(&b, a, 0, NULL) == LITRYN_OK);
    CHECK(litryn_driver_build_chunk(&b, 1, counts, NULL) == LITRYN_OK);
    CHECK(litryn_driver_build_commit(&b, &s) == LITRYN_OK);
    CHECK(!litryn_driver_sequence_bases(s, 1, counts) && counts[LITRYN_DRIVER_SPACES - 1] == 1);
    litryn_driver_sequence_drop(s);
    runs_model m;
    runs_init(&m, a);
    m.items[1].content = SIZE_MAX;
    s = NULL;
    litryn_record_ids ids = {0};
    CHECK(runs_full(&m, a, &ids, &s) == LITRYN_ERROR_OVERFLOW && !s);
    CHECK(!state.live_count);
}

static void readers_follow_records_and_identities(void)
{
    test_allocator_state store_state = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, test_allocator_make(&store_state));
    litryn_record_ids ids = {0};
    litryn_driver_sequence *s = NULL;
    CHECK(runs_full(&m, a, &ids, &s) == LITRYN_OK);
    litryn_driver_cursor c;
    CHECK(litryn_driver_cursor_begin(s, 3, &c) == LITRYN_OK);
    for (size_t i = 3; i < ITEMS; ++i)
    {
        litryn_u64 id = 0;
        CHECK(c.index == i && litryn_driver_cursor_record(&c) == record_at(s, i, &id));
        litryn_driver_cursor_next(&c);
        CHECK(!c.base[LITRYN_DRIVER_SPACES - 1]);
    }
    CHECK(c.index == ITEMS && !litryn_driver_cursor_record(&c));
    litryn_driver_cursor_next(&c); /* Past the last it stays. */
    CHECK(c.index == ITEMS && !litryn_driver_cursor_record(NULL));
    litryn_driver_reader reader = {0};
    for (size_t i = ITEMS; i-- > 0;)
    {
        litryn_u64 id = 0;
        CHECK(litryn_driver_record_at(s, &reader, i) == record_at(s, i, &id));
        litryn_u64 name = 0;
        CHECK(litryn_driver_identity_at(s, &reader, i, &name) == LITRYN_OK &&
              name == m.items[i].identity);
    }
    litryn_u64 untouched = 17;
    CHECK(litryn_driver_identity_at(s, &reader, ITEMS, &untouched) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          untouched == 17);
    CHECK(litryn_driver_identity_at(s, &reader, 0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!litryn_driver_record_at(s, &reader, ITEMS));
    CHECK(!litryn_driver_record_at(s, NULL, 0));
    CHECK(!litryn_driver_record_at(NULL, &reader, 0));
    litryn_driver_sequence_drop(s);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
}

/* A cursor must cross from a retained view to the new record and back
 * to a retained view without losing the bases of its current chunk. */
static void a_cursor_keeps_bases_across_views(void)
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
    const litryn_driver_stage stage = runs_stage(&m, &ids, false);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    litryn_driver_cursor c;
    litryn_driver_cursor prior = {0};
    CHECK(litryn_driver_cursor_begin(now, 2, &c) == LITRYN_OK);
    for (size_t i = 2; i < ITEMS; ++i)
    {
        litryn_driver_chunk at;
        litryn_driver_chunk want;
        CHECK(c.index == i && !c.base[LITRYN_DRIVER_SPACES - 1]);
        CHECK(litryn_driver_cursor_chunk(&c, &at) &&
              litryn_driver_sequence_chunk(now, i, &want) == LITRYN_OK &&
              !memcmp(at.base, want.base, sizeof(at.base)));
        CHECK(want.record && litryn_driver_cursor_record(&c) == want.record);
        litryn_driver_chunk old;
        const bool found = litryn_driver_cursor_read_unique(last, &prior, at.identity, &old);
        CHECK(found == (i != 7));
        if (found)
        {
            CHECK(old.index == i && old.record == at.record && prior.index == i + 1);
            CHECK(litryn_driver_sequence_chunk(last, i, &want) == LITRYN_OK &&
                  !memcmp(old.base, want.base, sizeof(old.base)));
        }
        litryn_driver_cursor_next(&c);
    }
    CHECK(!litryn_driver_cursor_record(&c) && c.index == ITEMS);
    litryn_driver_chunk old;
    CHECK(!litryn_driver_cursor_read_unique(last, &prior, 0, &old));
    CHECK(litryn_driver_cursor_read_unique(last, &prior, 3, &old) && old.index == 2);
    CHECK(litryn_driver_cursor_read_unique(now, &prior, letter.identity, &old) && old.index == 7);
    litryn_driver_sequence_drop(now);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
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

/* All candidates have the same shape. Leave the first available
 * for the last match and claim the intervening run in order. */
static void repeated_records_skip_claimed_candidates(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, a);
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    litryn_u64 named[ITEMS];
    item made[ITEMS];
    for (size_t i = 0; i < ITEMS; ++i)
    {
        named[i] = m.items[i].identity;
        m.items[i].content = i ? 100 : 104;
        made[i] = (item){.identity = 2000 + i, .content = i + 1 == ITEMS ? 104 : 100};
    }
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    runs_replace(&m, 0, ITEMS, made, ITEMS);
    const litryn_driver_change change = {.identities = named, .count = ITEMS};
    const litryn_driver_stage stage = runs_stage(&m, &ids, false);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.backdated == ITEMS && !report.gone.count && ids.next == ITEMS);
    CHECK(report.equal_calls == 2 * ITEMS - 1 && report.candidate_visits <= (size_t)3 * ITEMS);
    for (size_t i = 0; i < ITEMS; ++i)
    {
        litryn_u64 was = 0;
        litryn_u64 id = 0;
        const record *before = record_at(last, (i + 1) % ITEMS, &was);
        CHECK(record_at(now, i, &id) == before && id == was);
    }
    litryn_driver_sequence_drop(now);
    litryn_driver_sequence_drop(last);
    CHECK(!state.live_count && !state.metadata_error);
}

/* Change two ranges with an untouched gap. A third range may attempt a
 * duplicate claim. The first range contains equal shape keys in a different
 * order from its source indices. */
static litryn_result moving_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                 unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    runs_model *m = user;
    if (why != LITRYN_DRIVER_NAMED)
    {
        CHECK(!litryn_driver_build_named(build, 6));
        return runs_make(user, build, at, to, why, prefix, bases, made);
    }
    /* Both replacements remain named before and after the crossing.
     * Their gap and an out-of-range position never are. */
    CHECK(litryn_driver_build_named(build, 6) && litryn_driver_build_named(build, 10));
    CHECK(!litryn_driver_build_named(build, 11) && !litryn_driver_build_named(build, 21));
    CHECK(litryn_driver_build_named(build, 22) && !litryn_driver_build_named(build, SIZE_MAX));
    *made = true;
    if (at == 6)
    {
        for (size_t i = at; i < *to; ++i)
        {
            const litryn_result s = add_item(m, build, i);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
        return LITRYN_OK;
    }
    CHECK(at == 22 || at == 31);
    CHECK(litryn_driver_build_displaced(build, m->retain) ==
          (at == 22 && m->items[7].content != 107));
    const size_t count[LITRYN_DRIVER_SPACES] = {1};
    const litryn_result s = litryn_driver_build_chunk(build, m->items[at].identity, count, NULL);
    return s == LITRYN_OK ? litryn_driver_build_retain(build, m->retain) : s;
}

static void a_moved_record_leaves_the_change_once(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, a);
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    litryn_driver_chunk old;
    CHECK(litryn_driver_sequence_chunk(last, 7, &old) == LITRYN_OK);
    m.retain = &old;
    const litryn_u64 names[] = {7, 8, 9, 10, 11, 23, 32};
    litryn_driver_change change = {.identities = names, .count = 6};
    litryn_driver_stage stage = runs_stage(&m, &ids, true);
    stage.make = moving_make;
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    m.items[22] = m.items[7];
    m.items[7] = (item){.identity = 71, .content = 777};
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.backdated == 5 && report.gone.count == 1 && report.gone.identities[0] == 23);
    litryn_u64 id = 0;
    CHECK(record_at(now, 22, &id) == old.record && id == old.id && ids.next == ITEMS + 1);
    runs_check(&m, now);
    litryn_driver_sequence_drop(now);
    now = NULL;
    /* The later replacement cannot take the same occurrence twice. */
    m.items[31] = m.items[22];
    change.count = 7;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !now);
    /* Nor can it take one the earlier replacement matched by value. */
    change.count = 6;
    m.items[7].content = 107;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !now);
    litryn_driver_sequence_drop(last);
    CHECK(!state.live_count && !state.metadata_error);
}

/* An inserted twin precedes the retained item. Only the twin needs an id. */
static void a_retained_occurrence_claims_its_record_first(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, a);
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    litryn_driver_chunk old;
    CHECK(litryn_driver_sequence_chunk(last, 7, &old) == LITRYN_OK);
    m.retain = &old;
    const item made[] = {{.identity = 1007, .content = m.items[7].content}, m.items[7]};
    runs_replace(&m, 7, 1, made, 2);
    const litryn_driver_change change = {.identities = &old.identity, .count = 1};
    const litryn_driver_stage stage = runs_stage(&m, &ids, true);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
    CHECK(report.backdated == 1 && !report.gone.count && ids.next == ITEMS + 1);
    CHECK(report.candidate_visits == 0);
    litryn_u64 id = 0;
    CHECK(record_at(now, 7, &id) != old.record && id == ITEMS + 1);
    CHECK(record_at(now, 8, &id) == old.record && id == old.id);
    runs_check(&m, now);
    litryn_driver_sequence_drop(now);
    now = NULL;
    m.items[8].identity = 3000;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !now);
    litryn_driver_sequence_drop(last);
    CHECK(!state.live_count && !state.metadata_error);
}

/* A wider invalidation includes unchanged records around a growth or shrink.
 * The index sees only the inserted or removed node and its two record keys. */
static void resized_keys(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    for (size_t edge = 0; edge < 3; ++edge)
    {
        runs_model m;
        runs_init(&m, a);
        litryn_record_ids ids = {0};
        litryn_driver_sequence *last = NULL;
        CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
        const litryn_driver_stage stage = runs_stage(&m, &ids, true);
        const size_t gap = edge * (ITEMS / 2);
        for (size_t remove = 0; remove < 2; ++remove)
        {
            litryn_u64 named[ITEMS + 1];
            for (size_t i = 0; i < m.count; ++i)
            {
                named[i] = m.items[i].identity;
            }
            item made[ITEMS + 1];
            for (size_t i = 0; i < ITEMS; ++i)
            {
                made[i + (!remove && i >= gap)] = m.items[i + (remove && i >= gap)];
            }
            if (!remove)
            {
                made[gap] = (item){.identity = 4000, .content = 7777};
            }
            const litryn_driver_change change = {.identities = named, .count = m.count};
            runs_replace(&m, 0, m.count, made, ITEMS + !remove);
            litryn_driver_sequence *now = NULL;
            litryn_driver_report report;
            CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
            runs_check(&m, now);
            CHECK(report.index_ops == 3 && !report.index_shared && !report.relabelled);
            litryn_driver_sequence_drop(last);
            last = now;
        }
        litryn_driver_sequence_drop(last);
        CHECK(!state.live_count && !state.metadata_error);
    }
}

static void changed_record_keys_keep_the_other_indexes(void)
{
    test_allocator_state store = {0};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    runs_model m;
    runs_init(&m, test_allocator_make(&store));
    litryn_record_ids ids = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(runs_full(&m, a, &ids, &last) == LITRYN_OK);
    /* Each item keeps its node and its colliding key, but changes
     * its exact key. Only that key leaves and enters the index. */
    litryn_u64 named[ITEMS];
    item made[ITEMS];
    for (size_t i = 0; i < ITEMS; ++i)
    {
        named[i] = m.items[i].identity;
        made[i] = m.items[i];
        made[i].content += 500;
    }
    runs_replace(&m, 0, ITEMS, made, ITEMS);
    const litryn_driver_change change = {.identities = named, .count = ITEMS};
    const litryn_driver_stage stage = runs_stage(&m, &ids, true);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
    CHECK(report.index_ops == (size_t)2 * ITEMS && !report.index_shared && !report.relabelled);
    runs_check(&m, now);
    litryn_driver_sequence_drop(now);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0 && store.live_count == 0);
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
    /* A reader also revisited two neighbours before and three after.
     * Retain the edit at its own position even with equal records inside. */
    litryn_edit_range widened = {8, 16, 10};
    const litryn_rows old_rows = {.sequence = last};
    const litryn_rows new_rows = {.sequence = now};
    CHECK(litryn_rows_tighten(&old_rows, &new_rows, runs_equal, &m, (litryn_edit_range){10, 13, 5},
                              10, &widened) == LITRYN_OK);
    CHECK(widened.start == 10 && widened.end == 13 && widened.length == 5);
    CHECK(litryn_rows_tighten(&new_rows, &old_rows, runs_equal, &m, (litryn_edit_range){10, 15, 3},
                              10, &(litryn_edit_range){8, 18, 8}) == LITRYN_OK);
    CHECK(litryn_rows_tighten(&old_rows, &new_rows, runs_equal, &m, (litryn_edit_range){10, 13, 4},
                              10, &widened) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* The next window follows an insertion of two rows. Its neighbours
     * must be checked two rows farther on in the new sequence. */
    litryn_edit_range after = {17, 22, 5};
    CHECK(litryn_rows_tighten(&old_rows, &new_rows, runs_equal, &m, (litryn_edit_range){19, 20, 1},
                              21, &after) == LITRYN_OK);
    CHECK(after.start == 19 && after.end == 20 && after.length == 1);
    /* One like item 0's, with a record of its own, stands where item 0 stood; the one after it
     * would not. */
    litryn_edit_range like = {0, 2, 2};
    CHECK(litryn_rows_tighten(&old_rows, &new_rows, runs_equal, &m, (litryn_edit_range){1, 2, 1},
                              15, &like) == LITRYN_OK);
    CHECK(like.start == 1 && like.end == 2 && like.length == 1);
    like = (litryn_edit_range){0, 2, 2};
    CHECK(litryn_rows_tighten(&old_rows, &new_rows, runs_equal, &m, (litryn_edit_range){0, 1, 1},
                              14, &like) == LITRYN_OK);
    CHECK(like.start == 0 && like.end == 2 && like.length == 2);
    /* Candidates are the three replaced alone, found by shape. */
    CHECK(report.equal_calls >= 3 && report.equal_calls <= 15);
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
    litryn_driver_chunk c0;
    litryn_driver_chunk c1;
    CHECK(litryn_driver_sequence_chunk(s, 0, &c0) == LITRYN_OK &&
          litryn_driver_sequence_chunk(s, 1, &c1) == LITRYN_OK);
    CHECK(c0.id == 500 && c1.id == 11 && ids.next == 11);
    litryn_driver_sequence_drop(s);
    CHECK(state.live_count == 0);
}

/* A model of a stage whose chunks are made from nodes and read names, for the driver's index: an
 * item per chunk with up to two further identities and up to three names read, most from a few
 * names many items read, so one name has long runs of readers. A walk replaces runs of items,
 * named by their identities, with new ones; a changed name's readers are made again with the
 * value read. */
#define KEYED_MAX 8192u
#define SHARED_NAMES 5u

typedef struct keyed_item
{
    litryn_u64 identity, further[2], names[3];
    unsigned further_count, name_count;
} keyed_item;

/* A run of the last items, [at, at + was), replaced by the items [made_at, made_at + now). */
typedef struct keyed_run
{
    size_t at, was, made_at, now;
} keyed_run;

typedef struct keyed_model
{
    keyed_item *items;
    size_t count;
    keyed_run runs[4];
    size_t run_count;
    litryn_u64 next, random;
    litryn_u64 values[SHARED_NAMES + 1]; /* What names 1..SHARED_NAMES hold now. */
    litryn_u64 changed[2];
    size_t changed_count;
} keyed_model;

static litryn_u64 keyed_random(keyed_model *m, litryn_u64 below)
{
    m->random = m->random * 6364136223846793005u + 1442695040888963407u;
    return (m->random >> 33) % below;
}

static keyed_item keyed_new(keyed_model *m)
{
    keyed_item it = {.identity = m->next++};
    it.further_count = (unsigned)keyed_random(m, 3);
    for (unsigned f = 0; f < it.further_count; ++f)
    {
        it.further[f] = m->next++;
    }
    it.name_count = (unsigned)keyed_random(m, 4);
    for (unsigned r = 0; r < it.name_count; ++r)
    {
        /* Mostly a shared name, at times one of its own; a name read twice is held once. */
        it.names[r] =
            keyed_random(m, 4) ? 1 + keyed_random(m, SHARED_NAMES) : (1u << 20) + m->next++;
    }
    return it;
}

static litryn_result keyed_add(const keyed_model *m, litryn_driver_build *b, size_t i)
{
    const keyed_item *it = &m->items[i];
    const size_t count[LITRYN_DRIVER_SPACES] = {1};
    litryn_result s = litryn_driver_build_chunk(b, it->identity, count, NULL);
    for (unsigned f = 0; s == LITRYN_OK && f < it->further_count; ++f)
    {
        s = litryn_driver_build_identity(b, it->further[f]);
    }
    for (unsigned r = 0; s == LITRYN_OK && r < it->name_count; ++r)
    {
        const litryn_u64 name = it->names[r];
        const bool shared = name <= SHARED_NAMES;
        s = litryn_driver_build_read(b, name, 0, shared ? &m->values[name] : NULL,
                                     shared ? sizeof(litryn_u64) : 0);
    }
    return s;
}

static litryn_result keyed_full(const keyed_model *m, litryn_allocator a,
                                litryn_driver_sequence **out)
{
    litryn_driver_build b;
    litryn_result s = litryn_driver_build_init(&b, a, 0, NULL);
    for (size_t i = 0; s == LITRYN_OK && i < m->count; ++i)
    {
        s = keyed_add(m, &b, i);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(&b);
        return s;
    }
    return litryn_driver_build_commit(&b, out);
}

static void keyed_init(keyed_model *m, size_t count, litryn_u64 seed)
{
    *m = (keyed_model){.next = 1, .random = seed};
    m->items = malloc(KEYED_MAX * sizeof(keyed_item));
    CHECK(m->items != NULL);
    for (size_t i = 0; i < count; ++i)
    {
        m->items[m->count++] = keyed_new(m);
    }
}

static litryn_result keyed_read(void *user, litryn_u64 name, const unsigned char **value,
                                size_t *length, bool *known)
{
    const keyed_model *m = user;
    const bool shared = name >= 1 && name <= SHARED_NAMES;
    *value = shared ? (const unsigned char *)&m->values[name] : NULL;
    *length = shared ? sizeof(litryn_u64) : 0;
    *known = true;
    return LITRYN_OK;
}

/* A named run made as the items now in its place; a reader of a changed name as its item. */
static litryn_result keyed_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const keyed_model *m = user;
    (void)prefix;
    (void)bases;
    *made = true;
    size_t shift = 0;
    for (size_t r = 0; r < m->run_count; ++r)
    {
        const keyed_run *k = &m->runs[r];
        if (k->at == at && why == LITRYN_DRIVER_NAMED)
        {
            *to = k->at + k->was;
            litryn_result s = LITRYN_OK;
            for (size_t i = k->made_at; s == LITRYN_OK && i < k->made_at + k->now; ++i)
            {
                s = keyed_add(m, build, i);
            }
            return s;
        }
        if (k->at < at)
        {
            shift += k->now - k->was; /* Modular: exact either way. */
        }
    }
    if (why != LITRYN_DRIVER_READ || *to != at + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return keyed_add(m, build, at + shift);
}

static litryn_driver_stage keyed_stage(keyed_model *m)
{
    return (litryn_driver_stage){.user = m,
                                 .read = keyed_read,
                                 .make = keyed_make,
                                 .changed = m->changed,
                                 .changed_count = m->changed_count};
}

/* Runs replaced, ascending and apart: each item of a run named by its identity. The items made
 * stand in their place. */
static void keyed_replace(keyed_model *m, const keyed_run *runs, size_t count, litryn_u64 *named,
                          size_t *named_count)
{
    keyed_item *now = NULL;
    now = malloc(KEYED_MAX * sizeof(keyed_item));
    CHECK(now != NULL);
    size_t n = 0;
    size_t from = 0;
    *named_count = 0;
    m->run_count = count;
    for (size_t r = 0; r < count; ++r)
    {
        keyed_run k = runs[r];
        CHECK(k.at >= from && k.at + k.was <= m->count && k.was);
        memcpy(now + n, m->items + from, (k.at - from) * sizeof(keyed_item));
        n += k.at - from;
        for (size_t i = k.at; i < k.at + k.was; ++i)
        {
            named[(*named_count)++] = m->items[i].identity;
        }
        k.made_at = n;
        for (size_t i = 0; i < k.now; ++i)
        {
            CHECK(n < KEYED_MAX);
            now[n++] = keyed_new(m);
        }
        m->runs[r] = k;
        from = k.at + k.was;
    }
    memcpy(now + n, m->items + from, (m->count - from) * sizeof(keyed_item));
    n += m->count - from;
    free(m->items);
    m->items = now;
    m->count = n;
}

/* The sequence agrees with the items: the flat index oracle, its chunks the items, and its index
 * finds each identity's chunk and each name's readers. */
static void keyed_check(keyed_model *m, const keyed_item *items, size_t count,
                        const litryn_driver_sequence *s)
{
    CHECK(litryn_driver_sequence_check(s) == LITRYN_OK);
    CHECK(litryn_driver_sequence_count(s) == count);
    for (size_t probe = 0; probe < 16 && count; ++probe)
    {
        const size_t i = (size_t)keyed_random(m, count);
        litryn_driver_chunk c;
        CHECK(litryn_driver_sequence_chunk(s, i, &c) == LITRYN_OK &&
              c.identity == items[i].identity);
        CHECK(litryn_driver_sequence_named(s, items[i].identity) == i);
        if (items[i].further_count)
        {
            CHECK(litryn_driver_sequence_named(s, items[i].further[1 % items[i].further_count]) ==
                  i);
        }
    }
    CHECK(litryn_driver_sequence_named(s, m->next) == SIZE_MAX);
    test_allocator_state state = {0};
    litryn_vector found;
    CHECK(litryn_vector_init(&found, test_allocator_make(&state), sizeof(size_t),
                             _Alignof(size_t)) == LITRYN_OK);
    const litryn_u64 name = 1 + keyed_random(m, SHARED_NAMES);
    CHECK(litryn_driver_sequence_readers(s, name, name + 1, &found) == LITRYN_OK);
    size_t k = 0;
    for (size_t i = 0; i < count; ++i)
    {
        bool reads = false;
        for (unsigned r = 0; r < items[i].name_count; ++r)
        {
            reads = reads || items[i].names[r] == name;
        }
        if (reads)
        {
            CHECK(k < found.length && ((const size_t *)found.data)[k] == i);
            ++k;
        }
    }
    CHECK(k == found.length);
    litryn_vector_destroy(&found);
}

/* Older sequences kept while later ones are walked from them, with the items they hold. */
#define KEPT 6u

typedef struct keyed_kept
{
    litryn_driver_sequence *sequence;
    keyed_item *items;
    size_t count;
} keyed_kept;

static void keep(keyed_kept *kept, size_t step, const keyed_model *m, litryn_driver_sequence *s)
{
    keyed_kept *k = &kept[step % KEPT];
    litryn_driver_sequence_drop(k->sequence);
    free(k->items);
    litryn_driver_sequence_hold(s);
    k->sequence = s;
    k->count = m->count;
    k->items = malloc(m->count * sizeof(keyed_item) + 1);
    CHECK(k->items != NULL);
    memcpy(k->items, m->items, m->count * sizeof(keyed_item));
}

/* Seeded splices of mixed sizes at mixed places, at times several in one walk, a run made at the
 * start again and again, a long run made at once, and a shared name changed: every sequence,
 * the older ones still held among them, agrees with its items after every walk. */
static void splices_keep_every_sequence_and_its_index_exact(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    keyed_model m;
    keyed_init(&m, 1500, 7);
    keyed_kept kept[KEPT] = {0};
    litryn_driver_sequence *last = NULL;
    CHECK(keyed_full(&m, a, &last) == LITRYN_OK);
    keyed_check(&m, m.items, m.count, last);
    size_t relabelled = 0;
    size_t walks = 0;
    for (size_t step = 0; step < 600; ++step)
    {
        keyed_run runs[3];
        size_t count = 0;
        const litryn_u64 kind = keyed_random(&m, 10);
        if (kind < 3)
        {
            /* Enter held at the start: the first item becomes two. */
            runs[count++] = (keyed_run){.at = 0, .was = 1, .now = 2};
        }
        else if (kind == 3)
        {
            runs[count++] =
                (keyed_run){.at = (size_t)keyed_random(&m, m.count), .was = 1, .now = 60};
        }
        else
        {
            const size_t n = 1 + (size_t)keyed_random(&m, 3);
            size_t from = 0;
            for (size_t r = 0; r < n && from + 8 < m.count; ++r)
            {
                const size_t at = from + (size_t)keyed_random(&m, (m.count - from) / (n - r) - 4);
                const size_t was = 1 + (size_t)keyed_random(&m, 4);
                if (at + was > m.count)
                {
                    break;
                }
                runs[count++] =
                    (keyed_run){.at = at, .was = was, .now = (size_t)keyed_random(&m, 7)};
                from = at + was + 1;
            }
        }
        if (m.count > KEYED_MAX - 200)
        {
            runs[0] = (keyed_run){.at = 0, .was = 100, .now = 0};
            count = 1;
        }
        /* At times a shared name's value changes too: its readers are made again. */
        m.changed_count = 0;
        if (keyed_random(&m, 8) == 0)
        {
            const litryn_u64 name = 1 + keyed_random(&m, SHARED_NAMES);
            ++m.values[name];
            m.changed[0] = name;
            m.changed[1] = name + 1;
            m.changed_count = 1;
        }
        litryn_u64 named[16];
        size_t named_count = 0;
        keyed_replace(&m, runs, count, named, &named_count);
        const litryn_driver_change change = {.identities = named, .count = named_count};
        const litryn_driver_stage stage = keyed_stage(&m);
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK && now);
        relabelled += report.relabelled;
        ++walks;
        keyed_check(&m, m.items, m.count, now);
        keep(kept, step, &m, now);
        for (size_t k = 0; step % 5 == 0 && k < KEPT; ++k)
        {
            if (kept[k].sequence)
            {
                keyed_check(&m, kept[k].items, kept[k].count, kept[k].sequence);
            }
        }
        litryn_driver_sequence_drop(last);
        last = now;
    }
    CHECK(walks == 600 && relabelled > 0);
    for (size_t k = 0; k < KEPT; ++k)
    {
        litryn_driver_sequence_drop(kept[k].sequence);
        free(kept[k].items);
    }
    litryn_driver_sequence_drop(last);
    free(m.items);
    CHECK(state.live_count == 0);
}

/* One walk from `last`: the runs replaced (keyed_replace), their items named. */
static litryn_result keyed_walk(keyed_model *m, litryn_allocator a,
                                const litryn_driver_sequence *last, const litryn_u64 *named,
                                size_t named_count, litryn_driver_report *report,
                                litryn_driver_sequence **now)
{
    const litryn_driver_change change = {.identities = named, .count = named_count};
    const litryn_driver_stage stage = keyed_stage(m);
    return litryn_driver_walk(a, last, &change, &stage, report, now);
}

/* Enter held at the start of a long text, in its middle and at its end: each walk makes one item
 * into two. Relabelling keeps within its stated amortized bound, by far, and most walks relabel
 * nothing. */
static void enter_held_at_one_place_relabels_rarely(void)
{
    for (unsigned place = 0; place < 3; ++place)
    {
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        keyed_model m;
        keyed_init(&m, 3000, 11 + place);
        litryn_driver_sequence *last = NULL;
        CHECK(keyed_full(&m, a, &last) == LITRYN_OK);
        const size_t steps = 4000;
        size_t relabelled = 0;
        size_t relabelling = 0;
        for (size_t step = 0; step < steps; ++step)
        {
            const size_t at = place == 0 ? 0 : place == 1 ? 1500 : m.count - 1;
            const keyed_run run = {.at = at, .was = 1, .now = 2};
            litryn_u64 named[4];
            size_t named_count = 0;
            m.changed_count = 0;
            keyed_replace(&m, &run, 1, named, &named_count);
            litryn_driver_report report;
            litryn_driver_sequence *now = NULL;
            CHECK(keyed_walk(&m, a, last, named, named_count, &report, &now) == LITRYN_OK && now);
            CHECK(report.made == 2 && report.taken == m.count - 2);
            relabelled += report.relabelled;
            relabelling += report.relabelled > 0;
            if (step % 500 == 0)
            {
                keyed_check(&m, m.items, m.count, now);
            }
            litryn_driver_sequence_drop(last);
            last = now;
        }
        keyed_check(&m, m.items, m.count, last);
        /* The stated bound is 248 per chunk made; held Enter relabels about 7 per chunk made, on
         * one walk in 10 to 16. */
        CHECK(relabelled <= 248 * steps && relabelled <= 8 * steps);
        CHECK(relabelling <= steps / 8);
        litryn_driver_sequence_drop(last);
        free(m.items);
        CHECK(state.live_count == 0);
    }
}

/* A walk failing at any of its allocations, one that relabels among them, leaves nothing: the
 * last sequence and its index as they were. A build made whole likewise. */
static void a_failed_walk_leaves_the_last_index(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    keyed_model m;
    keyed_init(&m, 400, 5);
    litryn_driver_sequence *last = NULL;
    for (size_t attempt = 1;; ++attempt)
    {
        state.fail_on_attempt = state.attempts + attempt;
        const litryn_result s = keyed_full(&m, a, &last);
        const bool reached = state.attempts >= state.fail_on_attempt;
        state.fail_on_attempt = 0;
        CHECK(s == LITRYN_OK ||
              (s == LITRYN_ERROR_OUT_OF_MEMORY && !last && state.live_count == 0));
        if (!reached)
        {
            CHECK(s == LITRYN_OK);
            break;
        }
        litryn_driver_sequence_drop(last);
        last = NULL;
    }
    CHECK(last);
    size_t relabelling = 0;
    size_t failed = 0;
    for (size_t step = 0; step < 90; ++step)
    {
        /* Enter at the start, which relabels in time; every tenth walk several runs instead. */
        keyed_run runs[3] = {{.at = 0, .was = 1, .now = 2}};
        size_t count = 1;
        if (step % 10 == 9)
        {
            runs[0] = (keyed_run){.at = 3, .was = 2, .now = 40};
            runs[1] = (keyed_run){.at = 100, .was = 3, .now = 0};
            runs[2] = (keyed_run){.at = 200, .was = 1, .now = 5};
            count = 3;
        }
        litryn_u64 named[8];
        size_t named_count = 0;
        m.changed_count = 0;
        keyed_replace(&m, runs, count, named, &named_count);
        litryn_driver_sequence *now = NULL;
        litryn_driver_report report;
        for (size_t attempt = 1;; ++attempt)
        {
            const size_t before = state.live_count;
            state.fail_on_attempt = state.attempts + attempt;
            const litryn_result s = keyed_walk(&m, a, last, named, named_count, &report, &now);
            const bool reached = state.attempts >= state.fail_on_attempt;
            state.fail_on_attempt = 0;
            if (s == LITRYN_OK)
            {
                CHECK(now && !reached);
                break;
            }
            CHECK(s == LITRYN_ERROR_OUT_OF_MEMORY && !now && state.live_count == before);
            CHECK(litryn_driver_sequence_check(last) == LITRYN_OK);
            ++failed;
        }
        relabelling += report.relabelled > 0;
        keyed_check(&m, m.items, m.count, now);
        litryn_driver_sequence_drop(last);
        last = now;
    }
    CHECK(relabelling > 0 && failed > 0);
    litryn_driver_sequence_drop(last);
    free(m.items);
    CHECK(state.live_count == 0);
}

#define RANGE_PAIRS ((size_t)36000)

/* The ops that take pairs [from, to) of 0 to RANGE_PAIRS - 1 out of a tree, but for every
 * `kept`th. */
static size_t range_ops(litryn_key_op *ops, size_t from, size_t to, size_t kept)
{
    size_t count = 0;
    for (size_t i = from; i < to; ++i)
    {
        if ((i - from) % kept)
        {
            ops[count++] = (litryn_key_op){.pair = {.key = i / 3, .label = i % 3}};
        }
    }
    return count;
}

/* Whatever range of a tree's pairs goes, with few or none left in it, every node but the root keeps
 * its least fill: a node left with one short child gives it neighbours when it is merged with its
 * own. The tree it was made from stays, also where the allocator fails. */
static void a_range_of_pairs_taken_out_leaves_no_node_short(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_key_op *ops = malloc(RANGE_PAIRS * sizeof(*ops));
    CHECK(ops);
    for (size_t i = 0; i < RANGE_PAIRS; ++i)
    {
        ops[i] = (litryn_key_op){.pair = {.key = i / 3, .label = i % 3}, .insert = true};
    }
    const litryn_key_node *tree = NULL;
    size_t held = 0;
    CHECK(litryn_key_tree_apply(a, a, NULL, ops, RANGE_PAIRS, &tree) == LITRYN_OK);
    CHECK(litryn_key_tree_check(tree, &held) == LITRYN_OK && held == RANGE_PAIRS);
    static const size_t widths[] = {40, 1000, 1100, 2500, 19000, RANGE_PAIRS};
    static const size_t kept[] = {7, 900, RANGE_PAIRS};
    for (size_t w = 0; w < sizeof(widths) / sizeof(*widths); ++w)
    {
        for (size_t k = 0; k < sizeof(kept) / sizeof(*kept); ++k)
        {
            for (size_t from = 0; from + widths[w] <= RANGE_PAIRS; from += 487)
            {
                const size_t count = range_ops(ops, from, from + widths[w], kept[k]);
                const litryn_key_node *now = NULL;
                CHECK(litryn_key_tree_apply(a, a, tree, ops, count, &now) == LITRYN_OK);
                CHECK(litryn_key_tree_check(now, &held) == LITRYN_OK);
                CHECK(held == RANGE_PAIRS - count);
                litryn_key_tree_drop(a, now);
            }
        }
    }
    const size_t live = state.live_count;
    const size_t count = range_ops(ops, 1500, 4000, RANGE_PAIRS);
    size_t failed = 0;
    for (size_t attempt = 1;; ++attempt)
    {
        const litryn_key_node *now = NULL;
        state.fail_on_attempt = state.attempts + attempt;
        const litryn_result s = litryn_key_tree_apply(a, a, tree, ops, count, &now);
        const bool reached = state.attempts >= state.fail_on_attempt;
        state.fail_on_attempt = 0;
        if (s == LITRYN_OK)
        {
            CHECK(!reached && litryn_key_tree_check(now, &held) == LITRYN_OK);
            CHECK(held == RANGE_PAIRS - count);
            litryn_key_tree_drop(a, now);
            break;
        }
        CHECK(s == LITRYN_ERROR_OUT_OF_MEMORY && !now && state.live_count == live);
        ++failed;
    }
    CHECK(failed > 0 && state.live_count == live);
    CHECK(litryn_key_tree_check(tree, &held) == LITRYN_OK && held == RANGE_PAIRS);
    litryn_key_tree_drop(a, tree);
    free(ops);
    CHECK(state.live_count == 0);
}

/* Rows of items: item i's row counts one row, and what `counted` says of the item in the other
 * spaces. */
typedef struct counted_rows
{
    runs_model *items;
    size_t counted[ITEMS + 8][2];
    size_t rows; /* What a row says it counts in space zero. */
} counted_rows;

static litryn_result counted_make(void *user, litryn_row_writer *writer, size_t first,
                                  size_t length, const void *prefix)
{
    const counted_rows *rows = user;
    rows->items->made += length;
    litryn_row_visited(writer, 2 * length);
    CHECK(!prefix);
    for (size_t i = first; i < first + length; ++i)
    {
        record *r = NULL;
        litryn_result s =
            litryn_allocate(rows->items->store, sizeof(*r), _Alignof(record), (void **)&r);
        if (s != LITRYN_OK)
        {
            return s;
        }
        *r = (record){.allocator = rows->items->store,
                      .references = 1,
                      .content = rows->items->items[i].content};
        const size_t count[LITRYN_DRIVER_SPACES] = {rows->rows, rows->counted[i][0],
                                                    rows->counted[i][1]};
        s = litryn_row_emit(writer, r, count, 0, NULL);
        record_drop(NULL, r);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* Before each row, and past the last, is what the rows before it count; and what one counts is in
 * it. */
static void counted_check(const counted_rows *rows, const litryn_driver_sequence *now)
{
    size_t before[2] = {0, 0};
    for (size_t i = 0; i <= rows->items->count; ++i)
    {
        size_t bases[LITRYN_DRIVER_SPACES];
        litryn_driver_sequence_bases(now, i, bases);
        CHECK(bases[0] == i && bases[1] == before[0] && bases[2] == before[1]);
        for (size_t space = 0; i < rows->items->count && space < 2; ++space)
        {
            const size_t count = rows->counted[i][space];
            CHECK(!count ||
                  (litryn_driver_sequence_find(now, 1 + space, before[space]) == i &&
                   litryn_driver_sequence_find(now, 1 + space, before[space] + count - 1) == i));
            before[space] += count;
        }
    }
}

typedef struct dense_letters
{
    const char *input;
    litryn_blocks *output;
    size_t read, made;
} dense_letters;

static litryn_block_metric letter_measure(const void *p)
{
    const unsigned char c = *(const unsigned char *)p;
    return (litryn_block_metric){.sum = {1, c, 1, 1, 1, 1}, .flags = c == 'c'};
}

static litryn_result letter_input(void *user, size_t i, const void *old, litryn_u64 *value,
                                  litryn_u64 *previous)
{
    dense_letters *letters = user;
    ++letters->read;
    *value = (unsigned char)letters->input[i];
    if (old)
    {
        *previous = *(const unsigned char *)old;
    }
    return LITRYN_OK;
}

static litryn_result letter_append(void *user, size_t i, litryn_u64 value)
{
    dense_letters *letters = user;
    CHECK(i == letters->output->count && value == (unsigned char)letters->input[i]);
    ++letters->made;
    const unsigned char c = (unsigned char)value;
    return litryn_blocks_append(letters->output, &c);
}

/* Insertion, deletion, two keys changed, a key read again but equal,
 * and an outstanding external input. The output ranges cover all five
 * causes, including the deletion touching the last key change. */
static void rows_follow_both_maps(void)
{
    test_allocator_state mem = {0};
    const litryn_allocator a = test_allocator_make(&mem);
    litryn_blocks old;
    CHECK(litryn_blocks_init(&old, a, 1, letter_measure) == LITRYN_OK);
    dense_letters letters = {.input = "abcdefghi", .output = &old};
    litryn_dependent_rows rows = {
        .user = &letters, .count = 9, .read = letter_input, .make = letter_append, .refresh = 1};
    litryn_row_counts work;
    CHECK(litryn_rows_follow(&rows, NULL, &old, NULL, &work) == LITRYN_OK);
    CHECK(letters.made == 9 && letters.read == 9 && !work.kept);
    const litryn_edit_range changed[] = {{1, 1, 1}, {6, 8, 0}};
    const litryn_edit_range keys[] = {{1, 1, 1}, {3, 6, 3}, {6, 8, 0}};
    const litryn_edit_range expected[] = {{1, 1, 1}, {2, 3, 1}, {4, 8, 2}};
    rows.count = 8;
    rows.changes = litryn_edit_walk_of(changed, 2);
    rows.values = litryn_edit_walk_of(keys, 3);
    for (size_t trial = 0; trial < 3; ++trial)
    {
        rows.values_known = trial != 0;
        const litryn_allocator store = trial == 2 ? litryn_allocator_system() : a;
        litryn_blocks now;
        CHECK(litryn_blocks_init(&now, store, 1, letter_measure) == LITRYN_OK);
        letters = (dense_letters){.input = "aXbcdEFi", .output = &now};
        litryn_vector made;
        CHECK(litryn_vector_init(&made, a, sizeof(litryn_edit_range),
                                 _Alignof(litryn_edit_range)) == LITRYN_OK);
        CHECK(litryn_rows_follow(&rows, &old, &now, &made, &work) == LITRYN_OK);
        CHECK(letters.read == (rows.values_known ? 5u : 8u) && letters.made == 4 && work.kept == 4);
        CHECK(work.searches && work.shared == (trial == 2 ? 0u : 4u) &&
              work.copied == (trial == 2 ? 4u : 0u));
        CHECK(made.length == 3 && now.total[5] == rows.count &&
              litryn_blocks_check(&now) == LITRYN_OK);
        for (size_t i = 0; i < made.length; ++i)
        {
            const litryn_edit_range r = ((const litryn_edit_range *)made.data)[i];
            CHECK(r.start == expected[i].start && r.end == expected[i].end &&
                  r.length == expected[i].length);
        }
        for (size_t i = 0; i < rows.count; ++i)
        {
            CHECK(*(const unsigned char *)litryn_blocks_get(&now, i) ==
                  (unsigned char)letters.input[i]);
        }
        litryn_vector_destroy(&made);
        litryn_blocks_destroy(&now);
    }
    /* The change map must explain even a missing tail. */
    litryn_blocks short_result;
    CHECK(litryn_blocks_init(&short_result, a, 1, letter_measure) == LITRYN_OK);
    letters = (dense_letters){.input = "abcdefgh", .output = &short_result};
    rows.changes = rows.values = (litryn_edit_walk){0};
    CHECK(litryn_rows_follow(&rows, &old, &short_result, NULL, &work) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_blocks_destroy(&short_result);
    litryn_blocks_destroy(&old);
    CHECK(!mem.live_count && !mem.metadata_error);
}

/* Two slices with their own numbering, joined again with one new item between them.
 * Both lists can be released before the result. Verify also checks the rows the input
 * claimed unchanged, with the original stage's callback. */
static void rows_follow_both_inputs(void)
{
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    runs_model items;
    runs_init(&items, a);
    counted_rows rows = {.items = &items, .rows = 1};
    for (size_t i = 0; i < ITEMS; ++i)
    {
        rows.counted[i][0] = i % 3;
        rows.counted[i][1] = i + 1;
    }
    litryn_row_stage stage = {
        .scratch = a,
        .store = a,
        .count = ITEMS,
        .records = &held_records,
        .make = counted_make,
        .stage = {.user = &rows, .shape = runs_shape, .equal = runs_equal, .verify = true}};
    litryn_stage_count work = {0};
    litryn_rows all = {0}, left = {0}, right = {0}, now = {0};
    const litryn_row_edge none = {0};
    CHECK(litryn_rows_derive(&stage, none, none, &work, &all) == LITRYN_OK);
    const size_t split = 17;
    stage.count = split;
    CHECK(litryn_rows_derive(&stage, (litryn_row_edge){&all, split}, none, &work, &left) ==
          LITRYN_OK);
    /* The same source can also grow without replacing any old rows. */
    stage.count++;
    CHECK(litryn_rows_derive(&stage, (litryn_row_edge){&left, split}, none, &work, &now) ==
          LITRYN_OK);
    litryn_driver_sequence_drop(now.sequence);
    stage.prefix_size = 1;
    CHECK(litryn_rows_derive(&stage, (litryn_row_edge){&left, split}, none, &work, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    stage.prefix_size = 0;
    const size_t after = ITEMS - split - 1;
    stage.count = after;
    for (size_t i = 0; i < after; ++i)
    {
        items.items[i].content = 100 + i + split + 1;
        rows.counted[i][0] = (i + split + 1) % 3;
        rows.counted[i][1] = i + split + 2;
    }
    CHECK(litryn_rows_derive(&stage, none, (litryn_row_edge){&all, after}, &work, &right) ==
          LITRYN_OK);
    litryn_driver_sequence_drop(all.sequence);
    runs_init(&items, a);
    items.items[split].content = 5000;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        rows.counted[i][0] = i % 3;
        rows.counted[i][1] = i + 1;
    }
    stage.count = ITEMS;
    const litryn_row_edge head = {&left, split}, tail = {&right, after};
    const size_t live = memory.live_count;
    const litryn_row_edge missing = {.count = 1};
    CHECK(litryn_rows_derive(&stage, missing, tail, &work, &now) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_rows_derive(&stage, head, missing, &work, &now) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now.sequence && memory.live_count == live);
    CHECK(litryn_rows_derive(&stage, (litryn_row_edge){&left, split + 1}, tail, &work, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    ++items.items[ITEMS - 1].content;
    CHECK(litryn_rows_derive(&stage, head, tail, &work, &now) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now.sequence && memory.live_count == live);
    --items.items[ITEMS - 1].content;
    const size_t before = memory.attempts;
    work = (litryn_stage_count){0};
    CHECK(litryn_rows_derive(&stage, head, tail, &work, &now) == LITRYN_OK);
    const size_t sites = memory.attempts - before;
    CHECK(work.made == 1 && work.copied == ITEMS - 1 && work.walked == ITEMS - 1 + 2);
    litryn_driver_sequence_drop(now.sequence);
    for (size_t k = 1; k <= sites; ++k)
    {
        memory.fail_on_attempt = memory.attempts + k;
        CHECK(litryn_rows_derive(&stage, head, tail, &work, &now) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!now.sequence && memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    stage.stage.verify = false;
    items.made = 0;
    CHECK(litryn_rows_derive(&stage, head, tail, &work, &now) == LITRYN_OK && items.made == 1);
    litryn_u64 id, copied;
    CHECK(record_at(left.sequence, 0, &id) == record_at(now.sequence, 0, &copied) &&
          record_at(right.sequence, after - 1, &id) == record_at(now.sequence, ITEMS - 1, &copied));
    litryn_driver_sequence_drop(left.sequence);
    litryn_driver_sequence_drop(right.sequence);
    counted_check(&rows, now.sequence);
    for (size_t i = 0; i < ITEMS; ++i)
    {
        CHECK(record_at(now.sequence, i, &id)->content == items.items[i].content);
    }
    litryn_driver_sequence_drop(now.sequence);
    CHECK(!memory.live_count && !memory.metadata_error);
}

/* What rows count is found before any of them, whether they were made at once or by an edit; and a
 * row that counts something else is another row, though its record is the same. */
static void rows_say_what_they_count(void)
{
    test_allocator_state state = {0};
    test_allocator_state store_state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    const litryn_allocator store = test_allocator_make(&store_state);
    litryn_record_ids ids = {0};
    runs_model items;
    runs_init(&items, store);
    counted_rows rows = {.items = &items, .rows = 1};
    for (size_t i = 0; i < ITEMS; ++i)
    {
        rows.counted[i][0] = i % 3;
        rows.counted[i][1] = 7 * i % 11;
    }
    litryn_row_stage stage = {
        .scratch = a,
        .store = store,
        .count = ITEMS,
        .records = &held_records,
        .make = counted_make,
        .stage = {
            .user = &rows, .ids = &ids, .shape = runs_shape, .equal = runs_equal, .verify = true}};
    litryn_stage_count work = {0};
    litryn_rows last = {0};
    CHECK(litryn_rows_build(&stage, NULL, NULL, 0, NULL, &work, &last) == LITRYN_OK);
    CHECK(work.walked == 2 * ITEMS);
    counted_check(&rows, last.sequence);
    /* Rows 10 to 12 become five; row 20 (now 22) counts one more, its record as it was. */
    const item five[5] = {
        {.content = 700}, {.content = 701}, {.content = 702}, {.content = 703}, {.content = 704}};
    runs_replace(&items, 10, 3, five, 5);
    memmove(&rows.counted[15], &rows.counted[13], (ITEMS - 13) * sizeof(*rows.counted));
    for (size_t i = 10; i < 15; ++i)
    {
        rows.counted[i][0] = 100 * i;
        rows.counted[i][1] = 0;
    }
    ++rows.counted[22][0];
    stage.count = items.count;
    const litryn_edit_range changes[] = {{10, 13, 5}, {20, 21, 1}};
    litryn_rows now = {0};
    work = (litryn_stage_count){0};
    CHECK(litryn_rows_build(&stage, &last, changes, 2, NULL, &work, &now) == LITRYN_OK);
    /* Six primary rows were visited, including the backdated one. The
     * driver also took three unchanged runs. Neither verifier adds visits. */
    CHECK(work.made == 5 && work.walked == 2 * 6 + 3);
    counted_check(&rows, now.sequence);
    litryn_edit_range one = {19, 22, 3};
    CHECK(litryn_rows_tighten(&last, &now, runs_equal, NULL, (litryn_edit_range){21, 22, 1}, 23,
                              &one) == LITRYN_OK);
    CHECK(one.start == 20 && one.end == 22 && one.length == 2);
    litryn_driver_sequence_drop(now.sequence);
    /* A row is one row. */
    for (rows.rows = 0; rows.rows < 3; rows.rows += 2)
    {
        CHECK(litryn_rows_build(&stage, NULL, NULL, 0, NULL, &work, &now) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !now.sequence);
    }
    litryn_driver_sequence_drop(last.sequence);
    CHECK(state.live_count == 0 && store_state.live_count == 0);
}

/* Row i holds the i-th of its numbers and counts by it, in space 1 often nothing. */
#define PLACED 900u

typedef struct placed_rows
{
    size_t numbers[PLACED + 8];
} placed_rows;

static void placed_hold(void *user, const void *at)
{
    (void)user;
    (void)at;
}

static size_t placed_charge(void *user, const void *at)
{
    (void)user;
    return *(const size_t *)at;
}

static void placed_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = *(const size_t *)chunk->record;
}

static litryn_result placed_equal(void *user, const litryn_driver_chunk *made,
                                  const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    *equal = *(const size_t *)made->record == *(const size_t *)candidate->record;
    return LITRYN_OK;
}

static litryn_result placed_make(void *user, litryn_row_writer *writer, size_t first, size_t length,
                                 const void *prefix)
{
    const placed_rows *rows = user;
    (void)prefix;
    litryn_result s = LITRYN_OK;
    for (size_t i = first; s == LITRYN_OK && i < first + length; ++i)
    {
        const size_t n = rows->numbers[i];
        const size_t count[LITRYN_DRIVER_SPACES] = {1, n % 7 ? 0 : n % 5, 1 + n % 3};
        s = litryn_row_emit(writer, &rows->numbers[i], count, n % 13, NULL);
    }
    return s;
}

static bool place_is_chunk(const litryn_driver_sequence *s, const litryn_driver_place *p, size_t i)
{
    litryn_driver_chunk c;
    CHECK(litryn_driver_sequence_chunk(s, i, &c) == LITRYN_OK);
    /* The last space is no count of the chunk's where storage is charged in it. */
    return p->sequence == s && p->index == i && !memcmp(p->base, c.base, sizeof(c.base)) &&
           !memcmp(p->count, c.count, (LITRYN_DRIVER_SPACES - 1) * sizeof(size_t)) &&
           p->record == c.record && p->flags == c.flags;
}

static bool place_is_none(const litryn_driver_place *p)
{
    bool none = !p->sequence && !p->entries && !p->first && !p->end && !p->index && !p->count &&
                !p->record && !p->flags;
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        none = none && !p->base[k];
    }
    return none;
}

/* A second representation with one entry per row. Remember each block's end
 * on the first write. Check every later entry by absolute row number, including
 * newly written rows whose records happen to be equal. */
typedef struct projected_rows
{
    size_t ends[PLACED], blocks;
    size_t before[PLACED + 8], at;
    bool initial;
} projected_rows;

static litryn_result check_projection(void *user, size_t first, size_t end,
                                      const litryn_row_slice *parts, size_t count)
{
    projected_rows *p = user;
    CHECK(p->at == first && first < end && end - first <= LITRYN_BLOCK_CAPACITY);
    for (size_t j = 0; j < count; ++j)
    {
        const litryn_row_slice piece = parts[j];
        CHECK(piece.count && piece.count <= end - p->at);
        if (piece.block == SIZE_MAX)
        {
            CHECK(!piece.first);
            for (size_t n = 0; n < piece.count; ++n)
            {
                CHECK(p->initial || p->before[p->at] == SIZE_MAX);
                ++p->at;
            }
        }
        else
        {
            CHECK(!p->initial && piece.block < p->blocks);
            const size_t base = piece.block ? p->ends[piece.block - 1] : 0;
            CHECK(piece.first + piece.count <= p->ends[piece.block] - base);
            for (size_t n = 0; n < piece.count; ++n)
            {
                CHECK(p->before[p->at++] == base + piece.first + n);
            }
        }
    }
    CHECK(p->at == end);
    if (p->initial)
    {
        p->ends[p->blocks++] = end;
    }
    return LITRYN_OK;
}

static void projected_blocks(const litryn_rows *made, const litryn_edit_range *changes)
{
    static projected_rows p;
    p = (projected_rows){.initial = true};
    CHECK(litryn_rows_project(&made[0], NULL, 0, NULL, 0, check_projection, &p) == LITRYN_OK);
    CHECK(p.at == PLACED && p.blocks > 1);
    p.initial = false;
    p.at = 0;
    for (size_t i = 0; i < PLACED + 5; ++i)
    {
        p.before[i] = i < 299 ? i : i < 305 || i == 705 ? SIZE_MAX : i - 5;
    }
    CHECK(litryn_rows_project(&made[1], p.ends, p.blocks, changes, 2, check_projection, &p) ==
              LITRYN_OK &&
          p.at == PLACED + 5);
    /* A deletion across blocks, then consecutive replacements stretching
     * across two more, then an insertion at the end. */
    const litryn_edit_range many[] = {
        {0, 200, 0}, {400, 460, 261}, {460, 461, 1}, {PLACED, PLACED, 4}};
    p.at = 0;
    for (size_t i = 0; i < PLACED + 5; ++i)
    {
        p.before[i] = i < 200 ? i + 200 : i < 462 || i > PLACED ? SIZE_MAX : i - 1;
    }
    CHECK(litryn_rows_project(&made[1], p.ends, p.blocks, many, 4, check_projection, &p) ==
              LITRYN_OK &&
          p.at == PLACED + 5);
    const litryn_edit_range invalid[] = {{0, 200, 205}, {199, 205, 6}};
    CHECK(litryn_rows_project(&made[1], p.ends, p.blocks, invalid, 2, check_projection, &p) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_rows_project(&made[1], p.ends, p.blocks, many, 3, check_projection, &p) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_edit_range overflow = {1, PLACED, SIZE_MAX};
    CHECK(litryn_rows_project(&made[1], p.ends, p.blocks, &overflow, 1, check_projection, &p) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    p.ends[0] = 0;
    CHECK(litryn_rows_project(&made[1], p.ends, p.blocks, many, 4, check_projection, &p) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
}

/* A place reads what the chunk's own reader does, by index and by what the chunk counts, forward,
 * back and across the parts of an edited sequence, and in another sequence next. */
static void a_place_reads_in_either_direction(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    static placed_rows was;
    static placed_rows now;
    for (size_t i = 0; i < PLACED; ++i)
    {
        was.numbers[i] = i * 37 % 1009;
    }
    memcpy(&now, &was, sizeof(now));
    memmove(&now.numbers[305], &was.numbers[300], (PLACED - 300) * sizeof(size_t));
    for (size_t i = 300; i < 305; ++i)
    {
        now.numbers[i] = 5000 + i;
    }
    for (unsigned charged = 0; charged < 2; ++charged)
    {
        const litryn_driver_records records = {
            .hold = placed_hold, .drop = placed_hold, .charge = charged ? placed_charge : NULL};
        litryn_row_stage stage = {
            .scratch = a,
            .store = a,
            .count = PLACED,
            .records = &records,
            .make = placed_make,
            .stage = {.user = &was, .shape = placed_shape, .equal = placed_equal}};
        litryn_stage_count work = {0};
        litryn_rows made[2] = {{0}, {0}};
        CHECK(litryn_rows_build(&stage, NULL, NULL, 0, NULL, &work, &made[0]) == LITRYN_OK);
        stage.stage.user = &now;
        stage.count = PLACED + 5;
        const litryn_edit_range changes[] = {{299, 300, 6}, {700, 701, 1}};
        CHECK(litryn_rows_build(&stage, &made[0], changes, 2, NULL, &work, &made[1]) == LITRYN_OK);
        projected_blocks(made, changes);
        litryn_driver_place p = {0};
        litryn_driver_place units = {0};
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_driver_sequence *const s = made[k].sequence;
            const size_t count = litryn_driver_sequence_count(s);
            for (size_t i = 0; i < count; ++i)
            {
                CHECK(litryn_driver_place_at(s, &p, i) && place_is_chunk(s, &p, i));
            }
            for (size_t i = count; i-- > 0;)
            {
                CHECK(litryn_driver_place_at(s, &p, i) && place_is_chunk(s, &p, i));
            }
            size_t totals[LITRYN_DRIVER_SPACES];
            litryn_driver_sequence_totals(s, totals);
            for (size_t space = 0; space < 3; ++space)
            {
                for (size_t unit = 0; unit < totals[space]; ++unit)
                {
                    CHECK(litryn_driver_place_of(s, &units, space, unit) &&
                          place_is_chunk(s, &units, litryn_driver_sequence_find(s, space, unit)));
                }
                for (size_t unit = totals[space]; unit-- > 0;)
                {
                    CHECK(litryn_driver_place_of(s, &units, space, unit) &&
                          place_is_chunk(s, &units, litryn_driver_sequence_find(s, space, unit)));
                }
                CHECK(!litryn_driver_place_of(s, &units, space, totals[space]) &&
                      place_is_none(&units));
            }
            /* Leaps of every length, by either question from one place. */
            for (size_t step = 0; step < 4000; ++step)
            {
                const size_t i = step * 379 % count;
                const size_t near = i + step % 19 < count ? i + step % 19 : i;
                const size_t unit = step * 211 % totals[1];
                CHECK(litryn_driver_place_at(s, &p, i) && place_is_chunk(s, &p, i));
                CHECK(litryn_driver_place_at(s, &p, near) && place_is_chunk(s, &p, near));
                CHECK(litryn_driver_place_of(s, &p, 1, unit) &&
                      place_is_chunk(s, &p, litryn_driver_sequence_find(s, 1, unit)));
            }
            CHECK(!litryn_driver_place_at(s, &p, count) && place_is_none(&p));
            CHECK(!litryn_driver_place_of(s, &p, LITRYN_DRIVER_SPACES, 0) && place_is_none(&p));
            CHECK(!litryn_driver_place_of(s, &p, LITRYN_DRIVER_SPACES - 1, 0) && place_is_none(&p));
            CHECK(!litryn_driver_place_at(NULL, &p, 0) && !litryn_driver_place_of(NULL, &p, 0, 0));
            /* The next sequence is read from a place in this one. */
            CHECK(litryn_driver_place_at(s, &p, 0) && litryn_driver_place_of(s, &units, 0, 0));
        }
        CHECK(litryn_driver_place_at(made[0].sequence, &p, 0) &&
              place_is_chunk(made[0].sequence, &p, 0));
        litryn_driver_sequence_drop(made[1].sequence);
        litryn_driver_sequence_drop(made[0].sequence);
    }
    CHECK(!state.live_count && !state.metadata_error);
}

/* Rows that are letters: one stands for another of its letter. */
typedef struct letter_rows
{
    const char *was, *now;
} letter_rows;

static litryn_result letter_stands(void *user, size_t was, size_t now, bool *stands)
{
    const letter_rows *rows = user;
    CHECK(was < strlen(rows->was) && now < strlen(rows->now));
    *stands = rows->was[was] == rows->now[now];
    return LITRYN_OK;
}

static litryn_result letter_find(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    const letter_rows *rows = user;
    CHECK(from <= end && end <= strlen(rows->was) && now < strlen(rows->now));
    CHECK(*was >= from && *was <= end && (*was == end || rows->was[*was] != rows->now[now]));
    for (*was = from; *was < end && rows->was[*was] != rows->now[now]; ++*was)
    {
    }
    *was = *was < end ? *was : SIZE_MAX;
    return LITRYN_OK;
}

/* The changes account for every row, each replaces one at least and none touches the next, and
 * every row between them stands for the one it was. */
static void letters_check(const letter_rows *rows, const litryn_vector *changes)
{
    const litryn_edit_range *r = changes->data;
    const size_t was = strlen(rows->was);
    size_t at = 0;
    size_t now = 0;
    for (size_t k = 0; k <= changes->length; ++k)
    {
        const size_t start = k < changes->length ? r[k].start : was;
        CHECK(k == 0 || k == changes->length || start > at);
        for (; at < start; ++at, ++now)
        {
            CHECK(now < strlen(rows->now) && rows->was[at] == rows->now[now]);
        }
        if (k < changes->length)
        {
            CHECK(r[k].end > r[k].start && r[k].end <= was);
            at = r[k].end;
            now += r[k].length;
        }
    }
    CHECK(at == was && now == strlen(rows->now));
}

typedef struct visible_rows
{
    letter_rows rows;
    size_t first, end, previous[24];
    bool tried[24][24];
    bool fail;
} visible_rows;

static litryn_result visible_stands(void *user, size_t was, size_t now, bool *stands)
{
    visible_rows *r = user;
    CHECK(now >= r->first && now < r->end && !r->previous[now]);
    CHECK(now < 24 && was < 24 && !r->tried[now][was]);
    r->tried[now][was] = true;
    if (r->fail)
    {
        return LITRYN_ERROR_LIMIT;
    }
    CHECK(letter_stands(&r->rows, was, now, stands) == LITRYN_OK);
    if (*stands)
    {
        r->previous[now] = was + 1;
    }
    return LITRYN_OK;
}

/* All keys collide. Offer each row in turn, even one the driver has
 * already checked. Only an exact match may establish a kept row. */
static litryn_result each_candidate(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    const visible_rows *r = user;
    CHECK(from < end && end <= strlen(r->rows.was) && now < r->end);
    CHECK(*was == end || (*was >= from && *was < end && r->tried[now][*was]));
    *was = from;
    return LITRYN_OK;
}

/* The rows of a last sequence that stand are kept at both ends and, in order, between them; one
 * put in or taken out between two that stand moves those after it and changes none of them. */
static void rows_that_stand_are_kept(void)
{
    static const struct
    {
        letter_rows rows;
        bool finds;
        size_t count;
        litryn_edit_range changes[2];
    } cases[] = {
        {{"abc", "abc"}, false, 0, {{0}}},
        {{"abc", "abxc"}, false, 1, {{1, 2, 2}}},
        {{"abc", "xabc"}, false, 1, {{0, 1, 2}}},
        {{"abc", "abcx"}, false, 1, {{2, 3, 2}}},
        {{"abcd", "ad"}, false, 1, {{1, 3, 0}}},
        {{"ab", ""}, false, 1, {{0, 2, 0}}},
        {{"abcdefg", "abxdxfg"}, false, 2, {{2, 3, 1}, {4, 5, 1}}},
        {{"abcd", "bd"}, false, 1, {{0, 3, 1}}},
        {{"abcd", "bd"}, true, 2, {{0, 1, 0}, {2, 3, 0}}},
        {{"abcdef", "axbcyef"}, true, 2, {{0, 1, 2}, {3, 4, 1}}},
    };

    test_allocator_state state = {0};
    litryn_vector changes;
    CHECK(litryn_vector_init(&changes, test_allocator_make(&state), sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        letter_rows rows = cases[i].rows;
        const litryn_row_matcher matcher = {.user = &rows,
                                            .stands = letter_stands,
                                            .candidate = cases[i].finds ? letter_find : NULL};
        changes.length = 0;
        CHECK(litryn_rows_match(&matcher, strlen(rows.was), strlen(rows.now), &changes) ==
              LITRYN_OK);
        letters_check(&rows, &changes);
        CHECK(changes.length == cases[i].count);
        const litryn_edit_range *r = changes.data;
        for (size_t k = 0; k < changes.length; ++k)
        {
            const litryn_edit_range want = cases[i].changes[k];
            CHECK(r[k].start == want.start && r[k].end == want.end && r[k].length == want.length);
        }
        CHECK(litryn_rows_match(&matcher, 0, 1, &changes) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* A reader that retains both neighbours can use a pure insertion directly. */
    for (size_t i = 1; i <= 3; ++i)
    {
        letter_rows rows = cases[i].rows;
        const litryn_row_matcher matcher = {
            .user = &rows, .stands = letter_stands, .insertions = true};
        changes.length = 0;
        CHECK(litryn_rows_match(&matcher, strlen(rows.was), strlen(rows.now), &changes) ==
              LITRYN_OK);
        const size_t at = (size_t)(strchr(rows.now, 'x') - rows.now);
        const litryn_edit_range *r = changes.data;
        CHECK(changes.length == 1 && r->start == at && r->end == at && r->length == 1);
    }
    litryn_u32 seed = 11;
    for (size_t round = 0; round < 4000; ++round)
    {
        char text[2][16] = {{0}};
        for (size_t side = 0; side < 2; ++side)
        {
            seed = seed * 1664525u + 1013904223u;
            const size_t length = (side == 0) + (seed >> 24) % (sizeof(*text) - 1 - (side == 0));
            for (size_t i = 0; i < length; ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                text[side][i] = (char)('a' + (seed >> 24) % (2 + round % 7));
            }
        }
        letter_rows rows = {text[0], text[1]};
        const litryn_row_matcher matcher = {
            .user = &rows, .stands = letter_stands, .candidate = round & 1 ? letter_find : NULL};
        changes.length = 0;
        CHECK(litryn_rows_match(&matcher, strlen(rows.was), strlen(rows.now), &changes) ==
              LITRYN_OK);
        letters_check(&rows, &changes);
        if (matcher.candidate)
        {
            /* A colliding index gives exactly the ordered matches of
             * the one that supplies only rows with the right letter. */
            litryn_edit_walk exact = litryn_edit_walk_of(changes.data, changes.length);
            const size_t n = strlen(rows.now);
            size_t previous[sizeof(*text)];
            for (size_t j = 0; j < n; ++j)
            {
                previous[j] = litryn_edit_walk_from(&exact, j);
            }
            visible_rows v = {.rows = rows, .end = n};
            const litryn_row_matcher all = {
                .user = &v, .stands = visible_stands, .candidate = each_candidate};
            litryn_vector_clear(&changes);
            CHECK(litryn_rows_match(&all, strlen(rows.was), n, &changes) == LITRYN_OK);
            litryn_edit_walk walk = litryn_edit_walk_of(changes.data, changes.length);
            for (size_t j = 0; j < n; ++j)
            {
                CHECK(litryn_edit_walk_from(&walk, j) == previous[j]);
            }
        }
        else
        {
            /* The same ordered walk over a full replacement supplies
             * every origin, including those beside pure insertions. */
            litryn_row_matcher all = matcher;
            all.insertions = true;
            const size_t n = strlen(rows.now);
            const litryn_edit_range whole = {0, strlen(rows.was), n};
            const size_t offset = 0;
            const litryn_edit_index input = {&whole, &offset, 1};
            size_t previous[sizeof(*text)];
            for (size_t j = 0; j < n; ++j)
            {
                previous[j] = SIZE_MAX;
            }
            changes.length = 0;
            CHECK(litryn_rows_match(&all, whole.end, n, &changes) == LITRYN_OK);
            CHECK(litryn_rows_match_range(&all, &input, 0, n, previous) == LITRYN_OK);
            litryn_edit_walk walk = litryn_edit_walk_of(changes.data, changes.length);
            for (size_t j = 0; j < n; ++j)
            {
                CHECK(litryn_edit_walk_from(&walk, j) == previous[j]);
            }
        }
    }
    litryn_vector_destroy(&changes);
    CHECK(state.live_count == 0);
}

static litryn_result invalid_candidate(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    (void)user;
    (void)now;
    (void)from;
    *was = end;
    return LITRYN_OK;
}

static void only_checked_candidates_stand(void)
{
    test_allocator_state state = {0};
    litryn_vector changes;
    CHECK(litryn_vector_init(&changes, test_allocator_make(&state), sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    const letter_rows rows = {"abcde", "xdbz"};
    visible_rows v = {.rows = rows, .end = 4};
    litryn_row_matcher m = {.user = &v, .stands = visible_stands, .candidate = each_candidate};
    CHECK(litryn_rows_match(&m, 5, 4, &changes) == LITRYN_OK);
    letters_check(&rows, &changes);
    CHECK(!v.previous[0] && v.previous[1] == 4 && !v.previous[2] && !v.previous[3]);
    CHECK(v.tried[1][0] && v.tried[1][1] && v.tried[1][2] && v.tried[1][3] && !v.tried[1][4] &&
          !v.tried[2][1]);
    litryn_vector_clear(&changes);
    v = (visible_rows){.rows = rows, .end = 4};
    m.candidate = invalid_candidate;
    CHECK(litryn_rows_match(&m, 5, 4, &changes) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_vector_destroy(&changes);
    CHECK(!state.live_count);
}

/* The same ordered walk inside each replacement, with no reads past the
 * requested rows. A pure insertion has no row to visit. */
static void rows_are_visited_in_their_windows(void)
{
    const litryn_edit_range ranges[] = {{1, 4, 4}, {5, 9, 3}, {12, 15, 3}, {15, 15, 1}};
    const size_t previous[] = {1, 0, 2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 0, 15, 0, 16};
    const letter_rows rows = {"abcdefghijklmnop", "axbcdeghijklmZo!p"};
    const size_t length = strlen(rows.now);
    litryn_edit_index changes;
    size_t moved[4], kept;
    CHECK(litryn_edit_index_build(ranges, 4, strlen(rows.was), length, moved, &changes, &kept) ==
          LITRYN_OK);
    for (size_t first = 0; first <= length; ++first)
    {
        for (size_t end = first; end <= length; ++end)
        {
            visible_rows v = {.rows = rows, .first = first, .end = end};
            const litryn_row_matcher m = {.user = &v, .stands = visible_stands};
            size_t found[24];
            for (size_t k = first; k < end; ++k)
            {
                found[k - first] = SIZE_MAX;
            }
            CHECK(litryn_rows_match_range(&m, &changes, first, end, found) == LITRYN_OK);
            for (size_t k = first; k < end; ++k)
            {
                /* The two shifted suffixes are seen from their last rows. */
                const bool missing = (k >= 1 && k < 5 && end < 5) || (k >= 6 && k < 9 && end < 9);
                CHECK(v.previous[k] == (missing ? 0 : previous[k]));
                CHECK(found[k - first] == (v.previous[k] ? v.previous[k] - 1 : SIZE_MAX));
            }
        }
    }
    visible_rows v = {.rows = rows, .end = length, .fail = true};
    const litryn_row_matcher m = {.user = &v, .stands = visible_stands};
    size_t found[24];
    for (size_t k = 0; k < length; ++k)
    {
        found[k] = SIZE_MAX;
    }
    CHECK(litryn_rows_match_range(&m, &changes, 0, length, found) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_rows_match_range(&m, &changes, 1, length, found) == LITRYN_ERROR_LIMIT);
    v = (visible_rows){.rows = rows, .end = length, .fail = true};
    found[0] = 0;
    CHECK(litryn_rows_match_range(&m, &changes, 0, length, found) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_rows_match_range(&m, &changes, length, 0, found) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_rows_match_range(&m, &changes, 0, 1, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_rows_match_range(&m, &changes, 0, 0, NULL) == LITRYN_OK);

    /* A supplied origin can disambiguate equal rows. A false one leaves a
     * row for the ordered walk, including when its input is unchanged. */
    const litryn_edit_range one = {1, 4, 3};
    CHECK(litryn_edit_index_build(&one, 1, 5, 5, moved, &changes, &kept) == LITRYN_OK);
    v = (visible_rows){.rows = {"pabaq", "pabaq"}, .end = 5};
    size_t supplied[] = {4, 3, 1, 1, SIZE_MAX};
    CHECK(litryn_rows_match_range(&m, &changes, 0, 5, supplied) == LITRYN_OK);
    CHECK(supplied[0] == 0 && supplied[1] == 3 && supplied[2] == 2 && supplied[3] == 1 &&
          supplied[4] == 4);
    v = (visible_rows){.rows = v.rows, .end = 5};
    CHECK(litryn_rows_match_range(&m, &changes, 0, 5, supplied) == LITRYN_OK);
    CHECK(supplied[0] == 0 && supplied[1] == 3 && supplied[2] == 2 && supplied[3] == 1 &&
          supplied[4] == 4);
}

/* Passes may split, join or replace different windows of a common base. */
static void common_rows_are_the_intersection_of_both_passes(void)
{
    test_allocator_state state = {0};
    litryn_vector edits;
    CHECK(litryn_vector_init(&edits, test_allocator_make(&state), sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    const litryn_edit_range a[] = {{1, 3, 3}, {6, 9, 1}, {13, 14, 0}, {16, 18, 0}};
    const litryn_edit_range b[] = {{2, 5, 1}, {8, 10, 3}, {16, 18, 0}, {20, 21, 2}};
    CHECK(litryn_rows_between(a, 4, b, 4, &edits) == LITRYN_OK && edits.length == 4);
    const litryn_edit_range *r = edits.data;
    CHECK(r[0].start == 1 && r[0].end == 6 && r[0].length == 2);
    CHECK(r[1].start == 7 && r[1].end == 9 && r[1].length == 5);
    CHECK(r[2].start == 12 && r[2].end == 12 && r[2].length == 1);
    CHECK(r[3].start == 16 && r[3].end == 17 && r[3].length == 2);
    litryn_vector_destroy(&edits);
    CHECK(state.live_count == 0);
}

/* One edit after another is one change: against a line of bytes the two are made on in turn, each
 * byte known by its first place. */
static void ranges_follow_one_another(void)
{
    enum
    {
        BYTES = 40,
        MOST = 200
    };

    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_u32 seed = 7;
    size_t joined = 0;
    for (size_t round = 0; round < 400; ++round)
    {
        size_t line[2][MOST];
        size_t length = BYTES;
        for (size_t i = 0; i < BYTES; ++i)
        {
            line[0][i] = i;
        }
        litryn_vector all;
        CHECK(litryn_vector_init(&all, a, sizeof(litryn_edit_range), _Alignof(litryn_edit_range)) ==
              LITRYN_OK);
        for (size_t edit = 0; edit < 3; ++edit)
        {
            litryn_edit_range made[6];
            size_t count = 0;
            size_t from = 0;
            size_t to = 0;
            for (size_t at = seed % 9; count < 6 && at <= length;)
            {
                seed = seed * 1103515245u + 12345u;
                const size_t past = at + (seed >> 8) % 5;
                const litryn_edit_range r = {at, past < length ? past : length, (seed >> 16) % 4};
                CHECK(r.start >= from && to + r.start - from + r.length <= MOST);
                memcpy(&line[1][to], &line[0][from], (r.start - from) * sizeof(size_t));
                to += r.start - from;
                for (size_t i = 0; i < r.length; ++i)
                {
                    line[1][to++] = SIZE_MAX; /* A byte some edit made. */
                }
                from = r.end;
                made[count++] = r;
                at = r.end + (seed >> 20) % 11;
            }
            memcpy(&line[1][to], &line[0][from], (length - from) * sizeof(size_t));
            length = to + length - from;
            memcpy(line[0], line[1], length * sizeof(size_t));
            CHECK(litryn_edit_ranges_follow(&all, made, count) == LITRYN_OK);
            joined += all.length < count;
        }
        /* In order and apart, and every byte outside them the one it was. */
        const litryn_edit_range *r = all.data;
        size_t was = 0;
        size_t now = 0;
        for (size_t k = 0; k <= all.length; ++k)
        {
            const size_t end = k < all.length ? r[k].start : BYTES;
            CHECK(k == all.length || r[k].start <= r[k].end);
            CHECK(k == 0 || k == all.length || r[k].start > r[k - 1].end);
            for (; was < end; ++was, ++now)
            {
                CHECK(now < length && line[0][now] == was);
            }
            CHECK(was == end);
            now += k < all.length ? r[k].length : 0;
            was = k < all.length ? r[k].end : was;
        }
        CHECK(now == length);
        litryn_vector_destroy(&all);
    }
    CHECK(joined > 0 && state.live_count == 0);
    /* A failure leaves the ranges as they were. */
    const litryn_edit_range first[] = {{1, 2, 3}, {8, 8, 1}};
    const litryn_edit_range second[] = {{0, 1, 0}, {5, 6, 1}, {20, 20, 4}};
    size_t failed = 0;
    for (size_t attempt = 1;; ++attempt)
    {
        litryn_vector all;
        CHECK(litryn_vector_init(&all, a, sizeof(litryn_edit_range), _Alignof(litryn_edit_range)) ==
              LITRYN_OK);
        CHECK(litryn_edit_ranges_follow(&all, first, 2) == LITRYN_OK && all.length == 2);
        state.fail_on_attempt = state.attempts + attempt;
        const litryn_result s = litryn_edit_ranges_follow(&all, second, 3);
        const bool reached = state.attempts >= state.fail_on_attempt;
        state.fail_on_attempt = 0;
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(s == LITRYN_OK ? all.length == 4 : !memcmp(all.data, first, sizeof(first)));
        failed += s != LITRYN_OK;
        litryn_vector_destroy(&all);
        CHECK(state.live_count == 0);
        if (!reached)
        {
            break;
        }
    }
    CHECK(failed > 0);
}

int main(void)
{
    a_range_of_pairs_taken_out_leaves_no_node_short();
    rows_say_what_they_count();
    rows_follow_both_inputs();
    rows_follow_both_maps();
    a_place_reads_in_either_direction();
    rows_that_stand_are_kept();
    only_checked_candidates_stand();
    rows_are_visited_in_their_windows();
    common_rows_are_the_intersection_of_both_passes();
    ranges_follow_one_another();
    a_chunk_given_its_id_keeps_it();
    storage_charges_preserve_the_stage_counts();
    readers_follow_records_and_identities();
    a_cursor_keeps_bases_across_views();
    new_chunks_take_new_ids_and_taken_ones_keep_theirs();
    repeated_records_skip_claimed_candidates();
    a_retained_occurrence_claims_its_record_first();
    a_moved_record_leaves_the_change_once();
    resized_keys();
    changed_record_keys_keep_the_other_indexes();
    a_made_chunk_equal_to_one_it_replaced_stands_for_it();
    verify_makes_every_taken_chunk_and_refuses_a_difference();
    records_live_in_their_store_and_go_with_their_last_holder();
    a_failed_walk_leaves_its_records_and_gives_no_id();
    splices_keep_every_sequence_and_its_index_exact();
    enter_held_at_one_place_relabels_rarely();
    a_failed_walk_leaves_the_last_index();
    puts("chunk driver record tests passed");
    return 0;
}
