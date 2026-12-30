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
    litryn_u64 read[ITEMS];  /* The name it reads, zero for none. */
    litryn_u64 flags[ITEMS]; /* What it is marked with. */
    unsigned char values[NAMES][4];
    size_t value_length[NAMES];
    unsigned char unit[ITEMS]; /* What it reads a name of APART's value rounded down to. */
    size_t refuse;             /* An item the stage cannot make alone, SIZE_MAX for none. */
    size_t made;               /* Chunks the stage made. */
    size_t asked;              /* Reads asked whether they stand. */
} model;

/* The names read each in the item's own way, where any item has one (model.unit): its read holds
 * the unit, then the value as it reads it. */
enum
{
    APART = 2,
    PAST_APART = 4
};

static unsigned char rounded(const model *m, litryn_u64 name, unsigned char unit)
{
    const unsigned char value = m->values[name - 1][0];
    return (unsigned char)(value - value % unit);
}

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
    if (s == LITRYN_OK && m->flags[i])
    {
        s = litryn_driver_build_flags(b, m->flags[i]);
    }
    if (s == LITRYN_OK && m->unit[i])
    {
        const unsigned char held[] = {m->unit[i], rounded(m, m->read[i], m->unit[i])};
        s = litryn_driver_build_read(b, m->read[i], (litryn_u64)i + 501, held, sizeof(held));
    }
    else if (s == LITRYN_OK && m->read[i])
    {
        const size_t name = (size_t)m->read[i] - 1;
        s = litryn_driver_build_read(b, m->read[i], (litryn_u64)i + 501, m->values[name],
                                     m->value_length[name]);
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

static litryn_result make_chunk(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const size_t end = *to;
    model *m = user;
    (void)bases;
    for (size_t j = at; j < end; ++j)
    {
        CHECK(litryn_driver_build_named(build, j) == (why == LITRYN_DRIVER_NAMED));
    }
    *made = m->refuse < at || m->refuse >= end;
    litryn_u64 before;
    memcpy(&before, prefix, sizeof(before));
    litryn_result s = LITRYN_OK;
    /* A run of named chunks: each made again in its place. */
    for (size_t i = at; *made && s == LITRYN_OK && i < end; ++i)
    {
        ++m->made;
        s = add_chunk(m, build, i, before, &before);
    }
    return s;
}

static void model_init(model *m)
{
    *m = (model){.refuse = SIZE_MAX};
    for (size_t i = 0; i < ITEMS; ++i)
    {
        m->bytes[i] = 10 + i % 7;
        m->numbered[i] = i % 3 == 0;
        m->read[i] = i % 5 == 0 ? (litryn_u64)(i / 5 % NAMES) + 1 : 0;
        m->flags[i] = i == 6 || i == 30 ? 1u : i == 23 ? 2u : 0u;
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
    const litryn_driver_stage stage = {.user = m, .read = read_value, .make = make_chunk};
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
    /* Its flags folded, and the first chunk with each found, as the model has them. */
    litryn_u64 folded = 0;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        folded |= m->flags[i];
    }
    CHECK(litryn_driver_sequence_flags(now) == folded);
    for (size_t from = 0; from <= ITEMS; from += 3)
    {
        for (litryn_u64 mask = 1; mask < 8; ++mask)
        {
            size_t first = from;
            while (first < ITEMS && !(m->flags[first] & mask))
            {
                ++first;
            }
            CHECK(litryn_driver_sequence_find_flagged(now, from, mask) == first);
            size_t before = from;
            while (before > 0 && !(m->flags[before - 1] & mask))
            {
                --before;
            }
            CHECK(litryn_driver_sequence_find_previous_flagged(now, from, mask) ==
                  (before ? before - 1 : SIZE_MAX));
        }
    }
    /* The bases derived: each space's counts summed before every chunk, found alone and read in
     * order alike. */
    size_t bytes = 0;
    litryn_driver_cursor c;
    CHECK(litryn_driver_cursor_begin(now, 0, &c) == LITRYN_OK);
    for (size_t i = 0; i < ITEMS; ++i)
    {
        litryn_driver_chunk one;
        litryn_driver_chunk read;
        CHECK(litryn_driver_sequence_chunk(now, i, &one) == LITRYN_OK);
        CHECK(litryn_driver_cursor_chunk(&c, &read) && read.index == i);
        CHECK(one.base[0] == bytes && read.base[0] == bytes && one.identity == (litryn_u64)i + 1);
        CHECK(!memcmp(one.base, read.base, sizeof(one.base)));
        bytes += m->bytes[i];
        litryn_driver_cursor_next(&c);
    }
    litryn_driver_chunk past;
    CHECK(!litryn_driver_cursor_chunk(&c, &past));
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(now, totals);
    CHECK(totals[0] == bytes && c.base[0] == bytes);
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

/* A chunk made again with other flags: the sequence's fold and searches follow it. */
static void flags_follow_made_chunks(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    CHECK(litryn_driver_sequence_flags(last) == 3u);
    CHECK(litryn_driver_sequence_find_flagged(last, 0, 1u) == 6);
    CHECK(litryn_driver_sequence_find_flagged(last, 7, 1u) == 30);
    CHECK(litryn_driver_sequence_find_flagged(last, 24, 2u) == ITEMS);
    m.flags[6] = 0;
    m.flags[35] = 4u;
    const litryn_u64 named[] = {7, 36};
    walk_equals_full(&m, last, named, 2, 2);
    m.flags[23] = 0;
    m.flags[30] = 0;
    const litryn_u64 cleared[] = {7, 24, 31, 36};
    walk_equals_full(&m, last, cleared, 4, 4);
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

static litryn_result read_outside(void *user, litryn_u64 name, const unsigned char **value,
                                  size_t *length, bool *known)
{
    CHECK(name < APART || name >= PAST_APART);
    return read_value(user, name, value, length, known);
}

static litryn_result read_stands(void *user, litryn_u64 name, const unsigned char *held,
                                 size_t length, bool *stands)
{
    model *m = user;
    CHECK(name >= APART && name < PAST_APART && length == 2 && held[0]);
    ++m->asked;
    *stands = held[1] == rounded(m, name, held[0]);
    return LITRYN_OK;
}

/* Of a name read in several ways each read is asked whether it stands, and only those whose own
 * value changed are made again: of every name, or of those in the ranges stated, in which some have
 * no reader. */
static void each_read_in_its_own_way_is_asked(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    size_t readers[PAST_APART] = {0};
    size_t fine = 0;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        m.read[i] = i % 4 == 1 ? APART : i % 4 == 3 ? APART + 1 : m.read[i];
        const bool apart = m.read[i] >= APART && m.read[i] < PAST_APART;
        m.unit[i] = !apart ? 0 : i % 8 < 4 ? 10 : 1;
        readers[apart ? m.read[i] : 0] += 1;
        fine += m.read[i] == APART && m.unit[i] == 1;
    }
    m.read[1] = m.read[2]; /* No name has all its readers in one stretch. */
    readers[APART] -= 1;
    readers[0] += 1;
    m.unit[1] = 0;
    CHECK(fine > 1 && readers[APART] > fine + 1 && readers[APART + 1] > 1);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    static const litryn_u64 ranges[] = {0,         1,         APART,     APART + 1,
                                        NAMES + 1, NAMES + 5, NAMES + 7, NAMES + 9};
    const litryn_driver_change none = {0};
    for (unsigned way = 0; way < 4; ++way)
    {
        const bool stated = way % 2;
        /* From 98: to 99, the same in tens, and to 100, which is not. */
        m.values[APART - 1][0] = (unsigned char)(way < 2 ? 99 : 100);
        const litryn_driver_stage stage = {.user = &m,
                                           .read = read_outside,
                                           .make = make_chunk,
                                           .changed = stated ? ranges : NULL,
                                           .changed_count = stated ? sizeof(ranges) / 16 : 0,
                                           .apart = {APART, PAST_APART},
                                           .stands = read_stands};
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        litryn_driver_sequence *cold = NULL;
        m.asked = 0;
        CHECK(litryn_driver_walk(a, last, &none, &stage, &report, &now) == LITRYN_OK && now);
        CHECK(full(&m, a, &cold) == LITRYN_OK && litryn_driver_sequence_equal(now, cold));
        CHECK(report.made == (way < 2 ? fine : readers[APART]));
        CHECK(m.asked == readers[APART] + (stated ? 0 : readers[APART + 1]));
        litryn_driver_sequence_drop(cold);
        litryn_driver_sequence_drop(now);
    }
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

/* The chunks reading names in a range are found in the index, ascending and each once, and each
 * read keeps the node that read it. */
static void readers_are_found_by_name(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    litryn_vector found;
    CHECK(litryn_vector_init(&found, a, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_driver_sequence_readers(last, 2, 4, &found) == LITRYN_OK);
    size_t expected = 0;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        if (m.read[i] < 2 || m.read[i] >= 4)
        {
            continue;
        }
        CHECK(expected < found.length && ((const size_t *)found.data)[expected] == i);
        litryn_driver_chunk c;
        CHECK(litryn_driver_sequence_chunk(last, i, &c) == LITRYN_OK && c.read_count == 1 &&
              c.reads[0].name == m.read[i] && c.reads[0].reader == (litryn_u64)i + 501);
        ++expected;
    }
    CHECK(expected > 1 && found.length == expected);
    found.length = 0;
    CHECK(litryn_driver_sequence_readers(last, NAMES + 1, NAMES + 9, &found) == LITRYN_OK &&
          found.length == 0);
    litryn_vector_destroy(&found);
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
    /* The walked occurrence and its identity name the same chunk. */
    const size_t slots[] = {2, 2};
    litryn_driver_change both = change;
    both.positions = slots;
    both.position_count = 1;
    CHECK(litryn_driver_walk(a, last, &both, &stage, &report, &now) == LITRYN_OK);
    CHECK(now == last && report.made == 1 && report.replaced == 1);
    litryn_driver_sequence_drop(now);
    both.position_count = 2;
    CHECK(litryn_driver_walk(a, last, &both, &stage, &report, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now);
    const size_t past = litryn_driver_sequence_count(last);
    both.positions = &past;
    both.position_count = 1;
    CHECK(litryn_driver_walk(a, last, &both, &stage, &report, &now) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now);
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
    /* Item 21 reads a name it did not: the new sequence makes its own index too. */
    CHECK(!m.read[21]);
    const litryn_u64 named[] = {21, 22};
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
        m.read[21] = 2;
        const size_t before = state.live_count;
        state.fail_on_attempt = state.attempts + attempt;
        const litryn_driver_change change = {.identities = named, .count = 2};
        const litryn_driver_stage stage = {.user = &m, .read = read_value, .make = make_chunk};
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
            CHECK(now && now != last && report.outcome == LITRYN_DRIVER_TAKEN &&
                  !report.index_shared);
            litryn_driver_sequence_drop(now);
            CHECK(state.live_count == before);
        }
        litryn_driver_sequence_drop(last);
        CHECK(state.live_count == 0);
        m.read[21] = 0;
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

/* A long sequence for the walk's cost: chunk i of node i + 1, `bytes` bytes, every 50th reading
 * name 1, no prefix value. */
typedef struct long_model
{
    size_t chunks, edited, bytes;
    unsigned char value;
} long_model;

static litryn_result long_add(const long_model *m, litryn_driver_build *b, size_t i)
{
    size_t count[LITRYN_DRIVER_SPACES] = {i == m->edited ? m->bytes : 10, 1};
    litryn_result s = litryn_driver_build_chunk(b, (litryn_u64)i + 1, count, NULL);
    return s == LITRYN_OK && i % 50 == 7 ? litryn_driver_build_read(b, 1, 0, &m->value, 1) : s;
}

static litryn_result long_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    const long_model *m = user;
    *known = name == 1;
    *value = &m->value;
    *length = 1;
    return LITRYN_OK;
}

static litryn_result long_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const size_t end = *to;
    (void)why;
    (void)prefix;
    (void)bases;
    *made = end == at + 1;
    return long_add(user, build, at);
}

/* A letter in one chunk of n: its walk's allocations, the chunks it made and the runs it took. */
static size_t one_letter(size_t n, litryn_driver_report *report)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    long_model m = {.chunks = n, .edited = n / 2, .bytes = 10, .value = 'a'};
    litryn_driver_build b;
    CHECK(litryn_driver_build_init(&b, a, 0, NULL) == LITRYN_OK);
    for (size_t i = 0; i < n; ++i)
    {
        CHECK(long_add(&m, &b, i) == LITRYN_OK);
    }
    litryn_driver_sequence *last = NULL;
    CHECK(litryn_driver_build_commit(&b, &last) == LITRYN_OK);
    m.bytes = 11;
    const litryn_u64 edited = (litryn_u64)m.edited + 1;
    const litryn_driver_change change = {.identities = &edited, .count = 1};
    const litryn_driver_stage stage = {.user = &m, .read = long_read, .make = long_make};
    const size_t before = state.attempts;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, report, &now) == LITRYN_OK);
    const size_t allocations = state.attempts - before;
    CHECK(report->outcome == LITRYN_DRIVER_TAKEN && now && now != last);
    /* The bases past the edit moved by the letter, those before it as they were. */
    litryn_driver_chunk c;
    CHECK(litryn_driver_sequence_chunk(now, m.edited, &c) == LITRYN_OK);
    CHECK(c.base[0] == m.edited * 10 && c.count[0] == 11 && c.base[1] == m.edited);
    CHECK(litryn_driver_sequence_chunk(now, n - 1, &c) == LITRYN_OK);
    CHECK(c.base[0] == (n - 1) * 10 + 1 && c.identity == n);
    /* Both sequences whole, and each the full build of what it was made from. */
    litryn_driver_build cold;
    CHECK(litryn_driver_build_init(&cold, a, 0, NULL) == LITRYN_OK);
    for (size_t i = 0; i < n; ++i)
    {
        CHECK(long_add(&m, &cold, i) == LITRYN_OK);
    }
    litryn_driver_sequence *full = NULL;
    CHECK(litryn_driver_build_commit(&cold, &full) == LITRYN_OK);
    CHECK(litryn_driver_sequence_equal(now, full) && !litryn_driver_sequence_equal(last, full));
    litryn_driver_sequence_drop(full);
    litryn_driver_sequence_drop(last);
    /* The new one holds what it shares alone now. */
    CHECK(litryn_driver_sequence_chunk(now, 0, &c) == LITRYN_OK && c.identity == 1);
    litryn_driver_sequence_drop(now);
    CHECK(state.live_count == 0);
    return allocations;
}

static void a_walk_follows_its_made_chunks(void)
{
    /* A letter in a sequence 64 times longer: the same runs, one chunk made, the index shared,
     * the name every fiftieth chunk reads compared once. */
    litryn_driver_report shorter;
    litryn_driver_report longer;
    const size_t few = one_letter(512, &shorter);
    const size_t many = one_letter(32768, &longer);
    /* Its allocations grow with the height of the tree alone: the path to the made chunk. */
    CHECK(many >= few && many - few <= 2 * 6);
    CHECK(shorter.made == 1 && longer.made == 1 && shorter.runs == 2 && longer.runs == 2);
    CHECK(longer.taken == 32767 && longer.index_shared && longer.replaced == 1);
    CHECK(shorter.reads == 1 && longer.reads == 1);
}

static void a_changed_node_list_makes_a_new_index(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    model m;
    model_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(full(&m, a, &last) == LITRYN_OK);
    /* Item 6 reads a name it did not: its chunk is made again reading it, and the next walk finds
     * it among that name's readers. */
    CHECK(!m.read[6]);
    m.read[6] = 3;
    const litryn_u64 six = 7;
    const litryn_driver_change change = {.identities = &six, .count = 1};
    const litryn_driver_stage stage = {.user = &m, .read = read_value, .make = make_chunk};
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    CHECK(litryn_driver_walk(a, last, &change, &stage, &report, &now) == LITRYN_OK);
    CHECK(report.made == 1 && !report.index_shared);
    m.values[2][0] = 'y';
    size_t readers = 0;
    for (size_t i = 0; i < ITEMS; ++i)
    {
        readers += m.read[i] == 3;
    }
    walk_equals_full(&m, now, NULL, 0, readers);
    litryn_driver_sequence_drop(now);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

/* A model whose items are a list, edited by replacing a run of them by others: a paragraph split,
 * paragraphs joined or removed. Item i of the list is chunk i; `edit` states the replaced run. */
typedef struct item
{
    litryn_u64 identity;
    size_t bytes;
    bool numbered;
    litryn_u64 read;
} item;

typedef struct list_model
{
    item items[ITEMS + 8];
    size_t count;
    unsigned char values[NAMES][4];
    size_t value_length[NAMES];
    /* The last list's [at, at + was) became [at, at + now) of this one. */
    size_t at, was, now;
    size_t made, runs;
} list_model;

static litryn_result list_add(const list_model *m, litryn_driver_build *b, size_t i,
                              litryn_u64 before, litryn_u64 *after)
{
    const item *x = &m->items[i];
    size_t count[LITRYN_DRIVER_SPACES] = {x->bytes, x->numbered};
    *after = before + x->numbered;
    litryn_result s = litryn_driver_build_chunk(b, x->identity, count, after);
    if (s == LITRYN_OK && x->identity % 9 == 4)
    {
        s = litryn_driver_build_identity(b, x->identity + 5000);
    }
    if (s == LITRYN_OK && x->read)
    {
        const size_t name = (size_t)x->read - 1;
        s = litryn_driver_build_read(b, x->read, 0, m->values[name], m->value_length[name]);
    }
    return s;
}

static litryn_result list_full(const list_model *m, litryn_allocator a,
                               litryn_driver_sequence **out)
{
    litryn_driver_build b;
    const litryn_u64 zero = 0;
    litryn_result s = litryn_driver_build_init(&b, a, sizeof(litryn_u64), &zero);
    litryn_u64 prefix = 0;
    for (size_t i = 0; s == LITRYN_OK && i < m->count; ++i)
    {
        s = list_add(m, &b, i, prefix, &prefix);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(&b);
        return s;
    }
    return litryn_driver_build_commit(&b, out);
}

static litryn_result list_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    const list_model *m = user;
    *known = name && name <= NAMES;
    *value = *known ? m->values[name - 1] : NULL;
    *length = *known ? m->value_length[name - 1] : 0;
    return LITRYN_OK;
}

/* The replaced run made as the items now in its place; any other last chunk as the item now at
 * its place. */
static litryn_result list_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const size_t end = *to;
    list_model *m = user;
    (void)bases;
    litryn_u64 number;
    memcpy(&number, prefix, sizeof(number));
    *made = true;
    ++m->runs;
    if (why == LITRYN_DRIVER_NAMED && at == m->at && end == m->at + m->was)
    {
        litryn_result s = LITRYN_OK;
        for (size_t i = m->at; s == LITRYN_OK && i < m->at + m->now; ++i)
        {
            ++m->made;
            s = list_add(m, build, i, number, &number);
        }
        return s;
    }
    if (end != at + 1 || (at >= m->at && at < m->at + m->was))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ++m->made;
    return list_add(m, build, at < m->at ? at : at - m->was + m->now, number, &number);
}

static void list_init(list_model *m)
{
    *m = (list_model){.count = ITEMS};
    for (size_t i = 0; i < ITEMS; ++i)
    {
        m->items[i] = (item){.identity = (litryn_u64)i + 1,
                             .bytes = 10 + i % 7,
                             .numbered = i % 3 == 0,
                             .read = i % 5 == 0 ? (litryn_u64)(i / 5 % NAMES) + 1 : 0};
    }
    for (size_t n = 0; n < NAMES; ++n)
    {
        m->value_length[n] = 1 + n % 3;
        memset(m->values[n], (int)('a' + n), sizeof(m->values[n]));
    }
}

/* Items [at, at + was) replaced by `now` new ones: the first `now` of `made` (new identities). */
static void list_replace(list_model *m, size_t at, size_t was, const item *made, size_t now)
{
    memmove(&m->items[at + now], &m->items[at + was], (m->count - at - was) * sizeof(item));
    if (now)
        memcpy(&m->items[at], made, now * sizeof(item));
    m->count = m->count - was + now;
    m->at = at;
    m->was = was;
    m->now = now;
}

/* The walk over `last` after the replacement, which named `ids`, equals the full build of the
 * list; the new sequence is returned for later walks. */
static litryn_driver_sequence *list_walk(list_model *m, litryn_allocator a,
                                         const litryn_driver_sequence *last, const litryn_u64 *ids,
                                         size_t count, size_t expect_made,
                                         litryn_driver_report *report)
{
    const litryn_driver_change change = {.identities = ids, .count = count};
    const litryn_driver_stage stage = {.user = m, .read = list_read, .make = list_make};
    litryn_driver_sequence *now = NULL;
    m->made = m->runs = 0;
    CHECK(litryn_driver_walk(a, last, &change, &stage, report, &now) == LITRYN_OK);
    CHECK(report->outcome == LITRYN_DRIVER_TAKEN && now);
    CHECK(report->made == expect_made && m->made == expect_made);
    CHECK(report->made + report->taken == m->count);
    litryn_driver_sequence *cold = NULL;
    CHECK(list_full(m, a, &cold) == LITRYN_OK);
    CHECK(litryn_driver_sequence_equal(now, cold));
    litryn_driver_sequence_drop(cold);
    return now;
}

static void runs_of_named_chunks_are_spliced(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    list_model m;
    list_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(list_full(&m, a, &last) == LITRYN_OK);
    litryn_driver_report report;
    /* A split: item 7 (unnumbered) becomes two, its bytes shared, and nothing handed on changes:
     * the two made, every other chunk taken. */
    CHECK(!m.items[7].numbered);
    const item halves[] = {{.identity = 101, .bytes = 6}, {.identity = 102, .bytes = 7}};
    list_replace(&m, 7, 1, halves, 2);
    const litryn_u64 seven = 8;
    litryn_driver_sequence *split = list_walk(&m, a, last, &seven, 1, 2, &report);
    CHECK(report.replaced == 1 && report.runs == 2 && !report.index_shared && m.runs == 1);
    /* Joined: items 10 and 11 (one numbered) become one; the run named together. */
    CHECK(m.items[10].numbered != m.items[11].numbered);
    const item joined = {.identity = 103, .bytes = 30, .numbered = true, .read = 3};
    const litryn_u64 pair[] = {m.items[11].identity, m.items[10].identity};
    list_replace(&m, 10, 2, &joined, 1);
    litryn_driver_sequence *join = list_walk(&m, a, split, pair, 2, 1, &report);
    CHECK(report.replaced == 2 && m.runs == 1);
    /* Removed: a numbered item goes, every later number moves: made to the end. */
    size_t out = 20;
    while (!m.items[out].numbered)
    {
        ++out;
    }
    const litryn_u64 gone = m.items[out].identity;
    list_replace(&m, out, 1, NULL, 0);
    litryn_driver_sequence *less = list_walk(&m, a, join, &gone, 1, m.count - out, &report);
    /* A later walk reads the moved index: each node named finds its chunk where it stands now
     * (a separator's node too), and a value changed finds its readers. */
    for (size_t i = 0; i < m.count; ++i)
    {
        m.at = i;
        m.was = m.now = 1;
        const litryn_u64 ids[] = {m.items[i].identity, m.items[i].identity + 5000};
        litryn_driver_sequence *again =
            list_walk(&m, a, less, &ids[m.items[i].identity % 9 == 4], 1, 1, &report);
        CHECK(again == less && report.replaced == 1);
        litryn_driver_sequence_drop(again);
    }
    m.values[2][0] = 'x';
    size_t readers = 0;
    for (size_t i = 0; i < m.count; ++i)
    {
        readers += m.items[i].read == 3;
    }
    m.at = m.count;
    m.was = m.now = 0;
    litryn_driver_sequence *read = list_walk(&m, a, less, NULL, 0, readers, &report);
    CHECK(report.read_dirty == readers && report.index_shared);
    m.items[30].bytes += 1;
    m.at = 30;
    m.was = m.now = 1;
    const litryn_u64 thirty = m.items[30].identity;
    litryn_driver_sequence *letter = list_walk(&m, a, read, &thirty, 1, 1, &report);
    CHECK(report.index_shared);
    litryn_driver_sequence_drop(letter);
    litryn_driver_sequence_drop(read);
    litryn_driver_sequence_drop(less);
    litryn_driver_sequence_drop(join);
    litryn_driver_sequence_drop(split);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
}

static void a_splice_failing_to_allocate_leaves_nothing(void)
{
    const item halves[] = {{.identity = 101, .bytes = 6, .read = 2},
                           {.identity = 104, .bytes = 7, .numbered = true}};
    size_t failed = 0;
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        list_model m;
        list_init(&m);
        litryn_driver_sequence *last = NULL;
        CHECK(list_full(&m, a, &last) == LITRYN_OK);
        list_replace(&m, 13, 1, halves, 2);
        const size_t before = state.live_count;
        state.fail_on_attempt = state.attempts + attempt;
        const litryn_u64 named = 14;
        const litryn_driver_change change = {.identities = &named, .count = 1};
        const litryn_driver_stage stage = {.user = &m, .read = list_read, .make = list_make};
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        const litryn_result s = litryn_driver_walk(a, last, &change, &stage, &report, &now);
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        const bool reached = state.attempts >= state.fail_on_attempt;
        if (s != LITRYN_OK)
        {
            CHECK(!now && state.live_count == before);
            ++failed;
        }
        else
        {
            state.fail_on_attempt = 0;
            litryn_driver_sequence *cold = NULL;
            CHECK(list_full(&m, a, &cold) == LITRYN_OK);
            CHECK(litryn_driver_sequence_equal(now, cold));
            litryn_driver_sequence_drop(cold);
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
}

/* A model of texts and their notes: each text's chunk, then each note's, in the order of the marks
 * the texts hold, then one that ends them. The change states only the texts edited: what a text's
 * make finds of its notes it names. Texts are made in runs of `run` together. */
#define TEXTS 12u
#define NOTES 24u

typedef struct notes
{
    size_t text[NOTES]; /* The text each stands in, ascending. */
    litryn_u64 identity[NOTES];
    size_t bytes[NOTES];
    size_t count;
} notes;

typedef struct noted_model
{
    size_t bytes[TEXTS];
    notes was, now; /* As the last sequence has them, and as they are. */
    size_t run;
    unsigned char value; /* What every fifth text from the third reads. */
    size_t names;        /* A chunk any text's make names, SIZE_MAX for none. */
    bool forgets;        /* No note is named. */
    size_t made;
} noted_model;

static litryn_result noted_text(const noted_model *m, litryn_driver_build *b, size_t i)
{
    size_t count[LITRYN_DRIVER_SPACES] = {m->bytes[i]};
    for (size_t k = 0; k < m->now.count; ++k)
    {
        count[1] += m->now.text[k] == i;
    }
    litryn_result s = litryn_driver_build_chunk(b, (litryn_u64)i + 1, count, NULL);
    return s == LITRYN_OK && i % 5 == 2 ? litryn_driver_build_read(b, 1, 0, &m->value, 1) : s;
}

/* Notes [first, end) as they are, the one past the last being what ends them. */
static litryn_result noted_notes(const noted_model *m, litryn_driver_build *b, size_t first,
                                 size_t end)
{
    litryn_result s = LITRYN_OK;
    for (size_t k = first; s == LITRYN_OK && k < end; ++k)
    {
        const bool note = k < m->now.count;
        const size_t count[LITRYN_DRIVER_SPACES] = {note ? m->now.bytes[k] : 1};
        s = litryn_driver_build_chunk(b, note ? m->now.identity[k] : 999, count, NULL);
    }
    return s;
}

static litryn_result noted_full(void *user, litryn_allocator a, litryn_driver_sequence **out)
{
    const noted_model *m = user;
    litryn_driver_build b;
    litryn_result s = litryn_driver_build_init(&b, a, 0, NULL);
    for (size_t i = 0; s == LITRYN_OK && i < TEXTS; ++i)
    {
        s = noted_text(m, &b, i);
    }
    s = s == LITRYN_OK ? noted_notes(m, &b, 0, m->now.count + 1) : s;
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(&b);
        return s;
    }
    return litryn_driver_build_commit(&b, out);
}

static size_t note_of(const notes *n, litryn_u64 identity)
{
    size_t k = 0;
    while (k < n->count && n->identity[k] != identity)
    {
        ++k;
    }
    return k;
}

/* Where what stands in place of the last notes from `k` on begins: after the last one before them
 * that is still there. */
static size_t noted_from(const noted_model *m, size_t k)
{
    while (k-- > 0)
    {
        const size_t now = note_of(&m->now, m->was.identity[k]);
        if (now < m->now.count)
        {
            return now + 1;
        }
    }
    return 0;
}

/* The notes of text `i` that are gone, and for each that is new the one it stands before. */
static litryn_result noted_names(const noted_model *m, litryn_driver_build *b, size_t i)
{
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < m->was.count; ++k)
    {
        if (m->was.text[k] == i && note_of(&m->now, m->was.identity[k]) == m->now.count)
        {
            s = litryn_driver_build_name(b, TEXTS + k);
        }
    }
    for (size_t k = 0; s == LITRYN_OK && k < m->now.count; ++k)
    {
        if (m->now.text[k] == i && note_of(&m->was, m->now.identity[k]) == m->was.count)
        {
            size_t next = 0;
            while (next < m->was.count && noted_from(m, next + 1) <= k)
            {
                ++next;
            }
            s = litryn_driver_build_name(b, TEXTS + next);
        }
    }
    return s;
}

static litryn_result noted_first(void *user, size_t chunk, size_t *first)
{
    const noted_model *m = user;
    *first = chunk < TEXTS ? chunk - chunk % m->run : chunk;
    return LITRYN_OK;
}

static litryn_result noted_read(void *user, litryn_u64 name, const unsigned char **value,
                                size_t *length, bool *known)
{
    const noted_model *m = user;
    *known = name == 1;
    *value = &m->value;
    *length = 1;
    return LITRYN_OK;
}

static litryn_result noted_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    noted_model *m = user;
    const bool checked = why == LITRYN_DRIVER_VERIFY;
    CHECK(litryn_driver_build_named(build, at) == (why == LITRYN_DRIVER_NAMED));
    (void)prefix;
    (void)bases;
    *made = true;
    if (at >= TEXTS && checked)
    {
        *made = false; /* The whole made cold is what checks a note. */
        return LITRYN_OK;
    }
    if (at >= TEXTS)
    {
        const size_t first = noted_from(m, at - TEXTS);
        const size_t past =
            *end > TEXTS + m->was.count ? m->now.count + 1 : noted_from(m, *end - TEXTS);
        m->made += past - first;
        return noted_notes(m, build, first, past);
    }
    CHECK(checked || at % m->run == 0);
    while (!checked && *end < TEXTS && *end % m->run)
    {
        ++*end;
    }
    CHECK(*end <= TEXTS);
    litryn_result s = LITRYN_OK;
    for (size_t i = at; s == LITRYN_OK && i < *end; ++i)
    {
        m->made += !checked;
        s = noted_text(m, build, i);
        s = s == LITRYN_OK && !checked && !m->forgets ? noted_names(m, build, i) : s;
    }
    return s == LITRYN_OK && !checked && m->names != SIZE_MAX
               ? litryn_driver_build_name(build, m->names)
               : s;
}

static void noted_init(noted_model *m)
{
    *m = (noted_model){.run = 1, .value = 'a', .names = SIZE_MAX};
    for (size_t i = 0; i < TEXTS; ++i)
    {
        m->bytes[i] = 20 + i;
        for (size_t k = 0; k < i % 3; ++k)
        {
            m->was.text[m->was.count] = i;
            m->was.identity[m->was.count] = 100 + m->was.count;
            m->was.bytes[m->was.count] = 5 + i;
            ++m->was.count;
        }
    }
    m->now = m->was;
}

/* Note `k` as it is now gone, or before it a new one in text `i`. */
static void note_gone(noted_model *m, size_t k)
{
    notes *n = &m->now;
    --n->count;
    memmove(&n->text[k], &n->text[k + 1], (n->count - k) * sizeof(n->text[0]));
    memmove(&n->identity[k], &n->identity[k + 1], (n->count - k) * sizeof(n->identity[0]));
    memmove(&n->bytes[k], &n->bytes[k + 1], (n->count - k) * sizeof(n->bytes[0]));
}

static void note_added(noted_model *m, size_t k, size_t i, litryn_u64 identity)
{
    notes *n = &m->now;
    CHECK(n->count < NOTES);
    memmove(&n->text[k + 1], &n->text[k], (n->count - k) * sizeof(n->text[0]));
    memmove(&n->identity[k + 1], &n->identity[k], (n->count - k) * sizeof(n->identity[0]));
    memmove(&n->bytes[k + 1], &n->bytes[k], (n->count - k) * sizeof(n->bytes[0]));
    n->text[k] = i;
    n->identity[k] = identity;
    n->bytes[k] = 7;
    ++n->count;
}

/* The walk of the texts `ids` over `last`, checked chunk by chunk and by the whole made cold, or
 * as it is without: `*out` what it returned. */
static litryn_result noted_walk(noted_model *m, litryn_allocator a,
                                const litryn_driver_sequence *last, const litryn_u64 *ids,
                                size_t count, bool verify, litryn_driver_report *report,
                                litryn_driver_sequence **out)
{
    const litryn_driver_change change = {.identities = ids, .count = count};
    const litryn_driver_stage stage = {.user = m,
                                       .read = noted_read,
                                       .first = noted_first,
                                       .make = noted_make,
                                       .verify = verify,
                                       .cold = noted_full};
    m->made = 0;
    return litryn_driver_walk(a, last, &change, &stage, report, out);
}

/* The walk makes `expect` chunks and gives what the whole made cold is, checked or not. */
static void noted_equals_full(noted_model *m, litryn_allocator a,
                              const litryn_driver_sequence *last, const litryn_u64 *ids,
                              size_t count, size_t expect)
{
    litryn_driver_sequence *cold = NULL;
    CHECK(noted_full(m, a, &cold) == LITRYN_OK);
    for (unsigned verify = 0; verify < 2; ++verify)
    {
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        CHECK(noted_walk(m, a, last, ids, count, verify != 0, &report, &now) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_DRIVER_TAKEN && litryn_driver_sequence_equal(now, cold));
        CHECK(report.made == expect && m->made == expect);
        CHECK(report.made + report.taken == TEXTS + m->now.count + 1);
        CHECK(report.verified_cold == (verify ? TEXTS + m->now.count + 1 : 0));
        litryn_driver_sequence_drop(now);
    }
    litryn_driver_sequence_drop(cold);
}

/* A make names chunks later than its own, and the walk makes those too; one named by nobody is
 * the last's, which only the check can tell from what it would be. */
static void a_make_names_later_chunks(void)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    noted_model m;
    noted_init(&m);
    litryn_driver_sequence *last = NULL;
    CHECK(noted_full(&m, a, &last) == LITRYN_OK);
    CHECK(m.was.text[1] == 2 && m.was.text[2] == 2 && m.was.text[3] == 4);
    /* Text 2's second note goes: its own chunk is made as none. */
    const litryn_u64 two = 3;
    note_gone(&m, 2);
    noted_equals_full(&m, a, last, &two, 1, 1);
    litryn_driver_report report;
    litryn_driver_sequence *now = NULL;
    /* Unnamed it stays, and only the check refuses it. */
    m.forgets = true;
    CHECK(noted_walk(&m, a, last, &two, 1, false, &report, &now) == LITRYN_OK);
    litryn_driver_sequence *cold = NULL;
    CHECK(noted_full(&m, a, &cold) == LITRYN_OK);
    CHECK(now && !litryn_driver_sequence_equal(now, cold));
    litryn_driver_sequence_drop(now);
    litryn_driver_sequence_drop(cold);
    CHECK(noted_walk(&m, a, last, &two, 1, true, &report, &now) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!now);
    m.forgets = false;
    /* A new one in text 5, before the notes of the texts after it: made with the one it goes
     * before. And one after every note, made with what ends them. */
    note_added(&m, 3, 5, 500);
    CHECK(m.now.text[2] == 4 && m.now.text[4] == 5);
    const litryn_u64 both[] = {3, 6};
    noted_equals_full(&m, a, last, both, 2, 4);
    note_added(&m, m.now.count, 11, 501);
    const litryn_u64 three[] = {3, 6, 12};
    noted_equals_full(&m, a, last, three, 3, 7);
    /* A note edited beside: named by the change, and by the text's make once more. */
    CHECK(m.now.identity[4] == m.was.identity[4]);
    m.now.bytes[4] += 3;
    const litryn_u64 four[] = {3, 6, 12, m.now.identity[4]};
    noted_equals_full(&m, a, last, four, 4, 7);
    /* Made in runs of three: a read of text 7 makes its run from text 6 on. */
    litryn_driver_sequence_drop(last);
    noted_init(&m);
    m.run = 3;
    m.value = 'b';
    CHECK(noted_full(&m, a, &last) == LITRYN_OK);
    m.value = 'c';
    noted_equals_full(&m, a, last, NULL, 0, 6);
    note_gone(&m, 6);
    CHECK(m.was.text[6] == 7);
    const litryn_u64 six = 7;
    noted_equals_full(&m, a, last, &six, 1, 6);
    /* Only a later chunk of the last sequence can be named. */
    m.value = 'b';
    const size_t wrong[] = {0, 5, 6, TEXTS + m.was.count + 1, SIZE_MAX - 1};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); ++i)
    {
        m.names = wrong[i];
        CHECK(noted_walk(&m, a, last, &six, 1, false, &report, &now) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!now);
    }
    m.names = 7; /* Of the run being made: it is. */
    noted_equals_full(&m, a, last, &six, 1, 3);
    litryn_driver_sequence_drop(last);
    CHECK(state.live_count == 0);
    /* Outside a walk nothing is named. */
    litryn_driver_build b;
    CHECK(litryn_driver_build_init(&b, a, 0, NULL) == LITRYN_OK);
    CHECK(litryn_driver_build_name(&b, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!litryn_driver_build_named(&b, 1));
    litryn_driver_build_destroy(&b);
}

static void a_name_failing_to_allocate_leaves_nothing(void)
{
    const litryn_u64 named[] = {3, 6, 12};
    size_t failed = 0;
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        noted_model m;
        noted_init(&m);
        litryn_driver_sequence *last = NULL;
        CHECK(noted_full(&m, a, &last) == LITRYN_OK);
        note_gone(&m, 2);
        note_added(&m, 3, 5, 500);
        note_added(&m, m.now.count, 11, 501);
        const size_t before = state.live_count;
        state.fail_on_attempt = state.attempts + attempt;
        litryn_driver_report report;
        litryn_driver_sequence *now = NULL;
        const litryn_result s = noted_walk(&m, a, last, named, 3, false, &report, &now);
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        const bool reached = state.attempts >= state.fail_on_attempt;
        state.fail_on_attempt = 0;
        if (s != LITRYN_OK)
        {
            CHECK(!now && state.live_count == before);
            ++failed;
        }
        else
        {
            litryn_driver_sequence *cold = NULL;
            CHECK(noted_full(&m, a, &cold) == LITRYN_OK);
            CHECK(litryn_driver_sequence_equal(now, cold));
            litryn_driver_sequence_drop(cold);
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
}

int main(void)
{
    named_chunks_are_made_again();
    flags_follow_made_chunks();
    a_changed_prefix_is_carried_until_it_converges();
    a_changed_read_makes_its_reader_again();
    each_read_in_its_own_way_is_asked();
    readers_are_found_by_name();
    an_unchanged_walk_holds_the_last_sequence();
    allocation_failures_leave_nothing();
    a_walk_follows_its_made_chunks();
    a_changed_node_list_makes_a_new_index();
    runs_of_named_chunks_are_spliced();
    a_splice_failing_to_allocate_leaves_nothing();
    a_make_names_later_chunks();
    a_name_failing_to_allocate_leaves_nothing();
    puts("chunk driver tests passed");
    return 0;
}
