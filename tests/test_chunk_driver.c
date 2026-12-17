#include "chunk_driver.h"
#include "test.h"

#include <stdint.h>

/* A model document for the driver: items, each a chunk of `bytes` bytes that may take the next
 * number (a fold over the items before it, the prefix value handed on) and reads one named value.
 * A full build of the model is the oracle every walk is compared with. */
#define ITEMS 40u
#define NAMES 8u

typedef struct model
{
    size_t bytes[ITEMS];
    bool numbered[ITEMS];
    litryn_u64 read[ITEMS]; /* The name it reads, zero for none. */
    unsigned char values[NAMES][4];
    size_t value_length[NAMES];
    size_t refuse; /* An item the stage cannot make alone, SIZE_MAX for none. */
    size_t made;   /* Chunks the stage made. */
} model;

static void chunk_of(const model *m, size_t i, litryn_u64 before, size_t count[], litryn_u64 *after)
{
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        count[k] = 0;
    }
    count[0] = m->bytes[i];
    count[1] = m->numbered[i];
    *after = before + m->numbered[i];
}

static litryn_result add_chunk(const model *m, litryn_driver_build *b, size_t i, litryn_u64 before,
                               litryn_u64 *after)
{
    size_t count[LITRYN_DRIVER_SPACES];
    chunk_of(m, i, before, count, after);
    litryn_result s = litryn_driver_build_chunk(b, (litryn_u64)i + 1, count, after);
    /* Some chunks are made from a second node too (a separator item before a paragraph). */
    if (s == LITRYN_OK && i % 9 == 4)
    {
        s = litryn_driver_build_identity(b, (litryn_u64)i + 1001);
    }
    if (s == LITRYN_OK && m->read[i])
    {
        const size_t name = (size_t)m->read[i] - 1;
        s = litryn_driver_build_read(b, m->read[i], m->values[name], m->value_length[name]);
    }
    return s;
}

static litryn_result full(const model *m, litryn_allocator a, litryn_driver_sequence **out)
{
    litryn_driver_build b;
    const litryn_u64 zero = 0;
    litryn_result s = litryn_driver_build_init(&b, a, sizeof(litryn_u64), &zero);
    litryn_u64 prefix = 0;
    for (size_t i = 0; s == LITRYN_OK && i < ITEMS; ++i)
    {
        s = add_chunk(m, &b, i, prefix, &prefix);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(&b);
        return s;
    }
    return litryn_driver_build_commit(&b, out);
}

static litryn_result read_value(void *user, litryn_u64 name, const unsigned char **value,
                                size_t *length, bool *known)
{
    const model *m = user;
    *known = name && name <= NAMES;
    *value = *known ? m->values[name - 1] : NULL;
    *length = *known ? m->value_length[name - 1] : 0;
    return LITRYN_OK;
}

static litryn_result make_chunk(void *user, litryn_driver_build *build, size_t at, unsigned why,
                                const void *prefix, const size_t *bases, bool *made)
{
    model *m = user;
    (void)why;
    (void)bases;
    *made = at != m->refuse;
    if (!*made)
    {
        return LITRYN_OK;
    }
    ++m->made;
    litryn_u64 before;
    memcpy(&before, prefix, sizeof(before));
    litryn_u64 after;
    return add_chunk(m, build, at, before, &after);
}

static void model_init(model *m)
{
    *m = (model){.refuse = SIZE_MAX};
    for (size_t i = 0; i < ITEMS; ++i)
    {
        m->bytes[i] = 10 + i % 7;
        m->numbered[i] = i % 3 == 0;
        m->read[i] = i % 5 == 0 ? (litryn_u64)(i / 5 % NAMES) + 1 : 0;
    }
    for (size_t n = 0; n < NAMES; ++n)
    {
        m->value_length[n] = 1 + n % 3;
        memset(m->values[n], (int)('a' + n), sizeof(m->values[n]));
    }
}

/* The walk after the model changed as `change` states, compared with a full build. */
static void walk_equals_full(model *m, const litryn_driver_sequence *last, const litryn_u64 *ids,
                             size_t count, size_t expect_made)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    const litryn_driver_change change = {.identities = ids, .count = count};
    const litryn_driver_stage stage = {
        .user = m, .absolute = 2u, .read = read_value, .make = make_chunk};
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    m->made = 0;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
    CHECK(report.outcome == LITRYN_DRIVER_TAKEN && now);
    CHECK(report.made == expect_made && m->made == expect_made);
    CHECK(report.made + report.taken == ITEMS);
    litryn_driver_sequence *cold = NULL;
    CHECK(full(m, a, &cold) == LITRYN_OK);
    CHECK(litryn_driver_sequence_equal(now, cold));
    /* The bases derived: each space's counts summed before every chunk. */
    const litryn_driver_view v = litryn_driver_sequence_get(now);
    size_t bytes = 0;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        CHECK(v.bases[i * LITRYN_DRIVER_SPACES] == bytes);
        bytes += m->bytes[i];
    }
    CHECK(v.bases[ITEMS * LITRYN_DRIVER_SPACES] == bytes);
    litryn_driver_sequence_drop(cold);
    litryn_driver_sequence_drop(now);
    CHECK(state.live_count == 0);
}

static void named_chunks_are_made_again(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    /* A letter in item 7: its chunk alone, the prefix it hands on the same. */
    m.bytes[7] += 1;
    const litryn_u64 seven = 8;
    walk_equals_full(&m, last, &seven, 1, 1);
    /* With two more items replaced, one made with the same counts. */
    const litryn_u64 three[] = {31, 4, 8};
    walk_equals_full(&m, last, three, 3, 3);
    /* A chunk's second node replaced: that chunk made again. */
    const litryn_u64 second[] = {8, 1014};
    walk_equals_full(&m, last, second, 2, 2);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

static void a_changed_prefix_is_carried_until_it_converges(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    /* Item 10 takes a number it did not: every later number moves, to the end. */
    CHECK(!m.numbered[10]);
    m.numbered[10] = true;
    const litryn_u64 ten = 11;
    walk_equals_full(&m, last, &ten, 1, ITEMS - 10);
    /* And item 13, which had one, gives it up: from item 14 the numbers are the last ones. */
    CHECK(m.numbered[12]);
    m.numbered[12] = false;
    const litryn_u64 both[] = {11, 13};
    walk_equals_full(&m, last, both, 2, 3);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

static void a_changed_read_makes_its_reader_again(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    /* A value its readers read changed: no node replaced, its readers made again. */
    m.values[1][0] = 'z';
    size_t readers = 0;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        readers += m.read[i] == 2;
    }
    CHECK(readers > 0);
    walk_equals_full(&m, last, NULL, 0, readers);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

static void an_unchanged_walk_holds_the_last_sequence(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    const litryn_u64 three = 3;
    const litryn_driver_change change = {.identities = &three, .count = 1};
    const litryn_driver_stage stage = {.user = &m, .read = read_value, .make = make_chunk};
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
    CHECK(now == last && report.made == 1 && report.replaced == 1 && report.read_dirty == 0);
    litryn_driver_sequence_drop(now);
    /* A chunk the stage cannot make alone: the whole is the stage's, nothing made. */
    m.refuse = 2;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
    CHECK(report.outcome == LITRYN_DRIVER_WHOLE && !now);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

static void allocation_failures_leave_nothing(void)
{
    model m;
    model_init(&m);
    m.numbered[20] = !m.numbered[20];
    m.values[0][1] = 'q';
    const litryn_u64 twenty = 21;
    size_t failed = 0;
    for (size_t attempt = 1;; ++attempt)
    {
        /* The last sequence made whole, then every allocation of the walk failed in turn: its
         * own and the commit's, which the last sequence's allocator makes. */
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        litryn_driver_sequence *last = NULL;
        const bool numbered = m.numbered[20];
        m.numbered[20] = !numbered;
        CHECK(full(&m, a, &last) == LITRYN_OK);
        m.numbered[20] = numbered;
        const size_t before = state.live_count;
        state.fail_on_attempt = state.attempts + attempt;
        const litryn_driver_change change = {.identities = &twenty, .count = 1};
        const litryn_driver_stage stage = {
            .user = &m, .absolute = 2u, .read = read_value, .make = make_chunk};
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        const litryn_result s = litryn_driver_walk(a, last, &change, &stage, &report, &now);
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        const bool reached = state.attempts >= state.fail_on_attempt;
        if (s != LITRYN_OK)
        {
            /* A failed walk leaves nothing but the last sequence. */
            CHECK(!now && state.live_count == before);
            ++failed;
        }
        else
        {
            CHECK(now && now != last && report.outcome == LITRYN_DRIVER_TAKEN);
            litryn_driver_sequence_drop(now);
            CHECK(state.live_count == before);
        }
        litryn_driver_sequence_drop(last);
        CHECK(state.live_count == 0);
        if (!reached)
        {
            break;
        }
    }
    CHECK(failed > 0);
    /* And a full build's: every attempt. */
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state state = {.fail_on_attempt = attempt};
        litryn_driver_sequence *made = NULL;
        const litryn_result s = full(&m, test_allocator_make(&state), &made);
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_driver_sequence_drop(made);
        CHECK(state.live_count == 0);
        if (s == LITRYN_OK && state.attempts < attempt)
        {
            break;
        }
    }
}

int main(void)
{
    named_chunks_are_made_again();
    a_changed_prefix_is_carried_until_it_converges();
    a_changed_read_makes_its_reader_again();
    an_unchanged_walk_holds_the_last_sequence();
    allocation_failures_leave_nothing();
    puts("chunk driver tests passed");
    return 0;
}
